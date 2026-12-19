//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// What detail::ValueOps gives a walk that keeps an element of a container
// across the program's code (DESIGN 1510, 1511): how each kind holds an
// element (element_hold), the node words of for_each_held and
// for_each_held_entry and held_in's answer after an erase (false, the
// element destroyed once and never again, its node freed by a later cycle
// with no destructor), the place of an index element found from the table
// alone (contiguous_place), whether a value's code is the program's
// (calls_program, own_iteration), append and take for a sequence in place,
// and a map's entries in key order with the program's code erasing and
// adding entries between them (for_each_entry_in).
#include <tests/types.h>
#include <tests/common/memory_meter.h>
#include <sgcl/core/array.h>
#include <sgcl/core/deque.h>
#include <sgcl/core/dynamic_array.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/forward_list.h>
#include <sgcl/core/list.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/map.h>
#include <sgcl/core/ordered_map.h>
#include <sgcl/core/ordered_set.h>
#include <sgcl/core/set.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/sorted_set.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/detail/value_ops.h>

#include <array>
#include <cstdio>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace value_ops_holds_test {
    using detail::ElementHold;
    using detail::ElementPlace;
    using detail::EntryOrder;
    using detail::ValueOps;

    // An element that counts its destructions; a moved-from one counts none
    struct counted {
        int v = 0;
        int* dtors = nullptr;

        counted() = default;
        counted(int value, int* d) : v(value), dtors(d) {}
        counted(const counted& o) : v(o.v) {}
        counted(counted&& o) noexcept : v(o.v), dtors(std::exchange(o.dtors, nullptr)) {}

        counted& operator=(const counted& o) {
            v = o.v;
            return *this;
        }

        counted& operator=(counted&& o) noexcept {
            v = o.v;
            dtors = std::exchange(o.dtors, nullptr);
            return *this;
        }

        ~counted() {
            if (dtors) {
                ++*dtors;
            }
        }

        void describe(field_list& f) {
            f.add("v", v);
        }
    };

    // A program's own sequence: its begin(), size() and iterator are the
    // program's code
    struct own_range {
        using value_type = int;

        std::vector<int> items;

        auto begin() const { return items.begin(); }
        auto end() const { return items.end(); }
        size_t size() const { return items.size(); }
        void push_back(int v) { items.push_back(v); }
        void clear() { items.clear(); }
    };

    // A class derived from the library's vector with a layout of its own
    // (a virtual table first): the vector's offsets are not its
    struct derived_vector : vector<int> {
        virtual ~derived_vector() = default;
    };

    // A program's key whose text is its code
    struct key {
        int v = 0;

        string to_text() const;

        static optional<key> from_text(const string& s) {
            if (s.as_string_view().empty() || s.as_string_view()[0] != 'K') {
                return nullopt;
            }
            return key{std::stoi(std::string(s.as_string_view().substr(1)))};
        }

        friend auto operator<=>(const key&, const key&) = default;
    };

    // What key::to_text does besides giving the text: erase the entry of
    // `erase` from `map` the first time it runs for `when` (a raw pointer
    // to a map the test's frame holds, set and cleared by the test)
    struct key_hook {
        sorted_map<key, int>* map = nullptr;
        int when = -1;
        int erase = -1;
        int calls = 0;
    };

    thread_local key_hook hook;

    string key::to_text() const {
        ++hook.calls;
        if (hook.map && v == hook.when) {
            hook.map->erase(key{hook.erase});
            hook.map = nullptr;
        }
        return string("K" + std::to_string(v));
    }

    // A record whose text is a conversion operator: the program's code
    struct converts_to_text {
        int v = 0;

        explicit operator string() const {
            return string("C" + std::to_string(v));
        }

        void describe(field_list& f) {
            f.add("v", v);
        }
    };

    // Records of the library's kinds, and records reaching the program's
    // code through a key, a text, a range
    struct flat_record {
        int64_t id = 0;
        string name;
        vector<string> tags;
        optional<double> score;
        sorted_map<string, int64_t> counts;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("name", name);
            f.add("tags", tags);
            f.add("score", score);
            f.add("counts", counts);
        }
    };

    struct nested_record {
        flat_record one;
        vector<flat_record> many;
        tracked_ptr<flat_record> link;

        void describe(field_list& f) {
            f.add("one", one);
            f.add("many", many);
            f.add("link", link);
        }
    };

    struct keyed_record {
        sorted_map<key, int> by_key;

        void describe(field_list& f) {
            f.add("by_key", by_key);
        }
    };

    struct texted_record {
        int64_t id = 0;
        converts_to_text text;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("text", text);
        }
    };

    struct ranged_record {
        own_range items;

        void describe(field_list& f) {
            f.add("items", items);
        }
    };

    // The node words of every element (a map: every entry), in the
    // container's order, with the elements' places
    struct held {
        vector<tracked_ptr<const void>> nodes;
        std::vector<const void*> places;
    };

    template<class C>
    held nodes_of(const C& c) {
        held h;
        const ValueOps* o = detail::value_ops<C>();
        if (o->for_each_held) {
            o->for_each_held(&c, &h, [](void* ctx, const void* e, const tracked_ptr<const void>& owner) {
                auto& out = *static_cast<held*>(ctx);
                out.nodes.push_back(owner);
                out.places.push_back(e);
                return true;
            });
        } else {
            o->for_each_held_entry(&c, &h, [](void* ctx, const void*, const void* value, const tracked_ptr<const void>& owner) {
                auto& out = *static_cast<held*>(ctx);
                out.nodes.push_back(owner);
                out.places.push_back(value);
                return true;
            });
        }
        return h;
    }

    template<class C>
    bool held_in(const C& c, const tracked_ptr<const void>& node) {
        return detail::value_ops<C>()->held_in(&c, node.get());
    }

    // The keys a walk in key order gave, and what the program's code does
    // between them
    struct walk {
        std::vector<std::string> keys;
        std::vector<int> values;
        std::string erase_at;    // after this key is given
        std::vector<std::string> erase;
        std::vector<std::string> add;
        void* map = nullptr;
        void (*erase_key)(void* map, const std::string& k) = nullptr;
        void (*add_key)(void* map, const std::string& k) = nullptr;
    };

    template<class M>
    bool walk_entry(void* ctx, std::string_view k, const void* value) {
        auto& w = *static_cast<walk*>(ctx);
        w.keys.emplace_back(k);
        if constexpr (std::is_same_v<typename M::mapped_type, int>) {
            w.values.push_back(*static_cast<const int*>(value));
        } else {
            w.values.push_back(static_cast<const counted*>(value)->v);
        }
        if (k == w.erase_at) {
            for (auto& e : w.erase) {
                w.erase_key(w.map, e);
            }
            for (auto& a : w.add) {
                w.add_key(w.map, a);
            }
        }
        return true;
    }

    template<class K>
    K key_from(const std::string& t) {
        if constexpr (std::is_integral_v<K>) {
            return K(std::stoll(t));
        } else {
            return K(t);
        }
    }

    template<class M>
    walk walk_in(M& m, EntryOrder order, const char* erase_at = "", std::vector<std::string> erase = {}, std::vector<std::string> add = {}) {
        walk w;
        w.erase_at = erase_at;
        w.erase = std::move(erase);
        w.add = std::move(add);
        w.map = &m;
        w.erase_key = [](void* p, const std::string& k) {
            static_cast<M*>(p)->erase(key_from<typename M::key_type>(k));
        };
        w.add_key = [](void* p, const std::string& k) {
            static_cast<M*>(p)->emplace(key_from<typename M::key_type>(k), typename M::mapped_type{});
        };
        detail::value_ops<M>()->for_each_entry_in(&m, &w, &walk_entry<M>, order);
        return w;
    }
}

