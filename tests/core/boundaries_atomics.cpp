//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The boundaries of atomic and atomic_ref (DESIGN 408): of a tracked_ptr
// and of a handle (string). A null and a default atomic at every member;
// the value it holds as the argument of its own operations (a store of
// its own load, a compare-exchange expecting and storing the same, an
// atomic_ref whose expected pointer is the referenced word itself); an
// empty unique_ptr; a wait that must not block; threads together at the
// one compare-exchange that can win. The value stored taken by reference
// and read once, at the call (DESIGN 1137): the signatures, the forms of
// the argument each overload takes or refuses, the source being the very
// word, the expected value, a temporary, a converted pointer, a root, a
// moved-from and a null pointer, a source the store itself unlinks. No
// store takes a unique_ptr as such (DESIGN 1377): every form that takes one
// stores it as the tracked_ptr it converts to.
#include <tests/types.h>

#include <atomic>
#include <concepts>
#include <thread>
#include <utility>
#include <vector>

TEST(AtomicBoundaries_Tests, TrackedNullAtEveryMember) {
    atomic<tracked_ptr<Int>> a;
    EXPECT_FALSE(a.load());
    EXPECT_FALSE(tracked_ptr<Int>(a));
    EXPECT_TRUE(a.is_lock_free());
    EXPECT_FALSE(a.exchange(nullptr));
    EXPECT_FALSE(a.exchange(tracked_ptr<Int>()));
    tracked_ptr<Int> e;
    EXPECT_TRUE(a.compare_exchange_strong(e, nullptr));   // null expected, null there
    EXPECT_TRUE(a.compare_exchange_strong(e, tracked_ptr<Int>()));
    EXPECT_TRUE(a.compare_exchange_strong(e, nullptr, std::memory_order_acq_rel, std::memory_order_acquire));
    while (!a.compare_exchange_weak(e, nullptr)) {
        EXPECT_FALSE(e);
    }
    a.store(unique_ptr<Int>());   // an empty owner: null stored
    EXPECT_FALSE(a.load());
    a = unique_ptr<Int>();
    EXPECT_FALSE(a.load());
    a.wait(make_tracked<Int>(1));   // the word is not that pointer: returns at once
    a.notify_one();
    a.notify_all();
    atomic<tracked_ptr<Int>> n(nullptr);
    EXPECT_FALSE(n.load());
    atomic<tracked_ptr<Int>> u(unique_ptr<Int>{});
    EXPECT_FALSE(u.load());
    atomic<tracked_ptr<Int>> t(tracked_ptr<Int>{});
    EXPECT_FALSE(t.load());
    EXPECT_EQ(a = nullptr, nullptr);
}

TEST(AtomicBoundaries_Tests, TrackedItsOwnValueAsTheArgument) {
    atomic<tracked_ptr<Int>> a(make_tracked<Int>(4));
    tracked_ptr<Int> p = a.load();
    a.store(a.load());
    EXPECT_EQ(a.load(), p);
    a = a.load();
    EXPECT_EQ(a.load(), p);
    EXPECT_EQ(a.exchange(a.load()), p);
    EXPECT_EQ(a.load(), p);
    tracked_ptr<Int> e = p;
    EXPECT_TRUE(a.compare_exchange_strong(e, e));   // expected and desired the same pointer
    EXPECT_EQ(a.load(), p);
    EXPECT_EQ(e, p);
    tracked_ptr<Int> other = make_tracked<Int>(5);
    tracked_ptr<Int> stale = other;
    EXPECT_FALSE(a.compare_exchange_strong(stale, stale));   // fails: stale is set to the word
    EXPECT_EQ(stale, p);
    EXPECT_EQ(a.load(), p);
    tracked_ptr<Int> null_expected;
    EXPECT_FALSE(a.compare_exchange_strong(null_expected, nullptr));
    EXPECT_EQ(null_expected, p);
    a.wait(nullptr);   // the word is not null: returns at once
    collector::force_collect(true);
    EXPECT_EQ(*a.load(), 4);
    EXPECT_EQ(*p, 4);
}

