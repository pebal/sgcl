//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/imap/detail/session.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/connection_buffer.h>
#include <sgcl/core/detail/keyed_hash.h>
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
#include <sgcl/net/imap/error.h>
#include <sgcl/net/imap/types.h>
#include <sgcl/net/ip.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/zone.h>
#include <src/net/detail/wiping_text.h>
#include <src/net/imap/detail/io.h>
#include <src/net/imap/detail/response.h>
#include <src/net/imap/detail/search.h>
#include <src/net/imap/detail/server_state.h>
#include <src/net/imap/detail/session.h>
#include <src/net/imap/detail/server_state_state.h>
#include <src/net/imap/detail/syntax.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <exception>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_set>
#include <utility>
#include <vector>
#if SGCL_SIMULATION
#include <src/sim/hooks.h>
#endif

namespace sgcl::inline v1::net::imap::detail {
    void Session::tagged(std::string_view status, const char* code, std::string_view text) {
        out += tag;
        out += ' ';
        out += status;
        out += ' ';
        if (code) {
            out += '[';
            out += code;
            out += "] ";
        }
        out += text;
        out += "\r\n";
    }

    auto Session::run(tracked_ptr<imap::detail::Session> self) noexcept -> async::task<void> {
        Session& s = *self;
        s.out = "* OK [CAPABILITY " + s.capabilities() + "] " + std::string(s.cfg->greeting.as_string_view()) + "\r\n";
        if (!co_await s.flush()) {
            co_return;
        }
        while (!s.ended) {
            const duration limit = s.state == State::not_authenticated ? s.cfg->login_timeout : s.cfg->idle_timeout;
            s.conn.set_read_deadline(limit > duration::zero() ? sgcl::clock::now() + limit : time_point());
            auto got = co_await s.read_command();
            if (!got || !*got) {
                break;
            }
            if (s.cmd.empty()) {
                continue;
            }
            int expected_state = ConnEntry::idle;
            if (!s.entry->state.compare_exchange_strong(expected_state, ConnEntry::active)) {
                break;   // a shutdown closed it meanwhile
            }
            co_await s.dispatch();
            // commands that came pipelined are answered in one write:
            // the output waits while the next command is buffered whole
            if (s.ended || !s.in.has_line() || s.out.size() > (size_t(64) << 10)) {
                if (!co_await s.flush()) {
                    break;
                }
            }
            s.entry->state.store(ConnEntry::idle);
            if (auto hook = server_look_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
                hook();
            }
            if (s.srv->shutting_down.load() && !s.ended) {
                // close() stores closed before shutting_down: a session that
                // sees its shutting_down sees closed too, and ends without a
                // word, as close() ends the sessions at once (its page);
                // before, a session at this look while close() went on to its
                // connections wrote the shutdown's BYE first (DESIGN 1665)
                if (s.srv->closed.load()) {
                    break;
                }
                s.out += "* BYE [UNAVAILABLE] Server shutting down\r\n";
                (void)co_await s.flush();
                break;
            }
        }
        // a command that never reached dispatch (a line past max_command, the
        // connection ended inside it, a shutdown before it ran) may hold a
        // LOGIN's password: zeroed however the session ends (RULES 3.17)
        s.wipe_command();
        s.in.wipe();   // the read block too, whatever it still holds
        s.leave();
    }

    auto Session::read_command() noexcept -> async::task<expected<bool, io::error>> {
        sgcl::detail::clear_buffer(cmd);   // an APPEND's room not kept while the session waits (DESIGN 561)
        tag.clear();
        const uint64_t literal_cap = state == State::not_authenticated ? std::min<uint64_t>(cfg->max_command, cfg->max_literal) : cfg->max_literal;
        const uint64_t whole_cap = uint64_t(cfg->max_command) + literal_cap;
        for (;;) {
            const size_t line_start = cmd.size();
            auto r = co_await in.read_line(cmd, size_t(std::min<uint64_t>(cmd.size() + uint64_t(cfg->max_command), whole_cap)));
            if (!r) {
                co_return unexpected(r.error());
            }
            if (*r == LineEnd::eof) {
                co_return false;
            }
            if (*r == LineEnd::too_long) {
                out += line_start == 0 ? "* BYE [TOOBIG] Command line too long\r\n" : "* BYE [TOOBIG] Command too long\r\n";
                (void)co_await flush();
                co_return false;
            }
            if (tag.empty()) {
                Lexer x(cmd);
                tag = std::string(x.run(tag_char));
                if (tag.empty() || !x.eat(' ')) {
                    tag = "*";
                }
            }
            if (line_start > cmd.size()) {
                // the line shorter than what was read before it: a
                // protocol error, the command dropped (never an
                // exception out of the session)
                bad("Invalid command");
                wipe_command();   // a refused LOGIN's or AUTHENTICATE's line zeroed in cmd and the read block before cmd lets it go (RULES 3.17)
                (void)co_await flush();
                cmd.clear();
                tag.clear();
                co_return true;
            }
            LiteralHead h = literal_at_end(std::string_view(cmd.data() + line_start, cmd.size() - line_start));
            if (!h.found) {
                co_return true;
            }
            if (h.overflow || h.size > literal_cap || cmd.size() + 2 + h.size > whole_cap) {
                if (h.sync && !h.overflow) {
                    // the client waits for our word: none, the command refused
                    bad("Literal too big", "TOOBIG");
                    wipe_command();   // as above: the line refused unread may carry a password
                    (void)co_await flush();
                    cmd.clear();
                    tag.clear();
                    co_return true;
                }
                out += tag + " BAD [TOOBIG] Literal too big\r\n* BYE [TOOBIG] Literal too big\r\n";
                (void)co_await flush();
                co_return false;
            }
            if (h.sync) {
                out += "+ Ready for literal data\r\n";
                if (!co_await flush()) {
                    co_return false;
                }
            }
            net::detail::wiping_append(cmd, "\r\n", 2);   // a LOGIN's literal follows: no growth leaves the line's copy behind
            auto lit = co_await in.read_exact(cmd, size_t(h.size));
            if (!lit) {
                co_return unexpected(lit.error());
            }
            if (!*lit) {
                co_return false;
            }
        }
    }

