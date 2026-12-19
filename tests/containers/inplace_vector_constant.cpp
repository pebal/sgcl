//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// inplace_vector<T, N> in constant expressions (sgcl/core/inplace_vector.h,
// DESIGN 611, 1287): for a T that is trivially copyable and trivially default
// constructible the vector is usable in constant expressions, so after every
// member that removes elements a copy, a move, their assignments and a
// comparison are constant expressions (the defaulted copy reads all N slots,
// and a slot whose element was removed must still hold a T); and erase(c,
// value) with value an element of c gives the right result there, with no
// copy of value. Kept apart from inplace_vector.cpp: a static_assert that
// fails stops the whole file from compiling, so the old-code check of the
// run-time tests could not run beside it. Each check also runs at run time,
// where the same copies read the same slots.
//
// The plain kind's slots (DESIGN 1289): its slots are a union's one member,
// so that the defaulted copy and move copy the object representation and
// never read a slot that was never written as a T. For int, a pointer,
// bool, an enum and a struct of them: the class trivially copyable and of
// the size it had (N elements, then the size in the smallest unsigned type
// that holds N, rounded up to T's alignment); a copy, a move and both
// assignments of a vector in every fill state, fresh and after a removal,
// and after every removing member, as constant expressions and at run time;
// at run time the same copies compared element by element with std::vector.
// The read of a slot never written is undefined by the standard's words
// ([basic.indet] 2) and clang copies the object's bytes all the same, so no
// copy shows it; what shows is the form: std::bit_cast of a class with a
// union subobject is no constant expression ([bit.cast] 3), so a check that
// a plain-kind vector's bit_cast is refused there fails on the plain array
// member the change removed (it fails on the header before it, with clang
// and GCC), while at run time bit_cast still gives the object's bytes.
//
// The bytes kind's trivially copyable elements (DESIGN 1289, its second
// CORE: line): such an element ends by the size alone, so that the
// defaulted assignments, which copy bytes and make no object, write into
// slots that hold live Ts. For a trivially copyable T that is not trivially
// default constructible, of 4 and of 8 bytes (the second's slots zeroed),
// and one whose constructor from an int may throw: after every removing
// member, and after every pair of them (one on the source, one on the
// vector assigned to), a copy, a move and both assignments, into a fresh, a
// cleared, a shrunk and a moved-from vector, compared element by element
// with std::vector doing the same; every byte past the size zero where the
// slots are zeroed; a throwing constructor at the end and in the middle,
// then the same copies. The lifetime of such an element is no value a
// program can read: these checks pass on the header before the change as
// well (no constant evaluation reaches this kind, whose slots are bytes;
// the sanitizers check bytes, not lifetimes), and they pin that the change
// keeps every result.
//
// An element that is not trivially copyable but gets the vector's defaulted
// copy assignment (DESIGN 1289, its third CORE: line): Mover, trivially copy
// constructible, copy assignable and destructible, with a move constructor
// of its own, of 4 and of 8 bytes (the second's slots zeroed), ends by the
// size alone as well, so that the defaulted copy assignment after a removal
// writes into live objects; the same checks, its moves emptying the source
// as the vector's own move members do.
#include <tests/types.h>
#include <sgcl/core/inplace_vector.h>

#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <vector>

namespace {
    using CV = inplace_vector<int, 6>;

    // The vector {1, 2, 3, 4, 5} after `shrink`, copied, moved, copy- and
    // move-assigned into vectors that held more, and compared: every copy
    // equal to it, of its size
    template<class Shrink>
    constexpr bool copies_after(Shrink shrink, size_t size) {
        CV v = {1, 2, 3, 4, 5};
        shrink(v);
        CV copy = v;
        CV moved = std::move(copy);
        CV a = {9, 9, 9, 9, 9, 9};
        a = v;
        CV b = {9, 9, 9, 9, 9, 9};
        b = std::move(a);
        return v.size() == size && moved == v && b == v && !(v < moved) && (v <=> b) == 0;
    }

