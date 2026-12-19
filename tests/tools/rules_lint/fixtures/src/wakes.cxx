// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): a wake that may start the scheduler's workers where no
// caller takes its error (RULES 4 "noexcept", rule 5 of async; DESIGN 1119, 1130). The wakes are named: a function of
// sgcl::async not declared noexcept named close, try_send, set, release, notify_all, ... returning void or bool, a
// delay queue's insert, enqueue (not enqueue<true>), and the free spawn and go. Code W4 (a gate code): such a call,
// or a call of a library function that wakes through one (followed through the unit's calls), outside a try and a
// QuietWakes scope, in a function declared noexcept or in a destructor. Code W5 (information): such a call in a loop
// of any other function, a walk a throw at one wake leaves unfinished. Each line with an "expect:" comment says what
// the lint must find on it; a line without one must give nothing.

#include <functional>
#include <thread>

namespace sgcl::async {
    namespace detail {
        class QuietWakes {
        public:
            QuietWakes() noexcept;
            ~QuietWakes();
        };

        template<class T>
        struct ChannelState {
            void close();                    // a named wake, its body in another unit
            bool try_send(T v);              // a named wake
            int send(T v);                   // an operation's description: wakes nobody until carried out
            void close_quietly() noexcept;   // noexcept: no wake of this list
        };
        struct Gate {
            void close();  // a named wake
        };
        Gate* make_gate();  // a new gate (package 1459: what a constructor's initializer makes is its own)

        struct Scheduler {
            template<bool Quiet = false>
            void enqueue(int frame);
        };
    }

    struct event {
        void set() const;
    };

    struct delay_queue {
        void insert(int v);
    };

    void go(int task);
}

namespace sgcl::fixture_w3 {
    using sgcl::async::detail::ChannelState;
    using sgcl::async::detail::QuietWakes;

    // a library function that wakes through a named wake, outside a try and a quiet scope
    void wakes_through(ChannelState<int>& ch) {
        ch.close();  // expect: none: not noexcept, no loop
    }
    void wakes_quietly(ChannelState<int>& ch) {
        QuietWakes quiet;
        ch.close();  // expect: none: quiet
    }
    void wakes_caught(ChannelState<int>& ch) {
        try {
            ch.close();  // expect: none: in a try
        } catch (...) {
        }
    }
    void ends_here(ChannelState<int>& ch) noexcept {
        ch.close();  // expect: W4, E7: listed in its own body; E7: no unit holds the body it reaches, undecided
    }

    void closes(ChannelState<int>& ch) noexcept {
        ch.close();  // expect: W4, E7: a named wake; E7: no unit holds the body it reaches, undecided
    }

    bool sends(ChannelState<int>& ch) noexcept {
        return ch.try_send(1);  // expect: W4, E7: a named wake returning bool; E7: no unit holds the body it reaches, undecided
    }

    int describes(ChannelState<int>& ch) noexcept {
        return ch.send(1);  // expect: E7: no W4, an operation, not a wake; E7: no unit holds the body it reaches, undecided
    }

    void through(ChannelState<int>& ch) noexcept {
        wakes_through(ch);  // expect: W4, E7: wakes through ChannelState::close; E7: no unit holds the body it reaches, undecided
        wakes_quietly(ch);  // expect: E7: no W4, quiet in its body; E7: no unit holds the body it reaches, undecided
        wakes_caught(ch);   // expect: none: caught in its body
        ends_here(ch);      // expect: none: noexcept, listed in its own body
        ch.close_quietly(); // expect: none: noexcept
    }

    void scoped(ChannelState<int>& ch) noexcept {
        ch.close();  // expect: W4, E7: before the quiet scope; E7: no unit holds the body it reaches, undecided
        QuietWakes quiet;
        ch.close();  // expect: E7: no W4, after it, in its block; E7: no unit holds the body it reaches, undecided
    }

    void nested(ChannelState<int>& ch, bool b) noexcept {
        {
            QuietWakes quiet;
            if (b) {
                ch.close();  // expect: E7: no W4, in a block the scope's block holds; E7: no unit holds the body it reaches, undecided
            }
        }
        ch.close();  // expect: W4, E7: the scope ended with its block; E7: no unit holds the body it reaches, undecided
    }

    void handler(ChannelState<int>& ch) noexcept {
        try {
            ch.close();  // expect: none: in a try
        } catch (...) {
            ch.close();  // expect: W4, E7: a handler runs outside the try; E7: no unit holds the body it reaches, undecided
        }
    }

    void others(const sgcl::async::event& e, sgcl::async::delay_queue& q, sgcl::async::detail::Scheduler& s) noexcept {
        e.set();             // expect: W4, E7: an event's set; E7: no unit holds the body it reaches, undecided
        q.insert(1);         // expect: W4, E7: a delay queue's insert serves its receivers; E7: no unit holds the body it reaches, undecided
        s.enqueue(1);        // expect: W4, E7: enqueue<false>; E7: no unit holds the body it reaches, undecided
        s.enqueue<true>(1);  // expect: E7: no W4, the quiet form; E7: no unit holds the body it reaches, undecided
        sgcl::async::go(1);  // expect: W4, E7: a spawn; E7: no unit holds the body it reaches, undecided
    }

