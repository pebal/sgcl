//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The drop harness's row (RULES 7 "Boundaries", DESIGN 1040, 1275): one
// public type holding a resource, the smallest way to make a live object of
// it that holds the resource, and what the harness is to expect.
//
// tests/drop/table.cpp holds the one table, a row per type of the list
// tools/drop_unclosed.py reads from the public headers (every public type
// with close() or async_close(), every public handle that starts something
// it ends by stop(), cancel(), shutdown() or join(), the handles that open a
// resource with none of those); the script's --check fails while a listed
// type has no row. tests/drop/harness.cpp runs each row in three cases:
//
//   dropped    the object a local of a thread of the program, dropped at
//              the end of its scope without close()
//   garbage    the object held by a managed object of the program, which
//              becomes garbage
//   cycle      the same, and the object's state holding that managed
//              object back (a callback of the object capturing it,
//              ctx::back()): a cycle through the program (RULES 11.10)
//
// and, after collector::force_collect(true), counts against the counts
// before: the process's open descriptors, its threads less the blocking
// pool's idle ones, the timers in the runtime's heaps and the live managed
// objects of every type (the object's state, its tasks' frames, its
// timers). Everything made by the case is to be gone; a count still above
// the one before when the hang net has passed is a leak, a phase that does
// not return within it a hang.
//
//     DROP_ROW("io::file", .make = make_file)
//     DROP_ROW("net::http::server", .make = make_http_server, .setup = peer_setup)
//     DROP_ROW("x::y", .make = make_y, .no_cycle = "the state holds nothing of the program's")
//     DROP_ROW("x::z", .make = make_z, .known = "DEFECT: what is left (file:line)", .known_modes = drop::all_modes,
//              .left = {"descriptors +1", "descriptors +1", "descriptors +1"})
//     DROP_NO_ROW("x::w", "why no live object of it can be made in a test")
#pragma once

#include <sgcl/core.h>