using namespace value_ops_holds_test;

// Each kind's way of holding an element, and the flags of who iterates it
TEST(ValueOpsHolds, TableKinds) {
    EXPECT_EQ(detail::value_ops<list<int>>()->element_hold, ElementHold::node);
    EXPECT_EQ(detail::value_ops<forward_list<int>>()->element_hold, ElementHold::node);
    EXPECT_EQ(detail::value_ops<set<int>>()->element_hold, ElementHold::node);
    EXPECT_EQ(detail::value_ops<ordered_set<int>>()->element_hold, ElementHold::node);
    EXPECT_EQ(detail::value_ops<sorted_set<int>>()->element_hold, ElementHold::node);
    EXPECT_EQ((detail::value_ops<map<string, int>>()->element_hold), ElementHold::node);
    EXPECT_EQ((detail::value_ops<ordered_map<string, int>>()->element_hold), ElementHold::node);
    EXPECT_EQ((detail::value_ops<sorted_map<string, int>>()->element_hold), ElementHold::node);
    EXPECT_EQ(detail::value_ops<vector<int>>()->element_hold, ElementHold::index);
    EXPECT_EQ(detail::value_ops<dynamic_array<int>>()->element_hold, ElementHold::index);
    EXPECT_EQ(detail::value_ops<deque<int>>()->element_hold, ElementHold::index);
    EXPECT_EQ(detail::value_ops<std::vector<int>>()->element_hold, ElementHold::index);
    EXPECT_EQ((detail::value_ops<std::array<int, 3>>()->element_hold), ElementHold::index);
    EXPECT_EQ((detail::value_ops<std::map<std::string, int>>()->element_hold), ElementHold::calls);
    EXPECT_EQ(detail::value_ops<own_range>()->element_hold, ElementHold::calls);

    // a node table has both node entries; the others none
    EXPECT_NE(detail::value_ops<list<int>>()->for_each_held, nullptr);
    EXPECT_NE(detail::value_ops<list<int>>()->held_in, nullptr);
    EXPECT_NE((detail::value_ops<map<string, int>>()->for_each_held_entry), nullptr);
    EXPECT_EQ((detail::value_ops<map<string, int>>()->for_each_held), nullptr);
    EXPECT_EQ(detail::value_ops<vector<int>>()->held_in, nullptr);
    EXPECT_EQ(detail::value_ops<own_range>()->held_in, nullptr);

    EXPECT_TRUE(detail::value_ops<vector<int>>()->own_iteration);
    EXPECT_TRUE(detail::value_ops<std::vector<int>>()->own_iteration);
    EXPECT_TRUE((detail::value_ops<map<string, int>>()->own_iteration));
    EXPECT_TRUE((detail::value_ops<std::array<int, 3>>()->own_iteration));
    EXPECT_FALSE(detail::value_ops<own_range>()->own_iteration);
    EXPECT_FALSE(detail::value_ops<derived_vector>()->own_iteration);
    EXPECT_FALSE(detail::value_ops<int>()->own_iteration);
}

// Whether reading or writing a value runs code of the program (RULES
// pitfall 35): the library's scalars and strings, and its containers of
// them under the library's keys, do not; a record answers for its fields by
// its table (PlainTable); a program's key, a program's range and a type
// with its own text do
TEST(ValueOpsHolds, CallsProgram) {
    static_assert(!detail::calls_program_of<int>());
    static_assert(!detail::calls_program_of<bool>());
    static_assert(!detail::calls_program_of<double>());
    static_assert(!detail::calls_program_of<string>());
    static_assert(!detail::calls_program_of<optional<int64_t>>());
    static_assert(!detail::calls_program_of<vector<string>>());
    static_assert(!detail::calls_program_of<std::vector<int>>());
    static_assert(!detail::calls_program_of<list<vector<int>>>());
    static_assert(!detail::calls_program_of<map<string, vector<int>>>());
    static_assert(!detail::calls_program_of<sorted_map<int64_t, string>>());
    static_assert(!detail::calls_program_of<sorted_map<bool, int>>());
    static_assert(!detail::calls_program_of<std::array<int, 4>>());
    static_assert(!detail::calls_program_of<variant<int, string>>());
    static_assert(!detail::calls_program_of<std::tuple<int, string>>());
    static_assert(!detail::calls_program_of<tracked_ptr<int>>());
    // records: their fields are their tables'
    static_assert(!detail::calls_program_of<counted>());
    static_assert(!detail::calls_program_of<vector<counted>>());
    static_assert(!detail::calls_program_of<optional<counted>>());
    static_assert(!detail::calls_program_of<map<string, counted>>());
    static_assert(!detail::calls_program_of<tracked_ptr<counted>>());
    static_assert(!detail::calls_program_of<variant<int, counted>>());

    static_assert(detail::calls_program_of<key>());
    static_assert(detail::calls_program_of<converts_to_text>());
    static_assert(detail::calls_program_of<vector<key>>());
    static_assert(detail::calls_program_of<sorted_map<key, int>>());
    static_assert(detail::calls_program_of<own_range>());
    static_assert(detail::calls_program_of<derived_vector>());
    static_assert(detail::calls_program_of<variant<int, key>>());
    static_assert(detail::calls_program_of<std::tuple<int, key>>());
    static_assert(detail::calls_program_of<tracked_ptr<converts_to_text>>());
    SUCCEED();
}

// A table made once is plain when none of its own entries runs the
// program's code; a nested record does not count, a getter does
TEST(ValueOpsHolds, PlainTable) {
    field_list scratch;
    auto plain_of = [&](auto x) {
        using T = decltype(x);
        const detail::MapperTable* t = detail::value_ops<T>()->default_view(&x, &scratch);
        return t && t->plain;
    };
    // a table made per object (a build that describes every object anew)
    // is never plain
    EXPECT_EQ(plain_of(flat_record{}), detail::DescribeOnce);
    EXPECT_EQ(plain_of(nested_record{}), detail::DescribeOnce);
    EXPECT_FALSE(plain_of(keyed_record{}));
    EXPECT_FALSE(plain_of(texted_record{}));
    EXPECT_FALSE(plain_of(ranged_record{}));

    // a view: member entries keep it plain, a getter does not; a view of
    // its own type's member is a table of its own
    auto by_members = mapper_view<flat_record>({{"id", &flat_record::id}, {"name", &flat_record::name}});
    auto by_getter = mapper_view<flat_record>({{"id", &flat_record::id}, {"twice", [](const flat_record& r) { return r.id * 2; }}});
    ASSERT_NE(detail::MapperAccess::table(by_members), nullptr);
    EXPECT_TRUE(detail::MapperAccess::table(by_members)->plain);
    EXPECT_FALSE(detail::MapperAccess::table(by_getter)->plain);
}