    void not_read(ChannelState<int>& ch) noexcept {
        auto later = [&ch] { ch.close(); };  // expect: none: a lambda's body
        (void)later;
        if constexpr (false) {
            ch.close();  // expect: none: a discarded branch
        }
    }

    // a lambda called: its body read where it is called (DESIGN 1130, the review's D3)
    void named_lambda(ChannelState<int>& ch) noexcept {
        auto f = [&ch] { ch.close(); };
        f();  // expect: W4, E7: a named lambda that wakes, called; E7: no unit holds the body it reaches, undecided
    }

    void lambda_in_place(sgcl::async::event& e) noexcept {
        [&e] { e.set(); }();  // expect: W4, E7: a lambda that wakes, called in place; E7: no unit holds the body it reaches, undecided
    }

    void lambda_quiet_inside(ChannelState<int>& ch) noexcept {
        auto f = [&ch] {
            QuietWakes quiet;
            ch.close();  // expect: none: quiet in the lambda's body
        };
        f();  // expect: E7: no W4, its body wakes quietly; E7: no unit holds the body it reaches, undecided
    }

    void lambda_called_quietly(ChannelState<int>& ch) noexcept {
        auto f = [&ch] { ch.close(); };
        QuietWakes quiet;
        f();  // expect: E7: no W4, called in the quiet scope; E7: no unit holds the body it reaches, undecided
    }

    void lambda_caught(ChannelState<int>& ch) noexcept {
        auto f = [&ch] { ch.close(); };
        try {
            f();  // expect: none: in a try
        } catch (...) {
        }
    }

    void lambda_not_waking(int& n) noexcept {
        auto f = [&n] { ++n; };
        f();  // expect: none: its body wakes nobody
    }

    // a noexcept lambda called: listed in its own body, at the wake, wherever it is called (the review of DESIGN
    // 1130's third round, L1; package 1149)
    void noexcept_lambda(ChannelState<int>& ch) {
        auto f = [&ch]() noexcept {
            ch.close();  // expect: W4, E7: a noexcept lambda's wake; E7: no unit holds the body it reaches, undecided
        };
        f();  // expect: none: a noexcept callee, listed in its body
    }

    void noexcept_lambda_in_place(sgcl::async::event& e) noexcept {
        [&e]() noexcept {
            e.set();  // expect: W4, E7: a noexcept lambda's wake, called in place; E7: no unit holds the body it reaches, undecided
        }();  // expect: none: listed in the lambda's body
    }

    void noexcept_lambda_through(ChannelState<int>& ch) {
        auto f = [&ch]() noexcept {
            wakes_through(ch);  // expect: W4, E7: a noexcept lambda that wakes through a function of the unit; E7: no unit holds the body it reaches, undecided
        };
        f();
    }

    void noexcept_lambda_quiet(ChannelState<int>& ch) {
        auto f = [&ch]() noexcept {
            QuietWakes quiet;
            ch.close();  // expect: E7: no W4, quiet in the noexcept lambda's body; E7: no unit holds the body it reaches, undecided
        };
        f();
    }

    // a noexcept lambda wherever it stands, whoever runs it: read where it is written, listed at the wake, once (the
    // review of package 1149, D1: only a lambda a body of the unit called was read)
    template<class F>
    void run_on_thread(F f) {
        std::thread(f).detach();
    }
    void run_erased(std::function<void()> f);

    void noexcept_lambda_to_thread(ChannelState<int>& ch) {
        run_on_thread([&ch]() noexcept {
            ch.close();  // expect: W4, E7: a noexcept lambda a template hands to a thread; E7: no unit holds the body it reaches, undecided
        });
    }

    void noexcept_lambda_erased(ChannelState<int>& ch) {
        run_erased([&ch]() noexcept {  // expect: T1: a raw capture handed to a call that runs it later
            ch.close();  // expect: W4, E7: a noexcept lambda handed to a std::function; E7: no unit holds the body it reaches, undecided
        });
    }

    void noexcept_lambda_stored(ChannelState<int>& ch, void (*sink)(void*)) {
        auto f = [&ch]() noexcept {
            ch.close();  // expect: W4, E7: a noexcept lambda stored behind a pointer, never called here; E7: no unit holds the body it reaches, undecided
        };
        sink(&f);
    }

    void noexcept_lambda_caught_on_thread(ChannelState<int>& ch) {
        run_on_thread([&ch]() noexcept {
            try {
                ch.close();  // expect: none: in a try of the lambda's body
            } catch (...) {
            }
        });
    }

    void lambda_to_thread_from_noexcept(ChannelState<int>& ch) noexcept {
        run_on_thread([&ch] {  // expect: E7: the thread's start throws std::system_error (E7's table of std, package 1481)
            ch.close();  // expect: none: a lambda not noexcept, run by another thread, not by the noexcept function
        });
    }