    constexpr auto pop_back = [](CV& v) { v.pop_back(); };
    constexpr auto clear = [](CV& v) { v.clear(); };
    constexpr auto erase_one = [](CV& v) { v.erase(v.begin() + 1); };
    constexpr auto erase_two = [](CV& v) { v.erase(v.begin() + 1, v.begin() + 3); };
    constexpr auto resize_down = [](CV& v) { v.resize(2); };
    constexpr auto resize_down_value = [](CV& v) { v.resize(2, 7); };
    constexpr auto assign_fewer = [](CV& v) { v.assign(2, 7); };
    constexpr auto assign_range_fewer = [](CV& v) { v.assign_range(std::array<int, 2>{7, 8}); };
    constexpr auto assign_iterators_fewer = [](CV& v) {
        const std::array<int, 2> a = {7, 8};
        v.assign(a.begin(), a.end());
    };
    constexpr auto assign_list_fewer = [](CV& v) { v.assign({7, 8}); };
    constexpr auto operator_assign_fewer = [](CV& v) { v = {7, 8}; };
    constexpr auto erase_value = [](CV& v) { (void)erase(v, 3); };
    constexpr auto erase_odd = [](CV& v) { (void)erase_if(v, [](int x) { return x % 2 == 1; }); };
    constexpr auto swap_smaller = [](CV& v) {
        CV small = {7};
        v.swap(small);
    };

    // erase(c, c[j]) for every sequence of 0 to 5 elements over {1, 2} and
    // every j, against the model (the elements not equal to that number):
    // the number of results that differ
    constexpr int erase_mismatches() {
        int bad = 0;
        for (size_t len = 0; len <= 5; ++len) {
            for (size_t bits = 0; bits < (size_t(1) << len); ++bits) {
                for (size_t j = 0; j < len; ++j) {
                    inplace_vector<int, 5> c;
                    std::array<int, 5> want = {};
                    size_t kept = 0;
                    const int x = int(bits >> j & 1) + 1;
                    for (size_t i = 0; i < len; ++i) {
                        const int e = int(bits >> i & 1) + 1;
                        c.push_back(e);
                        if (e != x) {
                            want[kept++] = e;
                        }
                    }
                    const size_t gone = erase(c, c[j]);
                    bool same = gone == len - kept && c.size() == kept;
                    for (size_t i = 0; same && i < kept; ++i) {
                        same = c[i] == want[i];
                    }
                    bad += same ? 0 : 1;
                }
            }
        }
        return bad;
    }

    // The plain kind's element types (DESIGN 1289)
    enum class Colour : uint16_t { red = 1, green = 2, blue = 3 };

    struct Mixed {
        int i;
        bool b;
        Colour c;
        const int* p;
        constexpr bool operator==(const Mixed&) const = default;
    };

    constexpr int cells[3] = {10, 20, 30};

    // The bytes kind's trivially copyable elements (DESIGN 1289): a default
    // member initializer makes them not trivially default constructible, so
    // the vector keeps them as bytes. Word may hold a tracked word by the
    // collector's test (8 bytes, aligned to 8), so its slots are zeroed;
    // Picky's constructor from an integer throws for a negative one, after
    // it wrote the slot
    struct Seven {
        int x = 7;
        bool operator==(const Seven&) const = default;
    };

    struct Word {
        int64_t x = 7;
        bool operator==(const Word&) const = default;
    };

    template<class I>
    struct Picky {
        I x = 7;
        Picky() = default;
        explicit Picky(I v) : x(v) {
            if (v < 0) {
                throw std::invalid_argument("negative");
            }
        }
        bool operator==(const Picky&) const = default;
    };

    // An element that is not trivially copyable, a move constructor of its
    // own, and gets the vector's defaulted copy assignment (trivially copy
    // constructible, copy assignable and destructible; DESIGN 1289, its
    // third CORE: line): ended by the size alone too. Its constructor from
    // an integer throws for a negative one, as Picky's; Mover<int64_t>'s
    // slots are zeroed
    template<class I>
    struct Mover {
        I x = 7;
        Mover() = default;
        explicit Mover(I v) : x(v) {
            if (v < 0) {
                throw std::invalid_argument("negative");
            }
        }
        Mover(const Mover&) = default;
        Mover(Mover&& o) noexcept : x(o.x) {}
        Mover& operator=(const Mover&) = default;
        Mover& operator=(Mover&&) = default;
        bool operator==(const Mover&) const = default;
    };