    auto Session::dispatch() noexcept -> async::task<void> {
        Lexer x(cmd);
        std::string_view t = x.run(tag_char);
        if (t.empty() || !x.eat(' ')) {
            tag = "*";
            out += "* BAD Missing tag\r\n";
            co_return;
        }
        std::string_view name = x.atom();
        if (name.empty()) {
            bad("Missing command");
            co_return;
        }
        // rules-lint: ok short: a command's name; one the server does not know is answered BAD before any suspension, so across one it
        // is a name of the fixed list, at most 12 characters, in the string's own room (u and sub alike)
        const std::string u = to_upper(name);
        bool uid = false;
        // rules-lint: ok short: a UID command's name, as u above
        std::string sub;
        if (u == "UID") {
            if (!x.eat(' ')) {
                bad("Missing UID command");
                co_return;
            }
            sub = to_upper(x.atom());
            uid = true;
        }
        const bool arg = x.eat(' ');
        (void)arg;
        try {
            co_await _dispatch(x, uid ? sub : u, uid);
        } catch (const std::exception& e) {
            cfg->report(string(std::string("command ") + u + ": " + e.what()));
            no("Internal error", "SERVERBUG");
        }
    }

    void Session::replace_connection() {
        std::lock_guard<std::mutex> g(srv->lock);
        entry->c = conn;
    }

    auto Session::hub_of(const string& name) -> expected<tracked_ptr<Hub>, io::error> {
        const string key = ServerImpl::key(user, name);
        const imap::backend& b = cfg->backend;
        auto pin = [](const tracked_ptr<Hub>& h) noexcept {
            ++h->holders;   // under srv->lock
        };
        tracked_ptr<Opening> op;
        uint64_t stale = 0;
        size_t added_from = 0, removed_from = 0;   // what was recorded before the read began is in it
        {
            std::lock_guard<std::mutex> g(srv->lock);
            if (srv->changing_reaches(user, name)) {
                // a DELETE, RENAME or CREATE of it in progress
                return unexpected(imap_error(errc::unavailable, "select", name));
            }
            if (tracked_ptr<Hub> h = srv->live_hub_locked(key)) {
                pin(h);
                return h;
            }
            op = srv->opening_begin(key, user, name);
            stale = op->stale;
            added_from = op->added.size();
            removed_from = op->removed.size();
        }
        for (int attempt = 0;; ++attempt) {
            // read and loaded outside the lock
            const uint64_t revision = b.has_revision() ? b.revision(user, name) : 0;
            auto c = b.open(user, name);
            tracked_ptr<Hub> h;
            if (c) {
                h = make_tracked<Hub>(b);
                h->user = user;
                h->name = name;
                h->load(*c);
                h->revision = revision;
            }
            std::lock_guard<std::mutex> g(srv->lock);
            if (srv->changing_reaches(user, name)) {
                srv->opening_end(key, op);
                return unexpected(imap_error(errc::unavailable, "select", name));
            }
            if (tracked_ptr<Hub> other = srv->live_hub_locked(key)) {
                srv->opening_end(key, op);
                pin(other);
                return other;
            }
            if (op->stale == stale) {
                if (!c) {
                    srv->opening_end(key, op);
                    return unexpected(c.error());
                }
                // what the sessions did while it read
                vector<function<void()>> none;   // no views yet
                for (size_t i = added_from; i < op->added.size(); ++i) {
                    h->added_written(op->added[i], none);
                }
                if (removed_from < op->removed.size()) {
                    h->removed(std::vector<uint32_t>(op->removed.begin() + std::ptrdiff_t(removed_from), op->removed.end()), 0, nullptr, none);
                }
                srv->opening_end(key, op);
                h->holders = 1;
                srv->hubs[key] = h;
                return h;
            }
            if (attempt == 2) {
                srv->opening_end(key, op);
                return unexpected(imap_error(errc::unavailable, "select", name));
            }
            stale = op->stale;
            added_from = op->added.size();
            removed_from = op->removed.size();
        }
    }

    void Session::release_hub(const tracked_ptr<Hub>& h) {
        std::lock_guard<std::mutex> g(srv->lock);
        if (--h->holders == 0) {
            const string key = ServerImpl::key(h->user, h->name);
            auto it = srv->hubs.find(key);
            if (it != srv->hubs.end() && it->second == h) {
                srv->hubs.erase(it);
                // an open in progress may have read before the hub's
                // last change: it reads again
                auto o = srv->openings.find(key);
                if (o != srv->openings.end()) {
                    ++o->second->stale;
                }
            }
        }
    }

    int Session::listed_as_mailbox(const string& name) {
        try {
            auto list = cfg->backend.mailboxes(user);
            if (!list) {
                return -1;
            }
            for (const auto& e : *list) {
                if (e.name == name && !e.has_attribute(string("\\NonExistent")) && !e.has_attribute(string("\\Noselect"))) {
                    return 1;
                }
            }
            return 0;
        } catch (const std::exception& e) {
            cfg->report(string::concat("DELETE: a backend's call ended on an exception: ", e.what()));
        }
        return -1;
    }

