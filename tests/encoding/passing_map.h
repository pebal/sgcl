//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A map, a list and a set of the program's own in the four ways an iterator can
// give an entry
// (DESIGN 1657, round 2): by a reference to the map's, by a value, by a
// reference to one the iterator holds itself, and by a reference to one it
// makes in memory of its own. The last three are gone when the iterator steps
// on; a walk that kept their places read what was there after. And the same
// three that keep each value once and an index an element, whose equal
// elements have one place (round 3).
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>

#include <cstddef>
#include <iterator>
#include <type_traits>
#include <utility>

namespace passing {
    using sgcl::pair;
    using sgcl::string;
    using sgcl::tracked_ptr;
    using sgcl::vector;

    enum class entries { own, by_value, in_iterator, made_anew, interned };

    inline const char* name_of(entries e) {
        switch (e) {
            case entries::own: return "the map's own";
            case entries::by_value: return "by value";
            case entries::in_iterator: return "in the iterator";
            case entries::made_anew: return "made anew by the iterator";
            case entries::interned: return "equal ones at one place";
        }
        return "";
    }

    // The iterator over E in those ways
    template<class E, entries Given>
    struct step {
        using value_type = E;
        using difference_type = std::ptrdiff_t;
        using iterator_category = std::forward_iterator_tag;
        using reference = std::conditional_t<Given == entries::by_value, const E, const E&>;

        const E* at = nullptr;
        const E* end = nullptr;
        E in{};                // in_iterator's entry,
        tracked_ptr<E> made;   // and made_anew's

        step() = default;
        step(const E* from, const E* to) : at(from), end(to) {
            take();
        }

        void take() {
            if (at == end) {
                return;
            }
            if constexpr (Given == entries::in_iterator) {
                in = *at;
            } else if constexpr (Given == entries::made_anew) {
                made = sgcl::make_tracked<E>(*at);
            }
        }

        reference operator*() const {
            if constexpr (Given == entries::in_iterator) {
                return in;
            } else if constexpr (Given == entries::made_anew) {
                return *made;
            } else {
                return *at;
            }
        }

        // What an iterator that gives values has in place of a pointer
        struct arrow {
            E of;
            const E* operator->() const {
                return &of;
            }
        };
        auto operator->() const {
            if constexpr (Given == entries::by_value) {
                return arrow{*at};
            } else {
                return &**this;
            }
        }

        step& operator++() {
            ++at;
            take();
            return *this;
        }
        step operator++(int) {
            step t = *this;
            ++*this;
            return t;
        }
        friend bool operator==(const step& a, const step& b) noexcept {
            return a.at == b.at;
        }
    };

    template<class V, entries Given, bool Finds = false>
    struct program_map {
        using key_type = string;
        using mapped_type = V;
        using value_type = pair<string, V>;
        using const_iterator = step<value_type, Given>;

        vector<value_type> v;

        const_iterator begin() const {
            return const_iterator(v.data(), v.data() + v.size());
        }
        const_iterator end() const {
            return const_iterator(v.data() + v.size(), v.data() + v.size());
        }
        size_t size() const {
            return v.size();
        }
        V& operator[](const string& k) {
            for (value_type& e : v) {
                if (e.first == k) {
                    return e.second;
                }
            }
            v.push_back(value_type{k, V{}});
            return v.back().second;
        }
        const_iterator find(const string& k) const requires Finds {
            const value_type* const last = v.data() + v.size();
            const value_type* at = v.data();
            while (at != last && at->first != k) {
                ++at;
            }
            return const_iterator(at, last);
        }
        void clear() {
            v.clear();
        }
    };

    // A list in the same ways, and a set (its elements told apart by their
    // order in it alone)
    template<class V, entries Given>
    struct program_list {
        using value_type = V;
        using const_iterator = step<V, Given>;

        vector<V> v;

        const_iterator begin() const {
            return const_iterator(v.data(), v.data() + v.size());
        }
        const_iterator end() const {
            return const_iterator(v.data() + v.size(), v.data() + v.size());
        }
        size_t size() const {
            return v.size();
        }
        void push_back(const V& e) {
            v.push_back(e);
        }
        void clear() {
            v.clear();
        }
    };

    template<class V, entries Given>
    struct program_set {
        using key_type = V;
        using value_type = V;
        using const_iterator = step<V, Given>;

        vector<V> v;

        const_iterator begin() const {
            return const_iterator(v.data(), v.data() + v.size());
        }
        const_iterator end() const {
            return const_iterator(v.data() + v.size(), v.data() + v.size());
        }
        size_t size() const {
            return v.size();
        }
        void insert(const V& e) {
            v.push_back(e);
        }
        void clear() {
            v.clear();
        }
    };

    // Each value once, and an index an element into them
    template<class V>
    struct value_table {
        vector<V> values;
        vector<int32_t> ids;