    // The i-th test value of each type: varied, and for the pointers into a
    // static array (a pointer a constant expression may hold) or null
    template<class T>
    constexpr T value(size_t i) {
        if constexpr (std::is_same_v<T, int>) {
            return int(i) * 7 + 1;
        } else if constexpr (std::is_same_v<T, const int*>) {
            return i % 4 == 3 ? nullptr : &cells[i % 3];
        } else if constexpr (std::is_same_v<T, bool>) {
            return i % 3 != 1;
        } else if constexpr (std::is_same_v<T, Colour>) {
            return Colour(i % 3 + 1);
        } else if constexpr (std::is_same_v<T, Seven>) {
            return Seven{int(i) * 7 + 1};
        } else if constexpr (std::is_same_v<T, Word>) {
            return Word{(int64_t(1) << 40) + int64_t(i) * 7 + 1};
        } else if constexpr (std::is_same_v<T, Picky<int>> || std::is_same_v<T, Picky<int64_t>>
                             || std::is_same_v<T, Mover<int>> || std::is_same_v<T, Mover<int64_t>>) {
            return T(decltype(T::x)(i) * 7 + 1);
        } else {
            return Mixed{int(i) + 1, i % 2 == 0, Colour(i % 3 + 1), i % 4 == 3 ? nullptr : &cells[i % 3]};
        }
    }

    // A vector of n values, value(first) onwards
    template<class V>
    constexpr V filled(size_t n, size_t first) {
        V v;
        for (size_t i = 0; i < n; ++i) {
            v.push_back(value<typename V::value_type>(first + i));
        }
        return v;
    }

    // Whether v holds exactly n values, value(first) onwards
    template<class V>
    constexpr bool holds(const V& v, size_t n, size_t first) {
        bool same = v.size() == n;
        for (size_t i = 0; same && i < n; ++i) {
            same = v[i] == value<typename V::value_type>(first + i);
        }
        return same;
    }

    // For every fill k of 0 to N, fresh (the slots past k never written)
    // and shrunk from full by pop_back (written, then left): a copy, a move,
    // and a copy and a move assignment over a vector of every fill j, each
    // holding the source's k values; a default-constructed vector (k = 0,
    // fresh) among them
    template<class T, size_t N>
    constexpr bool copies_in_every_fill() {
        using V = inplace_vector<T, N>;
        bool good = true;
        for (size_t k = 0; k <= N; ++k) {
            for (int shrunk = 0; shrunk < 2; ++shrunk) {
                V v = filled<V>(shrunk != 0 ? N : k, 0);
                while (v.size() > k) {
                    v.pop_back();
                }
                const V copy = v;
                V from = v;
                const V moved = std::move(from);
                good = good && holds(copy, k, 0) && holds(moved, k, 0);
                for (size_t j = 0; j <= N; ++j) {
                    V a = filled<V>(j, 100);
                    a = v;
                    V b = filled<V>(j, 100);
                    V c = v;
                    b = std::move(c);
                    good = good && holds(a, k, 0) && holds(b, k, 0);
                }
            }
        }
        return good;
    }

    // Each of the removing members of copies_after, on a vector of five
    // values of T
    template<class T>
    constexpr void remove_by(inplace_vector<T, 6>& v, int member) {
        const T x = value<T>(1);
        const T y = value<T>(2);
        switch (member) {
        case 0: v.pop_back(); break;
        case 1: v.clear(); break;
        case 2: v.erase(v.begin() + 1); break;
        case 3: v.erase(v.begin() + 1, v.begin() + 3); break;
        case 4: v.resize(2); break;
        case 5: v.resize(2, x); break;
        case 6: v.assign(2, x); break;
        case 7: v.assign_range(std::array<T, 2>{x, y}); break;
        case 8: {
            const std::array<T, 2> a = {x, y};
            v.assign(a.begin(), a.end());
            break;
        }
        case 9: v.assign({x, y}); break;
        case 10: v = {x, y}; break;
        case 11: (void)erase(v, value<T>(2)); break;
        case 12: (void)erase_if(v, [](const T& e) { return e == value<T>(0) || e == value<T>(3); }); break;
        default: {
            inplace_vector<T, 6> small = {x};
            v.swap(small);
            break;
        }
        }
    }

    constexpr int RemovingMembers = 14;

    // After each removing member: a copy, a move and both assignments over
    // a full vector equal to the source, which holds fewer than five
    template<class T>
    constexpr bool copies_after_every_removal() {
        using V = inplace_vector<T, 6>;
        bool good = true;
        for (int member = 0; member < RemovingMembers; ++member) {
            V v = filled<V>(5, 0);
            remove_by(v, member);
            V copy = v;
            const V moved = std::move(copy);
            V a = filled<V>(6, 100);
            a = v;
            V b = filled<V>(6, 100);
            V c = v;
            b = std::move(c);
            good = good && v.size() < 5 && moved == v && a == v && b == v;
        }
        return good;
    }