#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace drop {
    enum mode : unsigned {
        dropped = 1,
        garbage = 2,
        cycle = 4,
    };
    inline constexpr unsigned all_modes = dropped | garbage | cycle;

    // The program's managed object that holds the object in the garbage and
    // cycle cases: each object kept in a managed node of its own, released
    // into a tracked_ptr, so that the sweep destroys it with the holder
    struct holder {
        sgcl::vector<sgcl::tracked_ptr<void>> objects;
    };

    // A kept object's node: any type, move-only ones too (a task, a lease)
    template<class T>
    struct node {
        T value;

        template<class... A>
        explicit node(std::in_place_t, A&&... a)
        : value(std::forward<A>(a)...) {
        }
    };

    // What the harness keeps for a row's whole run, around the count: the
    // partners a maker needs (a listener a client connects to, a server for
    // a client, a directory), made by the row's setup() before the counts
    // and ended by the teardown after the verdict. The descriptors and
    // tasks they hold are in the count before; what the dropped object made
    // them hold (an accepted connection) is to be gone in the count after.
    struct fixture {
        sgcl::vector<sgcl::tracked_ptr<void>> keep;            // partners alive for the row's run
        sgcl::vector<sgcl::unique_ptr<void>> owned;            // partners destroyed by the teardown (a test's fake server)
        sgcl::vector<sgcl::function<void()>> teardown;         // run in reverse order after the verdict, before owned goes
        std::string dir;                                       // a directory of the row's own, removed after the run
        std::string address;                                   // what setup() serves at, for make()
        int port = 0;
        int partner_fds = 0;                                   // the descriptors the partners opened for make()'s objects (peer())
        std::vector<std::string> partner_keeps;                // an object a partner keeps per connection of make()'s, closed (a test server's list of accepted connections): one of that type allowed per entry
        sgcl::tracked_ptr<void> extra;                         // anything else make() needs

        // A partner kept for the run (a handle: a server, a listener)
        template<class T>
        T& hold(T&& object) {
            using V = std::remove_cvref_t<T>;
            auto up = sgcl::make_tracked<node<V>>(std::in_place, std::forward<T>(object));
            V& v = up->value;
            keep.push_back(sgcl::tracked_ptr<void>(std::move(up)));
            return v;
        }

        // A teardown step over a value that does not copy (a serving task
        // to wait for, a command): the value kept in a node the step's
        // closure holds, the step given it
        template<class T, class F>
        void at_end(T&& object, F step) {
            using V = std::remove_cvref_t<T>;
            sgcl::tracked_ptr<node<V>> n = sgcl::make_tracked<node<V>>(std::in_place, std::forward<T>(object));
            teardown.push_back([n, step]() mutable { step(n->value); });
        }

        // A partner made in place and destroyed by the teardown, on the
        // case's thread (a test's fake server, whose destructor ends it)
        template<class V, class... A>
        V& own(A&&... a) {
            auto up = sgcl::make_tracked<node<V>>(std::in_place, std::forward<A>(a)...);
            V& v = up->value;
            owned.push_back(std::move(static_cast<sgcl::unique_ptr<void>&>(up)));
            return v;
        }
    };

    // What a maker gets: where to keep its object, and the program's
    // object to hold back for the cycle case
    class ctx {
    public:
        ctx(mode m, fixture& f, const sgcl::tracked_ptr<holder>& h) noexcept
        : _mode(m), _fixture(&f), _holder(h) {
        }

        // An object (or a handle) of the live set the case drops: the
        // object itself, a pair's other end the case made, a client's
        // request in progress. A local of the case's frame in the dropped
        // case (its node owned by a unique_ptr, destroyed when the case
        // returns, as a local is), the holder's in the others (its node
        // left to the sweep with the holder)
        template<class T>
        void keep(T&& object) {
            (void)make<std::remove_cvref_t<T>>(std::forward<T>(object));
        }

        // The same, the object made in its node (a type that neither
        // copies nor moves: a broadcast); the reference lives as long as
        // the case's context
        template<class V, class... A>
        V& make(A&&... a) {
            auto up = sgcl::make_tracked<node<V>>(std::in_place, std::forward<A>(a)...);
            V& v = up->value;
            if (_holder) {
                _holder->objects.push_back(sgcl::tracked_ptr<void>(std::move(up)));
            } else {
                _local.push_back(std::move(static_cast<sgcl::unique_ptr<void>&>(up)));
            }
            return v;
        }

        // The program's object, for a callback of the object to capture in
        // the cycle case (null in the others); asking for it records that
        // the maker made the path back
        sgcl::tracked_ptr<void> back() noexcept {
            if (_mode == cycle) {
                _cycled = true;
                return _holder;
            }
            return {};
        }

        bool cycled() const noexcept {
            return _cycled;
        }

        mode which() const noexcept {
            return _mode;
        }

        fixture& fix() noexcept {
            return *_fixture;
        }

    private:
        mode _mode;
        fixture* _fixture;
        sgcl::tracked_ptr<holder> _holder;
        sgcl::vector<sgcl::unique_ptr<void>> _local;
        bool _cycled = false;
    };

    struct row {
        const char* type = nullptr;
        void (*make)(ctx&) = nullptr;             // the live object, kept through ctx::keep
        void (*setup)(fixture&) = nullptr;        // partners, before the counts
        const char* no_cycle = nullptr;           // why the cycle case has no path back (make() never calls back())
        const char* known = nullptr;              // a known failure: the defect, with the count left (DESIGN 1275)
        unsigned known_modes = 0;                 // the cases it shows in
        // Left alive by the library's model, no defect (RULES 10, DESIGN
        // 1238: a guarantee neither its page nor Go gives): a task the object
        // runs on the reactor until close() (a server's accept loop, a
        // client's reader) is reachable, as a goroutine blocked in a read
        // is. The mark says why, citing the page where it says so; its cases
        // must leave what row.left says, so a change of the model is seen
        const char* alive = nullptr;
        unsigned alive_modes = 0;
        // Left where the type's page says nothing of a drop: neither a
        // promise broken (known) nor a model the page states (alive), the
        // kind the coordinator's to decide (DESIGN 1275, 1238); held to its
        // counts as the others
        const char* undecided = nullptr;
        unsigned undecided_modes = 0;
        // What a marked case leaves, per case (dropped, garbage, cycle), in
        // the form the harness prints: "descriptors +2; threads +1; timers
        // +2; net::mqtt::detail::State +1" (the counts above their count
        // before, then the grown types without sgcl::v1::), "nothing" for
        // none, each name with the range its recordings saw. The case
        // passes only within those ranges, as the harness's tiers say
        // (harness.cpp, judge): more is a new leak, less says to take the
        // mark off or lower it. Written from a run (a marked case without it
        // fails, printing what it leaves); a mark that holds no name both
        // ways is a mistake of the table and fails
        const char* left[3] = {};
        // The row's resource is a timer (async::tick): its timers are held
        // both ways, not only from above, so that its mark judges it
        bool timers_are_its_resource = false;
        bool known_hang = false;                  // a known hang: those cases are not run (a stuck thread stays)
        const char* no_row = nullptr;             // DROP_NO_ROW: why no live object can be made in a test
    };

#define DROP_ROW(name, ...) ::drop::row{.type = name, __VA_ARGS__}
#define DROP_NO_ROW(name, why) ::drop::row{.type = name, .no_row = why}

    // The table (table.cpp), in the order of the names
    extern const std::vector<row>& table();
}
