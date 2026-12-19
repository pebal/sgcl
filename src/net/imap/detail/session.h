//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/async/select.h>

#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/function.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/imap/backend.h>
#include <sgcl/txt/encoding.h>
#include <src/net/imap/detail/deflate_conn.h>
#include <src/net/imap/detail/io.h>
#include <src/net/imap/detail/mime.h>
#include <src/net/imap/detail/response.h>
#include <src/net/imap/detail/search.h>
#include <src/net/imap/detail/server_state.h>
#include <src/net/imap/detail/syntax.h>
#include <src/core/detail/counted_memory.h>
#include <sgcl/net/imap/error.h>
#include <sgcl/net/imap/types.h>
#include <sgcl/core/detail/connection_buffer.h>
#include <sgcl/net/sasl.h>
#include <src/net/detail/scram_end.h>
#include <src/net/detail/secret_base64.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/net/tls.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/mutex.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/detail/text_checks.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/secure_zero.h>
#if SGCL_SIMULATION
#include <src/sim/hooks.h>
#endif

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <ctime>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

// One connection of an imap::server (RFC 9051 §3, §6): the greeting, then
// commands read whole (their literals with them, a continuation sent for a
// synchronizing one), each run against the state it is allowed in and
// answered; the updates of the selected mailbox announced where RFC 9051
// §7 lets them be. One task per connection; IDLE leaves the task reading
// for DONE while the hub's announcements are written by the task that
// made the change's wake.
namespace sgcl::inline v1::net::imap::detail {
    inline constexpr const char* ServerCapabilities =
        "IMAP4rev1 IMAP4rev2 LITERAL+ SASL-IR ENABLE IDLE NAMESPACE UIDPLUS UNSELECT MOVE CONDSTORE QRESYNC ESEARCH SEARCHRES SPECIAL-USE "
        "CREATE-SPECIAL-USE LIST-EXTENDED LIST-STATUS CHILDREN ID UTF8=ACCEPT SORT SORT=DISPLAY THREAD=ORDEREDSUBJECT THREAD=REFERENCES WITHIN "
        "BINARY STATUS=SIZE MULTIAPPEND";

    class Session {
    public:
        enum class State : uint8_t { not_authenticated, authenticated, selected, logout };

        Session(const tracked_ptr<ServerImpl>& s, const tracked_ptr<ServerSettings>& cfg, const net::connection& c, bool tls) noexcept
        : srv(s)
        , cfg(cfg)
        , conn(c)
        , tls(tls) {
            in.reset(c);
            in.secret_lines = true;   // a LOGIN's or an AUTHENTICATE's line grows cmd without a copy left behind (RULES 3.17)
        }

        tracked_ptr<ServerImpl> srv;
        tracked_ptr<ServerSettings> cfg;
        net::connection conn;
        // The session's own buffers (DESIGN 886, 1388, 1402): counted plain memory (src/core/detail/counted_memory.h), which
        // the collector's trigger counts while the session lives; zeroed where they held what was read and given back at the
        // session's end (let_go), never left to the sweep
        Reader in;   // plain: counted: the read block, 16 KB, fixed; zeroed and given back at the session's end (let_go); ImapDroppedPlain.ACommandNeverEndedLeavesNoPlainMemory, ImapDroppedPlain.ALiveSessionsBuffersAreCounted
        sgcl::detail::CountedString out;   // plain: counted: one reply being made, written and cleared before the next command, back to 1 MiB after a larger one (flush), given back at the session's end (let_go); ImapDroppedPlain.ACommandNeverEndedLeavesNoPlainMemory
        // plain: counted: the command being run with its literals, at most max_command_bytes and max_literal_bytes, zeroed and given back at the session's end (let_go); ImapDroppedPlain.ACommandNeverEndedLeavesNoPlainMemory, ImapDroppedPlain.ALiteralNeverEndedLeavesNoPlainMemory, ImapDroppedPlain.ALiveSessionsBuffersAreCounted
        sgcl::detail::CountedString cmd;   // the command being run, its literals inline
        std::string tag;   // plain: a name (the command's tag) (DESIGN 886)
        sgcl::detail::CountedString scratch;   // plain: counted: an argument of the command decoded, at most the command's own bound; zeroed and given back at the session's end (let_go); ImapDroppedPlain.ACommandNeverEndedLeavesNoPlainMemory
        State state = State::not_authenticated;
        string user;
        bool tls = false;
        bool compressed = false;
        bool utf8 = false;          // UTF8=ACCEPT or IMAP4rev2 enabled
        bool rev2 = false;
        bool condstore = false;
        bool qresync = false;
        tracked_ptr<View> view;
        string mailbox;
        // plain: the UIDs SEARCHRES saved, a UID a message at most (DESIGN 886)
        std::vector<uint32_t> saved;   // SEARCHRES: the UIDs SAVE kept
        int auth_failures = 0;
        async::mutex out_lock;
        std::atomic<bool> idling{false};
        bool ended = false;

        // --- output ---------------------------------------------------------

        async::task<bool> flush() noexcept {
            if (out.empty()) {
                co_return true;
            }
            auto r = co_await write_all(conn, out);
            // the room of a large reply given back past 1 MiB (a FETCH of
            // many messages writes 64 KiB at a time through it: kept)
            sgcl::detail::clear_buffer(out, size_t(1) << 20);
            co_return bool(r);
        }

        SGCL_API void tagged(std::string_view status, const char* code, std::string_view text);

        void ok(std::string_view text, const char* code = nullptr) {
            tagged("OK", code, text);
        }

        void no(std::string_view text, const char* code = nullptr) {
            tagged("NO", code, text);
        }

        void bad(std::string_view text, const char* code = nullptr) {
            tagged("BAD", code, text);
        }

        // A backend's failure as a tagged NO with its response code
        void no_of(const io::error& e, std::string_view what) {
            const char* code = response_code_of(e);
            std::string text(what);
            if (e.code().category() != category()) {
                cfg->report(string(std::string("backend: ") + std::string(e.message().as_string_view())));
            }
            no(text, code);
        }

        // A backend's call that may leave a change half-made when it throws
        // (an append of a MULTIAPPEND, a store, an expunge, a copy, and the
        // reads of a rollback): the exception reported and turned into the
        // call's error (errc::unavailable), `threw` set, so that the caller
        // takes its refusal path (the rollback, the hub told or reading the
        // mailbox again: what a call that threw had changed is not known)
        // and answers NO [SERVERBUG], as the command's own catch would
        template<class F>
        auto guarded(const char* command, const string& name, bool& threw, F&& f) -> decltype(f()) {
            try {
                return f();
            } catch (const std::exception& e) {
                cfg->report(string::concat(command, ": a backend's call ended on an exception: ", e.what()));
            } catch (...) {
                cfg->report(string::concat(command, ": a backend's call ended on an exception"));
            }
            threw = true;
            return unexpected(imap_error(errc::unavailable, string(command), name));
        }

        // A hub read again (Hub::refresh) on a path a backend's exception
        // took or may take: a read that throws is reported and the hub left
        // as it was (Hub::refresh reads the backend before it changes
        // anything)
        void reread_thrown(Hub& h, vector<function<void()>>& wakes, bool force = true) {
            try {
                h.refresh(wakes, force);
            } catch (const std::exception& e) {
                cfg->report(string::concat("a mailbox not read again: a backend's call ended on an exception: ", e.what()));
            } catch (...) {
                cfg->report(string("a mailbox not read again: a backend's call ended on an exception"));
            }
        }

        std::string capabilities() const {
            std::string c = ServerCapabilities;
            c += " APPENDLIMIT=";
            put_number(c, cfg->max_literal);
            if (cfg->backend.has_quota()) {
                c += " QUOTA QUOTA=RES-STORAGE QUOTA=RES-MESSAGE";
            }
            if (cfg->compress && !compressed && state != State::not_authenticated) {
                c += " COMPRESS=DEFLATE";
            }
            const bool login_disabled = cfg->tls && !tls;
            if (state == State::not_authenticated) {
                if (cfg->tls && !tls) {
                    c += " STARTTLS LOGINDISABLED";
                }
                if (!login_disabled) {
                    if (cfg->scram_credentials) {
                        c += tls ? " AUTH=SCRAM-SHA-256-PLUS AUTH=SCRAM-SHA-256 AUTH=SCRAM-SHA-1-PLUS AUTH=SCRAM-SHA-1" : " AUTH=SCRAM-SHA-256 AUTH=SCRAM-SHA-1";
                    }
                    c += " AUTH=PLAIN AUTH=LOGIN";
                    if (cfg->check_token) {
                        c += " AUTH=XOAUTH2 AUTH=OAUTHBEARER";
                    }
                }
            }
            return c;
        }

        // --- names ------------------------------------------------------------

        // A mailbox name as the client sent it, in UTF-8: modified UTF-7
        // decoded for a client without UTF-8 (UTF-8 sent anyway taken as
        // it is); false for one that is neither, and for one with a
        // control character (a literal may carry a line feed, which no
        // mailbox's name holds)
        bool name_in(std::string_view raw, string& out_name) {
            std::string decoded;
            if (utf8) {
                if (!valid_utf8(raw)) {
                    return false;
                }
                decoded = std::string(raw);
            } else if (!utf7_decode(raw, decoded)) {
                if (is_ascii(raw) || !valid_utf8(raw)) {
                    return false;
                }
                decoded = std::string(raw);
            }
            if (sgcl::detail::has_control(decoded)) {
                return false;
            }
            out_name = string(canonical_mailbox(decoded, '/'));
            return true;
        }

        template<class Out>
        void put_name(Out& o, std::string_view name) const {
            if (utf8) {
                put_astring(o, name, true);
            } else {
                put_astring(o, utf7_encode(name), false);
            }
        }

        // --- the connection's loop --------------------------------------------

        SGCL_API static async::task<void> run(tracked_ptr<imap::detail::Session> self) noexcept;

        // A command whole into cmd: false at the end of the connection or
        // when it must end (a line past the limit, a command past its
        // whole size, a literal that cannot be skipped). A literal is at
        // most max_literal once logged in and the lesser of it and
        // max_command before (RFC 7888
        // asks a server to limit what it takes from a client that has not
        // logged in), and the whole command, its lines and literals
        // together, at most max_command past that: a command of lines
        // that each end in an empty literal ("{0+}") cannot grow without
        // an end
        SGCL_API async::task<expected<bool, io::error>> read_command() noexcept;

        void leave() {
            unselect(false);
            ended = true;
        }

        // --- dispatch ----------------------------------------------------------

        SGCL_API async::task<void> dispatch() noexcept;

        async::task<void> _dispatch(Lexer& x, const std::string& c, bool uid) {
            // any state
            if (!uid) {
                if (c == "CAPABILITY") {
                    out += "* CAPABILITY " + capabilities() + "\r\n";
                    ok("CAPABILITY completed");
                    co_return;
                }
                if (c == "NOOP" || (c == "CHECK" && state == State::selected)) {
                    refresh();
                    updates(true);
                    ok(c == "NOOP" ? "NOOP completed" : "CHECK completed");
                    co_return;
                }
                if (c == "LOGOUT") {
                    out += "* BYE Logging out\r\n";
                    ok("LOGOUT completed");
                    ended = true;
                    state = State::logout;
                    co_return;
                }
                if (c == "ID") {
                    cmd_id(x);
                    co_return;
                }
            }
            if (state == State::not_authenticated) {
                if (uid) {
                    bad("Not authenticated");
                    co_return;
                }
                if (c == "STARTTLS") {
                    co_await cmd_starttls();
                } else if (c == "LOGIN") {
                    cmd_login(x);
                } else if (c == "AUTHENTICATE") {
                    co_await cmd_authenticate(x);
                } else if (c == "ENABLE" || c == "SELECT" || c == "EXAMINE" || c == "LIST" || c == "CREATE") {
                    bad("Not authenticated");
                } else {
                    bad("Unknown command");
                }
                co_return;
            }
            if (!uid) {
                if (c == "ENABLE") {
                    cmd_enable(x);
                } else if (c == "SELECT" || c == "EXAMINE") {
                    cmd_select(x, c == "EXAMINE");
                } else if (c == "CREATE") {
                    cmd_create(x);
                } else if (c == "DELETE") {
                    cmd_delete(x);
                } else if (c == "RENAME") {
                    cmd_rename(x);
                } else if (c == "SUBSCRIBE" || c == "UNSUBSCRIBE") {
                    cmd_subscribe(x, c == "SUBSCRIBE");
                } else if (c == "LIST") {
                    cmd_list(x, false);
                } else if (c == "LSUB") {
                    cmd_list(x, true);
                } else if (c == "NAMESPACE") {
                    out += "* NAMESPACE ((\"\" \"/\")) NIL NIL\r\n";
                    ok("NAMESPACE completed");
                } else if (c == "STATUS") {
                    cmd_status(x);
                } else if (c == "APPEND") {
                    cmd_append(x);
                } else if (c == "IDLE") {
                    if (!x.at_end()) {
                        bad("IDLE takes no arguments");
                    } else {
                        co_await cmd_idle();
                    }
                } else if (c == "GETQUOTA" || c == "GETQUOTAROOT") {
                    cmd_quota(x, c == "GETQUOTAROOT");
                } else if (c == "SETQUOTA") {
                    no("Quota limits are not set over IMAP", "NOPERM");
                } else if (c == "COMPRESS") {
                    co_await cmd_compress(x);
                } else if (c == "STARTTLS" || c == "LOGIN" || c == "AUTHENTICATE") {
                    if (c != "STARTTLS") {
                        wipe_command();   // the password a LOGIN or an initial response carries, refused unread
                    }
                    bad("Already authenticated");
                } else if (state != State::selected) {
                    if (c == "CLOSE" || c == "UNSELECT" || c == "EXPUNGE" || c == "SEARCH" || c == "FETCH" || c == "STORE" || c == "COPY" || c == "MOVE"
                        || c == "SORT" || c == "THREAD" || c == "CHECK") {
                        bad("No mailbox selected");
                    } else {
                        bad("Unknown command");
                    }
                } else if (selected_gone()) {
                    // BYE written: nothing done on the mailbox that has the name now
                } else if (c == "CLOSE") {
                    cmd_close(true);
                } else if (c == "UNSELECT") {
                    cmd_close(false);
                } else if (c == "EXPUNGE") {
                    cmd_expunge(x, false);
                } else if (c == "SEARCH") {
                    cmd_search(x, false);
                } else if (c == "FETCH") {
                    co_await cmd_fetch(x, false);
                } else if (c == "STORE") {
                    cmd_store(x, false);
                } else if (c == "COPY" || c == "MOVE") {
                    cmd_copy(x, false, c == "MOVE");
                } else if (c == "SORT") {
                    cmd_sort(x, false);
                } else if (c == "THREAD") {
                    cmd_thread(x, false);
                } else {
                    bad("Unknown command");
                }
                co_return;
            }
            if (state != State::selected) {
                bad("No mailbox selected");
                co_return;
            }
            if (selected_gone()) {
                co_return;
            }
            if (c == "FETCH") {
                co_await cmd_fetch(x, true);
            } else if (c == "STORE") {
                cmd_store(x, true);
            } else if (c == "COPY" || c == "MOVE") {
                cmd_copy(x, true, c == "MOVE");
            } else if (c == "SEARCH") {
                cmd_search(x, true);
            } else if (c == "EXPUNGE") {
                cmd_expunge(x, true);
            } else if (c == "SORT") {
                cmd_sort(x, true);
            } else if (c == "THREAD") {
                cmd_thread(x, true);
            } else {
                bad("Unknown UID command");
            }
        }

