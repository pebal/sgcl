//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/grpc/channel.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/io/detail/bytes.h>
#include <sgcl/io/error.h>
#include <sgcl/net/grpc/detail/frame.h>
#include <sgcl/net/grpc/error.h>
#include <sgcl/net/grpc/metadata.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/http/proxy.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/url.h>

#include <sgcl/net/grpc/channel.h>
#include <src/net/grpc/channel_state.h>
#include <src/net/http/detail/client_use.h>
#include <src/async/wake_walk.h>
#include <atomic>
#include <mutex>
#include <string_view>

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>

namespace sgcl::inline v1::net::grpc {
    namespace detail {
        error transport_error(const CallCore& c, const io::error& e) {
            if (c.send_failed.load(std::memory_order_acquire)) {   // written on the body's task (RequestStream)
                return *c.send_error;
            }
            if (c.stop.stop_requested()) {
                if (c.deadline != time_point() && sgcl::clock::now() >= c.deadline) {
                    return error(code::deadline_exceeded, "context deadline exceeded");
                }
                return error(code::cancelled, "context canceled");
            }
            return error(code::unavailable, e.message());
        }

        void end_call(CallCore& c, expected<void, error> status) {
            if (c.status) {
                return;
            }
            if (!status && c.send_failed.load(std::memory_order_acquire)) {
                status = unexpected(*c.send_error);
            }
            c.status = std::move(status);
            if (c.registered) {
                c.ch->leave(c.id);
                c.registered = false;
            }
            c.headed.set();
            c.done.set();
        }

        void close_body(CallCore& c) {
            if (c.resp) {
                c.resp->close();
            }
        }

        expected<void, error> status_of(const http::headers& h) {
            if (!h.contains("grpc-status")) {
                return unexpected(error(code::internal, "the server's response has no grpc-status"));
            }
            const string status_text = h.get("grpc-status");
            std::string_view s = status_text.as_string_view();
            int n = 0;
            if (s.empty() || s.size() > 3) {
                return unexpected(error(code::internal, "a grpc-status that is not a number"));
            }
            for (char ch : s) {
                if (ch < '0' || ch > '9') {
                    return unexpected(error(code::internal, "a grpc-status that is not a number"));
                }
                n = n * 10 + (ch - '0');
            }
            if (n == 0) {
                return expected<void, error>();
            }
            vector<byte> details;
            if (h.contains("grpc-status-details-bin")) {
                if (auto d = decode_binary(h.get("grpc-status-details-bin").as_string_view())) {
                    details = std::move(*d);
                }
            }
            const code c = n <= 16 ? code(n) : code::unknown;
            return unexpected(error(c, decode_message(h.get("grpc-message").as_string_view()), details));
        }

        expected<tracked_ptr<CallCore>, error> begin_call(const tracked_ptr<ChannelState>& ch, const call_options& o) {
            tracked_ptr<CallCore> c = make_tracked<CallCore>();
            c->ch = ch;
            c->stop = o.stop.stop_possible() ? async::stop_source(o.stop) : async::stop_source();
            c->compress = o.compress;
            c->web = ch->web;
            c->deframer.set_limit(ch->max_receive);
            if (!ch->enter(c->id, c->stop)) {
                return unexpected(error(code::cancelled, "grpc: the channel is closed"));
            }
            c->registered = true;
            duration t = o.timeout > duration::zero() ? o.timeout : ch->timeout;
            if (t > duration::zero() && t != duration::max()) {
                c->deadline = sgcl::clock::now() + t;
                c->stop.stop_after(t);
            }
            return c;
        }

        http::request make_request(const CallCore& c, const string& method, const call_options& o, std::string_view authorization) {
            http::request r("POST", string::concat(c.ch->base.as_string_view(), method.as_string_view()));
            r.set_header("content-type", c.web ? "application/grpc-web+proto" : "application/grpc");
            if (c.web) {
                r.set_header("x-grpc-web", "1");
                r.set_header("accept", "application/grpc-web+proto");
            } else {
                r.set_header("te", "trailers");
            }
            r.set_header("user-agent", UserAgent);
            r.set_header("grpc-accept-encoding", "gzip, identity");
            r.set_header("accept-encoding", "identity");
            if (c.compress) {
                r.set_header("grpc-encoding", "gzip");
            }
            if (c.deadline != time_point()) {
                r.set_header("grpc-timeout", encode_timeout(c.deadline - sgcl::clock::now()));
            }
            MetadataAccess::into(c.ch->md, r.headers());
            MetadataAccess::into(o.metadata, r.headers());
            if (!authorization.empty()) {
                // the request's secret, never a field (DESIGN 1033): the
                // HEADERS bytes that carry it zeroed once written, never
                // indexed by HPACK (RFC 7541 7.1.3); taken away once the
                // call's head is answered (open_call)
                r.set_authorization(authorization);
            }
            r.set_stop(c.stop.token());
            return r;
        }

