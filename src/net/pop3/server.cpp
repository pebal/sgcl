//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/pop3/server.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/net/pop3/server.h>
#if SGCL_SIMULATION
#include <src/sim/hooks.h>
#endif
#include <sgcl/async/coroutine.h>
#include <sgcl/async/scheduler.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/connection_buffer.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/async/wait_group.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/error.h>
#include <sgcl/net/imap/error.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/sasl.h>
#include <sgcl/net/socket.h>
#include <sgcl/net/tls.h>
#include <src/core/detail/counted_memory.h>
#include <src/net/pop3/detail/session.h>
#include <src/net/pop3/detail/wire.h>
#include <src/net/detail/secret_base64.h>
#include <src/net/detail/scram_end.h>
#include <sgcl/crypto/secure_zero.h>
#include <src/net/connection_state.h>
#include <src/net/pop3/server_state.h>
#include <src/net/detail/lent.h>
#include <src/net/detail/run_hostname.h>   // the host name the run gives (DESIGN 1461)

#include <atomic>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <iostream>
#include <chrono>
#include <mutex>
#include <string>
#include <string_view>
#include <unistd.h>
#include <utility>

namespace sgcl::inline v1::net::pop3 {
    namespace detail {
        void Pop3Session::put_body() {
            if (pop3_put_multiline_part(out, body.as_string_view().substr(0, body_end), body_at, body_line_start, BodyPart)) {
                body = string();
                body_open = false;
            }
        }

        void Pop3Session::release() {
            if (locked) {
                server->unlock_user(user);
                locked = false;
            }
            sgcl::detail::CountedVector<Message>().swap(messages);   // nothing reads the listing after the maildrop's release
        }

        void Pop3Session::greet() {
            std::string g(cfg->greeting.as_string_view());
            if (cfg->apop_secret) {
                uint64_t n = server->sequence.fetch_add(1);
#if SGCL_SIMULATION
                timestamp = "<" + std::to_string(sim::detail::process_id()) + "." + std::to_string(n) + "." +
                            std::to_string(sim::detail::wall_now_ns() / 1000000) +   // the run's wall clock
#else
                timestamp = "<" + std::to_string(::getpid()) + "." + std::to_string(n) + "." +
                            std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count()) +
#endif
                            "@" + std::string(cfg->hostname.as_string_view()) + ">";
                g += " " + timestamp;
            }
            ok(g);
        }

        void Pop3Session::capabilities() {
            ok("Capability list follows");
            out += "TOP\r\nUIDL\r\nRESP-CODES\r\nAUTH-RESP-CODE\r\nPIPELINING\r\nEXPIRE NEVER\r\nLOGIN-DELAY 0\r\n";
            if (state == State::authorization) {
                if (!clear_text_refused()) {
                    out += "USER\r\nSASL";
                    out += scram_list();
                    out += " PLAIN\r\n";
                }
                if (cfg->tls && !tls) {
                    out += "STLS\r\n";
                }
            }
            out += "IMPLEMENTATION sgcl\r\n.\r\n";
        }

        auto Pop3Session::scram_list() const -> std::string {
            if (!cfg->scram_credentials) {
                return std::string();
            }
            return !cb_exporter.empty() ? " SCRAM-SHA-256-PLUS SCRAM-SHA-256 SCRAM-SHA-1-PLUS SCRAM-SHA-1" : " SCRAM-SHA-256 SCRAM-SHA-1";
        }

