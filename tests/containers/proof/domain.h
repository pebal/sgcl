//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The domain of inplace_vector's proof at run time (DESIGN 1297, 1298, part 2):
// the contracts of tests/containers/inplace_vector_contracts.h checked after
// every call over a whole small domain. Each domain_<kind>.cpp runs it for
// one kind of element, N = 0 to 4:
//  A. every state (the sequences of 0 to N elements over {1, 2}) x every
//     public member, with every argument form of a set that holds the
//     boundaries (positions 0 to size, counts 0, 1, 2, N, N + 1,
//     SIZE_MAX - 1, SIZE_MAX, an element of the vector as the value, ranges
//     of 0 to N + 1 elements sized by their iterators, sized without them and
//     of one pass, a second vector in every state), run once without a throw
//     and then once for every point at which an operation of the element can
//     throw (the k-th default, value, copy or move construction, copy or move
//     assignment, comparison, until the member ends before the k-th);
//  B. every sequence of 1 to 3 members of a smaller alphabet from the empty
//     vector and from a full one, no throw, the vector copied and moved
//     through the contracts after it.
// The element kinds are those the class tells apart (sgcl/core/inplace_vector.h:
// InplacePlain, InplaceZeroed, InplaceEndsBySize, a constructor that may
// throw or not, a copy or none): int; Tc, Word, Picky<I> (trivially copyable,
// kept as bytes, ended by the size, zeroed for Word and Picky<int64_t>, Word
// wider than the room after the slots, Picky's constructors
// writing the slot and then throwing); Mover<I> (trivially copy constructible
// and assignable, a move constructor of its own: ended by the size, not
// trivially copyable); Copier (a copy constructor of its own, a trivial move),
// Assigner (a trivial copy constructor, a copy assignment of its own that
// marks the element), Anchored (trivially destructible, its address kept in
// it by its own constructors and assignment): none of the three trivially
// copyable nor ended by the size, each one the defaulted members of the vector
// would mishandle; E<zeroed, copyable, throws> (a destructor of its own,
// a register of live addresses: the invariant's I2 and the program's own
// three checks of lifetimes). Every check of a member's result is the
// contract's; the program adds three about the element's lifetimes
// (labelled "domain"): an element made where one was alive, an element read
// or destroyed that was not alive, an element left alive after every vector
// ended.
#pragma once

#include <tests/containers/inplace_vector_contracts.h>

#include <gtest/gtest.h>

