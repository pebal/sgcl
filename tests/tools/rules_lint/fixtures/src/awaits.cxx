// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): a view or a raw pointer alive across a co_await
// (RULES 3.5, pitfalls 1, 22, 31), code V3 — a local string_view, span or raw pointer into managed memory used where
// a path of the body's control-flow graph leads from a co_await (the rest of the block, a loop's back edge, a handler
// of the try), unless it is reached from the frame's own value; a path that returns, breaks or takes the other
// branch first leads to no use. It also defines sgcl/fixture/awaits.hxx's coroutines, whose lines say what V3 finds there.
// Each line with an "expect:" comment says what the lint must find on it; a line without one must give nothing.
#include "../sgcl/fixture/awaits.hxx"
#include <sgcl/core/vector.h>

#include <span>

using namespace sgcl;

namespace {
    async::task<int> step() {
        co_return 1;
    }

    struct Shared {
        string name;
        vector<int> values;
    };
    struct Viewed {
        string_view text;  // expect: V1: a field
    };

    async::task<size_t> co_count(string text) {
        co_await step();
        co_return text.size();
    }
}

async::task<size_t> fixture_held(tracked_ptr<Viewed> keep) {
    auto& held = *keep;                                                  // expect: none: the object the frame's tracked_ptr holds
    Viewed* raw = keep.get();                                            // expect: none: the same object
    co_await step();
    co_return held.text.size() + raw->text.size();
}

async::task<size_t> fixture_through_get(tracked_ptr<Viewed> keep) {
    string_view got = keep.get()->text;                                  // expect: V3: get() of a tracked_ptr is its shared object
    Viewed* raw = keep.get();                                            // expect: none: the object itself, which the frame holds
    string_view through = raw->text;                                     // expect: V3: through the pointer get() gave
    co_await step();
    co_return got.size() + through.size() + raw->text.size();
}

struct Handle {
    tracked_ptr<Viewed> _s;
};
Viewed* impl_of(const Handle& h) {
    return h._s.get();
}

async::task<size_t> fixture_handle(Handle z) {
    auto& member = *z._s;                                                // expect: none: through a member of a handle by value
    auto& state = *impl_of(z);                                           // expect: none: through an accessor of it
    co_await step();
    co_return member.text.size() + state.text.size();
}

async::task<size_t> fixture_locals(tracked_ptr<Shared> s, string_view borrowed, string owned) {
    string_view across = s->name.as_string_view();                       // expect: V3: a shared object's text
    co_await step();
    size_t n = across.size();
    string_view before = s->name.as_string_view();                       // expect: none: used before the co_await alone
    n += before.size();
    co_await step();
    string_view own = owned.as_string_view();                            // expect: none: the frame's own string
    string_view piece = own.substr(1);                                   // expect: none: a view of that view
    co_await step();
    n += own.size() + piece.size();
    std::span<const int> values(s->values.data(), s->values.size());    // expect: V3: a span of a shared vector
    const int* first = s->values.data();                                 // expect: V3: a raw pointer into managed memory
    co_await step();
    n += values.size() + size_t(*first);
    string_view looped = s->name.as_string_view();                       // expect: V3: used in a loop around the co_await
    for (int i = 0; i < 2; ++i) {
        n += looped.size();
        co_await step();
    }
    for (int i = 0; i < 2; ++i) {
        string_view each = s->name.as_string_view();                     // expect: none: made anew in each turn
        n += each.size();
        co_await step();
    }
    string_view part = borrowed.substr(1);                               // expect: none: the caller's loan, the parameter's question
    co_await step();
    n += part.size();
    static constexpr char Greeting[] = "hello";
    const string_view constant(Greeting, 5);                             // expect: none: a constant
    struct Views {
        string_view a, b;                                                // expect: V1: a field
    } filled;                                                            // expect: none: default-constructed, filled later
    string_view awaited = s->name.as_string_view();                      // expect: none: used in the awaited expression alone
    n += size_t(co_await co_count(string(awaited)));
    n += constant.size() + filled.a.size();
    string_view last = s->name.as_string_view();                         // expect: none: the co_await is the last statement's
    if (n > 100) co_return co_await co_count(string(last));
    string_view kept = s->name.as_string_view();                         // expect: V3: the co_return's own rest uses it
    co_return co_await co_count(string()) + kept.size();
}