        auto Pop3Session::scram_line(std::string_view line) -> Step {
            wipe_line = true;   // a SCRAM line (the client-final carries the proof): its base64 zeroed by the driver, as AUTH's
            if (line == "*") {
                net::detail::end_scram(scram);
                err("Authentication cancelled");
                return Step::more;
            }
            // decoded into a wiping buffer, never a string: the client-final
            // carries the proof (RULES 3.17); zeroed when this call returns
            crypto::secret_bytes decoded;
            if (!net::detail::decode_base64_secret(line, decoded)) {
                net::detail::end_scram(scram);
                err("Invalid base64");
                return Step::more;
            }
            const std::string_view t = net::detail::secret_view(decoded);
            auto challenge = [this](const string& m) {
                out += "+ ";
                out += encoding::base64::standard.encode(m.as_span()).as_string_view();
                out += "\r\n";
            };
            if (scram_round == 0) {
                if (scram_plus != t.starts_with("p=")) {
                    net::detail::end_scram(scram);
                    return failed_login();
                }
                auto sf = scram->first(t);
                if (!sf) {
                    net::detail::end_scram(scram);
                    return failed_login();
                }
                challenge(*sf);
                scram_round = 1;
                return Step::more;
            }
            if (scram_round == 1) {
                auto v = scram->final(t);
                if (!v || (!scram->authzid().empty() && scram->authzid() != scram->user())) {
                    net::detail::end_scram(scram);
                    return failed_login();
                }
                challenge(*v);
                scram_round = 2;
                return Step::more;
            }
            const string who = scram->user();
            net::detail::end_scram(scram);
            if (!t.empty()) {
                return failed_login();
            }
            return login(std::string(who.as_string_view()));
        }

        bool Pop3Session::password_ok(const std::string& u, std::string_view p) {
            if (cfg->check_password) {
                return cfg->check_password(string(u), p);
            }
            return cfg->backend.has_authenticate() && cfg->backend.authenticate(u, p);
        }

        auto Pop3Session::login(const std::string& u) -> Step {
            if (!server->lock_user(u)) {
                err("[IN-USE] Maildrop already locked");
                return Step::more;
            }
            locked = true;
            user = u;
            auto box = cfg->backend.open(u, "INBOX");
            if (!box) {
                cfg->report(string::concat("open INBOX of ", string(u), ": ", box.error().message()));
                err("[SYS/TEMP] Maildrop unavailable");
                server->unlock_user(u);
                locked = false;
                return Step::more;
            }
            uid_validity = box->uid_validity;
            messages.clear();
            uint64_t total = 0;
            for (auto& m : box->messages) {
                messages.push_back(Message{m.uid, m.size, false});
                total += m.size;
            }
            state = State::transaction;
            ok("Maildrop has " + std::to_string(messages.size()) + " messages (" + std::to_string(total) + " octets)");
            return Step::more;
        }

        auto Pop3Session::failed_login() -> Step {
            if (cfg->max_auth_failures > 0 && ++failures >= cfg->max_auth_failures) {
                err("[AUTH] Too many failures");
                return Step::close;
            }
            err("[AUTH] Authentication failed");
            return Step::more;
        }

        auto Pop3Session::sasl_response(std::string_view line) -> Step {
            sasl_plain = false;
            if (line == "*") {
                err("Authentication cancelled");
                return Step::more;
            }
            // the answer in a wiping buffer (it holds the password), the
            // base64 line zeroed by the driver; the buffer dies with this call
            wipe_line = true;
            crypto::secret_bytes decoded;
            if (!net::detail::decode_base64_secret(line, decoded)) {
                err("Invalid base64");
                return Step::more;
            }
            const std::string_view v = net::detail::secret_view(decoded);
            size_t a = v.find('\0');
            size_t b = a == std::string_view::npos ? a : v.find('\0', a + 1);
            if (b == std::string_view::npos) {
                return failed_login();
            }
            std::string authz(v.substr(0, a)), authc(v.substr(a + 1, b - a - 1));
            const std::string_view pass = v.substr(b + 1);
            if ((!authz.empty() && authz != authc) || !password_ok(authc, pass)) {
                return failed_login();
            }
            return login(authc);
        }

