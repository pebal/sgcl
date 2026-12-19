//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/net/imap/error.h>
#include <sgcl/time/datetime.h>
#include <src/net/imap/detail/search.h>
#include <src/net/imap/detail/syntax.h>
#include <sgcl/net/imap/backend.h>
#include <sgcl/net/imap/types.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/sasl.h>
#include <sgcl/net/tls.h>
#include <sgcl/core/function.h>
#include <sgcl/core/set.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <src/core/detail/counted_memory.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// What a server keeps between its sessions: the settings a serve() took,
// the connections, and a hub per mailbox open in any session. A hub holds
// the mailbox's messages as the backend gave them (UID, flags, mod-
// sequence, date, size) while a session has it selected, makes every
// change through the backend and then into itself, and hands each other
// session that has the mailbox selected what changed (new UIDs, UIDs
// expunged, UIDs whose flags changed), which that session announces at
// its next chance (RFC 9051 §7: EXISTS, EXPUNGE, FETCH) — at once while it
// idles. A session's view is its own numbering of the messages: the
// sequence numbers move only when that session is told of an expunge.
namespace sgcl::inline v1::net::imap::detail {
    struct ServerSettings {
        // The server's backend, given here: a default one would make a
        // store of its own only to be replaced
        explicit ServerSettings(const imap::backend& b) noexcept
        : backend(b) {
        }

        imap::backend backend;
        function<bool(const string&, string_view)> check_password;
        function<bool(const string&, string_view)> check_token;
        function<optional<sasl::scram_credentials>(const string&, sasl::scram_hash)> scram_credentials;
        optional<net::tls::config> tls;           // STARTTLS offered
        duration idle_timeout;
        duration login_timeout;
        duration poll_interval;
        size_t max_literal = 0;
        size_t max_command = 0;
        size_t max_connections = 0;
        size_t max_connections_per_address = 0;   // zero: none
        int max_auth_failures = 3;
        bool compress = true;
        vector<pair<string, string>> id;
        string greeting;
        function<void(const string&)> on_error;

        void report(const string& what) const {
            if (on_error) {
                // a hook of the log that throws never skips a session's
                // cleanup (DESIGN 1144, as http's and dns's report)
                try {
                    on_error(what);
                } catch (...) {
                }
            } else {
                std::cerr << "imap: " << what.as_string_view() << '\n';
            }
        }
    };

    // Set while a session changes a mailbox through the backend: the
    // backend's watchers fire on the same thread inside the call, and the
    // server's skips the change it makes itself (the hub takes it in
    // after the call, under the lock the watcher would wait for)
    SGCL_API extern thread_local constinit bool hub_change;

    struct HubChange {
        HubChange() noexcept {
            hub_change = true;
        }

        ~HubChange() {
            hub_change = false;
        }

        HubChange(const HubChange&) = delete;
        HubChange& operator=(const HubChange&) = delete;
    };

    // What a hub keeps of a message once it was read: a managed object,
    // shared by the hub's message and the sessions' snapshots of it (a SORT
    // keeps the caches of the messages it sorts, an EXPUNGE meanwhile
    // notwithstanding); its own lock. Plain data: it reaches nothing
    struct MsgCache {
        std::mutex m;
        bool parsed[2] = {false, false};     // [utf8]
        // a message's rendered envelope, body and body structure, made once
        // and kept with the message while its mailbox is open: managed, as
        // the cache is (review D7: plain, they grew with the mailbox's
        // messages uncounted by the collector's trigger)
        string envelope[2];
        string body[2];                      // BODY: the non-extensible structure
        string structure[2];                 // BODYSTRUCTURE
        // plain: a message's sort keys, made once and kept with the message while its mailbox is open: the base subject, four addresses and the message id, each at most its header field, and at most 1001 reference ids (message_ids' cap); SortInfo 216 B and the strings past their inline room (DESIGN 886, review D7)
        std::unique_ptr<SortInfo> sort;
    };

    struct Msg {
        uint32_t uid = 0;
        uint8_t flags = 0;
        std::vector<std::string> keywords;
        uint64_t modseq = 1;
        DateTime date;
        uint64_t size = 0;
        tracked_ptr<MsgCache> cache;
    };

    inline DateTime date_of(const time::datetime& t) noexcept {
        return DateTime{t.unix_seconds(), int(t.offset().seconds() / 60)};
    }

