//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The cases whose defect is an assertion of the library's inline code: built
// with assertions on in every build (tests/CMakeLists.txt: -UNDEBUG on this
// program only; the library's layout does not depend on NDEBUG), each a child
// of tests_core (core/engine_exit.cpp), one case per argument. A case returns
// 0 and writes its line on stderr when the library behaves; a failed
// assertion shows as a signal (SIGABRT).
//   sweep_store             a destructor the collector runs stores, through
//                           if_alive(), a live peer's strings (one in an
//                           object, one past the size classes, in a buffer)
//                           into the peer's atomic<string> and through an
//                           atomic_ref<string> over a peer's member: the
//                           sweeping thread is not registered (DESIGN 563)
//                           and the atomics' word must not ask it to be
//                           (DESIGN 673)
//   size_class_edge         strings of 49 951 characters (the largest that
//                           lies in an object) and 49 952 (the first in a
//                           buffer): interned twice, found, stored and
//                           loaded by atomic<string> and atomic_ref<string>
//   place_<form>_<where>    a tracked word made in unmanaged memory by one of
//                           the three constructors that skip _init() (DESIGN
//                           1156): <form> is off (the copy with barrier::off,
//                           the word of a node built in place), null (an
//                           empty slice: the null made without the thread's
//                           registration), loaded (atomic<tracked_ptr>::
//                           load, the constructor on a registered thread) or
//                           locked (weak_ptr::lock, the same); <where> is
//                           malloc, vector (a std::vector's buffer), static,
//                           thread_local, or fresh_<where> for a thread that
//                           never touched the library: each ends in the
//                           placement assertion (SIGABRT)
//   placed_legally          the same constructors on the stack, in a managed
//                           object, in a generator's frame, on another
//                           registered thread's stack and (the null) on the
//                           stack of a thread that never touched the
//                           library, which stays unregistered: no report
//   sweep_expected          a destructor the collector runs compares and
//                           exchanges a live peer's atomic<string> and
//                           atomic_ref<string>: the expected word is made on
//                           the sweeping thread, left unregistered (DESIGN
//                           563), on its stack: no report
#include <sgcl/core.h>
#include <sgcl/concurrent/intern.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#if defined(NDEBUG)
#error "the assertion cases are built with assertions on (tests/CMakeLists.txt: -UNDEBUG)"
#endif

using namespace sgcl;

namespace {
    // what the destructors did, read once the collections are done
    std::atomic<int> destroyed{0};
    std::atomic<int> stored{0};

    struct Peer {
        string keep_short = string("short");
        string keep_long = string(std::string(200000, 'p'));
        atomic<string> name;
        string plain;
    };

    struct Holder {
        tracked_ptr<Peer> peer;
        ~Holder() {
            if (auto p = peer.if_alive()) {   // the peer lives: core README rule 5
                p->name.store(p->keep_short);
                p->name.store(p->keep_long);
                atomic_ref<string>(p->plain).store(p->keep_long);
                stored.fetch_add(1, std::memory_order_relaxed);
            }
            destroyed.fetch_add(1, std::memory_order_relaxed);
        }
    };

    // the holders made and dropped in a frame of their own, so that no word
    // of this frame keeps one
    SGCL_NOINLINE void make_holders(const tracked_ptr<Peer>& peer, int n) {
        for (int i = 0; i < n; ++i) {
            tracked_ptr<Holder> h = make_tracked<Holder>();
            h->peer = peer;
        }
    }

    int sweep_store() {
        constexpr int Holders = 100;
        tracked_ptr<Peer> peer = make_tracked<Peer>();
        make_holders(peer, Holders);
        for (int i = 0; i < 10 && destroyed.load() < Holders; ++i) {
            collector::clear_stack();
            collector::force_collect(true);
        }
        const bool same = peer->name.load().object() == peer->keep_long.object() && peer->plain.object() == peer->keep_long.object();
        std::fprintf(stderr, "sweep_store: destroyed %d, stored %d, %s\n", destroyed.load(), stored.load(), same ? "the peer's long string" : "another value");
        return destroyed.load() == Holders && stored.load() == Holders && same ? 0 : 1;
    }

    // one length: interned twice it is one object, found, and the atomics
    // store and load that object; `in_object` is where the string lies
    bool edge(size_t length, bool in_object) {
        const std::string chars(length, 'e');
        concurrent::intern<string> pool;
        string a = pool.of(chars);
        bool ok = a.size() == length && detail::Page::is_object(a.object()) == in_object;
        ok = ok && pool.of(chars).object() == a.object() && pool.find(chars).object() == a.object();
        atomic<string> at;
        at.store(a);
        ok = ok && at.load().object() == a.object();
        string expected = a;
        ok = ok && at.compare_exchange_strong(expected, string("x")) && at.exchange(a) == "x";
        string held;
        atomic_ref<string> r(held);
        r.store(a);
        ok = ok && r.load().object() == a.object() && held.object() == a.object();
        return ok;
    }

