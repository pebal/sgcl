//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/grpc/server.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/select.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/function.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/encoding/protobuf.h>
#include <sgcl/io/detail/bytes.h>
#include <sgcl/io/error.h>
#include <sgcl/net/grpc/detail/frame.h>
#include <sgcl/net/grpc/error.h>
#include <sgcl/net/grpc/health.h>
#include <sgcl/net/grpc/metadata.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/http/server.h>
#include <src/net/http/detail/h2/error.h>

#include <sgcl/net/grpc/server.h>
#include <src/net/grpc/detail/reflection.h>
#include <src/net/http/request_state.h>
#include <src/net/grpc/server_state.h>
#include <src/net/detail/thrown.h>
#include <sgcl/core/detail/text_checks.h>
#include <atomic>
#include <exception>
#include <mutex>
#include <set>
#include <string>
#include <string_view>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <utility>

namespace sgcl::inline v1::net::grpc {
    namespace detail {
        void head(ServerCall& c) {
            if (c.head_sent) {
                return;
            }
            c.head_sent = true;
            c.w.set_status(200);
            auto& h = c.w.headers();
            h.set("content-type", content_type_of(c.mode));
            h.set("grpc-accept-encoding", "gzip, identity");
            if (c.compress_out && c.client_gzip) {
                h.set("grpc-encoding", "gzip");
            }
            MetadataAccess::into(c.header_md, h);
        }

        async::task<expected<void, error>> send_message(tracked_ptr<ServerCall> c, vector<byte> payload, bool flush) noexcept {
            auto guard = co_await c->write_lock.scoped_lock();
            if (c->ended) {
                co_return unexpected(error(code::cancelled, "the call has ended"));
            }
            if (const uint64_t limit = send_limit(c->max_send); payload.size() > limit) {
                co_return unexpected(error(code::resource_exhausted, string::concat("a response of ", std::to_string(payload.size()), " bytes, over the limit of ", std::to_string(limit))));
            }
            head(*c);
            put(*c, frame(payload, c->compress_out && c->client_gzip));
            if (flush) {
                auto f = co_await c->w.async_flush();
                if (!f) {
                    c->stop.request_stop();
                    co_return unexpected(error(code::cancelled, f.error().message()));
                }
            }
            co_return expected<void, error>();
        }

        // The call's deadline passed and stopped it (read_error's rule)
        bool stopped_by_deadline(const ServerCall& c) noexcept {
            return c.stop.stop_requested() && c.deadline != time_point() && sgcl::clock::now() >= c.deadline;
        }

        async::task<> finish(tracked_ptr<ServerCall> c, expected<void, error> status) noexcept {
            auto guard = co_await c->write_lock.scoped_lock();
            if (c->ended) {
                co_return;
            }
            c->ended = true;
            // A call stopped after its deadline passed ends with
            // deadline_exceeded, whatever ended it after that stop: a
            // handler that returns at the stop and the server's own watcher
            // wake together, and the status never depends on which takes
            // this lock first (package 1412, round 3). A call whose status
            // went out before the deadline keeps it: its finish wrote it
            // before the stop. The rule looks at when the status is written,
            // not when the handler returned: a handler that returned before
            // the deadline, its call's end still waiting on the pump of its
            // answers or on its reader of the requests, ends
            // deadline_exceeded once the deadline stops it (round 4)
            if (stopped_by_deadline(*c)) {
                status = unexpected(error(code::deadline_exceeded, "the deadline passed"));
            }
            http::headers t;
            if (status) {
                t.set("grpc-status", "0");
            } else {
                const auto& e = status.error();
                t.set("grpc-status", string(std::to_string(int(e.code()))));
                if (!e.description().empty()) {
                    t.set("grpc-message", encode_message(e.description().as_string_view()));
                }
                auto details = e.details();
                if (!details.empty()) {
                    t.set("grpc-status-details-bin", encoding::base64::raw_standard.encode(details));
                }
            }
            MetadataAccess::into(c->trailer_md, t);
            if (c->mode == Mode::native) {
                if (!c->head_sent) {   // Trailers-Only
                    head(*c);
                    for (auto f : t) {
                        c->w.headers().add(f.first, f.second);
                    }
                } else {
                    for (auto f : t) {
                        c->w.trailers().add(f.first, f.second);
                    }
                }
            } else {
                head(*c);
                put(*c, web_trailer(t));
            }
            c->finished.set();
        }

