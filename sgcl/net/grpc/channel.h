//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/clock.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/io/detail/bytes.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/io/reader.h>
#include <sgcl/net/grpc/error.h>
#include <sgcl/net/grpc/metadata.h>
#include <sgcl/net/grpc/detail/frame.h>
#include <sgcl/net/grpc/detail/message.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response.h>
#include <sgcl/net/tls.h>
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/event.h>
#include <sgcl/async/select.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/function.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/io/detail/bind.h>   // held: an empty handle's logic_error

#include <atomic>
#include <cstdint>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::net::grpc {
    // How one call goes: its timeout (sent as grpc-timeout; the call ends
    // deadline_exceeded on this side when it passes, whatever the server
    // does), its stop (a stop cancels it: its HTTP/2 stream reset, the
    // call ends cancelled), its metadata, and whether its requests go
    // gzip'd. The forms without it take its defaults: the channel's
    // timeout, no stop, no metadata of its own, no compression
    struct call_options {
        duration timeout = duration::zero();     // zero: the channel's; duration::max(): none
        async::stop_token stop;
        grpc::metadata metadata;
        bool compress = false;
    };

    template<class Req, class Resp>
    class client_call;

    class channel;

    namespace detail {
        inline constexpr size_t StreamRoom = 8;    // the messages a call's channels hold before a send waits

        // A channel's state: where it goes, its HTTP client, its defaults,
        // and the calls in progress, which close() stops
        struct ChannelState;   // src/net/grpc/channel_state.h (the library's alone)

        // A call's state below its types: the exchange, the frames read,
        // the end
        struct CallCore {
            tracked_ptr<ChannelState> ch;
            async::stop_source stop;
            uint64_t id = 0;
            bool registered = false;
            time_point deadline;                  // time_point() for none
            bool compress = false;
            std::atomic<bool> send_failed{false}; // send_error (below) written: stored with release after it, loaded with acquire before it is read
            optional<http::response> resp;        // once the head came
            io::reader body;
            bool opened = false;                  // the head came, the body is being read
            tracked_ptr<io::detail::CopyBlock> block;   // the reads of the body, made at the first
            Deframer deframer;
            bool web = false;
            bool body_ended = false;
            optional<http::headers> web_trailer;  // gRPC-Web: the trailer frame, once read
            http::headers head_fields;            // the response's head and trailer as they came: their metadata made when asked
            http::headers trailer_fields;         // read elsewhere only after done
            optional<error> send_error;           // what the request's side failed with (a message too large), written by the body's task
            optional<expected<void, error>> status;   // end_call's, on the call's task; read elsewhere only after done, or after headed without opened
            async::event headed;                  // the head came, or the call ended without one
            async::event done;                    // the call ended: status set
            async::event drain;                   // finish() asked: the responses no one reads are dropped
        };

        // The call's end: its status, its stop let go of, its waiters woken
        SGCL_API void end_call(CallCore& c, expected<void, error> status);

        // The response's body given up (the stream reset by the call's stop)
        SGCL_API void close_body(CallCore& c);

        // A call begun: its stop (a child of the caller's, with the
        // deadline), registered with the channel
        SGCL_API expected<tracked_ptr<CallCore>, error> begin_call(const tracked_ptr<ChannelState>& ch, const call_options& o);

        // The HTTP request of a call: its path, the protocol's fields, the
        // channel's metadata and the call's, and the credentials' value of
        // authorization when there is one
        SGCL_API http::request make_request(const CallCore& c, const string& method, const call_options& o, std::string_view authorization);

        // The exchange sent and its head read: false when the call ended
        // there (its status set: an error, or a Trailers-Only response)
        SGCL_API async::task<bool> open_call(tracked_ptr<CallCore> c, http::request r) noexcept;

        // The next message of the response, nullopt at its end (the status
        // then read from the trailer); the error ends the call
        SGCL_API async::task<expected<optional<vector<byte>>, error>> next_message(tracked_ptr<CallCore> c) noexcept;

        // The status at the end of the body: the trailer's (HTTP/2's, or
        // gRPC-Web's frame)
        SGCL_API expected<void, error> final_status(CallCore& c);

        // The credentials of the channel for a call: the value of its
        // authorization field (empty: none) in wiping storage, which the call
        // drops once its request is made (RULES 3.17, DESIGN 1017); over a
        // connection without TLS they are not asked for, nor sent, unless the
        // options allow it (grpc-go refuses per-call credentials that require
        // transport security on an insecure connection the same way)
        SGCL_API async::task<expected<crypto::secret_text, error>> call_credentials(tracked_ptr<ChannelState> ch) noexcept;

        // What a call of a template reads of the channel (its state the
        // library's alone, DESIGN 571)
        SGCL_API bool channel_has_credentials(const tracked_ptr<ChannelState>& ch) noexcept;

        SGCL_API size_t channel_max_send(const tracked_ptr<ChannelState>& ch) noexcept;

        // The request's body, the payload framed (frame()): made in the
        // library's frame, never a call's, so that no view of the payload's
        // buffer is left in a coroutine frame (an unoptimized build gives the
        // span a slot of its own there, which a long call's frame kept with
        // the request's bytes: DESIGN 1664)
        SGCL_API void set_framed_body(http::request& r, const vector<byte>& payload, bool gzip);

        // A unary call: one request, one response
        template<class Req, class Resp>
        async::task<expected<Resp, error>> unary_call(tracked_ptr<ChannelState> ch, string method, Req request, call_options o) noexcept {
            auto begun = begin_call(ch, o);
            if (!begun) {
                co_return unexpected(begun.error());
            }
            tracked_ptr<CallCore> c = *begun;
            expected<crypto::secret_text, error> creds = crypto::secret_text();
            if (channel_has_credentials(ch)) {   // a frame of its own only when there is something to ask
                creds = co_await call_credentials(ch);
            }
            if (!creds) {
                end_call(*c, unexpected(creds.error()));
                co_return unexpected(creds.error());
            }
            vector<byte> payload = Message<Req>::encode(request);
            if (const uint64_t limit = send_limit(channel_max_send(ch)); payload.size() > limit) {
                error e(code::resource_exhausted, string::concat("a request of ", std::to_string(payload.size()), " bytes, over the limit of ", std::to_string(limit)));
                end_call(*c, unexpected(e));
                co_return unexpected(e);
            }
            http::request r = make_request(*c, method, o, creds->as_string_view());
            creds = crypto::secret_text();   // zeroed: the request's field is the wire's (DESIGN 761 1.4)
            set_framed_body(r, payload, c->compress);
            if (!co_await open_call(c, r)) {
                if (*c->status) {
                    co_return unexpected(error(code::internal, "the server sent no response"));
                }
                co_return unexpected(c->status->error());
            }
            optional<Resp> got;
            for (;;) {
                auto m = co_await next_message(c);
                if (!m) {
                    end_call(*c, unexpected(m.error()));
                    co_return unexpected(m.error());
                }
                if (!*m) {
                    break;
                }
                if (got) {
                    error e(code::internal, "a unary call answered with more than one message");
                    close_body(*c);
                    c->stop.request_stop();
                    end_call(*c, unexpected(e));
                    co_return unexpected(e);
                }
                auto d = Message<Resp>::decode(**m);
                if (!d) {
                    close_body(*c);
                    c->stop.request_stop();
                    end_call(*c, unexpected(d.error()));
                    co_return unexpected(d.error());
                }
                got.emplace(std::move(*d));
            }
            auto st = final_status(*c);
            end_call(*c, st);
            if (!st) {
                co_return unexpected(st.error());
            }
            if (!got) {
                co_return unexpected(error(code::internal, "the server sent no response"));
            }
            co_return std::move(*got);
        }

        // A streaming call's state of its types: the channels of its two directions
        template<class Req, class Resp>
        struct StreamCall {
            tracked_ptr<CallCore> core;
            async::channel<Req> requests{StreamRoom};
            async::channel<Resp> responses{StreamRoom};
        };

        // The request's body of a streaming call: each request taken off
        // the channel as the HTTP/2 stream has room, framed; the end of the
        // channel the end of the body. The HTTP client closes it once, at
        // every end of its exchange (http::detail::RequestAccess::
        // set_close_body: by the task that read it, when it is done with
        // it): a message framed and not read out (a stream reset, the
        // server's early status) is given back then, not left to the sweep
        // (DESIGN 1412)
        template<class Req>
        class RequestStream {
        public:
            using families = sgcl::families<io::family::closer,
                                            io::family::reader>;

            SGCL_INLINE_HOT RequestStream(const tracked_ptr<CallCore>& core, const async::channel<Req>& requests) noexcept
            : _core(core), _requests(requests) {
            }

            expected<size_t, io::error> read(span<byte> out) {
                return _read_into(out).wait();   // the caller's memory, lent to the read it waits for (DESIGN 825 point 2)
            }

            async::task<expected<size_t, io::error>> async_read(slice<byte> out) noexcept {
                return _read_into(std::move(out));   // the frame holds the slice, its owner with it
            }

            // The exchange done with the body: the message framed and not
            // read out given back; a read after it is io::errc::closed. On
            // the task that read it (never beside a read)
            expected<void, io::error> close() noexcept {
                _closed = true;
                _pending.let_go();
                return {};
            }

        private:
            template<class B>
            async::task<expected<size_t, io::error>> _read_into(B out) noexcept {
                if (_closed) {
                    co_return unexpected(io::error(io::errc::closed, "read", "grpc"));
                }
                while (_pending.empty()) {
                    auto m = co_await _requests.receive();
                    if (!m || _core->done.is_set()) {
                        co_return size_t(0);   // a request taken after the call's end is dropped, never framed
                    }
                    vector<byte> payload = Message<Req>::encode(*m);
                    const uint64_t limit = send_limit(channel_max_send(_core->ch));
                    if (payload.size() > limit) {
                        _core->send_error = error(code::resource_exhausted, string::concat("a request of ", std::to_string(payload.size()), " bytes, over the limit of ", std::to_string(limit)));
                        _core->send_failed.store(true, std::memory_order_release);   // the call's task reads send_error after this (end_call, transport_error)
                        co_return unexpected(io::error(std::make_error_code(std::errc::message_size), "write", "grpc"));
                    }
                    _pending.assign(payload, _core->compress);
                }
                co_return _pending.take(span<byte>(out.data(), out.size()));
            }

            tracked_ptr<CallCore> _core;
            async::channel<Req> _requests;
            // plain: counted (DESIGN 1402, 1412): one request framed, at most the channel's max_send and its prefix, given back
            // once it is read out into the stream's body (sent), and when the client closes the body at its exchange's end (a
            // stream reset in the middle of a message, the server's early status); GrpcWire_Tests.
            // ARequestStreamGivesBackEachMessageOnceRead, GrpcDroppedPlain.ACallEndedInsideAMessageGivesItBack
            PendingFrame _pending;
            bool _closed = false;
        };

        enum class StreamKind : uint8_t { server, client, bidi };

        // A streaming call run to its end: the exchange, the responses into
        // their channel (dropped once finish() asked), the status
        template<class Req, class Resp>
        async::task<> run_stream(tracked_ptr<StreamCall<Req, Resp>> call, string method, call_options o, optional<Req> first, StreamKind kind) noexcept {
            tracked_ptr<CallCore> c = call->core;
            auto fail = [&](const error& e) {
                end_call(*c, unexpected(e));
                call->requests.close();
                call->responses.close();
            };
            auto creds = co_await call_credentials(c->ch);
            if (!creds) {
                fail(creds.error());
                co_return;
            }
            http::request r = make_request(*c, method, o, creds->as_string_view());
            creds = crypto::secret_text();   // zeroed: the request's field is the wire's (DESIGN 761 1.4)
            if (kind == StreamKind::server) {
                vector<byte> payload = Message<Req>::encode(*first);
                if (const uint64_t limit = send_limit(channel_max_send(c->ch)); payload.size() > limit) {
                    fail(error(code::resource_exhausted, string::concat("a request of ", std::to_string(payload.size()), " bytes, over the limit of ", std::to_string(limit))));
                    co_return;
                }
                set_framed_body(r, payload, c->compress);
                call->requests.close();
            } else {
                if (c->web) {
                    fail(error(code::unimplemented, "gRPC-Web has no client streaming"));
                    co_return;
                }
                r.set_body(io::reader(make_tracked<RequestStream<Req>>(c, call->requests)));
                http::detail::RequestAccess::set_duplex(r);
                http::detail::RequestAccess::set_close_body(r);   // the message pending given back at the exchange's end
            }
            if (!co_await open_call(c, r)) {
                call->requests.close();
                call->responses.close();
                co_return;
            }
            for (;;) {
                auto m = co_await next_message(c);
                if (!m) {
                    fail(m.error());
                    co_return;
                }
                if (!*m) {
                    break;
                }
                auto d = Message<Resp>::decode(**m);
                if (!d) {
                    close_body(*c);
                    c->stop.request_stop();
                    fail(d.error());
                    co_return;
                }
                if (!c->drain.is_set() && !call->responses.try_send(std::move(*d))) {   // room: no select, the usual case
                    co_await async::select(call->responses.on_send(std::move(*d)), c->drain.on_set([] {}));
                }
            }
            end_call(*c, final_status(*c));
            call->requests.close();
            call->responses.close();
        }

        struct ClientCallAccess;
    }

    // A streaming call in progress, its two directions as channels of
    // messages: the program sends its requests on requests() and closes it
    // to end its side (a call that streams the server's side alone has sent
    // its one request, and its requests() is closed already), and receives
    // the responses on responses(), which the call closes at its end. Then
    // finish() gives the status. A handle of one word: copies are the same
    // call. A call dropped without finish() runs to its end on its own (the
    // responses no one reads hold it, as an unread channel holds its sender)
    template<class Req, class Resp>
    class client_call {
    public:
        // No call: operator bool is false; every other operation on it
        // throws std::logic_error (DESIGN 777, 782)
        client_call() noexcept = default;

        // Where the program sends its requests; closed by close() (the end
        // of its side), or by the call when it ends first
        SGCL_INLINE_HOT async::channel<Req> requests() const {
            return _held()->requests;
        }

        // The server's messages in their order; closed at the end
        SGCL_INLINE_HOT async::channel<Resp> responses() const {
            return _held()->responses;
        }

        // The metadata of the response's head, once it came; the call's
        // error when it ended without one
        // `header()` on this thread, `co_await async_header()` in a task
        SGCL_INLINE_HOT expected<grpc::metadata, error> header() const {
            return async_header().wait();
        }

        async::task<expected<grpc::metadata, error>> async_header() const {
            return _header(_held()->core);
        }

        // The end: OK, or the error the call ended with. The responses not
        // read by then are dropped, so that the call's end does not wait
        // for a reader
        // `finish()` on this thread, `co_await async_finish()` in a task
        SGCL_INLINE_HOT expected<void, error> finish() const {
            return async_finish().wait();
        }

        async::task<expected<void, error>> async_finish() const {
            return _finish(_held()->core);
        }

        // A call that streams the client's side: the one response and the
        // end (the requests' channel closed first, when it is still open)
        // `response()` on this thread, `co_await async_response()` in a task
        SGCL_INLINE_HOT expected<Resp, error> response() const {
            return async_response().wait();
        }

        async::task<expected<Resp, error>> async_response() const {
            return _response(_held());
        }

        // The metadata of the trailer, once the call ended; empty before
        // (the call's task writes the trailer before done.set(), which this
        // reads first)
        SGCL_INLINE_HOT grpc::metadata trailer() const {
            const detail::CallCore& core = *_held()->core;
            if (!core.done.is_set()) {
                return grpc::metadata();
            }
            return detail::MetadataAccess::from(core.trailer_fields);
        }

        // The call cancelled: its stream reset, its status cancelled
        SGCL_INLINE_HOT void cancel() const {
            _held()->core->stop.request_stop();
        }

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return (bool)_call;
        }

    private:
        friend struct detail::ClientCallAccess;

        SGCL_INLINE_HOT explicit client_call(const tracked_ptr<detail::StreamCall<Req, Resp>>& call) noexcept
        : _call(call) {
        }

        // The call, or std::logic_error for an empty handle (DESIGN 777, 782)
        SGCL_INLINE_HOT const tracked_ptr<detail::StreamCall<Req, Resp>>& _held() const {
            return io::detail::held(_call, "net::grpc::client_call");
        }

        // `opened` first: set before the head's headed.set(), it stays; the
        // status is read only when the call ended without a head, where
        // end_call wrote it before its set (a call with a head may end at
        // any time on the call's task: its status is finish()'s, after done)
        static async::task<expected<grpc::metadata, error>> _header(tracked_ptr<detail::CallCore> c) noexcept {
            co_await c->headed;
            if (!c->opened && c->status && !*c->status) {
                co_return unexpected(c->status->error());
            }
            co_return detail::MetadataAccess::from(c->head_fields);
        }

        static async::task<expected<void, error>> _finish(tracked_ptr<detail::CallCore> c) noexcept {
            c->drain.set();
            co_await c->done;
            co_return *c->status;
        }

        static async::task<expected<Resp, error>> _response(tracked_ptr<detail::StreamCall<Req, Resp>> call) noexcept {
            call->requests.close();
            auto r = co_await call->responses.receive();
            auto st = co_await _finish(call->core);
            if (!st) {
                co_return unexpected(st.error());
            }
            if (!r) {
                co_return unexpected(error(code::internal, "the server sent no response"));
            }
            co_return std::move(*r);
        }

        tracked_ptr<detail::StreamCall<Req, Resp>> _call;
    };

    namespace detail {
        struct ClientCallAccess {
            template<class Req, class Resp>
            static client_call<Req, Resp> make(const tracked_ptr<StreamCall<Req, Resp>>& call) noexcept {
                return client_call<Req, Resp>(call);
            }
        };

        // A streaming call started: its state made, its run on the
        // scheduler; a call that cannot begin (the channel closed) ended at once
        template<class Req, class Resp>
        client_call<Req, Resp> start_stream(const tracked_ptr<ChannelState>& ch, const string& method, const call_options& o, optional<Req> first, StreamKind kind) {
            tracked_ptr<StreamCall<Req, Resp>> call = make_tracked<StreamCall<Req, Resp>>();
            auto begun = begin_call(ch, o);
            if (!begun) {
                call->core = make_tracked<CallCore>();
                call->core->ch = ch;
                end_call(*call->core, unexpected(begun.error()));
                call->requests.close();
                call->responses.close();
                return ClientCallAccess::make(call);
            }
            call->core = *begun;
            async::go(run_stream<Req, Resp>(call, method, o, std::move(first), kind));
            return ClientCallAccess::make(call);
        }
    }

    // A client's way to one server, Go's grpc.ClientConn: its calls share
    // the HTTP/2 connections of one http::client (TLS with ALPN "h2" for an
    // https:// target, HTTP/2 by prior knowledge, h2c, for http://), made
    // again after one is lost. The four kinds of call are channel's
    // methods; the stubs tools/sgcl_protoc.py --grpc writes call them with
    // the methods' paths and types. A handle of one word: copies are the
    // same channel.
    class channel {
    public:
        struct options {
            net::tls::config tls;                         // https://: the roots, a client certificate, the server's name
            duration timeout = duration::zero();          // a call's when it has none of its own; zero: none
            grpc::metadata metadata;                      // sent with every call; nothing secret (a token goes by credentials)
            function<async::task<expected<crypto::secret_text, error>>()> credentials;   // run before every call: the value of its authorization field ("Bearer <token>"), empty for none, zeroed once the request is made; its error ends the call. The value goes as the HTTP request's Authorization secret, never a field (http::request::set_authorization): the HEADERS bytes that carry it are zeroed once written and the request's copy once the call's head is answered (DESIGN 1033)
            bool credentials_over_plaintext = false;      // the credentials run and sent on an http:// target too; by default such a call fails unauthenticated, nothing sent
            size_t max_receive = 4 * 1024 * 1024;         // a response's message larger is resource_exhausted (gRPC's default)
            size_t max_send = 0;                          // a request's message larger is resource_exhausted; 0: no limit of its own (one of 4 GiB or more is refused whatever the setting)
            bool web = false;                             // gRPC-Web (application/grpc-web+proto) over HTTP/1.1 or 2: unary and server streaming
            optional<http::client> client;                // the HTTP client under the calls (a dial of its own); a fresh one
        };

        // No channel: operator bool is false, == compares; every other
        // operation on it throws std::logic_error (DESIGN 777, 782)
        channel() noexcept = default;

        // A channel to the target with the default options;
        // invalid_argument for a target that is not http://host:port or
        // https://host:port
        explicit channel(const string& target)
        : channel(target, options()) {
        }

        SGCL_API channel(const string& target, const options& o);

        // A unary call: the request, its response or the error
        // `call(...)` on this thread, `co_await async_call(...)` in a task
        template<class Req, class Resp>
        expected<Resp, error> call(const string& method, const Req& request, const call_options& o = {}) const {
            return detail::unary_call<Req, Resp>(_held(), method, request, o).wait();
        }

        template<class Req, class Resp>
        async::task<expected<Resp, error>> async_call(const string& method, const Req& request, const call_options& o = {}) const {
            return detail::unary_call<Req, Resp>(_held(), method, request, o);
        }

        // The server streams: the request sent, the responses on the call's channel
        template<class Req, class Resp>
        client_call<Req, Resp> server_stream(const string& method, const Req& request, const call_options& o = {}) const {
            return detail::start_stream<Req, Resp>(_held(), method, o, optional<Req>(request), detail::StreamKind::server);
        }

        // The client streams: the requests sent on the call's channel, then
        // response() for the one response
        template<class Req, class Resp>
        client_call<Req, Resp> client_stream(const string& method, const call_options& o = {}) const {
            return detail::start_stream<Req, Resp>(_held(), method, o, nullopt, detail::StreamKind::client);
        }

        // Both stream, at once
        template<class Req, class Resp>
        client_call<Req, Resp> bidi_stream(const string& method, const call_options& o = {}) const {
            return detail::start_stream<Req, Resp>(_held(), method, o, nullopt, detail::StreamKind::bidi);
        }

        // The calls in progress cancelled, the idle connections closed; a
        // call after it ends cancelled at once
        SGCL_API void close() const;

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return (bool)_state;
        }

        SGCL_INLINE_HOT friend bool operator==(const channel& a, const channel& b) noexcept {
            return a._state == b._state;
        }

    private:
        // The state, or std::logic_error for an empty handle (DESIGN 777, 782)
        SGCL_INLINE_HOT const tracked_ptr<detail::ChannelState>& _held() const {
            return io::detail::held(_state, "net::grpc::channel");
        }

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT channel(sgcl::detail::FromWord, const tracked_ptr<detail::ChannelState>& w) noexcept
        : _state(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::ChannelState>& _handle_word() noexcept {
            return _state;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::ChannelState>& _handle_word() const noexcept {
            return _state;
        }

        tracked_ptr<detail::ChannelState> _state;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
#include <cstddef>
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::grpc::call_options) == 48);
    static_assert(alignof(sgcl::net::grpc::call_options) == 8);
    static_assert(sizeof(sgcl::net::grpc::channel) == 8);
    static_assert(alignof(sgcl::net::grpc::channel) == 8);
    static_assert(sizeof(sgcl::net::grpc::channel::options) == 1520);
    static_assert(alignof(sgcl::net::grpc::channel::options) == 8);
    static_assert(sizeof(sgcl::net::grpc::detail::CallCore) == 472);
    static_assert(alignof(sgcl::net::grpc::detail::CallCore) == 8);
    static_assert(offsetof(sgcl::net::grpc::detail::CallCore, ch) == 0);
    static_assert(offsetof(sgcl::net::grpc::detail::CallCore, stop) == 8);
    static_assert(offsetof(sgcl::net::grpc::detail::CallCore, id) == 16);
    static_assert(offsetof(sgcl::net::grpc::detail::CallCore, registered) == 24);
    static_assert(offsetof(sgcl::net::grpc::detail::CallCore, deadline) == 32);
    static_assert(offsetof(sgcl::net::grpc::detail::CallCore, compress) == 40);
    static_assert(offsetof(sgcl::net::grpc::detail::CallCore, send_failed) == 41);
    static_assert(offsetof(sgcl::net::grpc::detail::CallCore, resp) == 48);
    static_assert(offsetof(sgcl::net::grpc::detail::CallCore, body) == 64);
    static_assert(offsetof(sgcl::net::grpc::detail::CallCore, opened) == 88);
    static_assert(offsetof(sgcl::net::grpc::detail::CallCore, block) == 96);
    static_assert(offsetof(sgcl::net::grpc::detail::CallCore, deframer) == 104);
    static_assert(offsetof(sgcl::net::grpc::detail::CallCore, web) == 256);
    static_assert(offsetof(sgcl::net::grpc::detail::CallCore, body_ended) == 257);
    static_assert(offsetof(sgcl::net::grpc::detail::CallCore, web_trailer) == 264);
    static_assert(offsetof(sgcl::net::grpc::detail::CallCore, head_fields) == 296);
    static_assert(offsetof(sgcl::net::grpc::detail::CallCore, trailer_fields) == 320);
    static_assert(offsetof(sgcl::net::grpc::detail::CallCore, send_error) == 344);
    static_assert(offsetof(sgcl::net::grpc::detail::CallCore, status) == 392);
    static_assert(offsetof(sgcl::net::grpc::detail::CallCore, headed) == 448);
    static_assert(offsetof(sgcl::net::grpc::detail::CallCore, done) == 456);
    static_assert(offsetof(sgcl::net::grpc::detail::CallCore, drain) == 464);
}
#pragma GCC diagnostic pop
#endif
// ABI layout end
