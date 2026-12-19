//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/jsonrpc/methods.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/deque.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/function.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/jsonrpc/error.h>

#include <sgcl/net/jsonrpc/methods.h>
#include <sgcl/encoding/json.h>
#include <src/encoding/detail/kind_values.h>
#include <src/net/jsonrpc/methods_state.h>
#include <mutex>
#include <string>

#include <cstddef>
#include <cstdint>
#include <exception>
#include <utility>

namespace sgcl::inline v1::net::jsonrpc {
    namespace detail {
        json rpc_error_object(const error& e) {
            json o = json::object({{string("code"), json(int64_t(e.code))}, {string("message"), json(e.message)}});
            if (e.data) {
                o = o.set(string("data"), *e.data);
            }
            return o;
        }

        RpcCall rpc_check(RpcMethodsState& m, const json& msg) {
            RpcCall c;
            if (!msg.is_object()) {
                c.answer = rpc_response_error(json(nullptr), error(errc::invalid_request, string("Invalid Request")));
                c.done = true;
                return c;
            }
            c.has_id = msg.contains(string("id"));
            c.id = c.has_id ? msg["id"] : json(nullptr);
            if (c.has_id && !rpc_id_valid(c.id)) {
                c.answer = rpc_response_error(json(nullptr), error(errc::invalid_request, string("Invalid Request")));
                c.done = true;
                return c;
            }
            const json& version = msg["jsonrpc"];
            const json& method = msg["method"];
            if (encoding::detail::string_or(version) != "2.0" || !method.is_string()) {
                c.answer = rpc_response_error(c.id, error(errc::invalid_request, string("Invalid Request")));
                c.done = true;
                return c;
            }
            bool has_params = msg.contains(string("params"));
            c.params = has_params ? msg["params"] : json(nullptr);
            if (has_params && !c.params.is_array() && !c.params.is_object()) {
                if (c.has_id) {
                    c.answer = rpc_response_error(c.id, error(errc::invalid_params, string("Invalid params")));
                }
                c.done = true;
                return c;
            }
            {
                std::lock_guard g(m.lock);
                auto it = m.table.find(encoding::detail::string_or(method));
                if (it != m.table.end()) {
                    c.entry = it->second;
                    c.found = true;
                }
            }
            if (c.has_id && (!c.found || (!c.entry.sync && !c.entry.wait))) {
                c.answer = rpc_response_error(c.id, error(errc::method_not_found, string("Method not found")));
                c.done = true;
            } else if (!c.has_id && (!c.found || c.entry.note)) {
                if (c.found) {
                    c.entry.note(c.params);
                }
                c.done = true;
            } else if (c.entry.sync) {
                // a handler that answers at once: answered here, no task
                expected<json, error> r = c.entry.sync(c.params);
                if (c.has_id) {
                    c.answer = r ? rpc_response(c.id, *r) : rpc_response_error(c.id, r.error());
                }
                c.done = true;
            }
            return c;
        }

        optional<json> rpc_answer(const RpcCall& c, const expected<json, error>& r) {
            if (!c.has_id) {
                return nullopt;
            }
            if (!r) {
                return rpc_response_error(c.id, r.error());
            }
            return rpc_response(c.id, *r);
        }

        async::task<optional<json>> rpc_dispatch(tracked_ptr<RpcMethodsState> m, json msg, async::stop_token stop) noexcept {
            RpcCall c = rpc_check(*m, msg);
            if (c.done) {
                co_return c.answer;
            }
            expected<json, error> r = co_await c.entry.wait(c.params, stop);
            co_return rpc_answer(c, r);
        }

        json rpc_batch_too_large(const RpcMethodsState& m) {
            return rpc_response_error(json(nullptr), error(errc::invalid_request, string::concat("Invalid Request: a batch of more than ", std::to_string(m.max_batch), " requests")));
        }

        optional<optional<string>> rpc_handle_sync(RpcMethodsState& m, const string& text) {
            auto msg = json::parse(text);
            if (!msg) {
                return optional<string>(rpc_response_error(json(nullptr), error(errc::parse_error, string("Parse error"))).to_string());
            }
            if (!msg->is_array()) {
                RpcCall c = rpc_check(m, *msg);
                if (!c.done) {
                    return nullopt;
                }
                return c.answer ? optional<string>(c.answer->to_string()) : optional<string>();
            }
            if (msg->empty()) {
                return optional<string>(rpc_response_error(json(nullptr), error(errc::invalid_request, string("Invalid Request"))).to_string());
            }
            if (m.max_batch && msg->size() > m.max_batch) {
                return optional<string>(rpc_batch_too_large(m).to_string());
            }
            for (auto& e : msg->elements()) {   // a method that waits anywhere in the batch: the whole batch by tasks
                if (e.is_object() && e["method"].is_string()) {
                    std::lock_guard g(m.lock);
                    auto it = m.table.find(e["method"].as_string());
                    if (it != m.table.end() && it->second.wait) {
                        return nullopt;
                    }
                }
            }
            // the answers gathered, then one array made of them (an array grown by
            // json::push_back is copied whole at each element: quadratic)
            vector<json> out;
            out.reserve(msg->size());
            for (auto& e : msg->elements()) {
                RpcCall c = rpc_check(m, e);
                if (c.answer) {
                    out.push_back(std::move(*c.answer));
                }
            }
            if (out.empty()) {
                return optional<string>();
            }
            return optional<string>(json::array(out).to_string());
        }