        // Whether the selected mailbox was deleted or renamed under this
        // session (its view dead): then BYE, and the command is not run. Its
        // hub still holds the old mailbox's messages, and the backend is
        // reached by the name: an EXPUNGE, a STORE or a COPY would act on
        // the mailbox the name has now (one made again), by the old UIDs
        bool selected_gone() {
            if (!view) {
                return false;
            }
            bool gone;
            {
                std::lock_guard<std::mutex> g(view->hub->m);
                gone = view->dead || view->hub->dead;
            }
            if (gone) {
                out += "* BYE [NONEXISTENT] The selected mailbox was deleted\r\n";
                ended = true;
            }
            return gone;
        }

        // Whether the selected mailbox may be written now (under its hub's
        // mutex, which a write holds across its backend call): not if it
        // was deleted or renamed (BYE), nor while a DELETE or RENAME of it
        // is in progress (Hub::changing: NO [UNAVAILABLE] when answer).
        // A DELETE marks the hub under this mutex before its backend call,
        // so a write by the name never reaches a mailbox made again
        bool selected_writable_locked(const Hub& h, bool answer) {
            if (h.dead || view->dead) {
                out += "* BYE [NONEXISTENT] The selected mailbox was deleted\r\n";
                ended = true;
                return false;
            }
            if (h.changing) {
                if (answer) {
                    no("The mailbox is being deleted or renamed", "UNAVAILABLE");
                }
                return false;
            }
            return true;
        }

        // --- not authenticated ------------------------------------------------

        void cmd_id(Lexer& x) {
            if (!x.word("NIL")) {
                if (!x.eat('(')) {
                    bad("Invalid ID arguments");
                    return;
                }
                int n = 0;
                while (!x.eat(')')) {
                    x.eat(' ');
                    std::string_view k, v;
                    bool has;
                    if (!x.string(k, scratch) || !x.sp() || !x.nstring(v, has, scratch) || ++n > 30) {
                        bad("Invalid ID arguments");
                        return;
                    }
                }
            }
            if (!x.at_end()) {
                bad("Invalid ID arguments");
                return;
            }
            if (cfg->id.empty()) {
                out += "* ID NIL\r\n";
            } else {
                out += "* ID (";
                bool first = true;
                for (const auto& [k, v] : cfg->id) {
                    if (!first) {
                        out += ' ';
                    }
                    first = false;
                    put_string(out, k.as_string_view(), true);
                    out += ' ';
                    put_string(out, v.as_string_view(), true);
                }
                out += ")\r\n";
            }
            ok("ID completed");
        }

        async::task<void> cmd_starttls() {
            if (!cfg->tls || tls) {
                bad(tls ? "TLS already active" : "STARTTLS not available");
                co_return;
            }
            ok("Begin TLS negotiation now");
            if (!co_await flush()) {
                ended = true;
                co_return;
            }
            // what came in the clear after the command is dropped, never
            // read as the first bytes of the protected stream
            in.discard();
            auto t = co_await net::tls::async_server(conn, *cfg->tls);
            if (!t) {
                ended = true;
                co_return;
            }
            conn = *t;
            in.reset(conn);
            tls = true;
            replace_connection();
        }

        SGCL_API void replace_connection();

        uint64_t conn_id = 0;
        tracked_ptr<ConnEntry> entry;

        bool login_disabled() const noexcept {
            return cfg->tls && !tls;
        }

        // The password as the client sent it, a view of bytes the session
        // holds and zeroes once the hook or the backend has answered
        bool check_password(const string& u, std::string_view p) {
            if (cfg->check_password) {
                return cfg->check_password(u, p);
            }
            if (cfg->backend.has_authenticate()) {
                return cfg->backend.authenticate(u, p);
            }
            return false;
        }

        // The command's bytes zeroed: a LOGIN's password lies in cmd (and in
        // scratch when it came as a quoted string with escapes or a literal),
        // and in the read block the line came through (RULES 3.17)
        void wipe_command() noexcept {
            crypto::detail::secure_zero(cmd.data(), cmd.size());
            crypto::detail::secure_zero(scratch.data(), scratch.size());
            in.wipe_read();
        }

        // wipe_command() on every way out of a command that carried a
        // password, a refusal before the hook included (RULES 3.17)
        struct WipeCommand {
            Session& s;

            ~WipeCommand() {
                s.wipe_command();
            }
        };

        // A string's whole room zeroed (its bytes past the size too: a
        // longer command before left them there) and given back
        static void wipe_room(sgcl::detail::CountedString& s) noexcept {
            s.resize(s.capacity());   // no growth: the room made part of it
            crypto::detail::secure_zero(s.data(), s.size());
            sgcl::detail::CountedString().swap(s);
        }

        // The session's end (serve_connection, past its last write): what
        // it read zeroed whole (the command, which holds a LOGIN's password
        // or a literal of up to max_literal_bytes; the scratch line; the
        // read block) and given back, with the reply's room and the
        // SEARCHRES list, now rather than with the session's state at the
        // sweep (DESIGN 1388): plain memory, uncounted then, which a loop of
        // sessions ended inside a command piled up with no cycle due (probe
        // 1385: 99 KB a session before the login); counted since DESIGN
        // 1402, and given back here all the same. Nothing of the session is
        // read or written after it; the caller holds out_lock, so no IDLE
        // announcement is in the reply
        void let_go() noexcept {
            wipe_room(cmd);
            wipe_room(scratch);
            in.release();
            sgcl::detail::CountedString().swap(out);
            std::string().swap(tag);
            std::vector<uint32_t>().swap(saved);
        }

        // the capabilities change with the state: in the tagged OK
        void authenticated(const string& u) {
            user = u;
            state = State::authenticated;
            out += tag + " OK [CAPABILITY " + capabilities() + "] Logged in\r\n";
        }

        void auth_failed(const char* code = "AUTHENTICATIONFAILED") {
            ++auth_failures;
            no("Authentication failed", code);
            if (cfg->max_auth_failures > 0 && auth_failures >= cfg->max_auth_failures) {
                out += "* BYE Too many authentication failures\r\n";
                ended = true;
            }
        }

        // The password lies in cmd (and scratch) once the line is read:
        // both zeroed on every way out, a refusal before the hook (bytes
        // after the password, LOGINDISABLED before STARTTLS) included
        void cmd_login(Lexer& x) {
            const WipeCommand wipe{*this};
            scratch.reserve(cmd.size());   // an unescaped name or password is never longer than the line: no growth leaves a copy behind
            std::string_view u, p;
            std::string su;
            if (!x.astring(u, scratch)) {
                bad("Invalid LOGIN arguments");
                return;
            }
            su = std::string(u);
            if (!x.sp() || !x.astring(p, scratch) || !x.at_end()) {
                bad("Invalid LOGIN arguments");
                return;
            }
            if (login_disabled()) {
                no("LOGIN is disabled before STARTTLS", "PRIVACYREQUIRED");
                return;
            }
            const string name(su);
            const bool ok = !su.empty() && check_password(name, p);
            if (!ok) {
                auth_failed();
                return;
            }
            authenticated(name);
        }

        // One line of an AUTHENTICATE exchange: the client's base64 answer
        // decoded; nullopt for "*" (cancelled), a line that is not base64,
        // or the end of the connection
        // The answer is a wiping buffer (a password, a token), the base64
        // line zeroed on every way out, a line that is not base64 included
        // (RULES 3.17)
        async::task<optional<crypto::secret_text>> sasl_line(bool& cancelled) noexcept {
            cancelled = false;
            sgcl::detail::CountedString line;   // a response line of the line limit, across its read: counted (RULES 3.6 e, DESIGN 1423)
            struct WipeLine {
                sgcl::detail::CountedString& line;
                Reader& in;

                ~WipeLine() {
                    crypto::detail::secure_zero(line.data(), line.size());
                    in.wipe_read();   // and the block it was read through
                }
            } const wipe{line, in};
            auto r = co_await in.read_line(line, cfg->max_command);
            if (!r || *r != LineEnd::ok) {
                ended = true;
                co_return nullopt;
            }
            if (line == "*") {
                cancelled = true;
                co_return nullopt;
            }
            if (line == "=") {   // the empty answer, as smtp's server reads it
                co_return crypto::secret_text();
            }
            // strict base64 (RFC 9051's base64: padded, nothing after the
            // padding; bits past the data refused, as smtp's and pop3's
            // servers do) through the constant-time coder: the answer's
            // characters choose no branch and index no table (DESIGN 1582)
            crypto::secret_bytes decoded;
            if (!net::detail::decode_base64_secret(std::string_view(line.data(), line.size()), decoded)) {
                co_return nullopt;
            }
            co_return crypto::secret_text(std::move(decoded));
        }

        // The initial response's base64 lies in cmd: zeroed once decoded,
        // and cmd zeroed again on every way out (a response that is not
        // base64, a refusal before the exchange)
        async::task<void> cmd_authenticate(Lexer& x) {
            const WipeCommand wipe{*this};
            // rules-lint: ok short: a mechanism's name; one the server does not take ends the command before the first suspension,
            // so across one it is a name of the fixed list, at most 18 characters, in the string's own room
            std::string mech = to_upper(x.atom());
            optional<crypto::secret_text> initial;   // a wiping buffer: PLAIN's holds the password
            if (x.eat(' ')) {
                std::string_view ir = x.run([](unsigned char c) { return c > ' ' && c < 127; });
                if (ir == "=") {
                    initial = crypto::secret_text();
                } else {
                    // strict base64 through the constant-time coder, as an answer's (DESIGN 1582)
                    crypto::secret_bytes d;
                    const bool whole = net::detail::decode_base64_secret(ir, d);
                    wipe_command();   // the base64 of the initial response
                    if (!whole) {
                        bad("Invalid initial response");
                        co_return;
                    }
                    initial = crypto::secret_text(std::move(d));
                }
            }
            if (!x.at_end() || mech.empty()) {
                bad("Invalid AUTHENTICATE arguments");
                co_return;
            }
            const bool token = mech == "XOAUTH2" || mech == "OAUTHBEARER";
            const bool scram = cfg->scram_credentials && (mech == "SCRAM-SHA-256" || mech == "SCRAM-SHA-1" || (tls && (mech == "SCRAM-SHA-256-PLUS" || mech == "SCRAM-SHA-1-PLUS")));
            if (mech != "PLAIN" && mech != "LOGIN" && !(token && cfg->check_token) && !scram) {
                no("Unsupported mechanism", "CANNOT");
                co_return;
            }
            if (login_disabled()) {
                no("Authentication is disabled before STARTTLS", "PRIVACYREQUIRED");
                co_return;
            }
            auto ask = [&](const char* challenge) -> async::task<optional<crypto::secret_text>> {
                out += "+ ";
                out += challenge;
                out += "\r\n";
                if (!co_await flush()) {
                    ended = true;
                    co_return nullopt;
                }
                bool cancelled;
                auto a = co_await sasl_line(cancelled);
                if (!a) {
                    if (cancelled) {
                        bad("Authentication cancelled");
                    } else if (!ended) {
                        bad("Invalid base64");
                    }
                }
                co_return std::move(a);   // the secret moved, not cloned
            };
            if (scram) {
                // RFC 5802: client-first, server-first, client-final, server-final, then the empty answer
                const sasl::scram_hash h = mech.substr(0, 11) == "SCRAM-SHA-1" && (mech.size() == 11 || mech[11] == '-') ? sasl::scram_hash::sha1 : sasl::scram_hash::sha256;
                const bool plus = mech.size() > 5 && mech.substr(mech.size() - 5) == "-PLUS";
                auto lookup = cfg->scram_credentials;
                sasl::scram_server srv = sasl::detail::server_for(conn, h, tls, [lookup, h](const string& user) {
                    return lookup(user, h);
                });
                const net::detail::ScramServerEnded ended{srv};   // the user's keys dropped however the exchange ends (RULES 3.17)
                optional<crypto::secret_text> cf = std::move(initial);
                if (!cf) {
                    cf = co_await ask("");
                    if (!cf) {
                        co_return;
                    }
                }
                if (plus != cf->as_string_view().starts_with("p=")) {
                    auth_failed();   // a binding asked for by the one mechanism and not the other
                    co_return;
                }
                auto sf = srv.first(cf->as_string_view());   // read in its wiping buffer: no string of it (RULES 3.17)
                if (!sf) {
                    auth_failed();
                    co_return;
                }
                // the server-first's base64: it carries the client's nonce whole, which only the line limit
                // bounds (a client-first of max_command_bytes, 64 KiB of base64, so about 64 KiB of challenge),
                // across the challenge's write and the answer's read, before the login: counted (RULES 3.6 e,
                // DESIGN 1423)
                sgcl::detail::CountedString challenge;
                // rules-lint: ok K6: SCRAM's server-first, sent on the wire
                challenge += encoding::base64::standard.encode(sf->as_string_view()).as_string_view();   // the server-first: no secret
                auto fin = co_await ask(challenge.c_str());
                if (!fin) {
                    co_return;
                }
                auto v = srv.final(fin->as_string_view());   // the client-final's proof read in its wiping buffer
                if (!v) {
                    auth_failed();
                    co_return;
                }
                if (!srv.authzid().empty() && srv.authzid() != srv.user()) {
                    auth_failed("AUTHORIZATIONFAILED");
                    co_return;
                }
                challenge.clear();
                // rules-lint: ok K6: no secret: challenge takes SCRAM's server-first and server-final (nonce, salt, iterations, the server's
                // signature), sent on the wire; the client's proof is read in srv's wiping buffer (sasl scram_server::final)
                challenge += encoding::base64::standard.encode(v->as_string_view()).as_string_view();
                auto empty = co_await ask(challenge.c_str());
                if (!empty) {
                    co_return;
                }
                authenticated(srv.user());
                co_return;
            }
            if (mech == "PLAIN") {
                optional<crypto::secret_text> resp = std::move(initial);
                if (!resp) {
                    resp = co_await ask("");
                    if (!resp) {
                        co_return;
                    }
                }
                // authzid NUL authcid NUL passwd: views of the wiping buffer,
                // which is zeroed when this frame leaves the branch
                const std::string_view r = resp->as_string_view();
                const size_t a = r.find('\0');
                const size_t b = a == std::string_view::npos ? std::string_view::npos : r.find('\0', a + 1);
                if (b == std::string_view::npos) {
                    bad("Invalid PLAIN response");
                    co_return;
                }
                const std::string_view authz = r.substr(0, a), authc = r.substr(a + 1, b - a - 1), pass = r.substr(b + 1);
                if (!authz.empty() && authz != authc) {
                    auth_failed("AUTHORIZATIONFAILED");
                    co_return;
                }
                const string name(authc);
                if (authc.empty() || !check_password(name, pass)) {
                    auth_failed();
                    co_return;
                }
                authenticated(name);
                co_return;
            }
            if (mech == "LOGIN") {
                optional<crypto::secret_text> u = std::move(initial);
                if (!u) {
                    u = co_await ask("VXNlcm5hbWU6");
                    if (!u) {
                        co_return;
                    }
                }
                auto p = co_await ask("UGFzc3dvcmQ6");   // the password, in its wiping buffer until this frame leaves the branch
                if (!p) {
                    co_return;
                }
                const string name(u->as_string_view());
                if (u->empty() || !check_password(name, p->as_string_view())) {
                    auth_failed();
                    co_return;
                }
                authenticated(name);
                co_return;
            }
            // XOAUTH2: "user=" u ^A "auth=Bearer " t ^A ^A; OAUTHBEARER
            // (RFC 7628): gs2 header "n,a=user," then ^A pairs, auth=Bearer
            optional<crypto::secret_text> resp = std::move(initial);
            if (!resp) {
                resp = co_await ask("");
                if (!resp) {
                    co_return;
                }
            }
            // the user the response names, of the line limit at most, across the failure's challenge
            // write and the empty answer's read, before the login: counted (RULES 3.6 e, DESIGN 1423)
            sgcl::detail::CountedString u;
            std::string_view t;   // the token: a view of the wiping buffer, never a string of its own
            std::string_view r = resp->as_string_view();
            const bool bearer = mech == "OAUTHBEARER";
            if (bearer) {
                // the gs2 header (RFC 7628, RFC 5801): the
                // channel-binding flag, then the authzid "a=" saslname
                // with "," and "=" written "=2C" and "=3D", each ended by
                // a comma
                const size_t first = r.find('\x01');
                if (first == std::string_view::npos) {
                    bad("Invalid OAUTHBEARER response");
                    co_return;
                }
                std::string_view gs2 = r.substr(0, first);
                const size_t flag_end = gs2.find(',');
                const size_t authzid_end = flag_end == std::string_view::npos ? flag_end : gs2.find(',', flag_end + 1);
                if (authzid_end == std::string_view::npos) {
                    bad("Invalid OAUTHBEARER response");
                    co_return;
                }
                std::string_view authzid = gs2.substr(flag_end + 1, authzid_end - flag_end - 1);
                if (!authzid.empty()) {
                    optional<std::string> name = authzid.substr(0, 2) == "a=" ? sasl::detail::unescape_name(authzid.substr(2)) : nullopt;
                    if (!name) {
                        bad("Invalid OAUTHBEARER authorization identity");
                        co_return;
                    }
                    u.assign(name->data(), name->size());
                }
                r = r.substr(first);
            }
            size_t i = 0;
            while (i < r.size()) {
                size_t e = r.find('\x01', i);
                if (e == std::string_view::npos) {
                    e = r.size();
                }
                std::string_view kv = r.substr(i, e - i);
                if (!bearer && kv.substr(0, 5) == "user=") {   // XOAUTH2's; OAUTHBEARER names the user in its gs2 header only
                    // rules-lint: ok no secret: u is the user's name cut from the response; the token stays a view t into resp, a secret_text
                    u.assign(kv.data() + 5, kv.size() - 5);
                } else if (kv.size() > 12 && iequal(kv.substr(0, 12), "auth=Bearer ")) {
                    t = kv.substr(12);
                }
                i = e + 1;
            }
            if (u.empty() || t.empty() || !cfg->check_token(string(std::string_view(u)), t)) {
                // the error as a challenge, the client's empty answer, then NO
                out += "+ eyJzdGF0dXMiOiI0MDEiLCJzY2hlbWVzIjoiYmVhcmVyIn0=\r\n";
                if (!co_await flush()) {
                    ended = true;
                    co_return;
                }
                sgcl::detail::CountedString line;   // the client's empty answer, of the line limit at most: counted (DESIGN 1423)
                auto rl = co_await in.read_line(line, cfg->max_command);
                if (!rl || *rl != LineEnd::ok) {
                    ended = true;
                    co_return;
                }
                auth_failed();
                co_return;
            }
            authenticated(string(std::string_view(u)));
        }