#include <chrono>
#include <concepts>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <iterator>
#include <list>
#include <map>
#include <new>
#include <ranges>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace inplace_vector_proof {
    struct Injected {};
    enum Kind { DefaultCtor, ValueCtor, CopyCtor, MoveCtor, CopyAssign, MoveAssign, Compare, KindCount };
    inline const char* const kind_name[KindCount] = {"default constructor", "value constructor", "copy constructor",
                                                     "move constructor", "copy assignment", "move assignment", "comparison"};

    // The element operations' world: the live addresses of E, the count of
    // elements made, the operations done per kind, and the throw armed
    struct World {
        std::set<const void*> live;
        long made = 0;
        long done[KindCount] = {};
        Kind arm_kind = DefaultCtor;
        long arm_k = 0;
        bool hit = false;
        int quiet = 0;
        long twice = 0;
        long dead = 0;
        // the addresses of E destroyed while the log is on, in order (the
        // contracts turn it on for the members whose page states an order)
        bool log_on = false;
        std::vector<const void*> destroyed;
    };
    inline World w;

    // A scope in which the elements' operations count nothing and throw
    // nothing: the program's own making of values and states, and the
    // contracts' own comparisons (Observe<T>::Quiet)
    struct Quiet {
        Quiet() { ++w.quiet; }
        ~Quiet() { --w.quiet; }
        Quiet(const Quiet&) = delete;
        Quiet& operator=(const Quiet&) = delete;
    };

    // One operation of an element: counted, and the armed one throws
    template<bool Throws>
    void step(Kind k) noexcept(!Throws) {
        if (w.quiet) {
            return;
        }
        ++w.done[k];
        if constexpr (Throws) {
            if (w.arm_k != 0 && k == w.arm_kind && w.done[k] == w.arm_k) {
                w.hit = true;
                throw Injected{};
            }
        }
    }

    // An element with a destructor of its own and a register of live
    // addresses. Z: a pointer word (InplaceZeroed), else an int; Copy: a copy
    // constructor; Throws: every operation may throw. Every constructor
    // writes its slot before it may throw (the case of DESIGN 1287 F3)
    template<bool Z, bool Copy, bool Throws>
    struct E {
        int id;
        int filler = 0x5a5a5a5a;
        std::conditional_t<Z, void*, int> word;

        void born() noexcept {
            ++w.made;
            if (!w.live.insert(this).second) {
                ++w.twice;
            }
        }
        const E& alive() const noexcept {
            if (!w.live.count(this)) {
                ++w.dead;
            }
            return *this;
        }
        auto stamp() noexcept {
            if constexpr (Z) {
                return static_cast<void*>(this);
            } else {
                return 0x77;
            }
        }

        E() noexcept(!Throws) : id(5), word(stamp()) { step<Throws>(DefaultCtor); born(); }
        explicit E(int x) noexcept(!Throws) : id(x), word(stamp()) { step<Throws>(ValueCtor); born(); }
        E(const E& o) noexcept(!Throws) requires Copy : id(o.alive().id), word(stamp()) { step<Throws>(CopyCtor); born(); }
        E(E&& o) noexcept(!Throws) : id(o.alive().id), word(stamp()) { step<Throws>(MoveCtor); o.id = 0; born(); }
        E& operator=(const E& o) noexcept(!Throws) requires Copy { alive(); o.alive(); step<Throws>(CopyAssign); id = o.id; return *this; }
        E& operator=(E&& o) noexcept(!Throws) {
            alive();
            o.alive();
            step<Throws>(MoveAssign);
            const int x = o.id;
            if (&o != this) {
                o.id = 0;
            }
            id = x;
            return *this;
        }
        ~E() {
            if (!w.live.erase(this)) {
                ++w.dead;
            }
            if (w.log_on) {
                w.destroyed.push_back(this);
            }
        }
        friend bool operator==(const E& a, const E& b) noexcept(!Throws) {
            step<Throws>(Compare);
            return a.alive().id == b.alive().id;
        }

    };

    // Trivially copyable, kept as bytes (a default member initializer), not
    // zeroed (4 bytes): ended by the size
    struct Tc {
        static constexpr long Default = 0;
        int x = 0;
        Tc() = default;
        constexpr Tc(int v) noexcept : x(v) {}
        friend constexpr bool operator==(const Tc&, const Tc&) = default;
    };
    static_assert(std::is_trivially_copyable_v<Tc> && !sgcl_contract::plain<Tc> && !sgcl_contract::zeroed<Tc>);

    // Trivially copyable, kept as bytes, zeroed (two words, 8 aligned): ended
    // by the size, the slots past it zeroed in one fill. Wider than the room
    // the 32-bit size leaves after the slots (8 bytes), so that a fill or a
    // copy one slot too long reaches past the vector (the contracts' I5)
    struct Word {
        static constexpr long Default = 7;
        int64_t x = 7;
        int64_t y = 0;
        Word() = default;
        explicit Word(int v) noexcept : x(v) {}
        friend bool operator==(const Word&, const Word&) = default;
    };
    static_assert(std::is_trivially_copyable_v<Word> && sgcl_contract::zeroed<Word> && sgcl_contract::ends_by_size<Word>);
    static_assert(sizeof(Word) == 16 && sizeof(sgcl::inplace_vector<Word, 4>) == 4 * sizeof(Word) + 8);

    // Trivially copyable, kept as bytes, its constructors writing the slot
    // and then counted and possibly thrown (the try of _make_at that zeroes
    // the slot where it is zeroed and makes a T there again); its copies are
    // trivial and count nothing
    template<class I>
    struct Picky {
        static constexpr long Default = 5;
        I x = 7;
        Picky() noexcept(false) : x(5) { step<true>(DefaultCtor); ++w.made; }
        explicit Picky(int v) noexcept(false) : x(v) { step<true>(ValueCtor); ++w.made; }
        friend bool operator==(const Picky& a, const Picky& b) noexcept(false) { step<true>(Compare); return a.x == b.x; }
    };
    static_assert(std::is_trivially_copyable_v<Picky<int>> && !sgcl_contract::zeroed<Picky<int>>);
    static_assert(std::is_trivially_copyable_v<Picky<int64_t>> && sgcl_contract::zeroed<Picky<int64_t>>);

    // Trivially copy constructible, copy assignable and destructible, a move
    // constructor of its own (DESIGN 1289 round 2): not trivially copyable,
    // ended by the size, the vector's copy and copy assignment the defaulted
    // ones and its moves its own
    template<class I>
    struct Mover {
        static constexpr long Default = 7;
        I x = 7;
        Mover() = default;
        explicit Mover(int v) noexcept(false) : x(v) { step<true>(ValueCtor); ++w.made; }
        Mover(const Mover&) = default;
        Mover(Mover&& o) noexcept(false) : x(o.x) { step<true>(MoveCtor); o.x = 0; }
        Mover& operator=(const Mover&) = default;
        Mover& operator=(Mover&&) = default;
        friend bool operator==(const Mover& a, const Mover& b) noexcept(false) { step<true>(Compare); return a.x == b.x; }
    };
    static_assert(!std::is_trivially_copyable_v<Mover<int>> && std::is_trivially_copy_constructible_v<Mover<int>>
                  && std::is_trivially_copy_assignable_v<Mover<int>> && std::is_trivially_destructible_v<Mover<int>>);
    static_assert(sgcl_contract::ends_by_size<Mover<int>> && !sgcl_contract::zeroed<Mover<int>>);
    static_assert(sgcl_contract::ends_by_size<Mover<int64_t>> && sgcl_contract::zeroed<Mover<int64_t>>);

    // A copy constructor of its own and a trivial move and assignments: not
    // trivially copyable, not ended by the size, its vector's moves its own
    // (the defaulted ones would leave the source its elements; DESIGN 1298,
    // fix round 1: mutants 37, 61, 63)
    struct Copier {
        static constexpr long Default = 7;
        int x = 7;
        Copier() = default;
        explicit Copier(int v) noexcept(false) : x(v) { step<true>(ValueCtor); ++w.made; }
        Copier(const Copier& o) noexcept(false) : x(o.x) { step<true>(CopyCtor); ++w.made; }
        Copier(Copier&&) = default;
        Copier& operator=(const Copier&) = default;
        Copier& operator=(Copier&&) = default;
        friend bool operator==(const Copier& a, const Copier& b) noexcept(false) { step<true>(Compare); return a.x == b.x; }
    };
    static_assert(std::is_trivially_move_constructible_v<Copier> && std::is_trivially_move_assignable_v<Copier>
                  && std::is_trivially_destructible_v<Copier> && !std::is_trivially_copy_constructible_v<Copier>);
    static_assert(!sgcl_contract::ends_by_size<Copier> && !sgcl_contract::zeroed<Copier>);

    // A trivial copy constructor (which also moves it) and a copy assignment
    // of its own, which marks the element assigned over: not trivially
    // copyable, not ended by the size, its vector's copy assignment its own,
    // which assigns over the elements held (operator_assign.md; the defaulted
    // one would copy the bytes; fix round 1: mutant 51)
    struct Assigner {
        static constexpr long Default = 7;
        int x = 7;
        int assigned = 0;
        Assigner() = default;
        explicit Assigner(int v) noexcept(false) : x(v) { step<true>(ValueCtor); ++w.made; }
        Assigner(const Assigner&) = default;
        Assigner& operator=(const Assigner& o) noexcept(false) {
            step<true>(CopyAssign);
            x = o.x;
            assigned = 1;
            return *this;
        }
        friend bool operator==(const Assigner& a, const Assigner& b) noexcept(false) { step<true>(Compare); return a.x == b.x; }
    };
    static_assert(std::is_trivially_copy_constructible_v<Assigner> && std::is_trivially_move_constructible_v<Assigner>
                  && !std::is_trivially_copy_assignable_v<Assigner> && std::is_trivially_destructible_v<Assigner>);
    static_assert(!sgcl_contract::ends_by_size<Assigner> && !sgcl_contract::zeroed<Assigner>);

    // Trivially destructible, its own address kept in it by its constructors
    // and its assignment (an element pointing into itself): not trivially
    // copy constructible, not ended by the size, zeroed (a pointer word), its
    // vector's copy assignment its own, which makes the elements past those
    // held by the copy constructor (the defaulted one would copy another
    // slot's address; fix round 1: mutant 52)
    struct Anchored {
        static constexpr long Default = 7;
        int x = 7;
        const Anchored* self;
        Anchored() noexcept(false) : self(this) { step<true>(DefaultCtor); ++w.made; }
        explicit Anchored(int v) noexcept(false) : x(v), self(this) { step<true>(ValueCtor); ++w.made; }
        Anchored(const Anchored& o) noexcept(false) : x(o.x), self(this) { step<true>(CopyCtor); ++w.made; }
        Anchored& operator=(const Anchored& o) noexcept(false) {
            step<true>(CopyAssign);
            x = o.x;
            return *this;
        }
        friend bool operator==(const Anchored& a, const Anchored& b) noexcept(false) { step<true>(Compare); return a.x == b.x; }
    };
    static_assert(std::is_trivially_destructible_v<Anchored> && !std::is_trivially_copy_constructible_v<Anchored>);
    static_assert(!sgcl_contract::ends_by_size<Anchored> && sgcl_contract::zeroed<Anchored>);

    // What the contracts see of an element of the program's kinds
    template<class T>
    struct ObserveX {
        using Quiet = inplace_vector_proof::Quiet;
        static long key(const T& e) { return long(e.x); }
        static long default_key() { return T::Default; }
        static long key_of(int x) { return x; }
        static long made() { return w.made; }
        static bool slots_ok(const T*, size_t, size_t) { return true; }
    };
}