TEST(AtomicBoundaries_Tests, TrackedSwappedForUniqueAndBack) {
    atomic<tracked_ptr<Int>> a;
    auto u = make_tracked<Int>(9);
    Int* raw = u.get();
    a.store(std::move(u));
    EXPECT_FALSE(u);
    EXPECT_EQ(a.load().get(), raw);
    a = make_tracked<Int>(10);   // the previous object is the collector's now
    EXPECT_EQ(*a.load(), 10);
    collector::force_collect(true);
    EXPECT_EQ(*a.load(), 10);
}

TEST(AtomicBoundaries_Tests, TrackedThreadsAtTheOneExchangeThatWins) {
    constexpr int threads = 8;
    atomic<tracked_ptr<int>> a;   // int, not Int: Int's counter is a plain static
    std::atomic<int> winners{0};
    std::atomic<int> ready{0};
    std::vector<std::thread> ts;
    for (int i = 0; i < threads; ++i) {
        ts.emplace_back([&, i] {
            ++ready;
            while (ready.load() < threads) {}
            tracked_ptr<int> e;
            if (a.compare_exchange_strong(e, make_tracked<int>(i))) {
                ++winners;
            } else {
                EXPECT_TRUE(e);   // the loser holds the winner's pointer
            }
        });
    }
    for (auto& t : ts) {
        t.join();
    }
    EXPECT_EQ(winners.load(), 1);
    EXPECT_TRUE(a.load());
}

TEST(AtomicBoundaries_Tests, TrackedWaitWokenByAStore) {
    atomic<tracked_ptr<Int>> a;
    std::thread waiter([&] {
        a.wait(nullptr);
        EXPECT_TRUE(a.load());
    });
    a.store(make_tracked<Int>(1));
    a.notify_all();
    waiter.join();
}

TEST(AtomicBoundaries_Tests, RefOverItsOwnWordAsTheArgument) {
    tracked_ptr<Int> word = make_tracked<Int>(3);
    tracked_ptr<Int> p = word;
    atomic_ref<tracked_ptr<Int>> r(word);
    EXPECT_TRUE(r.compare_exchange_strong(word, word));   // expected is the word itself: equal
    EXPECT_EQ(word, p);
    EXPECT_TRUE(r.compare_exchange_strong(word, nullptr));   // expected is the word, replaced
    EXPECT_FALSE(word);
    tracked_ptr<Int> e = p;
    EXPECT_FALSE(r.compare_exchange_strong(e, p));
    EXPECT_FALSE(e);
    r.store(p);
    r.store(r.load());
    r = word;   // the referenced word assigned to itself
    EXPECT_EQ(word, p);
    EXPECT_EQ(r.exchange(word), p);
    EXPECT_EQ(word, p);
    atomic_ref<tracked_ptr<Int>> copy(r);
    EXPECT_EQ(&copy.ref, &word);
    EXPECT_EQ(copy.load(), p);
    tracked_ptr<Int> null_word;
    atomic_ref<tracked_ptr<Int>> over_null(null_word);
    EXPECT_FALSE(over_null.load());
    over_null.wait(p);
    over_null = unique_ptr<Int>();
    EXPECT_FALSE(null_word);
}

TEST(AtomicBoundaries_Tests, RefOverARootAndARootedMember) {
    root_ptr<Int> root = make_tracked<Int>(1);
    atomic_ref<tracked_ptr<Int>> r(root.ptr());
    r.store(make_tracked<Int>(2));
    collector::force_collect(true);
    EXPECT_EQ(*root, 2);
    r = nullptr;
    EXPECT_FALSE(root);
}