        error read_error(const ServerCall& c, const io::error& e) {
            if (c.requests_stopped.load(std::memory_order_seq_cst)) {
                return error(code::cancelled, "the handler returned before the requests' end");
            }
            if (c.stalled.load()) {
                return error(code::cancelled, "a request's message stalled past message_idle_timeout");
            }
            if (stopped_by_deadline(c)) {
                return error(code::deadline_exceeded, "the deadline passed");
            }
            if (c.stop.stop_requested()) {
                return error(code::cancelled, "the call was cancelled");
            }
            return error(code::internal, e.message());
        }

        async::task<> watch_stall(tracked_ptr<ServerCall> c, duration idle) noexcept {
            const int64_t limit = std::chrono::nanoseconds(idle).count();
            const async::stop_token stop = c->stop.token();
            for (;;) {
                co_await async::select(c->body_done.on_set([] {}), stop.on_stop([] {}), async::timeout(idle / 2, [] {}));
                if (c->body_done.is_set() || stop.stop_requested()) {
                    co_return;
                }
                if (c->partial.load() && stall_clock() - c->read_since.load() >= limit) {
                    c->stalled.store(true);
                    c->stop.request_stop();
                    auto impl = http::detail::RequestAccess::impl(c->req);
                    if (impl->body) {
                        if (auto st = impl->body->h2_stream()) {
                            st->owner->reset(st->id, http::detail::h2::ErrorCode::cancel);
                        }
                    }
                    co_return;
                }
            }
        }

        void before_read(const tracked_ptr<ServerCall>& c) {
            const duration idle = c->srv ? c->srv->message_idle_timeout : duration::zero();
            if (idle <= duration::zero()) {
                return;
            }
            const bool inside = c->deframer.pending() || c->text.pending();
            if (inside) {
                c->read_since.store(stall_clock());
            }
            c->partial.store(inside);
            if (inside && !c->watching) {
                c->watching = true;
                auto impl = http::detail::RequestAccess::impl(c->req);
                if (impl->body && impl->body->h2_stream()) {
                    async::go(watch_stall(c, idle));
                }
            }
        }

        async::task<expected<optional<vector<byte>>, error>> next_request(tracked_ptr<ServerCall> c) noexcept {
            vector<byte> decoded;
            for (;;) {
                auto f = c->deframer.next();
                if (!f) {
                    co_return unexpected(f.error());
                }
                if (*f) {
                    if ((*f)->flags & FlagTrailer) {
                        co_return unexpected(error(code::internal, "a frame with the trailer flag in a request"));
                    }
                    co_return optional<vector<byte>>(std::move((*f)->payload));
                }
                if (c->body_ended) {
                    if (c->deframer.pending() || c->text.pending()) {
                        co_return unexpected(error(code::internal, "the request ended in the middle of a message"));
                    }
                    co_return optional<vector<byte>>();
                }
                if (c->mode != Mode::web_text) {
                    if (auto direct = c->deframer.room(); !direct.empty()) {   // the rest of a payload: read straight into it
                        before_read(c);
                        auto n = co_await c->body.async_read(direct);
                        after_read(*c);
                        if (!n) {
                            if (!c->requests_stopped.load(std::memory_order_seq_cst)) {
                                c->stop.request_stop();
                            }
                            co_return unexpected(read_error(*c, n.error()));
                        }
                        if (*n == 0) {
                            c->body_ended = true;
                        } else {
                            c->deframer.taken(*n);
                        }
                        continue;
                    }
                }
                if (!c->block) {
                    c->block = make_tracked<io::detail::CopyBlock>();
                }
                slice<byte> room(c->block, c->block->data(), c->block->size());
                before_read(c);
                auto n = co_await c->body.async_read(room);
                after_read(*c);
                if (!n) {
                    if (!c->requests_stopped.load(std::memory_order_seq_cst)) {
                        c->stop.request_stop();
                    }
                    co_return unexpected(read_error(*c, n.error()));
                }
                if (*n == 0) {
                    c->body_ended = true;
                    continue;
                }
                if (c->mode == Mode::web_text) {
                    decoded.clear();
                    if (!c->text.feed(room.first(*n), decoded)) {
                        co_return unexpected(error(code::internal, "a gRPC-Web text body that is not base64"));
                    }
                    c->deframer.feed(decoded);
                } else {
                    c->deframer.feed(room.first(*n));
                }
            }
        }