namespace value_ops_holds_test {
    // The program's hash, equality and order, each counting its calls
    thread_local int program_calls = 0;

    struct counted_hash {
        size_t operator()(const counted& c) const noexcept {
            ++program_calls;
            return size_t(c.v);
        }
    };

    struct counted_eq {
        bool operator()(const counted& a, const counted& b) const noexcept {
            ++program_calls;
            return a.v == b.v;
        }
    };

    struct counted_less {
        bool operator()(const counted& a, const counted& b) const noexcept {
            ++program_calls;
            return a.v < b.v;
        }
    };

    struct text_less {
        bool operator()(const string& a, const string& b) const noexcept {
            ++program_calls;
            return a.as_string_view() < b.as_string_view();
        }
    };

    struct int_hash {
        size_t operator()(int64_t v) const noexcept {
            ++program_calls;
            return size_t(v) * 31;
        }
    };

    struct std_text_hash {
        size_t operator()(const std::string& s) const noexcept {
            ++program_calls;
            return s.size();
        }
    };

    struct int_less {
        bool operator()(int64_t a, int64_t b) const noexcept {
            ++program_calls;
            return a < b;
        }
    };

    // Records holding one container each, under the program's code or under
    // the defaults
    struct hashed_set_record {
        set<counted, counted_hash, counted_eq> members;

        void describe(field_list& f) {
            f.add("members", members);
        }
    };

    struct sorted_set_record {
        sorted_set<counted, counted_less> ordered;

        void describe(field_list& f) {
            f.add("ordered", ordered);
        }
    };

    struct text_less_record {
        sorted_map<string, int64_t, text_less> by_name;

        void describe(field_list& f) {
            f.add("by_name", by_name);
        }
    };

    struct defaults_record {
        set<int64_t> ids;
        sorted_set<string> names;
        sorted_map<string, int64_t> by_name;
        map<string, int64_t> counts;
        std::map<std::string, int64_t> std_counts;
        std::unordered_set<int64_t> std_ids;

        void describe(field_list& f) {
            f.add("ids", ids);
            f.add("names", names);
            f.add("by_name", by_name);
            f.add("counts", counts);
            f.add("std_counts", std_counts);
            f.add("std_ids", std_ids);
        }
    };

    // read_elements of n records into a set, its read giving each its v
    template<class S>
    int calls_reading_set(size_t n) {
        struct feed {
            int i = 0;
            int n = 0;
        } fd{0, int(n)};
        S s;
        program_calls = 0;
        const bool ok = detail::value_ops<S>()->read_elements(&s, &fd, [](void* ctx) {
            auto& x = *static_cast<feed*>(ctx);
            return x.i < x.n;
        }, [](void* ctx, void* value) {
            static_cast<counted*>(value)->v = static_cast<feed*>(ctx)->i++;
            return true;
        }, nullptr);
        EXPECT_TRUE(ok);
        EXPECT_EQ(s.size(), n);
        return program_calls;
    }

    // read_entries of n text keys into a map
    template<class M>
    int calls_reading_map(size_t n) {
        struct feed {
            size_t i = 0;
            size_t n = 0;
            std::string text;
        } fd{0, n, {}};
        M m;
        program_calls = 0;
        const auto status = detail::value_ops<M>()->read_entries(&m, &fd, [](void* ctx, std::string_view& key) {
            auto& x = *static_cast<feed*>(ctx);
            if (x.i == x.n) {
                return false;
            }
            x.text = "k" + std::to_string(x.i++);
            key = x.text;
            return true;
        }, [](void*, void* value) {
            *static_cast<int64_t*>(value) = 1;
            return true;
        });
        EXPECT_EQ(status, detail::EntryStatus::done);
        EXPECT_EQ(m.size(), n);
        return program_calls;
    }
}

// A set or a map under a hash, an equality or an order of the program's runs
// that code at every insert (core's read runs it): marked as calling the
// program, and a record holding one is not plain; under the library's or
// std's defaults over a string, an integer or a boolean, neither (DESIGN
// 1511, the review's D1)
TEST(ValueOpsHolds, MarksCountTheProgramsHashEqualityAndOrder) {
    EXPECT_TRUE((detail::calls_program_of<set<counted, counted_hash, counted_eq>>()));
    EXPECT_TRUE((detail::calls_program_of<sorted_set<counted, counted_less>>()));
    EXPECT_TRUE((detail::calls_program_of<sorted_map<string, int64_t, text_less>>()));
    EXPECT_TRUE((detail::calls_program_of<map<int64_t, int64_t, int_hash>>()));
    EXPECT_TRUE((detail::calls_program_of<sorted_map<int64_t, string, int_less>>()));
    EXPECT_TRUE((detail::calls_program_of<std::unordered_map<std::string, int64_t, std_text_hash>>()));
    EXPECT_TRUE((detail::calls_program_of<std::set<int64_t, int_less>>()));
    EXPECT_TRUE((detail::calls_program_of<set<int64_t, int_hash>>()));
    // the reverse: the defaults
    EXPECT_FALSE((detail::calls_program_of<set<int64_t>>()));
    EXPECT_FALSE((detail::calls_program_of<set<string>>()));
    EXPECT_FALSE((detail::calls_program_of<ordered_set<bool>>()));
    EXPECT_FALSE((detail::calls_program_of<sorted_set<string>>()));
    EXPECT_FALSE((detail::calls_program_of<sorted_map<string, int64_t>>()));
    EXPECT_FALSE((detail::calls_program_of<map<string, int64_t>>()));
    EXPECT_FALSE((detail::calls_program_of<ordered_map<int64_t, string>>()));
    EXPECT_FALSE((detail::calls_program_of<std::map<std::string, int64_t>>()));
    EXPECT_FALSE((detail::calls_program_of<std::map<std::string, int64_t, std::less<>>>()));
    EXPECT_FALSE((detail::calls_program_of<std::unordered_map<std::string, int64_t>>()));
    EXPECT_FALSE((detail::calls_program_of<std::unordered_set<int64_t>>()));
    EXPECT_FALSE((detail::calls_program_of<std::set<int64_t>>()));

    // what the marks stand for: core's read runs the program's code there,
    // and none of it under the defaults
    EXPECT_GT((calls_reading_set<set<counted, counted_hash, counted_eq>>(8)), 0);
    EXPECT_GT((calls_reading_set<sorted_set<counted, counted_less>>(8)), 0);
    EXPECT_GT((calls_reading_map<sorted_map<string, int64_t, text_less>>(8)), 0);
    EXPECT_EQ((calls_reading_map<sorted_map<string, int64_t>>(8)), 0);
    EXPECT_EQ((calls_reading_map<map<string, int64_t>>(8)), 0);

    field_list scratch;
    auto plain_of = [&](auto x) {
        using T = decltype(x);
        const detail::MapperTable* t = detail::value_ops<T>()->default_view(&x, &scratch);
        return t && t->plain;
    };
    EXPECT_FALSE(plain_of(hashed_set_record{}));
    EXPECT_FALSE(plain_of(sorted_set_record{}));
    EXPECT_FALSE(plain_of(text_less_record{}));
    // a table made per object (a build that describes every object anew) is
    // never plain
    EXPECT_EQ(plain_of(defaults_record{}), detail::DescribeOnce);
}

