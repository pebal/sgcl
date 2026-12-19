// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py), a unit of src/net: G3 (an accept loop starting a task
// per connection with no admission check before the start) and G4 (a place table of addresses keyed by an address
// not passed through unmap()), package 1084, with package 1467's admission (a count's load or fetch_add compared, a
// cap of connections, sessions or channels by its name, an enter, try_enter, try_acquire or admit; a check in the started task
// before any read of the connection answers the start). Models of the library's listener, connection, address, place
// table, counter and async::go; each line with an "expect:" comment says what the lint must find on it; a line without
// one must give nothing.
#include <cstddef>

namespace sgcl::fixture::later_net {
    struct ip_address {
        int v = 0;
        ip_address unmap() const { return *this; }
        bool is_v4() const { return true; }
    };
    struct connection {
        ip_address remote_address() const { return {}; }
        int read() { return 0; }
    };
    struct listener {
        connection accept() { return {}; }
    };
    template<class Key>
    struct PlaceTable {
        bool enter(const Key& key, size_t cap) { return key.v >= 0 && cap > 0; }
    };
    struct counter {
        bool try_enter() { return true; }
        bool try_acquire() { return true; }
        bool try_send() { return true; }
    };
    struct atomic_count {
        size_t n = 0;
        size_t fetch_add(size_t k) { return (n += k) - k; }
        size_t load() const { return n; }
    };
    namespace async {
        template<class T>
        void go(T&& t) {
            (void)t;
        }
    }

    // ---- G3 ---------------------------------------------------------------------------------------------------------
    struct Server {
        size_t active = 0;
        size_t max_connections = 4;
        counter slots;
    };
    int serve_plain(connection c) {
        (void)c;
        return 0;
    }
    int serve_checked(Server& s, connection c) {
        if (++s.active > s.max_connections) return 1;   // the check, first: before any read (package 1467)
        (void)c;
        return 0;
    }
    int serve_checked_late(Server& s, connection c) {
        (void)c.read();   // a read before the check
        if (++s.active > s.max_connections) return 1;
        return 0;
    }
    int serve_elsewhere(connection c);   // its body in another unit