        async::task<expected<vector<byte>, error>> read_only_request(tracked_ptr<ServerCall> c) noexcept {
            auto first = co_await next_request(c);
            if (!first) {
                co_return unexpected(first.error());
            }
            if (!*first) {
                co_return unexpected(error(code::internal, "a call without its request message"));
            }
            auto second = co_await next_request(c);
            if (!second) {
                co_return unexpected(second.error());
            }
            if (*second) {
                co_return unexpected(error(code::internal, "a call with more than one request message"));
            }
            co_return std::move(**first);
        }

        async::task<expected<vector<byte>, error>> only_request(tracked_ptr<ServerCall> c) noexcept {
            auto r = co_await read_only_request(c);
            c->body_done.set();
            co_return r;
        }

        void watch_reset(ServerCall& c) {
            auto impl = http::detail::RequestAccess::impl(c.req);
            if (!impl->body) {
                return;
            }
            if (auto st = impl->body->h2_stream()) {
                st->stop_on_reset(c.stop);
            }
        }

        bool stop_requests(ServerCall& c) {
            const auto& body = http::detail::RequestAccess::impl(c.req)->body;
            if (c.body_done.is_set()) {
                // The reader has ended, and nothing of it waits; but it may
                // have ended before the body did (the handler's channel
                // closed under a message it could not take), and the rest of
                // the body is not waited for either: HTTP/1.1's server would
                // otherwise drain it from a client that keeps its side open
                if (body && !body->done()) {
                    body->stop_read();
                }
                return false;
            }
            c.requests_stopped.store(true, std::memory_order_seq_cst);   // before the stop: the read it ends sees it
            if (body) {
                body->stop_read();
            }
            return true;
        }

        error thrown_error(const ServerCall& c) {
            const function<void(const string&)> none = {};
            net::detail::tell_error(c.srv ? c.srv->on_error : none, "grpc",
                                    net::detail::thrown_text(string::concat("a handler or a check of ", sgcl::detail::escape_controls(c.method.as_string_view())), std::current_exception()));   // the method's name the peer's text (RULES 4 "Errors")
            return error(code::internal, "internal error");
        }

        expected<void, error> put_message(ServerCall& c, const vector<byte>& payload) {
            if (c.ended) {
                return unexpected(error(code::cancelled, "the call has ended"));
            }
            if (const uint64_t limit = send_limit(c.max_send); payload.size() > limit) {
                return unexpected(error(code::resource_exhausted, string::concat("a response of ", std::to_string(payload.size()), " bytes, over the limit of ", std::to_string(limit))));
            }
            head(c);
            put(c, frame(payload, c.compress_out && c.client_gzip));
            return expected<void, error>();
        }

