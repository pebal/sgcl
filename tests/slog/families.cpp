//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// slog's family and its value (DESIGN 783, MIXINS.md §9): who declares
// slog::family::handler and who is refused (a type with handle() and no line,
// a lambda that answers something, io's writer); slog::handler made from every
// form — a handle of slog (its state), a tracked_ptr, a root_ptr, a unique_ptr
// temporary, a temporary of the program's, a lambda through family_traits, a
// vendor's type through its own specialization — and refused an lvalue of a
// plain object; every operation through the value on each; kept in a managed
// object past a collection; a cycle through it collected; one managed object
// per binding of a temporary or a callable, none for a handle or a pointer;
// the destructor zeroing the object word (RULES 3.5).
#include <tests/types.h>
#include <sgcl/core/collector.h>
#include <sgcl/core/req.h>
#include <sgcl/io.h>
#include <sgcl/slog.h>
#include <tests/slog/common.h>

#include <cstring>
#include <new>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <typeinfo>
#include <utility>

namespace {
    using HF = slog::family::handler;

    // A handler of the program's with the line: handle and enabled
    struct Counter {
        using families = sgcl::families<HF>;
        int* seen;
        slog::level least = slog::level::debug;

        void handle(const slog::record&) const {
            ++*seen;
        }

        bool enabled(slog::level l) const {
            return int(l) >= int(least);
        }
    };

    // The contract alone: handle, no enabled (every level)
    struct MinHandler {
        using families = sgcl::families<HF>;
        int* seen;

        void handle(const slog::record&) const {
            ++*seen;
        }
    };

    // The methods and no line: refused (nominal)
    struct LookAlike {
        void handle(const slog::record&) const {}
    };

    // The line and no handle: refused (the contract)
    struct Liar {
        using families = sgcl::families<HF>;
        void log(const slog::record&) const {}
    };

    // A function object of a handler's shape: a member through family_traits
    struct Callback {
        int* seen;

        void operator()(const slog::record&) const {
            ++*seen;
        }
    };

    // The managed object that keeps a handler past the call, and the cycle
    struct Holder {
        slog::handler log;
    };

    struct BackHandler {
        using families = sgcl::families<HF>;
        tracked_ptr<Holder> back;

        void handle(const slog::record&) const {}
    };

    // A handler no other test binds: the managed object of its binding is
    // the only one of its type in the process
    struct OnlyHereHandler {
        using families = sgcl::families<HF>;

        void handle(const slog::record&) const {}
    };

    // The live objects of one type after a full cycle, by the type's name
    // (RULES §7: types compared by name); a type that only this test makes
    // counts the test's own objects whatever other tests' garbage does
    size_t live_of(const std::type_info& t) {
        size_t n = 0;
        for (auto& s : collector::get_type_statistics()) {
            if (s.type && !s.buffers && std::string_view(s.type->name()) == std::string_view(t.name())) {
                n += s.live_objects;
            }
        }
        return n;
    }
}

// A vendor's type the program cannot change, under another name
namespace vendor {
    struct sink {
        int* written;

        void put(const slog::record&) {
            ++*written;
        }
    };
}

template<>
struct sgcl::family_traits<vendor::sink> {
    using families = sgcl::families<slog::family::handler>;

    static void handle(vendor::sink& s, const slog::record& r) {
        s.put(r);
    }
};

// ---------------------------------------------------------------- membership
namespace {
    auto lambda = [](const slog::record&) {};
    auto answering = [](const slog::record&) { return true; };
    using Lambda = decltype(lambda);
    using Answering = decltype(answering);
}

static_assert(req::declares<slog::memory, HF>);
static_assert(req::declares<slog::os_log_handler, HF>);
static_assert(req::declares<slog::syslog, HF>);
static_assert(req::declares<slog::journald, HF>);
static_assert(req::declares<slog::handler, HF>);   // the value is a handler itself
static_assert(req::declares<Counter, HF>);
static_assert(req::declares<MinHandler, HF>);
static_assert(req::declares<Lambda, HF>);
static_assert(req::declares<Callback, HF>);
static_assert(req::declares<vendor::sink, HF>);
static_assert(!req::declares<LookAlike, HF>);       // the methods and no line
static_assert(!req::declares<Liar, HF>);            // the line and no handle
static_assert(!req::declares<Answering, HF>);       // a callable that answers is not a handler's shape
static_assert(!req::declares<io::writer, HF>);
static_assert(!req::declares<io::buffer, HF>);
static_assert(!req::declares<int, HF>);