TEST(AtomicBoundaries_Tests, HandleDefaultAndEmpty) {
    atomic<string> a;
    EXPECT_TRUE(a.load().empty());
    EXPECT_TRUE(string(a).empty());
    EXPECT_TRUE(a.is_lock_free());
    string e;
    EXPECT_TRUE(a.compare_exchange_strong(e, string()));   // a default string expected, one there
    string empty_made = "";
    string expected;
    EXPECT_TRUE(a.compare_exchange_strong(expected, empty_made));
    EXPECT_EQ(a.load(), "");
    EXPECT_TRUE(a.exchange(string()).empty());
    a.wait(string("x"));   // not that object: returns at once
    a.notify_one();
    a.notify_all();
    atomic<string> from_default(string{});
    EXPECT_TRUE(from_default.load().empty());
}

TEST(AtomicBoundaries_Tests, HandleItsOwnValueAsTheArgument) {
    atomic<string> a(string("abc"));
    string s = a.load();
    a.store(a.load());
    EXPECT_EQ(a.load(), "abc");
    a = a.load();
    EXPECT_EQ(a.exchange(a.load()), "abc");
    string e = a.load();
    EXPECT_TRUE(a.compare_exchange_strong(e, e));   // the same object expected and stored
    string equal_but_other = string("ab") + "c";
    EXPECT_FALSE(a.compare_exchange_strong(equal_but_other, string("x")));   // identity, not contents
    EXPECT_EQ(equal_but_other, "abc");
    EXPECT_TRUE(a.compare_exchange_strong(equal_but_other, string("x")));    // now the object loaded
    EXPECT_EQ(a.load(), "x");
    string moved = std::move(s);   // a string moved from is another handle of the same object
    EXPECT_EQ(s, "abc");
    a.store(s);
    string s2 = s;
    EXPECT_TRUE(a.compare_exchange_strong(s2, moved));   // the same object through the moved-from one
    collector::force_collect(true);
    EXPECT_EQ(a.load(), "abc");
}

TEST(AtomicBoundaries_Tests, HandleRefOverItsOwnWord) {
    string word = "w";
    atomic_ref<string> r(word);
    EXPECT_TRUE(r.compare_exchange_strong(word, word));
    EXPECT_EQ(word, "w");
    EXPECT_TRUE(r.compare_exchange_strong(word, string("v")));
    EXPECT_EQ(word, "v");
    r = word;
    EXPECT_EQ(r.exchange(word), "v");
    atomic_ref<string> copy(r);
    EXPECT_EQ(&copy.ref, &word);
    string empty;
    atomic_ref<string> over_empty(empty);
    EXPECT_TRUE(over_empty.load().empty());
    over_empty.wait(word);
    over_empty.store(word);
    EXPECT_EQ(empty, "v");
}

TEST(AtomicBoundaries_Tests, PlainValuesAtTheirLimits) {
    atomic<int64_t> i(INT64_MAX);
    EXPECT_EQ(i.fetch_add(1), INT64_MAX);   // wraps as std::atomic does: two's complement, no UB
    EXPECT_EQ(i.load(), INT64_MIN);
    atomic<uint64_t> u(0);
    EXPECT_EQ(u.fetch_sub(1), 0u);
    EXPECT_EQ(u.load(), UINT64_MAX);
    int64_t x = INT64_MIN;
    atomic_ref<int64_t> r(x);
    EXPECT_EQ(r.fetch_sub(1), INT64_MIN);
    EXPECT_EQ(x, INT64_MAX);
    int64_t e = INT64_MAX;
    EXPECT_TRUE(r.compare_exchange_strong(e, e));
}

// DESIGN 1137: the operations take the value they store, exchange in or
// compare against as `const tracked_ptr<T>&` (by value before it), and the
// expected value as `tracked_ptr<T>&`; atomic_ref the same
namespace {
    template<class A, class V>
    concept TakesTheValueByReference = requires {
        static_cast<void (A::*)(const V&, std::memory_order) noexcept>(&A::store);
        static_cast<V (A::*)(const V&, std::memory_order) noexcept>(&A::exchange);
        static_cast<bool (A::*)(V&, const V&, std::memory_order) noexcept>(&A::compare_exchange_strong);
        static_cast<bool (A::*)(V&, const V&, std::memory_order, std::memory_order) noexcept>(&A::compare_exchange_strong);
        static_cast<bool (A::*)(V&, const V&, std::memory_order) noexcept>(&A::compare_exchange_weak);
        static_cast<bool (A::*)(V&, const V&, std::memory_order, std::memory_order) noexcept>(&A::compare_exchange_weak);
        static_cast<void (A::*)(const V&, std::memory_order) const noexcept>(&A::wait);
        static_cast<V (A::*)(const V&) noexcept>(&A::operator=);
    };