        // --- authenticated --------------------------------------------------------

        void cmd_enable(Lexer& x) {
            std::string enabled;
            bool any = false;
            while (!x.at_end()) {
                x.eat(' ');
                std::string_view w = x.atom();
                if (w.empty()) {
                    bad("Invalid ENABLE arguments");
                    return;
                }
                any = true;
                const std::string u = to_upper(w);
                bool newly = false;
                if (u == "CONDSTORE") {
                    newly = !condstore;
                    condstore = true;
                } else if (u == "QRESYNC") {
                    newly = !qresync;
                    qresync = condstore = true;
                } else if (u == "UTF8=ACCEPT") {
                    newly = !utf8;
                    utf8 = true;
                } else if (u == "IMAP4REV2") {
                    newly = !rev2;
                    rev2 = utf8 = true;
                }
                if (newly) {
                    enabled += ' ';
                    enabled += u == "IMAP4REV2" ? "IMAP4rev2" : u;
                }
            }
            if (!any) {
                bad("ENABLE needs a capability");
                return;
            }
            out += "* ENABLED" + enabled + "\r\n";
            ok("ENABLE completed");
        }

        // The hub of a mailbox, made and loaded when no session has it,
        // held for the caller (Hub::holders, under the server's lock alone:
        // no unselect drops it before the caller's view is in, and no hub
        // mutex, held across a backend's call, is waited for under the
        // server's lock). The backend is read outside the
        // server's lock (a Maildir's open may read every new file; a
        // backend's watcher may come back for the lock), with an Opening
        // of the mailbox recorded meanwhile: the messages the server's
        // sessions append (or take out again) while it reads are kept
        // there and taken into the hub, and a delete, a rename or a hub of
        // the mailbox dropped makes the read stale: it is read again, at
        // most three times (only the user's own sessions reach the
        // mailbox), then UNAVAILABLE. The revision is taken before the
        // read: a change from outside the server moves it, and the hub's
        // first refresh takes it in.
        SGCL_API expected<tracked_ptr<Hub>, io::error> hub_of(const string& name);

        // The selection ended (a SELECT of another, CLOSE, UNSELECT, the
        // end of the connection): the view taken out of its hub, the hub
        // dropped when no session has it any more
        void unselect(bool announce_closed) {
            if (!view) {
                return;
            }
            tracked_ptr<Hub> h = view->hub;
            {
                std::lock_guard<std::mutex> g(h->m);
                vector<tracked_ptr<View>> rest;
                for (auto& v : h->views) {
                    if (v != view) {
                        rest.push_back(v);
                    }
                }
                h->views = rest;
                // the view's lists given back now, not with the view at the
                // sweep: the hub's writers, which append to them, take this
                // lock (DESIGN 1402)
                sgcl::detail::CountedVector<uint32_t>().swap(view->uids);
                sgcl::detail::CountedVector<uint32_t>().swap(view->recent);
                sgcl::detail::CountedVector<uint32_t>().swap(view->new_uids);
                sgcl::detail::CountedVector<uint32_t>().swap(view->gone_uids);
                sgcl::detail::CountedVector<uint32_t>().swap(view->changed_uids);
            }
            release_hub(h);
            view = tracked_ptr<View>();
            mailbox = string();
            saved.clear();
            if (state == State::selected) {
                state = State::authenticated;
            }
            if (announce_closed) {
                out += "* OK [CLOSED] Previous mailbox closed\r\n";
            }
        }

        // A hold of hub_of given back (a view taken out, or one never put
        // in): the hub dropped when no session holds it any more. Under the
        // server's lock alone
        SGCL_API void release_hub(const tracked_ptr<Hub>& h);

        void cmd_select(Lexer& x, bool examine) {
            std::string_view raw;
            if (!x.astring(raw, scratch)) {
                bad("Invalid SELECT arguments");
                return;
            }
            string name;
            if (!name_in(raw, name)) {
                no("Invalid mailbox name", "CANNOT");
                return;
            }
            // (CONDSTORE) / (QRESYNC (uidvalidity modseq [known-uids [seq-match]]))
            bool qr = false;
            uint32_t qr_validity = 0;
            uint64_t qr_modseq = 0;
            sequence_set qr_known;
            bool has_known = false;
            bool want_condstore = false;
            if (x.eat(' ')) {
                if (!x.eat('(')) {
                    bad("Invalid SELECT parameters");
                    return;
                }
                bool first = true;
                while (!x.eat(')')) {
                    if (!first && !x.sp()) {
                        bad("Invalid SELECT parameters");
                        return;
                    }
                    first = false;
                    if (x.word("CONDSTORE")) {
                        want_condstore = true;
                    } else if (x.word("QRESYNC")) {
                        if (!qresync) {
                            bad("QRESYNC is not enabled");
                            return;
                        }
                        if (!x.sp() || !x.eat('(') || !x.nz_number(qr_validity) || !x.sp() || !x.number(qr_modseq)) {
                            bad("Invalid QRESYNC parameters");
                            return;
                        }
                        if (x.eat(' ')) {
                            if (x.peek() != '(') {
                                if (!SequenceAccess::read(qr_known, x)) {
                                    bad("Invalid QRESYNC parameters");
                                    return;
                                }
                                has_known = true;
                                x.eat(' ');
                            }
                            if (x.peek() == '(' && !x.skip_value()) {
                                bad("Invalid QRESYNC parameters");
                                return;
                            }
                        }
                        if (!x.eat(')')) {
                            bad("Invalid QRESYNC parameters");
                            return;
                        }
                        qr = true;
                    } else {
                        bad("Unknown SELECT parameter");
                        return;
                    }
                }
            }
            if (!x.at_end()) {
                bad("Invalid SELECT arguments");
                return;
            }
            const bool had = bool(view);
            unselect(had);
            if (want_condstore) {
                condstore = true;
            }
            auto h = hub_of(name);
            if (!h) {
                no_of(h.error(), h.error().code() == make_error_code(errc::unavailable) ? "Mailbox busy, try again" : "No such mailbox");
                return;
            }
            tracked_ptr v = make_tracked<View>();
            v->hub = *h;
            v->read_only = examine;
            Hub& hub = **h;
            // the known UIDs sorted and joined before the hub's lock is
            // taken (up to 100 000 ranges): under it each message is a
            // search among them and each span walked once
            SetIndex known;
            if (qr && has_known) {
                known.build(qr_known.ranges());
            }
            std::string o;
            bool gone = false;   // deleted or renamed since hub_of: no view of it
            {
                std::lock_guard<std::mutex> g(hub.m);
                gone = hub.dead;
            }
            if (gone) {
                release_hub(*h);
                no("No such mailbox", "NONEXISTENT");
                return;
            }
            {
                std::lock_guard<std::mutex> g(hub.m);
                v->uids.reserve(hub.msgs.size());
                for (const auto& m : hub.msgs) {
                    v->uids.push_back(m.uid);
                }
                if (!examine) {
                    for (const auto& m : hub.msgs) {
                        if (m.uid >= hub.recent_from) {
                            v->recent.push_back(m.uid);
                        }
                    }
                    hub.recent_from = hub.uid_next;
                }
                hub.views.push_back(v);   // the hold of hub_of now this view's
                v->dead = hub.dead;   // deleted or renamed since the test above
                put_flags_lines(o, hub);
                o += "* ";
                put_number(o, v->uids.size());
                o += " EXISTS\r\n";
                if (!rev2) {
                    o += "* ";
                    put_number(o, v->recent.size());
                    o += " RECENT\r\n";
                    for (size_t i = 0; i < hub.msgs.size(); ++i) {
                        if (!(hub.msgs[i].flags & FlagSeen)) {
                            o += "* OK [UNSEEN ";
                            put_number(o, i + 1);
                            o += "] First unseen\r\n";
                            break;
                        }
                    }
                }
                o += "* OK [UIDVALIDITY ";
                put_number(o, hub.uid_validity);
                o += "] UIDs valid\r\n* OK [UIDNEXT ";
                put_number(o, hub.uid_next);
                o += "] Predicted next UID\r\n* OK [HIGHESTMODSEQ ";
                put_number(o, hub.highest_modseq);
                o += "] Highest\r\n";
                if (qr && qr_validity == hub.uid_validity) {
                    // the UIDs gone since: those of the known set (or of
                    // every UID below UIDNEXT) no longer there. "*" is the
                    // last message's UID, UIDNEXT in an empty mailbox
                    // (RFC 9051 §9, seq-number; RFC 7162 allows none in
                    // known-uids, taken in that sense rather than refused)
                    const uint32_t star = last_uid(hub, v->uids);
                    const std::vector<pair<uint32_t, uint32_t>> gone = vanished_since(hub, has_known ? &known : nullptr, star);
                    if (!gone.empty()) {
                        o += "* VANISHED (EARLIER) ";
                        put_ranges(o, gone);
                        o += "\r\n";
                    }
                    for (size_t i = 0; i < hub.msgs.size(); ++i) {
                        const Msg& m = hub.msgs[i];
                        if (m.modseq > qr_modseq && (!has_known || known.contains(m.uid, star))) {
                            o += "* ";
                            put_number(o, i + 1);
                            o += " FETCH (UID ";
                            put_number(o, m.uid);
                            o += " FLAGS ";
                            put_flags(o, m, v.get());
                            o += " MODSEQ (";
                            put_number(o, m.modseq);
                            o += "))\r\n";
                        }
                    }
                }
            }
            view = v;
            mailbox = name;
            state = State::selected;
            out += o;
            if (examine) {
                ok("EXAMINE completed", "READ-ONLY");
            } else {
                ok("SELECT completed", "READ-WRITE");
            }
        }

        // The UIDs of a client's set (a QRESYNC's known set, a UID FETCH's
        // VANISHED; every UID below UIDNEXT when none) without a message,
        // as ranges ascending, disjoint and not adjacent. The client's
        // ranges are merged first (overlapping ones, "*" ones), so that
        // each message of the mailbox is looked at once and each UID given
        // once, whatever the ranges ("1:*" sent 16 000 times walked the
        // mailbox 16 000 times); the gaps between the messages are kept as
        // ranges, so that what is made follows the messages and the
        // client's ranges, never the span of UIDs (UIDs 1 and 3 000 000 are
        // one range, not 2 999 998 numbers of 4 bytes, which were cut at
        // two million: the rest never reported). `star` is what "*"
        // stands for: the UID of the last message the client's view has,
        // UIDNEXT when it has none (last_uid)
        static std::vector<pair<uint32_t, uint32_t>> vanished_since(const Hub& hub, const SetIndex* known, uint32_t star) {
            const uint32_t top = hub.uid_next > 1 ? hub.uid_next - 1 : 0;
            std::vector<pair<uint32_t, uint32_t>> gone;
            if (!known) {
                vanished_between(hub, 1, top, gone);
                return gone;
            }
            // the set's ranges come sorted and joined (SetIndex, built
            // before the hub's lock); those with "*" are one span, from the
            // least of their other ends and "*" to the greatest, put in its
            // place among them. `from` skips what an earlier span walked, so
            // that overlapping spans walk each UID once
            uint64_t from = 1;
            auto walk = [&](uint32_t lo, uint32_t hi) {
                const uint64_t a = std::max<uint64_t>(lo, from);
                const uint64_t b = std::min(hi, top);
                if (a <= b) {
                    vanished_between(hub, uint32_t(a), uint32_t(b), gone);
                }
                from = std::max<uint64_t>(from, uint64_t(hi) + 1);
            };
            bool star_left = known->star;
            const uint32_t star_lo = std::min(known->star_low, star);
            const uint32_t star_hi = std::max(known->star_high, star);
            for (auto [lo, hi] : known->fixed) {
                if (star_left && star_lo <= lo) {
                    walk(star_lo, star_hi);
                    star_left = false;
                }
                walk(lo, hi);
            }
            if (star_left) {
                walk(star_lo, star_hi);
            }
            return gone;
        }