namespace value_ops_holds_test {
    // The element of each word: its value's v, the element's number (the
    // order of a hashed container's walk is not its numbers')
    inline std::vector<size_t> ids_of(const held& h) {
        std::vector<size_t> out;
        for (const void* p : h.places) {
            out.push_back(size_t(static_cast<const counted*>(p)->v));
        }
        return out;
    }

    // n elements, erase the one at `at`: held_in false for it alone, its
    // element destroyed once, then never again (a full cycle frees the node
    // and runs nothing); a clear: false for every one
    template<class C, class Make, class Erase>
    void erase_one(size_t n, size_t at, Make make, Erase erase_at) {
        int dtors = 0;
        off_frame([&] {
            C c = make(n, &dtors);
            held h = nodes_of(c);
            ASSERT_EQ(h.nodes.size(), n);
            const std::vector<size_t> id = ids_of(h);
            for (size_t i = 0; i < n; ++i) {
                EXPECT_TRUE(held_in(c, h.nodes[i])) << i;
            }
            erase_at(c, at);
            EXPECT_EQ(dtors, 1);
            for (size_t i = 0; i < n; ++i) {
                EXPECT_EQ(held_in(c, h.nodes[i]), id[i] != at) << "n " << n << " erased " << at << " asked " << id[i];
            }
            collector::force_collect(true);
            EXPECT_EQ(dtors, 1);
            for (size_t i = 0; i < n; ++i) {
                EXPECT_EQ(held_in(c, h.nodes[i]), id[i] != at) << "after a cycle: n " << n << " erased " << at << " asked " << id[i];
            }
            c.clear();
            EXPECT_EQ(dtors, int(n));
            for (size_t i = 0; i < n; ++i) {
                EXPECT_FALSE(held_in(c, h.nodes[i])) << i;
            }
            collector::force_collect(true);
            EXPECT_EQ(dtors, int(n));
        });
    }

    template<class C, class Make, class Erase>
    void erase_each(Make make, Erase erase_at) {
        for (size_t n : {size_t(1), size_t(2), size_t(5), size_t(40)}) {
            for (size_t at : {size_t(0), n / 2, n - 1}) {
                erase_one<C>(n, at, make, erase_at);
            }
        }
    }

    // The elements erased one at a time, in an order that reaches every
    // place of a chain: held_in asked of every node after each erase
    template<class C, class Make, class Erase>
    void erase_all(size_t n, Make make, Erase erase_at) {
        int dtors = 0;
        off_frame([&] {
            C c = make(n, &dtors);
            held h = nodes_of(c);
            ASSERT_EQ(h.nodes.size(), n);
            const std::vector<size_t> id = ids_of(h);
            std::vector<bool> gone(n);
            // erased positions: every third, then the rest from the back
            std::vector<size_t> order;
            for (size_t i = 0; i < n; i += 3) {
                order.push_back(i);
            }
            for (size_t i = n; i-- > 0;) {
                if (i % 3) {
                    order.push_back(i);
                }
            }
            for (size_t i : order) {
                erase_at(c, i);
                gone[i] = true;
                for (size_t j = 0; j < n; ++j) {
                    ASSERT_EQ(held_in(c, h.nodes[j]), !gone[id[j]]) << "erased " << i << " asked " << id[j];
                }
            }
            EXPECT_EQ(dtors, int(n));
        });
    }
}

TEST(ValueOpsHolds, ListHeldIn) {
    using C = list<counted>;
    auto make = [](size_t n, int* d) {
        C c;
        for (size_t i = 0; i < n; ++i) {
            c.emplace_back(int(i), d);
        }
        return c;
    };
    auto erase = [](C& c, size_t at) {
        for (auto it = c.begin(); it != c.end(); ++it) {
            if (size_t(it->v) == at) {
                c.erase(it);
                return;
            }
        }
    };
    erase_each<C>(make, erase);
    erase_all<C>(40, make, erase);
}

// The last node's link is null as an erased one's was before the self-link
// (DESIGN 1514, Q2): held_in tells them apart
TEST(ValueOpsHolds, ForwardListHeldIn) {
    using C = forward_list<counted>;
    auto make = [](size_t n, int* d) {
        C c;
        for (size_t i = n; i-- > 0;) {
            c.emplace_front(int(i), d);
        }
        return c;
    };
    auto erase = [](C& c, size_t at) {
        for (auto prev = c.before_begin(), it = c.begin(); it != c.end(); prev = it++) {
            if (size_t(it->v) == at) {
                c.erase_after(prev);
                return;
            }
        }
    };
    erase_each<C>(make, erase);
    erase_all<C>(40, make, erase);

    // a range erased at once, and an assignment of fewer elements
    int dtors = 0;
    off_frame([&] {
        C c = make(6, &dtors);
        held h = nodes_of(c);
        auto first = c.begin();
        auto last = std::next(c.begin(), 3);
        c.erase_after(first, last);   // erases elements 1 and 2
        EXPECT_EQ(dtors, 2);
        const bool expect[6] = {true, false, false, true, true, true};
        for (size_t i = 0; i < 6; ++i) {
            EXPECT_EQ(held_in(c, h.nodes[i]), expect[i]) << i;
        }
        C two = make(2, nullptr);
        c = two;   // elements 0 and 3 assigned over, 4 and 5 erased
        EXPECT_EQ(dtors, 4);
        EXPECT_TRUE(held_in(c, h.nodes[0]));
        EXPECT_TRUE(held_in(c, h.nodes[3]));
        EXPECT_FALSE(held_in(c, h.nodes[4]));
        EXPECT_FALSE(held_in(c, h.nodes[5]));
    });
}

TEST(ValueOpsHolds, SortedMapHeldIn) {
    using C = sorted_map<int, counted>;
    auto make = [](size_t n, int* d) {
        C c;
        for (size_t i = 0; i < n; ++i) {
            c.emplace(int(i), counted(int(i), d));
        }
        return c;
    };
    auto erase = [](C& c, size_t at) { c.erase(int(at)); };
    erase_each<C>(make, erase);
    erase_all<C>(40, make, erase);
}

