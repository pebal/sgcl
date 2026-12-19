//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// src/net/imap/detail/server_state.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/wait_group.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/function.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/map.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/imap/backend.h>
#include <sgcl/net/imap/types.h>
#include <src/net/imap/detail/server_state.h>
#include <sgcl/net/imap/server.h>
#include <sgcl/net/ip.h>
#include <src/net/detail/place_table.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <vector>

namespace sgcl::inline v1::net::imap::detail {
    // Called by server::close() after it has collected the connections,
    // and by a connection's task just before it enters the list, when set:
    // a test's way to hold a connection accepted before close() until
    // close() has collected the list
    SGCL_API extern constinit std::atomic<void (*)()> server_close_test_hook;
    SGCL_API extern constinit std::atomic<void (*)()> server_link_test_hook;
    // Called by a session right before its look at shutting_down (after
    // its flush, before it waits for the next command), and by
    // server::close() once it has stored its flags, before it closes
    // anything, when set: a test's way to hold a session at its look until
    // close() has begun (DESIGN 1665)
    SGCL_API extern constinit std::atomic<void (*)()> server_look_test_hook;
    SGCL_API extern constinit std::atomic<void (*)()> server_closing_test_hook;

    struct ServerImpl {
        std::mutex lock;
        vector<net::listener> listeners;
        map<string, tracked_ptr<Hub>> hubs;   // by key(user, mailbox)
        map<uint64_t, tracked_ptr<ConnEntry>> connections;
        uint64_t next_id = 0;
        async::wait_group running;
        std::atomic<bool> shutting_down{false};
        std::atomic<bool> closed{false};
        std::atomic<size_t> active{0};
        // The places of each peer address (max_connections_per_address,
        // DESIGN 1044), under lock: a row per address with a connection
        // entered and counted, dropped with its last connection; at most
        // the connections entered (max_connections rows: a refused
        // connection takes no row), nothing of a peer that left
        net::detail::PlaceTable<ip_address> addresses;   // plain: a row lives while its address holds a connection, freed with the last, never left to the sweep (PlaceTable)
        bool watching = false;
        map<string, tracked_ptr<Opening>> openings;   // by key(user, mailbox): the opens in progress, under the lock
        map<string, tracked_ptr<Writing>> writings;   // by key(user, mailbox): the writes in progress, under the lock
        vector<IdentityChange> changing;              // the DELETEs, RENAMEs and CREATEs in progress, under the lock
        uint64_t next_change = 0;

        // The key of a user's mailbox: each part with its length before it
        // (compose_key), so that no user's name and mailbox's name read as
        // another pair's ("bob\nfoo" and "INBOX", "bob" and "foo\nINBOX")
        static string key(string_view user, string_view name) {
            return string(sgcl::detail::compose_key({user, name}));
        }

        // The hub under the key when it is there and alive, else null
        // (under the lock)
        tracked_ptr<Hub> live_hub_locked(const string& k) {
            auto it = hubs.find(k);
            return it != hubs.end() && !it->second->dead ? it->second : tracked_ptr<Hub>();
        }

        // An open of the key begun (under the lock): its record, shared
        // with the other opens of the key in progress
        tracked_ptr<Opening> opening_begin(const string& k, const string& user, const string& name) {
            auto it = openings.find(k);
            if (it != openings.end()) {
                ++it->second->readers;
                return it->second;
            }
            tracked_ptr o = make_tracked<Opening>();
            o->user = user;
            o->name = name;
            o->readers = 1;
            openings[k] = o;
            return o;
        }

        // An open of the key ended (under the lock)
        void opening_end(const string& k, const tracked_ptr<Opening>& o) noexcept {
            if (--o->readers == 0) {
                auto it = openings.find(k);
                if (it != openings.end() && it->second == o) {
                    openings.erase(it);
                }
            }
        }

        // A user's mailbox, and those under it when `under`, deleted,
        // renamed or made (under the lock): the opens in progress made
        // stale, the writes in progress given a new generation
        void identity_changed(const string& user, const string& name, bool under) noexcept {
            auto hit = [&](const string& u, const string& n) {
                return u == user && (n == name || (under && is_under(n.as_string_view(), name.as_string_view())));
            };
            for (auto& [k, o] : openings) {
                if (hit(o->user, o->name)) {
                    ++o->stale;
                }
            }
            for (auto& [k, w] : writings) {
                if (hit(w->user, w->name)) {
                    ++w->generation;
                }
            }
        }