    template<class A, class V>
    concept TakesTheValueByValue = requires {
        static_cast<void (A::*)(V, std::memory_order) noexcept>(&A::store);
    } || requires {
        static_cast<V (A::*)(V, std::memory_order) noexcept>(&A::exchange);
    } || requires {
        static_cast<bool (A::*)(V&, V, std::memory_order) noexcept>(&A::compare_exchange_strong);
    } || requires {
        static_cast<void (A::*)(V, std::memory_order) const noexcept>(&A::wait);
    } || requires {
        static_cast<V (A::*)(V) noexcept>(&A::operator=);
    };

    using AtomicInt = atomic<tracked_ptr<Int>>;
    using RefInt = atomic_ref<tracked_ptr<Int>>;

    static_assert(TakesTheValueByReference<AtomicInt, tracked_ptr<Int>>);
    static_assert(TakesTheValueByReference<RefInt, tracked_ptr<Int>>);
    static_assert(!TakesTheValueByValue<AtomicInt, tracked_ptr<Int>>);
    static_assert(!TakesTheValueByValue<RefInt, tracked_ptr<Int>>);
    static_assert(std::is_nothrow_constructible_v<AtomicInt, const tracked_ptr<Int>&>);

    // The argument forms: what each operation takes, and what it refuses
    template<class A, class Arg>
    concept StoresIt = requires(A& a, Arg&& x) { a.store(std::forward<Arg>(x)); };
    template<class A, class Arg>
    concept ExchangesIt = requires(A& a, Arg&& x) { a.exchange(std::forward<Arg>(x)); };
    template<class A, class Arg>
    concept ComparesAndExchangesIt = requires(A& a, tracked_ptr<Int>& e, Arg&& x) {
        a.compare_exchange_strong(e, std::forward<Arg>(x));
        a.compare_exchange_weak(e, std::forward<Arg>(x), std::memory_order_acq_rel, std::memory_order_acquire);
    };
    template<class A, class Arg>
    concept AssignsIt = requires(A& a, Arg&& x) { a = std::forward<Arg>(x); };

    template<class A, class Arg>
    concept TakesIt = StoresIt<A, Arg> && ExchangesIt<A, Arg> && ComparesAndExchangesIt<A, Arg> && AssignsIt<A, Arg>;

    struct Derived : Int {};

    template<class A>
    constexpr bool takes_every_form() {
        static_assert(TakesIt<A, std::nullptr_t>);
        static_assert(TakesIt<A, tracked_ptr<Int>&>);
        static_assert(TakesIt<A, const tracked_ptr<Int>&>);
        static_assert(TakesIt<A, tracked_ptr<Int>&&>);
        static_assert(TakesIt<A, tracked_ptr<Int>>);
        static_assert(TakesIt<A, tracked_ptr<Derived>&>);
        static_assert(TakesIt<A, const tracked_ptr<Derived>&>);
        static_assert(TakesIt<A, tracked_ptr<Derived>>);
        static_assert(TakesIt<A, root_ptr<Int>&>);
        static_assert(TakesIt<A, const root_ptr<Int>&>);
        static_assert(StoresIt<A, unique_ptr<Int>> && AssignsIt<A, unique_ptr<Int>>);
        static_assert(ExchangesIt<A, unique_ptr<Int>> && ComparesAndExchangesIt<A, unique_ptr<Int>>);   // through a tracked_ptr made of it
        static_assert(!StoresIt<A, unique_ptr<Int>&> && !AssignsIt<A, unique_ptr<Int>&>);   // an owner is moved in, never copied
        static_assert(!ExchangesIt<A, unique_ptr<Int>&> && !ComparesAndExchangesIt<A, unique_ptr<Int>&>);
        static_assert(!StoresIt<A, Int*> && !ExchangesIt<A, Int*> && !ComparesAndExchangesIt<A, Int*> && !AssignsIt<A, Int*>);
        static_assert(!StoresIt<A, tracked_ptr<const Int>&> && !ExchangesIt<A, tracked_ptr<const Int>&>);   // const dropped: refused
        return true;
    }