TEST(ValueOpsHolds, HashMapHeldIn) {
    using C = map<int, counted>;
    auto make = [](size_t n, int* d) {
        C c;
        for (size_t i = 0; i < n; ++i) {
            c.emplace(int(i), counted(int(i), d));
        }
        return c;
    };
    auto erase = [](C& c, size_t at) { c.erase(int(at)); };
    erase_each<C>(make, erase);
    // past a few hundred entries every bucket holds chains, their last
    // nodes found by the bucket walk
    erase_all<C>(40, make, erase);
    erase_all<C>(700, make, erase);

    // the table rehashed after the words were taken: each node found in its
    // new bucket, an erased one in none
    int dtors = 0;
    off_frame([&] {
        C c = make(8, &dtors);
        held h = nodes_of(c);
        const std::vector<size_t> id = ids_of(h);
        for (int i = 8; i < 2000; ++i) {
            c.emplace(i, counted(i, nullptr));
        }
        c.erase(3);
        for (size_t i = 0; i < 8; ++i) {
            EXPECT_EQ(held_in(c, h.nodes[i]), id[i] != 3) << id[i];
        }
        c.rehash(1);   // as few buckets as the count allows
        for (size_t i = 0; i < 8; ++i) {
            EXPECT_EQ(held_in(c, h.nodes[i]), id[i] != 3) << id[i];
        }
        EXPECT_EQ(dtors, 1);
    });
}

TEST(ValueOpsHolds, OrderedMapHeldIn) {
    using C = ordered_map<int, counted>;
    auto make = [](size_t n, int* d) {
        C c;
        for (size_t i = 0; i < n; ++i) {
            c.emplace(int(i), counted(int(i), d));
        }
        return c;
    };
    auto erase = [](C& c, size_t at) { c.erase(int(at)); };
    erase_each<C>(make, erase);
    erase_all<C>(40, make, erase);
}

TEST(ValueOpsHolds, SetsHeldIn) {
    auto check = [](auto tag) {
        using C = decltype(tag);
        C c;
        for (int i = 0; i < 30; ++i) {
            c.insert(i);
        }
        held h = nodes_of(c);
        ASSERT_EQ(h.nodes.size(), 30u);
        for (size_t i = 0; i < 30; ++i) {
            EXPECT_EQ(*static_cast<const int*>(h.places[i]) >= 0, true);
        }
        c.erase(*static_cast<const int*>(h.places[7]));
        for (size_t i = 0; i < 30; ++i) {
            EXPECT_EQ(held_in(c, h.nodes[i]), i != 7) << i;
        }
    };
    check(set<int>());
    check(ordered_set<int>());
    check(sorted_set<int>());
}

// held_in across a node handle (false while the element lies in the handle,
// true once it is inserted again, false after the handle destroyed it), a
// merge, a swap and a move of the sorted and the hashed map, and a splice of
// the list: true only for an element that is alive, whichever container is
// asked; after a merge, a swap, a move or a splice a moved node may answer
// either way for the container it left (held_access.h), never true for a
// destroyed element (the sketch's §9; the review's probe, D6)
TEST(ValueOpsHolds, HeldInAcrossHandlesMergeSpliceSwapMove) {
    int dtors = 0;
    off_frame([&] {
        using C = sorted_map<int, counted>;
        C c;
        for (int i = 0; i < 6; ++i) {
            c.emplace(i, counted(i, &dtors));
        }
        held h = nodes_of(c);
        ASSERT_EQ(h.nodes.size(), 6u);
        {
            auto nh = c.extract(3);
            EXPECT_FALSE(held_in(c, h.nodes[3]));   // alive in the handle, not linked
            EXPECT_EQ(dtors, 0);
            c.insert(std::move(nh));
            EXPECT_TRUE(held_in(c, h.nodes[3]));
        }
        EXPECT_EQ(dtors, 0);
        {
            auto nh = c.extract(4);
            EXPECT_FALSE(held_in(c, h.nodes[4]));
        }
        EXPECT_EQ(dtors, 1);   // the handle destroyed it
        EXPECT_FALSE(held_in(c, h.nodes[4]));
        C other;
        other.merge(c);
        EXPECT_EQ(dtors, 1);
        for (size_t i = 0; i < 6; ++i) {
            EXPECT_EQ(held_in(other, h.nodes[i]), i != 4) << i;
        }
        other.erase(0);
        EXPECT_EQ(dtors, 2);
        EXPECT_FALSE(held_in(c, h.nodes[0]));
        EXPECT_FALSE(held_in(other, h.nodes[0]));
        c.swap(other);
        for (size_t i = 0; i < 6; ++i) {
            EXPECT_EQ(held_in(c, h.nodes[i]), i != 0 && i != 4) << i;
        }
        C moved = std::move(c);
        for (size_t i = 0; i < 6; ++i) {
            EXPECT_EQ(held_in(moved, h.nodes[i]), i != 0 && i != 4) << i;
        }
        moved.clear();
        EXPECT_EQ(dtors, 6);
        for (size_t i = 0; i < 6; ++i) {
            EXPECT_FALSE(held_in(c, h.nodes[i])) << i;
            EXPECT_FALSE(held_in(other, h.nodes[i])) << i;
            EXPECT_FALSE(held_in(moved, h.nodes[i])) << i;
        }
    });
    dtors = 0;
    off_frame([&] {
        using C = map<int, counted>;
        C c;
        for (int i = 0; i < 300; ++i) {
            c.emplace(i, counted(i, &dtors));
        }
        held h = nodes_of(c);
        ASSERT_EQ(h.nodes.size(), 300u);
        const std::vector<size_t> id = ids_of(h);
        {
            auto nh = c.extract(7);
            EXPECT_EQ(dtors, 0);
            for (size_t i = 0; i < 300; ++i) {
                EXPECT_EQ(held_in(c, h.nodes[i]), id[i] != 7) << id[i];
            }
            c.insert(std::move(nh));
        }
        C other;
        other.swap(c);
        for (int i = 0; i < 300; i += 2) {
            other.erase(i);
        }
        EXPECT_EQ(dtors, 150);
        int wrong = 0;
        for (size_t i = 0; i < 300; ++i) {
            const bool alive = id[i] % 2 != 0;
            // true must mean alive, asked of either table
            wrong += held_in(c, h.nodes[i]) && !alive;
            wrong += held_in(other, h.nodes[i]) && !alive;
            wrong += !held_in(other, h.nodes[i]) && alive;
        }
        EXPECT_EQ(wrong, 0);
        C third = std::move(other);
        for (size_t i = 0; i < 300; ++i) {
            wrong += held_in(third, h.nodes[i]) != (id[i] % 2 != 0);
        }
        EXPECT_EQ(wrong, 0);
        third.clear();
        EXPECT_EQ(dtors, 300);
        for (size_t i = 0; i < 300; ++i) {
            wrong += held_in(c, h.nodes[i]);
            wrong += held_in(other, h.nodes[i]);
            wrong += held_in(third, h.nodes[i]);
        }
        EXPECT_EQ(wrong, 0);
    });
    dtors = 0;
    off_frame([&] {
        using C = list<counted>;
        C a;
        for (int i = 0; i < 5; ++i) {
            a.emplace_back(i, &dtors);
        }
        held h = nodes_of(a);
        C b;
        b.splice(b.end(), a);
        EXPECT_EQ(dtors, 0);
        for (size_t i = 0; i < 5; ++i) {
            EXPECT_TRUE(held_in(b, h.nodes[i])) << i;
        }
        b.pop_front();
        EXPECT_EQ(dtors, 1);
        EXPECT_FALSE(held_in(a, h.nodes[0]));
        EXPECT_FALSE(held_in(b, h.nodes[0]));
        b.clear();
        EXPECT_EQ(dtors, 5);
        for (size_t i = 0; i < 5; ++i) {
            EXPECT_FALSE(held_in(a, h.nodes[i])) << i;
            EXPECT_FALSE(held_in(b, h.nodes[i])) << i;
        }
    });
}