    // What a vector moved from holds: its elements for a trivially copyable T
    // (DESIGN 1025), none for any other
    template<class T>
    std::vector<T> moved_from(const std::vector<T>& s) {
        return std::is_trivially_copyable_v<T> ? s : std::vector<T>();
    }

    // At run time, the same copies against std::vector: for every fill k,
    // fresh and shrunk from full, a copy, a move (whose source keeps its
    // elements where T is trivially copyable, DESIGN 1025, and is empty
    // otherwise: moved_from) and both
    // assignments over every fill j, compared element by element. The
    // count of vectors that differ
    template<class T, size_t N>
    int differences_from_std() {
        using V = inplace_vector<T, N>;
        const auto differs = [](const V& v, const std::vector<T>& s) {
            bool same = v.size() == s.size();
            for (size_t i = 0; same && i < s.size(); ++i) {
                same = v[i] == T(s[i]);
            }
            return same ? 0 : 1;
        };
        int bad = 0;
        for (size_t k = 0; k <= N; ++k) {
            for (int shrunk = 0; shrunk < 2; ++shrunk) {
                V v;
                std::vector<T> s;
                for (size_t i = 0; i < (shrunk != 0 ? N : k); ++i) {
                    v.push_back(value<T>(i));
                    s.push_back(value<T>(i));
                }
                while (v.size() > k) {
                    v.pop_back();
                    s.pop_back();
                }
                const V copy = v;
                V from = v;
                const V moved = std::move(from);
                bad += differs(v, s) + differs(copy, s) + differs(moved, s) + differs(from, moved_from(s));
                for (size_t j = 0; j <= N; ++j) {
                    V a = filled<V>(j, 100);
                    a = v;
                    V b = filled<V>(j, 100);
                    V c = v;
                    b = std::move(c);
                    bad += differs(a, s) + differs(b, s) + differs(c, moved_from(s));
                }
            }
        }
        return bad;
    }

    // remove_by's members on a std::vector, the model
    template<class T>
    void std_remove_by(std::vector<T>& s, int member) {
        const T x = value<T>(1);
        const T y = value<T>(2);
        switch (member) {
        case 0: s.pop_back(); break;
        case 1: s.clear(); break;
        case 2: s.erase(s.begin() + 1); break;
        case 3: s.erase(s.begin() + 1, s.begin() + 3); break;
        case 4: s.resize(2); break;
        case 5: s.resize(2, x); break;
        case 6: s.assign(2, x); break;
        case 7:
        case 8:
        case 9:
        case 10: s.assign({x, y}); break;
        case 11: (void)std::erase(s, value<T>(2)); break;
        case 12: (void)std::erase_if(s, [](const T& e) { return e == value<T>(0) || e == value<T>(3); }); break;
        default: s.assign({x}); break;
        }
    }

    // Whether v holds what s holds, element by element
    template<class T, size_t N>
    bool same_as(const inplace_vector<T, N>& v, const std::vector<T>& s) {
        bool same = v.size() == s.size();
        for (size_t i = 0; same && i < s.size(); ++i) {
            same = v[i] == s[i];
        }
        return same;
    }

    // Whether every byte of the slots past size() is zero, where the vector
    // zeroes them; true for any other element
    template<class T, size_t N>
    bool zero_past_size(const inplace_vector<T, N>& v) {
        if constexpr (sgcl::detail::InplaceZeroed<T>) {
            const auto* p = reinterpret_cast<const unsigned char*>(v.data() + v.size());
            for (size_t i = 0; i < (N - v.size()) * sizeof(T); ++i) {
                if (p[i] != 0) {
                    return false;
                }
            }
        }
        return true;
    }

    // The values 0 to n - 1, from first on, as a std::vector
    template<class T>
    std::vector<T> std_filled(size_t n, size_t first) {
        std::vector<T> s;
        for (size_t i = 0; i < n; ++i) {
            s.push_back(value<T>(first + i));
        }
        return s;
    }