template<>
struct sgcl_contract::Observe<inplace_vector_proof::Tc> : inplace_vector_proof::ObserveX<inplace_vector_proof::Tc> {};
template<>
struct sgcl_contract::Observe<inplace_vector_proof::Word> : inplace_vector_proof::ObserveX<inplace_vector_proof::Word> {};
template<class I>
struct sgcl_contract::Observe<inplace_vector_proof::Picky<I>> : inplace_vector_proof::ObserveX<inplace_vector_proof::Picky<I>> {};
template<class I>
struct sgcl_contract::Observe<inplace_vector_proof::Mover<I>> : inplace_vector_proof::ObserveX<inplace_vector_proof::Mover<I>> {};
template<>
struct sgcl_contract::Observe<inplace_vector_proof::Copier> : inplace_vector_proof::ObserveX<inplace_vector_proof::Copier> {};
template<>
struct sgcl_contract::Observe<inplace_vector_proof::Assigner> : inplace_vector_proof::ObserveX<inplace_vector_proof::Assigner> {
    // whether the element was assigned over since it was made or copied
    static bool assigned_over(const inplace_vector_proof::Assigner& e) { return e.assigned == 1; }
};
template<>
struct sgcl_contract::Observe<inplace_vector_proof::Anchored> : inplace_vector_proof::ObserveX<inplace_vector_proof::Anchored> {
    // I2: each element of the slots [0, n) holds its own address (one made
    // there by its own constructor, not a copy of another slot's bytes)
    static bool slots_ok(const inplace_vector_proof::Anchored* p, size_t n, size_t) {
        for (size_t i = 0; i < n; ++i) {
            if (p[i].self != p + i) {
                return false;
            }
        }
        return true;
    }
};

template<bool Z, bool C, bool T>
struct sgcl_contract::Observe<inplace_vector_proof::E<Z, C, T>> {
    using X = inplace_vector_proof::E<Z, C, T>;
    using Quiet = inplace_vector_proof::Quiet;
    static long key(const X& e) { return e.id; }
    static long default_key() { return 5; }
    static long key_of(int x) { return x; }
    static long made() { return inplace_vector_proof::w.made; }
    // the copies made (a copy constructor run outside Quiet)
    static long copies() { return inplace_vector_proof::w.done[inplace_vector_proof::CopyCtor]; }
    // the order of destruction: logged from destroy_log(true) to
    // destroy_log(false); destroyed_last_first: the destructions within
    // [lo, hi), in the order they ran, at addresses that fall
    static void destroy_log(bool on) {
        inplace_vector_proof::w.log_on = on;
        if (on) {
            inplace_vector_proof::w.destroyed.clear();
        }
    }
    static bool destroyed_last_first(const X* lo, const X* hi) {
        const std::less<const void*> before;
        const void* last = nullptr;
        for (const void* p : inplace_vector_proof::w.destroyed) {
            if (!before(p, lo) && before(p, hi)) {
                if (last != nullptr && !before(p, last)) {
                    return false;
                }
                last = p;
            }
        }
        return true;
    }
    // I2: the live addresses within the N slots are exactly the slots [0, n)
    static bool slots_ok(const X* p, size_t n, size_t cap) {
        const auto& live = inplace_vector_proof::w.live;
        const auto* lo = reinterpret_cast<const unsigned char*>(p);
        const auto* hi = lo + cap * sizeof(X);
        size_t seen = 0;
        for (auto it = live.lower_bound(lo); it != live.end() && static_cast<const unsigned char*>(*it) < hi; ++it) {
            const auto off = size_t(static_cast<const unsigned char*>(*it) - lo);
            if (off % sizeof(X) != 0 || off / sizeof(X) >= n) {
                return false;
            }
            ++seen;
        }
        return seen == n;
    }
};