async::task<size_t> fixture_paths(tracked_ptr<Shared> s, bool bad, bool x) {
    string_view refused = s->name.as_string_view();                      // expect: none: the co_await's branch returns
    if (bad) {
        co_await step();
        co_return 0;
    }
    size_t n = refused.size();
    string_view armed = s->name.as_string_view();                        // expect: none: each arm's use is in its awaited expression
    n += x ? co_await co_count(string(armed)) : co_await co_count(string(armed));
    string_view broken = s->name.as_string_view();                       // expect: none: the loop breaks after its co_await
    for (int i = 0; i < 2; ++i) {
        n += broken.size();
        co_await step();
        break;
    }
    string_view other = s->name.as_string_view();                        // expect: none: used in the other branch alone
    if (x) {
        co_await step();
    } else {
        co_return n + other.size();
    }
    string_view straight = s->name.as_string_view();                     // expect: V3: used after the co_await on a straight path
    co_await step();
    n += straight.size();
    string_view back = s->name.as_string_view();                         // expect: V3: reached through the loop's back edge
    for (int i = 0; i < 2; ++i) {
        if (i == 1) n += back.size();
        co_await step();
    }
    string_view caught = s->name.as_string_view();                       // expect: V3: used in a handler of the try that awaits
    try {
        co_await step();
    } catch (...) {
        n += caught.size();
    }
    co_return n;
}

async::task<size_t> fixture_init(tracked_ptr<Shared> s) {
    size_t n = 0;
    for (string_view init = s->name.as_string_view(); n < 9; ++n) {     // expect: V3: the init statement's, alive through every turn
        n += init.size();
        co_await step();
    }
    co_return n;
}

// a lambda whose body is a coroutine is a coroutine of its own, read as a function's (DESIGN 918)
async::task<size_t> fixture_lambdas(tracked_ptr<Shared> s) {
    auto across = [](tracked_ptr<Shared> s) -> async::task<size_t> {
        string_view name = s->name.as_string_view();                     // expect: V3: a lambda coroutine's view
        co_await step();
        co_return name.size();
    };
    auto owned = [](string text) -> async::task<size_t> {
        string_view mine = text.as_string_view();                        // expect: none: the frame's own parameter
        co_await step();
        co_return mine.size();
    };
    auto count = [&s]() {
        string_view inside = s->name.as_string_view();                   // expect: none: a plain lambda never suspends
        return inside.size();
    };
    auto generic = [](auto keep) -> async::task<size_t> {
        string_view got = keep->name.as_string_view();                   // expect: V3: a generic lambda's, in its instantiation
        co_await step();
        co_return got.size();
    };
    auto outer = [](tracked_ptr<Shared> s) -> async::task<size_t> {
        string_view early = s->name.as_string_view();                    // expect: none: used before the outer's co_await alone
        size_t n = early.size();
        auto inner = [](tracked_ptr<Shared> s) -> async::task<size_t> {
            co_await step();
            string_view late = s->name.as_string_view();                 // expect: none: made after the inner's co_await
            co_return late.size();
        };
        auto nested = [](tracked_ptr<Shared> s) -> async::task<size_t> {
            string_view own = s->name.as_string_view();                  // expect: V3: the nested lambda's own co_await
            co_await step();
            co_return own.size();
        };
        n += co_await inner(s);
        co_return n + co_await nested(s);
    };
    co_await step();
    size_t n = count();
    n += co_await across(s) + co_await owned(string("x")) + co_await generic(s) + co_await outer(s);
    co_return n;
}

