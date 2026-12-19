//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A program's own range whose begin() or end(), the program's code, moves the
// range itself: it grows the vector of records the range lies in, whose old
// buffer, the range among it, the collector then sweeps (DESIGN 1624). Each
// operation of the range, and its iterator's dereference, counts a call made
// on a destroyed range (a mark word its destructor clears, as the encoding
// tests' jkid and skid carry), so that core's iteration calling end() on the
// range begin() destroyed, or reading an element through it, is seen in a
// build that has no means of its own to see it. Two ranges: one of numbers
// with a forward iterator of its own (core's iteration of it alone), one of
// records with pointers for iterators (random access: avro's writer walks it
// by an element's index as well). And a map of records keyed by text (DESIGN
// 1650), with find or without one, its iterator a pointer or a class of its
// own, whose begin(), end(), find or the end() that follows a find does the
// same; no test follows an iterator's own step (DESIGN 1651), so none fires
#pragma once

#include <sgcl/core/collector.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/vector.h>

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string>
#include <type_traits>
#include <utility>

namespace moving_range {
    using namespace sgcl;

    constexpr uint64_t Alive = 0xA11CEA11CEull;
    constexpr uint64_t Dead = 0xDEADull;

    enum class at { none, begin, end, find, found_end };

    inline int dead_seen = 0;    // calls of the program's code made on a destroyed range
    inline int fires = 0;
    inline at armed = at::none;  // the operation that moves a range marked to fire, once
    inline void (*grow)() = nullptr;

    inline void look(uint64_t magic) {
        if (magic != Alive) {
            ++dead_seen;
        }
    }

    // The operation armed, on a range marked to fire: the holder grown, the
    // old buffer swept (twice: what the first leaves to the next cycle)
    inline void fire(bool trigger, at which) {
        if (trigger && armed == which) {
            armed = at::none;
            ++fires;
            grow();
            collector::force_collect(true);
            collector::force_collect(true);
        }
    }

    struct numbers {
        sgcl::vector<int64_t> v;
        bool trigger = false;
        uint64_t magic = Alive;

        using value_type = int64_t;

        struct iterator {
            using value_type = int64_t;
            using difference_type = std::ptrdiff_t;
            using iterator_category = std::forward_iterator_tag;

            const numbers* owner = nullptr;
            const int64_t* p = nullptr;

            const int64_t& operator*() const {
                static const int64_t None = 0;
                if (owner->magic != Alive) {
                    ++dead_seen;
                    return None;   // nothing read of the destroyed range's elements
                }
                return *p;
            }
            iterator& operator++() {
                ++p;
                return *this;
            }
            iterator operator++(int) {
                iterator t = *this;
                ++p;
                return t;
            }
            friend bool operator==(const iterator& a, const iterator& b) noexcept {
                return a.p == b.p;
            }
        };

        numbers() = default;
        numbers(const numbers&) = default;
        numbers& operator=(const numbers&) = default;
        template<class It>
        numbers(It b, It e) {
            for (; b != e; ++b) {
                v.push_back(*b);
            }
        }
        ~numbers() {
            *static_cast<volatile uint64_t*>(&magic) = Dead;
        }

        iterator begin() const {
            look(magic);
            const int64_t* d = v.data();   // read before the code that may destroy this range
            fire(trigger, at::begin);
            return iterator{this, d};
        }
        iterator end() const {
            look(magic);
            const int64_t* d = v.data() + v.size();
            fire(trigger, at::end);
            return iterator{this, d};
        }
        size_t size() const {
            look(magic);
            return v.size();
        }
        void push_back(int64_t x) {
            v.push_back(x);
        }
        void clear() {
            v.clear();
        }
    };

    struct item {
        int64_t n = 0;
        void describe(field_list& f) {
            f.add("n", n);
        }
    };

    struct items {
        sgcl::vector<item> v;
        bool trigger = false;
        uint64_t magic = Alive;

        using value_type = item;

        items() = default;
        items(const items&) = default;
        items& operator=(const items&) = default;
        template<class It>
        items(It b, It e) {
            for (; b != e; ++b) {
                v.push_back(*b);
            }
        }
        ~items() {
            *static_cast<volatile uint64_t*>(&magic) = Dead;
        }

        const item* begin() const {
            look(magic);
            const item* d = v.data();
            fire(trigger, at::begin);
            return d;
        }
        const item* end() const {
            look(magic);
            const item* d = v.data() + v.size();
            fire(trigger, at::end);
            return d;
        }
        size_t size() const {
            look(magic);
            return v.size();
        }
        void push_back(const item& x) {
            v.push_back(x);
        }
        void clear() {
            v.clear();
        }
    };

    struct holder {
        numbers xs;
        items rs;
        int64_t tail = 0;
        void describe(field_list& f) {
            f.add("xs", xs);
            f.add("rs", rs);
            f.add("tail", tail);
        }
    };

    struct root {
        sgcl::vector<holder> hs;
        void describe(field_list& f) {
            f.add("hs", hs);
        }
    };

    // A map of the program's own: its entries in a vector; an entry's record
    // says that it was read through a destroyed map by its own mark
    struct marked_item {
        int64_t n = 0;
        uint64_t magic = Alive;