        auto Pop3Session::command(std::string_view line) -> Step {
                if (sasl_plain) {
                    return sasl_response(line);
                }
                if (scram) {
                    return scram_line(line);
                }
                size_t sp = line.find(' ');
                std::string_view verb = line.substr(0, sp);
                std::string_view args = sp == std::string_view::npos ? std::string_view() : line.substr(sp + 1);
                std::string_view arg1 = args.substr(0, args.find(' '));
                std::string_view arg2 = args.find(' ') == std::string_view::npos ? std::string_view() : args.substr(args.find(' ') + 1);
                auto is = [&](std::string_view v) { return pop3_iequal(verb, v); };
                if (is("CAPA")) {
                    capabilities();
                    return Step::more;
                }
                if (is("QUIT")) {
                    if (state == State::transaction) {
                        vector<uint32_t> gone;
                        for (auto& m : messages) {
                            if (m.deleted) {
                                gone.push_back(m.uid);
                            }
                        }
                        if (!gone.empty()) {
                            // only from the maildrop this session read (INBOX made again
                            // meanwhile by another program: its UIDs are other messages)
                            auto r = cfg->backend.expunge(user, "INBOX", gone, uid_validity);
                            if (!r) {
                                cfg->report(string::concat("expunge INBOX of ", string(user), ": ", r.error().message()));
                                // INBOX made again meanwhile: those messages are gone for good
                                err(r.error().code() == make_error_code(net::imap::errc::validity_changed) ? "[SYS/PERM] Some deleted messages not removed"
                                                                                                          : "[SYS/TEMP] Some deleted messages not removed");
                                state = State::done;
                                return Step::close;
                            }
                        }
                    }
                    state = State::done;
                    release();   // before the reply: a client that logs in again at once finds the maildrop free
                    ok("Bye");
                    return Step::close;
                }
                if (state == State::authorization) {
                    if (is("PASS") || is("AUTH")) {
                        // the password (PASS's, AUTH PLAIN's initial response)
                        // zeroed by pop3_answer whatever the answer, a refusal
                        // before the check (not over TLS, no USER yet) included
                        wipe_line = true;
                    }
                    if (is("STLS")) {
                        if (!cfg->tls || tls) {
                            err(tls ? "Already in TLS" : "STLS not available");
                            return Step::more;
                        }
                        ok("Begin TLS negotiation");
                        return Step::starttls;
                    }
                    if ((is("USER") || is("PASS") || is("APOP") || is("AUTH")) && clear_text_refused()) {
                        err("[AUTH] Credentials only over TLS: use STLS first");
                        return Step::more;
                    }
                    if (is("USER")) {
                        if (args.empty()) {
                            err("Missing user name");
                            return Step::more;
                        }
                        pending_user = std::string(args);
                        ok("Send PASS");
                        return Step::more;
                    }
                    if (is("PASS")) {
                        if (pending_user.empty()) {
                            err("USER first");
                            return Step::more;
                        }
                        std::string u = pending_user;
                        pending_user.clear();
                        if (!password_ok(u, args)) {
                            return failed_login();
                        }
                        return login(u);
                    }
                    if (is("APOP")) {
                        if (!cfg->apop_secret || arg2.size() != 32) {
                            if (!cfg->apop_secret) {
                                err("APOP not available");
                                return Step::more;
                            }
                            return failed_login();
                        }
                        auto secret = cfg->apop_secret(string(arg1));
                        if (!secret) {
                            return failed_login();
                        }
                        std::string want = apop_digest(timestamp, secret->as_string_view());
                        unsigned diff = 0;
                        for (size_t i = 0; i < 32; ++i) {
                            char c = arg2[i];
                            c = char(c + (unsigned(c - 'A') < 6u) * 32);
                            diff |= unsigned(c != want[i]);
                        }
                        if (diff) {
                            return failed_login();
                        }
                        return login(std::string(arg1));
                    }
                    if (is("AUTH")) {
                        if (args.empty()) {
                            ok("Methods follow");
                            const std::string list = scram_list();
                            for (std::string_view m = list; !m.empty();) {
                                m.remove_prefix(1);
                                const size_t sp = m.find(' ');
                                out += m.substr(0, sp);
                                out += "\r\n";
                                m = sp == std::string_view::npos ? std::string_view() : m.substr(sp);
                            }
                            out += "PLAIN\r\n.\r\n";
                            return Step::more;
                        }
                        std::string mech(arg1);
                        for (auto& c : mech) {
                            c = char(std::toupper(uint8_t(c)));
                        }
                        const bool plus = mech.size() > 5 && mech.substr(mech.size() - 5) == "-PLUS";
                        const std::string base = plus ? mech.substr(0, mech.size() - 5) : mech;
                        if (cfg->scram_credentials && (base == "SCRAM-SHA-256" || base == "SCRAM-SHA-1") && (!plus || !cb_exporter.empty())) {
                            const sasl::scram_hash h = base == "SCRAM-SHA-1" ? sasl::scram_hash::sha1 : sasl::scram_hash::sha256;
                            auto lookup = cfg->scram_credentials;
                            sasl::scram_server::options so;
                            so.tls_exporter = cb_exporter;
                            so.tls_server_end_point = cb_end_point;
                            so.plus_offered = !cb_exporter.empty();
                            scram.emplace(h, [lookup, h](const string& user) {
                                return lookup(user, h);
                            }, so);
                            scram_plus = plus;
                            scram_round = 0;
                            if (!arg2.empty()) {
                                return scram_line(arg2);
                            }
                            out += "+ \r\n";
                            return Step::more;
                        }
                        if (!pop3_iequal(arg1, "PLAIN")) {
                            err("Unsupported mechanism");
                            return Step::more;
                        }
                        if (!arg2.empty()) {
                            return sasl_response(arg2 == "=" ? std::string_view() : arg2);
                        }
                        sasl_plain = true;
                        out += "+ \r\n";
                        return Step::more;
                    }
                    err("Not in this state");
                    return Step::more;
                }
                // TRANSACTION
                if (is("STAT")) {
                    size_t n = 0;
                    uint64_t size = 0;
                    for (auto& m : messages) {
                        if (!m.deleted) {
                            ++n;
                            size += m.size;
                        }
                    }
                    ok(std::to_string(n) + " " + std::to_string(size));
                    return Step::more;
                }
                if (is("LIST") || is("UIDL")) {
                    bool uidl = is("UIDL");
                    if (!args.empty()) {
                        Message* m = number(arg1);
                        if (!m) {
                            err("No such message");
                            return Step::more;
                        }
                        ok(std::string(arg1) + " " + (uidl ? uid_of(*m) : std::to_string(m->size)));
                        return Step::more;
                    }
                    ok(uidl ? "Unique ids follow" : "Scan listing follows");
                    for (size_t i = 0; i < messages.size(); ++i) {
                        if (!messages[i].deleted) {
                            out += std::to_string(i + 1);
                            out += ' ';
                            out += uidl ? uid_of(messages[i]) : std::to_string(messages[i].size);
                            out += "\r\n";
                        }
                    }
                    out += ".\r\n";
                    return Step::more;
                }
                if (is("RETR") || is("TOP")) {
                    bool top = is("TOP");
                    Message* m = number(arg1);
                    uint64_t lines = 0;
                    if (top) {
                        bool good = !arg2.empty() && arg2.size() <= 10;
                        for (char c : good ? arg2 : std::string_view()) {
                            good &= c >= '0' && c <= '9';
                            lines = lines * 10 + uint64_t(c - '0');
                        }
                        if (!good) {
                            err("Syntax: TOP msg n");
                            return Step::more;
                        }
                    }
                    if (!m) {
                        err("No such message");
                        return Step::more;
                    }
                    auto text = cfg->backend.read(user, "INBOX", m->uid);
                    if (!text) {
                        err("[SYS/TEMP] The message cannot be read");
                        return Step::more;
                    }
                    std::string_view t = text->as_string_view();
                    if (top) {
                        // the head, the empty line, then n lines of the body
                        size_t head = t.find("\r\n\r\n");
                        size_t cut = head == std::string_view::npos ? t.size() : head + 4;
                        if (head == std::string_view::npos) {
                            size_t lf = t.find("\n\n");
                            cut = lf == std::string_view::npos ? t.size() : lf + 2;
                        }
                        size_t p = cut;
                        for (uint64_t k = 0; k < lines && p < t.size(); ++k) {
                            size_t nl = t.find('\n', p);
                            p = nl == std::string_view::npos ? t.size() : nl + 1;
                        }
                        t = t.substr(0, p);
                        ok("Top of message follows");
                    } else {
                        ok(std::to_string(m->size) + " octets");
                    }
                    body = *text;
                    body_end = t.size();
                    body_at = 0;
                    body_line_start = true;
                    body_open = true;
                    put_body();
                    return Step::more;
                }
                if (is("DELE")) {
                    Message* m = number(arg1);
                    if (!m) {
                        err("No such message");
                        return Step::more;
                    }
                    m->deleted = true;
                    ok("Marked to be deleted");
                    return Step::more;
                }
                if (is("RSET")) {
                    for (auto& m : messages) {
                        m.deleted = false;
                    }
                    ok("Maildrop has " + std::to_string(messages.size()) + " messages");
                    return Step::more;
                }
                if (is("NOOP")) {
                    ok("");
                    return Step::more;
                }
                if (is("PASS") || is("AUTH")) {
                    wipe_line = true;   // a password sent once logged in: refused, and zeroed as every other
                }
                err(is("STLS") || is("USER") || is("PASS") || is("APOP") || is("AUTH") ? "Not in this state" : "Unknown command");
                return Step::more;
            }