// the handles of slog are one word on their state (atomic<H>, atomic_ref<H>)
static_assert(req::handle<slog::memory>);
static_assert(req::handle<slog::os_log_handler>);
static_assert(req::handle<slog::syslog>);
static_assert(req::handle<slog::journald>);

// the value: three words, copied, not trivially destructible (its destructor
// zeroes the object word)
static_assert(sizeof(slog::handler) == 3 * sizeof(void*));
static_assert(!std::is_trivially_destructible_v<slog::handler>);

// what a value is made from, and what it refuses
static_assert(std::is_nothrow_constructible_v<slog::handler, const slog::memory&>);
static_assert(std::is_nothrow_constructible_v<slog::handler, slog::memory&>);
static_assert(std::is_nothrow_constructible_v<slog::handler, slog::memory&&>);
static_assert(std::is_nothrow_constructible_v<slog::handler, const slog::syslog&>);
static_assert(std::is_nothrow_constructible_v<slog::handler, const slog::journald&>);
static_assert(std::is_nothrow_constructible_v<slog::handler, const slog::os_log_handler&>);
static_assert(std::is_nothrow_constructible_v<slog::handler, const tracked_ptr<Counter>&>);
static_assert(std::is_nothrow_constructible_v<slog::handler, const tracked_ptr<const Counter>&>);
static_assert(std::is_nothrow_constructible_v<slog::handler, const root_ptr<Counter>&>);
static_assert(std::is_nothrow_constructible_v<slog::handler, sgcl::unique_ptr<Counter>&&>);
static_assert(std::is_constructible_v<slog::handler, Counter&&>);
static_assert(std::is_constructible_v<slog::handler, Lambda&&>);
static_assert(std::is_constructible_v<slog::handler, Callback&&>);
static_assert(std::is_constructible_v<slog::handler, vendor::sink&&>);
static_assert(std::is_nothrow_copy_constructible_v<slog::handler>);
static_assert(std::is_nothrow_constructible_v<slog::handler, slog::handler&>);   // a value lvalue is copied, never refused
static_assert(!std::is_constructible_v<slog::handler, Counter&>);                   // an lvalue of a plain object
static_assert(!std::is_constructible_v<slog::handler, const Counter&>);
static_assert(!std::is_constructible_v<slog::handler, Lambda&>);
static_assert(!std::is_constructible_v<slog::handler, vendor::sink&>);
static_assert(!std::is_constructible_v<slog::handler, sgcl::unique_ptr<Counter>&>);  // an lvalue unique_ptr
static_assert(!std::is_constructible_v<slog::handler, Counter*>);                    // a raw pointer
static_assert(!std::is_constructible_v<slog::handler, LookAlike&&>);                 // no line
static_assert(!std::is_constructible_v<slog::handler, const tracked_ptr<LookAlike>&>);
static_assert(!std::is_constructible_v<slog::handler, Answering&&>);
static_assert(!std::is_constructible_v<slog::handler, int>);
static_assert(!std::is_constructible_v<slog::handler, const io::writer&>);

namespace {
    // Every operation of the family through the form the library uses, the
    // value: handle and enabled
    void through_the_value(const slog::handler& h, slog::level asked, bool enabled) {
        EXPECT_TRUE(bool(h));
        EXPECT_EQ(h.enabled(asked), enabled);
        h.handle(slog::record());
    }
}