    inline Msg msg_of(const stored_message& s) {
        Msg m;
        m.uid = s.uid;
        for (const auto& f : s.flags) {
            const uint8_t b = system_flag(f.as_string_view());
            if (b) {
                m.flags |= b;
            } else if (!f.empty() && f.as_string_view()[0] != '\\') {
                m.keywords.emplace_back(f.as_string_view());
            }
        }
        m.modseq = s.modseq;
        m.date = date_of(s.internal_date);
        m.size = s.size;
        m.cache = make_tracked<MsgCache>();
        return m;
    }

    inline vector<string> flags_of(uint8_t sys, const std::vector<std::string>& keywords) {
        vector<string> out;
        for (uint8_t b : {FlagSeen, FlagAnswered, FlagFlagged, FlagDeleted, FlagDraft}) {
            if (sys & b) {
                out.push_back(string(system_flag_name(b)));
            }
        }
        for (const auto& k : keywords) {
            out.push_back(string(k));
        }
        return out;
    }

    class Hub;

    // A session's selection of a mailbox
    struct View {
        tracked_ptr<Hub> hub;
        // plain: counted (DESIGN 1402): the session's numbering and its lists of what waits to be announced, 4 B a UID,
        // growing with the selected mailbox (managed for the count before, DESIGN 886 D7; plain and uncounted before that);
        // the waiting lists trimmed by trim() past 2 x (the mailbox + the numbering) + 64 UIDs (their room up to about twice
        // that), all given back when the session leaves the mailbox (Session::unselect, under the hub's lock: CLOSE, UNSELECT,
        // SELECT, its own RENAME or DELETE, the session's end); ImapDroppedPlain.LeavingAMailboxGivesItsListsBack,
        // ImapDroppedPlain.ASelectedMailboxsListsLeaveNoPlainMemory, ImapDroppedPlain.ALiveSessionsBuffersAreCounted
        sgcl::detail::CountedVector<uint32_t> uids;           // the session's numbering: uids[seq - 1]
        sgcl::detail::CountedVector<uint32_t> recent;         // the UIDs recent in this session, ascending
        sgcl::detail::CountedVector<uint32_t> new_uids;       // waiting to be announced
        sgcl::detail::CountedVector<uint32_t> gone_uids;
        sgcl::detail::CountedVector<uint32_t> changed_uids;
        bool keywords_changed = false;
        bool read_only = false;
        bool dead = false;                   // the mailbox deleted or renamed under it
        function<void()> wake;               // set while the session idles

        // The sequence number of a UID in this view, 0 for none
        uint32_t seq_of(uint32_t uid) const noexcept {
            auto it = std::lower_bound(uids.begin(), uids.end(), uid);
            return it != uids.end() && *it == uid ? uint32_t(it - uids.begin() + 1) : 0;
        }

        bool has_pending() const noexcept {
            return !new_uids.empty() || !gone_uids.empty() || !changed_uids.empty() || keywords_changed || dead;
        }
    };

    class Hub {
    public:
        // The server's backend, given at the hub's making: a default one
        // would make a store of its own per hub only to be replaced
        explicit Hub(const imap::backend& b) noexcept
        : backend(b) {
        }

        std::mutex m;
        string user;
        string name;
        uint32_t uid_validity = 1;
        uint32_t uid_next = 1;
        uint64_t highest_modseq = 1;
        uint64_t revision = 0;
        bool dead = false;
        uint32_t holders = 0;                // sessions given the hub by hub_of, their view in or not yet (under the server's lock): dropped at 0
        uint32_t changing = 0;               // DELETEs and RENAMEs of it in progress: no write by its name meanwhile
        uint32_t recent_from = 1;            // the UIDs from here are recent for the next session that selects read-write
        vector<Msg> msgs;                    // ascending UIDs (a message holds its cache by a tracked word)
        // The mailbox's keywords in use, each message's at most max_keywords
        // (128) but the mailbox's growing with its messages: managed, as the
        // hub is (review D7: plain, uncounted by the collector's trigger)
        vector<string> keywords;             // every keyword in use, for FLAGS
        set<string> keyword_index;           // the keywords in lower case: a keyed hash of strings, looked up by a view
        vector<tracked_ptr<View>> views;

        Msg* find(uint32_t uid) noexcept {
            auto it = std::lower_bound(msgs.begin(), msgs.end(), uid, [](const Msg& a, uint32_t u) { return a.uid < u; });
            return it != msgs.end() && it->uid == uid ? &*it : nullptr;
        }