    void Session::cmd_delete(Lexer& x) {
        std::string_view raw;
        string name;
        if (!x.astring(raw, scratch) || !x.at_end()) {
            bad("Invalid DELETE arguments");
            return;
        }
        if (!name_in(raw, name)) {
            no("Invalid mailbox name", "CANNOT");
            return;
        }
        if (name == "INBOX") {
            no("INBOX cannot be deleted", "CANNOT");
            return;
        }
        if (view && mailbox == name) {
            unselect(false);
        }
        ChangeGuard changing(*srv, user, name, false);   // a write or an open of the name meanwhile is overtaken
        const int listed = listed_as_mailbox(name);   // the state before: a failure takes effect only for a mailbox that was there
        auto r = [&] {
                HubChange guard;
                return cfg->backend.remove(user, name);
            }();
        if (!r) {
            // a backend's own failure (not one of imap's errc) for a
            // mailbox listed before the call and no longer listed after
            // it took effect: the folder left the store and something of
            // it stayed on the disk (maildir: a file not deleted, under
            // the name the folder was moved to). DELETE succeeds for the
            // client, the leftover is the administrator's, reported
            // (DESIGN 557); ENOENT left nothing over (a DELETE or a
            // RENAME of another session took the folder first). A name
            // that was not a mailbox, or one still listed, is NO with
            // the error, as RFC 9051 has it
            if (r.error().code().category() == category() || listed != 1 || listed_as_mailbox(name) != 0) {
                no_of(r.error(), "DELETE failed");
                return;
            }
            if (r.error().code() != std::errc::no_such_file_or_directory) {
                cfg->report(string::concat("DELETE ", name, ": the mailbox is gone, what was left of it is not: ", r.error().message()));
            }
        }
        changing.done();
        // the hub of exactly this name only: the children stay; an open
        // in progress reads again
        tracked_ptr<Hub> h;
        {
            std::lock_guard<std::mutex> g(srv->lock);
            srv->identity_changed(user, name, false);
            auto it = srv->hubs.find(ServerImpl::key(user, name));
            if (it != srv->hubs.end()) {
                h = it->second;
                srv->hubs.erase(it);
            }
        }
        if (h) {
            vector<function<void()>> wakes;
            {
                std::lock_guard<std::mutex> g(h->m);
                h->killed(wakes);
            }
            for (auto& w : wakes) {
                w();
            }
        }
        ok("DELETE completed");
    }

    void Session::cmd_rename(Lexer& x) {
        std::string_view a, b;
        std::string sa;
        if (!x.astring(a, scratch)) {
            bad("Invalid RENAME arguments");
            return;
        }
        sa = std::string(a);
        if (!x.sp() || !x.astring(b, scratch) || !x.at_end()) {
            bad("Invalid RENAME arguments");
            return;
        }
        string from, to;
        if (!name_in(sa, from) || !name_in(b, to)) {
            no("Invalid mailbox name", "CANNOT");
            return;
        }
        if (to == "INBOX") {
            no("INBOX exists", "ALREADYEXISTS");
            return;
        }
        if (!valid_mailbox_name(to.as_string_view())) {
            no("Invalid mailbox name", "CANNOT");
            return;
        }
        if (view && (mailbox == from || is_under(mailbox.as_string_view(), from.as_string_view())) && from != "INBOX") {
            unselect(false);
        }
        // both names (and those under them) changing: a write or an open
        // of them meanwhile is overtaken
        ChangeGuard changing_from(*srv, user, from, from != "INBOX");
        ChangeGuard changing_to(*srv, user, to, true, false);   // its hubs not marked: a RENAME onto a name that exists fails
        auto r = [&] {
                HubChange guard;
                return cfg->backend.rename(user, from, to);
            }();
        if (!r) {
            no_of(r.error(), "RENAME failed");
            return;
        }
        changing_from.done();
        changing_to.done();
        if (from == "INBOX") {
            srv->changed_outside(user, from);
        } else {
            srv->drop_hubs(user, from);
        }
        ok("RENAME completed");
    }

    bool Session::status_line(const string& name, const std::vector<std::string>& items, std::string& line, bool tagged_errors) {
        struct Counts {
            uint32_t messages = 0, unseen = 0, deleted = 0, uid_next = 0, uid_validity = 0, recent = 0;
            uint64_t size = 0, modseq = 0;
        } c;
        tracked_ptr<Hub> h = srv->find_hub(user, name);
        if (h) {
            std::lock_guard<std::mutex> g(h->m);
            c.messages = uint32_t(h->msgs.size());
            for (const auto& m : h->msgs) {
                c.unseen += !(m.flags & FlagSeen);
                c.deleted += (m.flags & FlagDeleted) != 0;
                c.size += m.size;
                c.recent += m.uid >= h->recent_from;
            }
            c.uid_next = h->uid_next;
            c.uid_validity = h->uid_validity;
            c.modseq = h->highest_modseq;
        } else {
            auto mb = cfg->backend.open(user, name);
            if (!mb) {
                if (tagged_errors) {
                    no_of(mb.error(), "STATUS failed");
                }
                return false;
            }
            c.messages = uint32_t(mb->messages.size());
            for (const auto& m : mb->messages) {
                bool seen = false, del = false;
                for (const auto& f : m.flags) {
                    seen |= iequal(f.as_string_view(), "\\Seen");
                    del |= iequal(f.as_string_view(), "\\Deleted");
                }
                c.unseen += !seen;
                c.deleted += del;
                c.size += m.size;
            }
            c.uid_next = mb->uid_next;
            c.uid_validity = mb->uid_validity;
            c.modseq = mb->highest_modseq;
        }
        line = "* STATUS ";
        put_name(line, name.as_string_view());
        line += " (";
        bool first = true;
        for (const auto& it : items) {
            if (!first) {
                line += ' ';
            }
            first = false;
            line += it;
            line += ' ';
            if (it == "MESSAGES") {
                put_number(line, c.messages);
            } else if (it == "UNSEEN") {
                put_number(line, c.unseen);
            } else if (it == "UIDNEXT") {
                put_number(line, c.uid_next);
            } else if (it == "UIDVALIDITY") {
                put_number(line, c.uid_validity);
            } else if (it == "DELETED") {
                put_number(line, c.deleted);
            } else if (it == "SIZE") {
                put_number(line, c.size);
            } else if (it == "HIGHESTMODSEQ") {
                put_number(line, c.modseq);
                condstore = true;
            } else if (it == "RECENT" && !rev2) {
                put_number(line, c.recent);
            } else {
                if (tagged_errors) {
                    bad("Unknown STATUS item");
                }
                return false;
            }
        }
        line += ")\r\n";
        return true;
    }