    // The bytes kind's copies after removals, against std::vector: for every
    // removing member on the source and every removing member on the
    // destination (or none: a full one), a copy, a move (whose source keeps
    // its elements where T is trivially copyable, DESIGN 1025, and is empty
    // otherwise: moved_from), a copy and a
    // move assignment into the destination, and both assignments into a
    // vector moved from; then the same removal again on each copy. The count
    // of vectors that differ from the model or hold a byte past the size
    // that is not zero where the slots are zeroed
    template<class T>
    int removals_against_std() {
        using V = inplace_vector<T, 6>;
        int bad = 0;
        const auto check = [&](const V& v, const std::vector<T>& s) {
            bad += same_as(v, s) && zero_past_size(v) ? 0 : 1;
        };
        for (int member = 0; member < RemovingMembers; ++member) {
            V v = filled<V>(5, 0);
            std::vector<T> s = std_filled<T>(5, 0);
            remove_by(v, member);
            std_remove_by(s, member);
            check(v, s);
            V copy = v;
            V from = v;
            V moved = std::move(from);
            check(copy, s);
            check(moved, s);
            check(from, moved_from(s));
            for (int other = -1; other < RemovingMembers; ++other) {
                V a = filled<V>(6, 100);
                V b = filled<V>(6, 100);
                if (other >= 0) {
                    a = filled<V>(5, 100);
                    b = filled<V>(5, 100);
                    remove_by(a, other);
                    remove_by(b, other);
                }
                a = v;
                V c = v;
                b = std::move(c);
                check(a, s);
                check(b, s);
                check(c, moved_from(s));
                V d = filled<V>(6, 100);
                V e = std::move(d);
                d = v;
                e = std::move(d);
                check(d, moved_from(s));
                check(e, s);
            }
            for (int again = 0; again < RemovingMembers; ++again) {
                // pop_back and the two erase forms need the elements they name
                const size_t needs = again == 0 ? 1 : again == 2 ? 2 : again == 3 ? 3 : 0;
                if (s.size() < needs) {
                    continue;
                }
                V a = v;
                std::vector<T> t = s;
                remove_by(a, again);
                std_remove_by(t, again);
                check(a, t);
                V b = filled<V>(6, 100);
                b = a;
                check(b, t);
            }
        }
        return bad;
    }

    // A constructor that throws at the end and in the middle of a vector of
    // three: the vector keeps its elements (and, where its slots are zeroed,
    // a zero past them), and its copies, moves and assignments into a
    // cleared, a full and a moved-from vector equal the model; then elements
    // made in the slot that threw. The count of vectors that differ
    template<class T>
    int throws_against_std() {
        using V = inplace_vector<T, 6>;
        using I = decltype(T::x);
        int bad = 0;
        const auto check = [&](const V& v, const std::vector<T>& s) {
            bad += same_as(v, s) && zero_past_size(v) ? 0 : 1;
        };
        for (int where = 0; where < 4; ++where) {
            V v = filled<V>(3, 0);
            std::vector<T> s = std_filled<T>(3, 0);
            bool threw = false;
            try {
                if (where == 0) {
                    v.emplace_back(I(-1));
                } else if (where == 1) {
                    (void)v.try_emplace_back(I(-1));
                } else if (where == 2) {
                    v.unchecked_emplace_back(I(-1));
                } else {
                    v.emplace(v.begin() + 1, I(-1));
                }
            } catch (const std::invalid_argument&) {
                threw = true;
            }
            bad += threw ? 0 : 1;
            check(v, s);
            V a = filled<V>(6, 100);
            a.clear();
            a = v;
            check(a, s);
            V b = filled<V>(6, 100);
            b = v;
            check(b, s);
            V c = filled<V>(6, 100);
            V d = std::move(c);
            c = v;
            d = std::move(c);
            check(d, s);
            V copy = v;
            check(copy, s);
            v.emplace_back(I(5));
            s.emplace_back(I(5));
            check(v, s);
            V e = filled<V>(1, 100);
            e = v;
            check(e, s);
        }
        return bad;
    }
}

// The plain kind's class (DESIGN 1289): trivially copyable, copied and moved
// trivially, and of the size it had: N * sizeof(T) bytes of slots, then the
// size in the smallest unsigned type that holds N, the whole rounded up to
// alignof(T). Mixed: int at 0, bool at 4, Colour at 6, the pointer at 8, 16
// bytes
static_assert(sizeof(Mixed) == 16 && alignof(Mixed) == 8);
static_assert(std::is_trivially_copyable_v<inplace_vector<int, 4>>);
static_assert(std::is_trivially_copyable_v<inplace_vector<const int*, 3>>);
static_assert(std::is_trivially_copyable_v<inplace_vector<bool, 3>>);
static_assert(std::is_trivially_copyable_v<inplace_vector<Colour, 5>>);
static_assert(std::is_trivially_copyable_v<inplace_vector<Mixed, 3>>);
static_assert(std::is_trivially_copy_constructible_v<inplace_vector<Mixed, 3>>
    && std::is_trivially_move_constructible_v<inplace_vector<Mixed, 3>>
    && std::is_trivially_copy_assignable_v<inplace_vector<Mixed, 3>>
    && std::is_trivially_move_assignable_v<inplace_vector<Mixed, 3>>
    && std::is_trivially_destructible_v<inplace_vector<Mixed, 3>>);