    int size_class_edge() {
        const bool last_object = edge(49951, true);
        const bool first_buffer = edge(49952, false);
        std::fprintf(stderr, "size_class_edge: 49951 %s, 49952 %s\n", last_object ? "ok" : "failed", first_buffer ? "ok" : "failed");
        return last_object && first_buffer ? 0 : 1;
    }

    // The three constructors that skip _init(), each as the one form a
    // holder's member is made by, so that the word is made where the holder
    // lies (a prvalue initializes the member itself: the loads' named
    // results are their callers' objects, as clang returns them)
    struct Target {
        int value = 0;
    };

    struct ByOff {   // tracked_ptr(const tracked_ptr&, barrier::off_t)
        tracked_ptr<Target> word;
        explicit ByOff(const tracked_ptr<Target>& from) noexcept
        : word(from, barrier::off) {
        }
    };

    struct ByNull {   // tracked_ptr(nullptr, unregistered): slice's empty owner
        string_slice word;
    };

    struct ByLoad {   // tracked_ptr(T*, OnRegisteredThread): atomic::load
        tracked_ptr<Target> word;
        explicit ByLoad(const atomic<tracked_ptr<Target>>& from) noexcept
        : word(from.load()) {
        }
    };

    struct ByLock {   // the same constructor: weak_ptr::lock
        tracked_ptr<Target> word;
        explicit ByLock(const weak_ptr<Target>& from) noexcept
        : word(from.lock()) {
        }
    };

    // A holder made in unmanaged memory; reaching the end is the failure
    // (the assertion did not fire)
    template<class W, class... A>
    int in_malloc(const char* name, const A&... a) {
        void* memory = std::malloc(sizeof(W));
        ::new (memory) W(a...);
        std::fprintf(stderr, "%s: made, no report\n", name);
        return 1;
    }

    template<class W, class... A>
    int in_vector(const char* name, const A&... a) {
        std::vector<W> words;   // rules-lint: ok the placement the case asserts on (DESIGN 1156)
        words.reserve(1);
        words.emplace_back(a...);
        std::fprintf(stderr, "%s: made, no report\n", name);
        return 1;
    }

    template<class W, class... A>
    int in_static(const char* name, const A&... a) {
        static W word(a...);   // rules-lint: ok the placement the case asserts on (DESIGN 1156)
        detail::os::escape(&word);
        std::fprintf(stderr, "%s: made, no report\n", name);
        return 1;
    }

    template<class W, class... A>
    int in_thread_local(const char* name, const A&... a) {
        thread_local W word(a...);   // rules-lint: ok the placement the case asserts on (DESIGN 1156)
        detail::os::escape(&word);
        std::fprintf(stderr, "%s: made, no report\n", name);
        return 1;
    }

    // `where` names a placement; the holder W made there from a...
    template<class W, class... A>
    int place(const char* name, const char* where, const A&... a) {
        if (!std::strcmp(where, "malloc")) return in_malloc<W>(name, a...);
        if (!std::strcmp(where, "vector")) return in_vector<W>(name, a...);
        if (!std::strcmp(where, "static")) return in_static<W>(name, a...);
        if (!std::strcmp(where, "thread_local")) return in_thread_local<W>(name, a...);
        std::fprintf(stderr, "unknown placement: %s\n", where);
        return 2;
    }

    // The empty slice made on a thread that never touched the library:
    // nothing on it registers before the constructor
    int null_on_fresh_thread(const char* name, const char* where) {
        int result = 2;
        std::thread([&] { result = place<ByNull>(name, where); }).join();
        return result;
    }

    // The case of an argument place_<form>_<where>
    int place_case(const char* name) {
        const char* rest = name + std::strlen("place_");
        auto form = [&](const char* f) {
            const size_t n = std::strlen(f);
            return !std::strncmp(rest, f, n) && rest[n] == '_' ? rest + n + 1 : nullptr;
        };
        if (const char* where = form("null")) {
            if (!std::strncmp(where, "fresh_", 6)) {
                return null_on_fresh_thread(name, where + 6);
            }
            return place<ByNull>(name, where);
        }
        tracked_ptr<Target> target = make_tracked<Target>();
        if (const char* where = form("off")) {
            return place<ByOff>(name, where, target);
        }
        if (const char* where = form("loaded")) {
            atomic<tracked_ptr<Target>> from(target);
            return place<ByLoad>(name, where, from);
        }
        if (const char* where = form("locked")) {
            weak_ptr<Target> from(target);
            return place<ByLock>(name, where, from);
        }
        std::fprintf(stderr, "unknown form: %s\n", name);
        return 2;
    }