    void Session::cmd_append(Lexer& x) {
        std::string_view raw;
        string name;
        if (!x.astring(raw, scratch) || !x.sp()) {
            bad("Invalid APPEND arguments");
            return;
        }
        if (!name_in(raw, name)) {
            no("Invalid mailbox name", "CANNOT");
            return;
        }
        struct One {
            vector<string> flags;
            DateTime date;
            bool has_date = false;
            std::string_view text;
        };
        vector<One> msgs;
        // 1*( [flags SP] [date-time SP] (literal / "UTF8" SP "(" literal8 ")") )
        for (;;) {
            One m;
            if (x.peek() == '(') {
                if (!parse_flag_list(x, m.flags) || !x.sp()) {
                    bad("Invalid APPEND flags");
                    return;
                }
                for (const auto& f : m.flags) {
                    if (iequal(f.as_string_view(), "\\Recent") || (f.as_string_view()[0] == '\\' && !system_flag(f.as_string_view()))) {
                        bad("Invalid APPEND flag");
                        return;
                    }
                }
                if (!keywords_within(m.flags)) {
                    no("Too many keywords", "LIMIT");
                    return;
                }
            }
            if (x.peek() == '"') {
                std::string_view d;
                if (!x.string(d, scratch) || !parse_date_time(d, m.date) || !x.sp()) {
                    bad("Invalid APPEND date-time");
                    return;
                }
                m.has_date = true;
            }
            bool wrapped = false;
            if (x.word("UTF8")) {
                if (!x.sp() || !x.eat('(')) {
                    bad("Invalid APPEND UTF8 data");
                    return;
                }
                wrapped = true;
            } else if (x.word("CATENATE")) {
                no("CATENATE is not supported", "CANNOT");
                return;
            }
            if (!x.literal(m.text, true)) {
                bad("APPEND needs a literal");
                return;
            }
            if (wrapped && !x.eat(')')) {
                bad("Invalid APPEND UTF8 data");
                return;
            }
            if (m.text.empty()) {
                no("Empty message", "CANNOT");
                return;
            }
            msgs.push_back(std::move(m));
            if (x.at_end()) {
                break;
            }
            if (!x.sp()) {
                bad("Invalid APPEND arguments");
                return;
            }
        }
        // the messages appended one by one; MULTIAPPEND (RFC 3502) is
        // all or nothing: when one fails, those appended before it are
        // expunged again, and the sessions are told of none of them (a
        // hub that read them through a refresh meanwhile is told they
        // are gone). The backend's revision is read before, between and
        // after the appends: a change from outside the server among
        // them is read in (a refresh), not settled over
        uint32_t validity = 0;
        std::vector<uint32_t> uids;
        vector<stored_message> stored;
        WriteGuard writing(*srv, user, name);   // a DELETE, RENAME or CREATE of the name meanwhile: see Writing
        const imap::backend& be = cfg->backend;
        // the UIDVALIDITY a rollback expunges against when the backend's
        // append gives none: read before the first append, so that a
        // mailbox deleted and made again after it (by another program
        // too) is refused by the backend, or, with a backend whose
        // expunge checks none, found by the server, never the new one's
        // messages taken (only a MULTIAPPEND can roll back)
        uint32_t rollback_validity = 0;
        if (msgs.size() > 1) {
            if (auto v = be.uid_validity(user, name)) {
                rollback_validity = *v;
            }
        }
        // the UIDs appended, grouped by the UIDVALIDITY of the mailbox
        // each went into (the backend's result's, else the one read
        // before): more than one group when the mailbox was made again
        // among the appends (by another program)
        auto groups = [&] {
            return written_groups(stored, rollback_validity);
        };
        const bool revisions = be.has_revision();
        bool outside = false;
        uint64_t start = 0, last = 0;
        // the messages left in when the APPEND stops overtaken: the hub
        // of the name (and an open of it) reads its mailbox again
        auto reread = [&] {
            bool stale = false;
            vector<function<void()>> wakes;
            if (tracked_ptr<Hub> h = srv->hub_for_added(user, name, stored, writing.ticket, stale)) {
                std::lock_guard<std::mutex> g(h->m);
                if (stale) {
                    h->refresh(wakes, true);
                } else {
                    for (const auto& s : stored) {
                        h->added_written(s, wakes);
                    }
                }
            }
            for (auto& w : wakes) {
                w();
            }
        };
        // the APPEND overtaken by a change of the name (the server's own
        // DELETE, RENAME or CREATE): with a backend that checks and
        // results that name their UIDVALIDITY, what went into the
        // mailbox the name has now is taken out again (an append that
        // landed after the change), the rest stays where it went;
        // otherwise nothing is taken by the name, and the hub reads again
        auto overtaken = [&] {
            bool known = be.has_expunge_check() && !stored.empty();
            for (const auto& s : stored) {
                known &= s.uid_validity != 0;
            }
            if (known) {
                vector<function<void()>> wakes;
                undo_written(name, groups(), "APPEND", wakes);
                for (auto& w : wakes) {
                    w();
                }
            } else {
                reread();
            }
        };
        // a message refused, or a backend's call around it thrown
        // (`threw`: its append, a revision read; reported by guarded):
        // those appended before it (and it, when its append went in)
        // taken out again, as MULTIAPPEND is all or nothing (RFC 3502),
        // the hub told; NO
        bool threw = false;
        auto refuse = [&](const io::error& err) {
            const auto gs = groups();
            if (!uids.empty() && srv->write_moved(writing.ticket)) {
                // the appended ones are in the mailbox the name had:
                // expunging their UIDs by the name would take
                // another mailbox's messages
                cfg->report(string("APPEND: the mailbox was deleted, renamed or made again during the APPEND; the messages appended before the one refused were not expunged by the name"));
                overtaken();
            } else if (gs.size() > 1) {
                // made again among the appends (by another program):
                // each mailbox's own undone
                vector<function<void()>> wakes;
                undo_written(name, gs, "APPEND", wakes);
                for (auto& w : wakes) {
                    w();
                }
            } else if (!uids.empty()) {
                // a backend whose expunge checks no UIDVALIDITY: the
                // one the name has now read first, and the UIDs of
                // another not expunged by the name; nor when either
                // is not known (the read's error, or none: unknown)
                // (none known: by the name, 0 being "any" to a backend
                // that checks, it could take another mailbox's)
                optional<io::error> skip;
                bool unknown = false;
                string why;   // the report of an unknown one
                if (!gs[0].first) {
                    unknown = true;
                    skip = imap_error(errc::cannot, "expunge", name);
                    why = string("APPEND: no UIDVALIDITY of the messages appended before the one refused is known; they were not expunged");
                } else if (!be.has_expunge_check()) {
                    bool read_threw = false;
                    if (auto v = guarded("APPEND", name, read_threw, [&] { return be.uid_validity(user, name); }); !v) {
                        unknown = true;
                        skip = v.error();
                        why = string("APPEND: the UIDVALIDITY of the mailbox not read; the messages appended before the one refused were not expunged: ") +
                              v.error().message();
                    } else if (*v != gs[0].first) {
                        skip = imap_error(errc::validity_changed, "expunge", name);
                    }
                }
                bool undo_threw = false;   // which of them the rollback took is not known: the hub reads again
                auto undone = [&]() -> expected<change_result, io::error> {
                    if (skip) {
                        return unexpected(*skip);
                    }
                    return guarded("APPEND", name, undo_threw, [&]() -> expected<change_result, io::error> {
                        HubChange guard;
                        return cfg->backend.expunge(user, name, vector<uint32_t>(uids.begin(), uids.end()), gs[0].first);
                    });
                }();
                vector<function<void()>> wakes;
                bool stale = false;   // the name's mailbox maybe another now: the hub reads it again
                if (undone) {
                    // a hub that read them meanwhile (a refresh) is
                    // told they are gone; an open in progress
                    // takes them out
                    if (tracked_ptr<Hub> h = srv->hub_for_removed(user, name, uids, writing.ticket, stale)) {
                        std::lock_guard<std::mutex> g(h->m);
                        if (stale || (gs[0].first && gs[0].first != h->uid_validity)) {
                            reread_thrown(*h, wakes);   // or the hub's mailbox is not the one they went into
                        } else {
                            h->removed(uids, undone->modseq, nullptr, wakes);
                            if (revisions) {
                                reread_thrown(*h, wakes, false);
                            }
                        }
                    }
                } else if (unknown || undone.error().code() == make_error_code(errc::validity_changed)) {
                    // the mailbox deleted and made again (by another
                    // program): the appended ones went with the old
                    // one (or, from a backend whose append gives no
                    // UIDVALIDITY, are the new one's now); or which
                    // mailbox the name has is not known: nothing
                    // taken, and its hub reads it again
                    cfg->report(unknown ? why
                                        : string("APPEND: the mailbox was made again during the APPEND; the messages appended before the one refused were not expunged"));
                    srv->reopen(user, name);   // an open in progress reads again too
                    if (tracked_ptr<Hub> h = srv->find_hub(user, name)) {
                        std::lock_guard<std::mutex> g(h->m);
                        reread_thrown(*h, wakes);
                    }
                } else {
                    cfg->report(string("APPEND: the messages appended before the one refused were not expunged: ") + undone.error().message());
                    // they stay: the sessions are told of them
                    if (tracked_ptr<Hub> h = srv->hub_for_added(user, name, stored, writing.ticket, stale)) {
                        std::lock_guard<std::mutex> g(h->m);
                        if (stale || undo_threw) {
                            reread_thrown(*h, wakes);
                        } else {
                            for (const auto& s : stored) {
                                h->added_written(s, wakes);
                            }
                        }
                    }
                }
                for (auto& w : wakes) {
                    w();
                }
            }
            if (threw) {
                no("Internal error", "SERVERBUG");
            } else if (err.code() == make_error_code(errc::nonexistent)) {
                no("No such mailbox", "TRYCREATE");
            } else {
                no_of(err, "APPEND failed");
            }
        };
        for (auto& m : msgs) {
            if (!uids.empty() && srv->write_generation_moved(writing.ticket)) {
                // the name deleted, renamed or made meanwhile: what is
                // in is in the mailbox the name had (gone, or renamed),
                // not to be expunged from the one it has now; the rest
                // not written into another mailbox
                overtaken();
                no("The mailbox was deleted, renamed or made again during APPEND", "UNAVAILABLE");
                return;
            }
            if (revisions) {
                auto read = guarded("APPEND", name, threw, [&]() -> expected<uint64_t, io::error> { return be.revision(user, name); });
                if (!read) {
                    refuse(read.error());
                    return;
                }
                const uint64_t before = *read;
                if (uids.empty()) {
                    start = before;
                } else {
                    outside |= before != last;
                }
            }
#if SGCL_SIMULATION
            const time_t now = time_t(sim::detail::wall_now_ns() / 1000000000);   // the run's wall clock
#else
            const time_t now = std::time(nullptr);
#endif
            DateTime d = m.has_date ? m.date : DateTime{int64_t(now), 0};
            time::datetime when = time::datetime::from_unix(d.unix_seconds, time::zone::fixed(duration(std::chrono::minutes(d.offset))));
            auto r = guarded("APPEND", name, threw, [&]() -> expected<stored_message, io::error> {
                HubChange guard;
                return cfg->backend.append(user, name, string(m.text), m.flags, when);
            });
            if (!r) {
                refuse(r.error());
                return;
            }
            uids.push_back(r->uid);
            stored.push_back(*r);
            if (revisions) {
                auto read = guarded("APPEND", name, threw, [&]() -> expected<uint64_t, io::error> { return be.revision(user, name); });
                if (!read) {
                    refuse(read.error());   // this one in too: taken out with the others
                    return;
                }
                last = *read;
            }
        }
        // the UIDVALIDITY the backend says every message went into (0:
        // none given). Messages of several: the mailbox deleted, renamed
        // or made again by another program between two appends, as
        // the server's own change between them stops the APPEND (above):
        // those the mailbox the name has now got are taken out of it
        // again, the others stay where they went (gone with their
        // mailbox, or renamed with it), NO [UNAVAILABLE] (RFC 3502: not
        // all appended; RFC 4315: no APPENDUID, no one UIDVALIDITY names
        // them). OK would tell the client every message is in, and those
        // taken out would be nowhere
        bool mixed = false;
        const uint32_t written = written_validity(stored, mixed);
        if (mixed) {
            if (!srv->write_moved(writing.ticket)) {
                vector<function<void()>> wakes;
                undo_written(name, groups(), "APPEND", wakes);
                for (auto& w : wakes) {
                    w();
                }
            } else {
                overtaken();   // the server's own DELETE, RENAME or CREATE as well
            }
            no("The mailbox was deleted, renamed or made again during APPEND", "UNAVAILABLE");
            return;
        }
        // every one in: the hub, when a session has the mailbox open, told.
        // When the name was deleted, renamed or made meanwhile (stale),
        // the messages went into the mailbox the name had when each was
        // written, which may be gone: the APPEND took effect before that
        // change (OK, as RFC 9051 orders the commands), the hub reads
        // the mailbox the name has now, and no APPENDUID is given (no
        // UIDVALIDITY names the mailbox written into)
        bool stale = false;
        tracked_ptr<Hub> h = srv->hub_for_added(user, name, stored, writing.ticket, stale);
        vector<function<void()>> wakes;
        if (h) {
            std::lock_guard<std::mutex> g(h->m);
            if (stale) {
                h->refresh(wakes, true);
            } else if (written && written != h->uid_validity) {
                // the hub's mailbox not the one written into (made again
                // under the name by another program): read again
                h->refresh(wakes, true);
                validity = written;
            } else {
                for (const auto& r : stored) {
                    h->added_written(r, wakes);
                }
                // the revisions the backend gave around each append (a
                // chain: each one's before the last one's after) tell
                // whether anything else came between; without them, the
                // revisions read before, between and after the appends
                bool spans = !stored.empty(), chain = true;
                for (size_t i = 0; i < stored.size(); ++i) {
                    spans &= stored[i].revision_before != 0 || stored[i].revision_after != 0;
                    chain &= stored[i].revision_after != 0 && (i == 0 || stored[i].revision_before == stored[i - 1].revision_after);
                }
                if (revisions && spans) {
                    if (!h->dead && chain && h->revision == stored[0].revision_before) {
                        h->revision = stored[stored.size() - 1].revision_after;
                    } else if (!h->dead) {
                        h->refresh(wakes);
                    }
                } else if (h->dead) {
                    // deleted or renamed meanwhile: nothing to settle
                } else if (revisions && (outside || h->revision != start || be.revision(user, name) != last)) {
                    h->refresh(wakes);   // a change from outside before, among or after them
                } else if (revisions) {
                    h->revision = last;   // read just above: the backend is at the last append's (a second read could take a change from outside as known)
                }
                validity = h->uid_validity;
            }
        }
        for (auto& w : wakes) {
            w();
        }
        if (!validity && !stale) {
            if (written) {
                if (!srv->write_moved(writing.ticket)) {
                    validity = written;   // the backend's word for the mailbox written into
                }
            } else if (auto v = cfg->backend.uid_validity(user, name); v && !srv->write_moved(writing.ticket)) {
                validity = *v;   // still the mailbox written into
            }
        }
        if (view && mailbox == name) {
            updates(true);
        }
        std::string code = "APPENDUID ";
        put_number(code, validity);
        code += ' ';
        code += sequence_set(vector<uint32_t>(uids.begin(), uids.end())).to_string().as_string_view();
        if (validity) {
            ok("APPEND completed", code.c_str());
        } else {
            ok("APPEND completed");
        }
    }