    ChannelState<int>& the_channel();

    struct closing {
        sgcl::async::event e;

        ~closing() {
            e.set();  // expect: W4, E7: a destructor's wake; E7 (package 1459): a written destructor is noexcept
            QuietWakes quiet;
            the_channel().close();  // expect: E7: quiet for W4; E7 (package 1459): no unit holds the body it reaches
        }
    };

    struct made {
        ChannelState<int> ch;

        made() noexcept {
            ch.close();  // expect: E7: a noexcept constructor's wake on its own member, whose object nobody waits on yet: no W4 (the reading of package 1459's tree); E7: no unit holds the body it reaches, undecided
        }
    };
    struct made_fresh {
        sgcl::async::detail::Gate* ch;
        ChannelState<int> own;
        explicit made_fresh(int n) noexcept
        : ch(sgcl::async::detail::make_gate())  // expect: E7: a call whose body no unit holds
        , own(ChannelState<int>()) {
            ch->close();  // expect: E7: a channel the constructor's own initializer makes: no W4
            this->own.close();  // expect: E7: a member by value made here: no W4
            (void)n;
        }
    };
    struct made_from {
        sgcl::async::detail::Gate* ch;
        sgcl::async::detail::Gate& other;
        ChannelState<int> copy;
        made_from(sgcl::async::detail::Gate* c, sgcl::async::detail::Gate& o, const ChannelState<int>& p) noexcept
        : ch(c)
        , other(o)
        , copy(p) {
            ch->close();  // expect: W4/road, E7: what a parameter brings may have waiters (a road of package 1459)
            other.close();  // expect: W4/road, E7: a reference member names another object
            copy.close();  // expect: W4/road, E7: a member copied from a parameter (a handle's copy shares its state)
        }
    };
    // the review of package 1459, O3 (package 1467): a part the constructor named before the wake (its address handed
    // out, an argument of a call, `this` handed out) may have a waiter by then: W4 by its road; a method called on the
    // part before the wake names nothing
    struct Registry {
        void add(sgcl::async::detail::Gate* g) noexcept;  // keeps the gate: a waiter may register through it
        void keep(const ChannelState<int>& c) noexcept;
        void watch(const void* owner) noexcept;
    };
    struct shared_first {
        sgcl::async::detail::Gate g;
        explicit shared_first(Registry& r) noexcept {
            r.add(&g);
            g.close();  // expect: W4/road, E7: the part's address handed out before the wake (the review's probe line 68)
        }
    };
    struct argument_first {
        ChannelState<int> ch;
        explicit argument_first(Registry& r) noexcept {
            r.keep(ch);
            ch.close();  // expect: W4/road, E7: the part an argument of a call before the wake
        }
    };
    struct this_first {
        ChannelState<int> ch;
        explicit this_first(Registry& r) noexcept {
            r.watch(this);
            ch.close();  // expect: W4/road, E7: this handed out before the wake hands out every part
        }
    };
    struct method_first {
        ChannelState<int> ch;
        method_first() noexcept {
            ch.close_quietly();
            ch.close();  // expect: E7: a method called on the part names nothing: no W4
        }
    };
    struct named_after {
        ChannelState<int> ch;
        explicit named_after(Registry& r) noexcept {
            ch.close();  // expect: E7: the part named only after the wake: no W4
            r.keep(ch);
        }
    };

    // the walks: W5, in a function W4 does not read
    void walk(ChannelState<int>* all, int n) {
        for (int i = 0; i < n; ++i) {
            all[i].close();  // expect: W5: a loop's body
        }
        int k = 0;
        while (k < n) {
            wakes_through(all[k++]);  // expect: W5: wakes through ChannelState::close
        }
        for (int i = 0; i < n; ++i) {
            try {
                all[i].close();  // expect: none: the walk catches
            } catch (...) {
            }
        }
        for (int i = 0; i < n; ++i) {
            QuietWakes quiet;
            all[i].close();  // expect: none: quiet
        }
        all[0].close();  // expect: none: no loop
    }

    void walk_noexcept(ChannelState<int>* all, int n) noexcept {
        for (int i = 0; i < n; ++i) {
            all[i].close();  // expect: W4, E7: a noexcept function's, W4 alone; E7: no unit holds the body it reaches, undecided
        }
    }
}

// package 1341 (review D3): a function that wakes through two named wakes is named by the least of them by name
// (ChannelState::close before ChannelState::try_send), not by the first its walk met
namespace sgcl::fixture_w3_order {
    using sgcl::async::detail::ChannelState;

    bool wakes_twice(ChannelState<int>& ch) {
        bool sent = ch.try_send(2);  // expect: none: not noexcept, no loop
        ch.close();                  // expect: none: not noexcept, no loop
        return sent;
    }

    bool through_twice(ChannelState<int>& ch) noexcept {
        return wakes_twice(ch);  // expect: W4, E7: wakes through ChannelState::close; E7: no unit holds the body it reaches, undecided
    }
}