namespace inplace_vector_proof {
    // A range of one pass, without a size
    template<class T>
    struct OnePass {
        using iterator_concept = std::input_iterator_tag;
        using iterator_category = std::input_iterator_tag;
        using value_type = T;
        using difference_type = ptrdiff_t;
        using reference = const T&;
        using pointer = const T*;
        const T* p = nullptr;
        const T& operator*() const { return *p; }
        OnePass& operator++() { ++p; return *this; }
        void operator++(int) { ++p; }
        friend bool operator==(const OnePass& a, const OnePass& b) { return a.p == b.p; }
    };

    // What the domain reported: (member: clause) -> (count, the first case)
    struct Report {
        std::map<std::string, std::pair<long, std::string>> what;
        long runs = 0;
        std::string current;
        void say(const std::string& s) {
            auto& r = what[s];
            if (r.first++ == 0) {
                r.second = current;
            }
        }
    };
    inline Report report;

    inline void on_violation(const char* member, const char* clause) {
        report.say(std::string(member) + ": " + clause);
    }

    using Ids = std::vector<int>;
    inline std::string text(const Ids& a) {
        std::string s = "{";
        for (size_t i = 0; i < a.size(); ++i) {
            s += (i ? " " : "") + std::to_string(a[i]);
        }
        return s + "}";
    }
    inline const int src_ids[6] = {7, 8, 9, 7, 8, 9};

    template<class T>
    T mk(int x) {
        Quiet q;
        if constexpr (std::is_same_v<T, int>) {
            return x;
        } else {
            return T(x);
        }
    }
    template<class T>
    std::vector<T> src_vector(size_t k) {
        Quiet q;
        std::vector<T> s;
        s.reserve(k);
        for (size_t i = 0; i < k; ++i) {
            s.push_back(mk<T>(src_ids[i]));
        }
        return s;
    }
    template<class T>
    std::list<T> src_list(size_t k) {
        Quiet q;
        std::list<T> s;
        for (size_t i = 0; i < k; ++i) {
            s.push_back(mk<T>(src_ids[i]));
        }
        return s;
    }

    template<class T, size_t N>
    struct Domain {
        using C = sgcl_contract::checked<T, N>;
        static constexpr bool Copy = std::is_copy_constructible_v<T>;
        static constexpr bool Throwing = !std::is_nothrow_copy_constructible_v<T> || !std::is_nothrow_move_constructible_v<T>
            || !std::is_nothrow_default_constructible_v<T> || !std::is_nothrow_constructible_v<T, int>
            || !noexcept(std::declval<const T&>() == std::declval<const T&>());
        struct Op {
            std::string name;
            bool binary;
            std::function<bool(C& v, C& o, C*& made, void* cell)> run;   // false: not admissible in this state
        };
        alignas(C) static inline unsigned char cells[3][sizeof(C)];

        static std::string num(size_t n) {
            return n == SIZE_MAX ? "SIZE_MAX" : n == SIZE_MAX - 1 ? "SIZE_MAX-1" : std::to_string(n);
        }