        void add(const V& e) {
            int32_t id = 0;
            while (size_t(id) < values.size() && !(values[size_t(id)] == e)) {
                ++id;
            }
            if (size_t(id) == values.size()) {
                values.push_back(e);
            }
            ids.push_back(id);
        }
        void clear() {
            values.clear();
            ids.clear();
        }
    };

    // The elements such a table gives: by steps alone, or by any offset
    template<class V, bool Random>
    struct table_step {
        using value_type = V;
        using difference_type = std::ptrdiff_t;
        using reference = const V&;
        using pointer = const V*;
        using iterator_category = std::conditional_t<Random, std::random_access_iterator_tag, std::forward_iterator_tag>;

        const V* values = nullptr;
        const int32_t* at = nullptr;

        reference operator*() const {
            return values[*at];
        }
        pointer operator->() const {
            return values + *at;
        }
        reference operator[](difference_type n) const {
            return values[at[n]];
        }
        table_step& operator++() {
            ++at;
            return *this;
        }
        table_step operator++(int) {
            return table_step{values, at++};
        }
        table_step& operator--() {
            --at;
            return *this;
        }
        table_step operator--(int) {
            return table_step{values, at--};
        }
        table_step& operator+=(difference_type n) {
            at += n;
            return *this;
        }
        table_step& operator-=(difference_type n) {
            at -= n;
            return *this;
        }
        friend table_step operator+(table_step a, difference_type n) {
            return a += n;
        }
        friend table_step operator+(difference_type n, table_step a) {
            return a += n;
        }
        friend table_step operator-(table_step a, difference_type n) {
            return a -= n;
        }
        friend difference_type operator-(const table_step& a, const table_step& b) {
            return a.at - b.at;
        }
        friend bool operator==(const table_step& a, const table_step& b) {
            return a.at == b.at;
        }
        friend auto operator<=>(const table_step& a, const table_step& b) {
            return a.at <=> b.at;
        }
    };

    template<class V, bool Random = false>
    struct interned_list {
        using value_type = V;
        using const_iterator = table_step<V, Random>;

        value_table<V> t;

        const_iterator begin() const {
            return const_iterator{t.values.data(), t.ids.data()};
        }
        const_iterator end() const {
            return const_iterator{t.values.data(), t.ids.data() + t.ids.size()};
        }
        size_t size() const {
            return t.ids.size();
        }
        void push_back(const V& e) {
            t.add(e);
        }
        void clear() {
            t.clear();
        }
    };

    template<class V>
    struct interned_set {
        using key_type = V;
        using value_type = V;
        using const_iterator = table_step<V, false>;

        value_table<V> t;

        const_iterator begin() const {
            return const_iterator{t.values.data(), t.ids.data()};
        }
        const_iterator end() const {
            return const_iterator{t.values.data(), t.ids.data() + t.ids.size()};
        }
        size_t size() const {
            return t.ids.size();
        }
        void insert(const V& e) {
            t.add(e);
        }
        void clear() {
            t.clear();
        }
    };

    // Two arrays, the keys and the table's indexes: its iterator gives a pair
    // of references by value, so an entry is gone with its step and the value
    // in it is not
    template<class V, bool Finds = false>
    struct interned_map {
        using key_type = string;
        using mapped_type = V;

        struct value_type {
            const string& first;
            const V& second;

            const value_type* operator->() const {
                return this;
            }
        };

        struct const_iterator {
            using value_type = interned_map::value_type;
            using difference_type = std::ptrdiff_t;
            using iterator_category = std::forward_iterator_tag;

            const interned_map* m = nullptr;
            size_t i = 0;

            const value_type operator*() const {
                return value_type{m->keys[i], m->t.values[size_t(m->t.ids[i])]};
            }
            const value_type operator->() const {
                return **this;
            }
            const_iterator& operator++() {
                ++i;
                return *this;
            }
            const_iterator operator++(int) {
                return const_iterator{m, i++};
            }
            friend bool operator==(const const_iterator& a, const const_iterator& b) {
                return a.i == b.i;
            }
        };

        vector<string> keys;
        value_table<V> t;

        const_iterator begin() const {
            return const_iterator{this, 0};
        }
        const_iterator end() const {
            return const_iterator{this, keys.size()};
        }
        size_t size() const {
            return keys.size();
        }
        // (a key not in the map yet, as clone and the test give them)
        void insert_or_assign(const string& k, const V& e) {
            keys.push_back(k);
            t.add(e);
        }
        const_iterator find(const string& k) const requires Finds {
            size_t i = 0;
            while (i < keys.size() && keys[i] != k) {
                ++i;
            }
            return const_iterator{this, i};
        }
        void clear() {
            keys.clear();
            t.clear();
        }
    };
}