        // What "*" stands for in a UID set (RFC 9051 §9, seq-number): the
        // UID of the last message of a view's UIDs (ascending), the
        // mailbox's UIDNEXT when it has none
        static uint32_t last_uid(const Hub& hub, const sgcl::detail::CountedVector<uint32_t>& uids) noexcept {
            return uids.empty() ? hub.uid_next : uids.back();
        }

        static void vanished_between(const Hub& hub, uint32_t lo, uint32_t hi, std::vector<pair<uint32_t, uint32_t>>& gone) {
            if (lo == 0 || hi < lo) {
                return;
            }
            // the UIDs of [lo, hi] without a message: walk the messages
            // there, each gap before one a range (one joined to the last
            // range when they touch)
            auto it = std::lower_bound(hub.msgs.begin(), hub.msgs.end(), lo, [](const Msg& a, uint32_t u) { return a.uid < u; });
            uint64_t next = lo;
            while (next <= hi) {
                const uint64_t until = it != hub.msgs.end() && it->uid <= hi ? it->uid : uint64_t(hi) + 1;
                if (next < until) {
                    if (!gone.empty() && uint64_t(gone.back().second) + 1 == next) {
                        gone.back().second = uint32_t(until - 1);
                    } else {
                        gone.emplace_back(uint32_t(next), uint32_t(until - 1));
                    }
                }
                if (it == hub.msgs.end() || it->uid > hi) {
                    break;
                }
                next = uint64_t(it->uid) + 1;
                ++it;
            }
        }

        // Ranges as a sequence set's text: "2,4,6:7"
        template<class Out>
        static void put_ranges(Out& o, const std::vector<pair<uint32_t, uint32_t>>& ranges) {
            for (size_t i = 0; i < ranges.size(); ++i) {
                if (i) {
                    o += ',';
                }
                put_number(o, ranges[i].first);
                if (ranges[i].second != ranges[i].first) {
                    o += ':';
                    put_number(o, ranges[i].second);
                }
            }
        }

        template<class Out>
        void put_flags_lines(Out& o, const Hub& hub) const {
            std::string kw;
            for (const auto& k : hub.keywords) {
                kw += ' ';
                kw += k.as_string_view();
            }
            o += "* FLAGS (\\Answered \\Flagged \\Deleted \\Seen \\Draft" + kw + ")\r\n";
            o += "* OK [PERMANENTFLAGS (\\Answered \\Flagged \\Deleted \\Seen \\Draft" + kw + " \\*)] Flags permitted\r\n";
        }

        template<class Out>
        void put_flags(Out& o, const Msg& m, const View* v) const {
            o += '(';
            bool first = true;
            for (uint8_t b : {FlagSeen, FlagAnswered, FlagFlagged, FlagDeleted, FlagDraft}) {
                if (m.flags & b) {
                    if (!first) {
                        o += ' ';
                    }
                    first = false;
                    o += system_flag_name(b);
                }
            }
            for (const auto& k : m.keywords) {
                if (!first) {
                    o += ' ';
                }
                first = false;
                o += k;
            }
            if (!rev2 && v && std::binary_search(v->recent.begin(), v->recent.end(), m.uid)) {
                if (!first) {
                    o += ' ';
                }
                o += "\\Recent";
            }
            o += ')';
        }

        void cmd_create(Lexer& x) {
            std::string_view raw;
            if (!x.astring(raw, scratch)) {
                bad("Invalid CREATE arguments");
                return;
            }
            string name;
            if (!name_in(raw, name)) {
                no("Invalid mailbox name", "CANNOT");
                return;
            }
            string use;
            if (x.eat(' ')) {
                // (USE (\Sent)) — CREATE-SPECIAL-USE (RFC 6154 §3)
                if (!x.eat('(') || !x.word("USE") || !x.sp()) {
                    bad("Invalid CREATE parameters");
                    return;
                }
                vector<string> attrs;
                if (!parse_flag_list(x, attrs) || !x.eat(')')) {
                    bad("Invalid CREATE parameters");
                    return;
                }
                if (attrs.size() > 1) {
                    no("One special use per mailbox", "USEATTR");
                    return;
                }
                if (attrs.size() == 1) {
                    static constexpr const char* known[] = {"\\All", "\\Archive", "\\Drafts", "\\Flagged", "\\Junk", "\\Sent", "\\Trash"};
                    bool ok_attr = false;
                    for (const char* k : known) {
                        if (iequal(attrs[0].as_string_view(), k)) {
                            use = string(k);
                            ok_attr = true;
                        }
                    }
                    if (!ok_attr) {
                        no("Unknown special use", "USEATTR");
                        return;
                    }
                }
            }
            if (!x.at_end()) {
                bad("Invalid CREATE arguments");
                return;
            }
            std::string n(name.as_string_view());
            while (n.size() > 1 && n.back() == '/') {
                n.pop_back();   // a trailing delimiter: the intent to make children
            }
            name = string(canonical_mailbox(n, '/'));
            if (name == "INBOX") {
                no("INBOX exists", "ALREADYEXISTS");
                return;
            }
            if (!valid_mailbox_name(name.as_string_view())) {
                no("Invalid mailbox name", "CANNOT");
                return;
            }
            {
                // a write or an open of the name begun before is of another
                // mailbox (one deleted meanwhile) or of none
                ChangeGuard changing(*srv, user, name, false, false);   // no hub of it to mark: none writes into a mailbox it makes
                auto r = [&] {
                        HubChange guard;
                        return cfg->backend.create(user, name, use);
                    }();
                if (!r) {
                    no_of(r.error(), "CREATE failed");
                    return;
                }
                changing.done();
            }
            ok("CREATE completed");
        }

        // Whether the backend's list holds a selectable mailbox of the name
        // (one listed \NonExistent or \Noselect is not one): 1 it does,
        // 0 it does not, -1 the list could not be read (an exception of the
        // backend reported, once; one not derived from std::exception goes
        // on to the session's own handler, which ends the session)
        SGCL_API int listed_as_mailbox(const string& name);

        SGCL_API void cmd_delete(Lexer& x);

        SGCL_API void cmd_rename(Lexer& x);

        void cmd_subscribe(Lexer& x, bool on) {
            std::string_view raw;
            string name;
            if (!x.astring(raw, scratch) || !x.at_end()) {
                bad("Invalid arguments");
                return;
            }
            if (!name_in(raw, name)) {
                no("Invalid mailbox name", "CANNOT");
                return;
            }
            auto r = cfg->backend.subscribe(user, name, on);
            if (!r) {
                no_of(r.error(), on ? "SUBSCRIBE failed" : "UNSUBSCRIBE failed");
                return;
            }
            ok(on ? "SUBSCRIBE completed" : "UNSUBSCRIBE completed");
        }

        // A LIST pattern against a name: "*" anything, "%" anything but
        // the delimiter. One row of the table of which prefixes of the
        // name the pattern read so far matches, rewritten once a pattern
        // character (a run of wildcards as one): O(|pattern| · |name|),
        // whatever the wildcards (a recursion at each of them tried every
        // split, exponential in their number). A pattern with more
        // characters other than wildcards than the name has cannot match,
        // so the pattern taken is at most about twice the name.
        static bool pattern_match(std::string_view p, std::string_view n) noexcept {
            size_t literals = 0;
            for (char c : p) {
                literals += c != '*' && c != '%';
            }
            if (literals > n.size()) {
                return false;
            }
            std::vector<uint8_t> row(n.size() + 1, 0);   // row[k]: the pattern read so far matches n[0, k)
            row[0] = 1;
            size_t i = 0;
            while (i < p.size()) {
                const char c = p[i];
                if (c == '*' || c == '%') {
                    bool star = false;
                    while (i < p.size() && (p[i] == '*' || p[i] == '%')) {
                        star |= p[i] == '*';
                        ++i;
                    }
                    // a prefix matched extends over any run of characters
                    // ("*"), or one without the delimiter ("%")
                    uint8_t carry = row[0];
                    for (size_t k = 1; k <= n.size(); ++k) {
                        carry = uint8_t(row[k] | (carry & (star | uint8_t(n[k - 1] != '/'))));
                        row[k] = carry;
                    }
                    continue;
                }
                uint8_t any = 0;
                for (size_t k = n.size(); k > 0; --k) {
                    row[k] = uint8_t(row[k - 1] & uint8_t(n[k - 1] == c));
                    any |= row[k];
                }
                row[0] = 0;
                if (!any) {
                    return false;
                }
                ++i;
            }
            return row[n.size()] != 0;
        }

        // The patterns of one LIST (RFC 5258's list of them): each is
        // matched against every name, so their number is bounded; more is
        // BAD [LIMIT]
        static constexpr size_t max_list_patterns = 100;