        auto pop3_answer(Pop3Session& session, std::string& line, Pop3Wire* wire) -> Pop3Session::Step {
            struct WipeLine {
                Pop3Session& session;
                std::string& line;
                Pop3Wire* wire;

                ~WipeLine() {
                    if (session.wipe_line) {
                        crypto::detail::secure_zero(line.data(), line.size());
                        if (wire) {
                            wire->wipe_line();
                        }
                        session.wipe_line = false;
                    }
                }
            } const wipe{session, line, wire};
            return session.command(line);
        }

        void bind_channel(Pop3Session& session, const net::connection& c) {
            if (!session.cfg->scram_credentials) {
                return;
            }
            if (auto e = sasl::channel_binding_data(c, sasl::channel_binding::tls_exporter)) {
                session.cb_exporter = std::move(*e);
            }
            if (auto p = sasl::channel_binding_data(c, sasl::channel_binding::tls_server_end_point)) {
                session.cb_end_point = std::move(*p);
            }
        }

        constinit std::atomic<void (*)()> server_close_test_hook = {nullptr};
        constinit std::atomic<void (*)()> server_link_test_hook = {nullptr};
        constinit std::atomic<void (*)()> server_look_test_hook = {nullptr};
        constinit std::atomic<void (*)()> server_closing_test_hook = {nullptr};