        marked_item() = default;
        marked_item(int64_t x) : n(x) {}
        marked_item(const marked_item& o) : n(o.n) {
            look(o.magic);
        }
        marked_item& operator=(const marked_item& o) {
            look(o.magic);
            n = o.n;
            return *this;
        }
        ~marked_item() {
            *static_cast<volatile uint64_t*>(&magic) = Dead;
        }
        void describe(field_list& f) {
            look(magic);
            f.add("n", n);
        }
        friend bool operator==(const marked_item& a, const marked_item& b) noexcept {
            return a.n == b.n;
        }
    };

    template<bool Finds, bool OwnSteps>
    struct entries {
        using key_type = std::string;   // holds no tracked word: the iterator's None is static
        using mapped_type = marked_item;
        using value_type = std::pair<std::string, marked_item>;

        struct iterator {
            using value_type = entries::value_type;
            using difference_type = std::ptrdiff_t;
            using iterator_category = std::forward_iterator_tag;

            const entries* owner = nullptr;
            const value_type* p = nullptr;

            const value_type& operator*() const {
                static const value_type None;
                if (owner->magic != Alive) {
                    ++dead_seen;
                    return None;
                }
                return *p;
            }
            const value_type* operator->() const {
                return &**this;
            }
            iterator& operator++() {
                look(owner->magic);
                ++p;
                return *this;
            }
            iterator operator++(int) {
                iterator t = *this;
                ++*this;
                return t;
            }
            friend bool operator==(const iterator& a, const iterator& b) noexcept {
                return a.p == b.p;
            }
        };
        using const_iterator = std::conditional_t<OwnSteps, iterator, const value_type*>;

        sgcl::vector<value_type> v;
        bool trigger = false;
        mutable bool found = false;   // the last call was find
        uint64_t magic = Alive;

        entries() = default;
        entries(const entries&) = default;
        entries& operator=(const entries&) = default;
        ~entries() {
            *static_cast<volatile uint64_t*>(&magic) = Dead;
        }

        const_iterator place(const value_type* p) const {
            if constexpr (OwnSteps) {
                return iterator{this, p};
            } else {
                return p;
            }
        }
        const_iterator begin() const {
            look(magic);
            const const_iterator i = place(v.data());   // read before the code that may destroy this map
            found = false;
            fire(trigger, at::begin);
            return i;
        }
        const_iterator end() const {
            look(magic);
            const const_iterator i = place(v.data() + v.size());
            const at which = found ? at::found_end : at::end;
            found = false;
            fire(trigger, which);
            return i;
        }
        size_t size() const {
            look(magic);
            return v.size();
        }
        const_iterator find(const std::string& k) const requires Finds {
            look(magic);
            const value_type* p = v.data();
            const value_type* const stop = p + v.size();
            while (p != stop && !(p->first == k)) {
                ++p;
            }
            const const_iterator i = place(p);
            found = true;
            fire(trigger, at::find);
            return i;
        }
        marked_item& operator[](const std::string& k) {
            for (auto& e : v) {
                if (e.first == k) {
                    return e.second;
                }
            }
            v.push_back(value_type(k, marked_item()));
            return v.back().second;
        }
        void clear() {
            v.clear();
        }
    };

    template<class M>
    struct map_holder {
        M m;
        int64_t tail = 0;
        void describe(field_list& f) {
            f.add("m", m);
            f.add("tail", tail);
        }
    };

    template<class M>
    struct map_root {
        sgcl::vector<map_holder<M>> hs;
        void describe(field_list& f) {
            f.add("hs", hs);
        }
    };

    template<class M>
    inline map_root<M>* grown_map = nullptr;

    template<class M>
    void grow_map_root() {
        for (int k = 0; k < 4096; ++k) {
            grown_map<M>->hs.push_back(map_holder<M>());
        }
    }

    // Four holders of a map of n entries each ("a", "b", ... to the numbers
    // 10 k, 10 k + 1, ..., put in from the last key to the first); the
    // second's marked to fire
    template<class M>
    void fill_maps(map_root<M>& r, int n, bool fires_here) {
        for (int64_t k = 0; k < 4; ++k) {
            map_holder<M> h;
            for (int64_t i = n; i-- > 0;) {
                h.m[std::string(1, char('a' + i))] = marked_item(k * 10 + i);
            }
            h.m.trigger = fires_here && k == 1;
            h.tail = 100 + k;
            r.hs.push_back(h);
        }
    }

    inline root* grown = nullptr;

    inline void grow_root() {
        for (int k = 0; k < 4096; ++k) {
            grown->hs.push_back(holder());
        }
    }

    // Four holders of two numbers and two items each; the second's numbers
    // (or items) marked to fire
    inline void fill(root& r, bool numbers_fire, bool items_fire) {
        for (int64_t k = 0; k < 4; ++k) {
            holder h;
            h.xs.push_back(k);
            h.xs.push_back(k * 3);
            h.xs.trigger = numbers_fire && k == 1;
            h.rs.push_back(item{k * 10});
            h.rs.push_back(item{k * 10 + 1});
            h.rs.trigger = items_fire && k == 1;
            h.tail = 100 + k;
            r.hs.push_back(h);
        }
    }
}