        void load(const mailbox_contents& c) {
            uid_validity = c.uid_validity;
            uid_next = c.uid_next;
            highest_modseq = c.highest_modseq;
            msgs.clear();
            msgs.reserve(c.messages.size());
            for (const auto& s : c.messages) {
                msgs.push_back(msg_of(s));
                if (s.uid >= uid_next) {
                    uid_next = s.uid + 1;
                }
                if (s.modseq > highest_modseq) {
                    highest_modseq = s.modseq;
                }
            }
            std::sort(msgs.begin(), msgs.end(), [](const Msg& a, const Msg& b) { return a.uid < b.uid; });
            recent_from = uid_next;
            collect_keywords();
        }

        // The keywords of a message taken into those in use; whether new
        // ones came. A change looks at the messages it changed, not at the
        // whole mailbox (a STORE on one message of 100 000 read them all,
        // each keyword against each known one)
        bool note_keywords(const Msg& msg) {
            bool added = false;
            for (const auto& k : msg.keywords) {
                // looked up by the lowered text, a managed string made only
                // for a keyword not in use yet (re-review R2)
                std::string low = to_lower(k);
                if (!keyword_index.contains(std::string_view(low))) {
                    keyword_index.insert(string(low));
                    keywords.push_back(string(k));
                    added = true;
                }
            }
            return added;
        }

        // Every message's keywords taken in (the mailbox read whole)
        bool collect_keywords() {
            bool added = false;
            for (const auto& msg : msgs) {
                added |= note_keywords(msg);
            }
            return added;
        }

        // A view's lists of what waits to be announced kept to what it can
        // still announce, once a list has grown past twice the mailbox: a
        // session selected and silent while another changes the same
        // messages over and over would otherwise keep a UID per change
        // (100 000 a STORE 1:*). Kept: the UIDs new and still here, gone
        // and still in the view's numbering, changed and still here, each
        // once; what updates() would pass over is what goes.
        void trim(View& v) {
            const size_t bound = 2 * (msgs.size() + v.uids.size()) + 64;
            auto keep_once = [](sgcl::detail::CountedVector<uint32_t>& list, auto&& keep) {
                std::sort(list.begin(), list.end());
                list.erase(std::unique(list.begin(), list.end()), list.end());
                list.erase(std::remove_if(list.begin(), list.end(), [&](uint32_t u) { return !keep(u); }), list.end());
            };
            if (v.new_uids.size() > bound) {
                keep_once(v.new_uids, [&](uint32_t u) { return find(u) != nullptr; });
            }
            if (v.changed_uids.size() > bound) {
                keep_once(v.changed_uids, [&](uint32_t u) { return find(u) != nullptr; });
            }
            if (v.gone_uids.size() > bound) {
                keep_once(v.gone_uids, [&](uint32_t u) { return v.seq_of(u) != 0; });
            }
        }

        // A message a write of the server's put in (an append's or a
        // copy's result): added, unless the backend says it went into a
        // mailbox of another UIDVALIDITY (made again under the name), which
        // is not this one's
        SGCL_API void added_written(const stored_message& s, vector<function<void()>>& wakes);

        // A new message, announced to every view (the actor's own too)
        void added(const stored_message& s, vector<function<void()>>& wakes) {
            if (find(s.uid)) {
                return;
            }
            Msg m = msg_of(s);
            if (s.uid >= uid_next) {
                uid_next = s.uid + 1;
            }
            if (s.modseq > highest_modseq) {
                highest_modseq = s.modseq;
            }
            const bool kw = note_keywords(m);
            const bool sorted = msgs.empty() || msgs.back().uid < s.uid;
            if (sorted) {
                msgs.push_back(std::move(m));
            } else {
                msgs.insert(std::lower_bound(msgs.begin(), msgs.end(), s.uid, [](const Msg& a, uint32_t u) { return a.uid < u; }), std::move(m));
            }
            for (auto& v : views) {
                v->new_uids.push_back(s.uid);
                v->keywords_changed |= kw;
                trim(*v);
                if (v->wake) {
                    wakes.push_back(v->wake);
                }
            }
        }

        // UIDs gone, announced to the views but the actor's
        void removed(const std::vector<uint32_t>& uids, uint64_t modseq, const View* actor, vector<function<void()>>& wakes) {
            if (uids.empty()) {
                return;
            }
            std::vector<uint32_t> sorted = uids;
            std::sort(sorted.begin(), sorted.end());
            msgs.erase(std::remove_if(msgs.begin(), msgs.end(), [&](const Msg& m) { return std::binary_search(sorted.begin(), sorted.end(), m.uid); }),
                       msgs.end());
            if (modseq > highest_modseq) {
                highest_modseq = modseq;
            }
            for (auto& v : views) {
                if (v.get() == actor) {
                    continue;
                }
                v->gone_uids.insert(v->gone_uids.end(), sorted.begin(), sorted.end());
                trim(*v);
                if (v->wake) {
                    wakes.push_back(v->wake);
                }
            }
        }