static_assert(sizeof(inplace_vector<int, 4>) == 20 && alignof(inplace_vector<int, 4>) == 4);   // 16 + 1, to 4
static_assert(sizeof(inplace_vector<const int*, 3>) == 32);                                   // 24 + 1, to 8
static_assert(sizeof(inplace_vector<bool, 3>) == 4);                                          // 3 + 1
static_assert(sizeof(inplace_vector<bool, 255>) == 256);                                      // 255 + 1
static_assert(sizeof(inplace_vector<Colour, 5>) == 12);                                       // 10 + 1, to 2
static_assert(sizeof(inplace_vector<Mixed, 3>) == 56);                                        // 48 + 1, to 8
static_assert(sizeof(inplace_vector<int, 300>) == 1204);                                      // 1200 + 2, to 4

namespace {
    // Whether std::bit_cast<To> of a value-initialized V is a constant
    // expression: a constant template argument must be one
    template<class V, class To>
    concept BitCastIsConstant = requires { typename std::integral_constant<int, (std::bit_cast<To>(V()), 0)>; };

    // The plain kind's layout written out with a plain array: 3 bytes of
    // slots and the size, no padding
    struct PlainArraySlots {
        unsigned char slots[3];
        uint8_t size;
    };
}

// The slots stay a union's member (DESIGN 1289): std::bit_cast of a class
// with a union subobject is no constant expression ([bit.cast] 3.1), so the
// vector's is refused there, where the same layout with a plain array is
// accepted. This fails on a plain array member of T, the form whose
// defaulted copy read slots never written ([basic.indet] 2), and so on the
// header before DESIGN 1289; at run time bit_cast is unchanged
// (PlainKindCopiesAtRunTime)
static_assert(sizeof(inplace_vector<unsigned char, 3>) == 4 && sizeof(inplace_vector<unsigned char, 7>) == 8);
static_assert(BitCastIsConstant<PlainArraySlots, uint32_t>);
static_assert(!BitCastIsConstant<inplace_vector<unsigned char, 3>, uint32_t>);
static_assert(!BitCastIsConstant<inplace_vector<unsigned char, 7>, uint64_t>);

// The bytes kind's trivially copyable elements (DESIGN 1289): not the plain
// kind, Word's and Picky<int64_t>'s slots zeroed, every one ended by the
// size alone, and the vector's copy, move and assignments the defaulted
// ones, which copy bytes
static_assert(std::is_trivially_copyable_v<Seven> && !std::is_trivially_default_constructible_v<Seven>);
static_assert(std::is_trivially_copyable_v<Word> && !std::is_trivially_default_constructible_v<Word>);
static_assert(std::is_trivially_copyable_v<Picky<int>> && std::is_trivially_copyable_v<Picky<int64_t>>);
static_assert(!sgcl::detail::InplacePlain<Seven> && !sgcl::detail::InplaceZeroed<Seven>);
static_assert(!sgcl::detail::InplacePlain<Word> && sgcl::detail::InplaceZeroed<Word>);
static_assert(!sgcl::detail::InplacePlain<Picky<int>> && !sgcl::detail::InplaceZeroed<Picky<int>>);
static_assert(!sgcl::detail::InplacePlain<Picky<int64_t>> && sgcl::detail::InplaceZeroed<Picky<int64_t>>);
static_assert(sgcl::detail::InplaceEndsBySize<Seven> && sgcl::detail::InplaceEndsBySize<Word>);
static_assert(sgcl::detail::InplaceEndsBySize<Picky<int>> && sgcl::detail::InplaceEndsBySize<Picky<int64_t>>);
static_assert(std::is_trivially_copyable_v<inplace_vector<Seven, 6>> && std::is_trivially_copyable_v<inplace_vector<Word, 6>>);