        async::task<> pop3_serve_connection(tracked_ptr<Pop3ServerImpl> s, tracked_ptr<Pop3ServerSettings> cfg, net::connection c, bool implicit_tls) noexcept {
            tracked_ptr node = make_tracked<Pop3ServerConn>(c);
            if (auto hook = server_link_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
                hook();
            }
            if (!s->link(node)) {
                // close() or shutdown() began before this connection was
                // linked, past their collection of the list: closed with no
                // greeting
                (void)co_await c.async_close();
                s->running.done();
                co_return;
            }
            // past the limit, or past the share of the peer's address
            // (max_connections_per_address, DESIGN 1044; checked second):
            // -ERR [SYS/TEMP] and the end, before a session or a block is
            // made. A connection without an IP address (a Unix socket's)
            // counts in no address
            const size_t active = s->active.fetch_add(1) + 1;
            bool refused = cfg->max_connections && active > cfg->max_connections;
            ip_address peer;   // the address this connection holds a place of; none (is_valid() false) when it holds none
            if (!refused && cfg->max_connections_per_address) {
                const ip_address a = c.remote_endpoint().address().unmap();
                if (a.is_v4() || a.is_v6()) {
                    if (s->enter_address(a, cfg->max_connections_per_address)) {
                        peer = a;
                    } else {
                        refused = true;
                    }
                }
            }
            if (refused) {
                c.set_write_deadline(sgcl::clock::now() + cfg->idle_timeout);
                (void)co_await net::detail::async_lent_write(c, std::string_view("-ERR [SYS/TEMP] Too many connections\r\n"));
                (void)co_await c.async_close();
                s->active.fetch_sub(1);
                s->unlink(node);
                s->running.done();
                co_return;
            }
            tracked_ptr session = make_tracked<Pop3Session>(cfg, s, implicit_tls);
            if (implicit_tls) {
                bind_channel(*session, c);
            }
            tracked_ptr wire = make_tracked<Pop3Wire>(c);
            // a session that ends on an exception (a defect) still closes
            // its connection and releases its slot and maildrop: the client
            // sees the end, not a hang (POP3 has no unsolicited reply)
            bool failed = false;
            string why;
            try {
                session->greet();
                Pop3Session::Step step = Pop3Session::Step::more;
                // rules-lint: ok a command line, at most 4096 bytes, across the replies' write
                std::string line;
                for (;;) {
                    // every whole line answered, the replies written together
                    for (;;) {
                        bool too_long = false;
                        if (!wire->take_line(line, 4096, too_long)) {
                            if (too_long) {
                                session->err("Line too long");
                                step = Pop3Session::Step::close;
                            }
                            break;
                        }
                        step = pop3_answer(*session, line, &*wire);   // a line with a password zeroed once answered, its copy and its bytes in the wire
                        if (step != Pop3Session::Step::more || session->out.size() >= 65536 || session->body_open) {
                            break;   // a long batch's replies written as they grow, the client reading meanwhile; a body before the next command
                        }
                    }
                    bool written = true;
                    while (!session->out.empty()) {
                        // what the socket takes at once without a frame (net's start_write);
                        // out is not touched until the rest is written
                        c.set_write_deadline(sgcl::clock::now() + cfg->idle_timeout);
                        auto st = net::detail::ConnectionAccess::impl(c).start_lent_write(
                            span<const byte>(reinterpret_cast<const byte*>(session->out.data()), session->out.size()));
                        expected<size_t, io::error> w = std::move(st.done);
                        if (st.rest) {
                            w = co_await std::move(*st.rest);
                        }
                        if (!w) {
                            written = false;
                            break;
                        }
                        if (session->body_open) {
                            session->out.clear();   // its room kept for the body's next part
                            session->put_body();
                        } else {
                            sgcl::detail::clear_buffer(session->out);   // a large reply's room not kept (DESIGN 561)
                        }
                    }
                    if (!written) {
                        break;
                    }
                    if (step == Pop3Session::Step::close) {
                        break;
                    }
                    if (step == Pop3Session::Step::starttls) {
                        wire->discard();   // what came pipelined in clear text is never part of the session
                        c.set_deadline(time_point());
                        auto t = co_await net::tls::async_server(c, *cfg->tls);
                        if (!t) {
                            break;
                        }
                        c = *t;   // the node keeps the raw connection: closing it ends this one
                        wire = make_tracked<Pop3Wire>(c);
                        session->tls = true;
                        bind_channel(*session, c);
                        step = Pop3Session::Step::more;
                        continue;
                    }
                    if (wire->buffered() && std::string_view(wire->buf).substr(wire->at).find('\n') != std::string_view::npos) {
                        continue;   // whole commands wait already: answered before more is read
                    }
                    if (auto hook = server_look_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
                        hook();
                    }
                    if (s->shutting_down.load()) {
                        // close() stores closed before shutting_down: a
                        // session that sees its shutting_down sees closed
                        // too, and ends without a word, as close() ends the
                        // sessions at once (its page); before, a session at
                        // this look while close() went on to its connections
                        // wrote the shutdown's -ERR first (DESIGN 1665)
                        if (s->closed.load()) {
                            break;
                        }
                        session->err("[SYS/TEMP] Server shutting down");
                        (void)co_await pop3_write(c, session->out);
                        break;
                    }
                    node->state.store(Pop3ServerConn::idle);
                    if (s->shutting_down.load()) {
                        break;
                    }
                    c.set_read_deadline(sgcl::clock::now() + cfg->idle_timeout);
                    expected<size_t, io::error> r = size_t(0);
                    for (;;) {   // the read without a frame of its own (net's try_read), as smtp's server reads
                        auto t = wire->try_fill();
                        if (t.done) {
                            r = std::move(t.result);
                            break;
                        }
                        if (t.slow) {
                            r = co_await wire->fill();
                            break;
                        }
                        if (auto ready = co_await t.ready; !ready) {
                            r = net::detail::fail(ready);
                            break;
                        }
                    }
                    int expected_state = Pop3ServerConn::idle;
                    if (!node->state.compare_exchange_strong(expected_state, Pop3ServerConn::active)) {
                        break;   // the shutdown took it while it waited
                    }
                    if (!r || *r == 0) {
                        break;   // an end without QUIT: nothing expunged (RFC 1939 §6)
                    }
                }
            } catch (const std::exception& e) {
                failed = true;
                why = string::concat("a session ended on an exception: ", e.what());
            } catch (...) {
                failed = true;
                why = string("a session ended on an exception");
            }
            if (failed) {
                cfg->report(why);
            }
            wire->discard();   // what the session never answered (a line past the limit, a command cut by the end) zeroed with it
            net::detail::end_scram(session->scram);   // a SCRAM exchange the connection's end cut: the user's keys dropped now
            (void)co_await c.async_close();
            session->release();
            std::string().swap(session->out);   // the reply's room, its keep included, given back with the session's end, not at its sweep (DESIGN 1413)
            if (peer.is_valid()) {
                s->leave_address(peer);   // the place of its address given back
            }
            s->active.fetch_sub(1);
            s->unlink(node);
            s->running.done();
            co_return;
        }
    }

    server::server() noexcept
    : _impl(make_tracked<detail::Pop3ServerImpl>()) {
    }

    void server::close() const {
        _impl->closed.store(true);   // first: a session's look at shutting_down (pop3_serve_connection)
        _impl->shutting_down.store(true);
        if (auto hook = detail::server_closing_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
            hook();
        }
        _impl->close_listeners();
        for (auto& n : _impl->snapshot()) {
            n->state.store(detail::Pop3ServerConn::closed);
            (void)n->c.close();
        }
        if (auto hook = detail::server_close_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
            hook();
        }
    }

    size_t server::connections() const noexcept {
        return _impl->active.load();
    }

    auto server::_co_serve(tracked_ptr<detail::Pop3ServerImpl> impl, tracked_ptr<detail::Pop3ServerSettings> cfg, net::listener l) noexcept -> async::task<expected<void, io::error>> {
        if (impl->shutting_down.load()) {
            (void)l.close();
            co_return io::detail::fail(net::detail::net_error(net::errc::server_closed, "serve", l.local_endpoint().to_string()));
        }
        {
            std::lock_guard<std::mutex> g(impl->lock);
            impl->listeners.push_back(l);
        }
        if (impl->shutting_down.load()) {
            (void)l.close();
        }
        for (;;) {
            auto c = co_await l.async_accept();
            if (!c) {
                if (impl->shutting_down.load()) {
                    co_return io::detail::fail(net::detail::net_error(net::errc::server_closed, "serve", l.local_endpoint().to_string()));
                }
                if (!async::detail::runtime_exiting()) {
                    cfg->report(string("accept: ") + c.error().message());
                }
                co_return io::detail::fail(c);
            }
            impl->running.add();
            async::go(detail::pop3_serve_connection(impl, cfg, *c, net::tls::state_of(*c).has_value()));
        }
    }

    auto server::_co_shutdown(tracked_ptr<detail::Pop3ServerImpl> impl) noexcept -> async::task<> {
        impl->shutting_down.store(true);
        impl->close_listeners();
        for (auto& n : impl->snapshot()) {
            int expected_state = detail::Pop3ServerConn::idle;
            if (n->state.compare_exchange_strong(expected_state, detail::Pop3ServerConn::closed)) {
                // rules-lint: ok short: a fixed reply
                std::string bye = "-ERR [SYS/TEMP] Server shutting down\r\n";
                (void)co_await detail::pop3_write(n->c, bye);
                (void)co_await n->c.async_close();
            }
        }
        co_await impl->running;
    }
}

