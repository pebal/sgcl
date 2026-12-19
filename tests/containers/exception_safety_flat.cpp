//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Exception safety of the flat containers (DESIGN 356, 408): every
// operation that makes, copies or moves an element run with a throw at
// each of its points in turn (tests/containers/exception_safety.h), on
// containers of 0, 1 and 9 elements, with a key that is there and one that
// is not. What the pages promise: a single insertion leaves the container
// as it was when the moves of the elements cannot throw; with moves that
// may throw, and for a range, the container is valid (sorted, as many
// keys as values, every element alive accounted for, none read after its
// end), possibly empty.
#include <tests/containers/exception_safety.h>

#include <sgcl/core/flat_map.h>
#include <sgcl/core/flat_set.h>

#include <algorithm>
#include <iterator>

using es::Element;
using es::NothrowElement;

namespace {
    using Content = std::multimap<int, int>;

    template<class C>
    inline constexpr bool is_map = requires { typename C::mapped_type; };

    template<class C>
    inline constexpr bool is_multi = requires(C& c, const typename C::value_type& e) {
        { c.insert(e) } -> std::same_as<typename C::iterator>;
    };

    template<class C>
    struct FlatState {
        using K = typename C::key_type;
        using V = typename C::value_type;

        int base = int(K::alive);
        C c;
        std::optional<K> fresh;
        std::optional<K> old;
        std::optional<K> value;
        std::optional<V> fresh_element;
        std::optional<V> old_element;
        std::vector<V> src;
        Content before;
        int n;

        explicit FlatState(int n)
        : n(n) {
            for (int i = 0; i < n; ++i) {
                if constexpr (is_map<C>) {
                    c.emplace(i, i * 10);
                } else {
                    c.emplace(i);
                }
            }
            fresh.emplace(-1);
            old.emplace(n / 2);
            value.emplace(-10);
            fresh_element.emplace(make(-1, -10));
            old_element.emplace(make(n / 2, -10));
            src.reserve(4);
            for (int k : {102, 100, 103, 101}) {   // unsorted: the sort and the merge run
                src.push_back(make(k, k * 10));
            }
            before = es::content(c);
        }

        static V make(int k, int v) {
            if constexpr (is_map<C>) {
                return V(K(k), K(v));
            } else {
                (void)v;
                return V(k);
            }
        }

        static constexpr int per = is_map<C> ? 2 : 1;

        int extra() const {
            return (fresh ? 1 : 0) + (old ? 1 : 0) + (value ? 1 : 0) + (fresh_element ? per : 0) + (old_element ? per : 0)
                + per * int(src.size());
        }

        // Valid: sorted, the vectors of one length, every element alive
        // accounted for
        void valid() const {
            auto walked = int(std::distance(c.begin(), c.end()));
            EXPECT_EQ(walked, int(c.size()));
            EXPECT_EQ(int(K::alive), base + per * walked + extra());
            int last = std::numeric_limits<int>::min();
            for (const auto& e : c) {
                int k;
                if constexpr (is_map<C>) {
                    k = es::iv(e.first);
                    (void)es::iv(e.second);
                } else {
                    k = es::iv(e);
                }
                EXPECT_TRUE(is_multi<C> ? last <= k : last < k) << "the order broken";
                last = k;
            }
            if constexpr (is_map<C>) {
                EXPECT_EQ(c.keys().size(), c.values().size());
            }
        }

        void reset() {
            c.clear();
            fresh.reset();
            old.reset();
            value.reset();
            fresh_element.reset();
            old_element.reset();
            src.clear();
        }
    };

    std::vector<std::pair<int, int>> pairs(const Content& c) {
        std::vector<std::pair<int, int>> out(c.begin(), c.end());
        std::sort(out.begin(), out.end());
        return out;
    }

    template<class C, class Op, class Expected, class Strong>
    void check_flat(const std::string& what, int n, Op op, Expected expected, Strong strong) {
        es::each_throw(what + " of " + std::to_string(n), [=] { return sgcl::make_tracked<FlatState<C>>(n); }, op,
            [&](FlatState<C>& s, bool threw, unsigned kind) {
                s.valid();
                auto now = es::content(s.c);
                if (threw) {
                    if (strong(s, kind)) {
                        EXPECT_EQ(pairs(now), pairs(s.before)) << "the page promises the container as it was";
                    } else {
                        // valid, and either as it was, empty, or a part of what was there
                        EXPECT_LE(now.size(), std::max(s.before.size(), size_t(s.n + 4)));
                    }
                } else {
                    EXPECT_EQ(pairs(now), pairs(expected(s)));
                }
            });
    }

    template<class C>
    Content inserted(const FlatState<C>& s, int k, int v) {
        Content out = s.before;
        if (is_multi<C> || !out.count(k)) {
            out.emplace(k, is_map<C> ? v : 0);
        }
        return out;
    }