        async::task<> serve_call(tracked_ptr<ServerState> s, http::request req, http::response_writer w) noexcept {
            if (req.method().as_string_view() != "POST") {
                w.set_status(405);
                w.headers().set("allow", "POST");
                co_return;
            }
            const string type_text = req.header("content-type");
            const std::string_view type = type_text.as_string_view();
            auto starts = [&](std::string_view p) {
                return type.substr(0, p.size()) == p && (type.size() == p.size() || type[p.size()] == '+' || type[p.size()] == ';');
            };
            Mode mode;
            if (starts("application/grpc-web-text")) {
                mode = Mode::web_text;
            } else if (starts("application/grpc-web")) {
                mode = Mode::web;
            } else if (starts("application/grpc")) {
                mode = Mode::native;
            } else {
                w.set_status(415);
                co_return;
            }
            if (mode != Mode::native && !s->web) {
                w.set_status(415);
                co_return;
            }
            tracked_ptr<ServerCall> c = make_tracked<ServerCall>(req, w);
            c->mode = mode;
            c->srv = s;
            {
                // the path as it came (:path, or HTTP/1.1's origin-form), its query left out
                const auto& target = http::detail::RequestAccess::impl(req)->target;
                std::string_view t = target.empty() ? std::string_view() : target.as_string_view();
                c->method = !t.empty() && t[0] == '/' ? string(t.substr(0, t.find('?'))) : req.url().path();
            }
            c->max_send = s->max_send;
            c->stop = async::stop_source(req.stop());
            c->deframer.set_limit(s->max_receive);
            c->body = req.body();
            // the messages are timed by message_idle_timeout and a bidi
            // call's client may be quiet between them: the HTTP server's
            // body_idle_timeout is not this stream's
            if (const auto& b = http::detail::RequestAccess::impl(req)->body; b && b->h2_stream()) {
                b->h2_stream()->exempt_from_idle();
            }
            {
                const string t = req.header("grpc-timeout");
                if (!t.empty()) {
                    if (auto d = parse_timeout(t.as_string_view())) {
                        c->deadline = sgcl::clock::now() + *d;
                        c->stop.stop_after(*d);
                    }
                }
            }
            {
                const string accept = req.header("grpc-accept-encoding");
                c->client_gzip = accept.as_string_view().find("gzip") != std::string_view::npos;
            }
            {
                const string coding = req.header("grpc-encoding");
                if (!coding.empty() && coding.as_string_view() != "identity" && coding.as_string_view() != "gzip") {
                    co_await finish(c, unexpected(error(code::unimplemented, string::concat("grpc-encoding ", coding.as_string_view(), " is not supported"))));
                    co_return;
                }
                c->deframer.set_gzip(coding.as_string_view() == "gzip");
            }
            auto m = s->find(c->method);
            if (!m) {
                co_await finish(c, unexpected(error(code::unimplemented, string::concat("unknown method ", c->method.as_string_view()))));
                co_return;
            }
            tracked_ptr<ServerState::Checks> checks;
            {
                std::lock_guard lock(s->m);
                checks = s->checks;
            }
            for (size_t k = 0; checks && k < checks->size(); ++k) {
                auto& check = (*checks)[k];
                expected<void, error> r;
                try {
                    r = co_await check(ContextAccess::make(c));
                } catch (...) {
                    r = unexpected(thrown_error(*c));
                }
                if (!r) {
                    co_await finish(c, std::move(r));
                    co_return;
                }
            }
            if (c->deadline == time_point()) {
                // no deadline to write for the handler: it runs in this task
                // (a spawn and a wake fewer a call); a cancel or the server's
                // close reaches it through its context, and nothing is written then
                co_await m->run(c);
                co_return;
            }
            auto running = async::spawn(m->run(c));
            const async::stop_token stop = c->stop.token();
            co_await async::select(c->finished.on_set([] {}), stop.on_stop([] {}));
            if (!c->finished.is_set()) {
                if (c->deadline != time_point() && sgcl::clock::now() >= c->deadline) {
                    co_await finish(c, unexpected(error(code::deadline_exceeded, "the deadline passed")));
                } else {
                    co_await finish(c, unexpected(error(code::cancelled, "the call was cancelled")));
                }
                // the body is the HTTP server's once this handler returns: a
                // read of the call's still in progress is ended first, as at
                // a handler's return (DESIGN 1412), and awaited
                (void)stop_requests(*c);
                co_await c->body_done;
            }
        }

        async::task<expected<HealthCheckResponse, error>> health_check(tracked_ptr<ServerState> s, HealthCheckRequest r) {
            std::lock_guard lock(s->m);
            auto it = s->health.find(r.service);
            if (it == s->health.end()) {
                co_return unexpected(error(code::not_found, string::concat("unknown service ", r.service.as_string_view())));
            }
            HealthCheckResponse out;
            out.status = it->second;
            co_return out;
        }