    void g3_unchecked(listener& l) {
        for (;;) {
            auto c = l.accept();
            async::go(serve_plain(c));   // expect: G3, W5: no admission check, decided
        }
    }
    void g3_inside(Server& s, listener& l) {
        for (;;) {
            auto c = l.accept();
            async::go(serve_checked_late(s, c));   // expect: G3, W5: a check only inside the started task, after a read
        }
    }
    void g3_first(Server& s, listener& l) {
        for (;;) {
            auto c = l.accept();
            async::go(serve_checked(s, c));   // expect: W5: the started task checks first, before any read: no G3
        }
    }
    // a count's fetch_add compared, through a local (pop3's and smtp's form): the cap's name says nothing
    struct Counted {
        atomic_count active;
        size_t limit = 4;
    };
    int serve_counted(Counted& s, connection c) {
        const size_t active = s.active.fetch_add(1) + 1;
        if (active > s.limit) return 1;
        return c.read();
    }
    void g3_fetch_add(Counted& s, listener& l) {
        for (;;) {
            auto c = l.accept();
            async::go(serve_counted(s, c));   // expect: W5: a count's fetch_add compared before any read: no G3
        }
    }
    // the gap package 1465 fixed (NTS's key exchange): the only "max" is a request's size bound, which admits nobody
    struct Request {
        size_t bytes = 0;
        size_t size() const { return bytes; }
    };
    constexpr size_t MaxRequest = 16384;
    int serve_sized(connection c) {
        Request buffer;
        while (buffer.size() < MaxRequest) {
            if (c.read() <= 0) break;
            ++buffer.bytes;
        }
        return 0;
    }
    void g3_size_bound(listener& l) {
        for (;;) {
            auto c = l.accept();
            async::go(serve_sized(c));   // expect: G3, W5: no admission check, a size bound is none
        }
    }
    // a loop's comparison with a name holding "max" that caps no connection is no check (before package 1467 it was)
    struct Queue {
        size_t queued = 0;
        size_t max_queued = 8;
    };
    void g3_queue_bound(Queue& q, listener& l) {
        for (;;) {
            auto c = l.accept();
            if (q.queued >= q.max_queued) continue;
            async::go(serve_plain(c));   // expect: G3, W5: no admission check, decided
        }
    }
    void g3_elsewhere(listener& l) {
        while (true) {
            auto c = l.accept();
            async::go(serve_elsewhere(c));   // expect: G3, W5: no admission check, undecided
        }
    }
    void g3_counted(Server& s, listener& l) {
        for (;;) {
            auto c = l.accept();
            if (s.active >= s.max_connections) continue;
            async::go(serve_plain(c));   // expect: W5: a start in a loop, which a throw leaves unfinished (DESIGN 1130)
        }
    }
    void g3_tried(Server& s, listener& l) {
        for (;;) {
            auto c = l.accept();
            if (!s.slots.try_enter()) continue;
            async::go(serve_plain(c));   // expect: W5: a start in a loop, which a throw leaves unfinished (DESIGN 1130)
        }
    }
    void g3_slot_first(Server& s, listener& l) {
        for (;;) {
            if (!s.slots.try_enter()) continue;   // a slot taken before the accept
            auto c = l.accept();
            async::go(serve_plain(c));   // expect: W5: a start in a loop, which a throw leaves unfinished (DESIGN 1130)
        }
    }
    // a semaphore's permit taken before the accept (the PROXY listener's max_pending): an admission
    void g3_permit_first(Server& s, listener& l) {
        for (;;) {
            if (!s.slots.try_acquire()) continue;
            auto c = l.accept();
            async::go(serve_plain(c));   // expect: W5: a permit taken first: no G3
        }
    }
    // another try_ form admits nobody (before package 1467 any try_ was one)
    void g3_try_other(Server& s, listener& l) {
        for (;;) {
            auto c = l.accept();
            if (!s.slots.try_send()) continue;
            async::go(serve_plain(c));   // expect: G3, W5: no admission check, decided
        }
    }

    // the limit compared in a method the started task calls, one level down (ssh's add_channel against max_channels)
    struct Channels {
        size_t live = 0;
        size_t max_channels = 4;
        bool add_channel() {
            if (live >= max_channels) return false;
            ++live;
            return true;
        }
    };
    int serve_through_channels(Channels& ch, connection c) {
        (void)c.read();   // a read before the check
        if (!ch.add_channel()) return 1;
        return 0;
    }
    void g3_helper(Channels& ch, listener& l) {
        for (;;) {
            auto c = l.accept();
            async::go(serve_through_channels(ch, c));   // expect: G3, W5: a check only inside the started task
        }
    }
    // ssh's _forwarded: add_channel first, one level down, before any read: no G3
    int serve_channel_first(Channels& ch, connection c) {
        if (!ch.add_channel()) return 1;
        return c.read();
    }
    void g3_helper_first(Channels& ch, listener& l) {
        for (;;) {
            auto c = l.accept();
            async::go(serve_channel_first(ch, c));   // expect: W5: the check one level down, before any read: no G3
        }
    }
    // the started task's body is the unit's, but it calls a function whose body is not: undecided
    bool register_elsewhere(connection c);   // its body in another unit
    int serve_registered(connection c) {
        if (!register_elsewhere(c)) return 1;
        return 0;
    }
    void g3_unknown_call(listener& l) {
        for (;;) {
            auto c = l.accept();
            async::go(serve_registered(c));   // expect: G3, W5: no admission check, undecided
        }
    }