        void cmd_list(Lexer& x, bool lsub) {
            bool sel_subscribed = lsub, recursive = false, sel_special = false;
            bool ret_subscribed = false, ret_children = rev2, ret_special = false;
            bool extended = false;
            std::vector<std::string> status_items;
            if (!lsub && x.peek() == '(') {
                extended = true;
                x.eat('(');
                bool first = true;
                while (!x.eat(')')) {
                    if (!first && !x.sp()) {
                        bad("Invalid LIST selection options");
                        return;
                    }
                    first = false;
                    std::string_view w = x.atom();
                    if (iequal(w, "SUBSCRIBED")) {
                        sel_subscribed = ret_subscribed = true;
                    } else if (iequal(w, "REMOTE")) {
                    } else if (iequal(w, "RECURSIVEMATCH")) {
                        recursive = true;
                    } else if (iequal(w, "SPECIAL-USE")) {
                        sel_special = ret_special = true;
                    } else {
                        bad("Unknown LIST selection option");
                        return;
                    }
                }
                if (recursive && !sel_subscribed && !sel_special) {
                    bad("RECURSIVEMATCH needs another selection option");
                    return;
                }
                if (!x.sp()) {
                    bad("Invalid LIST arguments");
                    return;
                }
            }
            std::string_view ref_raw;
            if (!x.astring(ref_raw, scratch) && !(x.peek() == '"')) {
                bad("Invalid LIST arguments");
                return;
            }
            std::string ref(ref_raw);
            if (!x.sp()) {
                bad("Invalid LIST arguments");
                return;
            }
            std::vector<std::string> patterns;
            if (!lsub && x.peek() == '(') {
                extended = true;
                x.eat('(');
                bool first = true;
                while (!x.eat(')')) {
                    if (!first && !x.sp()) {
                        bad("Invalid LIST patterns");
                        return;
                    }
                    first = false;
                    std::string_view p;
                    if (!x.list_mailbox(p, scratch)) {
                        bad("Invalid LIST patterns");
                        return;
                    }
                    if (patterns.size() == max_list_patterns) {
                        bad("Too many LIST patterns", "LIMIT");
                        return;
                    }
                    patterns.emplace_back(p);
                }
            } else {
                std::string_view p;
                if (x.peek() == '"' && x.source().substr(x.position(), 2) == "\"\"") {
                    x.seek(x.position() + 2);
                    p = {};
                    patterns.emplace_back();
                } else if (!x.list_mailbox(p, scratch)) {
                    bad("Invalid LIST arguments");
                    return;
                } else {
                    patterns.emplace_back(p);
                }
            }
            if (!lsub && x.eat(' ')) {
                extended = true;
                if (!x.word("RETURN") || !x.sp() || !x.eat('(')) {
                    bad("Invalid LIST return options");
                    return;
                }
                bool first = true;
                while (!x.eat(')')) {
                    if (!first && !x.sp()) {
                        bad("Invalid LIST return options");
                        return;
                    }
                    first = false;
                    std::string_view w = x.atom();
                    if (iequal(w, "SUBSCRIBED")) {
                        ret_subscribed = true;
                    } else if (iequal(w, "CHILDREN")) {
                        ret_children = true;
                    } else if (iequal(w, "SPECIAL-USE")) {
                        ret_special = true;
                    } else if (iequal(w, "STATUS")) {
                        if (!x.sp() || !x.eat('(')) {
                            bad("Invalid STATUS return option");
                            return;
                        }
                        bool f2 = true;
                        while (!x.eat(')')) {
                            if (!f2 && !x.sp()) {
                                bad("Invalid STATUS return option");
                                return;
                            }
                            f2 = false;
                            std::string_view it = x.atom();
                            if (it.empty()) {
                                bad("Invalid STATUS return option");
                                return;
                            }
                            status_items.push_back(to_upper(it));
                        }
                    } else {
                        bad("Unknown LIST return option");
                        return;
                    }
                }
            }
            if (!x.at_end()) {
                bad("Invalid LIST arguments");
                return;
            }
            (void)extended;
            // names in UTF-8
            auto decode = [&](const std::string& s, std::string& o) {
                if (utf8) {
                    o = s;
                    return true;
                }
                return utf7_decode(s, o) || (!is_ascii(s) && valid_utf8(s) && (o = s, true));
            };
            std::string ref8;
            if (!decode(ref, ref8)) {
                ok(lsub ? "LSUB completed" : "LIST completed");
                return;
            }
            // LIST "" "": the delimiter
            if (!lsub && patterns.size() == 1 && patterns[0].empty()) {
                out += "* LIST (\\Noselect) \"/\" \"\"\r\n";
                ok("LIST completed");
                return;
            }
            auto all = cfg->backend.mailboxes(user);
            if (!all) {
                no_of(all.error(), "LIST failed");
                return;
            }
            // every name, with the parents implied by a child
            struct Entry {
                std::string name;
                std::vector<std::string> attrs;
                bool exists = false;
                bool subscribed = false;
                bool special = false;
                bool children = false;
                bool subscribed_children = false;
            };
            std::vector<Entry> entries;
            std::unordered_map<std::string, size_t, sgcl::detail::KeyedHash, std::equal_to<>> at;   // name -> index in entries
            auto find = [&](const std::string& n) -> Entry* {
                auto it = at.find(n);
                return it == at.end() ? nullptr : &entries[it->second];
            };
            auto add = [&](Entry&& e) -> Entry& {
                at.emplace(e.name, entries.size());
                entries.push_back(std::move(e));
                return entries.back();
            };
            bool has_inbox = false;
            for (const auto& le : *all) {
                Entry e;
                e.name = std::string(le.name.as_string_view());
                has_inbox |= e.name == "INBOX";
                e.exists = true;
                for (const auto& a : le.attributes) {
                    if (iequal(a.as_string_view(), "\\Subscribed")) {
                        e.subscribed = true;
                    } else if (iequal(a.as_string_view(), "\\NonExistent")) {
                        e.exists = false;
                    } else {
                        e.attrs.emplace_back(a.as_string_view());
                        if (a.as_string_view() != "\\Noselect" && a.as_string_view() != "\\Noinferiors" && a.as_string_view() != "\\Marked" && a.as_string_view() != "\\Unmarked") {
                            e.special = true;
                        }
                    }
                }
                if (Entry* old = find(e.name)) {
                    old->subscribed |= e.subscribed;
                    old->exists |= e.exists;
                } else {
                    add(std::move(e));
                }
            }
            if (!has_inbox) {
                Entry e;
                e.name = "INBOX";
                e.exists = true;
                add(std::move(e));
            }
            const size_t real = entries.size();
            for (size_t i = 0; i < real; ++i) {
                std::string n = entries[i].name;
                const bool live = entries[i].exists;
                const bool sub = entries[i].subscribed;
                size_t slash;
                while ((slash = n.rfind('/')) != std::string::npos && slash > 0) {
                    n = n.substr(0, slash);
                    Entry* p = find(n);
                    if (!p) {
                        Entry e;
                        e.name = n;
                        p = &add(std::move(e));
                    }
                    p->children |= live;
                    p->subscribed_children |= sub;
                }
            }
            std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
                if (a.name == "INBOX") {
                    return b.name != "INBOX";
                }
                if (b.name == "INBOX") {
                    return false;
                }
                return a.name < b.name;
            });
            // the patterns whole (the reference before each, in UTF-8,
            // INBOX in any case), each once: decoded once for all the
            // names, not once a name
            std::vector<std::string> pats;
            {
                std::unordered_set<std::string, sgcl::detail::KeyedHash, std::equal_to<>> seen;
                for (const auto& p : patterns) {
                    std::string p8;
                    if (!decode(p, p8)) {
                        continue;
                    }
                    std::string pat = ref8 + p8;
                    if (istarts(pat, "INBOX") && (pat.size() == 5 || pat[5] == '/')) {
                        pat = "INBOX" + pat.substr(5);
                    }
                    if (seen.insert(pat).second) {
                        pats.push_back(std::move(pat));
                    }
                }
            }
            for (const auto& e : entries) {
                bool matched = false;
                for (const auto& pat : pats) {
                    if (pattern_match(pat, e.name)) {
                        matched = true;
                        break;
                    }
                }
                if (!matched) {
                    continue;
                }
                const bool selected_by = sel_subscribed ? (e.subscribed || (recursive && e.subscribed_children)) : sel_special ? (e.special || (recursive && e.children)) : (e.exists || e.children);
                if (!selected_by) {
                    continue;
                }
                if (sel_special && !e.special && !recursive) {
                    continue;
                }
                std::vector<std::string> attrs;
                if (!e.exists) {
                    attrs.push_back(rev2 || extended ? "\\NonExistent" : "\\Noselect");
                }
                if (ret_subscribed && e.subscribed) {
                    attrs.push_back("\\Subscribed");
                }
                if (!lsub && (ret_children || !extended)) {
                    attrs.push_back(e.children ? "\\HasChildren" : "\\HasNoChildren");
                }
                for (const auto& a : e.attrs) {
                    const bool is_use = a != "\\Noselect" && a != "\\Noinferiors" && a != "\\Marked" && a != "\\Unmarked";
                    if (!is_use || ret_special || !sel_special) {
                        attrs.push_back(a);
                    }
                }
                if (lsub && !e.subscribed) {
                    // LSUB: a parent of a subscribed child, not subscribed itself
                    if (!e.subscribed_children) {
                        continue;
                    }
                    attrs.clear();
                    attrs.push_back("\\Noselect");
                }
                out += lsub ? "* LSUB (" : "* LIST (";
                for (size_t i = 0; i < attrs.size(); ++i) {
                    if (i) {
                        out += ' ';
                    }
                    out += attrs[i];
                }
                out += ") \"/\" ";
                put_name(out, e.name);
                if (recursive && !e.subscribed && e.subscribed_children && sel_subscribed) {
                    out += " (\"CHILDINFO\" (\"SUBSCRIBED\"))";
                }
                out += "\r\n";
                if (!status_items.empty() && e.exists) {
                    std::string line;
                    if (status_line(string(e.name), status_items, line, false)) {
                        out += line;
                    }
                }
            }
            ok(lsub ? "LSUB completed" : "LIST completed");
        }

        // "* STATUS name (...)\r\n" of a mailbox; false (and a tagged NO
        // when tagged_errors) for one that cannot be opened or an item
        // unknown
        SGCL_API bool status_line(const string& name, const std::vector<std::string>& items, std::string& line, bool tagged_errors);

        void cmd_status(Lexer& x) {
            std::string_view raw;
            string name;
            if (!x.astring(raw, scratch) || !x.sp() || !x.eat('(')) {
                bad("Invalid STATUS arguments");
                return;
            }
            if (!name_in(raw, name)) {
                no("Invalid mailbox name", "CANNOT");
                return;
            }
            std::vector<std::string> items;
            bool first = true;
            while (!x.eat(')')) {
                if (!first && !x.sp()) {
                    bad("Invalid STATUS arguments");
                    return;
                }
                first = false;
                std::string_view w = x.atom();
                if (w.empty()) {
                    bad("Invalid STATUS arguments");
                    return;
                }
                items.push_back(to_upper(w));
            }
            if (!x.at_end() || items.empty()) {
                bad("Invalid STATUS arguments");
                return;
            }
            std::string line;
            if (!status_line(name, items, line, true)) {
                return;
            }
            out += line;
            ok("STATUS completed");
        }

        SGCL_API void cmd_append(Lexer& x);

        async::task<void> cmd_idle() {
            out += "+ idling\r\n";
            if (!co_await flush()) {
                ended = true;
                co_return;
            }
            // announcements while idling: written by the wake's task
            tracked_ptr<Session> self = me;
            if (view) {
                std::lock_guard<std::mutex> g(view->hub->m);
                view->wake = function<void()>([self]() { async::go(idle_push(self)); });
            }
            idling.store(true);
            async::go(idle_push(me));   // what is pending already
            // a poll of the backend for changes made outside the server
            async::stop_source poll;
            if (view && cfg->poll_interval > duration::zero()) {
                async::go(idle_poll(me, poll.token()));
            }
            sgcl::detail::CountedString line;   // DONE or what came in its place, of the line limit: counted (RULES 3.6 e, DESIGN 1423)
            entry->state.store(ConnEntry::idle);   // a shutdown may end the wait
            auto r = co_await in.read_line(line, cfg->max_command);
            poll.request_stop();
            int expected_state = ConnEntry::idle;
            if (!entry->state.compare_exchange_strong(expected_state, ConnEntry::active)) {
                ended = true;
            }
            {
                auto g = co_await out_lock.scoped_lock();
                idling.store(false);
                if (view) {
                    std::lock_guard<std::mutex> g2(view->hub->m);
                    view->wake = function<void()>();
                }
            }
            if (!r || *r != LineEnd::ok) {
                ended = true;
                co_return;
            }
            updates(true);
            if (iequal(line, "DONE")) {
                ok("IDLE terminated");
            } else {
                bad("Expected DONE");
            }
        }

        tracked_ptr<Session> me;   // the session's own pointer, for its tasks

        // The IDLE's tasks run detached (async::go): an exception out of
        // one would end the process, so each catches what the backend
        // throws (a poll's revision or open) and idle_failed ends the
        // session alone, as serve_connection's catch does for its own
        static async::task<void> idle_push(tracked_ptr<imap::detail::Session> self) noexcept {
            Session& s = *self;
            auto g = co_await s.out_lock.scoped_lock();
            if (!s.idling.load()) {
                co_return;
            }
            sgcl::detail::CountedString saved_out;
            saved_out.swap(s.out);
            string why;
            bool failed = false;
            try {
                s.updates(true);
            } catch (const std::exception& e) {
                failed = true;
                why = string::concat("IDLE: an announcement ended on an exception: ", e.what());
            } catch (...) {
                failed = true;
                why = string("IDLE: an announcement ended on an exception");
            }
            sgcl::detail::CountedString pushed;
            pushed.swap(s.out);
            s.out.swap(saved_out);
            if (failed) {
                co_await s.idle_failed(why);
                co_return;
            }
            if (!pushed.empty()) {
                (void)co_await write_all(s.conn, pushed);
            }
        }

        static async::task<void> idle_poll(tracked_ptr<imap::detail::Session> self, async::stop_token stop) noexcept {
            Session& s = *self;
            while (!stop.stop_requested()) {
                co_await async::select(stop.on_stop([] {}), async::timeout(sgcl::clock::now() + s.cfg->poll_interval, [] {}));
                if (stop.stop_requested() || !s.idling.load()) {
                    break;
                }
                string why;
                bool failed = false;
                try {
                    s.refresh();
                } catch (const std::exception& e) {
                    failed = true;
                    why = string::concat("IDLE: a poll of the backend ended on an exception: ", e.what());
                } catch (...) {
                    failed = true;
                    why = string("IDLE: a poll of the backend ended on an exception");
                }
                if (failed) {
                    auto g = co_await s.out_lock.scoped_lock();
                    co_await s.idle_failed(why);
                    break;
                }
                co_await idle_push(self);
            }
        }

        // An IDLE task's failure, out_lock held: reported; while the
        // session still idles, BYE [SERVERBUG] and the connection closed,
        // which ends the IDLE's read (cmd_idle takes out_lock before it
        // reads `ended`, so it is the session's own here). An IDLE already
        // ended goes on: its next commands meet the backend themselves
        // (a command's exception is its NO [SERVERBUG])
        async::task<void> idle_failed(const string& why) {
            cfg->report(why);
            if (!idling.load()) {
                co_return;
            }
            ended = true;
            // rules-lint: ok short: a fixed BYE
            const std::string bye = "* BYE [SERVERBUG] Internal server error\r\n";
            (void)co_await write_all(conn, bye);
            (void)conn.close();
        }

        void cmd_quota(Lexer& x, bool root) {
            std::string_view raw;
            if (!x.astring(raw, scratch) && !(root == false && x.source().substr(x.position(), 2) == "\"\"")) {
                bad("Invalid quota arguments");
                return;
            }
            if (!root && raw.empty() && x.source().substr(x.position(), 2) == "\"\"") {
                x.seek(x.position() + 2);
            }
            if (!x.at_end()) {
                bad("Invalid quota arguments");
                return;
            }
            if (!cfg->backend.has_quota()) {
                no("No quota", "CANNOT");
                return;
            }
            if (root) {
                string name;
                if (!name_in(raw, name)) {
                    no("Invalid mailbox name", "CANNOT");
                    return;
                }
                out += "* QUOTAROOT ";
                put_name(out, name.as_string_view());
                out += " \"\"\r\n";
            } else if (!raw.empty()) {
                no("No such quota root", "NONEXISTENT");
                return;
            }
            auto q = cfg->backend.quota(user);
            if (!q) {
                no_of(q.error(), "Quota unavailable");
                return;
            }
            out += "* QUOTA \"\" (";
            bool any = false;
            if (q->storage_limit) {
                out += "STORAGE ";
                put_number(out, q->storage_used);
                out += ' ';
                put_number(out, q->storage_limit);
                any = true;
            }
            if (q->messages_limit) {
                if (any) {
                    out += ' ';
                }
                out += "MESSAGE ";
                put_number(out, q->messages_used);
                out += ' ';
                put_number(out, q->messages_limit);
            }
            out += ")\r\n";
            ok(root ? "GETQUOTAROOT completed" : "GETQUOTA completed");
        }

        async::task<void> cmd_compress(Lexer& x) {
            if (!x.word("DEFLATE") || !x.at_end()) {
                bad("Unknown compression");
                co_return;
            }
            if (!cfg->compress) {
                no("Compression is off", "CANNOT");
                co_return;
            }
            if (compressed) {
                no("Already compressed", "COMPRESSIONACTIVE");
                co_return;
            }
            ok("DEFLATE active");
            if (!co_await flush()) {
                ended = true;
                co_return;
            }
            conn = deflate_connection(conn, in.pending());
            in.discard();
            in.reset(conn);
            compressed = true;
            replace_connection();
        }

        // --- selected ---------------------------------------------------------

        // The backend read again for changes from outside the server
        void refresh() {
            if (!view) {
                return;
            }
            tracked_ptr<Hub> h = view->hub;
            vector<function<void()>> wakes;
            {
                std::lock_guard<std::mutex> g(h->m);
                if (!h->dead) {
                    h->refresh(wakes);
                }
            }
            for (auto& w : wakes) {
                // this session's own wake is idle_push; others' are theirs
                w();
            }
        }

        // What happened to the selected mailbox announced: EXPUNGE (or
        // VANISHED) when allowed, EXISTS, RECENT, FETCH of flags, FLAGS
        void updates(bool expunges) {
            if (!view) {
                return;
            }
            Hub& h = *view->hub;
            std::lock_guard<std::mutex> g(h.m);
            View& v = *view;
            if (v.dead) {
                out += "* BYE [NONEXISTENT] The selected mailbox was deleted\r\n";
                ended = true;
                return;
            }
            if (expunges && !v.gone_uids.empty()) {
                std::vector<uint32_t> gone(v.gone_uids.begin(), v.gone_uids.end());
                v.gone_uids.clear();
                std::sort(gone.begin(), gone.end());
                gone.erase(std::unique(gone.begin(), gone.end()), gone.end());
                std::vector<uint32_t> vanished;
                // descending, so that each number is right when it is sent
                for (size_t i = gone.size(); i-- > 0;) {
                    const uint32_t seq = v.seq_of(gone[i]);
                    if (!seq) {
                        continue;
                    }
                    v.uids.erase(v.uids.begin() + (seq - 1));
                    v.recent.erase(std::remove(v.recent.begin(), v.recent.end(), gone[i]), v.recent.end());
                    if (qresync) {
                        vanished.push_back(gone[i]);
                    } else {
                        out += "* ";
                        put_number(out, seq);
                        out += " EXPUNGE\r\n";
                    }
                }
                if (!vanished.empty()) {
                    out += "* VANISHED ";
                    out += sequence_set(vector<uint32_t>(vanished.begin(), vanished.end())).to_string().as_string_view();
                    out += "\r\n";
                }
            }
            if (v.keywords_changed) {
                v.keywords_changed = false;
                put_flags_lines(out, h);
            }
            if (!v.new_uids.empty()) {
                std::vector<uint32_t> fresh(v.new_uids.begin(), v.new_uids.end());
                v.new_uids.clear();
                std::sort(fresh.begin(), fresh.end());
                bool any = false;
                for (uint32_t u : fresh) {
                    if (!h.find(u) || v.seq_of(u)) {
                        continue;
                    }
                    if (!v.uids.empty() && u < v.uids.back()) {
                        v.uids.insert(std::lower_bound(v.uids.begin(), v.uids.end(), u), u);
                    } else {
                        v.uids.push_back(u);
                    }
                    if (!v.read_only && u >= h.recent_from) {
                        v.recent.push_back(u);
                    }
                    any = true;
                }
                if (!v.read_only && h.uid_next > h.recent_from && any) {
                    h.recent_from = h.uid_next;
                }
                if (any) {
                    out += "* ";
                    put_number(out, v.uids.size());
                    out += " EXISTS\r\n";
                    if (!rev2) {
                        out += "* ";
                        put_number(out, v.recent.size());
                        out += " RECENT\r\n";
                    }
                }
            }
            if (!v.changed_uids.empty()) {
                std::vector<uint32_t> ch(v.changed_uids.begin(), v.changed_uids.end());
                v.changed_uids.clear();
                std::sort(ch.begin(), ch.end());
                ch.erase(std::unique(ch.begin(), ch.end()), ch.end());
                for (uint32_t u : ch) {
                    const uint32_t seq = v.seq_of(u);
                    const Msg* m = h.find(u);
                    if (!seq || !m) {
                        continue;
                    }
                    out += "* ";
                    put_number(out, seq);
                    out += " FETCH (UID ";
                    put_number(out, u);
                    out += " FLAGS ";
                    put_flags(out, *m, &v);
                    if (condstore) {
                        out += " MODSEQ (";
                        put_number(out, m->modseq);
                        out += ')';
                    }
                    out += ")\r\n";
                }
            }
        }

        // The messages of a set: (sequence number, UID) of the view, in
        // ascending order; false (BAD sent) for a number past the last
        template<class Pairs>
        bool messages_of(const sequence_set& set, bool uid, Pairs& outv) {
            const View& v = *view;
            if (set.is_saved()) {
                for (uint32_t u : saved) {
                    if (uint32_t s = v.seq_of(u)) {
                        outv.emplace_back(s, u);
                    }
                }
                return true;
            }
            const uint32_t count = uint32_t(v.uids.size());
            const vector<pair<uint32_t, uint32_t>> ranges = set.ranges();
            if (!uid) {
                for (auto [a, b] : ranges) {
                    if ((a && a > count) || (b && b > count)) {
                        bad("Invalid message sequence number");
                        return false;
                    }
                }
            }
            if (!count) {
                return true;
            }
            // the ranges sorted and joined once: each message then costs a
            // search among them, not a pass over all (a set may hold 30 000)
            SetIndex index;
            index.build(ranges);
            const uint32_t largest = uid ? v.uids.back() : count;
            for (uint32_t i = 0; i < count; ++i) {
                if (index.contains(uid ? v.uids[i] : i + 1, largest)) {
                    outv.emplace_back(i + 1, v.uids[i]);
                }
            }
            return true;
        }

        bool read_set(Lexer& x, sequence_set& set) {
            if (x.eat('$')) {
                set = sequence_set::saved();
                return true;
            }
            return SequenceAccess::read(set, x);
        }

        void cmd_close(bool expunge) {
            if (expunge && !view->read_only) {
                std::vector<uint32_t> del;
                {
                    std::lock_guard<std::mutex> g(view->hub->m);
                    for (uint32_t u : view->uids) {
                        const Msg* m = view->hub->find(u);
                        if (m && (m->flags & FlagDeleted)) {
                            del.push_back(u);
                        }
                    }
                }
                // CLOSE answers OK or BAD only (RFC 9051 §6.4.1): an expunge
                // refused (a DELETE or RENAME of the mailbox running, the
                // backend's failure) leaves the messages, the mailbox closed
                // all the same; a mailbox gone ends the session (BYE)
                if (!del.empty() && !expunge_uids(del, false, false) && ended) {
                    return;
                }
            }
            unselect(false);
            ok(expunge ? "CLOSE completed" : "UNSELECT completed");
        }

        // The UIDs expunged through the backend and the hub; the EXPUNGE
        // (or VANISHED) responses of this session when announce
        bool expunge_uids(const std::vector<uint32_t>& uids, bool announce, bool answer = true) {
            Hub& h = *view->hub;
            vector<function<void()>> wakes;
            bool done;
            {
                std::lock_guard<std::mutex> g(h.m);
                done = expunge_uids_locked(h, uids, announce, answer, wakes);
            }
            for (auto& w : wakes) {
                w();
            }
            return done;
        }

        // The same under the selected hub's mutex (held by the caller: a
        // MOVE holds it from its check through its copy and this)
        bool expunge_uids_locked(Hub& h, const std::vector<uint32_t>& uids, bool announce, bool answer, vector<function<void()>>& wakes) {
            std::vector<uint32_t> live;
            for (uint32_t u : uids) {
                if (h.find(u)) {
                    live.push_back(u);
                }
            }
            if (live.empty()) {
                return true;
            }
            if (!selected_writable_locked(h, answer)) {
                return false;
            }
            const uint64_t before = cfg->backend.has_revision() ? cfg->backend.revision(user, mailbox) : 0;
            bool threw = false;   // the backend's expunge thrown (reported): what it took is not known
            auto r = guarded("EXPUNGE", mailbox, threw, [&]() -> expected<change_result, io::error> {
                HubChange guard;
                // the UIDs are of the mailbox the hub read: one made again
                // under the name since (by another program) keeps its messages
                return cfg->backend.expunge(user, mailbox, vector<uint32_t>(live.begin(), live.end()), h.uid_validity);
            });
            if (!r && threw) {
                // the hub reads the mailbox again: the messages it took are
                // announced to every session, this one's at its next updates
                reread_thrown(h, wakes);
                if (answer) {
                    no("Internal error", "SERVERBUG");
                }
                return false;
            }
            if (!r && r.error().code() == make_error_code(errc::validity_changed)) {
                h.refresh(wakes, true);   // its UIDVALIDITY not the backend's: the hub killed, the view dead
                out += "* BYE [NONEXISTENT] The selected mailbox was deleted\r\n";
                ended = true;
                return false;
            }
            if (!r) {
                if (answer) {
                    no_of(r.error(), "EXPUNGE failed");
                } else {
                    cfg->report(string("EXPUNGE (CLOSE) failed: ") + r.error().message());
                }
                return false;
            }
            h.removed(live, r->modseq, view.get(), wakes);
            h.settle_change(r->revision_before, r->revision_after, before, wakes);
            // this session's own numbers
            std::sort(live.begin(), live.end());
            std::vector<uint32_t> vanished;
            for (size_t i = live.size(); i-- > 0;) {
                const uint32_t seq = view->seq_of(live[i]);
                if (!seq) {
                    continue;
                }
                view->uids.erase(view->uids.begin() + (seq - 1));
                view->recent.erase(std::remove(view->recent.begin(), view->recent.end(), live[i]), view->recent.end());
                if (!announce) {
                    continue;
                }
                if (qresync) {
                    vanished.push_back(live[i]);
                } else {
                    out += "* ";
                    put_number(out, seq);
                    out += " EXPUNGE\r\n";
                }
            }
            if (!vanished.empty()) {
                out += "* VANISHED ";
                out += sequence_set(vector<uint32_t>(vanished.begin(), vanished.end())).to_string().as_string_view();
                out += "\r\n";
            }
            saved.erase(std::remove_if(saved.begin(), saved.end(), [&](uint32_t u) { return std::binary_search(live.begin(), live.end(), u); }), saved.end());
            return true;
        }

        void cmd_expunge(Lexer& x, bool uid) {
            sequence_set set;
            if (uid && (!read_set(x, set) || !x.at_end())) {
                bad("Invalid UID EXPUNGE arguments");
                return;
            }
            if (!uid && !x.at_end()) {
                bad("EXPUNGE takes no arguments");
                return;
            }
            if (view->read_only) {
                no("Mailbox is read-only", "READ-ONLY");
                return;
            }
            std::vector<std::pair<uint32_t, uint32_t>> in_set;
            if (uid && !messages_of(set, true, in_set)) {
                return;
            }
            std::vector<uint32_t> del;
            {
                std::lock_guard<std::mutex> g(view->hub->m);
                if (uid) {
                    for (auto [s, u] : in_set) {
                        const Msg* m = view->hub->find(u);
                        if (m && (m->flags & FlagDeleted)) {
                            del.push_back(u);
                        }
                    }
                } else {
                    for (uint32_t u : view->uids) {
                        const Msg* m = view->hub->find(u);
                        if (m && (m->flags & FlagDeleted)) {
                            del.push_back(u);
                        }
                    }
                }
            }
            updates(true);
            if (!expunge_uids(del, true)) {
                return;
            }
            if (condstore) {
                std::string code = "HIGHESTMODSEQ ";
                {
                    std::lock_guard<std::mutex> g(view->hub->m);
                    put_number(code, view->hub->highest_modseq);
                }
                ok("EXPUNGE completed", code.c_str());
            } else {
                ok("EXPUNGE completed");
            }
        }

        // The content of a message, read through the backend
        expected<string, io::error> content_of(uint32_t uid) {
            return cfg->backend.read(user, mailbox, uid);
        }

        // SEARCH's work: the program read and judged; the matches as
        // (seq, uid) in ascending order
        bool run_search(Lexer& x, SearchParse& sp, std::vector<std::pair<uint32_t, uint32_t>>& matches, uint64_t& max_modseq) {
            SearchKey root;
            if (!parse_search_keys(x, root, sp, scratch, 0)) {
                bad("Invalid search criteria");
                return false;
            }
            if (!x.at_end()) {
                bad("Invalid search criteria");
                return false;
            }
            if (sp.uses_modseq) {
                condstore = true;
            }
            // a snapshot of the messages' data under the lock
            struct Item {
                uint32_t seq, uid;
                uint8_t flags;
                std::vector<std::string> keywords;
                uint64_t size, modseq;
                DateTime date;
                bool recent;
            };
            std::vector<Item> items;
            uint32_t largest_uid = 0;
            {
                Hub& h = *view->hub;
                std::lock_guard<std::mutex> g(h.m);
                items.reserve(view->uids.size());
                for (size_t i = 0; i < view->uids.size(); ++i) {
                    const uint32_t u = view->uids[i];
                    const Msg* m = h.find(u);
                    if (!m) {
                        continue;
                    }
                    items.push_back(Item{uint32_t(i + 1), u, m->flags, m->keywords, m->size, m->modseq, m->date,
                                         std::binary_search(view->recent.begin(), view->recent.end(), u)});
                }
                largest_uid = view->uids.empty() ? 0 : view->uids.back();
            }
#if SGCL_SIMULATION
            const int64_t now = sim::detail::wall_now_ns() / 1000000000;   // the run's wall clock
#else
            const int64_t now = int64_t(std::time(nullptr));
#endif
            std::vector<uint32_t> saved_sorted = saved;
            std::sort(saved_sorted.begin(), saved_sorted.end());
            max_modseq = 0;
            for (const auto& it : items) {
                SearchMessage m;
                m.seq = it.seq;
                m.uid = it.uid;
                m.flags = it.flags;
                m.keywords = &it.keywords;
                m.size = it.size;
                m.internal_date = it.date;
                m.modseq = it.modseq;
                m.recent = it.recent;
                m.largest_seq = uint32_t(view->uids.size());
                m.largest_uid = largest_uid;
                m.now = now;
                m.saved = &saved_sorted;
                string content;
                std::string bytes;
                bool loaded = false;
                if (sp.needs_content) {
                    m.content = [&]() -> const std::string* {
                        if (!loaded) {
                            loaded = true;
                            auto c = content_of(it.uid);
                            if (!c) {
                                return nullptr;
                            }
                            bytes = std::string(c->as_string_view());
                        }
                        return &bytes;
                    };
                }
                std::unique_ptr<SearchText> text;
                if (judge(root, m, text)) {
                    matches.emplace_back(it.seq, it.uid);
                    max_modseq = std::max(max_modseq, it.modseq);
                }
            }
            return true;
        }

        // CHARSET of SEARCH, SORT, THREAD: one this side reads into UTF-8,
        // else BADCHARSET
        bool charset_of(std::string_view cs, SearchParse& sp) {
            if (iequal(cs, "UTF-8") || iequal(cs, "US-ASCII")) {
                return true;
            }
            if (txt::encoding_from_name(string(cs))) {
                sp.charset = std::string(cs);
                return true;
            }
            no("Unknown charset", "BADCHARSET (US-ASCII UTF-8)");
            return false;
        }

        void cmd_search(Lexer& x, bool uid) {
            // [RETURN (options)] [CHARSET name] keys
            bool esearch = rev2;
            bool r_min = false, r_max = false, r_all = false, r_count = false, r_save = false;
            if (x.word("RETURN")) {
                esearch = true;
                if (!x.sp() || !x.eat('(')) {
                    bad("Invalid RETURN options");
                    return;
                }
                bool first = true;
                while (!x.eat(')')) {
                    if (!first && !x.sp()) {
                        bad("Invalid RETURN options");
                        return;
                    }
                    first = false;
                    std::string_view w = x.atom();
                    if (iequal(w, "MIN")) {
                        r_min = true;
                    } else if (iequal(w, "MAX")) {
                        r_max = true;
                    } else if (iequal(w, "ALL")) {
                        r_all = true;
                    } else if (iequal(w, "COUNT")) {
                        r_count = true;
                    } else if (iequal(w, "SAVE")) {
                        r_save = true;
                    } else {
                        bad("Unknown RETURN option");
                        return;
                    }
                }
                if (!r_min && !r_max && !r_count && !r_save) {
                    r_all = true;
                }
                if (!r_min && !r_max && !r_count && !r_all && r_save) {
                    // SAVE alone: nothing returned
                }
                if (!x.sp()) {
                    bad("Missing search criteria");
                    return;
                }
            } else if (rev2) {
                r_all = true;
            }
            SearchParse sp;
            if (x.word("CHARSET")) {
                std::string_view cs;
                if (!x.sp() || !x.astring(cs, scratch) || !x.sp()) {
                    bad("Invalid CHARSET");
                    return;
                }
                std::string c(cs);
                if (!charset_of(c, sp)) {
                    return;
                }
            }
            std::vector<std::pair<uint32_t, uint32_t>> matches;
            uint64_t modseq = 0;
            if (!run_search(x, sp, matches, modseq)) {
                if (r_save) {
                    saved.clear();
                }
                return;
            }
            if (r_save) {
                saved.clear();
                if (r_min && !matches.empty() && !r_all && !r_count && !r_max) {
                    saved.push_back(matches.front().second);
                } else if (r_max && !matches.empty() && !r_all && !r_count && !r_min) {
                    saved.push_back(matches.back().second);
                } else if (r_min && r_max && !r_all && !r_count && !matches.empty()) {
                    saved.push_back(matches.front().second);
                    saved.push_back(matches.back().second);
                } else {
                    for (auto& m : matches) {
                        saved.push_back(m.second);
                    }
                }
            }
            if (esearch) {
                if (r_save && !r_min && !r_max && !r_count && !r_all) {
                    updates(uid);
                    ok("SEARCH completed");
                    return;
                }
                out += "* ESEARCH (TAG ";
                put_quoted(out, tag);
                out += ')';
                if (uid) {
                    out += " UID";
                }
                if (!matches.empty()) {
                    if (r_min) {
                        out += " MIN ";
                        put_number(out, uid ? matches.front().second : matches.front().first);
                    }
                    if (r_max) {
                        out += " MAX ";
                        put_number(out, uid ? matches.back().second : matches.back().first);
                    }
                    if (r_all) {
                        out += " ALL ";
                        std::vector<uint32_t> nums;
                        for (auto& m : matches) {
                            nums.push_back(uid ? m.second : m.first);
                        }
                        out += sequence_set(vector<uint32_t>(nums.begin(), nums.end())).to_string().as_string_view();
                    }
                }
                if (r_count) {
                    out += " COUNT ";
                    put_number(out, matches.size());
                }
                if (sp.uses_modseq && !matches.empty()) {
                    out += " MODSEQ ";
                    put_number(out, modseq);
                }
                out += "\r\n";
            } else {
                out += "* SEARCH";
                for (auto& m : matches) {
                    out += ' ';
                    put_number(out, uid ? m.second : m.first);
                }
                if (sp.uses_modseq && !matches.empty()) {
                    out += " (MODSEQ ";
                    put_number(out, modseq);
                    out += ')';
                }
                out += "\r\n";
            }
            updates(uid);
            ok("SEARCH completed");
        }

        // The sort information of a message, read once and kept in its cache
        const SortInfo* sort_info_of(uint32_t uid, Msg& snapshot) {
            auto cache = snapshot.cache;
            {
                std::lock_guard<std::mutex> g(cache->m);
                if (cache->sort) {
                    return cache->sort.get();
                }
            }
            auto c = content_of(uid);
            auto info = std::make_unique<SortInfo>(c ? sort_info(c->as_string_view(), snapshot.date) : SortInfo{snapshot.date, {}, false, {}, {}, {}, {}, {}, {}, {}});
            std::lock_guard<std::mutex> g(cache->m);
            if (!cache->sort) {
                cache->sort = std::move(info);
            }
            return cache->sort.get();
        }

        // SORT and THREAD: the matches with what they are sorted by
        bool sort_items_of(Lexer& x, std::vector<SortItem>& items, vector<tracked_ptr<MsgCache>>& keep) {
            std::string_view cs;
            if (!x.astring(cs, scratch) || !x.sp()) {
                bad("Invalid charset");
                return false;
            }
            SearchParse sp;
            if (!charset_of(std::string(cs), sp)) {
                return false;
            }
            std::vector<std::pair<uint32_t, uint32_t>> matches;
            uint64_t modseq;
            if (!run_search(x, sp, matches, modseq)) {
                return false;
            }
            vector<Msg> snap;
            {
                std::lock_guard<std::mutex> g(view->hub->m);
                for (auto [s, u] : matches) {
                    const Msg* m = view->hub->find(u);
                    if (m) {
                        snap.push_back(*m);
                    }
                }
            }
            size_t k = 0;
            for (auto [s, u] : matches) {
                if (k >= snap.size() || snap[k].uid != u) {
                    continue;
                }
                Msg& m = snap[k++];
                keep.push_back(m.cache);
                items.push_back(SortItem{s, u, m.size, m.date, sort_info_of(u, m)});
            }
            return true;
        }

        void cmd_sort(Lexer& x, bool uid) {
            std::vector<SortKey> keys;
            if (!parse_sort_keys(x, keys) || !x.sp()) {
                bad("Invalid sort criteria");
                return;
            }
            std::vector<SortItem> items;
            vector<tracked_ptr<MsgCache>> keep;
            if (!sort_items_of(x, items, keep)) {
                return;
            }
            sort_items(items, keys);
            out += "* SORT";
            for (const auto& it : items) {
                out += ' ';
                put_number(out, uid ? it.uid : it.seq);
            }
            out += "\r\n";
            updates(uid);
            ok("SORT completed");
        }

        void cmd_thread(Lexer& x, bool uid) {
            std::string_view alg = x.atom();
            const bool refs = iequal(alg, "REFERENCES");
            if (!refs && !iequal(alg, "ORDEREDSUBJECT")) {
                bad("Unknown threading algorithm");
                return;
            }
            if (!x.sp()) {
                bad("Invalid THREAD arguments");
                return;
            }
            std::vector<SortItem> items;
            vector<tracked_ptr<MsgCache>> keep;
            if (!sort_items_of(x, items, keep)) {
                return;
            }
            auto roots = refs ? thread_references(items) : thread_ordered_subject(items);
            out += "* THREAD ";
            for (const auto& r : roots) {
                put_thread(out, *r, items, uid);
            }
            out += "\r\n";
            updates(uid);
            ok("THREAD completed");
        }

        // --- FETCH -------------------------------------------------------------

        struct FetchItem {
            enum class Kind : uint8_t { uid, flags, internal_date, size, envelope, body, body_structure, modseq, section, binary, binary_size, rfc822, rfc822_header, rfc822_text };
            Kind kind;
            Section section;
            bool peek = false;
            bool partial = false;
            uint64_t offset = 0, length = 0;
            sgcl::detail::CountedString name;   // as the response names it
        };

        // The items of a FETCH, a peer's (the command line's limit), which
        // its frame holds across the answers' writes: counted (RULES 3.6 e,
        // DESIGN 1429)
        using FetchItems = sgcl::detail::CountedVector<FetchItem>;

        bool parse_fetch_item(Lexer& x, FetchItems& items) {
            using K = FetchItem::Kind;
            std::string_view w = x.run([](unsigned char c) { return atom_char(c) && c != '[' && c != '<'; });
            const std::string u = to_upper(w);
            auto add = [&](K k) {
                items.emplace_back().kind = k;   // built in its holder, the frame's counted items
            };
            if (u == "ALL" || u == "FAST" || u == "FULL") {
                add(K::flags);
                add(K::internal_date);
                add(K::size);
                if (u != "FAST") {
                    add(K::envelope);
                }
                if (u == "FULL") {
                    add(K::body);
                }
                return true;
            }
            if (u == "UID") {
                add(K::uid);
            } else if (u == "FLAGS") {
                add(K::flags);
            } else if (u == "INTERNALDATE") {
                add(K::internal_date);
            } else if (u == "RFC822.SIZE") {
                add(K::size);
            } else if (u == "ENVELOPE") {
                add(K::envelope);
            } else if (u == "BODYSTRUCTURE") {
                add(K::body_structure);
            } else if (u == "MODSEQ") {
                add(K::modseq);
                condstore = true;
            } else if (u == "RFC822") {
                add(K::rfc822);
            } else if (u == "RFC822.HEADER") {
                add(K::rfc822_header);
            } else if (u == "RFC822.TEXT") {
                add(K::rfc822_text);
            } else if (u == "BODY" && x.peek() != '[') {
                add(K::body);
            } else if (u == "BODY" || u == "BODY.PEEK" || u == "BINARY" || u == "BINARY.PEEK" || u == "BINARY.SIZE") {
                // rules-lint: ok handed on: moved into `items` at the end of this branch, the counted items the FETCH's frame
                // holds across the answers' writes (cmd_fetch, DESIGN 1429); on a refusal the item, within the command line's
                // limit, dies here
                FetchItem it{};
                it.kind = u == "BINARY.SIZE" ? K::binary_size : u[1] == 'I' ? K::binary : K::section;
                it.peek = u == "BODY.PEEK" || u == "BINARY.PEEK";
                std::string_view sec;
                if (!section_text(x, sec) || !parse_section(sec, it.section)) {
                    return false;
                }
                if (it.kind != K::section && it.section.text != Section::Text::all) {
                    return false;   // BINARY takes part numbers alone
                }
                if (x.eat('<')) {
                    if (it.kind == K::binary_size || !x.number(it.offset) || !x.eat('.') || !x.number(it.length) || it.length == 0 || !x.eat('>')) {
                        return false;
                    }
                    it.partial = true;
                }
                const std::string name = (it.kind == K::section ? "BODY[" : it.kind == K::binary ? "BINARY[" : "BINARY.SIZE[") + section_name(it.section) + "]";
                it.name.assign(name.data(), name.size());
                if (it.partial) {
                    it.name += '<';
                    put_number(it.name, it.offset);
                    it.name += '>';
                }
                items.push_back(std::move(it));
            } else {
                return false;
            }
            return true;
        }

        // ENVELOPE, BODY and BODYSTRUCTURE of a message, read once and kept
        template<class Out>
        bool structure_of(Msg& m, const string& content, int which, Out& o) {
            const int k = utf8 ? 1 : 0;
            auto& cache = *m.cache;
            {
                std::lock_guard<std::mutex> g(cache.m);
                if (cache.parsed[k]) {
                    o += (which == 0 ? cache.envelope[k] : which == 1 ? cache.body[k] : cache.structure[k]).as_string_view();
                    return true;
                }
            }
            if (content.empty() && m.size) {
                return false;
            }
            Structure st(content.as_string_view());
            std::string env, body, bs;
            put_envelope(env, st.root, utf8);
            put_body(body, content.as_string_view(), st.root, false, utf8);
            put_body(bs, content.as_string_view(), st.root, true, utf8);
            string made[3] = {string(env), string(body), string(bs)};   // made before the lock (RULES 3.8)
            std::lock_guard<std::mutex> g(cache.m);
            if (!cache.parsed[k]) {
                cache.envelope[k] = std::move(made[0]);
                cache.body[k] = std::move(made[1]);
                cache.structure[k] = std::move(made[2]);
                cache.parsed[k] = true;
            }
            o += (which == 0 ? cache.envelope[k] : which == 1 ? cache.body[k] : cache.structure[k]).as_string_view();
            return true;
        }

        async::task<void> cmd_fetch(Lexer& x, bool uid) {
            using K = FetchItem::Kind;
            sequence_set set;
            if (!read_set(x, set) || !x.sp()) {
                bad("Invalid FETCH arguments");
                co_return;
            }
            FetchItems items;
            bool ok_items = true;
            if (x.eat('(')) {
                bool first = true;
                while (!x.eat(')')) {
                    if (!first && !x.sp()) {
                        ok_items = false;
                        break;
                    }
                    first = false;
                    if (!parse_fetch_item(x, items)) {
                        ok_items = false;
                        break;
                    }
                }
            } else {
                ok_items = parse_fetch_item(x, items);
            }
            if (!ok_items) {
                bad("Invalid FETCH items");
                co_return;
            }
            // (CHANGEDSINCE n [VANISHED])
            uint64_t changed_since = 0;
            bool has_changed_since = false, vanished = false;
            if (x.eat(' ')) {
                if (!x.eat('(')) {
                    bad("Invalid FETCH modifiers");
                    co_return;
                }
                bool first = true;
                while (!x.eat(')')) {
                    if (!first && !x.sp()) {
                        bad("Invalid FETCH modifiers");
                        co_return;
                    }
                    first = false;
                    if (x.word("CHANGEDSINCE")) {
                        if (!x.sp() || !x.number(changed_since)) {
                            bad("Invalid CHANGEDSINCE");
                            co_return;
                        }
                        has_changed_since = true;
                        condstore = true;
                    } else if (x.word("VANISHED")) {
                        vanished = true;
                    } else {
                        bad("Unknown FETCH modifier");
                        co_return;
                    }
                }
            }
            if (!x.at_end()) {
                bad("Invalid FETCH arguments");
                co_return;
            }
            if (vanished && (!uid || !qresync || !has_changed_since)) {
                bad("VANISHED needs UID FETCH, QRESYNC and CHANGEDSINCE");
                co_return;
            }
            if (has_changed_since) {
                bool has = false;
                for (auto& it : items) {
                    has |= it.kind == K::modseq;
                }
                if (!has) {
                    items.push_back(FetchItem{K::modseq, {}, false, false, 0, 0, {}});
                }
            }
            if (uid) {
                bool has = false;
                for (auto& it : items) {
                    has |= it.kind == K::uid;
                }
                if (!has) {
                    items.insert(items.begin(), FetchItem{K::uid, {}, false, false, 0, 0, {}});
                }
            }
            // the messages a FETCH names (the mailbox's size), across the
            // answers' writes: counted (RULES 3.6 e, DESIGN 1429)
            sgcl::detail::CountedVector<std::pair<uint32_t, uint32_t>> msgs;
            if (!messages_of(set, uid, msgs)) {
                co_return;
            }
            bool needs_content = false, sets_seen = false, has_flags = false;
            for (const auto& it : items) {
                switch (it.kind) {
                    case K::envelope:
                    case K::body:
                    case K::body_structure:
                    case K::section:
                    case K::binary:
                    case K::binary_size:
                    case K::rfc822:
                    case K::rfc822_header:
                    case K::rfc822_text: needs_content = true; break;
                    default: break;
                }
                sets_seen |= ((it.kind == K::section || it.kind == K::binary) && !it.peek) || it.kind == K::rfc822 || it.kind == K::rfc822_text;
                has_flags |= it.kind == K::flags;
            }
            if (view->read_only) {
                sets_seen = false;
            }
            if (vanished) {
                // the UIDs of the set gone (RFC 7162 §3.2.6), its ranges
                // merged first and the gaps kept as ranges (vanished_since);
                // a "$" names no ranges, and so none gone
                std::vector<pair<uint32_t, uint32_t>> gone;
                if (!set.is_saved()) {
                    SetIndex index;   // sorted and joined before the hub's lock
                    index.build(set.ranges());
                    std::lock_guard<std::mutex> g(view->hub->m);
                    gone = vanished_since(*view->hub, &index, last_uid(*view->hub, view->uids));
                }
                if (!gone.empty()) {
                    out += "* VANISHED (EARLIER) ";
                    put_ranges(out, gone);
                    out += "\r\n";
                }
            }
            // \Seen set first, for the messages read whole or in part
            if (sets_seen) {
                std::vector<uint32_t> to_mark;
                {
                    std::lock_guard<std::mutex> g(view->hub->m);
                    for (auto [s, u] : msgs) {
                        const Msg* m = view->hub->find(u);
                        if (m && !(m->flags & FlagSeen)) {
                            to_mark.push_back(u);
                        }
                    }
                }
                if (!to_mark.empty()) {
                    (void)store_flags(to_mark, FlagSeen, {}, 1, 0, false, nullptr);   // refused during a DELETE or RENAME: left unseen
                    if (ended) {
                        co_return;   // the mailbox gone (BYE): nothing read by its name
                    }
                }
            }
            bool expunged = false;
            for (auto [seq, u] : msgs) {
                // rules-lint: ok one message's keywords, copied under the lock
                Msg m;
                {
                    std::lock_guard<std::mutex> g(view->hub->m);
                    const Msg* p = view->hub->find(u);
                    if (!p) {
                        expunged = true;
                        continue;
                    }
                    m = *p;
                }
                if (has_changed_since && m.modseq <= changed_since) {
                    continue;
                }
                string content;
                if (needs_content) {
                    auto c = content_of(u);
                    if (!c) {
                        expunged = true;
                        continue;
                    }
                    content = *c;
                }
                const size_t response_start = out.size();   // this message's response begins here
                out += "* ";
                put_number(out, seq);
                out += " FETCH (";
                bool first = true;
                auto sep = [&] {
                    if (!first) {
                        out += ' ';
                    }
                    first = false;
                };
                const bool marked = sets_seen;
                for (const auto& it : items) {
                    sep();
                    switch (it.kind) {
                        case K::uid:
                            out += "UID ";
                            put_number(out, u);
                            break;
                        case K::flags:
                            out += "FLAGS ";
                            put_flags(out, m, view.get());
                            break;
                        case K::internal_date:
                            out += "INTERNALDATE \"";
                            out += format_date_time(m.date);
                            out += '"';
                            break;
                        case K::size:
                            out += "RFC822.SIZE ";
                            put_number(out, m.size);
                            break;
                        case K::modseq:
                            out += "MODSEQ (";
                            put_number(out, m.modseq);
                            out += ')';
                            break;
                        case K::envelope:
                            out += "ENVELOPE ";
                            structure_of(m, content, 0, out);
                            break;
                        case K::body:
                            out += "BODY ";
                            structure_of(m, content, 1, out);
                            break;
                        case K::body_structure:
                            out += "BODYSTRUCTURE ";
                            structure_of(m, content, 2, out);
                            break;
                        case K::rfc822:
                            out += "RFC822 ";
                            put_literal(out, content.as_string_view(), false);
                            break;
                        case K::rfc822_header:
                        case K::rfc822_text: {
                            Structure st(content.as_string_view());
                            Section sec;
                            sec.text = it.kind == K::rfc822_header ? Section::Text::header : Section::Text::text;
                            std::string bytes;
                            section_bytes(content.as_string_view(), st.root, sec, bytes);
                            out += it.kind == K::rfc822_header ? "RFC822.HEADER " : "RFC822.TEXT ";
                            put_literal(out, bytes, false);
                            break;
                        }
                        case K::section:
                        case K::binary:
                        case K::binary_size: {
                            // the bytes sent: a view of the message when they are all of it
                            // (BODY[], BINARY[] of a multipart), never copied before the
                            // response takes them; a part or a decoding made in `bytes`
                            std::string bytes;
                            bool whole = false;
                            bool found;
                            bool cte_ok = true;
                            if (it.section.path.empty() && it.section.text == Section::Text::all) {
                                if (it.kind == K::section) {
                                    whole = true;
                                    found = true;
                                } else {
                                    Structure st(content.as_string_view());
                                    found = true;
                                    if (st.root.multipart()) {
                                        whole = true;
                                    } else {
                                        cte_ok = decoded_content(content.as_string_view().substr(st.root.body_begin, st.root.body_end - st.root.body_begin), st.root.encoding, bytes);
                                    }
                                }
                            } else {
                                Structure st(content.as_string_view());
                                if (it.kind == K::section) {
                                    found = section_bytes(content.as_string_view(), st.root, it.section, bytes);
                                } else {
                                    const Part* p = resolve_part(st.root, it.section.path);
                                    found = p != nullptr;
                                    if (p) {
                                        cte_ok = decoded_content(content.as_string_view().substr(p->body_begin, p->body_end - p->body_begin), p->encoding, bytes);
                                    }
                                }
                            }
                            (void)found;
                            if (!cte_ok) {
                                // this message's response dropped: what is before it (the
                                // answers of commands pipelined ahead, this FETCH's responses
                                // of the earlier messages) stays
                                out.resize(response_start);
                                no("Unknown Content-Transfer-Encoding", "UNKNOWN-CTE");
                                co_return;
                            }
                            std::string_view v = whole ? content.as_string_view() : std::string_view(bytes);
                            if (it.kind == K::binary_size) {
                                out += it.name;
                                out += ' ';
                                put_number(out, v.size());
                                break;
                            }
                            if (it.partial) {
                                v = it.offset >= v.size() ? std::string_view() : v.substr(size_t(it.offset), size_t(std::min<uint64_t>(it.length, v.size() - it.offset)));
                            }
                            out += it.name;
                            out += ' ';
                            if (it.kind == K::binary && v.find('\0') != std::string_view::npos) {
                                put_literal(out, v, false, true);
                            } else {
                                put_literal(out, v, false);
                            }
                            break;
                        }
                    }
                }
                if (marked && !has_flags) {
                    sep();
                    out += "FLAGS ";
                    put_flags(out, m, view.get());
                }
                out += ")\r\n";
                if (out.size() > (size_t(256) << 10)) {
                    if (!co_await flush()) {
                        ended = true;
                        co_return;
                    }
                }
            }
            updates(uid);
            if (expunged) {
                no("Some messages were expunged", "EXPUNGEISSUE");
            } else {
                ok("FETCH completed");
            }
        }

        // --- STORE ---------------------------------------------------------------

        // Flags changed through the backend and the hub: mode 0 replaces, 1
        // adds, 2 removes; messages whose modseq is past unchanged_since
        // (when given) left alone, their UIDs in modified. The FETCH
        // responses of this session when answer.
        // false when nothing was stored for a refusal: answered (NO, when
        // answer) or the session ended (BYE); the caller answers no more
        // The keywords one STORE or one APPEND message may name, each
        // counted once whatever its case: more is NO [LIMIT], answered
        // before the hub's mutex (a merge of k keywords into each message
        // of a mailbox is under it)
        static constexpr size_t max_keywords = 128;

        // A STORE's keywords each once (in ASCII case, the first spelling
        // kept), in their order; false past max_keywords
        static bool distinct_keywords(std::vector<std::string>& kw) {
            if (kw.size() < 2) {
                return true;
            }
            std::unordered_set<std::string, sgcl::detail::KeyedHash, std::equal_to<>> seen;
            size_t n = 0;
            for (size_t i = 0; i < kw.size(); ++i) {
                if (!seen.insert(to_upper(kw[i])).second) {
                    continue;
                }
                if (n == max_keywords) {
                    return false;
                }
                if (n != i) {
                    kw[n] = std::move(kw[i]);
                }
                ++n;
            }
            kw.resize(n);
            return true;
        }

        // Whether an APPEND message's flags name at most max_keywords
        // keywords (each counted once whatever its case)
        SGCL_API static bool keywords_within(const vector<string>& flags);

        bool store_flags(const std::vector<uint32_t>& uids, uint8_t sys, const std::vector<std::string>& keywords, int mode, uint64_t unchanged_since,
                         bool check_unchanged, std::vector<uint32_t>* modified, bool answer = false, bool silent = true, bool uid_cmd = false) {
            Hub& h = *view->hub;
            vector<function<void()>> wakes;
            std::vector<uint32_t> changed_list;
            bool gone = false;   // the mailbox made again under the name: the session ends (BYE)
            bool threw = false;  // the backend's store thrown (reported): the hub read again, NO [SERVERBUG]
            // the keywords (each once: distinct_keywords) by their upper
            // case, for the merges: each message's keywords looked up in
            // it, not each against each, and made outside the hub's mutex
            std::unordered_map<std::string, size_t, sgcl::detail::KeyedHash, std::equal_to<>> key_at;
            std::vector<char> has;   // mode 1: which of them a message has
            if (mode != 0) {
                for (size_t i = 0; i < keywords.size(); ++i) {
                    key_at.emplace(to_upper(keywords[i]), i);
                }
                has.resize(keywords.size());
            }
            {
                std::lock_guard<std::mutex> g(h.m);
                vector<flag_update> updates_list;
                std::vector<std::pair<uint8_t, std::vector<std::string>>> next;
                std::vector<uint32_t> touched;
                for (uint32_t u : uids) {
                    Msg* m = h.find(u);
                    if (!m) {
                        continue;
                    }
                    if (check_unchanged && m->modseq > unchanged_since) {
                        if (modified) {
                            modified->push_back(u);
                        }
                        continue;
                    }
                    uint8_t f = m->flags;
                    std::vector<std::string> kw = m->keywords;
                    if (mode == 0) {
                        f = sys;
                        kw.clear();
                        for (const auto& k : keywords) {
                            kw.push_back(k);
                        }
                    } else if (mode == 1) {
                        f |= sys;
                        if (!keywords.empty()) {
                            std::fill(has.begin(), has.end(), char(0));
                            for (const auto& e : kw) {
                                if (auto it = key_at.find(to_upper(e)); it != key_at.end()) {
                                    has[it->second] = 1;
                                }
                            }
                            for (size_t i = 0; i < keywords.size(); ++i) {
                                if (!has[i]) {
                                    kw.push_back(keywords[i]);
                                }
                            }
                        }
                    } else {
                        f &= uint8_t(~sys);
                        if (!keywords.empty()) {
                            kw.erase(std::remove_if(kw.begin(), kw.end(), [&](const std::string& e) { return key_at.find(to_upper(e)) != key_at.end(); }), kw.end());
                        }
                    }
                    if (f == m->flags && kw == m->keywords) {
                        // no change: still answered (RFC 9051 §6.4.6)
                        if (answer && !silent) {
                            touched.push_back(u);
                        }
                        continue;
                    }
                    flag_update fu;
                    fu.uid = u;
                    fu.flags = flags_of(f, kw);
                    updates_list.push_back(fu);
                    next.emplace_back(f, std::move(kw));
                    changed_list.push_back(u);
                }
                if (!updates_list.empty()) {
                    if (!selected_writable_locked(h, answer)) {
                        return false;
                    }
                    const uint64_t before = cfg->backend.has_revision() ? cfg->backend.revision(user, mailbox) : 0;
                    auto r = guarded("STORE", mailbox, threw, [&]() -> expected<change_result, io::error> {
                        HubChange guard;
                        // the UIDs are of the mailbox the hub read: one made again
                        // under the name since (by another program) keeps its flags
                        return cfg->backend.store(user, mailbox, updates_list, h.uid_validity);
                    });
                    if (!r && r.error().code() == make_error_code(errc::validity_changed)) {
                        h.refresh(wakes, true);   // its UIDVALIDITY not the backend's: the hub killed, the view dead
                        out += "* BYE [NONEXISTENT] The selected mailbox was deleted\r\n";
                        ended = true;
                        gone = true;   // nothing stored, nothing answered; the wakes still run
                    } else if (!r && threw) {
                        // what it stored before it threw is not known: read again
                        reread_thrown(h, wakes);
                        if (answer) {
                            no("Internal error", "SERVERBUG");
                        }
                    } else if (!r) {
                        if (answer) {
                            no_of(r.error(), "STORE failed");
                        }
                        return false;
                    } else {
                        for (size_t i = 0; i < changed_list.size(); ++i) {
                            Msg* m = h.find(changed_list[i]);
                            if (m) {
                                m->flags = next[i].first;
                                m->keywords = std::move(next[i].second);
                                m->modseq = r->modseq;
                            }
                        }
                        if (r->modseq > h.highest_modseq) {
                            h.highest_modseq = r->modseq;
                        }
                        h.changed(changed_list, view.get(), wakes);
                        h.settle_change(r->revision_before, r->revision_after, before, wakes);
                    }
                }
                if (answer && !gone && !threw) {
                    std::vector<uint32_t> say = changed_list;
                    say.insert(say.end(), touched.begin(), touched.end());
                    std::sort(say.begin(), say.end());
                    for (uint32_t u : say) {
                        const uint32_t seq = view->seq_of(u);
                        const Msg* m = h.find(u);
                        if (!seq || !m) {
                            continue;
                        }
                        if (silent && !condstore) {
                            continue;
                        }
                        out += "* ";
                        put_number(out, seq);
                        out += " FETCH (";
                        bool first = true;
                        if (uid_cmd || qresync) {
                            out += "UID ";
                            put_number(out, u);
                            first = false;
                        }
                        if (!silent) {
                            if (!first) {
                                out += ' ';
                            }
                            out += "FLAGS ";
                            put_flags(out, *m, view.get());
                            first = false;
                        }
                        if (condstore) {
                            if (!first) {
                                out += ' ';
                            }
                            out += "MODSEQ (";
                            put_number(out, m->modseq);
                            out += ')';
                        }
                        out += ")\r\n";
                    }
                }
            }
            for (auto& w : wakes) {
                w();
            }
            return !gone && !threw;
        }

        void cmd_store(Lexer& x, bool uid) {
            sequence_set set;
            if (!read_set(x, set) || !x.sp()) {
                bad("Invalid STORE arguments");
                return;
            }
            uint64_t unchanged_since = 0;
            bool check = false;
            if (x.peek() == '(') {
                x.eat('(');
                if (!x.word("UNCHANGEDSINCE") || !x.sp() || !x.number(unchanged_since) || !x.eat(')') || !x.sp()) {
                    bad("Invalid STORE modifiers");
                    return;
                }
                check = true;
                condstore = true;
            }
            std::string_view item = x.atom();
            std::string u = to_upper(item);
            int mode;
            if (!u.empty() && u[0] == '+') {
                mode = 1;
                u.erase(0, 1);
            } else if (!u.empty() && u[0] == '-') {
                mode = 2;
                u.erase(0, 1);
            } else {
                mode = 0;
            }
            bool silent = false;
            if (u == "FLAGS.SILENT") {
                silent = true;
            } else if (u != "FLAGS") {
                bad("Invalid STORE item");
                return;
            }
            if (!x.sp()) {
                bad("Invalid STORE arguments");
                return;
            }
            vector<string> flags;
            if (x.peek() == '(') {
                if (!parse_flag_list(x, flags)) {
                    bad("Invalid STORE flags");
                    return;
                }
            } else {
                while (!x.at_end()) {
                    std::string_view f;
                    if (!x.flag(f)) {
                        bad("Invalid STORE flags");
                        return;
                    }
                    flags.push_back(string(f));
                    if (!x.eat(' ')) {
                        break;
                    }
                }
            }
            if (!x.at_end()) {
                bad("Invalid STORE arguments");
                return;
            }
            uint8_t sys = 0;
            std::vector<std::string> kw;
            for (const auto& f : flags) {
                const uint8_t b = system_flag(f.as_string_view());
                if (b) {
                    sys |= b;
                } else if (iequal(f.as_string_view(), "\\Recent")) {
                    continue;   // the server's own, silently ignored
                } else if (f.as_string_view()[0] == '\\') {
                    bad("Invalid flag");
                    return;
                } else {
                    kw.emplace_back(f.as_string_view());
                }
            }
            if (!distinct_keywords(kw)) {
                no("Too many keywords", "LIMIT");
                return;
            }
            if (view->read_only) {
                no("Mailbox is read-only", "READ-ONLY");
                return;
            }
            std::vector<std::pair<uint32_t, uint32_t>> msgs;
            if (!messages_of(set, uid, msgs)) {
                return;
            }
            std::vector<uint32_t> uids;
            for (auto [s, u2] : msgs) {
                uids.push_back(u2);
            }
            std::vector<uint32_t> modified;
            if (!store_flags(uids, sys, kw, mode, unchanged_since, check, &modified, true, silent, uid)) {
                return;   // answered, or the session ends
            }
            updates(uid);
            if (!modified.empty()) {
                std::vector<uint32_t> nums;
                for (uint32_t m : modified) {
                    nums.push_back(uid ? m : view->seq_of(m));
                }
                std::string code = "MODIFIED " + std::string(sequence_set(vector<uint32_t>(nums.begin(), nums.end())).to_string().as_string_view());
                ok("Conditional STORE failed", code.c_str());
            } else {
                ok("STORE completed");
            }
        }

        // --- COPY, MOVE --------------------------------------------------------

        SGCL_API void cmd_copy(Lexer& x, bool uid, bool move);

        // The UIDVALIDITY a write's results say its messages went into (0:
        // none given); `mixed` when they name several (the mailbox made
        // again among the writes)
        SGCL_API static uint32_t written_validity(const vector<stored_message>& written, bool& mixed) noexcept;

        static bool written_mixed(const vector<stored_message>& written) noexcept {
            bool mixed = false;
            (void)written_validity(written, mixed);
            return mixed;
        }

        // The UIDs a write put in, grouped by the UIDVALIDITY of the
        // mailbox each went into: the backend's result's, else `fallback`
        // (0: not known)
        SGCL_API static std::vector<pair<uint32_t, std::vector<uint32_t>>> written_groups(const vector<stored_message>& written, uint32_t fallback);

        // The messages one command wrote into the mailboxes a name had (made
        // again among its writes by another program), by groups of
        // UIDVALIDITY, taken out of the one the name has now: each group
        // expunged against its own UIDVALIDITY, which a backend that checks
        // it refuses for the others (gone, or renamed, with the mailbox
        // they went into); with a backend whose expunge checks none, only
        // the group of the UIDVALIDITY the name has now (read here), a
        // group of none known never (expunged by the name it could take
        // another mailbox's messages). The name's hub reads its mailbox
        // again, an open of it in progress reads again
        SGCL_API void undo_written(const string& name, const std::vector<pair<uint32_t, std::vector<uint32_t>>>& groups, const char* command,
                          vector<function<void()>>& wakes);

        // A list of UIDs in its order, runs of consecutive ones as ranges
        SGCL_API static std::string _pairs(const std::vector<uint32_t>& v);
    };

    // A connection served to its end
    SGCL_API async::task<void> serve_connection(tracked_ptr<ServerImpl> s, tracked_ptr<ServerSettings> cfg, net::connection c, bool tls) noexcept;
}