    template<class C>
    void operations(const std::string& name) {
        using K = typename C::key_type;
        // a single insertion is strong when no move of an element may throw
        static constexpr bool nothrow_moves = std::is_nothrow_move_constructible_v<K> && std::is_nothrow_move_assignable_v<K>;
        const auto single = [](const auto&, unsigned) { return nothrow_moves; };
        const auto never = [](const auto&, unsigned) { return false; };
        for (int n : {0, 1, 9}) {
            for (bool there : {false, true}) {
                if (there && !n) {
                    continue;
                }
                const std::string which = there ? " of a key there" : " of a new key";
                auto k_of = [there](const auto& s) { return there ? s.n / 2 : -1; };
                auto element = [there](auto& s) -> auto& { return there ? *s.old_element : *s.fresh_element; };
                auto key = [there](auto& s) -> K& { return there ? *s.old : *s.fresh; };
                auto added = [k_of](auto& s) { return inserted(s, k_of(s), -10); };
                check_flat<C>(name + ": insert(const value_type&)" + which, n, [element](auto& s) { s.c.insert(std::as_const(element(s))); }, added, single);
                check_flat<C>(name + ": insert(value_type&&)" + which, n, [element](auto& s) { s.c.insert(std::move(element(s))); }, added, single);
                check_flat<C>(name + ": insert(hint, const value_type&)" + which, n, [element](auto& s) { s.c.insert(s.c.begin(), std::as_const(element(s))); }, added, single);
                if constexpr (is_map<C>) {
                    check_flat<C>(name + ": emplace(key, value)" + which, n, [key](auto& s) { s.c.emplace(key(s), *s.value); }, added, single);
                    check_flat<C>(name + ": emplace_hint(end, key, value)" + which, n, [key](auto& s) { s.c.emplace_hint(s.c.end(), key(s), *s.value); }, added, single);
                    if constexpr (requires(C& c, const K& k) { c.try_emplace(k, k); }) {
                        check_flat<C>(name + ": try_emplace(const Key&, value)" + which, n, [key](auto& s) { s.c.try_emplace(std::as_const(key(s)), *s.value); }, added, single);
                        check_flat<C>(name + ": try_emplace(Key&&, value)" + which, n, [key](auto& s) { s.c.try_emplace(std::move(key(s)), *s.value); }, added, single);
                        check_flat<C>(name + ": operator[](const Key&)" + which, n, [key](auto& s) { s.c[std::as_const(key(s))]; },
                            [there, k_of](auto& s) { return there ? s.before : inserted(s, k_of(s), 0); }, single);
                        if (there) {
                            check_flat<C>(name + ": take" + which, n, [key](auto& s) { (void)s.c.take(key(s)); },
                                [k_of](auto& s) { Content out = s.before; out.erase(k_of(s)); return out; }, single);
                        }
                    }
                } else {
                    check_flat<C>(name + ": emplace(int)" + which, n, [k_of](auto& s) { s.c.emplace(k_of(s)); }, added, single);
                }
                if (there) {
                    check_flat<C>(name + ": erase(key)" + which, n, [key](auto& s) { s.c.erase(key(s)); },
                        [k_of](auto& s) { Content out = s.before; out.erase(k_of(s)); return out; }, single);
                }
            }
            check_flat<C>(name + ": insert(first, last)", n, [](auto& s) { s.c.insert(s.src.begin(), s.src.end()); },
                [](auto& s) {
                    Content out = s.before;
                    for (int k = 100; k < 104; ++k) {
                        out.emplace(k, is_map<C> ? k * 10 : 0);
                    }
                    return out;
                }, never);
            check_flat<C>(name + ": range constructor", n, [](auto& s) { C made(s.src.begin(), s.src.end()); s.c.swap(made); },
                [](auto&) {
                    Content out;
                    for (int k = 100; k < 104; ++k) {
                        out.emplace(k, is_map<C> ? k * 10 : 0);
                    }
                    return out;
                }, [](const auto&, unsigned) { return true; });
            check_flat<C>(name + ": copy constructor", n, [](auto& s) { C copy(s.c); s.c.swap(copy); },
                [](auto& s) { return s.before; }, [](const auto&, unsigned) { return true; });
            check_flat<C>(name + ": erase_if", n, [](auto& s) {
                    if constexpr (is_map<C>) {
                        erase_if(s.c, [](const auto& e) { return es::iv(e.first) % 2 == 0; });
                    } else {
                        erase_if(s.c, [](const auto& e) { return es::iv(e) % 2 == 0; });
                    }
                },
                [](auto& s) {
                    Content out;
                    for (auto& [k, v] : s.before) {
                        if (k % 2) {
                            out.emplace(k, v);
                        }
                    }
                    return out;
                }, never);
        }
    }
}

TEST(ExceptionSafety_Test, FlatContainers) {
    operations<sgcl::flat_map<Element, Element>>("flat_map");
    operations<sgcl::flat_multimap<Element, Element>>("flat_multimap");
    operations<sgcl::flat_set<Element>>("flat_set");
    operations<sgcl::flat_multiset<Element>>("flat_multiset");
    operations<sgcl::flat_map<NothrowElement, NothrowElement>>("flat_map, a move that cannot throw");
    operations<sgcl::flat_set<NothrowElement>>("flat_set, a move that cannot throw");
}