        async::task<expected<void, error>> health_watch(tracked_ptr<ServerState> s, context ctx, HealthCheckRequest r, async::channel<HealthCheckResponse> out) {
            optional<health_status> last;
            for (;;) {
                health_status now;
                tracked_ptr<async::detail::ChannelState<void>> changed;
                {
                    std::lock_guard lock(s->m);
                    auto it = s->health.find(r.service);
                    now = it == s->health.end() ? health_status::service_unknown : it->second;
                    changed = s->health_changed;
                }
                if (!last || *last != now) {
                    HealthCheckResponse m;
                    m.status = now;
                    if (!co_await out.send(m)) {
                        co_return expected<void, error>();
                    }
                    last = now;
                }
                bool stopped = false;
                co_await async::select(changed->on_receive([] {}), ctx.stop().on_stop([&] { stopped = true; }));
                if (stopped || ctx.stop().stop_requested()) {
                    co_return expected<void, error>();
                }
            }
        }

        ReflectionResponse reflect(ServerState& s, const ReflectionRequest& q) {
            ReflectionResponse a;
            a.valid_host = q.host;
            a.original_request = q;
            vector<pair<string, vector<byte>>> files;
            vector<string> services;
            {
                std::lock_guard lock(s.m);
                files = s.files;
                std::set<std::string> names;
                for (auto& m : s.methods) {
                    std::string_view p = m.first.as_string_view();
                    if (p.size() > 1 && p[0] == '/') {
                        p.remove_prefix(1);
                        names.insert(std::string(p.substr(0, p.find('/'))));
                    }
                }
                for (auto& n : names) {
                    services.push_back(string(std::string_view(n)));
                }
            }
            auto not_found = [&](std::string_view what) {
                ReflectionError e;
                e.error_code = int32_t(code::not_found);
                e.error_message = string(what);
                a.error_response = e;
            };
            if (q.list_services) {
                ReflectionServices l;
                for (auto& n : services) {
                    ReflectionService one;
                    one.name = n;
                    l.service.push_back(one);
                }
                a.list_services_response = l;
                return a;
            }
            // a file and every file it imports, each once
            auto with_imports = [&](size_t first) {
                ReflectionFiles out;
                vector<size_t> todo;
                vector<bool> sent(files.size(), false);
                todo.push_back(first);
                while (!todo.empty()) {
                    size_t i = todo.back();
                    todo.pop_back();
                    if (sent[i]) {
                        continue;
                    }
                    sent[i] = true;
                    out.file_descriptor_proto.push_back(files[i].second);
                    auto parsed = encoding::protobuf::decode<DescFile>(files[i].second);
                    if (!parsed) {
                        continue;
                    }
                    for (auto& dep : parsed->dependency) {
                        for (size_t k = 0; k < files.size(); ++k) {
                            if (files[k].first == dep && !sent[k]) {
                                todo.push_back(k);
                            }
                        }
                    }
                }
                a.file_descriptor_response = out;
            };
            if (q.file_by_filename) {
                for (size_t i = 0; i < files.size(); ++i) {
                    if (files[i].first == *q.file_by_filename) {
                        with_imports(i);
                        return a;
                    }
                }
                not_found(string::concat("file not found: ", q.file_by_filename->as_string_view()).as_string_view());
                return a;
            }
            if (q.file_containing_symbol) {
                for (size_t i = 0; i < files.size(); ++i) {
                    auto parsed = encoding::protobuf::decode<DescFile>(files[i].second);
                    if (parsed && declares(*parsed, q.file_containing_symbol->as_string_view())) {
                        with_imports(i);
                        return a;
                    }
                }
                not_found(string::concat("symbol not found: ", q.file_containing_symbol->as_string_view()).as_string_view());
                return a;
            }
            if (q.file_containing_extension || q.all_extension_numbers_of_type) {
                not_found("extensions are not served");
                return a;
            }
            ReflectionError e;
            e.error_code = int32_t(code::invalid_argument);
            e.error_message = "an empty reflection request";
            a.error_response = e;
            return a;
        }

        async::task<expected<void, error>> reflection(tracked_ptr<ServerState> s, async::channel<ReflectionRequest> in, async::channel<ReflectionResponse> out) {
            while (auto q = co_await in.receive()) {
                if (!co_await out.send(reflect(*s, *q))) {
                    break;
                }
            }
            co_return expected<void, error>();
        }
    }