        // Whether a DELETE, RENAME or CREATE in progress reaches a user's
        // mailbox (under the lock)
        // (one that can take effect only on a name that does not exist is
        // not counted: an open or a write that found the mailbox makes it
        // fail, and one that does take effect moves the generations)
        bool changing_reaches(const string& user, const string& name) const noexcept {
            for (const auto& c : changing) {
                if (!c.weak && c.user == user && (c.name == name || (c.under && is_under(name.as_string_view(), c.name.as_string_view())))) {
                    return true;
                }
            }
            return false;
        }

        // A DELETE, RENAME or CREATE begun (takes the lock): its id, and
        // the hubs it reaches into `reached` (no hub of them is put in
        // while it is in progress: hub_of sees it)
        uint64_t change_begin(const string& user, const string& name, bool under, vector<tracked_ptr<Hub>>& reached, bool weak = false) {
            IdentityChange c;
            c.user = user;
            c.name = name;
            c.under = under;
            c.weak = weak;
            std::lock_guard<std::mutex> g(lock);
            c.id = ++next_change;
            changing.push_back(c);
            for (const auto& [k, h] : hubs) {
                if (h->user == user && (h->name == name || (under && is_under(h->name.as_string_view(), name.as_string_view())))) {
                    reached.push_back(h);
                }
            }
            return c.id;
        }

        // It ended (takes the lock): no longer in progress; when it took
        // effect, the writes and opens it reaches overtaken
        void change_end(uint64_t id, bool took_effect) noexcept {
            std::lock_guard<std::mutex> g(lock);
            for (size_t i = 0; i < changing.size(); ++i) {
                if (changing[i].id == id) {
                    if (took_effect) {
                        identity_changed(changing[i].user, changing[i].name, changing[i].under);
                    }
                    changing[i] = changing.back();
                    changing.pop_back();
                    break;
                }
            }
        }

        // Whether a write's mailbox may be another than the name's now: its
        // generation moved, or a change that reaches it is in progress
        // (under the lock)
        bool write_moved_locked(const WriteTicket& t) const noexcept {
            return t.w->generation != t.generation || changing_reaches(t.w->user, t.w->name);
        }

        // The same, taking the lock
        bool write_moved(const WriteTicket& t) noexcept {
            std::lock_guard<std::mutex> g(lock);
            return write_moved_locked(t);
        }

        // Whether a change of the name took effect since the write began
        // (one in progress not counted: it may fail), taking the lock
        bool write_generation_moved(const WriteTicket& t) noexcept {
            std::lock_guard<std::mutex> g(lock);
            return t.w->generation != t.generation;
        }

        // A write to a user's mailbox begun (takes the lock)
        WriteTicket write_begin(const string& user, const string& name) {
            WriteTicket t;
            t.key = key(user, name);
            std::lock_guard<std::mutex> g(lock);
            auto it = writings.find(t.key);
            if (it != writings.end()) {
                t.w = it->second;
            } else {
                t.w = make_tracked<Writing>();
                t.w->user = user;
                t.w->name = name;
                writings[t.key] = t.w;
            }
            ++t.w->writers;
            t.generation = t.w->generation;
            return t;
        }

        // A write ended (takes the lock)
        void write_end(const WriteTicket& t) noexcept {
            std::lock_guard<std::mutex> g(lock);
            if (--t.w->writers == 0) {
                auto it = writings.find(t.key);
                if (it != writings.end() && it->second == t.w) {
                    writings.erase(it);
                }
            }
        }

        void close_listeners() {
            vector<net::listener> ls;
            {
                std::lock_guard<std::mutex> g(lock);
                ls = listeners;
            }
            for (auto& l : ls) {
                (void)l.close();
            }
        }

        // A place of the address's: false, nothing taken, when it holds cap
        // places already (a cap of zero: no limit)
        bool enter_address(const ip_address& a, size_t cap) {
            std::lock_guard<std::mutex> g(lock);
            return addresses.enter(a, cap);
        }

        void leave_address(const ip_address& a) noexcept {
            std::lock_guard<std::mutex> g(lock);
            addresses.leave(a);
        }

        vector<tracked_ptr<ConnEntry>> snapshot() {
            std::lock_guard<std::mutex> g(lock);
            vector<tracked_ptr<ConnEntry>> out;
            for (const auto& [id, c] : connections) {
                out.push_back(c);
            }
            return out;
        }