    // package 1481 (the review of 1467's O3): a cap of connections by a count's name alone; a name holding max beside
    // one of the four words caps no connection (a deflate window's bits), a per-peer form is a count's
    struct Deflate {
        int bits = 15;
        int client_max_window_bits = 15;
    };
    void g3_window_bits(Deflate& d, listener& l) {
        for (;;) {
            auto c = l.accept();
            if (d.bits > d.client_max_window_bits) continue;
            async::go(serve_plain(c));   // expect: G3, W5: no admission check, a window's bits cap no connection
        }
    }
    struct PerPeer {
        size_t from_peer = 0;
        size_t max_connections_per_address = 2;
    };
    void g3_per_peer(PerPeer& p, listener& l) {
        for (;;) {
            auto c = l.accept();
            if (p.from_peer >= p.max_connections_per_address) continue;
            async::go(serve_plain(c));   // expect: W5: a per-peer cap compared before the start: no G3
        }
    }
    // package 1481 (the review of 1467's O4): a helper one call down that reads, then checks: its read stands before
    // its check, so the check is not before the first read
    struct Gate {
        size_t live = 0;
        size_t max_connections = 4;
        bool greet(connection& c) {
            (void)c.read();
            if (live >= max_connections) return false;
            ++live;
            return true;
        }
    };
    int serve_greeted(Gate& g, connection c) {
        if (!g.greet(c)) return 1;
        return 0;
    }
    void g3_greeted(Gate& g, listener& l) {
        for (;;) {
            auto c = l.accept();
            async::go(serve_greeted(g, c));   // expect: G3, W5: a check only inside the started task, after the helper's read
        }
    }
    // package 1481: G3's join across units, the started bodies in src/net/later_net_defs.cxx, which prints its answer
    // for each ({"g3_start":...})
    int serve_joined_first(connection c, size_t& live, size_t max_connections);
    int serve_joined_late(connection c, size_t& live, size_t max_connections);
    void g3_joined_first(listener& l, size_t& live) {
        for (;;) {
            auto c = l.accept();
            async::go(serve_joined_first(c, live, 4));   // expect: W5: the body's unit checks before any read: no G3
        }
    }
    void g3_joined_late(listener& l, size_t& live) {
        for (;;) {
            auto c = l.accept();
            async::go(serve_joined_late(c, live, 4));   // expect: G3, W5: the body's unit checks after a read, decided
        }
    }

    // ---- G4 ---------------------------------------------------------------------------------------------------------
    struct Places {
        PlaceTable<ip_address> addresses;
        bool enter_address(const ip_address& a) { return addresses.enter(a, 4); }
        bool enter_alone(const ip_address& a) { return addresses.enter(a, 4); }   // expect: G4: a parameter no call gives
    };
    bool g4_direct(Places& p, const connection& c) {
        return p.addresses.enter(c.remote_address(), 4);   // expect: G4: the address itself
    }
    bool g4_unmapped(Places& p, const connection& c) {
        const ip_address a = c.remote_address().unmap();
        return p.addresses.enter(a, 4);
    }
    bool g4_assigned(Places& p, const connection& c, bool cap) {
        ip_address a;
        if (cap) a = c.remote_address().unmap();
        return p.addresses.enter(a, 4);
    }
    bool g4_through(Places& p, const connection& c) {
        const ip_address a = c.remote_address();   // expect: G4: given to enter_address, not unmapped
        return p.enter_address(a);
    }
    bool g4_through_unmapped(Places& p, const connection& c) {
        return p.enter_address(c.remote_address().unmap());
    }
    // a function of the unit that makes the key: its returns are the sources
    ip_address g4_place_of(const connection& c, bool on) {
        if (!on) return ip_address();
        const ip_address a = c.remote_address().unmap();
        return a.is_v4() ? a : ip_address();
    }
    bool g4_made(Places& p, const connection& c) {
        const ip_address place = g4_place_of(c, true);
        return p.addresses.enter(place, 4);
    }
    ip_address g4_mapped_of(const connection& c) {
        return c.remote_address();   // expect: G4: returned as the key, not unmapped
    }
    bool g4_made_mapped(Places& p, const connection& c) {
        return p.addresses.enter(g4_mapped_of(c), 4);
    }
    bool g4_cycle(Places& p, const connection& c, bool swap) {
        ip_address a = c.remote_address();   // expect: G4: a cycle of assignments ends, its source still read
        ip_address b = a;
        if (swap) {
            a = b;
            b = a;
        }
        return p.addresses.enter(b, 4);
    }
}