    static_assert(takes_every_form<AtomicInt>());
    static_assert(takes_every_form<RefInt>());

    // DESIGN 1377: no store takes a unique_ptr as such. The cast selects an
    // overload of exactly that type: the old header's
    // store(unique_ptr<T>&&, memory_order), which released the object on
    // the shared word itself. Evaluated by the test below, not asserted,
    // so that the old header compiles and the test fails there.
    template<class A, class T>
    concept StoresAUniquePtrAsSuch = requires {
        static_cast<void (A::*)(unique_ptr<T>&&, std::memory_order) noexcept>(&A::store);
    };

    // The forms that take a unique_ptr all compile, through the tracked_ptr
    // it converts to (the store, the assignment) or on the atomic's own
    // word (the constructor), on both headers
    static_assert(StoresIt<AtomicInt, unique_ptr<Int>> && AssignsIt<AtomicInt, unique_ptr<Int>>);
    static_assert(StoresIt<RefInt, unique_ptr<Int>> && AssignsIt<RefInt, unique_ptr<Int>>);
    static_assert(std::is_nothrow_constructible_v<AtomicInt, unique_ptr<Int>&&>);
    static_assert(noexcept(std::declval<AtomicInt&>().store(std::declval<unique_ptr<Int>>())));
    static_assert(noexcept(std::declval<RefInt&>().store(std::declval<unique_ptr<Int>>())));

    // The store of a new object of a derived type: one conversion, to the
    // tracked_ptr overload (the old header had two, and the call was
    // ambiguous). Called only where it compiles, so the old header builds
    template<class A>
    bool store_a_new_derived(A& a) {
        if constexpr (StoresIt<A, unique_ptr<Derived>>) {
            a.store(make_tracked<Derived>());
            return true;
        } else {
            return false;
        }
    }
}

TEST(AtomicBoundaries_Tests, NoStoreTakesAUniquePtrAsSuch) {
    EXPECT_FALSE((StoresAUniquePtrAsSuch<AtomicInt, Int>));
    EXPECT_FALSE((StoresAUniquePtrAsSuch<RefInt, Int>));

    // every form that takes a unique_ptr stores its object, released, and
    // an empty one stores null
    atomic<tracked_ptr<Int>> a(make_tracked<Int>(1));
    EXPECT_EQ(*a.load(), 1);
    EXPECT_FALSE(detail::Page::is_unique(a.load().get()));
    a.store(make_tracked<Int>(2), std::memory_order_release);
    EXPECT_EQ(*a.load(), 2);
    EXPECT_FALSE(detail::Page::is_unique(a.load().get()));
    a = make_tracked<Int>(3);
    EXPECT_EQ(*a.load(), 3);
    EXPECT_FALSE(detail::Page::is_unique(a.load().get()));
    tracked_ptr<Int> word;
    atomic_ref r(word);
    r.store(make_tracked<Int>(4), std::memory_order_release);
    EXPECT_EQ(*r.load(), 4);
    EXPECT_FALSE(detail::Page::is_unique(word.get()));
    r = make_tracked<Int>(5);
    EXPECT_EQ(*word, 5);
    EXPECT_FALSE(detail::Page::is_unique(word.get()));
    unique_ptr<Int> u = make_tracked<Int>(6);
    a.store(std::move(u));
    EXPECT_FALSE(u);   // moved in: the owner is empty after
    EXPECT_EQ(*a.load(), 6);
    a.store(unique_ptr<Int>(), std::memory_order_relaxed);
    EXPECT_FALSE(a.load());

    EXPECT_TRUE(store_a_new_derived(a));
    EXPECT_TRUE(a.load());
    EXPECT_TRUE(store_a_new_derived(r));
    EXPECT_TRUE(word);
}