        async::task<bool> open_call(tracked_ptr<CallCore> c, http::request r) noexcept {
            auto sent = http::detail::send_with(c->ch->cfg, http::detail::ClientAccess::pool(c->ch->client), r);
            if (!sent) {
                r.set_authorization(string_view());
                end_call(*c, unexpected(error(code::cancelled, "grpc: the channel is closed")));
                co_return false;
            }
            auto resp = co_await std::move(*sent);
            r.set_authorization(string_view());   // sent (or failed): the request's copy zeroed now, not when collected
            if (!resp) {
                end_call(*c, unexpected(transport_error(*c, resp.error())));
                co_return false;
            }
            c->resp = *resp;
            const auto& h = resp->headers();
            if (resp->status() != 200) {
                c->head_fields = h;
                (void)resp->close();
                end_call(*c, unexpected(error(code_of_http(resp->status()), string::concat("unexpected HTTP status ", std::to_string(resp->status())))));
                co_return false;
            }
            const string type_text = h.get("content-type");
            std::string_view type = type_text.as_string_view();
            const std::string_view want = c->web ? "application/grpc-web" : "application/grpc";
            if (type.substr(0, want.size()) != want || (type.size() > want.size() && type[want.size()] != '+' && type[want.size()] != ';')) {
                (void)resp->close();
                end_call(*c, unexpected(error(code::unknown, string::concat("a response of content-type ", type))));
                co_return false;
            }
            const string coding_text = h.get("grpc-encoding");
            std::string_view coding = coding_text.as_string_view();
            if (!coding.empty() && coding != "identity" && coding != "gzip") {
                (void)resp->close();
                end_call(*c, unexpected(error(code::internal, string::concat("a response in grpc-encoding ", coding))));
                co_return false;
            }
            c->deframer.set_gzip(coding == "gzip");
            c->head_fields = h;
            if (h.contains("grpc-status")) {   // Trailers-Only
                c->trailer_fields = h;
                (void)resp->close();
                end_call(*c, status_of(h));
                co_return false;
            }
            c->body = resp->body();
            c->opened = true;
            c->headed.set();
            co_return true;
        }

        async::task<expected<optional<vector<byte>>, error>> next_message(tracked_ptr<CallCore> c) noexcept {
            for (;;) {
                auto f = c->deframer.next();
                if (!f) {
                    close_body(*c);
                    c->stop.request_stop();   // the stream reset: nothing more is read
                    co_return unexpected(f.error());
                }
                if (*f) {
                    if ((*f)->flags & FlagTrailer) {
                        if (!c->web) {
                            co_return unexpected(error(code::internal, "a frame with the trailer flag outside gRPC-Web"));
                        }
                        auto t = parse_web_trailer((*f)->payload);
                        if (!t) {
                            co_return unexpected(error(code::internal, "a gRPC-Web trailer that does not parse"));
                        }
                        c->web_trailer = std::move(*t);
                        continue;
                    }
                    if (c->web_trailer) {
                        co_return unexpected(error(code::internal, "a message after the gRPC-Web trailer"));
                    }
                    co_return optional<vector<byte>>(std::move((*f)->payload));
                }
                if (c->body_ended) {
                    if (c->deframer.pending()) {
                        co_return unexpected(error(code::internal, "the response ended in the middle of a message"));
                    }
                    co_return optional<vector<byte>>();
                }
                if (auto direct = c->deframer.room(); !direct.empty()) {   // the rest of a payload: read straight into it
                    auto n = co_await c->body.async_read(direct);
                    if (!n) {
                        co_return unexpected(transport_error(*c, n.error()));
                    }
                    if (*n == 0) {
                        c->body_ended = true;
                        continue;
                    }
                    c->deframer.taken(*n);
                    continue;
                }
                if (!c->block) {
                    c->block = make_tracked<io::detail::CopyBlock>();
                }
                slice<byte> room(c->block, c->block->data(), c->block->size());
                auto n = co_await c->body.async_read(room);
                if (!n) {
                    co_return unexpected(transport_error(*c, n.error()));
                }
                if (*n == 0) {
                    c->body_ended = true;
                    continue;
                }
                c->deframer.feed(room.first(*n));
            }
        }