// ---------------------------------------------------------------- what a value is made from
TEST(SlogFamilies_Tests, AHandlerFromEveryForm) {
    // a handle of slog: its state bound, every value of it the same object
    slog::memory kept;
    through_the_value(slog::handler(kept), slog::level::debug, true);
    through_the_value(slog::handler(slog::memory(kept)), slog::level::debug, true);
    EXPECT_EQ(kept.size(), 2u);
    EXPECT_TRUE(slog::handler(kept) == slog::handler(slog::memory(kept)));
    slog::os_log_handler o("com.sgcl.tests", "families");
    EXPECT_EQ(slog::handler(o).enabled(slog::level::error), o.enabled(slog::level::error));
    io::buffer out;
    slog::syslog s(io::writer(out), {.app_name = "fam", .hostname = "h"});
    through_the_value(slog::handler(s), slog::level::info, true);
    EXPECT_NE(slog_test::text_of(out).find(" h fam "), std::string::npos);

    // a tracked_ptr, a root_ptr, a unique_ptr temporary: the object held
    int seen = 0;
    tracked_ptr<Counter> c = make_tracked<Counter>(Counter{&seen, slog::level::warn});
    through_the_value(slog::handler(c), slog::level::info, false);
    through_the_value(slog::handler(c), slog::level::error, true);
    root_ptr<Counter> r(make_tracked<Counter>(Counter{&seen}));
    through_the_value(slog::handler(r), slog::level::debug, true);
    through_the_value(slog::handler(make_tracked<Counter>(Counter{&seen})), slog::level::debug, true);
    tracked_ptr<const Counter> cc = c;
    through_the_value(slog::handler(cc), slog::level::warn, true);
    EXPECT_TRUE(slog::handler(c) == slog::handler(cc));
    EXPECT_EQ(seen, 5);

    // a temporary of the program's, a function object, a lambda, a vendor's
    // type: copied into a managed object of its own
    seen = 0;
    through_the_value(slog::handler(Counter{&seen}), slog::level(-8), false);
    through_the_value(slog::handler(MinHandler{&seen}), slog::level(-8), true);   // no enabled: every level
    through_the_value(slog::handler(Callback{&seen}), slog::level(-8), true);
    int calls = 0;
    through_the_value(slog::handler([&calls](const slog::record&) { ++calls; }), slog::level(-8), true);
    int written = 0;
    through_the_value(slog::handler(vendor::sink{&written}), slog::level(-8), true);
    EXPECT_EQ(seen, 3);
    EXPECT_EQ(calls, 1);
    EXPECT_EQ(written, 1);
    EXPECT_FALSE(slog::handler(Counter{&seen}) == slog::handler(Counter{&seen}));   // two objects of their own

    // a null pointer, an empty unique_ptr: an empty handler (DESIGN 781)
    EXPECT_FALSE(bool(slog::handler(tracked_ptr<Counter>())));
    EXPECT_FALSE(bool(slog::handler(root_ptr<Counter>())));
    EXPECT_FALSE(bool(slog::handler(sgcl::unique_ptr<Counter>())));
    EXPECT_THROW(slog::handler(tracked_ptr<Counter>()).handle(slog::record()), std::logic_error);
}

// A logger over each form: the records reach the handler, its enabled asked
TEST(SlogFamilies_Tests, ALoggerOverEachForm) {
    int seen = 0;
    tracked_ptr<Counter> c = make_tracked<Counter>(Counter{&seen, slog::level::info});
    slog::logger(c, slog::level::debug).debug("not enabled by the handler");
    slog::logger(c).info("one");
    slog::logger(Counter{&seen}).info("two");
    slog::logger(make_tracked<MinHandler>(MinHandler{&seen})).info("three");
    std::string last;
    slog::logger([&last](const slog::record& r) { last.assign(r.message().data(), r.message().size()); }).warn("four", "k", 1);
    EXPECT_EQ(seen, 3);
    EXPECT_EQ(last, "four");
    slog::memory kept;
    slog::logger(slog::handler(slog::handler(kept))).info("a handler of a handler");
    EXPECT_EQ(kept.size(), 1u);
    // what a handler throws reaches the caller
    auto lg = slog::logger([](const slog::record&) { throw std::runtime_error("the lambda threw"); });
    EXPECT_THROW(lg.info("m"), std::runtime_error);
}