// A literal null, 0 and {} reach the null overloads, as they did by value
TEST(AtomicBoundaries_Tests, TrackedNullSpellingsByReference) {
    atomic<tracked_ptr<Int>> a(make_tracked<Int>(1));
    a.store(nullptr);
    EXPECT_FALSE(a.load());
    a.store(make_tracked<Int>(2));
    a.store(0);
    EXPECT_FALSE(a.load());
    a.store(make_tracked<Int>(3));
    a.store({});
    EXPECT_FALSE(a.load());
    a = make_tracked<Int>(4);
    EXPECT_EQ(*a.exchange(0), 4);
    tracked_ptr<Int> e;
    EXPECT_TRUE(a.compare_exchange_strong(e, make_tracked<Int>(5)));   // a unique_ptr through a tracked_ptr made of it
    e = a.load();
    EXPECT_TRUE(a.compare_exchange_strong(e, {}));
    EXPECT_FALSE(a.load());
}

// The source is the word an atomic_ref views: the value read at the call
// is stored, and an exchange returns that same value held
TEST(AtomicBoundaries_Tests, RefTheSourceIsTheWordItself) {
    tracked_ptr<Int> word = make_tracked<Int>(6);
    tracked_ptr<Int> p = word;
    atomic_ref<tracked_ptr<Int>> r(word);
    r.store(word);
    EXPECT_EQ(word, p);
    tracked_ptr<Int> old = r.exchange(word);
    EXPECT_EQ(old, p);
    EXPECT_EQ(word, p);
    tracked_ptr<Int> e = p;
    EXPECT_TRUE(r.compare_exchange_weak(e, word, std::memory_order_acq_rel, std::memory_order_acquire) || e == p);
    EXPECT_EQ(word, p);
    EXPECT_EQ(r = word, p);
    r.wait(nullptr);   // not null: returns at once
    collector::force_collect(true);
    EXPECT_EQ(*word, 6);
}

// A source the store itself unlinks: the head's next stored over the head,
// whose node nothing else holds; the value is read before the word is
// written, and a collection after finds the new head whole
namespace {
    struct Link {
        int v = 0;
        tracked_ptr<Link> next;
    };

    // the list made in a frame of its own, so that no word of the test's
    // frame keeps a node the store unlinks
    SGCL_NOINLINE void link_three(tracked_ptr<Link>& head) {
        tracked_ptr<Link> c = make_tracked<Link>(3);
        tracked_ptr<Link> b = make_tracked<Link>(2, c);
        head = make_tracked<Link>(1, b);
    }
}

TEST(AtomicBoundaries_Tests, RefASourceTheStoreUnlinks) {
    tracked_ptr<Link> head;
    link_three(head);
    atomic_ref<tracked_ptr<Link>> r(head);
    r.store(head->next);   // 1 -> 2 -> 3 becomes 2 -> 3, node 1 unreachable
    collector::clear_stack();
    collector::force_collect(true);
    ASSERT_TRUE(head);
    EXPECT_EQ(head->v, 2);
    EXPECT_EQ(head->next->v, 3);
    tracked_ptr<Link> taken = r.exchange(head->next);   // 2 out, held by taken; 3 in
    EXPECT_EQ(taken->v, 2);
    EXPECT_EQ(head->v, 3);
    tracked_ptr<Link> e = head;
    head->next = make_tracked<Link>(4);
    EXPECT_TRUE(r.compare_exchange_strong(e, head->next));   // 3 out, 4 in
    taken = nullptr;
    e = nullptr;
    collector::clear_stack();
    collector::force_collect(true);
    EXPECT_EQ(head->v, 4);
    EXPECT_FALSE(head->next);
}