        expected<void, error> final_status(CallCore& c) {
            const http::headers t = c.web ? (c.web_trailer ? *c.web_trailer : http::headers()) : c.resp->trailers();
            c.trailer_fields = t;
            if (c.web && !c.web_trailer) {
                return unexpected(error(code::internal, "a gRPC-Web response without its trailer"));
            }
            return status_of(t);
        }

        async::task<expected<crypto::secret_text, error>> call_credentials(tracked_ptr<ChannelState> ch) noexcept {
            if (ch->credentials && ch->plaintext && !ch->credentials_over_plaintext) {
                co_return unexpected(error(code::unauthenticated, "credentials on a channel without TLS (options::credentials_over_plaintext)"));
            }
            if (!ch->credentials) {
                co_return crypto::secret_text();
            }
            co_return co_await ch->credentials();
        }

        bool channel_has_credentials(const tracked_ptr<ChannelState>& ch) noexcept {
            return bool(ch->credentials);
        }

        size_t channel_max_send(const tracked_ptr<ChannelState>& ch) noexcept {
            return ch->max_send;
        }

        void set_framed_body(http::request& r, const vector<byte>& payload, bool gzip) {
            r.set_body(frame(payload, gzip));
        }

        string channel_base(const string& target, bool& tls) {
            auto u = net::url::parse(target);
            if (!u || (u->scheme().as_string_view() != "http" && u->scheme().as_string_view() != "https") || u->host().empty()) {
                throw invalid_argument("grpc::channel: the target is not http://host:port or https://host:port");
            }
            const string path_text = u->path();
            std::string_view path = path_text.as_string_view();
            if (!path.empty() && path != "/") {
                throw invalid_argument("grpc::channel: a target with a path (the methods are the paths)");
            }
            tls = u->scheme().as_string_view() == "https";
            std::string_view t = target.as_string_view();
            while (!t.empty() && t.back() == '/') {
                t.remove_suffix(1);
            }
            return string(t);
        }
    }

    channel::channel(const string& target, const options& o)
    : _state(make_tracked<detail::ChannelState>()) {
        bool tls = false;
        _state->base = detail::channel_base(target, tls);
        _state->web = o.web;
        _state->timeout = o.timeout;
        _state->md = o.metadata;
        _state->credentials = o.credentials;
        _state->plaintext = !tls;
        _state->credentials_over_plaintext = o.credentials_over_plaintext;
        _state->max_receive = o.max_receive;
        _state->max_send = o.max_send;
        http::client c = o.client ? *o.client : http::client();
        if (!o.client) {
            c.proxy = http::proxy();   // a proxy of the environment would take h2c as HTTP/1.1
            c.tls = o.tls;
        }
        c.http2 = true;
        c.h2c = !tls && !o.web;
        c.decompress = false;
        c.follow_redirects = false;
        _state->cfg = http::detail::ClientAccess::settings(c);
        c.credentials.reset();   // the settings hold them, closed by close()
        _state->client = c;
    }

    void channel::close() const {
        detail::ChannelState& s = *_held();   // an empty handle: logic_error here
        vector<pair<uint64_t, async::stop_source>> live;
        {
            std::lock_guard lock(s.m);
            s.closed = true;
            live = s.live;
        }
        // One walk (DESIGN 1130, 1145): a call's stop wakes the task that
        // watches it (the HTTP client's CancelWatch, a select on the stop),
        // and a wake whose start of the workers is refused (rule 5 of
        // async) throws once the stop's own walk is done; every call is
        // stopped and the idle connections closed all the same, the first
        // error thrown after them. It stopped at the first, and the later
        // calls went on past the channel's close
        async::detail::WakeWalk walk;
        for (auto& l : live) {
            walk([&l] { l.second.request_stop(); });
        }
        s.client.close_idle_connections();   // noexcept: its wakes quiet (DESIGN 1130)
        // the client's credentials zeroed, at once or by the call copying
        // them beside this, and the pool's spaces answered with them dropped
        // (RULES 3.17, DESIGN 1101's form)
        http::detail::close_settings(*http::detail::ClientAccess::pool(s.client), *s.cfg);
        walk.rethrow();
    }
}