        static std::vector<Op> ops() {
            std::vector<Op> os;
            auto add = [&](std::string n, auto f, bool binary = false) { os.push_back({std::move(n), binary, f}); };
            const std::vector<size_t> counts = {0, 1, 2, N, N + 1, SIZE_MAX - 1, SIZE_MAX};
            const std::vector<size_t> lens = [] { std::vector<size_t> l; for (size_t k = 0; k <= N + 1; ++k) { l.push_back(k); } return l; }();

            // constructors
            add("construct()", [](C&, C&, C*& m, void* c) { m = new (c) C(); return true; });
            for (size_t n : counts) {
                add("construct(" + num(n) + ")", [n](C&, C&, C*& m, void* c) { m = new (c) C(n); return true; });
                if constexpr (Copy) {
                    add("construct(" + num(n) + ", value)", [n](C&, C&, C*& m, void* c) { const T x = mk<T>(7); m = new (c) C(n, x); return true; });
                }
            }
            for (size_t k : lens) {
                if constexpr (Copy) {
                    add("construct(first, last) of " + num(k) + ", sized", [k](C&, C&, C*& m, void* c) { auto s = src_vector<T>(k); m = new (c) C(s.begin(), s.end()); Quiet q; s.clear(); return true; });
                    add("construct(first, last) of " + num(k) + ", one pass", [k](C&, C&, C*& m, void* c) { auto s = src_vector<T>(k); m = new (c) C(OnePass<T>{s.data()}, OnePass<T>{s.data() + s.size()}); Quiet q; s.clear(); return true; });
                    add("construct(from_range, std::list of " + num(k) + ")", [k](C&, C&, C*& m, void* c) { auto s = src_list<T>(k); m = new (c) C(sgcl::from_range, s); Quiet q; s.clear(); return true; });
                    add("construct(from_range, std::vector of " + num(k) + ")", [k](C&, C&, C*& m, void* c) { auto s = src_vector<T>(k); m = new (c) C(sgcl::from_range, s); Quiet q; s.clear(); return true; });
                }
                add("construct(from_range, move of a std::vector of " + num(k) + ")", [k](C&, C&, C*& m, void* c) { auto s = src_vector<T>(k); m = new (c) C(sgcl::from_range, std::ranges::subrange(std::make_move_iterator(s.begin()), std::make_move_iterator(s.end()))); Quiet q; s.clear(); return true; });
            }
            if constexpr (Copy) {
                add("construct({7, 8})", [](C&, C&, C*& m, void* c) { Quiet* q = new Quiet; std::initializer_list<T> il = {mk<T>(7), mk<T>(8)}; delete q; m = new (c) C(il); Quiet z; return true; });
                add("construct({7, 8, 9, 7, 8})", [](C&, C&, C*& m, void* c) { Quiet* q = new Quiet; std::initializer_list<T> il = {mk<T>(7), mk<T>(8), mk<T>(9), mk<T>(7), mk<T>(8)}; delete q; m = new (c) C(il); Quiet z; return true; });
                add("copy-construct", [](C& v, C&, C*& m, void* c) { m = new (c) C(v); return true; });
            }
            add("move-construct", [](C& v, C&, C*& m, void* c) { m = new (c) C(std::move(v)); return true; });

            // assignments, swap and the comparisons
            if constexpr (Copy) {
                add("copy-assign from the other", [](C& v, C& o, C*&, void*) { v = o; return true; }, true);
                add("copy-assign from itself", [](C& v, C&, C*&, void*) { C& s = v; v = s; return true; });
            }
            add("move-assign from the other", [](C& v, C& o, C*&, void*) { v = std::move(o); return true; }, true);
            add("move-assign from itself", [](C& v, C&, C*&, void*) { C& s = v; v = std::move(s); return true; });
            add("swap with the other", [](C& v, C& o, C*&, void*) { v.swap(o); return true; }, true);
            add("swap(a, b) with the other", [](C& v, C& o, C*&, void*) { swap(v, o); return true; }, true);
            add("swap with itself", [](C& v, C&, C*&, void*) { v.swap(v); return true; });
            if constexpr (std::equality_comparable<T>) {
                add("== with the other", [](C& v, C& o, C*&, void*) { (void)(v == o); return true; }, true);
            }
            if constexpr (std::three_way_comparable<T>) {
                add("<=> with the other", [](C& v, C& o, C*&, void*) { (void)(v <=> o); return true; }, true);
            }
            if constexpr (Copy) {
                add("operator=({7, 8})", [](C& v, C&, C*&, void*) { Quiet* q = new Quiet; std::initializer_list<T> il = {mk<T>(7), mk<T>(8)}; delete q; v = il; Quiet z; return true; });
                add("operator=({7, 8, 9, 7, 8})", [](C& v, C&, C*&, void*) { Quiet* q = new Quiet; std::initializer_list<T> il = {mk<T>(7), mk<T>(8), mk<T>(9), mk<T>(7), mk<T>(8)}; delete q; v = il; Quiet z; return true; });
                add("assign({7, 8})", [](C& v, C&, C*&, void*) { Quiet* q = new Quiet; std::initializer_list<T> il = {mk<T>(7), mk<T>(8)}; delete q; v.assign(il); Quiet z; return true; });
                add("assign({7, 8, 9, 7, 8})", [](C& v, C&, C*&, void*) { Quiet* q = new Quiet; std::initializer_list<T> il = {mk<T>(7), mk<T>(8), mk<T>(9), mk<T>(7), mk<T>(8)}; delete q; v.assign(il); Quiet z; return true; });
                for (size_t n : counts) {
                    add("assign(" + num(n) + ", value)", [n](C& v, C&, C*&, void*) { const T x = mk<T>(7); v.assign(n, x); Quiet q; return true; });
                    for (size_t j = 0; j < N; ++j) {
                        add("assign(" + num(n) + ", element " + std::to_string(j) + ")", [n, j](C& v, C&, C*&, void*) { if (j >= v.size()) { return false; } v.assign(n, v.raw()[j]); return true; });
                    }
                }
                for (size_t k : lens) {
                    add("assign(first, last) of " + num(k) + ", sized", [k](C& v, C&, C*&, void*) { auto s = src_vector<T>(k); v.assign(s.begin(), s.end()); Quiet q; s.clear(); return true; });
                    add("assign(first, last) of " + num(k) + ", one pass", [k](C& v, C&, C*&, void*) { auto s = src_vector<T>(k); v.assign(OnePass<T>{s.data()}, OnePass<T>{s.data() + s.size()}); Quiet q; s.clear(); return true; });
                    add("assign_range(std::vector of " + num(k) + ")", [k](C& v, C&, C*&, void*) { auto s = src_vector<T>(k); v.assign_range(s); Quiet q; s.clear(); return true; });
                    add("assign_range(std::list of " + num(k) + ")", [k](C& v, C&, C*&, void*) { auto s = src_list<T>(k); v.assign_range(s); Quiet q; s.clear(); return true; });
                    add("assign_range(one pass of " + num(k) + ")", [k](C& v, C&, C*&, void*) { auto s = src_vector<T>(k); v.assign_range(std::ranges::subrange(OnePass<T>{s.data()}, OnePass<T>{s.data() + s.size()})); Quiet q; s.clear(); return true; });
                }
            }

            // access
            for (size_t i = 0; i <= N; ++i) {
                add("at(" + std::to_string(i) + ")", [i](C& v, C&, C*&, void*) { (void)v.at(i); return true; });
                add("at(" + std::to_string(i) + ") const", [i](C& v, C&, C*&, void*) { const C& cv = v; (void)cv.at(i); return true; });
                add("operator[](" + std::to_string(i) + ")", [i](C& v, C&, C*&, void*) { if (i >= v.size()) { return false; } (void)v[i]; const C& cv = v; (void)cv[i]; return true; });
            }
            add("front, back", [](C& v, C&, C*&, void*) { if (v.empty()) { return false; } (void)v.front(); (void)v.back(); const C& cv = v; (void)cv.front(); (void)cv.back(); return true; });
            add("observers", [](C& v, C&, C*&, void*) {
                const C& cv = v;
                (void)v.data(); (void)cv.data(); (void)v.as_span(); (void)cv.as_span();
                (void)v.begin(); (void)cv.begin(); (void)cv.cbegin(); (void)v.end(); (void)cv.end(); (void)cv.cend();
                (void)v.rbegin(); (void)cv.rbegin(); (void)cv.crbegin(); (void)v.rend(); (void)cv.rend(); (void)cv.crend();
                (void)cv.empty(); (void)cv.size(); (void)C::max_size(); (void)C::capacity(); C::shrink_to_fit();
                return true; });
            for (size_t n : counts) {
                add("reserve(" + num(n) + ")", [n](C&, C&, C*&, void*) { C::reserve(n); return true; });
            }

            // at the end
            add("emplace_back(7)", [](C& v, C&, C*&, void*) { v.emplace_back(7); return true; });
            add("emplace_back()", [](C& v, C&, C*&, void*) { v.emplace_back(); return true; });
            add("try_emplace_back(7)", [](C& v, C&, C*&, void*) { (void)v.try_emplace_back(7); return true; });
            add("unchecked_emplace_back(7)", [](C& v, C&, C*&, void*) { if (v.size() == N) { return false; } v.unchecked_emplace_back(7); return true; });
            add("push_back(T&&)", [](C& v, C&, C*&, void*) { T x = mk<T>(7); v.push_back(std::move(x)); Quiet q; return true; });
            add("try_push_back(T&&)", [](C& v, C&, C*&, void*) { T x = mk<T>(7); (void)v.try_push_back(std::move(x)); Quiet q; return true; });
            add("unchecked_push_back(T&&)", [](C& v, C&, C*&, void*) { if (v.size() == N) { return false; } T x = mk<T>(7); v.unchecked_push_back(std::move(x)); Quiet q; return true; });
            if constexpr (Copy) {
                add("push_back(const T&)", [](C& v, C&, C*&, void*) { const T x = mk<T>(7); v.push_back(x); Quiet q; return true; });
                add("try_push_back(const T&)", [](C& v, C&, C*&, void*) { const T x = mk<T>(7); (void)v.try_push_back(x); Quiet q; return true; });
                add("unchecked_push_back(const T&)", [](C& v, C&, C*&, void*) { if (v.size() == N) { return false; } const T x = mk<T>(7); v.unchecked_push_back(x); Quiet q; return true; });
                for (size_t j = 0; j < N; ++j) {
                    const std::string e = "element " + std::to_string(j);
                    add("push_back(" + e + ")", [j](C& v, C&, C*&, void*) { if (j >= v.size()) { return false; } v.push_back(v.raw()[j]); return true; });
                    add("try_push_back(" + e + ")", [j](C& v, C&, C*&, void*) { if (j >= v.size()) { return false; } (void)v.try_push_back(v.raw()[j]); return true; });
                    add("emplace_back(" + e + ")", [j](C& v, C&, C*&, void*) { if (j >= v.size()) { return false; } v.emplace_back(v.raw()[j]); return true; });
                    add("unchecked_emplace_back(" + e + ")", [j](C& v, C&, C*&, void*) { if (j >= v.size() || v.size() == N) { return false; } v.unchecked_emplace_back(v.raw()[j]); return true; });
                }
                for (size_t k : lens) {
                    add("append_range(std::vector of " + num(k) + ")", [k](C& v, C&, C*&, void*) { auto s = src_vector<T>(k); v.append_range(s); Quiet q; s.clear(); return true; });
                    add("append_range(std::list of " + num(k) + ")", [k](C& v, C&, C*&, void*) { auto s = src_list<T>(k); v.append_range(s); Quiet q; s.clear(); return true; });
                    add("append_range(one pass of " + num(k) + ")", [k](C& v, C&, C*&, void*) { auto s = src_vector<T>(k); v.append_range(std::ranges::subrange(OnePass<T>{s.data()}, OnePass<T>{s.data() + s.size()})); Quiet q; s.clear(); return true; });
                    add("try_append_range(std::vector of " + num(k) + ")", [k](C& v, C&, C*&, void*) { auto s = src_vector<T>(k); (void)v.try_append_range(s); Quiet q; s.clear(); return true; });
                    add("try_append_range(one pass of " + num(k) + ")", [k](C& v, C&, C*&, void*) { auto s = src_vector<T>(k); (void)v.try_append_range(std::ranges::subrange(OnePass<T>{s.data()}, OnePass<T>{s.data() + s.size()})); Quiet q; s.clear(); return true; });
                }
            }
            add("pop_back()", [](C& v, C&, C*&, void*) { if (v.empty()) { return false; } v.pop_back(); return true; });
            add("clear()", [](C& v, C&, C*&, void*) { v.clear(); return true; });
            for (size_t n : counts) {
                add("resize(" + num(n) + ")", [n](C& v, C&, C*&, void*) { v.resize(n); return true; });
                if constexpr (Copy) {
                    add("resize(" + num(n) + ", value)", [n](C& v, C&, C*&, void*) { const T x = mk<T>(7); v.resize(n, x); Quiet q; return true; });
                    for (size_t j = 0; j < N; ++j) {
                        add("resize(" + num(n) + ", element " + std::to_string(j) + ")", [n, j](C& v, C&, C*&, void*) { if (j >= v.size()) { return false; } v.resize(n, v.raw()[j]); return true; });
                    }
                }
            }

            // at a position
            for (size_t i = 0; i <= N; ++i) {
                const std::string at = "begin()+" + std::to_string(i);
                auto pos = [i](C& v) { return v.raw().cbegin() + ptrdiff_t(i); };
                add("emplace(" + at + ", 7)", [i, pos](C& v, C&, C*&, void*) { if (i > v.size()) { return false; } v.emplace(pos(v), 7); return true; });
                add("insert(" + at + ", T&&)", [i, pos](C& v, C&, C*&, void*) { if (i > v.size()) { return false; } T x = mk<T>(7); v.insert(pos(v), std::move(x)); Quiet q; return true; });
                if constexpr (Copy) {
                    add("insert(" + at + ", const T&)", [i, pos](C& v, C&, C*&, void*) { if (i > v.size()) { return false; } const T x = mk<T>(7); v.insert(pos(v), x); Quiet q; return true; });
                    for (size_t j = 0; j < N; ++j) {
                        const std::string e = "element " + std::to_string(j);
                        add("insert(" + at + ", " + e + ")", [i, j, pos](C& v, C&, C*&, void*) { if (i > v.size() || j >= v.size()) { return false; } v.insert(pos(v), v.raw()[j]); return true; });
                        add("emplace(" + at + ", " + e + ")", [i, j, pos](C& v, C&, C*&, void*) { if (i > v.size() || j >= v.size()) { return false; } v.emplace(pos(v), v.raw()[j]); return true; });
                        for (size_t n : {size_t(1), size_t(2)}) {
                            add("insert(" + at + ", " + num(n) + ", " + e + ")", [i, j, n, pos](C& v, C&, C*&, void*) { if (i > v.size() || j >= v.size()) { return false; } v.insert(pos(v), n, v.raw()[j]); return true; });
                        }
                    }
                    for (size_t n : counts) {
                        add("insert(" + at + ", " + num(n) + ", value)", [i, n, pos](C& v, C&, C*&, void*) { if (i > v.size()) { return false; } const T x = mk<T>(7); v.insert(pos(v), n, x); Quiet q; return true; });
                    }
                    for (size_t k : lens) {
                        add("insert(" + at + ", first, last) of " + num(k) + ", sized", [i, k, pos](C& v, C&, C*&, void*) { if (i > v.size()) { return false; } auto s = src_vector<T>(k); v.insert(pos(v), s.begin(), s.end()); Quiet q; s.clear(); return true; });
                        add("insert(" + at + ", first, last) of " + num(k) + ", one pass", [i, k, pos](C& v, C&, C*&, void*) { if (i > v.size()) { return false; } auto s = src_vector<T>(k); v.insert(pos(v), OnePass<T>{s.data()}, OnePass<T>{s.data() + s.size()}); Quiet q; s.clear(); return true; });
                        add("insert_range(" + at + ", std::list of " + num(k) + ")", [i, k, pos](C& v, C&, C*&, void*) { if (i > v.size()) { return false; } auto s = src_list<T>(k); v.insert_range(pos(v), s); Quiet q; s.clear(); return true; });
                        add("insert_range(" + at + ", std::vector of " + num(k) + ")", [i, k, pos](C& v, C&, C*&, void*) { if (i > v.size()) { return false; } auto s = src_vector<T>(k); v.insert_range(pos(v), s); Quiet q; s.clear(); return true; });
                        add("insert_range(" + at + ", one pass of " + num(k) + ")", [i, k, pos](C& v, C&, C*&, void*) { if (i > v.size()) { return false; } auto s = src_vector<T>(k); v.insert_range(pos(v), std::ranges::subrange(OnePass<T>{s.data()}, OnePass<T>{s.data() + s.size()})); Quiet q; s.clear(); return true; });
                    }
                    add("insert(" + at + ", {7, 8})", [i, pos](C& v, C&, C*&, void*) { if (i > v.size()) { return false; } Quiet* q = new Quiet; std::initializer_list<T> il = {mk<T>(7), mk<T>(8)}; delete q; v.insert(pos(v), il); Quiet z; return true; });
                }
                add("erase(" + at + ")", [i, pos](C& v, C&, C*&, void*) { if (i >= v.size()) { return false; } v.erase(pos(v)); return true; });
                for (size_t j = i; j <= N; ++j) {
                    add("erase(begin()+" + std::to_string(i) + ", begin()+" + std::to_string(j) + ")", [i, j, pos](C& v, C&, C*&, void*) { if (j > v.size()) { return false; } v.erase(pos(v), v.raw().cbegin() + ptrdiff_t(j)); return true; });
                }
            }

            // the free functions
            for (int x : {1, 7}) {
                add("erase(c, a value " + std::to_string(x) + ")", [x](C& v, C&, C*&, void*) { const T val = mk<T>(x); erase(v, val); Quiet q; return true; });
            }
            // a value of another type, compared with the elements as std::remove
            // compares it (an element that converts from it)
            if constexpr (!std::is_same_v<T, long> && std::equality_comparable_with<const T&, const long&>) {
                for (long x : {1L, 7L}) {
                    add("erase(c, a long " + std::to_string(x) + ")", [x](C& v, C&, C*&, void*) { erase(v, x); Quiet q; return true; });
                }
            }
            for (size_t j = 0; j < N; ++j) {
                add("erase(c, element " + std::to_string(j) + ")", [j](C& v, C&, C*&, void*) { if (j >= v.size()) { return false; } erase(v, v.raw()[j]); return true; });
            }
            add("erase_if(c, == 1)", [](C& v, C&, C*&, void*) { const T one = mk<T>(1); erase_if(v, [&one](const T& e) { return e == one; }); Quiet q; return true; });
            return os;
        }

