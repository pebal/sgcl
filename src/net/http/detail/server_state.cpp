//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/http/detail/server_state.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/function.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/root_ptr.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/http/server.h>
#include <sgcl/net/http/status.h>
#include <sgcl/slog/level.h>
#include <sgcl/slog/logger.h>
#include <src/net/http/detail/router.h>
#include <src/net/http/detail/server_state.h>
#include <src/net/detail/lent.h>
#include <src/net/http/request_state.h>
#include <src/net/http/response_writer_state.h>
#include <src/net/http/detail/server_state_state.h>
#include <src/net/detail/thrown.h>
#include <src/net/detail/url_text.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::net::http {
    namespace detail {
        void add_before_head(WriterImpl& w, function<void(WriterImpl&)> f) {
            if (w.before_head) {
                w.before_head = [first = std::move(w.before_head), f = std::move(f)](WriterImpl& x) {
                    first(x);
                    f(x);
                };
            } else {
                w.before_head = std::move(f);
            }
        }

        void add_after_end(WriterImpl& w, function<void(const WriterImpl&, uint64_t)> f) {
            if (w.after_end) {
                // each hook runs whatever the one before threw (a session's
                // id zeroed and an idempotency key let go after a log that
                // threw), the first throw then going on to the server's
                // catch (DESIGN 1244)
                w.after_end = [first = std::move(w.after_end), f = std::move(f)](const WriterImpl& x, uint64_t bytes) {
                    std::exception_ptr thrown;
                    try {
                        first(x, bytes);
                    } catch (...) {
                        thrown = std::current_exception();
                    }
                    f(x, bytes);
                    if (thrown) {
                        std::rethrow_exception(thrown);
                    }
                };
            } else {
                w.after_end = std::move(f);
            }
        }

        namespace {
            // A hook after the response that threw, told to on_error with
            // the request, its target as report_response_cut gives it
            void end_hook_threw(const ServerSettings& cfg, const RequestImpl& req, std::string_view who, const std::exception_ptr& e) {
                const std::string_view t = req.target.as_string_view();
                const string target = !t.empty() && t[0] != '/' && t != "*" ? net::detail::url_in_message(string(req.target)) : string(req.target);
                cfg.report(net::detail::thrown_text(string::concat(who, " of ", req.method.as_string_view(), " ", target.as_string_view()), e));
            }
        }

        void run_after_end(const ServerSettings& cfg, const RequestImpl& req, const WriterImpl& w, uint64_t bytes) {
            try {
                w.after_end(w, bytes);
            } catch (...) {
                end_hook_threw(cfg, req, "a hook after the response", std::current_exception());
            }
        }

        void log_exchange(const ServerSettings& cfg, const RequestImpl& req, const WriterImpl& w, uint64_t bytes, std::string_view path,
                          std::string_view proto, time_point start) {
            if (cfg.access_log) {
                try {
                    log_record(*cfg.access_log, req, w, bytes, path, proto, start);
                } catch (...) {
                    end_hook_threw(cfg, req, "the access log", std::current_exception());
                }
            }
            if (w.after_end) {
                run_after_end(cfg, req, w, bytes);
            }
        }

        void log_record(const slog::logger& log, const RequestImpl& req, const WriterImpl& w, uint64_t bytes, std::string_view path,
                               std::string_view proto, time_point start) {
            const slog::level l = w.status >= 500 ? slog::level::error : slog::level::info;
            if (!log.enabled(l)) {
                return;
            }
            const duration took = sgcl::clock::now() - start;
            const std::string_view method = req.method.as_string_view();
            const std::string_view agent = HeadersAccess::find(req.fields, "user-agent").value_or(std::string_view());
            if (auto id = HeadersAccess::find(req.fields, "x-request-id")) {
                log.log(l, "request", "method", method, "path", path, "proto", proto, "status", w.status, "bytes", bytes, "duration", took,
                        "remote", req.remote, "user_agent", agent, "request_id", *id);
            } else {
                log.log(l, "request", "method", method, "path", path, "proto", proto, "status", w.status, "bytes", bytes, "duration", took,
                        "remote", req.remote, "user_agent", agent);
            }
        }

        async::task<> send_refusal(net::connection c, int code, bool head_request) noexcept {
            // rules-lint: ok short: a fixed refusal
            std::string bytes = refusal(code, {}, head_request);
            span<const byte> data(reinterpret_cast<const byte*>(bytes.data()), bytes.size());
            if (co_await net::detail::async_lent_write(c, data)) {
                co_await linger(c);
            }
        }

        async::task<expected<void, io::error>> send_continue(net::connection c) noexcept {
            static constexpr std::string_view line = "HTTP/1.1 100 Continue\r\n\r\n";
            span<const byte> data(reinterpret_cast<const byte*>(line.data()), line.size());
            auto r = co_await net::detail::async_lent_write(c, data);
            if (!r) {
                co_return io::detail::fail(r);
            }
            co_return expected<void, io::error>();
        }

        async::task<> linger(net::connection c) noexcept {
            (void)co_await c.async_close_write();   // TLS writes its close_notify: awaited (DESIGN 1234)
            c.set_read_deadline(sgcl::clock::now() + std::chrono::milliseconds(500));
            // rules-lint: ok fixed: one io block; the reads end at the 500 ms read deadline set just above
            auto block = std::make_unique_for_overwrite<byte[]>(config::io_buffer_size);   // scratch: unmanaged, the frame's while it runs
            size_t dropped = 0;
            while (dropped < (size_t(1) << 20)) {
                span<byte> room(block.get(), config::io_buffer_size);
                auto n = co_await net::detail::async_lent_read(c, room);
                if (!n || *n == 0) {
                    break;
                }
                dropped += *n;
            }
        }

        string method_name(std::string_view m) noexcept {
            static root_ptr<MethodNames>* names = new root_ptr<MethodNames>(make_tracked<MethodNames>());
            auto& n = **names;
            switch (m.size()) {
                case 3:
                    if (m == "GET") return n.get;
                    if (m == "PUT") return n.put;
                    break;
                case 4:
                    if (m == "HEAD") return n.head;
                    if (m == "POST") return n.post;
                    break;
                case 5:
                    if (m == "PATCH") return n.patch;
                    break;
                case 6:
                    if (m == "DELETE") return n.del;
                    break;
                case 7:
                    if (m == "OPTIONS") return n.options;
                    break;
            }
            return string(m);
        }

        optional<async::task<>> dispatch(ServerImpl& s, const tracked_ptr<RequestImpl>& req, request& r, response_writer& writer, std::string_view method,
                                                std::string_view host_text, std::string_view path) {
            auto found = s.routes.find(method, host_text, path);
            switch (found.kind) {
                case RouteTable::Found::route: {
                    req->path_values = std::move(found.values);   // the router's vector itself: managed strings, as it made them
                    auto& h = s.handlers[found.index];
                    if (h.plain) {
                        h.plain(r, writer);
                        return nullopt;
                    }
                    if (h.step) {
                        return h.step(r, writer);
                    }
                    if (h.awaited) {
                        return h.awaited(r, writer);
                    }
                    writer.error(status::not_found);   // an empty http::handler
                    return nullopt;
                }
                case RouteTable::Found::redirect: {
                    std::string to = found.location;
                    if (auto u = req->url_of(); u && u->has_query()) {
                        to += '?';
                        to += u->query().as_string_view();
                    }
                    writer.redirect(string(std::string_view(to)), status::temporary_redirect);
                    return nullopt;
                }
                case RouteTable::Found::method_not_allowed:
                    writer.set_header("Allow", string(std::string_view(found.allow)));
                    writer.error(status::method_not_allowed);
                    return nullopt;
                case RouteTable::Found::not_found:
                    if (s.not_found.plain) {
                        s.not_found.plain(r, writer);
                        return nullopt;
                    }
                    if (s.not_found.step) {
                        return s.not_found.step(r, writer);
                    }
                    if (s.not_found.awaited) {
                        return s.not_found.awaited(r, writer);
                    }
                    writer.error(status::not_found);
                    return nullopt;
            }
            return nullopt;
        }

        optional<async::task<>> run_request(const ServerSettings& cfg, ServerImpl& s, const tracked_ptr<RequestImpl>& req, request& r,
                                                   response_writer& writer, std::string_view method, const string_slice& host, const string_slice& path) {
            req->dispatch_host = host;
            req->dispatch_path = path;
            if (cfg.chain) {
                return cfg.chain(r, writer);
            }
            return dispatch(s, req, r, writer, method, host.as_string_view(), path.as_string_view());
        }

        Step routing_step(tracked_ptr<ServerImpl> s) {
            return [s = std::move(s)](request& r, response_writer& w) -> optional<async::task<>> {
                auto& req = RequestAccess::impl(r);
                if (req->url_set || req->dispatch_path.empty()) [[unlikely]] {
                    auto u = req->url_of();
                    if (!u) {
                        w.error(status::internal_server_error);
                        return nullopt;
                    }
                    const string path = u->path();
                    const string host = u->host();
                    return dispatch(*s, req, r, w, req->method.as_string_view(), host.as_string_view(), path.as_string_view());
                }
                return dispatch(*s, req, r, w, req->method.as_string_view(), req->dispatch_host.as_string_view(), req->dispatch_path.as_string_view());
            };
        }

        Step compose_chain(const tracked_ptr<ServerImpl>& s) {
            vector<function<Step(Step)>> mw;
            {
                std::lock_guard<std::mutex> g(s->lock);
                mw = s->middleware;
            }
            if (mw.empty()) {
                return Step();
            }
            Step chain = routing_step(s);
            for (size_t i = mw.size(); i-- > 0;) {
                chain = mw[i](std::move(chain));
            }
            return chain;
        }

        void handler_threw(const ServerSettings& cfg, const RequestImpl& req, WriterImpl& w, response_writer& writer, const char* what) {
            if (what) {
                cfg.report(string("a handler of ") + req.method + " " + string(req.target) + " threw: " + what);
            } else {
                cfg.report(string("a handler of ") + req.method + " " + string(req.target) + " threw");
            }
            w.close_after = true;
            if (w.hijacked) {
                return;
            }
            if (!w.head_sent) {
                w.fields = http::headers();
                writer.error(status::internal_server_error);
                return;
            }
            // the head has gone: the response is broken off, never ended as
            // whole (RFC 9112 §8, RFC 9113 §8.1; WriterImpl::_broken_off):
            // HTTP/1.1 sends nothing more and closes, so a chunked body lacks
            // its last chunk and a Content-Length body is short; HTTP/2
            // resets the stream INTERNAL_ERROR
            WriterAccess::abort(writer);
        }
    }
}