// A node table's elements in the container's own order, each place the
// element's own address
TEST(ValueOpsHolds, ForEachHeldGivesTheElements) {
    list<int> l{3, 1, 2};
    held h = nodes_of(l);
    ASSERT_EQ(h.places.size(), 3u);
    auto it = l.begin();
    for (size_t i = 0; i < 3; ++i, ++it) {
        EXPECT_EQ(h.places[i], &*it);
    }

    sorted_map<string, int> m{{"b", 2}, {"a", 1}, {"c", 3}};
    held hm = nodes_of(m);
    ASSERT_EQ(hm.places.size(), 3u);
    auto mi = m.begin();
    for (size_t i = 0; i < 3; ++i, ++mi) {
        EXPECT_EQ(hm.places[i], &mi->second);
    }

    // an empty container gives nothing; fn's false stops the walk
    list<int> none;
    EXPECT_TRUE(nodes_of(none).nodes.empty());
    forward_list<int> f{1, 2, 3};
    int seen = 0;
    EXPECT_FALSE(detail::value_ops<forward_list<int>>()->for_each_held(&f, &seen, [](void* ctx, const void*, const tracked_ptr<const void>&) {
        return ++*static_cast<int*>(ctx) < 2;
    }));
    EXPECT_EQ(seen, 2);
}

// The place of element i from the table alone: a changed count or buffer
// shows in the state a walk noted
TEST(ValueOpsHolds, ContiguousPlace) {
    vector<int64_t> v{10, 20, 30};
    const ValueOps* o = detail::value_ops<vector<int64_t>>();
    ASSERT_EQ(o->contiguous, ElementPlace::words);
    EXPECT_EQ(o->stride, sizeof(int64_t));
    for (size_t i = 0; i < 3; ++i) {
        EXPECT_EQ(detail::contiguous_place(&v, i, o), &v[i]);
    }
    EXPECT_EQ(detail::contiguous_place(&v, 3, o), nullptr);
    const detail::ContiguousState before = detail::contiguous_state(&v, o);
    EXPECT_EQ(before.count, 3u);
    EXPECT_EQ(before.data, v.data());
    v.pop_back();
    EXPECT_FALSE(detail::contiguous_state(&v, o) == before);
    EXPECT_EQ(detail::contiguous_place(&v, 2, o), nullptr);
    v.push_back(31);
    v.reserve(1000);   // a new buffer, the same count
    EXPECT_FALSE(detail::contiguous_state(&v, o) == before);
    EXPECT_EQ(detail::contiguous_place(&v, 2, o), &v[2]);

    vector<int64_t> empty;
    EXPECT_EQ(detail::contiguous_place(&empty, 0, o), nullptr);

    dynamic_array<int> d(4);
    const ValueOps* od = detail::value_ops<dynamic_array<int>>();
    ASSERT_EQ(od->contiguous, ElementPlace::words);
    EXPECT_EQ(detail::contiguous_place(&d, 3, od), &d[3]);
    EXPECT_EQ(detail::contiguous_place(&d, 4, od), nullptr);

    std::array<int, 3> a{1, 2, 3};
    const ValueOps* oa = detail::value_ops<std::array<int, 3>>();
    ASSERT_EQ(oa->contiguous, ElementPlace::inline_n);
    EXPECT_EQ(detail::contiguous_place(&a, 2, oa), &a[2]);
    EXPECT_EQ(detail::contiguous_place(&a, 3, oa), nullptr);
    int raw[4] = {};
    const ValueOps* orw = detail::value_ops<int[4]>();
    ASSERT_EQ(orw->contiguous, ElementPlace::inline_n);
    EXPECT_EQ(detail::contiguous_place(&raw, 3, orw), &raw[3]);

    // no place without the words: std's vector, a deque, a derived class
    EXPECT_EQ(detail::value_ops<std::vector<int>>()->contiguous, ElementPlace::none);
    EXPECT_EQ(detail::value_ops<deque<int>>()->contiguous, ElementPlace::none);
    EXPECT_EQ(detail::value_ops<derived_vector>()->contiguous, ElementPlace::none);
}

// A sequence in place stages too: take(c, nullptr, 0) empties it, append
// moves one staged element to its end
TEST(ValueOpsHolds, AppendAndTakeInPlace) {
    const ValueOps* o = detail::value_ops<vector<string>>();
    ASSERT_TRUE(o->in_place);
    ASSERT_NE(o->append, nullptr);
    ASSERT_NE(o->stage, nullptr);
    vector<string> v{string("old")};
    o->take(&v, nullptr, 0);
    EXPECT_TRUE(v.empty());
    tracked_ptr<const void> owner;
    void* staged = o->stage(1, owner);
    *static_cast<string*>(staged) = string("first");
    o->append(&v, staged);
    staged = o->stage(1, owner);
    *static_cast<string*>(staged) = string("second");
    o->append(&v, staged);
    ASSERT_EQ(v.size(), 2u);
    EXPECT_EQ(v[0], "first");
    EXPECT_EQ(v[1], "second");

    // a set is not in place: no append
    EXPECT_EQ(detail::value_ops<set<int>>()->append, nullptr);
}

namespace value_ops_holds_test {
// An element whose move may throw, for append's guarantee: the container as
// push_back of the same element leaves it
struct moves_may_throw {
    int v = 0;
    static inline bool fail = false;

    moves_may_throw() = default;
    explicit moves_may_throw(int x) : v(x) {}
    moves_may_throw(const moves_may_throw& o) : v(o.v) {
        if (fail) {
            throw std::runtime_error("copy");
        }
    }
    moves_may_throw(moves_may_throw&& o) : v(o.v) {
        if (fail) {
            throw std::runtime_error("move");
        }
    }
    moves_may_throw& operator=(const moves_may_throw&) = default;
    moves_may_throw& operator=(moves_may_throw&&) = default;