// Mover (DESIGN 1289, the third CORE: line): not trivially copyable, an
// implicit-lifetime type (a trivial eligible copy constructor and a trivial
// destructor, [class.prop] 9), ended by the size alone; the vector's copy
// constructor and copy assignment the defaulted ones, its move members its
// own (they move element by element and empty the source)
static_assert(!std::is_trivially_copyable_v<Mover<int>> && !std::is_trivially_copyable_v<Mover<int64_t>>);
static_assert(std::is_trivially_copy_constructible_v<Mover<int>> && std::is_trivially_copy_assignable_v<Mover<int>>
    && std::is_trivially_destructible_v<Mover<int>> && !std::is_trivially_move_constructible_v<Mover<int>>);
#if defined(__cpp_lib_is_implicit_lifetime)
static_assert(std::is_implicit_lifetime_v<Mover<int>> && std::is_implicit_lifetime_v<Mover<int64_t>>);
#endif
static_assert(!sgcl::detail::InplacePlain<Mover<int>> && !sgcl::detail::InplaceZeroed<Mover<int>>);
static_assert(!sgcl::detail::InplacePlain<Mover<int64_t>> && sgcl::detail::InplaceZeroed<Mover<int64_t>>);
static_assert(sgcl::detail::InplaceEndsBySize<Mover<int>> && sgcl::detail::InplaceEndsBySize<Mover<int64_t>>);
static_assert(std::is_trivially_copy_constructible_v<inplace_vector<Mover<int>, 6>>
    && std::is_trivially_copy_assignable_v<inplace_vector<Mover<int>, 6>>
    && !std::is_trivially_move_constructible_v<inplace_vector<Mover<int>, 6>>
    && !std::is_trivially_move_assignable_v<inplace_vector<Mover<int>, 6>>);

// A copy, a move and both assignments in every fill state, and after every
// removing member, as constant expressions
static_assert(copies_in_every_fill<int, 4>());
static_assert(copies_in_every_fill<const int*, 4>());
static_assert(copies_in_every_fill<bool, 4>());
static_assert(copies_in_every_fill<Colour, 4>());
static_assert(copies_in_every_fill<Mixed, 4>());
static_assert(copies_after_every_removal<int>());
static_assert(copies_after_every_removal<const int*>());
static_assert(copies_after_every_removal<bool>());
static_assert(copies_after_every_removal<Colour>());
static_assert(copies_after_every_removal<Mixed>());
static_assert([] {
    const inplace_vector<Mixed, 3> d;
    inplace_vector<Mixed, 3> e = d;
    inplace_vector<Mixed, 3> f = std::move(e);
    return d.empty() && f.empty();
}());

// After every member that removes elements of the plain kind, a copy, a
// move, their assignments and a comparison are constant expressions: they
// were not, since the removal ended the int's lifetime and the defaulted
// copy reads all N slots (DESIGN 1287)
static_assert(copies_after(pop_back, 4));
static_assert(copies_after(clear, 0));
static_assert(copies_after(erase_one, 4));
static_assert(copies_after(erase_two, 3));
static_assert(copies_after(resize_down, 2));
static_assert(copies_after(resize_down_value, 2));
static_assert(copies_after(assign_fewer, 2));
static_assert(copies_after(assign_range_fewer, 2));
static_assert(copies_after(assign_iterators_fewer, 2));
static_assert(copies_after(assign_list_fewer, 2));
static_assert(copies_after(operator_assign_fewer, 2));
static_assert(copies_after(erase_value, 4));
static_assert(copies_after(erase_odd, 2));
static_assert(copies_after(swap_smaller, 1));

// erase of an element of the vector in a constant expression: the copy of
// the value was skipped there, and {1, 2, 1, 2} with c[0] gave {2, 1}
// (DESIGN 1287)
static_assert(erase_mismatches() == 0);
static_assert([] {
    inplace_vector<int, 4> c = {1, 2, 1, 2};
    const size_t gone = erase(c, c[0]);
    return gone == 2 && c.size() == 2 && c[0] == 2 && c[1] == 2;
}());