// operator= reads its source once (DESIGN 1137, review round 1, defect 1):
// the store's Debug-only seam (thread.h: debug_store_window_hook) writes the
// source after the word is published and before the operation returns, as
// a collection that freed the node holding it would leave it (its member
// nulled by the destructor); the result is still the value stored. The
// tracked_ptr forms of atomic and atomic_ref, the handle forms of both
namespace {
    tracked_ptr<Link>* window_source = nullptr;   // plain pointers to the test's own words
    string* window_handle = nullptr;
    const string* window_other = nullptr;
    int window_calls = 0;

    void write_the_source(const void*) noexcept {
        ++window_calls;
        if (window_source) {
            *window_source = nullptr;
        }
        if (window_handle) {
            *window_handle = *window_other;
        }
    }

    struct StoreWindow {
        StoreWindow() noexcept {
            window_calls = 0;
            detail::debug_store_window_hook.store(write_the_source);
        }
        ~StoreWindow() {
            detail::debug_store_window_hook.store(nullptr);
            window_source = nullptr;
            window_handle = nullptr;
            window_other = nullptr;
        }
    };
}

TEST(AtomicBoundaries_Tests, AssignmentReadsItsSourceOnce) {
#if defined(NDEBUG)
    GTEST_SKIP() << "the store's window is reached through a Debug-only seam (thread.h: debug_store_window_hook)";
#else
    StoreWindow seam;
    tracked_ptr<Link> head;
    link_three(head);
    Link* second = head->next.get();
    atomic_ref<tracked_ptr<Link>> r(head);
    window_source = &head->next;   // node 1's next, the source below
    tracked_ptr<Link> got = (r = head->next);   // 1 -> 2 -> 3 becomes 2 -> 3
    EXPECT_EQ(window_calls, 1);
    EXPECT_EQ(head.get(), second);
    EXPECT_EQ(got.get(), second);   // the value stored, not the source written after the store

    atomic<tracked_ptr<Link>> a;
    tracked_ptr<Link> src = head;
    window_source = &src;
    got = (a = src);
    EXPECT_EQ(window_calls, 2);
    EXPECT_FALSE(src);
    EXPECT_EQ(a.load().get(), second);
    EXPECT_EQ(got.get(), second);
    window_source = nullptr;

    string kept = string(std::string(40, 'k'));
    string other = string(std::string(40, 'o'));
    string from = kept;
    window_handle = &from;
    window_other = &other;
    atomic<string> as(string(std::string(40, 'a')));
    string got_string = (as = from);
    EXPECT_EQ(window_calls, 3);
    EXPECT_EQ(from.object(), other.object());
    EXPECT_EQ(as.load().object(), kept.object());
    EXPECT_EQ(got_string.object(), kept.object());

    from = kept;
    string word;
    atomic_ref<string> rs(word);
    got_string = (rs = from);
    EXPECT_EQ(window_calls, 4);
    EXPECT_EQ(word.object(), kept.object());
    EXPECT_EQ(got_string.object(), kept.object());
#endif
}

// The expected value and the desired one the same object, at a word that
// holds another value: the failure rewrites the object after the desired
// value was read, so nothing of it is stored
TEST(AtomicBoundaries_Tests, TrackedExpectedAndDesiredOneObject) {
    tracked_ptr<Int> there = make_tracked<Int>(1);
    atomic<tracked_ptr<Int>> a(there);
    tracked_ptr<Int> x = make_tracked<Int>(2);
    EXPECT_FALSE(a.compare_exchange_strong(x, x));
    EXPECT_EQ(x, there);
    EXPECT_EQ(a.load(), there);
    tracked_ptr<Int> y = make_tracked<Int>(3);
    EXPECT_FALSE(a.compare_exchange_weak(y, y, std::memory_order_acq_rel, std::memory_order_acquire));
    EXPECT_EQ(y, there);
    EXPECT_EQ(a.load(), there);
}