    void describe(field_list& f) {
        f.add("v", v);
    }
};

// append on every sequence in place: an element staged apart changes
// nothing in the container until it is appended (a setter reading the size
// mid-read sees elements 0 .. i - 1); the first and the 17th element; a read
// that stops at element i keeps 0 .. i - 1; a move that throws leaves the
// container as push_back of the same element does
template<class C>
void append_boundaries() {
    const ValueOps* o = detail::value_ops<C>();
    ASSERT_TRUE(o->in_place);
    ASSERT_NE(o->append, nullptr);
    C c;
    tracked_ptr<const void> owner;
    for (int i = 0; i < 17; ++i) {
        auto* s = static_cast<moves_may_throw*>(o->stage(1, owner));
        EXPECT_EQ(o->count(&c), size_t(i));   // staged apart: not in the container yet
        s->v = i;
        o->append(&c, s);
        EXPECT_EQ(o->count(&c), size_t(i) + 1);
    }
    int i = 0;
    for (const moves_may_throw& e : c) {
        EXPECT_EQ(e.v, i++);
    }
    // a throwing move: append and push_back of the same element agree
    C twin = c;
    auto* s = static_cast<moves_may_throw*>(o->stage(1, owner));
    s->v = 99;
    moves_may_throw::fail = true;
    bool threw_append = false;
    bool threw_push = false;
    try {
        o->append(&c, s);
    } catch (const std::runtime_error&) {
        threw_append = true;
    }
    try {
        moves_may_throw x;   // made before fail: a default one copies nothing
        twin.push_back(std::move(x));
    } catch (const std::runtime_error&) {
        threw_push = true;
    }
    moves_may_throw::fail = false;
    EXPECT_TRUE(threw_append);
    EXPECT_EQ(threw_append, threw_push);
    ASSERT_EQ(c.size(), twin.size());
    auto a = c.begin();
    for (auto b = twin.begin(); b != twin.end(); ++a, ++b) {
        EXPECT_EQ(a->v, b->v);
    }
    // take(c, nullptr, 0) empties it, as read_elements does
    o->take(&c, nullptr, 0);
    EXPECT_EQ(o->count(&c), 0u);
}
}

TEST(ValueOpsHolds, AppendBoundaries) {
    append_boundaries<vector<moves_may_throw>>();
    append_boundaries<deque<moves_may_throw>>();
    append_boundaries<list<moves_may_throw>>();
}

// The keys' texts in byte order (unsigned, as char_traits compares), an
// integer key by its decimal text: derived by hand
TEST(ValueOpsHolds, KeyOrder) {
    map<string, int> m{{"z", 1}, {"\xc3\xa9", 2}, {"B", 3}, {"a", 4}, {"", 5}};
    const std::vector<std::string> expect = {"", "B", "a", "z", "\xc3\xa9"};
    EXPECT_EQ(walk_in(m, EntryOrder::sorted).keys, expect);
    EXPECT_EQ(walk_in(m, EntryOrder::sorted_plain).keys, expect);
    // the bool form is the held form
    walk w;
    detail::value_ops<map<string, int>>()->for_each_entry(&m, &w, &walk_entry<map<string, int>>, true);
    EXPECT_EQ(w.keys, expect);

    sorted_map<int64_t, int> n{{9, 0}, {10, 0}, {-1, 0}, {100, 0}};
    walk wn;
    detail::value_ops<sorted_map<int64_t, int>>()->for_each_entry_in(&n, &wn, &walk_entry<sorted_map<int64_t, int>>, EntryOrder::sorted);
    EXPECT_EQ(wn.keys, (std::vector<std::string>{"-1", "10", "100", "9"}));
    walk wp;
    detail::value_ops<sorted_map<int64_t, int>>()->for_each_entry_in(&n, &wp, &walk_entry<sorted_map<int64_t, int>>, EntryOrder::sorted_plain);
    EXPECT_EQ(wp.keys, wn.keys);
    walk wu;
    detail::value_ops<sorted_map<int64_t, int>>()->for_each_entry_in(&n, &wu, &walk_entry<sorted_map<int64_t, int>>, EntryOrder::unsorted);
    EXPECT_EQ(wu.keys, (std::vector<std::string>{"-1", "9", "10", "100"}));   // the map's own order
}

// A program's key: its to_text runs after the gathering, once a key, every
// one before the first entry is given (DESIGN 1514 (c)); an entry an earlier
// key's text erased is passed over, its text never asked
TEST(ValueOpsHolds, ProgramKeyTextErases) {
    sorted_map<key, int> m;
    for (int i = 0; i < 20; ++i) {
        m.emplace(key{i}, i);
    }
    hook = key_hook{&m, 3, 15};
    walk w;
    detail::value_ops<sorted_map<key, int>>()->for_each_entry_in(&m, &w, &walk_entry<sorted_map<key, int>>, EntryOrder::sorted);
    // the texts in the map's order: K0 .. K14, K16 .. K19 asked (K15 erased
    // by K3's text before its own is asked)
    EXPECT_EQ(hook.calls, 19);
    std::vector<std::string> expect;
    for (int i : {0, 1, 10, 11, 12, 13, 14, 16, 17, 18, 19, 2, 3, 4, 5, 6, 7, 8, 9}) {
        expect.push_back("K" + std::to_string(i));
    }
    EXPECT_EQ(w.keys, expect);
    hook = key_hook{};

    // the same in the frame of four: K1's text erases K3 before its own
    // text is asked
    sorted_map<key, int> small;
    for (int i = 0; i < 4; ++i) {
        small.emplace(key{i}, i);
    }
    hook = key_hook{&small, 1, 3};
    walk ws;
    detail::value_ops<sorted_map<key, int>>()->for_each_entry_in(&small, &ws, &walk_entry<sorted_map<key, int>>, EntryOrder::sorted);
    EXPECT_EQ(hook.calls, 3);
    EXPECT_EQ(ws.keys, (std::vector<std::string>{"K0", "K1", "K2"}));
    hook = key_hook{};
}

namespace value_ops_holds_test {
    // The held form against the base's (EntryOrder::sorted_plain keeps the
    // base's code) and both against the texts' order derived apart (a
    // std::map of the texts), on maps nobody changes during the walk
    template<class M>
    void same_as_base(size_t n) {
        M m;
        std::map<std::string, int> expect;
        for (size_t i = 0; i < n; ++i) {
            const int k = int((i * 7919) % 100003);
            if constexpr (std::is_integral_v<typename M::key_type>) {
                m.emplace(typename M::key_type(k - 50000), int(i));
                expect.emplace(std::to_string(k - 50000), int(i));
            } else {
                const std::string t = "k" + std::to_string(k);
                m.emplace(typename M::key_type(t), int(i));
                expect.emplace(t, int(i));
            }
        }
        walk held = walk_in(m, EntryOrder::sorted);
        walk plain = walk_in(m, EntryOrder::sorted_plain);
        EXPECT_EQ(held.keys, plain.keys) << n;
        EXPECT_EQ(held.values, plain.values) << n;
        std::vector<std::string> keys;
        std::vector<int> values;
        for (auto& [k, v] : expect) {
            keys.push_back(k);
            values.push_back(v);
        }
        EXPECT_EQ(held.keys, keys) << n;
        EXPECT_EQ(held.values, values) << n;
    }
}

TEST(ValueOpsHolds, SortedSameAsBase) {
    // the frames' sizes and one past each (4, 16), and the vectors' path
    for (size_t n : {size_t(0), size_t(1), size_t(4), size_t(5), size_t(16), size_t(17), size_t(1000)}) {
        same_as_base<map<string, int>>(n);
        same_as_base<ordered_map<string, int>>(n);
        same_as_base<sorted_map<string, int>>(n);
        same_as_base<map<int64_t, int>>(n);
        same_as_base<sorted_map<int32_t, int>>(n);
        same_as_base<std::map<std::string, int>>(n);
    }
}

