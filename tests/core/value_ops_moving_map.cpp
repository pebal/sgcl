//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Core's checked walk of a program's own map (ValueOps::for_each_entry_checked,
// DESIGN 1650): the map's size(), begin(), end() and find, its keys' making,
// text and copies and its values' copies are the program's code, any of which
// may destroy the map; the walk's test stands after each, before core touches
// the map, an entry or an iterator of it again. No test follows an iterator's
// own operation (DESIGN 1651), so none is armed, but each counts as a touch.
// Each operation of the map, of its iterator and of its key's and value's
// types here counts a call made once the map is gone (a flag the armed
// operation sets: the map itself stays, so that a wrong touch is counted, not
// undefined; a copy counts where its source lies in the map, not between the
// walk's own copies), and each is armed in turn at every call the walk makes
// of it, in every form: the map's own order, the found key order in its
// frames and past them, the copied one, the gathered places. The encoding tools' walks over a map really destroyed:
// tests/encoding/graph_checked_walks.cpp, tests/encoding/avro_kept_places.cpp.
#include <sgcl/core/field_list.h>
#include <sgcl/core/string.h>
#include <sgcl/core/detail/value_ops.h>

#include <gtest/gtest.h>

#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iterator>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

using namespace sgcl;
using sgcl::detail::EntryOrder;
using sgcl::detail::KeyOrderForm;

namespace value_ops_moving_map {
    enum class op { none, size, begin, end, find, key_make, key_copy, value_copy, text, count_ };

    constexpr const char* Names[] = {"none", "size", "begin", "end", "find", "key_make", "key_copy", "value_copy", "text"};

    op armed = op::none;   // the operation that ends the map
    int at_call = 0;       // at which of its calls
    int calls = 0;         // of it so far
    bool gone = false;     // the map is destroyed
    int dead = 0;          // the map's, its iterator's or an entry's code run, or an entry given, after that

    const void* entries_from = nullptr;   // the bytes the map's entries lie in
    const void* entries_to = nullptr;

    void touched() {
        if (gone) {
            ++dead;
        }
    }

    void fire(op o) {
        if (o == armed && ++calls == at_call) {
            gone = true;
        }
    }

    void ran(op o) {
        touched();
        fire(o);
    }

    // A copy made from *from
    void copied(op o, const void* from) {
        if (!std::less<>()(from, entries_from) && std::less<>()(from, entries_to)) {
            touched();
        }
        fire(o);
    }

    // A key of the program's own text; without moves of its own (any class
    // with a copy constructor declared by hand) a move runs its copy
    template<bool Moves>
    struct key_of {
        int64_t k = 0;

        key_of() noexcept {
            fire(op::key_make);
        }
        key_of(int64_t x) : k(x) {}
        key_of(const key_of& o) : k(o.k) {
            copied(op::key_copy, &o);
        }
        key_of(key_of&& o) noexcept requires Moves : k(o.k) {}
        key_of& operator=(const key_of& o) {
            k = o.k;
            copied(op::key_copy, &o);
            return *this;
        }
        key_of& operator=(key_of&& o) noexcept requires Moves {
            k = o.k;
            return *this;
        }
        string to_text() const {
            ran(op::text);
            return string(std::to_string(k));
        }
        static optional<key_of> from_text(const string& s) {
            return key_of{std::stoll(std::string(s.as_string_view()))};
        }
        friend bool operator==(const key_of& a, const key_of& b) noexcept {
            return a.k == b.k;
        }
    };
    using own_key = key_of<true>;
    using copied_key = key_of<false>;

    struct own_value {
        int64_t n = 0;

        own_value() = default;
        own_value(int64_t x) : n(x) {}
        own_value(const own_value& o) : n(o.n) {
            copied(op::value_copy, &o);
        }
        own_value(own_value&& o) noexcept : n(o.n) {}
        own_value& operator=(const own_value&) = default;
        own_value& operator=(own_value&&) = default;
        void describe(field_list& f) {
            f.add("n", n);
        }
    };

    template<class K>
    K key_at(int64_t i) {
        if constexpr (std::is_same_v<K, std::string>) {
            return std::to_string(i);
        } else {
            return K(i);
        }
    }