// A temporary, a converted pointer to a derived class, a root, a moved-from
// pointer and a null one, through each operation
TEST(AtomicBoundaries_Tests, TrackedEveryFormOfSource) {
    atomic<tracked_ptr<Int>> a;
    a.store(tracked_ptr<Int>(make_tracked<Int>(1)));   // a temporary tracked_ptr
    EXPECT_EQ(*a.load(), 1);
    atomic<tracked_ptr<Int>> other(make_tracked<Int>(2));
    EXPECT_EQ(*a.exchange(other.load()), 1);   // another atomic's load
    EXPECT_EQ(*a.load(), 2);

    tracked_ptr<Derived> d = make_tracked<Derived>();
    a.store(d);   // converted at the call: a tracked_ptr<Int> of the same object
    EXPECT_EQ(a.load().get(), static_cast<Int*>(d.get()));
    tracked_ptr<Int> e = a.load();
    tracked_ptr<Derived> d2 = make_tracked<Derived>();
    EXPECT_TRUE(a.compare_exchange_strong(e, d2));
    EXPECT_EQ(a.exchange(d).get(), static_cast<Int*>(d2.get()));
    a = d2;
    EXPECT_EQ(a.load().get(), static_cast<Int*>(d2.get()));

    root_ptr<Int> root = make_tracked<Int>(7);
    a.store(root);   // the root's own cell word, no pointer made for the call
    EXPECT_EQ(a.load(), root.ptr());
    e = root.ptr();
    EXPECT_TRUE(a.compare_exchange_strong(e, root));
    EXPECT_EQ(a.exchange(root), root.ptr());
    a = root;
    atomic<tracked_ptr<Int>> from_root(root);
    EXPECT_EQ(from_root.load(), root.ptr());
    a.wait(nullptr);

    tracked_ptr<Int> source = make_tracked<Int>(8);
    tracked_ptr<Int> moved = std::move(source);   // a move is a copy: source keeps its value
    a.store(source);
    EXPECT_EQ(a.load(), moved);
    EXPECT_EQ(*a.exchange(source), 8);

    tracked_ptr<Int> null;
    a.store(null);
    EXPECT_FALSE(a.load());
    a.store(moved);
    EXPECT_EQ(a.exchange(null), moved);
    EXPECT_FALSE(a.load());
    e = nullptr;
    EXPECT_TRUE(a.compare_exchange_strong(e, null));
    EXPECT_FALSE(a = null);
    atomic<tracked_ptr<Int>> from_null(null);
    EXPECT_FALSE(from_null.load());

    root = nullptr;
    d = nullptr;
    collector::force_collect(true);
    EXPECT_EQ(*moved, 8);
    EXPECT_EQ(*other.load(), 2);
}

// The handle forms pass the handle's own word, read once: the source the
// atomic's view itself, the expected and desired one handle, a moved-from
// handle, an empty one
TEST(AtomicBoundaries_Tests, HandleEveryFormOfSource) {
    string word = string(std::string(40, 'w'));
    string held = word;
    atomic_ref<string> r(word);
    r.store(word);
    EXPECT_EQ(word.object(), held.object());
    EXPECT_EQ(r.exchange(word).object(), held.object());
    EXPECT_EQ(word.object(), held.object());

    atomic<string> a(held);
    string x = string("x");
    EXPECT_FALSE(a.compare_exchange_strong(x, x));   // expected and desired one handle, another object there
    EXPECT_EQ(x.object(), held.object());
    EXPECT_EQ(a.load().object(), held.object());

    string from = string(std::string(40, 'm'));
    string to = std::move(from);   // a moved-from string is another handle of the same object
    a.store(from);
    EXPECT_EQ(a.load().object(), to.object());
    string empty;
    EXPECT_EQ(a.exchange(empty).object(), to.object());
    EXPECT_TRUE(a.load().empty());
    a.wait(word);   // not that object: returns at once
    collector::force_collect(true);
    EXPECT_EQ(word, std::string(40, 'w'));
    EXPECT_EQ(to, std::string(40, 'm'));
}