        // The hub of an open mailbox, nullptr when no session has it open
        tracked_ptr<Hub> find_hub(string_view user, string_view name) {
            const string k = key(user, name);
            std::lock_guard<std::mutex> g(lock);
            auto it = hubs.find(k);
            return it == hubs.end() ? tracked_ptr<Hub>() : it->second;
        }

        // Whether a write's mailbox may be another than the name's now
        // (its generation moved: deleted, renamed or made meanwhile); then
        // an open of it in progress reads again (under the lock)
        bool write_stale(const WriteTicket& t) noexcept {
            if (!write_moved_locked(t)) {
                return false;
            }
            auto o = openings.find(t.key);
            if (o != openings.end()) {
                ++o->second->stale;
            }
            return true;
        }

        // An open of a user's mailbox in progress made to read it again
        // (what it read may hold messages taken out since), taking the lock
        void reopen(const string& user, const string& name) {
            const string k = key(user, name);
            std::lock_guard<std::mutex> g(lock);
            auto o = openings.find(k);
            if (o != openings.end()) {
                ++o->second->stale;
            }
        }

        // Messages appended to a mailbox through the backend by the write
        // `t`: its live hub to be told (the caller tells it), else null and
        // the messages kept for an open of it in progress. `stale`: the
        // write's generation moved, nothing kept, and a hub returned is to
        // read the mailbox again instead (refresh with force)
        tracked_ptr<Hub> hub_for_added(const string& user, const string& name, const vector<stored_message>& added, const WriteTicket& t, bool& stale) {
            const string k = key(user, name);
            std::lock_guard<std::mutex> g(lock);
            stale = write_stale(t);
            if (tracked_ptr<Hub> h = live_hub_locked(k)) {
                return h;
            }
            if (stale) {
                return tracked_ptr<Hub>();
            }
            auto it = openings.find(k);
            if (it != openings.end()) {
                for (const auto& s : added) {
                    it->second->added.push_back(s);
                }
            }
            return tracked_ptr<Hub>();
        }

        // Messages taken out of a mailbox through the backend (a
        // MULTIAPPEND undone): as hub_for_added
        tracked_ptr<Hub> hub_for_removed(const string& user, const string& name, const std::vector<uint32_t>& uids, const WriteTicket& t, bool& stale) {
            const string k = key(user, name);
            std::lock_guard<std::mutex> g(lock);
            stale = write_stale(t);
            if (tracked_ptr<Hub> h = live_hub_locked(k)) {
                return h;
            }
            if (stale) {
                return tracked_ptr<Hub>();
            }
            auto it = openings.find(k);
            if (it != openings.end()) {
                it->second->removed.insert(it->second->removed.end(), uids.begin(), uids.end());
            }
            return tracked_ptr<Hub>();
        }

        // A mailbox changed through the backend from outside the server's
        // sessions: its hub, if there is one, reads it again (an open in
        // progress took the revision before its read: its first refresh
        // takes the change in)
        void changed_outside(string_view user, string_view name) {
            tracked_ptr<Hub> h = find_hub(user, name);
            if (!h) {
                return;
            }
            vector<function<void()>> wakes;
            {
                std::lock_guard<std::mutex> g(h->m);
                h->refresh(wakes);
            }
            for (auto& w : wakes) {
                w();
            }
        }

        // Every hub of the user under a name (a delete or a rename):
        // dropped and their views told
        void drop_hubs(const string& user, const string& name) {
            vector<tracked_ptr<Hub>> gone;
            {
                std::lock_guard<std::mutex> g(lock);
                identity_changed(user, name, true);
                vector<string> keys;
                for (const auto& [k, h] : hubs) {
                    if (h->user == user && (h->name == name || is_under(h->name.as_string_view(), name.as_string_view()))) {
                        keys.push_back(k);
                        gone.push_back(h);
                    }
                }
                for (const auto& k : keys) {
                    hubs.erase(k);
                }
            }
            for (auto& h : gone) {
                vector<function<void()>> wakes;
                {
                    std::lock_guard<std::mutex> g(h->m);
                    h->killed(wakes);
                }
                for (auto& w : wakes) {
                    w();
                }
            }
        }
    };

    // A server's shared state, for the library and its tests (a friend of
    // imap::server)
    struct ServerAccess {
        static const tracked_ptr<ServerImpl>& impl(const imap::server& s) noexcept {
            return s._impl;
        }
    };
}