    // The map: its entries in a vector, its iterator a pointer to them or a
    // class of its own, find or none, its count as it is or a smaller one
    template<class K, bool Finds, bool OwnSteps>
    struct moving_map {
        using key_type = K;
        using mapped_type = own_value;
        using value_type = std::pair<K, own_value>;

        struct iterator {
            using value_type = moving_map::value_type;
            using difference_type = std::ptrdiff_t;
            using iterator_category = std::forward_iterator_tag;

            const value_type* p = nullptr;

            const value_type& operator*() const {
                touched();
                return *p;
            }
            const value_type* operator->() const {
                touched();
                return p;
            }
            iterator& operator++() {
                touched();
                ++p;
                return *this;
            }
            iterator operator++(int) {
                iterator t = *this;
                ++*this;
                return t;
            }
            friend bool operator==(const iterator& a, const iterator& b) noexcept {
                touched();
                return a.p == b.p;
            }
        };
        using const_iterator = std::conditional_t<OwnSteps, iterator, const value_type*>;

        std::vector<value_type> v;
        size_t says = SIZE_MAX;

        size_t size() const {
            ran(op::size);
            return says == SIZE_MAX ? v.size() : says;
        }
        const_iterator begin() const {
            ran(op::begin);
            return const_iterator{v.data()};
        }
        const_iterator end() const {
            ran(op::end);
            return const_iterator{v.data() + v.size()};
        }
        const_iterator find(const K& k) const requires Finds {
            ran(op::find);
            for (const value_type& e : v) {
                if (e.first == k) {
                    return const_iterator{&e};
                }
            }
            return const_iterator{v.data() + v.size()};
        }
        own_value& operator[](const K& k) {
            for (value_type& e : v) {
                if (e.first == k) {
                    return e.second;
                }
            }
            v.emplace_back(k, own_value{});
            return v.back().second;
        }
    };

    bool alive(void*) {
        return !gone;
    }

    // Each operation armed at each of its calls in a walk of n entries in
    // the given order: the walk ends with false, with nothing of the map
    // touched past the test, or, where the operation has fewer calls, gives
    // every entry. What each operation's calls were, a bit each
    template<class M>
    unsigned walk_each(int n, EntryOrder order, const std::string& name, size_t says = SIZE_MAX) {
        armed = op::none;
        gone = false;
        M m;
        for (int64_t i = n; i-- > 0;) {
            m.v.emplace_back(key_at<typename M::key_type>(i), own_value{i});
        }
        m.says = says;
        entries_from = m.v.data();
        entries_to = m.v.data() + m.v.size();
        auto given_of = [&](detail::CheckFn check, bool* answer) {
            int given = 0;
            *answer = detail::value_ops<M>()->for_each_entry_checked(&m, &given, [](void* c, std::string_view, const void*, const void* node) {
                if (gone || node) {
                    ++dead;
                }
                ++*static_cast<int*>(c);
                return true;
            }, order, check, nullptr);
            return given;
        };
        unsigned ran_ops = 0;
        for (int o = 0; o < int(op::count_); ++o) {
            for (int k = 1;; ++k) {
                armed = op(o);
                at_call = k;
                calls = 0;
                gone = false;
                dead = 0;
                bool answer = false;
                const int given = given_of(&alive, &answer);
                const bool fired = gone;
                armed = op::none;
                gone = false;
                const std::string what = name + " n " + std::to_string(n) + " " + Names[o] + " call " + std::to_string(k);
                EXPECT_EQ(dead, 0) << what << ": the map or an entry of it touched after it was gone";
                EXPECT_EQ(answer, !fired) << what;
                if (!fired) {
                    EXPECT_EQ(given, n) << what;
                    break;   // the walk makes fewer calls of it
                }
                EXPECT_LE(given, n) << what;
                ran_ops |= 1u << o;
                if (k > 8 * n + 16) {
                    ADD_FAILURE() << what << ": more calls than a walk can make";
                    break;
                }
            }
        }
        // no test: the walk whole, whatever the form
        dead = 0;
        bool answer = false;
        EXPECT_EQ(given_of(nullptr, &answer), n) << name;
        EXPECT_TRUE(answer) << name;
        return ran_ops;
    }

    constexpr unsigned bits() {
        return 0;
    }
    template<class... O>
    constexpr unsigned bits(op o, O... r) {
        return (1u << int(o)) | bits(r...);
    }
}