TEST(InplaceVectorConstant, TheSameChecksAtRunTime) {
    EXPECT_TRUE(copies_after(pop_back, 4));
    EXPECT_TRUE(copies_after(clear, 0));
    EXPECT_TRUE(copies_after(erase_one, 4));
    EXPECT_TRUE(copies_after(erase_two, 3));
    EXPECT_TRUE(copies_after(resize_down, 2));
    EXPECT_TRUE(copies_after(resize_down_value, 2));
    EXPECT_TRUE(copies_after(assign_fewer, 2));
    EXPECT_TRUE(copies_after(assign_range_fewer, 2));
    EXPECT_TRUE(copies_after(assign_iterators_fewer, 2));
    EXPECT_TRUE(copies_after(assign_list_fewer, 2));
    EXPECT_TRUE(copies_after(operator_assign_fewer, 2));
    EXPECT_TRUE(copies_after(erase_value, 4));
    EXPECT_TRUE(copies_after(erase_odd, 2));
    EXPECT_TRUE(copies_after(swap_smaller, 1));
    EXPECT_EQ(erase_mismatches(), 0);
}

// The plain kind's copies at run time (DESIGN 1289): the constant checks
// again, the copies against std::vector in every fill state, and the slots
// still at the object's start (the layout it had)
TEST(InplaceVectorConstant, PlainKindCopiesAtRunTime) {
    EXPECT_TRUE((copies_in_every_fill<int, 4>()));
    EXPECT_TRUE((copies_in_every_fill<const int*, 4>()));
    EXPECT_TRUE((copies_in_every_fill<bool, 4>()));
    EXPECT_TRUE((copies_in_every_fill<Colour, 4>()));
    EXPECT_TRUE((copies_in_every_fill<Mixed, 4>()));
    EXPECT_TRUE(copies_after_every_removal<int>());
    EXPECT_TRUE(copies_after_every_removal<const int*>());
    EXPECT_TRUE(copies_after_every_removal<bool>());
    EXPECT_TRUE(copies_after_every_removal<Colour>());
    EXPECT_TRUE(copies_after_every_removal<Mixed>());

    EXPECT_EQ((differences_from_std<int, 4>()), 0);
    EXPECT_EQ((differences_from_std<int, 300>()), 0);
    EXPECT_EQ((differences_from_std<const int*, 4>()), 0);
    EXPECT_EQ((differences_from_std<bool, 4>()), 0);
    EXPECT_EQ((differences_from_std<Colour, 4>()), 0);
    EXPECT_EQ((differences_from_std<Mixed, 4>()), 0);

    // std::bit_cast at run time gives the object's bytes: the slots, then
    // the size (a full vector: no slot past the size, so no indeterminate
    // bit, [bit.cast] 2)
    const inplace_vector<unsigned char, 3> full = {1, 2, 3};
    const auto bytes = std::bit_cast<std::array<unsigned char, 4>>(full);
    EXPECT_EQ(bytes, (std::array<unsigned char, 4>{1, 2, 3, 3}));
    uint32_t word = std::bit_cast<uint32_t>(full);
    EXPECT_EQ(std::memcmp(&word, bytes.data(), sizeof word), 0);

    inplace_vector<Mixed, 3> m;
    inplace_vector<int, 4> i;
    EXPECT_EQ(static_cast<const void*>(m.data()), static_cast<const void*>(&m));
    EXPECT_EQ(static_cast<const void*>(i.data()), static_cast<const void*>(&i));
}

// The bytes kind's trivially copyable elements at run time (DESIGN 1289):
// their copies, moves and assignments after removals and after a throwing
// constructor, against std::vector
TEST(InplaceVectorConstant, BytesKindCopiesAfterRemovals) {
    EXPECT_EQ(removals_against_std<Seven>(), 0);
    EXPECT_EQ(removals_against_std<Word>(), 0);
    EXPECT_EQ(removals_against_std<Picky<int>>(), 0);
    EXPECT_EQ(removals_against_std<Picky<int64_t>>(), 0);
    EXPECT_EQ((differences_from_std<Seven, 4>()), 0);
    EXPECT_EQ((differences_from_std<Word, 4>()), 0);
    EXPECT_EQ(throws_against_std<Picky<int>>(), 0);
    EXPECT_EQ(throws_against_std<Picky<int64_t>>(), 0);

    // Mover: its defaulted copy assignment copies bytes, its move members
    // empty the source
    EXPECT_EQ(removals_against_std<Mover<int>>(), 0);
    EXPECT_EQ(removals_against_std<Mover<int64_t>>(), 0);
    EXPECT_EQ((differences_from_std<Mover<int>, 4>()), 0);
    EXPECT_EQ((differences_from_std<Mover<int64_t>, 4>()), 0);
    EXPECT_EQ(throws_against_std<Mover<int>>(), 0);
    EXPECT_EQ(throws_against_std<Mover<int64_t>>(), 0);
}