namespace sgcl::inline v1::net::pop3 {
    namespace detail {
        void Pop3ServerSettings::report(const string& what) const {
            if (on_error) {
                // a hook of the log that throws never skips a connection's
                // cleanup (DESIGN 1144, as http's and dns's report)
                try {
                    on_error(what);
                } catch (...) {
                }
            } else {
                std::cerr << "pop3: " << what.as_string_view() << std::endl;
            }
        }

        Pop3Session::Pop3Session(tracked_ptr<Pop3ServerSettings> c, tracked_ptr<Pop3ServerImpl> s, bool implicit_tls)
        : cfg(std::move(c))
        , server(std::move(s))
        , tls(implicit_tls) {
        }

        void Pop3Session::ok(std::string_view text) {
            out += "+OK";
            if (!text.empty()) {
                out += ' ';
                out.append(text);
            }
            out += "\r\n";
        }

        void Pop3Session::err(std::string_view text) {
            out += "-ERR ";
            out.append(text);
            out += "\r\n";
        }

        auto Pop3Session::number(std::string_view arg) -> Message* {
            if (arg.empty() || arg.size() > 10) {
                return nullptr;
            }
            uint64_t n = 0;
            for (char c : arg) {
                if (c < '0' || c > '9') {
                    return nullptr;
                }
                n = n * 10 + uint64_t(c - '0');
            }
            if (n == 0 || n > messages.size() || messages[n - 1].deleted) {
                return nullptr;
            }
            return &messages[n - 1];
        }
    }