// The map's own order: begin(), end(), a key's text of the program's
TEST(ValueOpsMovingMap, OwnOrder) {
    using namespace value_ops_moving_map;
    for (int n : {0, 1, 3, 20}) {
        EXPECT_EQ((walk_each<moving_map<std::string, true, false>>)(n, EntryOrder::unsorted, "text keys, pointers"), bits(op::begin, op::end));
        EXPECT_EQ((walk_each<moving_map<int64_t, false, true>>)(n, EntryOrder::unsorted_plain, "integer keys, an iterator of its own"), bits(op::begin, op::end));
        EXPECT_EQ((walk_each<moving_map<own_key, true, true>>)(n, EntryOrder::unsorted, "own keys, an iterator of its own"),
                  n ? bits(op::begin, op::end, op::text) : bits(op::begin, op::end));
    }
}

// The found key order: in the frame of 4, of 16 (whose room makes its keys
// before begin()), past both, and a map that gives more entries than its
// size() said; the keys' copies, the finds and the end() each find is
// compared with among the calls
TEST(ValueOpsMovingMap, KeyOrderFound) {
    using namespace value_ops_moving_map;
    using Text = moving_map<std::string, true, false>;
    using Ints = moving_map<int64_t, true, true>;
    using Own = moving_map<own_key, true, true>;
    using Copied = moving_map<copied_key, true, false>;
    static_assert(detail::MapOps<Text>::key_order_form() == KeyOrderForm::found);
    static_assert(std::is_nothrow_default_constructible_v<own_key>);   // the frames' room
    for (int n : {1, 3, 10, 24}) {
        const unsigned own = bits(op::size, op::begin, op::end, op::find, op::key_copy, op::text) | (n <= 16 ? bits(op::key_make) : 0u);
        EXPECT_EQ(walk_each<Text>(n, EntryOrder::sorted, "text keys, pointers"), bits(op::size, op::begin, op::end, op::find));
        EXPECT_EQ(walk_each<Ints>(n, EntryOrder::sorted, "integer keys, an iterator of its own"), bits(op::size, op::begin, op::end, op::find));
        EXPECT_EQ(walk_each<Own>(n, EntryOrder::sorted, "own keys, an iterator of its own"), own);
        EXPECT_EQ(walk_each<Copied>(n, EntryOrder::sorted, "own keys without moves, pointers"), own);
    }
    EXPECT_EQ(walk_each<Own>(6, EntryOrder::sorted, "a count of 2 said", 2),
              bits(op::size, op::begin, op::end, op::find, op::key_make, op::key_copy, op::text));
}

// The copied key order (a map without find): the key's copy before the value
// is read, the value's before the iteration goes on; a key without moves is
// copied again where the copies are put into their block, with nothing of the
// map read after it
TEST(ValueOpsMovingMap, KeyOrderCopied) {
    using namespace value_ops_moving_map;
    using Text = moving_map<std::string, false, false>;
    using Own = moving_map<own_key, false, true>;
    using Copied = moving_map<copied_key, false, false>;
    static_assert(detail::MapOps<Own>::key_order_form() == KeyOrderForm::copied);
    for (int n : {1, 3, 20}) {
        EXPECT_EQ(walk_each<Text>(n, EntryOrder::sorted, "text keys, pointers"), bits(op::begin, op::end, op::value_copy));
        EXPECT_EQ(walk_each<Own>(n, EntryOrder::sorted, "own keys, an iterator of its own"), bits(op::begin, op::end, op::key_copy, op::value_copy, op::text));
        EXPECT_EQ(walk_each<Copied>(n, EntryOrder::sorted, "own keys without moves, pointers"), bits(op::begin, op::end, op::key_copy, op::value_copy, op::text));
    }
}

// The gathered places of a walk whose fn runs no code of the program: text
// keys in the frame's 16 slots and past them, integer keys
TEST(ValueOpsMovingMap, GatheredPlaces) {
    using namespace value_ops_moving_map;
    for (int n : {1, 10, 24}) {
        EXPECT_EQ((walk_each<moving_map<std::string, true, true>>)(n, EntryOrder::sorted_plain, "text keys, an iterator of its own"), bits(op::begin, op::end));
        EXPECT_EQ((walk_each<moving_map<int64_t, true, false>>)(n, EntryOrder::sorted_plain, "integer keys, pointers"), bits(op::begin, op::end));
    }
}
