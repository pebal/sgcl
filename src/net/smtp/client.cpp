//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/smtp/client.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/text_checks.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/encoding/email.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/dns.h>
#include <sgcl/net/error.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/mta_sts.h>
#include <sgcl/net/smtp/envelope.h>
#include <sgcl/net/socket.h>
#include <sgcl/net/tls.h>
#include <sgcl/net/tls/error.h>
#include <sgcl/net/tls_rpt/report.h>
#include <sgcl/net/url.h>

#include <sgcl/net/smtp/client.h>
#include <src/net/detail/scram_end.h>
#include <src/net/detail/secret_text.h>
#include <src/net/smtp/detail/wire.h>
#include <src/net/detail/dns_resolver.h>
#include <sgcl/net/sasl.h>
#include <src/net/connection_state.h>
#include <src/net/smtp/client_state.h>
#include <src/net/detail/run_hostname.h>   // the host name the run gives (DESIGN 1461)
#include <chrono>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <mutex>
#include <string>
#include <unistd.h>

#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <string_view>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::net::smtp {
    namespace detail {
        // Options whose dkim holds an empty signer: std::invalid_argument
        // ("sgcl::<where>: an empty dkim signer"), a mistake of the program
        // known before the call (RULES 4 "Errors")
        void dkim_signer_checked(const smtp::options& o, const char* where) {
            if (o.dkim && !*o.dkim) [[unlikely]] {
                io::detail::refused_empty(where, "dkim signer");
            }
        }

        const string* extension(const ClientState& s, std::string_view keyword) noexcept {
            for (auto& e : s.ext) {
                if (smtp_iequal(e.first.as_string_view(), keyword)) {
                    return &e.second;
                }
            }
            return nullptr;
        }

        time_point wait_until(const ClientState& s, duration rfc) noexcept {
            duration d = s.o.timeout > duration::zero() ? s.o.timeout : rfc;
            return no_deadline_at_max(sgcl::clock::now() + d);
        }

        io::error broken_error(const ClientState& s) noexcept {
            return io::error(io::errc::closed, "smtp", s.server);
        }

        // The EHLO bound's refusal (MaxEhloLines, MaxEhloBytes): its message made
        // once at its final size from counts alone, out of the coroutine's frame
        SGCL_NOINLINE io::error ehlo_too_large(size_t lines, size_t bytes) noexcept {
            char text[160];
            const int n = std::snprintf(text, sizeof text, "%zu extension lines of %zu bytes, past the client's %zu lines and %zu bytes",
                                        lines, bytes, MaxEhloLines, MaxEhloBytes);
            return net_error(errc::limit_exceeded, string("smtp EHLO"), string(std::string_view(text, std::min(size_t(n), sizeof text - 1))));
        }

        io::error eof_error(const ClientState& s, const string& op) noexcept {
            return io::error(io::errc::unexpected_eof, string("smtp ") + op, s.server);
        }

        async::task<expected<smtp::reply, io::error>> read_reply(tracked_ptr<ClientState> s, duration wait, string op) noexcept {
            tracked_ptr<SmtpWire> w = s->wire;
            w->c.set_read_deadline(wait_until(*s, wait));
            ReplyParser p;   // its text counted (wire.h, DESIGN 1429)
            // rules-lint: ok a reply line of at most MaxReplyLine (4096 bytes, take_line refuses a longer one), across the reads of the reply, which the read deadline set above ends (wait_until: options::timeout, else the RFC's wait for the command)
            std::string line;
            for (;;) {
                bool too_long = false;
                if (w->take_line(line, MaxReplyLine, too_long)) {
                    if (!p.feed(line)) {
                        s->broken = true;
                        co_return fail(net_error(errc::malformed_smtp_reply, string("smtp ") + op, p.error));
                    }
                    if (p.done) {
                        co_return p.r;
                    }
                    continue;
                }
                if (too_long) {
                    s->broken = true;
                    co_return fail(net_error(errc::malformed_smtp_reply, string("smtp ") + op, string("line too long")));
                }
                expected<size_t, io::error> r = size_t(0);
                for (;;) {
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
                        r = fail(ready);
                        break;
                    }
                }
                if (!r) {
                    s->broken = true;
                    co_return fail(r);
                }
                if (*r == 0) {
                    s->broken = true;
                    co_return fail(eof_error(*s, op));
                }
            }
        }

        async::task<expected<void, io::error>> write_all(tracked_ptr<ClientState> s, string text, duration wait) noexcept {
            net::connection c = s->wire->c;
            c.set_write_deadline(wait_until(*s, wait + std::chrono::seconds(text.size() / 16384)));
            auto st = net::detail::ConnectionAccess::impl(c).start_write(slice<const byte>(text));
            expected<size_t, io::error> w = std::move(st.done);
            if (st.rest) {
                w = co_await std::move(*st.rest);
            }
            if (!w) {
                s->broken = true;
                co_return fail(w);
            }
            co_return expected<void, io::error>();
        }

        async::task<expected<smtp::reply, io::error>> command(tracked_ptr<ClientState> s, string line, duration wait, string op) noexcept {
            if (s->broken) {
                co_return fail(broken_error(*s));
            }
            net::connection c = s->wire->c;
            c.set_write_deadline(wait_until(*s, wait));
            string text = string::concat(line, "\r\n");
            auto st = net::detail::ConnectionAccess::impl(c).start_write(slice<const byte>(text));
            expected<size_t, io::error> w = std::move(st.done);
            if (st.rest) {
                w = co_await std::move(*st.rest);
            }
            if (!w) {
                s->broken = true;
                co_return fail(w);
            }
            co_return co_await read_reply(s, wait, std::move(op));
        }

        async::task<expected<smtp::reply, io::error>> secret_command(tracked_ptr<ClientState> s, crypto::secret_bytes line, duration wait, string op) noexcept {
            if (s->broken) {
                line.resize(0);
                co_return fail(broken_error(*s));
            }
            net::connection c = s->wire->c;
            c.set_write_deadline(wait_until(*s, wait));
            // the rest of a partial write lent the line's span: awaited here,
            // in the frame that holds the line, before it is zeroed (pitfall 31)
            auto st = net::detail::ConnectionAccess::impl(c).start_lent_write(span<const byte>(line));
            expected<size_t, io::error> w = std::move(st.done);
            if (st.rest) {
                w = co_await std::move(*st.rest);
            }
            line.resize(0);   // zeroed whether the write went or not
            if (!w) {
                s->broken = true;
                co_return fail(w);
            }
            co_return co_await read_reply(s, wait, std::move(op));
        }

        string helo_name(const ClientState& s) {
            if (!s.o.hostname.empty()) {
                return s.o.hostname;
            }
            char name[256] = {};
            if (net::detail::run_hostname(name, sizeof name - 1) == 0 && std::string_view(name).find('.') != std::string_view::npos) {
                return string(name);
            }
            auto local = s.wire->c.local_endpoint();
            if (local.address().is_v4()) {
                return string::concat("[", local.address().to_string(), "]");
            }
            if (local.address().is_v6()) {
                return string::concat("[IPv6:", local.address().with_zone(string()).to_string(), "]");
            }
            return string("localhost");
        }

        expected<void, io::error> hostname_checked(std::string_view name) noexcept {
            if (sgcl::detail::has_control(name) || name.find(' ') != std::string_view::npos) {
                return fail(io::error(error_code(EINVAL, std::system_category()), "smtp EHLO", string("a hostname that holds a control or a space")));
            }
            return expected<void, io::error>();
        }

        async::task<expected<void, io::error>> hello(tracked_ptr<ClientState> s) noexcept {
            string name = helo_name(*s);
            if (auto ok = hostname_checked(name.as_string_view()); !ok) {
                co_return fail(ok);
            }
            auto r = co_await command(s, string::concat("EHLO ", name), GreetingWait, "EHLO");
            if (!r) {
                co_return fail(r);
            }
            s->ext.clear();
            if (r->code == 250) {
                s->esmtp = true;
                auto lines = r->text.split('\n');
                // the bound of what one reply makes the session keep, checked
                // once before anything is kept (MaxEhloLines, MaxEhloBytes)
                size_t ext_lines = 0, ext_bytes = 0;
                for (auto& line : lines) {
                    ext_bytes += ext_lines++ ? line.size() : 0;   // the first line, the server's name, is not kept
                }
                ext_lines = ext_lines ? ext_lines - 1 : 0;
                if (ext_lines > MaxEhloLines || ext_bytes > MaxEhloBytes) {
                    s->broken = true;
                    co_return fail(ehlo_too_large(ext_lines, ext_bytes));
                }
                bool first = true;
                for (auto& line : lines) {
                    if (first) {
                        first = false;
                        continue;
                    }
                    std::string_view v = line.as_string_view();
                    size_t sp = v.find_first_of(" =");
                    std::string key = smtp_uppered(v.substr(0, sp));
                    if (key.empty()) {
                        continue;   // a line without a keyword ("250-", "250- x") names no extension
                    }
                    std::string params = sp == std::string_view::npos ? std::string() : std::string(v.substr(sp + 1));
                    if (key == "AUTH" && extension(*s, "AUTH")) {
                        // "AUTH=LOGIN" of old servers beside "AUTH LOGIN PLAIN": both lists
                        for (auto& e : s->ext) {
                            if (e.first == "AUTH") {
                                e.second = string::concat(e.second, " ", params);
                            }
                        }
                        continue;
                    }
                    s->ext.push_back(pair<string, string>(string(key), string(params)));
                }
                co_return expected<void, io::error>();
            }
            if (r->code >= 500) {
                auto h = co_await command(s, string::concat("HELO ", name), GreetingWait, "HELO");
                if (!h) {
                    co_return fail(h);
                }
                if (h->code == 250) {
                    s->esmtp = false;
                    co_return expected<void, io::error>();
                }
                co_return fail(reply_error(errc::smtp_reply, "HELO", *h));
            }
            co_return fail(reply_error(errc::smtp_reply, "EHLO", *r));
        }

        async::task<expected<void, io::error>> starttls(tracked_ptr<ClientState> s) noexcept {
            auto r = co_await command(s, "STARTTLS", GreetingWait, "STARTTLS");
            if (!r) {
                co_return fail(r);
            }
            if (r->code != 220) {
                if (s->o.require_tls) {
                    co_return fail(reply_error(errc::smtp_tls_required, "STARTTLS", *r));
                }
                co_return expected<void, io::error>();   // opportunistic: go on in clear text
            }
            if (s->wire->buffered()) {
                // bytes after the 220, sent in clear text: never part of the session
                s->broken = true;
                co_return fail(net_error(errc::malformed_smtp_reply, "smtp STARTTLS", string("data after the reply")));
            }
            tls::config c = s->o.tls;
            if (c.server_name.empty()) {
                c.server_name = s->server_name;
            }
            s->wire->c.set_deadline(time_point());
            auto t = co_await tls::async_client(s->wire->c, c);
            if (!t) {
                s->broken = true;
                co_return fail(t);
            }
            {
                std::lock_guard<std::mutex> g(s->lock);
                s->wire = make_tracked<SmtpWire>(*t);
                if (s->stopped) {
                    (void)t->close();
                }
            }
            s->tls = true;
            co_return co_await hello(s);
        }

        bool mechanism_offered(const ClientState& s, std::string_view m) {
            const string* auth = extension(s, "AUTH");
            if (!auth) {
                return false;
            }
            for (auto& w : auth->split(' ')) {
                if (smtp_iequal(w.as_string_view(), m)) {
                    return true;
                }
            }
            return false;
        }

        async::task<expected<void, io::error>> authenticate(tracked_ptr<ClientState> s) noexcept {
            const auto& o = s->o;
            if (o.username.empty() && o.password.empty() && o.oauth_token.empty()) {
                co_return expected<void, io::error>();
            }
            if (!s->tls && !o.allow_insecure_auth) {
                co_return fail(net_error(errc::smtp_tls_required, "smtp AUTH", string("credentials over a connection without TLS")));
            }
            if (!extension(*s, "AUTH")) {
                co_return fail(net_error(errc::smtp_unsupported, "smtp AUTH", string("the server offers no AUTH")));
            }
            // rules-lint: ok the program's mechanism, held for the call it awaits
            std::string mech = smtp_uppered(o.auth.as_string_view());
            if (mech.empty()) {
                if (o.oauth_token.empty()) {
                    if (auto p = sasl::detail::pick_scram([&s](const std::string& name) { return mechanism_offered(*s, name); }, s->tls)) {
                        mech = std::string(sasl::scram_mechanism(p->hash, p->plus).as_string_view());
                    }
                }
                if (mech.empty()) {
                    mech = !o.oauth_token.empty() ? "XOAUTH2" : mechanism_offered(*s, "PLAIN") ? "PLAIN" : mechanism_offered(*s, "LOGIN") ? "LOGIN" : "";
                }
            }
            if (mech.empty() || !mechanism_offered(*s, mech)) {
                co_return fail(net_error(errc::smtp_unsupported, "smtp AUTH", string::concat("no mechanism of both sides: ", *extension(*s, "AUTH"))));
            }
            // rules-lint: ok "AUTH " and the program's mechanism (or a fixed name), held for the call it awaits
            const std::string op = "AUTH " + mech;
            expected<smtp::reply, io::error> r = smtp::reply();
            if (mech == "PLAIN") {
                const std::string_view nul("\0", 1);
                crypto::secret_text token = net::detail::secret_concat({nul, o.username.as_string_view(), nul, o.password.as_string_view()});   // RFC 4616 §2, in wiping storage of this call
                r = co_await secret_command(s, b64_secret_line("AUTH PLAIN ", token.as_string_view()), MailWait, string(op));
            } else if (mech == "LOGIN") {
                r = co_await command(s, "AUTH LOGIN", MailWait, string(op));
                if (r && r->code == 334) {
                    r = co_await command(s, b64(o.username.as_string_view()), MailWait, string(op));
                }
                if (r && r->code == 334) {
                    r = co_await secret_command(s, b64_secret_line("", o.password.as_string_view()), MailWait, string(op));
                }
            } else if (mech.rfind("SCRAM-SHA-", 0) == 0) {
                // RFC 5802 over AUTH (RFC 4954): the client-first as the
                // initial response, the server-first and the server-final as
                // 334 challenges, an empty line after the second
                const bool plus = mech.size() > 5 && mech.substr(mech.size() - 5) == "-PLUS";
                // rules-lint: ok the program's mechanism (or a fixed name), held for the call it awaits
                const std::string base = plus ? mech.substr(0, mech.size() - 5) : mech;
                if (base != "SCRAM-SHA-1" && base != "SCRAM-SHA-256") {
                    co_return fail(net_error(errc::smtp_unsupported, "smtp AUTH", string::concat("mechanism not supported here: ", mech)));
                }
                sasl::detail::ScramPick pick{base == "SCRAM-SHA-1" ? sasl::scram_hash::sha1 : sasl::scram_hash::sha256, plus,
                                             mechanism_offered(*s, base + "-PLUS")};
                auto scram = sasl::detail::client_for(s->wire->c, pick, o.username, o.password.as_string_view());
                if (!scram) {
                    co_return fail(scram);
                }
                net::detail::ScramEnded ended{&*scram};   // the prepared password zeroed however the exchange ends
                // rules-lint: ok K6: SCRAM's client-first (user and nonce), sent
                r = co_await command(s, string::concat("AUTH ", mech, " ", b64(scram->first().as_string_view())), MailWait, string(op));
                if (r && r->code == 334) {
                    auto sf = encoding::base64::standard.decode(r->text);
                    auto f = scram->final(sf ? string(*sf) : string());
                    if (!f) {
                        (void)co_await command(s, "*", MailWait, string(op));   // the exchange cancelled
                        co_return fail(f);
                    }
                    r = co_await secret_command(s, b64_secret_line("", f->as_string_view()), MailWait, string(op));
                }
                if (r && r->code == 334) {
                    auto sv = encoding::base64::standard.decode(r->text);
                    auto v = scram->verify(sv ? string(*sv) : string());
                    if (!v) {
                        (void)co_await command(s, "*", MailWait, string(op));
                        co_return fail(v);
                    }
                    r = co_await command(s, "", MailWait, string(op));
                }
                if (r && r->code == 235 && !scram->verified()) {
                    co_return fail(net_error(errc::sasl_failed, string(op), string("the server did not prove it knows the password")));
                }
            } else if (mech == "XOAUTH2") {
                crypto::secret_text token = net::detail::secret_concat({"user=", o.username.as_string_view(), "\x01" "auth=Bearer ", o.oauth_token.as_string_view(), "\x01\x01"});
                r = co_await secret_command(s, b64_secret_line("AUTH XOAUTH2 ", token.as_string_view()), MailWait, string(op));
                if (r && r->code == 334) {
                    // the error as JSON in base64; an empty line ends the exchange (RFC 7628 §3.2.3)
                    r = co_await command(s, "", MailWait, string(op));
                }
            } else {
                co_return fail(net_error(errc::smtp_unsupported, "smtp AUTH", string::concat("mechanism not supported here: ", mech)));
            }
            if (!r) {
                co_return fail(r);
            }
            if (r->code != 235) {
                co_return fail(reply_error(errc::smtp_auth_failed, string(op), *r));
            }
            co_return expected<void, io::error>();
        }

        expected<SmtpTarget, io::error> smtp_target(const string& text) {
            auto u = net::url::parse(text);
            if (!u) {
                return fail(net_error(errc::invalid_url, "smtp", string("a URL that does not parse")));
            }
            SmtpTarget t;
            std::string scheme(u->scheme().as_string_view());
            if (scheme == "smtps") {
                t.implicit_tls = true;
            } else if (scheme != "smtp") {
                return fail(net_error(errc::unsupported_scheme, "smtp", string::concat("scheme ", u->scheme())));
            }
            if (u->hostname().empty()) {
                return fail(net_error(errc::invalid_url, "smtp", string("a URL without a host")));
            }
            t.host = u->hostname();
            uint16_t port = u->port() ? *u->port() : t.implicit_tls ? 465 : 25;
            std::string host(t.host.as_string_view());
            if (host.find(':') != std::string::npos) {
                host = "[" + host + "]";
            }
            t.address = string(host + ":" + std::to_string(port));
            t.username = string(net::detail::url_unescape(u->username().as_string_view()));
            t.password = net::detail::url_password_secret(u->password().as_string_view());
            return t;
        }

        namespace {
            // The session's secrets zeroed on every way open() and start()
            // end (RULES 3.17): AUTH's end zeroes them itself, a dial, a TLS
            // handshake, a greeting, EHLO or STARTTLS that fails returns
            // before it, and hands no client out that quit() or close()
            // could zero them through. Through if_alive(): in a frame the
            // collector sweeps, a state dying in the same sweep is left to
            // its own destructor (RULES 3.8)
            struct SecretsZeroed {
                const tracked_ptr<ClientState>& s;

                ~SecretsZeroed() {
                    if (tracked_ptr<ClientState> p = s.if_alive()) {
                        p->o.password.clear();
                        p->o.oauth_token.clear();
                    }
                }
            };
        }

        async::task<expected<tracked_ptr<ClientState>, io::error>> open(tracked_ptr<ClientState> s, SmtpTarget t) noexcept {
            SecretsZeroed zeroed{s};
            const time_point dial_deadline = s->o.connect_timeout > duration::zero() ? no_deadline_at_max(sgcl::clock::now() + s->o.connect_timeout) : time_point();
            auto c = co_await net::detail::dial(t.address, s->o.stop, dial_deadline);
            if (!c) {
                co_return fail(c);
            }
            net::connection conn = *c;
            if (t.implicit_tls) {
                tls::config cfg = s->o.tls;
                if (cfg.server_name.empty()) {
                    cfg.server_name = t.host;
                }
                auto tc = co_await tls::async_client(conn, cfg);
                if (!tc) {
                    co_return fail(tc);
                }
                conn = *tc;
                s->tls = true;
            }
            co_return co_await start(s, conn);
        }

        async::task<expected<tracked_ptr<ClientState>, io::error>> start(tracked_ptr<ClientState> s, net::connection conn) noexcept {
            SecretsZeroed zeroed{s};
            {
                std::lock_guard<std::mutex> g(s->lock);
                s->wire = make_tracked<SmtpWire>(conn);
                if (s->stopped) {
                    (void)conn.close();
                }
            }
            s->local = conn.local_endpoint();
            s->remote = conn.remote_endpoint();
            auto greet = co_await read_reply(s, GreetingWait, "greeting");
            if (!greet) {
                (void)conn.close();
                co_return fail(greet);
            }
            if (greet->code != 220) {
                (void)conn.close();
                co_return fail(reply_error(errc::smtp_reply, "smtp greeting", *greet));
            }
            s->greeting = greet->text;
            if (auto h = co_await hello(s); !h) {
                (void)s->wire->c.close();
                co_return fail(h);
            }
            if (!s->tls && s->o.starttls && extension(*s, "STARTTLS")) {
                if (auto st = co_await starttls(s); !st) {
                    (void)s->wire->c.close();
                    co_return fail(st);
                }
            }
            if (!s->tls && s->o.require_tls) {
                (void)s->wire->c.close();
                co_return fail(net_error(errc::smtp_tls_required, "smtp STARTTLS", string("the server offers no STARTTLS")));
            }
            auto a = co_await authenticate(s);
            // AUTH is over, in success or failure: the session keeps no secret
            // from here (RULES 3.17; a session never authenticates again)
            s->o.password.clear();
            s->o.oauth_token.clear();
            if (!a) {
                (void)co_await command(s, "QUIT", GreetingWait, "QUIT");
                (void)s->wire->c.close();
                co_return fail(a);
            }
            co_return s;
        }

        tracked_ptr<ClientState> new_state(const SmtpTarget& t, const smtp::options& o) {
            tracked_ptr s = make_tracked<ClientState>();
            s->o = o;
            if (s->o.username.empty()) {
                s->o.username = t.username;
            }
            if (s->o.password.empty()) {
                s->o.password = t.password;
            }
            s->server = t.address;
            s->server_name = t.host;
            return s;
        }

        async::stop_token client_stop(const tracked_ptr<ClientState>& s) noexcept {
            return s->o.stop;
        }

        void client_cancel(const tracked_ptr<ClientState>& s) noexcept {
            std::lock_guard<std::mutex> g(s->lock);
            s->stopped = true;
            s->broken = true;
            if (s->wire) {
                (void)s->wire->c.close();
            }
        }

        io::error client_cancelled(const tracked_ptr<ClientState>& s) noexcept {
            return io::error(error_code(ECANCELED, std::system_category()), "smtp", s->server);
        }

        smtp::envelope envelope_of(const encoding::email& m) {
            smtp::envelope e;
            auto sender = encoding::email::address::parse(m.header("Sender"));
            if (sender && !m.header("Sender").empty()) {
                e.from = sender->addr();
            } else if (auto f = m.from()) {
                e.from = f->addr();
            }
            auto add = [&](const vector<encoding::email::address>& list) {
                for (auto& a : list) {
                    bool seen = false;
                    for (auto& t : e.to) {
                        if (t == a.addr()) {
                            seen = true;
                            break;
                        }
                    }
                    if (!seen) {
                        e.to.push_back(a.addr());
                    }
                }
            };
            add(m.to());
            add(m.cc());
            add(m.bcc());
            return e;
        }

        expected<smtp::envelope, io::error> sending_envelope(const encoding::email& m, const smtp::options& o) {
            auto e = envelope_of(m);
            if (e.from.empty() && !o.null_sender) {
                return fail(io::error(error_code(EINVAL, std::system_category()), "smtp", string("the message has no sender (From or Sender)")));
            }
            return e;
        }

        string per_recipient(const vector<string>& v, size_t i) noexcept {
            if (v.empty()) {
                return string();
            }
            return v.size() == 1 ? v[0] : i < v.size() ? v[i] : string();
        }

        expected<void, io::error> envelope_checked(const smtp::envelope& e) noexcept {
            if (e.to.empty()) {
                return fail(io::error(error_code(EINVAL, std::system_category()), "smtp", string("no recipients")));
            }
            if (!smtp_path_ok(e.from.as_string_view())) {
                return fail(io::error(error_code(EINVAL, std::system_category()), "smtp MAIL FROM", string(sgcl::detail::escape_controls(e.from.as_string_view()))));
            }
            for (auto& t : e.to) {
                if (t.empty() || !smtp_path_ok(t.as_string_view())) {
                    return fail(io::error(error_code(EINVAL, std::system_category()), "smtp RCPT TO", string(sgcl::detail::escape_controls(t.as_string_view()))));
                }
            }
            if (!e.ret.empty() && !smtp_ret_ok(e.ret.as_string_view())) {
                return fail(io::error(error_code(EINVAL, std::system_category()), "smtp MAIL FROM", string("RET other than FULL or HDRS")));
            }
            for (auto& n : e.notify) {
                if (!n.empty() && !smtp_notify_ok(n.as_string_view())) {
                    return fail(io::error(error_code(EINVAL, std::system_category()), "smtp RCPT TO", string("NOTIFY other than NEVER or a list of SUCCESS, FAILURE, DELAY")));
                }
            }
            for (auto& o : e.orcpt) {
                size_t semi = o.as_string_view().find(';');
                if (semi != std::string_view::npos && !smtp_atom(o.as_string_view().substr(0, semi))) {
                    return fail(io::error(error_code(EINVAL, std::system_category()), "smtp RCPT TO", string("an ORCPT address type that is not an atom")));
                }
            }
            return expected<void, io::error>();
        }

        async::task<expected<smtp::receipt, io::error>> transact(tracked_ptr<ClientState> s, smtp::envelope e, string data, bool checked) noexcept {
            if (s->broken) {
                co_return fail(broken_error(*s));
            }
            // the envelope first: one that could never be sent costs no
            // signature (an RSA or Ed25519 operation)
            if (!checked) {
                if (auto ok = envelope_checked(e); !ok) {
                    co_return fail(ok);
                }
            }
            if (s->o.dkim) {
                auto signed_data = s->o.dkim->sign(data, s->o.dkim_options);
                if (!signed_data) {
                    co_return fail(signed_data);
                }
                data = std::move(*signed_data);
            }
            bool utf8 = !smtp_ascii(e.from.as_string_view());
            for (auto& t : e.to) {
                utf8 |= !smtp_ascii(t.as_string_view());
            }
            if (utf8 && !extension(*s, "SMTPUTF8")) {
                co_return fail(net_error(errc::smtp_unsupported, "smtp MAIL FROM", string("an address past ASCII and no SMTPUTF8")));
            }
            const bool eight = !smtp_ascii(data.as_string_view());
            if (const string* size = extension(*s, "SIZE")) {
                uint64_t limit = 0;
                for (char c : size->as_string_view()) {
                    if (c < '0' || c > '9') {
                        break;
                    }
                    limit = limit * 10 + uint64_t(c - '0');
                }
                if (limit && data.size() > limit) {
                    co_return fail(net_error(errc::smtp_unsupported, "smtp MAIL FROM",
                                             string::concat("a message of ", std::to_string(data.size()), " bytes past the server's SIZE ", size->as_string_view())));
                }
            }
            const bool dsn = extension(*s, "DSN") != nullptr;
            const bool chunking = extension(*s, "CHUNKING") != nullptr;
            const bool pipelining = extension(*s, "PIPELINING") != nullptr;
            // rules-lint: ok the program's sender, held for the call it awaits
            std::string mail = "MAIL FROM:<";
            mail += e.from.as_string_view();
            mail += '>';
            if (extension(*s, "SIZE")) {
                mail += " SIZE=" + std::to_string(data.size());
            }
            if (eight && extension(*s, "8BITMIME")) {
                mail += " BODY=8BITMIME";
            }
            if (utf8) {
                mail += " SMTPUTF8";
            }
            if (dsn && !e.ret.empty()) {
                mail += " RET=" + smtp_uppered(e.ret.as_string_view());
            }
            if (dsn && !e.envid.empty()) {
                mail += " ENVID=" + xtext_encode(e.envid.as_string_view());
            }
            // rules-lint: ok the program's envelope, held for the call it awaits
            std::string batch = mail + "\r\n";
            for (size_t i = 0; i < e.to.size(); ++i) {
                std::string rcpt = "RCPT TO:<";
                rcpt += e.to[i].as_string_view();
                rcpt += '>';
                if (dsn && !per_recipient(e.notify, i).empty()) {
                    rcpt += " NOTIFY=" + smtp_uppered(per_recipient(e.notify, i).as_string_view());
                }
                if (dsn && !per_recipient(e.orcpt, i).empty()) {
                    string orcpt = per_recipient(e.orcpt, i);
                    std::string_view o = orcpt.as_string_view();
                    size_t semi = o.find(';');
                    if (semi == std::string_view::npos) {
                        rcpt += " ORCPT=rfc822;" + xtext_encode(o);
                    } else {
                        rcpt += " ORCPT=" + std::string(o.substr(0, semi + 1)) + xtext_encode(o.substr(semi + 1));
                    }
                }
                batch += rcpt + "\r\n";
            }
            const bool data_pipelined = pipelining && !chunking;
            if (data_pipelined) {
                batch += "DATA\r\n";
            }
            smtp::receipt out;
            size_t accepted = 0;
            optional<smtp::reply> mail_refused;
            optional<smtp::reply> last_refusal;
            optional<smtp::reply> data_reply;
            if (pipelining) {
                if (auto w = co_await write_all(s, string(batch), MailWait); !w) {
                    co_return fail(w);
                }
                auto mr = co_await read_reply(s, MailWait, "MAIL FROM");
                if (!mr) {
                    co_return fail(mr);
                }
                if (!mr->positive()) {
                    mail_refused = *mr;
                }
                for (size_t i = 0; i < e.to.size(); ++i) {
                    auto rr = co_await read_reply(s, RcptWait, "RCPT TO");
                    if (!rr) {
                        co_return fail(rr);
                    }
                    if (rr->positive()) {
                        ++accepted;
                    } else {
                        out.rejected.push_back(rejection{e.to[i], *rr});
                        last_refusal = *rr;
                    }
                }
                if (data_pipelined) {
                    auto dr = co_await read_reply(s, DataWait, "DATA");
                    if (!dr) {
                        co_return fail(dr);
                    }
                    data_reply = *dr;
                }
            } else {
                auto mr = co_await command(s, string(mail), MailWait, "MAIL FROM");
                if (!mr) {
                    co_return fail(mr);
                }
                if (!mr->positive()) {
                    co_return fail(reply_error(errc::smtp_reply, string(mail), *mr));
                }
                std::string_view rest(batch);
                rest.remove_prefix(mail.size() + 2);
                for (size_t i = 0; i < e.to.size(); ++i) {
                    size_t nl = rest.find("\r\n");
                    std::string_view line = rest.substr(0, nl);
                    rest.remove_prefix(nl + 2);
                    auto rr = co_await command(s, string(line), RcptWait, "RCPT TO");
                    if (!rr) {
                        co_return fail(rr);
                    }
                    if (rr->positive()) {
                        ++accepted;
                    } else {
                        out.rejected.push_back(rejection{e.to[i], *rr});
                        last_refusal = *rr;
                    }
                }
            }
            if (mail_refused || accepted == 0) {
                if (data_reply && data_reply->code == 354) {
                    // RFC 2920 §3.1: DATA taken with no recipient: the empty message ends it
                    if (auto w = co_await write_all(s, string(".\r\n"), BlockWait); !w) {
                        co_return fail(w);
                    }
                    (void)co_await read_reply(s, EndWait, "DATA");
                }
                (void)co_await command(s, "RSET", MailWait, "RSET");
                if (mail_refused) {
                    co_return fail(reply_error(errc::smtp_reply, string(mail), *mail_refused));
                }
                co_return fail(reply_error(errc::smtp_reply, string::concat("RCPT TO:<", out.rejected.back().recipient, ">"), *last_refusal));
            }
            // rules-lint: ok the program's message, encoded for DATA, held for the call it awaits
            std::string wire_data;
            if (chunking) {
                // rules-lint: ok the program's message, held for the call it awaits
                std::string body;
                smtp_stuffed(data.as_string_view(), body, false);
                wire_data = "BDAT " + std::to_string(body.size()) + " LAST\r\n";
                wire_data += body;
                if (auto w = co_await write_all(s, string(wire_data), BlockWait); !w) {
                    co_return fail(w);
                }
                auto fr = co_await read_reply(s, EndWait, "BDAT");
                if (!fr) {
                    co_return fail(fr);
                }
                if (!fr->positive()) {
                    co_return fail(reply_error(errc::smtp_reply, "BDAT", *fr));
                }
                out.reply = *fr;
                co_return out;
            }
            if (!data_reply) {
                auto dr = co_await command(s, "DATA", DataWait, "DATA");
                if (!dr) {
                    co_return fail(dr);
                }
                data_reply = *dr;
            }
            if (data_reply->code != 354) {
                (void)co_await command(s, "RSET", MailWait, "RSET");
                co_return fail(reply_error(errc::smtp_reply, "DATA", *data_reply));
            }
            smtp_stuffed(data.as_string_view(), wire_data, true);
            if (auto w = co_await write_all(s, string(wire_data), BlockWait); !w) {
                co_return fail(w);
            }
            auto fr = co_await read_reply(s, EndWait, "DATA");
            if (!fr) {
                co_return fail(fr);
            }
            if (!fr->positive()) {
                co_return fail(reply_error(errc::smtp_reply, "DATA", *fr));
            }
            out.reply = *fr;
            co_return out;
        }

        string message_text(const ClientState& s, const encoding::email& m, const smtp::envelope& e) {
            encoding::email::write_options w;
            w.write_bcc = false;
            w.allow_8bit = extension(s, "8BITMIME") != nullptr;
            bool utf8 = !smtp_ascii(e.from.as_string_view());
            for (auto& t : e.to) {
                utf8 |= !smtp_ascii(t.as_string_view());
            }
            w.allow_utf8 = utf8 && extension(s, "SMTPUTF8") != nullptr;
            return m.to_string(w);
        }

        async::task<expected<smtp::receipt, io::error>> send_mail(tracked_ptr<ClientState> s, smtp::envelope e, encoding::email m) noexcept {
            string text;
            optional<io::error> refused;
            try {
                text = message_text(*s, m, e);
            } catch (const invalid_argument& x) {
                refused = unwritable(x.what());
            }
            if (refused) {
                co_return fail(*refused);
            }
            co_return co_await transact(s, std::move(e), std::move(text));
        }

        async::task<expected<smtp::receipt, io::error>> send_message(tracked_ptr<ClientState> s, encoding::email m) noexcept {
            auto e = sending_envelope(m, s->o);
            if (!e) {
                co_return fail(e);
            }
            co_return co_await send_mail(s, std::move(*e), std::move(m));
        }

        async::task<expected<smtp::reply, io::error>> simple(tracked_ptr<ClientState> s, string line, string op) noexcept {
            auto r = co_await command(s, std::move(line), MailWait, op);
            if (!r) {
                co_return fail(r);
            }
            if (!r->positive()) {
                co_return fail(reply_error(errc::smtp_reply, op, *r));
            }
            co_return *r;
        }

        async::task<expected<void, io::error>> quit(tracked_ptr<ClientState> s) noexcept {
            s->o.password.clear();   // empty already (AUTH's end or the guard of open() and start() zeroed both); kept as a net
            s->o.oauth_token.clear();
            if (!s->wire) {
                co_return expected<void, io::error>();
            }
            if (!s->broken) {
                (void)co_await command(s, "QUIT", MailWait, "QUIT");
            }
            s->broken = true;
            co_return co_await s->wire->c.async_close();
        }

        async::task<expected<smtp::receipt, io::error>> one_shot(string url, encoding::email m, smtp::options o) noexcept {
            auto t = smtp_target(url);
            if (!t) {
                co_return fail(t);
            }
            if (auto ok = hostname_checked(o.hostname.as_string_view()); !ok) {
                co_return fail(ok);
            }
            auto e = sending_envelope(m, o);
            if (!e) {
                co_return fail(e);
            }
            auto s = new_state(*t, o);
            auto opened = co_await stoppable(open(s, *t), s);
            if (!opened) {
                co_return fail(opened);
            }
            auto r = co_await stoppable(send_mail(s, std::move(*e), std::move(m)), s);
            (void)co_await quit(s);
            co_return r;
        }
    }

    auto client::async_verify(string_view address) const -> async::task<expected<reply, io::error>> {
        const tracked_ptr<detail::ClientState>& s = _held();
        if (sgcl::detail::has_control(address)) {   // CR and LF would write a command of their own
            return _co_refused(io::error(error_code(EINVAL, std::system_category()), "smtp VRFY", string("an argument that holds a control")));
        }
        return detail::stoppable(detail::simple(s, string::concat("VRFY ", address), "VRFY"), s);
    }

    auto client::close() const -> expected<void, io::error> {
        detail::ClientState& s = *_held();
        s.broken = true;
        s.o.password.clear();   // as quit() does
        s.o.oauth_token.clear();
        return s.wire ? s.wire->c.close() : expected<void, io::error>();
    }

    auto client::greeting() const -> string {
        return _held()->greeting;
    }

    auto client::capabilities() const -> vector<string> {
        const detail::ClientState& s = *_held();
        vector<string> out;
        out.reserve(s.ext.size());
        for (const auto& e : s.ext) {
            out.push_back(e.second.empty() ? e.first : string::concat(e.first, " ", e.second));
        }
        return out;
    }

    bool client::has(string_view keyword) const {
        return detail::extension(*_held(), keyword) != nullptr;
    }

    auto client::extension(string_view keyword) const -> string {
        const string* e = detail::extension(*_held(), keyword);
        return e ? *e : string();
    }

    uint64_t client::max_size() const {
        const string* e = detail::extension(*_held(), "SIZE");
        uint64_t n = 0;
        if (e) {
            for (char c : e->as_string_view()) {
                if (c < '0' || c > '9') {
                    break;
                }
                const uint64_t d = uint64_t(c - '0');
                if (n > (UINT64_MAX - d) / 10) {
                    return 0;   // a number past 2^64 - 1: no limit announced, as a SIZE without one (RFC 1870 §4 sets no bound)
                }
                n = n * 10 + d;
            }
        }
        return n;
    }

    bool client::is_tls() const {
        return _held()->tls;
    }

    async::task<expected<client, io::error>> client::async_connect(string url, options o) {
        detail::dkim_signer_checked(o, "net::smtp::client::connect");
        return _co_connect(std::move(url), std::move(o));
    }

    async::task<expected<client, io::error>> client::_co_connect(string url, options o) noexcept {
        auto t = detail::smtp_target(url);
        if (!t) {
            co_return net::detail::fail(t);
        }
        if (auto ok = detail::hostname_checked(o.hostname.as_string_view()); !ok) {
            co_return net::detail::fail(ok);
        }
        auto s = detail::new_state(*t, o);
        auto opened = co_await detail::stoppable(detail::open(s, *t), s);
        if (!opened) {
            co_return net::detail::fail(opened);
        }
        co_return client(*opened);
    }

    auto client::_co_void(async::task<expected<reply, io::error>> t) noexcept -> async::task<expected<void, io::error>> {
        auto r = co_await std::move(t);
        if (!r) {
            co_return net::detail::fail(r);
        }
        co_return expected<void, io::error>();
    }

    namespace detail {
        tls_rpt::result_type tls_failure_of(crypto::x509::reason r) noexcept {
            switch (r) {
                case crypto::x509::reason::hostname_mismatch: return tls_rpt::result_type::certificate_host_mismatch;
                case crypto::x509::reason::expired:
                case crypto::x509::reason::not_yet_valid: return tls_rpt::result_type::certificate_expired;
                case crypto::x509::reason::unknown_authority: return tls_rpt::result_type::certificate_not_trusted;
                default: return tls_rpt::result_type::validation_failure;
            }
        }

        optional<tls_rpt::result_type> tls_failure_of(const io::error& e) noexcept {
            if (e.code() == errc::smtp_tls_required) {
                return tls_rpt::result_type::starttls_not_supported;
            }
            if (auto r = net::tls::certificate_reason(e)) {
                return tls_failure_of(*r);
            }
            if (e.code().category() == net::tls::category()) {
                return tls_rpt::result_type::validation_failure;
            }
            return nullopt;
        }

        optional<pair<tls_rpt::result_type, string>> chain_failure(const ClientState& s, const string& host, const net::tls::config& c) {
            auto st = net::tls::state_of(s.wire->c);
            if (!st || st->peer_certificates.empty()) {
                return nullopt;
            }
            crypto::x509::verify_options v;
            v.roots = c.roots;
            for (size_t i = 1; i < st->peer_certificates.size(); ++i) {
                v.intermediates.add(st->peer_certificates[i]);
            }
            const string name = c.server_name.empty() ? host : c.server_name;
            array<uint8_t, 16> address{};
            vector<byte> ip_bytes;
            if (auto ip = net::ip_address::parse(name)) {
                address = ip->bytes();
                const bool v4 = ip->is_v4();
                // the field keeps its bytes with their owner (DESIGN 838 pt 2, 827): a
                // copy of the address's 4 or 16, alive until the verification ends
                const byte* at = reinterpret_cast<const byte*>(address.data()) + (v4 ? 12 : 0);
                ip_bytes = vector<byte>(at, at + (v4 ? 4 : 16));
                v.ip = ip_bytes.as_slice();
            } else {
                v.dns_name = name;
            }
            auto verified = st->peer_certificates[0].verify(v);
            if (verified) {
                return nullopt;
            }
            return pair<tls_rpt::result_type, string>(tls_failure_of(verified.error().reason()), verified.error().message());
        }

        void record_session(const smtp::options& o, tls_rpt::session base, const string& host, const ClientState* s, optional<tls_rpt::result_type> failure, const string& reason) {
            if (!o.tls_report) {
                return;
            }
            base.receiving_mx_hostname = host;
            base.failure = failure;
            base.failure_reason_code = reason;
            if (s) {
                std::string_view g = s->greeting.as_string_view();
                base.receiving_mx_helo = string(g.substr(0, g.find_first_of(" \n")));
                if (s->local.address().is_v4() || s->local.address().is_v6()) {
                    base.sending_mta_ip = s->local.address();
                }
                if (s->remote.address().is_v4() || s->remote.address().is_v6()) {
                    base.receiving_ip = s->remote.address();
                }
            }
            o.tls_report->add(base);
        }

        async::task<optional<mta_sts::policy>> delivery_policy(string domain, smtp::options o) {
            // rules-lint: ok short: a domain
            std::string d = mta_sts::detail::sts_domain(domain.as_string_view());
            if (!o.mta_sts || d.empty()) {
                co_return nullopt;
            }
            tracked_ptr<mta_sts::detail::StsCacheState> c = o.mta_sts_cache ? mta_sts::detail::StsCacheAccess::state(*o.mta_sts_cache) : mta_sts::detail::process_sts_cache();
            net::http::client http;
            http.tls.roots = o.tls.roots;
            http.connect_timeout = o.connect_timeout;
            auto applied = co_await mta_sts::detail::sts_apply(c, d, o.dns, http, 60 * second);
            if (applied.failure != mta_sts::detail::StsFailure::none && o.tls_report) {
                tls_rpt::session s;
                s.domain = string(d);
                s.type = tls_rpt::policy_type::sts;
                s.failure = applied.failure == mta_sts::detail::StsFailure::webpki ? tls_rpt::result_type::sts_webpki_invalid
                            : applied.failure == mta_sts::detail::StsFailure::invalid ? tls_rpt::result_type::sts_policy_invalid
                            : tls_rpt::result_type::sts_policy_fetch_error;
                s.receiving_mx_hostname = string("mta-sts." + d);
                o.tls_report->add(s);
            }
            if (!applied.found || applied.found->mode == mta_sts::mode::none) {
                co_return nullopt;
            }
            co_return std::move(applied.found);
        }

        // DANE for SMTP (RFC 7672): the MX records validated; secure: the exchangers' TLSA records looked up
        // (each validated), insecure: as without DANE. The MX hosts by preference, as lookup_mx orders them
        struct DaneMx {
            expected<vector<net::dns::mx>, io::error> mx = unexpected(io::error());
            bool secure = false;
        };

        async::task<DaneMx> dane_mx(string name, net::dns::options o) {
            DaneMx out;
            o.dnssec = true;
            auto a = co_await net::dns::async_ask(name, net::dns::type::mx, o);
            if (!a) {
                out.mx = unexpected(a.error());   // bogus (dnssec_bogus) or indeterminate: the domain deferred (§2.2.1)
                co_return out;
            }
            if (a->rcode == net::dns::nxdomain) {
                out.mx = unexpected(net_error(errc::host_not_found, "lookup", name));
                co_return out;
            }
            vector<net::dns::mx> list;
            // the MX records of the domain's own name (at the end of its chain), never another owner's
            for (auto& r : net::detail::dns_chain_end(*a, name, uint16_t(net::dns::type::mx))) {
                std::string_view d = r.data.as_string_view();
                const size_t sp = d.find(' ');
                if (sp == std::string_view::npos) {
                    continue;
                }
                net::dns::mx m;
                m.preference = uint16_t(std::atoi(std::string(d.substr(0, sp)).c_str()));
                m.host = string(d.substr(sp + 1));
                list.push_back(m);
            }
            if (list.empty()) {
                out.mx = unexpected(net_error(errc::no_data, "lookup", name));
                co_return out;
            }
            net::detail::dns_order_mx(list);
            out.mx = std::move(list);
            out.secure = a->security == net::dns::security::secure;
            co_return out;
        }

        async::task<expected<smtp::receipt, io::error>> deliver_domain(string domain, smtp::envelope e, string data, smtp::options o) noexcept {
            vector<string> hosts;
            // a mail domain is a full name (RFC 5321 §2.3.5): asked as one, no search list
            const string mx_name = domain.as_string_view().ends_with('.') ? domain : string::concat(domain, ".");
            bool mx_secure = false;
            expected<vector<net::dns::mx>, io::error> mx = unexpected(io::error());
            if (o.dane) {
                DaneMx d = co_await dane_mx(mx_name, o.dns);
                mx = std::move(d.mx);
                mx_secure = d.secure;
            } else {
                mx = co_await net::dns::async_lookup_mx(mx_name, o.dns);
            }
            if (mx) {
                for (auto& m : *mx) {
                    std::string h(m.host.as_string_view());
                    if (!h.empty() && h.back() == '.') {
                        h.pop_back();
                    }
                    if (h.empty()) {
                        continue;   // a null MX (RFC 7505): the domain takes no mail
                    }
                    hosts.push_back(string(h));
                }
                if (hosts.empty()) {
                    co_return fail(net_error(errc::smtp_reply, "smtp MX", string::concat("556 5.1.10 ", domain, " takes no mail (null MX)")));
                }
            } else if (mx.error().code() == errc::no_data || mx.error().code() == errc::host_not_found) {
                if (mx.error().code() == errc::host_not_found) {
                    co_return fail(mx);
                }
                hosts.push_back(domain);
            } else {
                co_return fail(mx);
            }
            optional<mta_sts::policy> sts = co_await delivery_policy(domain, o);
            const bool enforce = sts && sts->mode == mta_sts::mode::enforce;
            tls_rpt::session base;
            if (sts) {
                base = tls_rpt::session::of(*sts);
            } else {
                base.domain = string(mta_sts::detail::sts_domain(domain.as_string_view()));
            }
            if (sts) {
                // §4.1: the hosts of the policy's patterns; under testing the others are reported and kept
                vector<string> kept;
                for (auto& h : hosts) {
                    if (sts->matches(h)) {
                        kept.push_back(h);
                        continue;
                    }
                    record_session(o, base, h, nullptr, tls_rpt::result_type::validation_failure, string("mx host not in the MTA-STS policy"));
                    if (!enforce) {
                        kept.push_back(h);
                    }
                }
                hosts = std::move(kept);
                if (hosts.empty()) {
                    co_return fail(net_error(errc::smtp_tls_required, "smtp MTA-STS", string::concat("no exchanger of ", domain, " matches its MTA-STS policy")));
                }
            }
            smtp::options ho = o;
            // no credentials of o go to an exchanger, whatever the TLS: a
            // recipient's server is not authenticated to (RFC 5321), and a
            // submission password would reach a stranger's server
            ho.username = string();
            ho.password.clear();
            ho.oauth_token.clear();
            ho.auth = string();
            if (enforce) {
                // §5: STARTTLS, TLS 1.2 at least, the certificate verified for the exchanger's name
                ho.starttls = true;
                ho.require_tls = true;
                ho.tls.insecure_skip_verify = false;
                if (ho.tls.min_version < net::tls::version::tls12) {
                    ho.tls.min_version = net::tls::version::tls12;
                }
            } else {
                // without a policy to enforce, TLS between MTAs is opportunistic
                // and unauthenticated (RFC 7435, RFC 7672 §1.3, as Postfix and
                // the other MTAs have it): a self-signed or mismatched
                // certificate does not stop the delivery (net-mail-cloud 10);
                // the chain is checked after, for TLS-RPT. Such a session is
                // never put into the session cache (a later handshake that
                // verifies would resume it unchecked)
                ho.tls.insecure_skip_verify = true;
                ho.tls.session_cache.reset();
            }
            // the chain checked after the session when it was taken unchecked
            // here, not when the program asked for no check itself
            const bool check_after = !enforce && !o.tls.insecure_skip_verify;
            const uint16_t port = o.port ? o.port : 25;
            io::error last;
            for (auto& h : hosts) {
                // rules-lint: ok short: a host
                std::string host(h.as_string_view());
                if (host.find(':') != std::string::npos) {
                    host = "[" + host + "]";
                }
                SmtpTarget t;
                t.address = string(host + ":" + std::to_string(port));
                t.host = h;
                // RFC 7672 §2.2: a secure MX's exchanger with secure TLSA records of usable usages (DANE-TA,
                // DANE-EE; PKIX-* unusable for SMTP, §3.1.3) gets STARTTLS required and its chain matched to them,
                // before MTA-STS (RFC 8461 §2); a secure non-empty TLSA RRset of no usable record makes TLS
                // mandatory, unauthenticated; TLSA bogus or indeterminate: the exchanger skipped
                smtp::options hd = ho;
                bool dane_host = false;
                bool tls_mandatory = false;
                if (mx_secure) {
                    auto tlsa = co_await net::detail::dns_lookup_tlsa_set(h, port, string("tcp"), o.dns, async::stop_token());
                    if (!tlsa) {
                        last = tlsa.error();
                        continue;
                    }
                    vector<net::dns::tlsa> usable;
                    for (auto& r : tlsa->usable) {
                        if (r.usage == net::dns::tlsa_usage::dane_ee || r.usage == net::dns::tlsa_usage::dane_ta) {
                            usable.push_back(r);
                        }
                    }
                    tls_mandatory = usable.empty() && tlsa->records > 0;
                    if (tls_mandatory) {
                        hd.starttls = true;
                        hd.require_tls = true;   // the certificate as ho takes it (unauthenticated unless MTA-STS enforces)
                    }
                    if (!usable.empty()) {
                        // its address through the same validating resolver (RFC 7672 §2.2.2: the A and AAAA
                        // records secure too), the connection made to it, the name kept for SNI and DANE-TA
                        net::dns::options vo = o.dns;
                        vo.dnssec = true;
                        auto addresses = co_await net::dns::async_lookup(h, vo);
                        if (!addresses || addresses->empty()) {
                            last = addresses ? net_error(errc::host_not_found, "lookup", h) : addresses.error();
                            continue;
                        }
                        const ip_address& ip = (*addresses)[0];
                        t.address = ip.is_v4() ? string::concat(ip.to_string(), ":", string(std::to_string(port)))
                                               : string::concat("[", ip.to_string(), "]:", string(std::to_string(port)));
                        dane_host = true;
                        hd.starttls = true;
                        hd.require_tls = true;
                        hd.tls.dane = std::move(usable);
                        hd.tls.server_name = h;   // DANE-TA's reference identifier: the MX host (§3.2.2)
                        hd.tls.insecure_skip_verify = false;
                        hd.tls.session_cache.reset();
                        if (hd.tls.min_version < net::tls::version::tls12) {
                            hd.tls.min_version = net::tls::version::tls12;
                        }
                    }
                }
                auto s = new_state(t, dane_host || tls_mandatory ? hd : ho);
                auto opened = co_await stoppable(open(s, t), s);
                if (!opened) {
                    last = opened.error();
                    if (auto f = tls_failure_of(last)) {
                        record_session(o, base, h, s.get(), f, last.message());
                        if (enforce) {
                            last = net_error(errc::smtp_tls_required, "smtp MTA-STS", string::concat(h, ": ", last.message()));
                        }
                    }
                    auto r = reply_of(last);
                    if (r && r->code >= 500) {
                        co_return fail(opened);   // a permanent refusal: no other exchanger asked
                    }
                    continue;
                }
                if ((*opened)->tls) {
                    auto failed = check_after && !dane_host ? chain_failure(**opened, h, o.tls) : nullopt;   // a DANE host's chain was matched in the handshake
                    if (failed) {
                        record_session(o, base, h, opened->get(), failed->first, failed->second);
                    } else {
                        record_session(o, base, h, opened->get(), nullopt, string());
                    }
                } else {
                    record_session(o, base, h, opened->get(), tls_rpt::result_type::starttls_not_supported, string("the exchanger offered no STARTTLS"));
                }
                auto r = co_await stoppable(transact(s, e, data, true), s);
                (void)co_await quit(s);
                if (!r) {
                    auto rep = reply_of(r.error());
                    if (!rep || rep->code < 500) {
                        last = r.error();
                        continue;
                    }
                }
                co_return r;
            }
            co_return fail(last);
        }

        async::task<expected<smtp::receipt, io::error>> deliver_all(encoding::email m, smtp::options o) noexcept {
            auto sending = sending_envelope(m, o);
            if (!sending) {
                co_return fail(sending);
            }
            if (auto ok = hostname_checked(o.hostname.as_string_view()); !ok) {
                co_return fail(ok);
            }
            smtp::envelope e = std::move(*sending);
            // the addresses checked once, before any lookup, not on each
            // exchanger dialled: what an exchanger would never be sent fails
            // the delivery at once (EINVAL)
            if (auto ok = envelope_checked(e); !ok) {
                co_return fail(ok);
            }
            encoding::email::write_options w;
            w.write_bcc = false;
            string data;
            optional<io::error> refused;
            try {
                data = m.to_string(w);
            } catch (const invalid_argument& x) {
                refused = unwritable(x.what());
            }
            if (refused) {
                co_return fail(*refused);
            }
            // the recipients by domain, in their order
            vector<string> domains;
            vector<vector<string>> groups;
            for (auto& r : e.to) {
                auto at = r.as_string_view().rfind('@');
                string d = at == std::string_view::npos ? string() : string(r.as_string_view().substr(at + 1));
                std::string lower = smtp_uppered(d.as_string_view());
                size_t k = 0;
                for (; k < domains.size(); ++k) {
                    if (smtp_iequal(domains[k].as_string_view(), lower)) {
                        break;
                    }
                }
                if (k == domains.size()) {
                    domains.push_back(d);
                    groups.push_back(vector<string>());
                }
                groups[k].push_back(r);
            }
            smtp::receipt out;
            bool any = false;
            optional<io::error> last;
            for (size_t k = 0; k < domains.size(); ++k) {
                smtp::envelope de = e;
                de.to = groups[k];
                auto r = co_await deliver_domain(domains[k], de, data, o);
                if (r) {
                    any = true;
                    out.reply = r->reply;
                    for (auto& x : r->rejected) {
                        out.rejected.push_back(x);
                    }
                    continue;
                }
                last = r.error();
                smtp::reply rep = reply_of(r.error()).value_or(smtp::reply{0, string(), r.error().message()});
                for (auto& t : groups[k]) {
                    out.rejected.push_back(rejection{t, rep});
                }
            }
            if (!any) {
                co_return fail(*last);
            }
            co_return out;
        }
    }
}

namespace sgcl::inline v1::net::smtp {
    auto client::_co_refused(io::error e) noexcept -> async::task<expected<reply, io::error>> {
        co_return unexpected(std::move(e));
    }
}

namespace sgcl::inline v1::net::smtp {
    expected<receipt, io::error> send(const string& url, const encoding::email& m, const options& o) {
        detail::dkim_signer_checked(o, "net::smtp::send");
        return detail::one_shot(url, m, o).wait();
    }

    async::task<expected<receipt, io::error>> async_send(string url, encoding::email m, options o) {
        detail::dkim_signer_checked(o, "net::smtp::send");
        return detail::one_shot(std::move(url), std::move(m), std::move(o));
    }

    expected<receipt, io::error> deliver(const encoding::email& m, const options& o) {
        detail::dkim_signer_checked(o, "net::smtp::deliver");
        return detail::deliver_all(m, o).wait();
    }

    async::task<expected<receipt, io::error>> async_deliver(encoding::email m, options o) {
        detail::dkim_signer_checked(o, "net::smtp::deliver");
        return detail::deliver_all(std::move(m), std::move(o));
    }
}