        static std::vector<Ids> states() {
            std::vector<Ids> ss;
            ss.push_back({});
            for (size_t len = 1; len <= N; ++len) {
                for (size_t bits = 0; bits < (size_t(1) << len); ++bits) {
                    Ids s;
                    for (size_t i = 0; i < len; ++i) {
                        s.push_back(bits >> i & 1 ? 2 : 1);
                    }
                    ss.push_back(s);
                }
            }
            return ss;
        }

        static void fill(C& v, const Ids& s) {
            Quiet q;
            for (int x : s) {
                v.raw().push_back(mk<T>(x));
            }
        }

        static void lifetimes(const std::string& name) {
            if (w.twice) {
                report.say(name + ": domain: an element was made where one was alive");
            }
            if (w.dead) {
                report.say(name + ": domain: an element not alive was read, assigned or destroyed");
            }
            if (!w.live.empty()) {
                report.say(name + ": domain: an element was left alive (a leak)");
            }
        }

        // one run: 1 the case ran, 0 not admissible; hit tells whether the
        // armed throw came
        static int one(const Op& op, const Ids& sv, const Ids& so, bool armed, Kind kind, long k, bool& hit) {
            w = World{};
            int admitted = 1;
            C* v;
            C* o;
            {
                Quiet q;
                v = new (cells[0]) C();
                o = new (cells[1]) C();
                fill(*v, sv);
                fill(*o, so);
            }
            C* made = nullptr;
            w.arm_kind = kind;
            w.arm_k = armed ? k : 0;
            for (long& d : w.done) {
                d = 0;
            }
            try {
                admitted = op.run(*v, *o, made, cells[2]) ? 1 : 0;
            } catch (const Injected&) {
            } catch (const std::bad_alloc&) {
            } catch (const std::out_of_range&) {
            }
            w.arm_k = 0;
            hit = w.hit;
            {
                Quiet q;
                if (made) {
                    made->~C();
                }
                o->~C();
                v->~C();
            }
            if (admitted) {
                ++report.runs;
                lifetimes(op.name);
            }
            return admitted;
        }