        async::task<optional<string>> rpc_handle_text(tracked_ptr<RpcMethodsState> m, string text, async::stop_token stop) noexcept {
            auto msg = json::parse(text);
            if (!msg) {
                co_return rpc_response_error(json(nullptr), error(errc::parse_error, string("Parse error"))).to_string();
            }
            if (!msg->is_array()) {
                auto r = co_await rpc_dispatch(m, *msg, stop);
                if (!r) {
                    co_return nullopt;
                }
                co_return r->to_string();
            }
            if (msg->empty()) {
                co_return rpc_response_error(json(nullptr), error(errc::invalid_request, string("Invalid Request"))).to_string();
            }
            if (m->max_batch && msg->size() > m->max_batch) {
                co_return rpc_batch_too_large(*m).to_string();
            }
            // a batch: the methods that answer at once answered in turn, those that wait run as
            // tasks, at most batch_concurrency at once (the oldest awaited before one more
            // starts); the responses gathered in the order of the requests, one array made of them
            const slice<const json> elements = msg->elements();
            const size_t width = m->batch_concurrency ? m->batch_concurrency : 1;
            vector<optional<json>> answers(elements.size());
            deque<async::task<optional<json>>> running;
            deque<size_t> running_at;
            // a method of the program's that throws ends the batch with its
            // exception, once the tasks of the batch still running have
            // ended: none is let go of to throw on to on_unhandled (DESIGN
            // 1244); each awaited task is taken off the queue first
            std::exception_ptr thrown;
            try {
                for (size_t i = 0; i < elements.size(); ++i) {
                    RpcCall c = rpc_check(*m, elements[i]);
                    if (c.done) {
                        answers[i] = std::move(c.answer);
                        continue;
                    }
                    if (running.size() >= width) {
                        async::task<optional<json>> t = std::move(running.front());
                        running.pop_front();
                        const size_t at = running_at.front();
                        running_at.pop_front();
                        answers[at] = co_await t;
                    }
                    running.push_back(async::spawn(rpc_run(std::move(c), stop)));
                    running_at.push_back(i);
                }
                while (!running.empty()) {
                    async::task<optional<json>> t = std::move(running.front());
                    running.pop_front();
                    const size_t at = running_at.front();
                    running_at.pop_front();
                    answers[at] = co_await t;
                }
            } catch (...) {
                thrown = std::current_exception();
            }
            if (thrown) {
                while (!running.empty()) {
                    async::task<optional<json>> t = std::move(running.front());
                    running.pop_front();
                    try {
                        (void)co_await t;
                    } catch (...) {
                    }
                }
                std::rethrow_exception(thrown);
            }
            vector<json> out;
            out.reserve(elements.size());
            for (auto& a : answers) {
                if (a) {
                    out.push_back(std::move(*a));
                }
            }
            if (out.empty()) {
                co_return nullopt;   // notifications only: nothing at all (§6)
            }
            co_return json::array(out).to_string();
        }
    }

    methods::methods(const options& o)
    : _s(make_tracked<detail::RpcMethodsState>()) {
        _s->max_batch = o.max_batch;
        _s->batch_concurrency = o.batch_concurrency;
    }

    methods& methods::add(const string& name, function<expected<json, error>(const json& params)> f) {
        std::lock_guard g(_s->lock);
        _s->table[name] = detail::RpcMethod{std::move(f), {}, {}};
        return *this;
    }

    methods& methods::add_task(const string& name, function<async::task<expected<json, error>>(json params, async::stop_token stop)> f) {
        std::lock_guard g(_s->lock);
        _s->table[name] = detail::RpcMethod{{}, std::move(f), {}};
        return *this;
    }

    methods& methods::add_notification(const string& name, function<void(const json& params)> f) {
        std::lock_guard g(_s->lock);
        _s->table[name] = detail::RpcMethod{{}, {}, std::move(f)};
        return *this;
    }

    methods& methods::remove(string_view name) {
        std::lock_guard g(_s->lock);
        _s->table.erase(name);
        return *this;
    }

    auto methods::handle(const string& text) const -> optional<string> {
        if (auto r = detail::rpc_handle_sync(*_s, text)) {   // every method it calls answers at once: no task
            return *r;
        }
        return async_handle(text).wait();
    }

    auto methods::_co_serve(tracked_ptr<detail::RpcMethodsState> s, http::request r, http::response_writer w) noexcept -> async::task<> {
        if (r.method() != "POST") {
            w.set_status(405).set_header(string("Allow"), string("POST"));
            co_return;
        }
        auto body = co_await r.async_text();
        if (!body) {
            w.set_status(400);
            co_return;
        }
        optional<string> out;
        if (auto now = detail::rpc_handle_sync(*s, *body)) {   // every method it calls answers at once: no task
            out = *now;
        } else {
            out = co_await detail::rpc_handle_text(s, *body, r.stop());
        }
        if (!out) {
            w.set_status(204);
            co_return;
        }
        w.set_header(string("Content-Type"), string("application/json"));
        w.write(*out);
    }
}

namespace sgcl::inline v1::net::jsonrpc {
    namespace detail {
        async::task<optional<json>> rpc_run(RpcCall c, async::stop_token stop) noexcept {
            expected<json, error> r = co_await c.entry.wait(c.params, stop);
            co_return rpc_answer(c, r);
        }
    }
}