// What the held walk in key order takes per entry past the 16 of its frame:
// a node word each in a library vector (8 bytes; 10.7 measured with its
// pages, the bound below); and plain memory the call frees before it
// returns, which this program's own operator new keeps from the meter
// (string_alloc.cpp) and the bound does not count: a 32-byte entry a text
// key (its characters' address and count, the node's place, the hold); a
// key that is not text 36 bytes (the node's place 8, a position 4, a 24-byte
// std::string of its text, the characters past the inline ones apart) and,
// for an integer or a boolean key, the key itself besides, 8 bytes for a
// 64-bit one (value_ops.h, _in_key_order_held). The managed bytes one more
// entry adds, peak and allocated, stay below 12, as derived over
// SortedWalkMemoryPerIntegerKey, the same list with an integer key
TEST(ValueOpsHolds, SortedWalkMemoryPerEntry) {
    auto gen = [](size_t n) {
        map<string, int> m;
        for (size_t i = 0; i < n; ++i) {
            m.emplace(string("k" + std::to_string(i)), int(i));
        }
        return m;
    };
    auto f = [](const map<string, int>& m) {
        size_t count = 0;
        detail::value_ops<map<string, int>>()->for_each_entry_in(&m, &count, [](void* ctx, std::string_view, const void*) {
            ++*static_cast<size_t*>(ctx);
            return true;
        }, EntryOrder::sorted);
        return count;
    };
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.n = 4096, .peak_per_unit = 12, .allocated_per_unit = 12,
                                                           .which = memory_linearity::memory::managed});
}

// The held walk in key order with an integer key (DESIGN 1563): the key read
// again from its node after the hold, compared with the one gathered, which
// the walk keeps beside each entry: 8 bytes of plain memory an entry more
// (36 + 8 in all, the plain bytes metered by tests_encoding's
// ValueOpsPlainMemory.IntegerKeyOrderPerEntry). The managed bytes are the
// node words alone, as with a text key: 8 bytes an entry in a library
// vector. Measured 10.7 managed bytes
// an entry (Debug, n = 4096 and 16384): the vector's buffer of n words, 32 KB
// and its header at 4096, takes one 64 KB page, three at 16384 (65 536 and
// 196 608 bytes in one allocation each); the same list doubled, 2n words,
// takes 131 072 and 327 680 bytes, 16.0 bytes an entry (the review's probe,
// request 5845). The bound of 12, peak and allocated, lies between the two,
// so a doubled list fails
TEST(ValueOpsHolds, SortedWalkMemoryPerIntegerKey) {
    auto gen = [](size_t n) {
        map<int64_t, int> m;
        for (size_t i = 0; i < n; ++i) {
            m.emplace(int64_t(i), int(i));
        }
        return m;
    };
    auto f = [](const map<int64_t, int>& m) {
        size_t count = 0;
        detail::value_ops<map<int64_t, int>>()->for_each_entry_in(&m, &count, [](void* ctx, std::string_view, const void*) {
            ++*static_cast<size_t*>(ctx);
            return true;
        }, EntryOrder::sorted);
        return count;
    };
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.n = 4096, .peak_per_unit = 12, .allocated_per_unit = 12,
                                                           .which = memory_linearity::memory::managed});
}

namespace value_ops_holds_test {
    bool pass_test(void*) {
        return true;
    }
}

// The checked walk in a node map's own order past the 16 entries of its
// frame (_own_held_big, DESIGN 1562): each node's word in a library vector
// (8 bytes an entry) and the entry's place
// in plain memory of the call (8 bytes an entry, freed before it returns;
// metered by tests_encoding's GraphHeld_Tests.OwnOrderPlacesUnderDeepHash).
// Measured 10.7 managed bytes
// an entry (Debug, n = 4096 and 16384): the vector's buffer of n words, 32 KB
// and its header at 4096, takes one 64 KB page, three at 16384 (65 536 and
// 196 608 bytes in one allocation each); the same list doubled, 2n words,
// takes 131 072 and 327 680 bytes, 16.0 bytes an entry (the review's probe,
// request 5845). The bound of 12, peak and allocated, lies between the two,
// so a doubled list fails
TEST(ValueOpsHolds, OwnOrderCheckedWalkMemoryPerEntry) {
    auto gen = [](size_t n) {
        map<string, int> m;
        for (size_t i = 0; i < n; ++i) {
            m.emplace(string("k" + std::to_string(i)), int(i));
        }
        return m;
    };
    auto f = [](const map<string, int>& m) {
        size_t count = 0;
        detail::value_ops<map<string, int>>()->for_each_entry_checked(&m, &count, [](void* ctx, std::string_view, const void*, const void*) {
            ++*static_cast<size_t*>(ctx);
            return true;
        }, EntryOrder::unsorted, &pass_test, nullptr);
        return count;
    };
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.n = 4096, .peak_per_unit = 12, .allocated_per_unit = 12,
                                                           .which = memory_linearity::memory::managed});
}

namespace value_ops_holds_test {
    // contiguous_place against element_of over every index and one past
    template<class C>
    void place_as_element_of(const C& c, size_t n) {
        const ValueOps* o = detail::value_ops<C>();
        ASSERT_NE(o->contiguous, ElementPlace::none);
        for (size_t i = 0; i < n; ++i) {
            const ValueOps* eo = nullptr;
            EXPECT_EQ(detail::contiguous_place(&c, i, o), o->element_of(&c, i, &eo)) << i;
        }
        EXPECT_EQ(detail::contiguous_place(&c, n, o), nullptr);
    }

    // a plain record holding records of its own type: a cycle of plain
    // tables; and a record described object by object
    struct tree_node {
        int64_t value = 0;
        vector<tree_node> children;

        void describe(field_list& f) {
            f.add("value", value);
            f.add("children", children);
        }
    };

    struct shape {
        int64_t id = 0;

        virtual ~shape() = default;
        virtual void describe(field_list& f) {
            f.add("id", id);
        }
    };
}

TEST(ValueOpsHolds, ContiguousPlaceAsElementOf) {
    vector<int64_t> v{1, 2, 3, 4, 5};
    place_as_element_of(v, 5);
    vector<counted> records(3);
    place_as_element_of(records, 3);
    dynamic_array<string> d(4);
    place_as_element_of(d, 4);
    std::array<int16_t, 7> a{};
    place_as_element_of(a, 7);
    int64_t raw[3] = {};
    place_as_element_of(raw, 3);
    vector<int64_t> none;
    place_as_element_of(none, 0);
}

TEST(ValueOpsHolds, PlainCycleAndPerObject) {
    field_list scratch;
    tree_node t;
    const detail::MapperTable* tt = detail::value_ops<tree_node>()->default_view(&t, &scratch);
    ASSERT_NE(tt, nullptr);
    EXPECT_EQ(tt->plain, detail::DescribeOnce);
    static_assert(!detail::calls_program_of<vector<tree_node>>());
    shape s;
    const detail::MapperTable* ts = detail::value_ops<shape>()->default_view(&s, &scratch);
    ASSERT_NE(ts, nullptr);
    EXPECT_TRUE(detail::value_ops<shape>()->per_object);
    EXPECT_FALSE(ts->plain);
}