        static void run_a(long& cases, long& with_throw, const std::string& tname) {
            const auto os = ops();
            const auto ss = states();
            for (const Op& op : os) {
                for (const Ids& sv : ss) {
                    const std::vector<Ids> others = op.binary ? ss : std::vector<Ids>{Ids{}};
                    for (const Ids& so : others) {
                        bool hit = false;
                        const std::string at = tname + " N=" + std::to_string(N) + ": " + op.name + " on " + text(sv) + (op.binary ? " and " + text(so) : "");
                        report.current = at;
                        if (!one(op, sv, so, false, DefaultCtor, 0, hit)) {
                            continue;
                        }
                        ++cases;
                        for (int kind = 0; kind < (Throwing ? int(KindCount) : 0); ++kind) {
                            for (long k = 1; k <= 64; ++k) {
                                report.current = at + ", the " + std::to_string(k) + ". " + kind_name[kind] + " throws";
                                one(op, sv, so, true, Kind(kind), k, hit);
                                if (!hit) {
                                    break;
                                }
                                ++with_throw;
                            }
                        }
                    }
                }
            }
        }

        // B: sequences of 1 to 3 members of a small alphabet, from the empty
        // vector and from a full one, no throw
        static void run_b(long& seqs, const std::string& tname) {
            const auto all = ops();
            std::vector<const Op*> alpha;
            const std::set<std::string> pick = {"emplace_back(7)", "pop_back()", "clear()", "resize(1)", "resize(" + num(N) + ")",
                "assign(2, value)", "insert(begin()+0, const T&)", "insert(begin()+1, 2, element 0)", "erase(begin()+0)",
                "erase(begin()+0, begin()+2)", "erase(c, element 0)", "erase(c, element 1)", "swap with the other", "copy-assign from the other",
                "move-assign from the other", "append_range(std::list of 2)", "assign_range(std::list of 3)", "insert_range(begin()+1, std::vector of 2)",
                "try_append_range(std::vector of 3)", "erase_if(c, == 1)", "emplace(begin()+0, 7)", "push_back(T&&)"};
            for (const Op& op : all) {
                if (pick.count(op.name)) {
                    alpha.push_back(&op);
                }
            }
            const Ids full = [] { Ids f; for (size_t i = 0; i < N; ++i) { f.push_back(int(i % 2 + 1)); } return f; }();
            for (const Ids& start : {Ids{}, full}) {
                const size_t A = alpha.size();
                for (size_t len = 1; len <= 3; ++len) {
                    size_t total = 1;
                    for (size_t i = 0; i < len; ++i) {
                        total *= A;
                    }
                    for (size_t code = 0; code < total; ++code) {
                        w = World{};
                        std::string name;
                        C* v;
                        C* o;
                        {
                            Quiet q;
                            v = new (cells[0]) C();
                            o = new (cells[1]) C();
                            fill(*v, start);
                            fill(*o, N == 0 ? Ids{} : Ids{2});
                        }
                        size_t c = code;
                        bool ok = true;
                        for (size_t i = 0; i < len && ok; ++i) {
                            const Op& op = *alpha[c % A];
                            c /= A;
                            name += (i ? "; " : "") + op.name;
                            report.current = tname + " N=" + std::to_string(N) + ": the sequence " + name + " from " + text(start);
                            C* made = nullptr;
                            try {
                                ok = op.run(*v, *o, made, cells[2]);
                            } catch (const std::bad_alloc&) {
                            } catch (const std::out_of_range&) {
                            }
                            if (made) {
                                Quiet q;
                                made->~C();
                            }
                        }
                        // the vector after the sequence, copied and moved through the contracts
                        if constexpr (Copy) {
                            C* cp = new (cells[2]) C(*v);
                            cp->~C();
                        }
                        C* mv = new (cells[2]) C(std::move(*v));
                        mv->~C();
                        {
                            Quiet q;
                            o->~C();
                            v->~C();
                        }
                        if (!ok) {
                            continue;
                        }
                        ++seqs;
                        lifetimes(name);
                    }
                }
            }
        }
    };