    bool Session::keywords_within(const vector<string>& flags) {
        if (flags.size() <= max_keywords) {
            return true;
        }
        std::unordered_set<std::string, sgcl::detail::KeyedHash, std::equal_to<>> seen;
        for (const auto& f : flags) {
            if (!f.empty() && f.as_string_view()[0] != '\\' && seen.insert(to_upper(f.as_string_view())).second && seen.size() > max_keywords) {
                return false;
            }
        }
        return true;
    }

    void Session::cmd_copy(Lexer& x, bool uid, bool move) {
        sequence_set set;
        std::string_view raw;
        if (!read_set(x, set) || !x.sp() || !x.astring(raw, scratch) || !x.at_end()) {
            bad(move ? "Invalid MOVE arguments" : "Invalid COPY arguments");
            return;
        }
        string to;
        if (!name_in(raw, to)) {
            no("Invalid mailbox name", "CANNOT");
            return;
        }
        if (move && view->read_only) {
            no("Mailbox is read-only", "READ-ONLY");
            return;
        }
        std::vector<std::pair<uint32_t, uint32_t>> msgs;
        if (!messages_of(set, uid, msgs)) {
            return;
        }
        std::vector<uint32_t> src;
        {
            std::lock_guard<std::mutex> g(view->hub->m);
            for (auto [s, u] : msgs) {
                if (view->hub->find(u)) {
                    src.push_back(u);
                }
            }
        }
        if (src.empty()) {
            updates(uid);
            ok(move ? "No messages moved" : "No messages copied");
            return;
        }
        const uint64_t before = cfg->backend.has_revision() ? cfg->backend.revision(user, to) : 0;   // the target's
        WriteGuard writing(*srv, user, to);   // a DELETE, RENAME or CREATE of the target meanwhile: see Writing
        // the source read by its name under its hub's mutex, the selected
        // mailbox checked there (a DELETE or RENAME of it marks the hub
        // first): never the messages of a mailbox made again under the
        // name, and a MOVE copies nothing it cannot then expunge
        optional<expected<vector<stored_message>, io::error>> copied;
        std::string expunged;   // a MOVE's EXPUNGE (VANISHED) lines, written after its COPYUID (RFC 6851)
        std::string move_refused;   // its NO when the backend's expunge failed (the target told of the copies first)
        bool source_gone = false;   // the source made again under its name (by another program): nothing copied, BYE
        bool copy_threw = false;    // the backend's copy thrown (reported): what it wrote into the target is not known
        {
            Hub& from_hub = *view->hub;
            vector<function<void()>> move_wakes;
            {
                std::lock_guard<std::mutex> g(from_hub.m);
                if (!selected_writable_locked(from_hub, true)) {
                    return;
                }
                copied = guarded(move ? "MOVE" : "COPY", to, copy_threw, [&]() -> expected<vector<stored_message>, io::error> {
                    HubChange guard;
                    // the UIDs are of the mailbox the hub read: one made
                    // again under the name since gives none of its own
                    return cfg->backend.copy(user, mailbox, vector<uint32_t>(src.begin(), src.end()), to, from_hub.uid_validity);
                });
                if (!*copied && (*copied).error().code() == make_error_code(errc::validity_changed)) {
                    from_hub.refresh(move_wakes, true);   // its UIDVALIDITY not the backend's: the hub killed, the view dead
                    out += "* BYE [NONEXISTENT] The selected mailbox was deleted\r\n";
                    ended = true;
                    source_gone = true;
                } else if (move && *copied && !written_mixed(**copied)) {
                    // expunged under the same mutex: no DELETE or RENAME
                    // of the source between the copy and this (a MOVE
                    // into the selected mailbox reads it again in its
                    // settle here: the copy moved its revision)
                    const size_t mark = out.size();
                    const bool done = expunge_uids_locked(from_hub, src, true, true, move_wakes);
                    (done ? expunged : move_refused).assign(out.data() + mark, out.size() - mark);
                    out.resize(mark);
                }
            }
            for (auto& w : move_wakes) {
                w();
            }
        }
        if (source_gone) {
            return;   // nothing copied, nothing taken (a MOVE's expunge not made)
        }
        auto& r = *copied;
        if (!r && copy_threw) {
            // the target's hub reads its mailbox again; a MOVE took
            // nothing from its source (its expunge runs on a copy only)
            vector<function<void()>> wakes;
            srv->reopen(user, to);   // an open in progress reads again too
            if (tracked_ptr<Hub> h = srv->find_hub(user, to)) {
                std::lock_guard<std::mutex> g(h->m);
                reread_thrown(*h, wakes);
            }
            for (auto& w : wakes) {
                w();
            }
            no("Internal error", "SERVERBUG");
            return;
        }
        if (!r) {
            if (r.error().code() == make_error_code(errc::nonexistent)) {
                no("No such mailbox", "TRYCREATE");
            } else {
                no_of(r.error(), move ? "MOVE failed" : "COPY failed");
            }
            return;
        }
        uint32_t validity = 0;
        // the UIDVALIDITY the backend says the copies went into (0: none
        // given). Several (a copy made of appends, the value's without
        // a copy of the backend's own, the target made again among them
        // by another program): as a MULTIAPPEND's, the copies the
        // target the name has now got taken out again, NO
        // [UNAVAILABLE]; a MOVE took nothing from its source (below)
        bool mixed = false;
        const uint32_t written = written_validity(*r, mixed);
        if (mixed) {
            vector<function<void()>> undo_wakes;
            if (!srv->write_moved(writing.ticket) || cfg->backend.has_expunge_check()) {
                undo_written(to, written_groups(*r, 0), move ? "MOVE" : "COPY", undo_wakes);
            } else if (tracked_ptr<Hub> h = srv->find_hub(user, to)) {
                // the server's own DELETE, RENAME or CREATE as well, a
                // backend that checks no UIDVALIDITY: nothing by the name
                std::lock_guard<std::mutex> g(h->m);
                h->refresh(undo_wakes, true);
            }
            for (auto& w : undo_wakes) {
                w();
            }
            no(move ? "The target was deleted, renamed or made again during MOVE" : "The target was deleted, renamed or made again during COPY", "UNAVAILABLE");
            return;
        }
        // the target deleted, renamed or made meanwhile (stale): as in
        // APPEND, its hub reads it again and no COPYUID is given
        bool stale = false;
        tracked_ptr<Hub> dst = to == mailbox ? view->hub : srv->hub_for_added(user, to, *r, writing.ticket, stale);
        vector<function<void()>> wakes;
        bool by_word = !dst;   // the COPYUID from the backend's word (below), no hub's
        if (dst && stale) {
            std::lock_guard<std::mutex> g(dst->m);
            dst->refresh(wakes, true);
        } else if (dst && written && written != dst->uid_validity) {
            // the hub's mailbox not the one written into (made again
            // under the name by another program): read again
            std::lock_guard<std::mutex> g(dst->m);
            dst->refresh(wakes, true);
            by_word = true;
        } else if (dst) {
            std::lock_guard<std::mutex> g(dst->m);
            for (const auto& s : *r) {
                dst->added_written(s, wakes);
            }
            if (!r->empty()) {   // nothing copied: nothing to take in (a move of the revision is another's: the poll reads it)
                dst->settle_change((*r)[0].revision_before, (*r)[0].revision_after, before, wakes);
            }
            if (!dst->dead && !dst->changing) {
                validity = dst->uid_validity;   // not of a hub deleted or renamed meanwhile, or being so
            }
        }
        if (by_word && !stale) {
            if (written) {
                if (!srv->write_moved(writing.ticket)) {
                    validity = written;   // the backend's word for the mailbox written into
                }
            } else if (auto v = cfg->backend.uid_validity(user, to); v && !srv->write_moved(writing.ticket)) {
                validity = *v;   // still the mailbox written into
            }
        }
        for (auto& w : wakes) {
            w();
        }
        std::vector<uint32_t> from_uids, to_uids;
        for (size_t i = 0; i < r->size() && i < src.size(); ++i) {
            from_uids.push_back(src[i]);
            to_uids.push_back((*r)[i].uid);
        }
        std::string code;
        // the pairs only when every UID asked for was copied (a backend
        // passes over one gone meanwhile: the pairs would shift)
        if (validity && !from_uids.empty() && r->size() == src.size()) {
            code = "COPYUID ";
            put_number(code, validity);
            code += ' ';
            // in pairs, in order (RFC 4315): written number by number
            // when they do not run alike
            code += _pairs(from_uids);
            code += ' ';
            code += _pairs(to_uids);
        }
        if (move) {
            if (!code.empty() && !ended) {   // not when the source turned out made again (BYE): those UIDs were not its
                out += "* OK [" + code + "] Moved\r\n";
            }
            if (!move_refused.empty()) {
                out += move_refused;   // copied, not expunged: the backend's failure
                return;
            }
            out += expunged;
            updates(true);
            ok("MOVE completed");
            return;
        }
        updates(uid);
        if (code.empty()) {
            ok("COPY completed");
        } else {
            ok("COPY completed", code.c_str());
        }
    }

