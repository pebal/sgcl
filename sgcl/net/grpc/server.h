//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/io/detail/bytes.h>
#include <sgcl/net/grpc/channel.h>
#include <sgcl/net/grpc/error.h>
#include <sgcl/net/grpc/health.h>
#include <sgcl/net/grpc/metadata.h>
#include <sgcl/net/grpc/detail/frame.h>
#include <sgcl/net/grpc/detail/message.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/http/server.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/tls.h>
#include <sgcl/net/family.h>
#include <sgcl/net/mixin/server.h>
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/event.h>
#include <sgcl/async/mutex.h>
#include <sgcl/async/select.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/function.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/bind.h>   // held: an empty handle's logic_error

#include <atomic>
#include <chrono>
#include <cstdint>
#include <type_traits>
#include <utility>

namespace sgcl::inline v1::net::grpc {
    class context;
    class server;

    namespace detail {
        struct ServerState;

        enum class Mode : uint8_t { native, web, web_text };

        // A call on the server: its request and response, its stop (the
        // deadline, the client's reset, the server's close), its metadata
        // both ways, the frames read and the writes, one at a time
        struct ServerCall {
            SGCL_INLINE_HOT ServerCall(const http::request& r, const http::response_writer& writer) noexcept
            : req(r), w(writer) {
            }

            tracked_ptr<ServerState> srv;
            http::request req;
            http::response_writer w;
            Mode mode = Mode::native;
            string method;
            async::stop_source stop;
            time_point deadline;
            grpc::metadata header_md;
            grpc::metadata trailer_md;
            bool client_gzip = false;     // grpc-accept-encoding has gzip
            bool compress_out = false;    // set_compress(true)
            size_t max_send = 0;

            io::reader body;
            Deframer deframer;
            TextDecoder text;
            bool body_ended = false;
            tracked_ptr<io::detail::CopyBlock> block;

            async::mutex write_lock;
            bool head_sent = false;
            bool ended = false;
            async::event finished;        // the handler's work done and the status written
            async::event body_done;       // the request's body no longer read by the call: the http handler may return

            // message_idle_timeout: whether a read waits inside a message (its
            // prefix taken), since when, and whether the watcher reset the stream
            bool watching = false;                  // the watcher started (the reading task's alone)
            std::atomic<bool> partial = {false};
            std::atomic<int64_t> read_since = {0};  // the clock's nanoseconds
            std::atomic<bool> stalled = {false};
            // the handler returned and the read of the requests was ended
            // (stop_requests): the read's failure is that stop's, not the
            // client's, and stops nothing of the call
            std::atomic<bool> requests_stopped = {false};
        };

        struct ContextAccess;
    }

    // What a handler gets with its call: the method, the request's
    // metadata, a stop token stopped at the call's deadline (grpc-timeout),
    // when the client cancels it or goes, and when the server closes; the
    // peer, the HTTP request under it (its TLS state, a middleware's user);
    // and the metadata the handler sends back, with the head and with the
    // status. A handle of one word: copies are the same call
    class context {
    public:
        // No call: operator bool is false; every other operation on it
        // throws std::logic_error (DESIGN 777, 782)
        context() noexcept = default;

        // "/pkg.Service/Method"
        SGCL_INLINE_HOT string method() const {
            return _held()->method;
        }

        SGCL_INLINE_HOT grpc::metadata metadata() const {
            return detail::MetadataAccess::from(_held()->req.headers());   // made when asked: most calls never look
        }

        SGCL_INLINE_HOT async::stop_token stop() const {
            return _held()->stop.token();
        }

        // The call's deadline, time_point() for none
        SGCL_INLINE_HOT time_point deadline() const {
            return _held()->deadline;
        }

        SGCL_INLINE_HOT endpoint peer() const {
            return _held()->req.remote_endpoint();
        }

        SGCL_INLINE_HOT http::request request() const {
            return _held()->req;
        }