    auto server::_settings() const -> tracked_ptr<detail::Pop3ServerSettings> {
        tracked_ptr cfg = make_tracked<detail::Pop3ServerSettings>(io::detail::nonempty(backend, "sgcl::net::pop3::server: an empty backend"));
        cfg->check_password = check_password;
        cfg->apop_secret = apop_secret;
        cfg->scram_credentials = scram_credentials;
        cfg->tls = tls;
        cfg->allow_insecure_auth = allow_insecure_auth;
        cfg->idle_timeout = idle_timeout > duration::zero() ? idle_timeout : 10 * minute;
        cfg->max_connections = max_connections;
        cfg->max_connections_per_address = max_connections_per_address;
        cfg->max_auth_failures = max_auth_failures;
        cfg->greeting = greeting;
        if (!hostname.empty()) {
            cfg->hostname = hostname;
        } else {
            char name[256] = {};
            cfg->hostname = net::detail::run_hostname(name, sizeof name - 1) == 0 && name[0] ? string(name) : string("localhost");
        }
        cfg->on_error = on_error;
        return cfg;
    }

    auto server::async_serve(const net::listener& l) const -> async::task<expected<void, io::error>> {
        io::detail::held(l, "net::listener");   // an empty listener: its logic_error at the call, before a task (DESIGN 1100)
        return _co_serve(_impl, _settings(), l);
    }

    auto server::_co_serve_address(tracked_ptr<detail::Pop3ServerImpl> impl, tracked_ptr<detail::Pop3ServerSettings> cfg, string address) noexcept -> async::task<expected<void, io::error>> {
        auto l = co_await net::tcp::async_listen(address);
        if (!l) {
            co_return io::detail::fail(l);
        }
        co_return co_await _co_serve(impl, cfg, *l);
    }

    auto server::_co_serve_tls(tracked_ptr<detail::Pop3ServerImpl> impl, tracked_ptr<detail::Pop3ServerSettings> cfg, string address,
                                                                net::tls::config c) noexcept -> async::task<expected<void, io::error>> {
        auto l = co_await net::tls::async_listen(address, c);
        if (!l) {
            co_return io::detail::fail(l);
        }
        co_return co_await _co_serve(impl, cfg, *l);
    }
}