    uint32_t Session::written_validity(const vector<stored_message>& written, bool& mixed) noexcept {
        uint32_t v = 0;
        mixed = false;
        for (const auto& s : written) {
            if (s.uid_validity) {
                mixed |= v && v != s.uid_validity;
                v = s.uid_validity;
            }
        }
        return v;
    }

    auto Session::written_groups(const vector<stored_message>& written, uint32_t fallback) -> std::vector<pair<uint32_t, std::vector<uint32_t>>> {
        std::vector<pair<uint32_t, std::vector<uint32_t>>> out;
        for (const auto& s : written) {
            const uint32_t v = s.uid_validity ? s.uid_validity : fallback;
            auto it = std::find_if(out.begin(), out.end(), [&](const auto& e) { return e.first == v; });
            if (it == out.end()) {
                out.emplace_back(v, std::vector<uint32_t>{s.uid});
            } else {
                it->second.push_back(s.uid);
            }
        }
        return out;
    }

    void Session::undo_written(const string& name, const std::vector<pair<uint32_t, std::vector<uint32_t>>>& groups, const char* command,
                      vector<function<void()>>& wakes) {
        const imap::backend& be = cfg->backend;
        const bool checks = be.has_expunge_check();
        uint32_t current = 0;
        bool unread = false;
        bool threw = false;   // a call of the backend's here thrown (reported): the hub reads again below as it does anyway
        if (!checks) {
            if (auto v = guarded(command, name, threw, [&] { return be.uid_validity(user, name); })) {
                current = *v;
            } else {
                unread = true;
                cfg->report(string(command) + ": the UIDVALIDITY of " + name + " not read, nothing taken out of it: " + v.error().message());
            }
        }
        bool left = false;
        for (const auto& group : groups) {
            if (!group.first || (!checks && group.first != current)) {
                left = true;
                continue;
            }
            auto u = guarded(command, name, threw, [&]() -> expected<change_result, io::error> {
                HubChange guard;
                return be.expunge(user, name, vector<uint32_t>(group.second.begin(), group.second.end()), group.first);
            });
            if (!u && u.error().code() != make_error_code(errc::validity_changed) && u.error().code() != make_error_code(errc::nonexistent)) {
                cfg->report(string(command) + ": the messages written into " + name + " during it, made again meanwhile, were not taken out: " + u.error().message());
            } else if (!u) {
                left = true;
            }
        }
        if (left && !unread) {
            cfg->report(string(command) + ": " + name + " was made again during it; the messages written into the mailbox it had before stay there");
        }
        srv->reopen(user, name);
        if (tracked_ptr<Hub> h = srv->find_hub(user, name)) {
            std::lock_guard<std::mutex> g(h->m);
            reread_thrown(*h, wakes);
        }
    }