        // Flags changed, announced to the views but the actor's
        void changed(const std::vector<uint32_t>& uids, const View* actor, vector<function<void()>>& wakes) {
            if (uids.empty()) {
                return;
            }
            bool kw = false;
            for (uint32_t u : uids) {
                if (const Msg* m = find(u)) {
                    kw |= note_keywords(*m);
                }
            }
            for (auto& v : views) {
                if (v.get() == actor) {
                    v->keywords_changed |= kw;
                    continue;
                }
                v->changed_uids.insert(v->changed_uids.end(), uids.begin(), uids.end());
                v->keywords_changed |= kw;
                trim(*v);
                if (v->wake) {
                    wakes.push_back(v->wake);
                }
            }
        }

        // The mailbox gone (deleted, renamed): every view told
        void killed(vector<function<void()>>& wakes) {
            dead = true;
            for (auto& v : views) {
                v->dead = true;
                if (v->wake) {
                    wakes.push_back(v->wake);
                }
            }
        }

        // The backend's mailbox read again when its revision moved (a
        // delivery, a change from outside the server): what differs from
        // the hub announced
        // `force`: read whether the revision moved or not, a backend
        // without revisions too (a write of the server's own whose mailbox
        // may have been deleted and made again under it)
        void refresh(vector<function<void()>>& wakes, bool force = false) {
            const imap::backend& b = backend;
            const bool revisions = b.has_revision();
            if (!revisions && !force) {
                return;
            }
            const uint64_t r = revisions ? b.revision(user, name) : 0;
            if (r == revision && !force) {
                return;
            }
            auto c = b.open(user, name);
            if (!c) {
                // a failed read (a lock not taken) is read again at the next
                // refresh: the revision is kept
                if (c.error().code() == make_error_code(errc::nonexistent)) {
                    revision = r;
                    killed(wakes);
                }
                return;
            }
            revision = r;
            if (c->uid_validity != uid_validity) {
                killed(wakes);
                return;
            }
            // diff: gone, changed, new
            std::vector<uint32_t> gone, changed_list;
            size_t i = 0;
            std::vector<const stored_message*> fresh;
            for (const auto& s : c->messages) {
                fresh.push_back(&s);
            }
            std::sort(fresh.begin(), fresh.end(), [](const stored_message* a, const stored_message* b2) { return a->uid < b2->uid; });
            size_t j = 0;
            std::vector<const stored_message*> added_list;
            while (i < msgs.size() || j < fresh.size()) {
                if (j >= fresh.size() || (i < msgs.size() && msgs[i].uid < fresh[j]->uid)) {
                    gone.push_back(msgs[i].uid);
                    ++i;
                } else if (i >= msgs.size() || fresh[j]->uid < msgs[i].uid) {
                    added_list.push_back(fresh[j]);
                    ++j;
                } else {
                    Msg n = msg_of(*fresh[j]);
                    Msg& o = msgs[i];
                    if (n.flags != o.flags || n.keywords != o.keywords || n.modseq != o.modseq) {
                        o.flags = n.flags;
                        o.keywords = n.keywords;
                        o.modseq = n.modseq;
                        changed_list.push_back(o.uid);
                    }
                    ++i;
                    ++j;
                }
            }
            if (c->highest_modseq > highest_modseq) {
                highest_modseq = c->highest_modseq;
            }
            removed(gone, c->highest_modseq, nullptr, wakes);
            changed(changed_list, nullptr, wakes);
            for (const auto* s : added_list) {
                added(*s, wakes);
            }
            if (c->uid_next > uid_next) {
                uid_next = c->uid_next;
            }
        }

        // After a change of the server's own whose backend gave the
        // mailbox's revision just before and just after it (a
        // change_result's, a stored_message's): taken in when the hub had
        // read the mailbox at `before` (nothing else came between), else
        // the mailbox read again (after 0 included: something came during
        // it). A backend that gave none (0 and 0): settle(fallback), the
        // revision read before the call
        void settle_change(uint64_t before, uint64_t after, uint64_t fallback, vector<function<void()>>& wakes) {
            if (dead || !backend.has_revision()) {
                return;
            }
            if (before == 0 && after == 0) {
                settle(fallback, wakes);
            } else if (after != 0 && before == revision) {
                revision = after;
            } else {
                refresh(wakes);   // the backend's revision is not the hub's: read
            }
        }

