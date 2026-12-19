//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/pop3/client.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/text_checks.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/error.h>
#include <sgcl/net/pop3/error.h>
#include <sgcl/net/pop3/types.h>
#include <sgcl/net/socket.h>
#include <sgcl/net/tls.h>

#include <sgcl/net/pop3/client.h>
#include <sgcl/net/url.h>
#include <src/net/detail/scram_end.h>
#include <src/net/detail/secret_base64.h>
#include <src/net/detail/secret_text.h>
#include <sgcl/async/select.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/net/sasl.h>
#include <src/net/pop3/detail/wire.h>
#include <src/net/connection_state.h>
#include <src/net/pop3/client_state.h>
#include <algorithm>
#include <vector>
#include <src/net/detail/url_text.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::net::pop3 {
    namespace detail {
        time_point pop3_deadline(const Pop3ClientState& s) noexcept {
            return s.timeout > duration::zero() ? net::detail::no_deadline_at_max(sgcl::clock::now() + s.timeout) : time_point();
        }

        io::error pop3_broken(const Pop3ClientState& s) noexcept {
            return io::error(io::errc::closed, "pop3", s.server);
        }

        async::task<expected<Pop3Reply, io::error>> pop3_reply(tracked_ptr<Pop3ClientState> s, const char* op) noexcept {
            tracked_ptr<Pop3Wire> w = s->wire;
            w->c.set_read_deadline(pop3_deadline(*s));
            // rules-lint: ok empty across every wait: assigned once a whole reply line (at most MaxReplyLine, 4 096 bytes) is buffered, no wait after it
            std::string line;
            for (;;) {
                bool too_long = false;
                if (w->take_line(line, MaxReplyLine, too_long)) {
                    break;
                }
                if (too_long) {
                    s->broken = true;
                    co_return unexpected(pop3_error(errc::malformed_response, string::concat("pop3 ", op), string("a reply line too long")));
                }
                expected<size_t, io::error> r = size_t(0);
                for (;;) {   // the read without a frame of its own (net's try_read)
                    auto t = w->try_fill();
                    if (t.done) {
                        r = std::move(t.result);
                        break;
                    }
                    if (t.slow) {
                        r = co_await w->fill();
                        break;
                    }
                    if (auto ready = co_await t.ready; !ready) {
                        r = net::detail::fail(ready);
                        break;
                    }
                }
                if (!r) {
                    s->broken = true;
                    co_return unexpected(io::error(r.error().code(), string::concat("pop3 ", op), s->server));
                }
                if (*r == 0) {
                    s->broken = true;
                    co_return unexpected(io::error(io::errc::unexpected_eof, string::concat("pop3 ", op), s->server));
                }
            }
            Pop3Reply rep;
            std::string_view v = line;
            if (v.substr(0, 3) == "+OK") {
                rep.ok = true;
                v.remove_prefix(3);
            } else if (v.substr(0, 4) == "-ERR") {
                v.remove_prefix(4);
            } else if (v.substr(0, 1) == "+") {
                rep.ok = true;
                rep.challenge = true;
                v.remove_prefix(1);
            } else {
                s->broken = true;
                co_return unexpected(pop3_error(errc::malformed_response, string::concat("pop3 ", op), string(line)));
            }
            if (!v.empty() && v.front() == ' ') {
                v.remove_prefix(1);
            }
            rep.text = std::string(v);
            co_return rep;
        }

        async::task<expected<std::string, io::error>> pop3_body(tracked_ptr<Pop3ClientState> s, const char* op) noexcept {
            tracked_ptr<Pop3Wire> w = s->wire;
            w->c.set_read_deadline(pop3_deadline(*s));
            // rules-lint: ok empty across every wait: assigned once the whole body is buffered (the wire's buffer holds it as it comes), no wait after it
            std::string out;
            for (;;) {
                bool too_long = false;
                if (w->take_multiline(out, too_long, MaxMessage)) {
                    co_return out;
                }
                if (too_long) {
                    s->broken = true;
                    co_return unexpected(pop3_error(errc::malformed_response, string::concat("pop3 ", op), string("a response too long")));
                }
                expected<size_t, io::error> r = size_t(0);
                for (;;) {   // the read without a frame of its own (net's try_read)
                    auto t = w->try_fill();
                    if (t.done) {
                        r = std::move(t.result);
                        break;
                    }
                    if (t.slow) {
                        r = co_await w->fill();
                        break;
                    }
                    if (auto ready = co_await t.ready; !ready) {
                        r = net::detail::fail(ready);
                        break;
                    }
                }
                if (!r) {
                    s->broken = true;
                    co_return unexpected(io::error(r.error().code(), string::concat("pop3 ", op), s->server));
                }
                if (*r == 0) {
                    s->broken = true;
                    co_return unexpected(io::error(io::errc::unexpected_eof, string::concat("pop3 ", op), s->server));
                }
            }
        }

        // rules-lint: ok the program's command, held for the call it awaits
        async::task<expected<void, io::error>> pop3_send(tracked_ptr<Pop3ClientState> s, std::string text) noexcept {
            s->wire->c.set_write_deadline(pop3_deadline(*s));
            // what the socket takes at once without a frame (net's start_write)
            auto st = net::detail::ConnectionAccess::impl(s->wire->c).start_lent_write(span<const byte>(reinterpret_cast<const byte*>(text.data()), text.size()));
            expected<size_t, io::error> w = std::move(st.done);
            if (st.rest) {
                w = co_await std::move(*st.rest);
            }
            if (!w) {
                s->broken = true;
                co_return unexpected(w.error());
            }
            co_return expected<void, io::error>();
        }

        // rules-lint: ok the program's command line, held for the call it awaits
        async::task<expected<std::string, io::error>> pop3_command(tracked_ptr<Pop3ClientState> s, std::string line, const char* op, errc refusal) noexcept {
            if (s->broken) {
                co_return unexpected(pop3_broken(*s));
            }
            line += "\r\n";
            s->wire->c.set_write_deadline(pop3_deadline(*s));
            auto st = net::detail::ConnectionAccess::impl(s->wire->c).start_lent_write(span<const byte>(reinterpret_cast<const byte*>(line.data()), line.size()));
            expected<size_t, io::error> w = std::move(st.done);
            if (st.rest) {
                w = co_await std::move(*st.rest);
            }
            if (!w) {
                s->broken = true;
                co_return unexpected(w.error());
            }
            auto r = co_await pop3_reply(s, op);
            if (!r) {
                co_return unexpected(r.error());
            }
            if (!r->ok) {
                co_return unexpected(pop3_refused(refusal, op, r->text));
            }
            co_return std::move(r->text);
        }

        namespace {
            // A command that carries a secret (PASS, AUTH PLAIN, SCRAM's
            // client-final), CRLF included, in a wiping buffer: written from
            // there, this frame awaiting the whole write (pitfall 31), zeroed
            // before the reply is read, a failed write included (RULES 3.17).
            // The reply alone when `reply` is false: a SASL step answers with
            // a challenge, which the exchange reads as pop3_reply gives it
            async::task<expected<void, io::error>> pop3_send_secret(tracked_ptr<Pop3ClientState> s, crypto::secret_bytes line) noexcept {
                if (s->broken) {
                    line.resize(0);
                    co_return unexpected(pop3_broken(*s));
                }
                s->wire->c.set_write_deadline(pop3_deadline(*s));
                auto st = net::detail::ConnectionAccess::impl(s->wire->c).start_lent_write(span<const byte>(line));
                expected<size_t, io::error> w = std::move(st.done);
                if (st.rest) {
                    w = co_await std::move(*st.rest);
                }
                line.resize(0);
                if (!w) {
                    s->broken = true;
                    co_return unexpected(w.error());
                }
                co_return expected<void, io::error>();
            }

            async::task<expected<std::string, io::error>> pop3_secret_command(tracked_ptr<Pop3ClientState> s, crypto::secret_bytes line, const char* op, errc refusal) noexcept {
                if (auto w = co_await pop3_send_secret(s, std::move(line)); !w) {
                    co_return unexpected(w.error());
                }
                auto r = co_await pop3_reply(s, op);
                if (!r) {
                    co_return unexpected(r.error());
                }
                if (!r->ok) {
                    co_return unexpected(pop3_refused(refusal, op, r->text));
                }
                co_return std::move(r->text);
            }

            span<const byte> bytes_of(std::string_view v) noexcept {
                return span<const byte>(reinterpret_cast<const byte*>(v.data()), v.size());
            }
        }

        async::task<expected<std::string, io::error>> pop3_multi(tracked_ptr<Pop3ClientState> s, std::string line, const char* op, errc refusal) noexcept {
            auto r = co_await pop3_command(s, std::move(line), op, refusal);
            if (!r) {
                co_return unexpected(r.error());
            }
            co_return co_await pop3_body(s, op);
        }

        bool pop3_has(const Pop3ClientState& s, std::string_view cap) noexcept {
            for (auto& c : s.caps) {
                std::string_view v = c.as_string_view();
                std::string_view word = v.substr(0, v.find(' '));
                if (pop3_iequal(word, cap) || pop3_iequal(v, cap)) {
                    return true;
                }
            }
            return false;
        }

        bool pop3_sasl_has(const Pop3ClientState& s, std::string_view mech) noexcept {
            for (auto& c : s.caps) {
                std::string_view v = c.as_string_view();
                if (v.size() > 5 && pop3_iequal(v.substr(0, 5), "SASL ")) {
                    for (size_t at = 5; at < v.size();) {
                        size_t sp = v.find(' ', at);
                        if (pop3_iequal(v.substr(at, sp == std::string_view::npos ? std::string_view::npos : sp - at), mech)) {
                            return true;
                        }
                        at = sp == std::string_view::npos ? v.size() : sp + 1;
                    }
                }
            }
            return false;
        }

        async::task<expected<void, io::error>> pop3_capa(tracked_ptr<Pop3ClientState> s) noexcept {
            s->caps.clear();
            if (auto w = co_await pop3_send(s, "CAPA\r\n"); !w) {
                co_return unexpected(w.error());
            }
            auto r = co_await pop3_reply(s, "CAPA");
            if (!r) {
                co_return unexpected(r.error());
            }
            if (!r->ok) {
                co_return expected<void, io::error>();   // a server of RFC 1939 alone
            }
            auto body = co_await pop3_body(s, "CAPA");
            if (!body) {
                co_return unexpected(body.error());
            }
            std::string_view v = *body;
            for (size_t at = 0; at < v.size();) {
                size_t eol = v.find("\r\n", at);
                if (eol > at) {
                    s->caps.push_back(string(v.substr(at, eol - at)));
                }
                at = eol + 2;
            }
            co_return expected<void, io::error>();
        }

        bool pop3_two(std::string_view v, uint64_t& n, std::string_view& rest) noexcept {
            size_t sp = v.find(' ');
            if (sp == 0 || sp == std::string_view::npos || sp > 10) {
                return false;
            }
            n = 0;
            for (char c : v.substr(0, sp)) {
                if (c < '0' || c > '9') {
                    return false;
                }
                n = n * 10 + uint64_t(c - '0');
            }
            rest = v.substr(sp + 1);
            size_t end = rest.find(' ');
            rest = rest.substr(0, end);
            return !rest.empty();
        }

        bool pop3_number(std::string_view v, uint64_t& n) noexcept {
            if (v.empty() || v.size() > 19) {
                return false;
            }
            n = 0;
            for (char c : v) {
                if (c < '0' || c > '9') {
                    return false;
                }
                n = n * 10 + uint64_t(c - '0');
            }
            return true;
        }

        async::task<expected<void, io::error>> pop3_login(tracked_ptr<Pop3ClientState> s, Pop3Login l) noexcept {
            mechanism how = l.how;
            auto offered = [&s](const std::string& name) {
                return pop3_sasl_has(*s, name);
            };
            if (how == mechanism::automatic) {
                if (auto p = sasl::detail::pick_scram(offered, s->tls)) {
                    how = p->hash == sasl::scram_hash::sha1 ? mechanism::scram_sha1 : mechanism::scram_sha256;
                } else {
                    how = pop3_sasl_plain(*s) ? mechanism::plain : mechanism::user;
                }
            }
            if (how == mechanism::scram_sha1 || how == mechanism::scram_sha256) {
                const sasl::scram_hash h = how == mechanism::scram_sha1 ? sasl::scram_hash::sha1 : sasl::scram_hash::sha256;
                auto p = sasl::detail::pick_scram(offered, s->tls, h);
                auto scram = sasl::detail::client_for(s->wire->c, p ? *p : sasl::detail::ScramPick{h, false, false}, l.user, l.password.as_string_view());
                if (!scram) {
                    co_return unexpected(scram.error());
                }
                net::detail::ScramEnded ended{&*scram};   // the prepared password zeroed however the exchange ends
                auto unb64 = [](const std::string& t) {
                    auto d = encoding::base64::standard.decode(t);   // the line read where it lies: decode takes a view (DESIGN 970)
                    return d ? string(*d) : string();
                };
                // rules-lint: ok the program's line, held for the call it awaits
                auto exchange = [&](std::string line) -> async::task<expected<Pop3Reply, io::error>> {
                    line += "\r\n";
                    if (auto w = co_await pop3_send(s, line); !w) {
                        co_return unexpected(w.error());
                    }
                    co_return co_await pop3_reply(s, "AUTH");
                };
                auto cancel = [&]() -> async::task<void> {
                    (void)co_await exchange("*");
                };
                // rules-lint: ok K6: SCRAM's client-first (user and nonce), sent
                auto r = co_await exchange("AUTH " + std::string(scram->mechanism().as_string_view()) + " " + std::string(encoding::base64::standard.encode(scram->first().as_span()).as_string_view()));
                if (r && r->ok && r->challenge) {
                    auto f = scram->final(unb64(r->text));
                    if (!f) {
                        co_await cancel();
                        co_return unexpected(f.error());
                    }
                    // client-final in a wiping buffer, its base64 never in a string (RULES 3.17)
                    if (auto w = co_await pop3_send_secret(s, net::detail::base64_secret_line("", f->as_span(), "\r\n")); !w) {
                        co_return unexpected(w.error());
                    }
                    r = co_await pop3_reply(s, "AUTH");
                }
                if (r && r->ok && r->challenge) {
                    auto v = scram->verify(unb64(r->text));
                    if (!v) {
                        co_await cancel();
                        co_return unexpected(v.error());
                    }
                    r = co_await exchange("");
                }
                if (!r) {
                    co_return unexpected(r.error());
                }
                if (!r->ok || r->challenge) {
                    co_return unexpected(pop3_refused(errc::authentication_failed, "AUTH", r->text));
                }
                if (!scram->verified()) {
                    co_return unexpected(net::detail::net_error(net::errc::sasl_failed, "pop3 AUTH", string("the server did not prove it knows the password")));
                }
                co_return expected<void, io::error>();
            }
            if (how == mechanism::apop) {
                if (s->timestamp.empty()) {
                    co_return unexpected(pop3_error(errc::not_supported, "pop3 APOP", string("no timestamp in the greeting")));
                }
                // rules-lint: ok short: an APOP digest
                std::string digest = apop_digest(s->timestamp.as_string_view(), l.password.as_string_view());
                auto r = co_await pop3_command(s, "APOP " + std::string(l.user.as_string_view()) + " " + digest, "APOP", errc::authentication_failed);
                if (!r) {
                    co_return unexpected(r.error());
                }
                co_return expected<void, io::error>();
            }
            if (how == mechanism::plain) {
                const std::string_view nul("\0", 1);
                crypto::secret_text token = net::detail::secret_concat({nul, l.user.as_string_view(), nul, l.password.as_string_view()});   // RFC 4616 §2, in wiping storage of this call
                auto r = co_await pop3_secret_command(s, net::detail::base64_secret_line("AUTH PLAIN ", token.as_span(), "\r\n"), "AUTH", errc::authentication_failed);
                if (!r) {
                    co_return unexpected(r.error());
                }
                co_return expected<void, io::error>();
            }
            auto u = co_await pop3_command(s, "USER " + std::string(l.user.as_string_view()), "USER", errc::authentication_failed);
            if (!u) {
                co_return unexpected(u.error());
            }
            auto p = co_await pop3_secret_command(s, net::detail::secret_concat({"PASS ", l.password.as_string_view(), "\r\n"}).into_bytes(), "PASS", errc::authentication_failed);   // in a wiping buffer, zeroed once written
            if (!p) {
                co_return unexpected(p.error());
            }
            co_return expected<void, io::error>();
        }
    }

    auto client::greeting() const -> string {
        return _held()->greeting;
    }

    auto client::capabilities() const -> vector<string> {
        return _held()->caps;
    }

    bool client::has(string_view capability) const {
        return detail::pop3_has(*_held(), capability);
    }

    bool client::is_tls() const {
        return _held()->tls;
    }

    auto client::close() const -> expected<void, io::error> {
        detail::Pop3ClientState& s = *_held();
        s.broken = true;
        return s.wire ? s.wire->c.close() : expected<void, io::error>();
    }

    async::task<expected<client, io::error>> client::_co_connect(string address, net::connection transport, options o) noexcept {
        // rules-lint: ok the program's URL, held for the call it awaits
        std::string host, port;
        bool implicit = o.security == security::tls;
        std::string_view a = address.as_string_view();
        if (!transport) {
            if (a.size() >= 7 && (detail::pop3_iequal(a.substr(0, 7), "pop3://") || (a.size() >= 8 && detail::pop3_iequal(a.substr(0, 8), "pop3s://")))) {
                auto u = net::url::parse(address);
                if (!u) {
                    co_return unexpected(net::detail::net_error(net::errc::invalid_url, "pop3", net::detail::unparsed_url_in_message(address)));
                }
                if (u->hostname().empty()) {
                    co_return unexpected(net::detail::net_error(net::errc::invalid_url, "pop3", net::detail::url_in_message(*u)));
                }
                bool pop3s = detail::pop3_iequal(u->scheme().as_string_view(), "pop3s");
                if (pop3s && o.security == security::automatic) {
                    implicit = true;
                }
                host = std::string(u->hostname().as_string_view());
                if (u->host_address() && u->host_address()->is_v6()) {
                    host = "[" + host + "]";
                }
                port = u->port() ? std::to_string(*u->port()) : (implicit ? "995" : "110");
                if (o.user.empty() && !u->username().empty()) {
                    o.user = string(net::detail::url_unescape(u->username().as_string_view()));
                }
                if (o.password.empty() && !u->password().empty()) {
                    o.password = net::detail::url_password_secret(u->password().as_string_view());
                }
            } else {
                size_t colon = a.rfind(':');
                bool v6 = !a.empty() && a.front() == '[';
                if (colon != std::string_view::npos && ((v6 && a.find(']') < colon) || (!v6 && a.find(':') == colon))) {
                    host = std::string(a.substr(0, colon));
                    port = std::string(a.substr(colon + 1));
                } else {
                    host = std::string(a);
                    port = implicit ? "995" : "110";
                }
                if (port == "995" && o.security == security::automatic) {
                    implicit = true;
                }
            }
            if (host.empty()) {
                co_return unexpected(net::detail::net_error(net::errc::invalid_address, "pop3", net::detail::url_in_message(address)));
            }
        }
        // USER, PASS and APOP write the name and the password into a
        // command line, PLAIN parts them by NUL: CR, LF or NUL in one
        // would end the line and write a command of its own
        // ("pop3://a%0D%0ADELE%201@host"), refused before anything is
        // sent
        if (sgcl::detail::has_line_break_or_nul(o.user.as_string_view()) || sgcl::detail::has_line_break_or_nul(o.password.as_string_view())) {
            if (transport) {
                (void)transport.close();   // the caller's connection, ended as every other failure ends it
            }
            co_return unexpected(io::error(std::make_error_code(std::errc::invalid_argument), "pop3", string("a user name or a password with CR, LF or NUL")));
        }
        tracked_ptr s = make_tracked<detail::Pop3ClientState>();
        s->server = transport ? transport.remote_endpoint().to_string() : string(host + ":" + port);
        s->timeout = o.timeout;
        const time_point deadline = o.timeout > duration::zero() ? sgcl::clock::now() + o.timeout : time_point();
        if (!transport) {
            async::stop_source dial_stop;
            if (o.timeout > duration::zero()) {
                dial_stop.stop_after(o.timeout);
            }
            if (o.stop.stop_possible()) {
                async::go(_link_stop(o.stop, dial_stop));
            }
            auto t = co_await net::tcp::async_connect(s->server, dial_stop.token());
            dial_stop.request_stop();
            if (!t) {
                co_return unexpected(t.error());
            }
            transport = *t;
        }
        // rules-lint: ok the program's URL, held for the call it awaits
        std::string bare = host.size() > 2 && host.front() == '[' ? host.substr(1, host.size() - 2) : host;
        net::tls::config tls = o.tls;
        if (tls.server_name.empty()) {
            tls.server_name = string(bare);
        }
        if (deadline != time_point()) {
            tls.handshake_timeout = std::max(duration(deadline - sgcl::clock::now()), duration(std::chrono::milliseconds(1)));
        }
        if (implicit) {
            auto t = co_await net::tls::async_client(transport, tls);
            if (!t) {
                (void)transport.close();
                co_return unexpected(t.error());
            }
            transport = *t;
            s->tls = true;
        }
        s->wire = make_tracked<detail::Pop3Wire>(transport);
        s->wire->secret_lines = false;   // a client reads replies: no password in its lines
        auto fail = [&](io::error e) -> expected<client, io::error> {
            (void)s->wire->c.close();
            return unexpected(std::move(e));
        };
        auto greet = co_await detail::pop3_reply(s, "greeting");
        if (!greet) {
            co_return fail(greet.error());
        }
        if (!greet->ok) {
            co_return fail(detail::pop3_refused(errc::err, "greeting", greet->text));
        }
        s->greeting = string(greet->text);
        size_t lt = greet->text.find('<');
        size_t gt = lt == std::string::npos ? lt : greet->text.find('>', lt);
        if (gt != std::string::npos && greet->text.find('@', lt) < gt) {
            s->timestamp = string(std::string_view(greet->text).substr(lt, gt - lt + 1));
        }
        if (auto c = co_await detail::pop3_capa(s); !c) {
            co_return fail(c.error());
        }
        const bool want_stls = !s->tls && (o.security == security::starttls || o.security == security::automatic);
        if (want_stls) {
            if (!detail::pop3_has(*s, "STLS")) {
                co_return fail(detail::pop3_error(errc::starttls_unavailable, "pop3 STLS", s->server));
            }
            auto st = co_await detail::pop3_command(s, "STLS", "STLS");
            if (!st) {
                co_return fail(st.error());
            }
            if (s->wire->buffered()) {
                co_return fail(detail::pop3_error(errc::malformed_response, "pop3 STLS", string("data after the reply")));
            }
            s->wire->c.set_deadline(time_point());
            auto t = co_await net::tls::async_client(s->wire->c, tls);
            if (!t) {
                co_return fail(t.error());
            }
            s->wire = make_tracked<detail::Pop3Wire>(*t);
            s->wire->secret_lines = false;
            s->tls = true;
            if (auto c = co_await detail::pop3_capa(s); !c) {
                co_return fail(c.error());
            }
        }
        if (!o.user.empty()) {
            if (o.mechanism == mechanism::plain && !detail::pop3_sasl_plain(*s) && !s->caps.empty()) {
                co_return fail(detail::pop3_error(errc::not_supported, "pop3 AUTH", string("SASL PLAIN not offered")));
            }
            auto l = co_await detail::pop3_login(s, detail::Pop3Login{o.user, std::move(o.password), o.mechanism});   // the options' copy moves into the login, whose frame zeroes it when the login ends
            if (!l) {
                (void)co_await detail::pop3_send(s, "QUIT\r\n");
                co_return fail(l.error());
            }
        }
        s->wire->c.set_deadline(time_point());
        co_return client(s);
    }

    auto client::_co_status(tracked_ptr<detail::Pop3ClientState> s) noexcept -> async::task<expected<mailbox_status, io::error>> {
        auto r = co_await detail::pop3_command(s, "STAT", "STAT");
        if (!r) {
            co_return unexpected(r.error());
        }
        uint64_t n = 0;
        std::string_view size;
        uint64_t bytes = 0;
        if (!detail::pop3_two(*r, n, size) || !detail::pop3_number(size, bytes)) {
            s->broken = true;
            co_return unexpected(detail::pop3_error(errc::malformed_response, "pop3 STAT", string(*r)));
        }
        co_return mailbox_status{size_t(n), bytes};
    }

    auto client::_co_list(tracked_ptr<detail::Pop3ClientState> s) noexcept -> async::task<expected<vector<message_info>, io::error>> {
        const bool uidl = s->caps.empty() || detail::pop3_has(*s, "UIDL");
        const bool pipelined = detail::pop3_has(*s, "PIPELINING");
        if (pipelined && uidl) {
            if (auto w = co_await detail::pop3_send(s, "LIST\r\nUIDL\r\n"); !w) {
                co_return unexpected(w.error());
            }
        } else if (auto w = co_await detail::pop3_send(s, "LIST\r\n"); !w) {
            co_return unexpected(w.error());
        }
        auto r = co_await detail::pop3_reply(s, "LIST");
        if (!r) {
            co_return unexpected(r.error());
        }
        vector<message_info> out;
        if (r->ok) {
            // the server's listing, in a scope that ends before UIDL's
            // exchange, which the server may hold open (RULES 3.6 e, DESIGN 1433)
            auto listing = co_await detail::pop3_body(s, "LIST");
            if (!listing) {
                co_return unexpected(listing.error());
            }
            std::string_view v = *listing;
            for (size_t at = 0; at < v.size();) {
                size_t eol = v.find("\r\n", at);
                uint64_t n = 0, size = 0;
                std::string_view rest;
                if (!detail::pop3_two(v.substr(at, eol - at), n, rest) || !detail::pop3_number(rest, size) || n == 0 || n > UINT32_MAX) {
                    s->broken = true;
                    co_return unexpected(detail::pop3_error(errc::malformed_response, "pop3 LIST", string(v.substr(at, eol - at))));
                }
                out.push_back(message_info{uint32_t(n), size, string()});
                at = eol + 2;
            }
        }
        // rules-lint: ok short: a reply's text, one line
        std::string err_text = r->text;
        if (uidl) {
            if (!pipelined && r->ok) {
                if (auto w = co_await detail::pop3_send(s, "UIDL\r\n"); !w) {
                    co_return unexpected(w.error());
                }
            }
            if (pipelined || r->ok) {
                auto u = co_await detail::pop3_reply(s, "UIDL");
                if (!u) {
                    co_return unexpected(u.error());
                }
                if (u->ok) {
                    auto body = co_await detail::pop3_body(s, "UIDL");
                    if (!body) {
                        co_return unexpected(body.error());
                    }
                    std::string_view v = *body;
                    size_t hint = 0;
                    // (number, place in out), sorted, made once a server orders the
                    // listings otherwise (a scan of out for each line was O(n²))
                    std::vector<pair<uint32_t, size_t>> by_number;
                    for (size_t at = 0; at < v.size();) {
                        size_t eol = v.find("\r\n", at);
                        uint64_t n = 0;
                        std::string_view id;
                        if (detail::pop3_two(v.substr(at, eol - at), n, id)) {
                            // the listings are in the order of the numbers: the entry at the
                            // same place first, a search only for a server that orders them otherwise
                            size_t k = hint < out.size() && out[hint].number == n ? hint : out.size();
                            if (k == out.size()) {
                                if (by_number.empty()) {
                                    by_number.reserve(out.size());
                                    for (size_t j = 0; j < out.size(); ++j) {
                                        by_number.emplace_back(out[j].number, j);
                                    }
                                    std::sort(by_number.begin(), by_number.end());
                                }
                                auto it = std::lower_bound(by_number.begin(), by_number.end(), pair<uint32_t, size_t>(uint32_t(std::min<uint64_t>(n, UINT32_MAX)), 0));
                                if (it != by_number.end() && it->first == n) {
                                    k = it->second;
                                }
                            }
                            if (k < out.size()) {
                                out[k].uid = string(id);
                                hint = k + 1;
                            }
                        }
                        at = eol + 2;
                    }
                }
            }
        }
        if (!r->ok) {
            co_return unexpected(detail::pop3_refused(errc::err, "LIST", err_text));
        }
        co_return out;
    }

    auto client::_co_list_one(tracked_ptr<detail::Pop3ClientState> s, uint32_t number) noexcept -> async::task<expected<message_info, io::error>> {
        auto r = co_await detail::pop3_command(s, "LIST " + std::to_string(number), "LIST", errc::no_such_message);
        if (!r) {
            co_return unexpected(r.error());
        }
        uint64_t n = 0, size = 0;
        std::string_view rest;
        if (!detail::pop3_two(*r, n, rest) || !detail::pop3_number(rest, size)) {
            s->broken = true;
            co_return unexpected(detail::pop3_error(errc::malformed_response, "pop3 LIST", string(*r)));
        }
        message_info m{number, size, string()};
        if (s->caps.empty() || detail::pop3_has(*s, "UIDL")) {
            auto u = co_await detail::pop3_command(s, "UIDL " + std::to_string(number), "UIDL", errc::no_such_message);
            if (u) {
                std::string_view id;
                if (detail::pop3_two(*u, n, id)) {
                    m.uid = string(id);
                }
            } else if (s->broken) {
                co_return unexpected(u.error());
            }
        }
        co_return m;
    }

    auto client::_co_retrieve(tracked_ptr<detail::Pop3ClientState> s, uint32_t number) noexcept -> async::task<expected<string, io::error>> {
            auto r = co_await detail::pop3_multi(s, "RETR " + std::to_string(number), "RETR", errc::no_such_message);
            if (!r) {
                co_return unexpected(r.error());
            }
            co_return string(*r);
        }

    auto client::_co_retrieve_all(tracked_ptr<detail::Pop3ClientState> s, vector<uint32_t> numbers) noexcept -> async::task<expected<vector<string>, io::error>> {
            vector<string> out;
            if (numbers.empty()) {
                co_return out;
            }
            if (s->broken) {
                co_return unexpected(detail::pop3_broken(*s));
            }
            const bool pipelined = detail::pop3_has(*s, "PIPELINING");
            if (pipelined) {
                // every RETR at once, the replies read in their order
                std::string batch;
                for (auto n : numbers) {
                    batch += "RETR " + std::to_string(n) + "\r\n";
                }
                if (auto w = co_await detail::pop3_send(s, std::move(batch)); !w) {
                    co_return unexpected(w.error());
                }
                optional<io::error> first;
                for (size_t i = 0; i < numbers.size(); ++i) {
                    auto r = co_await detail::pop3_reply(s, "RETR");
                    if (!r) {
                        co_return unexpected(r.error());
                    }
                    if (!r->ok) {
                        if (!first) {
                            first = detail::pop3_refused(errc::no_such_message, "RETR", r->text);
                        }
                        continue;
                    }
                    auto body = co_await detail::pop3_body(s, "RETR");
                    if (!body) {
                        co_return unexpected(body.error());
                    }
                    out.push_back(string(*body));
                }
                if (first) {
                    co_return unexpected(*first);
                }
                co_return out;
            }
            for (auto n : numbers) {
                auto r = co_await detail::pop3_multi(s, "RETR " + std::to_string(n), "RETR", errc::no_such_message);
                if (!r) {
                    co_return unexpected(r.error());
                }
                out.push_back(string(*r));
            }
            co_return out;
        }

    auto client::_co_top(tracked_ptr<detail::Pop3ClientState> s, uint32_t number, size_t lines) noexcept -> async::task<expected<string, io::error>> {
        if (!s->caps.empty() && !detail::pop3_has(*s, "TOP")) {
            co_return unexpected(detail::pop3_error(errc::not_supported, "pop3 TOP", s->server));
        }
        auto r = co_await detail::pop3_multi(s, "TOP " + std::to_string(number) + " " + std::to_string(lines), "TOP", errc::no_such_message);
        if (!r) {
            co_return unexpected(r.error());
        }
        co_return string(*r);
    }

    // rules-lint: ok the program's command line, held for the call it awaits
    auto client::_co_simple(tracked_ptr<detail::Pop3ClientState> s, std::string line, const char* op, errc refusal) noexcept -> async::task<expected<void, io::error>> {
        auto r = co_await detail::pop3_command(s, std::move(line), op, refusal);
        if (!r) {
            co_return unexpected(r.error());
        }
        co_return expected<void, io::error>();
    }

    auto client::_co_quit(tracked_ptr<detail::Pop3ClientState> s) noexcept -> async::task<expected<void, io::error>> {
        auto r = co_await detail::pop3_command(s, "QUIT", "QUIT");
        s->broken = true;
        (void)co_await s->wire->c.async_close();
        if (!r) {
            co_return unexpected(r.error());
        }
        co_return expected<void, io::error>();
    }
}

namespace sgcl::inline v1::net::pop3 {
    auto client::_link_stop(async::stop_token from, async::stop_source to) noexcept -> async::task<void> {
        auto t = to.token();
        co_await async::select(from.on_stop([&] { to.request_stop(); }), t.on_stop([] {}));
    }
}