    auto Session::_pairs(const std::vector<uint32_t>& v) -> std::string {
        std::string out;
        size_t i = 0;
        while (i < v.size()) {
            size_t j = i;
            while (j + 1 < v.size() && v[j + 1] == v[j] + 1) {
                ++j;
            }
            if (!out.empty()) {
                out += ',';
            }
            put_number(out, v[i]);
            if (j > i) {
                out += ':';
                put_number(out, v[j]);
            }
            i = j + 1;
        }
        return out;
    }

    async::task<void> serve_connection(tracked_ptr<ServerImpl> s, tracked_ptr<ServerSettings> cfg, net::connection c, bool tls) noexcept {
        tracked_ptr entry = make_tracked<ConnEntry>();
        entry->c = c;
        if (auto hook = server_link_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
            hook();
        }
        bool closing = false;
        uint64_t conn_id = 0;
        {
            // in the list unless close() or shutdown() has begun: they store
            // shutting_down before they take this lock to collect the list
            // (snapshot), so a connection is either in their collection or
            // refused here; one entered past it was greeted by a closed server
            std::lock_guard<std::mutex> g(s->lock);
            if (s->shutting_down.load()) {
                closing = true;
            } else {
                conn_id = ++s->next_id;
                s->connections.emplace(conn_id, entry);
            }
        }
        if (closing) {
            (void)co_await c.async_close();   // closed with no greeting
            s->running.done();
            co_return;
        }
        // past the limit, or past the share of the peer's address
        // (max_connections_per_address, DESIGN 1044; checked second): BYE
        // and the end, before a session is made. A connection without an IP
        // address (a Unix socket's) counts in no address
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
            (void)co_await write_all(c, std::string_view("* BYE [UNAVAILABLE] Too many connections\r\n"));
            (void)co_await c.async_close();
            {
                std::lock_guard<std::mutex> g(s->lock);
                s->connections.erase(conn_id);
            }
            s->active.fetch_sub(1);
            s->running.done();
            co_return;
        }
        tracked_ptr session = make_tracked<Session>(s, cfg, c, tls);
        session->me = session;
        session->entry = entry;
        session->conn_id = conn_id;
        // a session that ends on an exception (a defect) still answers BYE,
        // closes its connection and releases its slot, hub and view: the
        // client sees the end, not a hang
        bool failed = false;
        string why;
        try {
            co_await Session::run(session);
        } catch (const std::exception& e) {
            failed = true;
            why = string::concat("a session ended on an exception: ", e.what());
        } catch (...) {
            failed = true;
            why = string("a session ended on an exception");
        }
        if (failed) {
            cfg->report(why);
            session->out = "* BYE [SERVERBUG] Internal server error\r\n";   // what was pending may be half a response
            (void)co_await session->flush();
        }
        session->leave();
        {
            // what the session read and made: zeroed and given back now,
            // on every way out (an exception too, which skipped run's
            // wipe), not left to the sweep (DESIGN 1388)
            auto g = co_await session->out_lock.scoped_lock();
            session->let_go();
        }
        (void)co_await session->conn.async_close();
        if (peer.is_valid()) {
            s->leave_address(peer);   // the place of its address given back
        }
        {
            std::lock_guard<std::mutex> g(s->lock);
            s->connections.erase(session->conn_id);
        }
        session->me = tracked_ptr<Session>();
        s->active.fetch_sub(1);
        s->running.done();
    }
}