        // After a change of the server's own (a store, an expunge, a
        // copy): `before` the backend's revision just before it. When the
        // hub had read everything up to then, the new revision is taken in
        // (the change is the hub's already); else a change from outside
        // came first, and the mailbox is read again instead of settled over
        void settle(uint64_t before, vector<function<void()>>& wakes) {
            if (dead || !backend.has_revision()) {
                return;
            }
            if (before == revision) {
                revision = backend.revision(user, name);
            } else {
                refresh(wakes);
            }
        }

        imap::backend backend;
    };

    // A connection as the server tracks it: waiting for a command (idle),
    // running one (active), or closed by a shutdown
    struct ConnEntry {
        enum : int { idle, active, closed };
        net::connection c;
        std::atomic<int> state{idle};
    };

    // An open of a mailbox in progress: hub_of reads the backend outside
    // the server's lock, and what the server's sessions do to the mailbox
    // meanwhile is kept here for the hub it makes: the messages appended
    // and taken out again (a hub made from a read before them takes them
    // in; both are idempotent), and the changes that make the read stale
    // (a delete, a rename, a hub of the mailbox dropped: it is read again)
    struct Opening {
        string user;
        string name;
        uint32_t readers = 0;
        uint64_t stale = 0;
        vector<stored_message> added;
        std::vector<uint32_t> removed;   // plain: the UIDs a reopening removes, a UID a message at most (DESIGN 886)
    };

    // A write of the server's sessions to a mailbox in progress (APPEND,
    // COPY's target): between its backend call and the hub told of it, a
    // DELETE, RENAME or CREATE of the name may make the mailbox it wrote
    // into another one than a hub or an open of the name holds (a message
    // written into X, X deleted and made again: the message is not in the
    // new X). The generation moves with each of them; a write whose
    // generation moved tells no hub what it wrote: the hub reads the
    // mailbox again, an open in progress reads again
    struct Writing {
        string user;
        string name;
        uint32_t writers = 0;
        uint64_t generation = 0;
    };

    // A DELETE, RENAME or CREATE of the server's own in progress, from
    // before its backend call to after the generations moved: a write or
    // an open of a name it reaches cannot tell which mailbox it had, and
    // counts as overtaken
    struct IdentityChange {
        uint64_t id = 0;
        string user;
        string name;
        bool under = false;   // the names under it too (a RENAME)
        bool weak = false;    // one that takes effect only on a name that does not exist (CREATE, RENAME's target)
    };

    // A write's record and the generation it began under (on a session's
    // stack)
    struct WriteTicket {
        string key;
        tracked_ptr<Writing> w;
        uint64_t generation = 0;
    };

    // The server's shared state
    struct ServerImpl;   // src/net/imap/detail/server_state_state.h (the library's alone)

    // A DELETE, RENAME or CREATE of the server's own for the length of a
    // scope: begun before its backend call (the hubs it reaches marked
    // under their mutexes, which a write of the selected mailbox holds
    // across its backend call: the writes by the name stop until it ends),
    // ended at the scope's end; done() when it took effect (the writes and
    // opens it reaches overtaken then, not when it failed)
    class ChangeGuard {
    public:
        // mark: the hubs it reaches marked (a DELETE, a RENAME; not a
        // CREATE, whose failure on a name that exists must not stop that
        // mailbox's writes)
        SGCL_API ChangeGuard(ServerImpl& srv, const string& user, const string& name, bool under, bool mark = true);

        SGCL_API ~ChangeGuard();

        ChangeGuard(const ChangeGuard&) = delete;
        ChangeGuard& operator=(const ChangeGuard&) = delete;

        void done() noexcept {
            _done = true;
        }

    private:
        ServerImpl& _srv;
        vector<tracked_ptr<Hub>> _marked;
        uint64_t _id = 0;
        bool _done = false;
    };

    // A write to a mailbox for the length of a scope (a session's APPEND,
    // COPY): begun at its start, ended at its end, whatever way it ends
    class WriteGuard {
    public:
        SGCL_API WriteGuard(ServerImpl& srv, const string& user, const string& name);

        SGCL_API ~WriteGuard();

        WriteGuard(const WriteGuard&) = delete;
        WriteGuard& operator=(const WriteGuard&) = delete;

    private:
        ServerImpl& _srv;

    public:
        WriteTicket ticket;
    };
}