// ---------------------------------------------------------------- kept past the call, and a cycle collected (DoD 10)
TEST(SlogFamilies_Tests, AHandlerKeepsItsObjectPastTheCallAndACycleIsCollected) {
    tracked_ptr<Holder> h;
    slog::memory reader;
    int seen = 0;
    off_frame([&] {
        slog::memory m;
        reader = m;
        h = make_tracked<Holder>(Holder{.log = slog::handler(m)});
    });
    collector::force_collect(true);
    off_frame([&] {
        h->log.handle(slog::record());
        h->log = slog::handler(Counter{&seen});
    });
    collector::force_collect(true);
    off_frame([&] {
        h->log.handle(slog::record());
    });
    EXPECT_EQ(reader.size(), 1u);
    EXPECT_EQ(seen, 1);

    // a cycle: the program's object holds the value, the value's object holds
    // the program's object; nothing of either survives. Watched by weak
    // pointers to the cycle's own objects, not by the process's live count,
    // which other tests' garbage dying meanwhile moves (DESIGN 947 point 4:
    // 5896 against 5899 in the net test of this form)
    weak_ptr<Holder> holder_gone;
    weak_ptr<BackHandler> handler_gone;
    off_frame([&] {
        h = nullptr;
        tracked_ptr<Holder> holder = make_tracked<Holder>();
        tracked_ptr<BackHandler> b = make_tracked<BackHandler>();
        b->back = holder;
        holder->log = slog::handler(b);
        holder->log.handle(slog::record());
        holder_gone = holder;
        handler_gone = b;
    });
    collector::force_collect(true);
    EXPECT_TRUE(holder_gone.expired());
    EXPECT_TRUE(handler_gone.expired());

    // a binding of a temporary or a callable is one managed object, the
    // copy's (io/detail/bind.h: its only allocation, a Boxed of the type);
    // of a handle or a tracked_ptr none. Counted by the types of the
    // test's own: a lambda's and OnlyHereHandler, which nothing else makes,
    // and the boxes a handle or a pointer would need were they copied
    auto callable = [](const slog::record&) {};
    using CallableBox = io::detail::Boxed<decltype(callable)>;
    using HandlerBox = io::detail::Boxed<OnlyHereHandler>;
    using CounterBox = io::detail::Boxed<Counter>;
    using MemoryBox = io::detail::Boxed<slog::memory>;
    ASSERT_EQ(live_of(typeid(CallableBox)), 0u);
    ASSERT_EQ(live_of(typeid(HandlerBox)), 0u);
    off_frame([&] {
        slog::handler a(decltype(callable){callable});   // a copy of the lambda, a temporary
        slog::handler b(OnlyHereHandler{});
        EXPECT_EQ(live_of(typeid(CallableBox)), 1u);
        EXPECT_EQ(live_of(typeid(HandlerBox)), 1u);
        EXPECT_TRUE(a && b);                             // both used past the counts: held by this frame for them
    });
    off_frame([&] {
        tracked_ptr<Counter> p = make_tracked<Counter>(Counter{&seen});
        slog::memory m;
        const size_t counters = live_of(typeid(CounterBox));
        const size_t memories = live_of(typeid(MemoryBox));
        slog::handler a(p);
        slog::handler b(a);
        slog::handler c(m);
        EXPECT_LE(live_of(typeid(CounterBox)), counters);   // the object held, none made (other tests' garbage may only go)
        EXPECT_LE(live_of(typeid(MemoryBox)), memories);    // the handle's state bound, none made
        EXPECT_TRUE(a == b && bool(c));                    // used past the counts
    });
}

// ---------------------------------------------------------------- the destructor zeroes the object word (RULES 3.5)
// A handler destroyed in a slot the collector still reads (a dead frame, a
// field of a managed object reset) must root nothing: its object word is
// zeroed by the destructor. Looked at through the raw storage. Fails on
// 2983263e5: slog::handler had no destructor (DESIGN 734 named the defect)
TEST(SlogFamilies_Tests, TheDestructorZeroesTheObjectWord) {
    auto word_after_death = [](const slog::handler& x) {
        alignas(slog::handler) unsigned char room[sizeof(slog::handler)];
        slog::handler* v = new (room) slog::handler(x);
        void* alive = nullptr;
        std::memcpy(&alive, room + sizeof(void*), sizeof alive);
        v->~handler();
        void* dead = nullptr;
        std::memcpy(&dead, room + sizeof(void*), sizeof dead);
        EXPECT_NE(alive, nullptr);
        EXPECT_EQ(dead, nullptr);
    };
    slog::memory m;
    int seen = 0;
    word_after_death(slog::handler(m));
    word_after_death(slog::handler(make_tracked<Counter>(Counter{&seen})));
    word_after_death(slog::handler([](const slog::record&) {}));
}

// ---------------------------------------------------------------- a moved-from value, a default one
TEST(SlogFamilies_Tests, MovedFromAndDefault) {
    slog::memory m;
    slog::handler a(m);
    slog::handler b(std::move(a));
    EXPECT_TRUE(bool(b));
    EXPECT_TRUE(bool(a));   // a move copies the three words: the moved-from value is the same handler
    EXPECT_TRUE(a == b);
    slog::handler e;
    EXPECT_FALSE(bool(e));
    EXPECT_TRUE(e == slog::handler());
    EXPECT_THROW((void)e.enabled(slog::level::info), std::logic_error);
    e = b;
    e.handle(slog::record());
    EXPECT_EQ(m.size(), 1u);
}