        // Metadata sent with the response's head: before the first message
        // (later, it is dropped); a call that sends none sends it with the status
        SGCL_INLINE_HOT void set_header(const grpc::metadata& m) const {
            _held()->header_md = m;
        }

        // Metadata sent with the status
        SGCL_INLINE_HOT void set_trailer(const grpc::metadata& m) const {
            _held()->trailer_md = m;
        }

        // The responses gzip'd (grpc-encoding: gzip) when the client takes
        // gzip; before the first message
        SGCL_INLINE_HOT void set_compress(bool on) const {
            _held()->compress_out = on;
        }

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return (bool)_call;
        }

    private:
        friend struct detail::ContextAccess;

        SGCL_INLINE_HOT explicit context(const tracked_ptr<detail::ServerCall>& c) noexcept
        : _call(c) {
        }

        // The call, or std::logic_error for an empty handle (DESIGN 777, 782)
        SGCL_INLINE_HOT const tracked_ptr<detail::ServerCall>& _held() const {
            return io::detail::held(_call, "net::grpc::context");
        }

        tracked_ptr<detail::ServerCall> _call;
    };

    namespace detail {
        struct ContextAccess {
            SGCL_INLINE_HOT static context make(const tracked_ptr<ServerCall>& c) noexcept {
                return context(c);
            }
        };

        struct ServerState;   // src/net/grpc/server_state.h (the library's alone)

        // A message sent: framed, and flushed when `flush`; the error when
        // the call has ended, the message is over the limit, or the client is gone
        SGCL_API async::task<expected<void, error>> send_message(tracked_ptr<ServerCall> c, vector<byte> payload, bool flush) noexcept;

        // The status: in the trailer (HTTP/2's trailing fields, gRPC-Web's
        // frame), or in the head alone (Trailers-Only) when nothing was
        // sent; once, the later ones dropped
        SGCL_API async::task<> finish(tracked_ptr<ServerCall> c, expected<void, error> status) noexcept;

        // The next message of the request, nullopt at its end
        SGCL_API async::task<expected<optional<vector<byte>>, error>> next_request(tracked_ptr<ServerCall> c) noexcept;

        // The same, the body let go of at its end (body_done), whatever the end
        SGCL_API async::task<expected<vector<byte>, error>> only_request(tracked_ptr<ServerCall> c) noexcept;

        // The call stopped when its client resets the stream (Go's: the
        // request's context cancelled): the stream requests the call's stop
        // itself, no task waits for it
        SGCL_API void watch_reset(ServerCall& c);

        // The handler has returned: the requests it did not read are not
        // waited for. A read of the request's body still waiting is ended
        // (HTTP/2: the stream's reading stopped, the server resetting the
        // stream NO_ERROR after the response, RFC 9113 §8.1; HTTP/1.1: the
        // server answers and closes the connection), so that the reader of
        // the requests ends and the status goes out whether or not the
        // client ever sends again; a reader that ended before the body (the
        // handler's channel closed under a message) leaves the rest of the
        // body stopped too, never drained from a client that keeps its side
        // open. True when the reader had not ended: its error is then the
        // stop's, not the call's (DESIGN 1412)
        SGCL_API bool stop_requests(ServerCall& c);

        // What a handler's call gives, awaited when it is a task
        template<class R, class F, class... A>
        async::task<R> invoke_handler(F& f, A... a) {
            if constexpr (std::is_same_v<std::invoke_result_t<F&, A...>, async::task<R>>) {
                co_return co_await f(std::move(a)...);
            } else {
                co_return f(std::move(a)...);
            }
        }

        // A handler's or a check's exception (the one being caught): told to
        // the server's on_error, the call ended INTERNAL with a fixed text,
        // nothing of the exception's sent to the client (DESIGN 1244)
        SGCL_API error thrown_error(const ServerCall& c);

        // A message written under the write lock, not flushed: the error when
        // the call has ended or the message is over the limit
        SGCL_API expected<void, error> put_message(ServerCall& c, const vector<byte>& payload);

        // The responses a handler sends on its channel, written as they
        // come (all those waiting, then one flush)
        template<class Resp>
        async::task<expected<void, error>> pump_responses(tracked_ptr<ServerCall> c, async::channel<Resp> out) noexcept {
            while (auto m = co_await out.receive()) {
                expected<void, error> s;
                {
                    auto guard = co_await c->write_lock.scoped_lock();   // the messages waiting written under one lock, then one flush
                    s = put_message(*c, Message<Resp>::encode(*m));
                    while (s) {
                        auto more = out.try_receive();
                        if (!more) {
                            break;
                        }
                        s = put_message(*c, Message<Resp>::encode(*more));
                    }
                    if (s && !c->ended) {
                        auto f = co_await c->w.async_flush();
                        if (!f) {
                            c->stop.request_stop();
                            s = unexpected(error(code::cancelled, f.error().message()));
                        }
                    }
                }
                if (!s) {
                    out.close();   // the handler's next send fails: nobody receives
                    co_return unexpected(s.error());
                }
            }
            co_return expected<void, error>();
        }

        // The requests read into the handler's channel as they come, the
        // channel closed at their end; the error of a request that breaks
        template<class Req>
        async::task<expected<void, error>> read_requests(tracked_ptr<ServerCall> c, async::channel<Req> in) noexcept {
            for (;;) {
                auto m = co_await next_request(c);
                if (!m) {
                    in.close();
                    co_return unexpected(m.error());
                }
                if (!*m) {
                    break;
                }
                auto d = Message<Req>::decode(**m);
                if (!d) {
                    in.close();
                    c->stop.request_stop();
                    co_return unexpected(d.error());
                }
                bool sent = false;
                const async::stop_token stop = c->stop.token();
                co_await async::select(in.on_send(std::move(*d), [&] { sent = true; }), stop.on_stop([] {}));
                if (!sent) {
                    break;   // the handler closed it (what comes is not wanted), or the call stopped
                }
            }
            in.close();
            watch_reset(*c);
            co_return expected<void, error>();
        }

        template<class Req>
        async::task<expected<void, error>> pump_requests(tracked_ptr<ServerCall> c, async::channel<Req> in) noexcept {
            auto r = co_await read_requests<Req>(c, in);
            c->body_done.set();
            co_return r;
        }

        // The four kinds of call, run to the status
        template<class Req, class Resp, class F>
        async::task<> run_unary(tracked_ptr<ServerCall> c, F f) noexcept {
            expected<void, error> status;
            try {
                auto in = co_await only_request(c);
                if (!in) {
                    co_await finish(c, unexpected(in.error()));
                    co_return;
                }
                watch_reset(*c);
                auto req = Message<Req>::decode(*in);
                if (!req) {
                    co_await finish(c, unexpected(req.error()));
                    co_return;
                }
                expected<Resp, error> r = co_await invoke_handler<expected<Resp, error>>(f, ContextAccess::make(c), std::move(*req));
                if (r) {
                    auto s = co_await send_message(c, Message<Resp>::encode(*r), false);
                    status = s;
                } else {
                    status = unexpected(r.error());
                }
            } catch (...) {
                status = unexpected(thrown_error(*c));
            }
            co_await finish(c, std::move(status));
        }

        template<class Req, class Resp, class F>
        async::task<> run_server_streaming(tracked_ptr<ServerCall> c, F f) noexcept {
            expected<void, error> status;
            try {
                auto in = co_await only_request(c);
                if (!in) {
                    co_await finish(c, unexpected(in.error()));
                    co_return;
                }
                watch_reset(*c);
                auto req = Message<Req>::decode(*in);
                if (!req) {
                    co_await finish(c, unexpected(req.error()));
                    co_return;
                }
                async::channel<Resp> out(StreamRoom);
                auto pump = async::spawn(pump_responses<Resp>(c, out));
                expected<void, error> r;
                try {
                    r = co_await invoke_handler<expected<void, error>>(f, ContextAccess::make(c), std::move(*req), out);
                } catch (...) {
                    r = unexpected(thrown_error(*c));
                }
                out.close();
                auto p = co_await pump;
                status = !r ? r : p;
            } catch (...) {
                status = unexpected(thrown_error(*c));
            }
            co_await finish(c, std::move(status));
        }

        template<class Req, class Resp, class F>
        async::task<> run_client_streaming(tracked_ptr<ServerCall> c, F f) noexcept {
            expected<void, error> status;
            try {
                async::channel<Req> in(StreamRoom);
                auto reader = async::spawn(pump_requests<Req>(c, in));
                expected<Resp, error> r = unexpected(error(code::unknown, ""));
                try {
                    r = co_await invoke_handler<expected<Resp, error>>(f, ContextAccess::make(c), in);
                } catch (...) {
                    r = unexpected(thrown_error(*c));
                }
                in.close();
                const bool stopped = stop_requests(*c);   // the requests not read are not waited for (DESIGN 1412)
                auto rd = co_await reader;
                if (!stopped && !rd && (!r || rd.error().code() != code::cancelled)) {
                    status = unexpected(rd.error());   // a request that broke: its error, unless the handler answered before it
                } else if (!r) {
                    status = unexpected(r.error());
                } else {
                    status = co_await send_message(c, Message<Resp>::encode(*r), false);
                }
            } catch (...) {
                status = unexpected(thrown_error(*c));
            }
            co_await finish(c, std::move(status));
        }

        template<class Req, class Resp, class F>
        async::task<> run_bidi_streaming(tracked_ptr<ServerCall> c, F f) noexcept {
            expected<void, error> status;
            try {
                async::channel<Req> in(StreamRoom);
                async::channel<Resp> out(StreamRoom);
                auto reader = async::spawn(pump_requests<Req>(c, in));
                auto pump = async::spawn(pump_responses<Resp>(c, out));
                expected<void, error> r;
                try {
                    r = co_await invoke_handler<expected<void, error>>(f, ContextAccess::make(c), in, out);
                } catch (...) {
                    r = unexpected(thrown_error(*c));
                }
                in.close();
                out.close();
                auto p = co_await pump;
                const bool stopped = stop_requests(*c);   // the requests not read are not waited for (DESIGN 1412)
                auto rd = co_await reader;
                if (!r) {
                    status = r;
                } else if (!p) {
                    status = p;
                } else if (!stopped && !rd && rd.error().code() != code::cancelled) {
                    status = rd;
                }
            } catch (...) {
                status = unexpected(thrown_error(*c));
            }
            co_await finish(c, std::move(status));
        }
    }

    // A gRPC server, Go's grpc.Server: methods by their paths
    // ("/pkg.Service/Method") and the handler of each, of one of the four
    // kinds; the calls come over HTTP/2, by prior knowledge on a plain
    // address (h2c) or with TLS, and as gRPC-Web over HTTP/1.1 or 2. It is
    // also an http::handler, so that gRPC, gRPC-Web and REST share a port
    // and an http::server's middleware. A handler is a plain function or
    // one that returns a task; its error ends its call with it, an
    // exception with unknown. A handle of one word: copies are the same
    // server; what is set (methods, checks, health) is read by each call
    class server
    : public net::mixin::server<server> {
    public:
        using families = sgcl::families<net::family::server>;

        struct options {
            size_t max_receive = 4 * 1024 * 1024;     // a request's message larger is resource_exhausted
            size_t max_send = 0;                      // a response's message larger ends the call resource_exhausted; 0: no limit of its own (one of 4 GiB or more is refused whatever the setting)
            duration message_idle_timeout = std::chrono::seconds(60);   // a request's message begun whose next bytes do not come within it: its HTTP/2 stream reset, the call cancelled; zero: none
            bool health = false;                      // grpc.health.v1.Health served, "" serving
            bool reflection = false;                  // grpc.reflection.v1 and v1alpha served
            bool web = true;                          // gRPC-Web taken on the same paths
            uint32_t max_concurrent_streams = 0;      // the calls of one connection at once; 0: the HTTP server's (250)
            function<void(const string&)> on_error;   // a handler's or a check's exception (the call ended internal); a line on stderr by default
        };

        server()
        : server(options()) {
        }

        SGCL_API explicit server(const options& o);

        // A unary method: f(context, Req) gives expected<Resp, error>, or
        // a task of it
        template<class Req, class Resp, class F>
        void unary(const string& method, F f) const {
            _add(method, [f](tracked_ptr<detail::ServerCall> c) mutable {
                return detail::run_unary<Req, Resp>(c, f);
            });
        }

        // The server streams: f(context, Req, async::channel<Resp> out)
        // sends its responses on out and gives a task of expected<void, error>
        template<class Req, class Resp, class F>
        void server_streaming(const string& method, F f) const {
            _add(method, [f](tracked_ptr<detail::ServerCall> c) mutable {
                return detail::run_server_streaming<Req, Resp>(c, f);
            });
        }

        // The client streams: f(context, async::channel<Req> in) reads the
        // requests until in is closed, and gives a task of expected<Resp, error>
        template<class Req, class Resp, class F>
        void client_streaming(const string& method, F f) const {
            _add(method, [f](tracked_ptr<detail::ServerCall> c) mutable {
                return detail::run_client_streaming<Req, Resp>(c, f);
            });
        }

        // Both stream: f(context, async::channel<Req> in, async::channel<Resp> out)
        template<class Req, class Resp, class F>
        void bidi_streaming(const string& method, F f) const {
            _add(method, [f](tracked_ptr<detail::ServerCall> c) mutable {
                return detail::run_bidi_streaming<Req, Resp>(c, f);
            });
        }

        // A check before every handler, in the order added (authentication,
        // a quota): its error ends the call with it
        SGCL_API void use(function<async::task<expected<void, error>>(context)> check) const;

        // A file's descriptor (a FileDescriptorProto in the wire format) for
        // reflection: what the stubs of tools/sgcl_protoc.py --grpc add; a
        // file added twice is kept once
        SGCL_API void add_descriptor(const string& file, span<const byte> descriptor) const;

        // The health of a service as the health service tells it ("" the
        // server as a whole); its watchers told
        SGCL_API void set_serving_status(const string& service, health_status s) const;

        // Serves on the address: HTTP/2 by prior knowledge (h2c) and
        // HTTP/1.1 for gRPC-Web, until shutdown() or close()
        // (net::errc::server_closed then)
        // `serve(...)` on this thread (mixin::server), `co_await async_serve(...)` in a task
        async::task<expected<void, io::error>> async_serve(const string& address) const noexcept {
            return _http().async_serve(address);
        }

        // The connections of a listener the program made (a TLS listener's: h2 by ALPN)
        async::task<expected<void, io::error>> async_serve(const net::listener& l) const {
            return _http().async_serve(l);
        }

        // Over TLS, ALPN "h2" first
        // `serve_tls(...)` on this thread (mixin::server), `co_await async_serve_tls(...)` in a task
        async::task<expected<void, io::error>> async_serve_tls(const string& address, const net::tls::config& c) const noexcept {
            return _http().async_serve_tls(address, c);
        }

        // The server as an http::handler: the not_found of an http::server
        // that serves REST beside it, `web.not_found(grpc_server.handler())`,
        // or its routes `POST /pkg.Service/`
        SGCL_API http::handler handler() const;

        // Gracefully: the listeners closed, the calls in progress finished;
        // returns when they have
        // `shutdown()` on this thread (mixin::server), `co_await async_shutdown()` in a task
        SGCL_API async::task<> async_shutdown() const noexcept;

        // At once: every connection closed, every call's stop stopped
        SGCL_API void close() const;

        SGCL_INLINE_HOT friend bool operator==(const server& a, const server& b) noexcept {
            return a._state == b._state;
        }

    private:
        SGCL_API void _add(const string& method, function<async::task<>(tracked_ptr<detail::ServerCall>)> run) const;

        // The HTTP server of serve(): h2c, no body limit (a stream's
        // messages are bounded one by one), every request to the calls
        SGCL_API http::server _http() const;

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT server(sgcl::detail::FromWord, const tracked_ptr<detail::ServerState>& w) noexcept
        : _state(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::ServerState>& _handle_word() noexcept {
            return _state;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::ServerState>& _handle_word() const noexcept {
            return _state;
        }

        tracked_ptr<detail::ServerState> _state;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
#include <cstddef>
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::grpc::context) == 8);
    static_assert(alignof(sgcl::net::grpc::context) == 8);
    static_assert(sizeof(sgcl::net::grpc::server) == 8);
    static_assert(alignof(sgcl::net::grpc::server) == 8);
    static_assert(sizeof(sgcl::net::grpc::server::options) == 64);
    static_assert(alignof(sgcl::net::grpc::server::options) == 8);
    static_assert(sizeof(sgcl::net::grpc::detail::ServerCall) == 384);
    static_assert(alignof(sgcl::net::grpc::detail::ServerCall) == 8);
    static_assert(offsetof(sgcl::net::grpc::detail::ServerCall, srv) == 0);
    static_assert(offsetof(sgcl::net::grpc::detail::ServerCall, req) == 8);
    static_assert(offsetof(sgcl::net::grpc::detail::ServerCall, w) == 16);
    static_assert(offsetof(sgcl::net::grpc::detail::ServerCall, mode) == 24);
    static_assert(offsetof(sgcl::net::grpc::detail::ServerCall, method) == 32);
    static_assert(offsetof(sgcl::net::grpc::detail::ServerCall, stop) == 40);
    static_assert(offsetof(sgcl::net::grpc::detail::ServerCall, deadline) == 48);
    static_assert(offsetof(sgcl::net::grpc::detail::ServerCall, header_md) == 56);
    static_assert(offsetof(sgcl::net::grpc::detail::ServerCall, trailer_md) == 80);
    static_assert(offsetof(sgcl::net::grpc::detail::ServerCall, client_gzip) == 104);
    static_assert(offsetof(sgcl::net::grpc::detail::ServerCall, compress_out) == 105);
    static_assert(offsetof(sgcl::net::grpc::detail::ServerCall, max_send) == 112);
    static_assert(offsetof(sgcl::net::grpc::detail::ServerCall, body) == 120);
    static_assert(offsetof(sgcl::net::grpc::detail::ServerCall, deframer) == 144);
    static_assert(offsetof(sgcl::net::grpc::detail::ServerCall, text) == 296);
    static_assert(offsetof(sgcl::net::grpc::detail::ServerCall, body_ended) == 312);
    static_assert(offsetof(sgcl::net::grpc::detail::ServerCall, block) == 320);
    static_assert(offsetof(sgcl::net::grpc::detail::ServerCall, write_lock) == 328);
    static_assert(offsetof(sgcl::net::grpc::detail::ServerCall, head_sent) == 336);
    static_assert(offsetof(sgcl::net::grpc::detail::ServerCall, ended) == 337);
    static_assert(offsetof(sgcl::net::grpc::detail::ServerCall, finished) == 344);
    static_assert(offsetof(sgcl::net::grpc::detail::ServerCall, body_done) == 352);
    static_assert(offsetof(sgcl::net::grpc::detail::ServerCall, watching) == 360);
    static_assert(offsetof(sgcl::net::grpc::detail::ServerCall, partial) == 361);
    static_assert(offsetof(sgcl::net::grpc::detail::ServerCall, read_since) == 368);
    static_assert(offsetof(sgcl::net::grpc::detail::ServerCall, stalled) == 376);
    static_assert(offsetof(sgcl::net::grpc::detail::ServerCall, requests_stopped) == 377);
}
#pragma GCC diagnostic pop
#endif
// ABI layout end