    struct Totals {
        long cases = 0;
        long with_throw = 0;
        long seqs = 0;
    };

    template<class T, size_t... Ns>
    void all_n(Totals& t, const std::string& tname, std::index_sequence<Ns...>) {
        ((Domain<T, Ns>::run_a(t.cases, t.with_throw, tname), Domain<T, Ns>::run_b(t.seqs, tname)), ...);
    }

    // The domain of one element kind, N = 0 to 4: the counts printed, every
    // clause that failed listed with its count and its first case
    template<class T>
    void run_domain(const char* tname) {
        report = Report{};
        sgcl_contract::on_violation = on_violation;
        const auto t0 = std::chrono::steady_clock::now();
        Totals t;
        all_n<T>(t, tname, std::make_index_sequence<5>{});
        const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        sgcl_contract::on_violation = nullptr;
        std::printf("[ domain   ] %s, N = 0..4: cases (N x state x member x arguments) %ld; runs %ld, of them %ld with a throw of the element; sequences %ld; %.2f s\n",
                    tname, t.cases, report.runs, t.with_throw, t.seqs, secs);
        std::string listed;
        for (const auto& [what, r] : report.what) {
            listed += "  " + std::to_string(r.first) + "  " + what + "\n      first: " + r.second + "\n";
        }
        EXPECT_TRUE(report.what.empty()) << report.what.size() << " clauses reported:\n" << listed;
        EXPECT_GT(t.cases, 0);
        report = Report{};
        w = World{};
    }
}