    server::server(const options& o)
    : _state(make_tracked<detail::ServerState>()) {
        {
            // the calls: what the HTTP server's routes leave, set once here,
            // before any serve (a registration after it is a logic_error,
            // DESIGN 1144), not by each serve
            auto s = _state;
            _state->http.not_found([s](http::request r, http::response_writer w) -> async::task<> {
                return detail::serve_call(s, std::move(r), std::move(w));
            });
        }
        _state->max_receive = o.max_receive;
        _state->max_send = o.max_send;
        _state->message_idle_timeout = o.message_idle_timeout;
        _state->web = o.web;
        _state->max_concurrent_streams = o.max_concurrent_streams;
        _state->on_error = o.on_error;
        if (o.health) {
            _state->health.insert_or_assign(string(), health_status::serving);
            auto s = _state;
            unary<detail::HealthCheckRequest, detail::HealthCheckResponse>(detail::HealthCheck, [s](context, detail::HealthCheckRequest r) {
                return detail::health_check(s, std::move(r));
            });
            server_streaming<detail::HealthCheckRequest, detail::HealthCheckResponse>(detail::HealthWatch, [s](context ctx, detail::HealthCheckRequest r, async::channel<detail::HealthCheckResponse> out) {
                return detail::health_watch(s, ctx, std::move(r), out);
            });
        }
        if (o.reflection) {
            auto s = _state;
            auto f = [s](context, async::channel<detail::ReflectionRequest> in, async::channel<detail::ReflectionResponse> out) {
                return detail::reflection(s, in, out);
            };
            bidi_streaming<detail::ReflectionRequest, detail::ReflectionResponse>(detail::ReflectionV1, f);
            bidi_streaming<detail::ReflectionRequest, detail::ReflectionResponse>(detail::ReflectionV1Alpha, f);
        }
    }

    void server::use(function<async::task<expected<void, error>>(context)> check) const {
        std::lock_guard lock(_state->m);
        tracked_ptr<detail::ServerState::Checks> next = make_tracked<detail::ServerState::Checks>();
        if (_state->checks) {
            *next = *_state->checks;
        }
        next->push_back(std::move(check));
        _state->checks = next;
    }

    void server::add_descriptor(const string& file, span<const byte> descriptor) const {
        std::lock_guard lock(_state->m);
        for (auto& f : _state->files) {
            if (f.first == file) {
                return;
            }
        }
        vector<byte> bytes(descriptor.size());
        if (!descriptor.empty()) {
            sgcl::detail::copy_bytes(bytes.data(), descriptor.data(), descriptor.size());
        }
        _state->files.push_back(pair<string, vector<byte>>(file, std::move(bytes)));
    }

    void server::set_serving_status(const string& service, health_status s) const {
        tracked_ptr<async::detail::ChannelState<void>> old;
        {
            std::lock_guard lock(_state->m);
            _state->health.insert_or_assign(service, s);
            old = _state->health_changed;
            _state->health_changed = make_tracked<async::detail::ChannelState<void>>();
        }
        old->close();
    }

    auto server::handler() const -> http::handler {
        auto s = _state;
        return http::handler([s](http::request r, http::response_writer w) -> async::task<> {
            return detail::serve_call(s, std::move(r), std::move(w));
        });
    }

    async::task<> server::async_shutdown() const noexcept {
        return _state->http.async_shutdown();
    }

    void server::close() const {
        _state->http.close();
    }

    void server::_add(const string& method, function<async::task<>(tracked_ptr<detail::ServerCall>)> run) const {
        if (method.empty() || method.as_string_view()[0] != '/') {
            throw invalid_argument("grpc::server: a method's path is /package.Service/Method");
        }
        tracked_ptr<detail::ServerMethod> m = make_tracked<detail::ServerMethod>();
        m->run = std::move(run);
        std::lock_guard lock(_state->m);
        _state->methods.insert_or_assign(method, m);
    }

    auto server::_http() const -> http::server {
        http::server h = _state->http;
        h.h2c = true;
        h.http2 = true;
        h.max_body_bytes = 0;
        h.read_timeout = duration::zero();
        h.write_timeout = duration::zero();
        if (_state->max_concurrent_streams) {
            h.max_concurrent_streams = _state->max_concurrent_streams;
        }
        return h;
    }
}