// a capture reads as the variable it captures, a parameter of a lambda coroutine as a function's (DESIGN 918)
async::task<size_t> fixture_captures(tracked_ptr<Shared> s, string kept) {
    auto shared = [s]() -> async::task<size_t> {
        string_view name = s->name.as_string_view();                     // expect: V3: through a captured tracked_ptr's ->
        co_await step();
        co_return name.size();
    };
    auto copied = [kept]() -> async::task<size_t> {
        string_view mine = kept.as_string_view();                        // expect: none: the closure's copy of a string
        co_await step();
        co_return mine.size();
    };
    auto lent = [&kept]() -> async::task<size_t> {
        string_view theirs = kept.as_string_view();                      // expect: none: the enclosing frame's string, by reference
        co_await step();
        co_return theirs.size();
    };
    auto loan = [](string_view text) -> async::task<size_t> {           // expect: none: no public coroutine's parameter
        string_view tail = text.substr(1);                               // expect: none: from the caller's loan
        co_await step();
        co_return tail.size();
    };
    size_t n = co_await shared() + co_await copied() + co_await lent();
    n += co_await loan(kept.as_string_view());
    co_return n;
}

// a lambda coroutine in the other places a lambda stands: inside a generic lambda (its instantiation's body), in a
// default member initializer, in the initializer of a variable of a namespace (DESIGN 918)
async::task<size_t> fixture_in_generic(tracked_ptr<Shared> s) {
    auto maker = [](auto keep) {
        auto inner = [](tracked_ptr<Shared> held) -> async::task<size_t> {
            string_view name = held->name.as_string_view();              // expect: V3: in the generic lambda's instantiation
            co_await step();
            co_return name.size();
        };
        return inner(keep);
    };
    co_return co_await maker(s);
}

struct WithDefault {
    async::task<size_t> (*read)(tracked_ptr<Shared>) = [](tracked_ptr<Shared> held) -> async::task<size_t> {
        string_view name = held->name.as_string_view();                  // expect: V3: in a default member initializer
        co_await step();
        co_return name.size();
    };
};

auto fixture_namespace_lambda = [](tracked_ptr<Shared> held) -> async::task<size_t> {
    string_view name = held->name.as_string_view();                      // expect: V3: in a namespace's variable
    co_await step();
    co_return name.size();
};

async::task<size_t> fixture_other_places(tracked_ptr<Shared> s) {
    WithDefault w;
    co_return co_await w.read(s) + co_await fixture_namespace_lambda(s);
}

// a body clang builds no control-flow graph of is read in the order of the source, a loop around a co_await as both
// before and after it, and the run lists the coroutine (`fallback:` in the driver's summary, a warning of the
// plugin); the annotation makes a valid coroutine take that path, which none of the tree does (DESIGN 918)
[[clang::annotate("sgcl_rules_lint_no_cfg")]] async::task<size_t> fixture_fallback(tracked_ptr<Shared> s) {
    size_t n = 0;
    string_view straight = s->name.as_string_view();                     // expect: V3: after the co_await in the order of the source
    co_await step();
    n += straight.size();
    string_view looped = s->name.as_string_view();                       // expect: V3: above the co_await, read again in the next turn
    for (int i = 0; i < 2; ++i) {
        n += looped.size();
        co_await step();
    }
    string_view waited = s->name.as_string_view();                       // expect: V3: in the condition of a while
    while (waited.size() > n) n += co_await step();
    string_view done = s->name.as_string_view();                         // expect: V3: in the body of a do
    do {
        n += done.size();
        co_await step();
    } while (n < 4);
    for (int i = 0; i < 2; ++i) {
        string_view each = s->name.as_string_view();                     // expect: none: made anew in each turn
        n += each.size();
        co_await step();
    }
    for (string_view init = s->name.as_string_view(); n < 9; ++n) {     // expect: V3: the init statement's, alive through every turn
        n += init.size();
        co_await step();
    }
    string_view before = s->name.as_string_view();                       // expect: none: used before the co_await alone
    n += before.size();
    co_await step();
    string_view outside = s->name.as_string_view();                      // expect: none: used before a loop that awaits
    n += outside.size();
    for (int i = 0; i < 2; ++i) co_await step();
    co_return n;
}

namespace sgcl::fixture {
    async::task<size_t> awaiting::async_count(string_view text) {
        co_await step();
        co_return text.size();
    }

    async::task<size_t> awaiting::async_sum(span<const int> data) {
        co_await step();
        co_return data.size();
    }

    async::task<size_t> awaiting::async_owned(string text) {
        co_await step();
        co_return text.size();
    }

    async::task<size_t> awaiting::async_entry(string_view text) {
        return co_count(string(text));
    }
}