    // Every form in one managed object
    struct AllForms {
        ByOff off;
        ByNull null;
        ByLoad loaded;
        ByLock locked;
        AllForms(const tracked_ptr<Target>& t, const atomic<tracked_ptr<Target>>& a, const weak_ptr<Target>& w) noexcept
        : off(t)
        , loaded(a)
        , locked(w) {
        }
    };

    // Every form in a generator's frame, kept across a suspension; the
    // atomic, which does not copy, by its address (the caller's local
    // outlives the generator)
    generator<int> forms_in_a_frame(tracked_ptr<Target> t, const atomic<tracked_ptr<Target>>* a, weak_ptr<Target> w) {
        ByOff off(t);
        ByNull null;
        ByLoad loaded(*a);
        ByLock locked(w);
        co_yield 1;
        co_yield off.word == loaded.word && loaded.word == locked.word && !null.word.data() ? 2 : 0;
    }

    int placed_legally() {
        tracked_ptr<Target> target = make_tracked<Target>();
        atomic<tracked_ptr<Target>> from(target);
        weak_ptr<Target> weak(target);
        bool ok = true;
        {   // this thread's stack
            ByOff off(target);
            ByNull null;
            ByLoad loaded(from);
            ByLock locked(weak);
            ok = ok && off.word == target && loaded.word == target && locked.word == target && !null.word.data();
        }
        {   // a managed object
            tracked_ptr<AllForms> all = make_tracked<AllForms>(target, from, weak);
            ok = ok && all->off.word == target && all->loaded.word == target && all->locked.word == target;
        }
        {   // a frame the library allocated
            int last = 0;
            for (int v : forms_in_a_frame(target, &from, weak)) {
                last = v;
            }
            ok = ok && last == 2;
        }
        // another registered thread, on its own stack (the library makes no
        // word on the stack of a thread other than the constructing one)
        bool other = false;
        std::thread([&] {
            tracked_ptr<Target> t = from.load();
            ByOff off(t);
            ByNull null;
            ByLoad loaded(from);
            ByLock locked(weak);
            other = off.word == t && loaded.word == t && locked.word == t && detail::thread_registered();
        }).join();
        // a thread that never touched the library: the null registers nothing
        bool unregistered = false;
        std::thread([&] {
            ByNull null;
            detail::os::escape(&null);
            unregistered = !null.word.data() && !detail::thread_registered();
        }).join();
        std::fprintf(stderr, "placed_legally: %s, another thread %s, a fresh thread %s\n", ok ? "stack, object, frame" : "failed",
                     other ? "ok" : "failed", unregistered ? "unregistered" : "registered");
        return ok && other && unregistered ? 0 : 1;
    }

    // A destructor the collector runs: the expected word of a compare-
    // exchange on a live peer's atomic<string> is made by the constructor
    // on a registered thread, on the sweeping thread's stack
    std::atomic<int> swept{0};
    std::atomic<int> exchanged{0};

    struct Named {
        string first = string("first");
        atomic<string> name;
        string plain;
    };

    struct Comparer {
        tracked_ptr<Named> peer;
        ~Comparer() {
            if (auto p = peer.if_alive()) {   // the peer lives: core README rule 5
                string expected = p->first;
                p->name.compare_exchange_strong(expected, p->first);
                string plain_expected = p->first;
                atomic_ref<string>(p->plain).compare_exchange_strong(plain_expected, p->first);
                exchanged.fetch_add(1, std::memory_order_relaxed);
            }
            swept.fetch_add(1, std::memory_order_relaxed);
        }
    };

    SGCL_NOINLINE void make_comparers(const tracked_ptr<Named>& peer, int n) {
        for (int i = 0; i < n; ++i) {
            tracked_ptr<Comparer> c = make_tracked<Comparer>();
            c->peer = peer;
        }
    }

    int sweep_expected() {
        constexpr int Comparers = 100;
        tracked_ptr<Named> peer = make_tracked<Named>();
        peer->name.store(peer->first);
        peer->plain = peer->first;
        make_comparers(peer, Comparers);
        for (int i = 0; i < 10 && swept.load() < Comparers; ++i) {
            collector::clear_stack();
            collector::force_collect(true);
        }
        std::fprintf(stderr, "sweep_expected: swept %d, exchanged %d\n", swept.load(), exchanged.load());
        return swept.load() == Comparers && exchanged.load() == Comparers ? 0 : 1;
    }
}

int main(int argc, char** argv) {
    const char* which = argc > 1 ? argv[1] : "";
    if (!std::strcmp(which, "sweep_store")) return sweep_store();
    if (!std::strcmp(which, "size_class_edge")) return size_class_edge();
    if (!std::strncmp(which, "place_", 6)) return place_case(which);
    if (!std::strcmp(which, "placed_legally")) return placed_legally();
    if (!std::strcmp(which, "sweep_expected")) return sweep_expected();
    std::fprintf(stderr, "unknown case: %s\n", which);
    return 2;
}
