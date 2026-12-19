//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The program's own code changing the value a walk of the library writes
// (DESIGN 1514, 1522): the stencil's walk over a value of the program
// (tests/txt/stencil_kept_places.cpp) and slog's text and JSON forms of one
// (tests/slog/kept_places.cpp). A registry of the live addresses
// (constructors insert, destructors erase) tells whether a getter, a value
// form, a representation, a text form or a describe was given a destroyed
// object; an act changes a container, an optional or a variant while the
// walk stands in it, then collects.
//
// The product: every kind of container a walk reads (a vector, a deque, a
// fixed array, a list, a hashed and a sorted map, a tuple, an optional)
// holding elements of every kind of the program's code (a getter, a text
// form, a describe run object by object, a record's value form, a scalar's
// representations, a scalar's value form), with
//   - the leaf's own holder changed: the container lies in a record that is
//     an element of an outer vector, which the code grows (the outer element
//     is open: the walk must stop, never read it);
//   - the open container changed: a vector or a deque the code grows (the
//     walk stops where it still owes the element reads, and goes on by index
//     where the code was the element's last read), an optional it empties
//     (the same), a hashed map it inserts into (slog's walk and the
//     stencil's hold each entry's node and go on, the added entries not
//     written: packages 1544 and 1559), a list or a sorted map it inserts
//     into (the iteration goes on).
#pragma once

#include <sgcl/core/collector.h>
#include <sgcl/core/deque.h>
#include <sgcl/core/list.h>
#include <sgcl/core/map.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/json.h>

#include <array>
#include <cstdint>
#include <mutex>
#include <set>
#include <string>
#include <tuple>
#include <type_traits>

namespace kept_places {
    using namespace sgcl;

    inline std::mutex live_lock;
    inline std::set<const void*>& live() {
        static std::set<const void*> s;   // plain data of the test, under live_lock
        return s;
    }
    inline void lives(const void* p, bool alive) {
        std::lock_guard<std::mutex> g(live_lock);
        if (alive) {
            live().insert(p);
        } else {
            live().erase(p);
        }
    }
    inline bool is_alive(const void* p) {
        std::lock_guard<std::mutex> g(live_lock);
        return live().count(p) != 0;
    }

    // What fires, where, and what was seen
    struct state_t {
        void* parent = nullptr;     // what the act changes (its kind the act's)
        void (*act)() = nullptr;
        bool armed = false;
        int32_t fire_id = -1;       // the element whose code fires
        int fire_field = 0;         // 0: its first read, 1: its second, 2: its describe
        int fired = 0;
        int seen_dead = 0;
        int calls = 0;
    };
    inline state_t st;

    inline void act_now(int32_t id, int field) {
        if (st.armed && id == st.fire_id && field == st.fire_field) {
            st.armed = false;
            ++st.fired;
            st.act();
            collector::force_collect(true);
            collector::force_collect(true);
        }
    }
    inline void check(const void* p) {
        ++st.calls;
        if (!is_alive(p)) {
            ++st.seen_dead;
        }
    }

    // A record read through getters (el_view): its id's getter, then its
    // tail's
    struct el {
        int32_t id = 0;
        int32_t tail = 0;
        el() {
            lives(this, true);
        }
        el(int32_t i, int32_t t) : id(i), tail(t) {
            lives(this, true);
        }
        el(const el& o) : id(o.id), tail(o.tail) {
            lives(this, true);
        }
        el& operator=(const el& o) {
            id = o.id;
            tail = o.tail;
            return *this;
        }
        ~el() {
            lives(this, false);
        }
    };

    // A text type: its to_text checks it is alive and acts (one read); with
    // rep_view, a scalar of two representations (two reads)
    struct ptext {
        int32_t v = 0;
        ptext() {
            lives(this, true);
        }
        explicit ptext(int32_t x) : v(x) {
            lives(this, true);
        }
        ptext(int32_t x, int32_t) : v(x) {
            lives(this, true);
        }
        ptext(const ptext& o) : v(o.v) {
            lives(this, true);
        }
        ptext& operator=(const ptext& o) {
            v = o.v;
            return *this;
        }
        ~ptext() {
            lives(this, false);
        }
        // its value read before the act, which may destroy it
        string to_text() const {
            const int32_t x = v;
            check(this);
            act_now(x, 0);
            return string(std::to_string(x));
        }
        static optional<ptext> from_text(const string& s) {
            return ptext(int32_t(std::stoi(std::string(s.as_string_view()))));
        }
    };

    // A type described object by object (virtual functions): its describe
    // is the program's code and acts after naming its fields, whose text
    // forms are read after it
    struct vel {
        int32_t id = 0;
        ptext a;
        ptext b;
        vel() = default;
        explicit vel(int32_t i) : id(i), a(i + 1000), b(i + 2000) {}
        vel(int32_t i, int32_t) : vel(i) {}
        vel(const vel&) = default;
        vel& operator=(const vel&) = default;
        virtual ~vel() = default;
        void describe(field_list& f) {
            f.add("id", id);
            f.add("a", a);
            f.add("b", b);
            act_now(id, 2);
        }
    };

    // A record of no description written as one value, by its view's value
    // form (one read)
    struct vfel {
        int32_t v = 0;
        vfel() {
            lives(this, true);
        }
        vfel(int32_t x, int32_t) : v(x) {
            lives(this, true);
        }
        vfel(const vfel& o) : v(o.v) {
            lives(this, true);
        }
        vfel& operator=(const vfel& o) {
            v = o.v;
            return *this;
        }
        ~vfel() {
            lives(this, false);
        }
    };

    inline mapper_view<el> el_view() {
        return mapper_view<el>({
            {"id",
             [](const el& e) {
                 check(&e);
                 const int32_t r = e.id;
                 act_now(r, 0);
                 return r;
             }},
            {"tail",
             [](const el& e) {
                 check(&e);
                 const int32_t i = e.id;
                 const int32_t r = e.tail;
                 act_now(i, 1);
                 return r;
             }},
        });
    }

    inline mapper_view<ptext> rep_view() {
        return mapper_view<ptext>({
            {"a",
             [](const ptext& t) {
                 check(&t);
                 const int32_t r = t.v;
                 act_now(r, 0);
                 return r;
             }},
            {"b",
             [](const ptext& t) {
                 check(&t);
                 const int32_t r = t.v;
                 act_now(r, 1);
                 return r + 1;
             }},
        });
    }

    inline mapper_view<vfel> vf_view() {
        return mapper_view<vfel>([](const vfel& x) {
            check(&x);
            const int32_t r = x.v;
            act_now(r, 0);
            return r;
        });
    }

    // A scalar (a text type) written as one value by a view's value form
    inline mapper_view<ptext> scalar_form_view() {
        return mapper_view<ptext>([](const ptext& t) {
            check(&t);
            const int32_t r = t.v;
            act_now(r, 0);
            return r;
        });
    }

    // The kinds of the program's code at the site, each with its element
    // type, the view it is written through (none: its own text form or
    // describe), the read that fires and whether the element is read again
    // after it
    enum class code : uint8_t { getter, text_form, describe, value_form, representation, scalar_value_form };

    inline const char* name_of(code k) {
        switch (k) {
            case code::getter: return "getter";
            case code::text_form: return "text form";
            case code::describe: return "describe";
            case code::value_form: return "value form";
            case code::representation: return "representation";
            case code::scalar_value_form: return "scalar's value form";
        }
        return "?";
    }

    template<code K>
    using element_t = std::conditional_t<K == code::getter, el,
                      std::conditional_t<K == code::text_form || K == code::representation || K == code::scalar_value_form, ptext,
                      std::conditional_t<K == code::describe, vel, vfel>>>;

    inline constexpr int fire_field_of(code k) {
        return k == code::describe ? 2 : 0;
    }

    // Whether the walk reads the element, or a place the code's result may
    // lie in, after the code that fires: a getter's next field or its
    // result (a getter may return a reference into the object), a
    // described object's fields, a representation's or a scalar's value
    // form's result; a text form's and a record's value form's text is
    // made and written whole
    inline constexpr bool read_after(code k) {
        return k == code::getter || k == code::describe || k == code::representation || k == code::scalar_value_form;
    }

    // Whether elements of kind K are written through a view at their entry
    inline constexpr bool viewed(code k) {
        return k == code::getter || k == code::value_form || k == code::representation || k == code::scalar_value_form;
    }

    template<code K>
    auto view_of() {
        if constexpr (K == code::getter) {
            return el_view();
        } else if constexpr (K == code::representation) {
            return rep_view();
        } else if constexpr (K == code::scalar_value_form) {
            return scalar_form_view();
        } else {
            return vf_view();
        }
    }

    // The containers a walk reads: four elements (ids 0 to 3), or one (an
    // optional), or two (a tuple: both id 1)
    enum class kind : uint8_t { vector, deque, array, list, map, sorted_map, tuple, optional };
    inline const char* name_of(kind c) {
        switch (c) {
            case kind::vector: return "vector";
            case kind::deque: return "deque";
            case kind::array: return "fixed array";
            case kind::list: return "list";
            case kind::map: return "map";
            case kind::sorted_map: return "sorted map";
            case kind::tuple: return "tuple";
            case kind::optional: return "optional";
        }
        return "?";
    }

    template<kind C, class E>
    struct container_of;
    template<class E> struct container_of<kind::vector, E> { using type = vector<E>; };
    template<class E> struct container_of<kind::deque, E> { using type = deque<E>; };
    template<class E> struct container_of<kind::array, E> { using type = std::array<E, 4>; };
    template<class E> struct container_of<kind::list, E> { using type = list<E>; };
    template<class E> struct container_of<kind::map, E> { using type = map<string, E>; };
    template<class E> struct container_of<kind::sorted_map, E> { using type = sorted_map<string, E>; };
    template<class E> struct container_of<kind::tuple, E> { using type = std::tuple<E, E>; };
    template<class E> struct container_of<kind::optional, E> { using type = optional<E>; };

    template<kind C, class E>
    using container_t = typename container_of<C, E>::type;

    template<kind C, class E>
    container_t<C, E> filled() {
        container_t<C, E> c;
        if constexpr (C == kind::vector || C == kind::deque || C == kind::list) {
            for (int32_t k = 0; k < 4; ++k) {
                c.push_back(E(k, k + 100));
            }
        } else if constexpr (C == kind::array) {
            for (int32_t k = 0; k < 4; ++k) {
                c[size_t(k)] = E(k, k + 100);
            }
        } else if constexpr (C == kind::map || C == kind::sorted_map) {
            for (int32_t k = 0; k < 4; ++k) {
                c[string("k" + std::to_string(k))] = E(k, k + 100);
            }
        } else if constexpr (C == kind::tuple) {
            c = std::tuple<E, E>(E(1, 101), E(1, 102));
        } else {
            c = E(1, 101);
        }
        return c;
    }

    // An element of an outer vector holding the container, and a member
    // read after it
    template<class Cn>
    struct holder {
        int32_t tag = 0;
        Cn inner;
        int32_t last = 0;
    };

    template<class Cn>
    struct outer {
        int32_t tag = 0;
        vector<holder<Cn>> rows;
    };

    // The outer vector the code grows: its tag's getter keeps its place
    template<class Cn>
    void grow_rows() {
        auto& rows = static_cast<outer<Cn>*>(st.parent)->rows;
        for (int i = 0; i < 4096; ++i) {
            rows.push_back(holder<Cn>());
        }
    }

    template<kind C, code K>
    mapper_view<outer<container_t<C, element_t<K>>>> outer_view() {
        using Cn = container_t<C, element_t<K>>;
        mapper_view<holder<Cn>> hv = [] {
            if constexpr (viewed(K)) {
                return mapper_view<holder<Cn>>({{"tag", &holder<Cn>::tag}, {"inner", &holder<Cn>::inner, view_of<K>()}, {"last", &holder<Cn>::last}});
            } else {
                return mapper_view<holder<Cn>>({{"tag", &holder<Cn>::tag}, {"inner", &holder<Cn>::inner}, {"last", &holder<Cn>::last}});
            }
        }();
        return mapper_view<outer<Cn>>({
            {"tag",
             [](const outer<Cn>& o) {
                 st.parent = const_cast<outer<Cn>*>(&o);
                 return o.tag;
             }},
            {"rows", &outer<Cn>::rows, hv},
        });
    }

    // The container itself the code changes: a bag holding it
    template<class Cn>
    struct bag {
        int32_t tag = 0;
        Cn items;
    };

    template<class Cn>
    void grow_items() {
        auto& items = static_cast<bag<Cn>*>(st.parent)->items;
        for (int i = 0; i < 4096; ++i) {
            if constexpr (requires { items.push_back(typename Cn::value_type()); }) {
                items.push_back(typename Cn::value_type());
            } else {
                items[string("z" + std::to_string(i))] = typename Cn::mapped_type();
            }
        }
    }

    // The optional the code empties
    template<class Cn>
    void reset_items() {
        static_cast<bag<Cn>*>(st.parent)->items.reset();
    }

    // The act on the open container: an optional emptied, any other grown
    template<kind C, class Cn>
    constexpr auto open_act() -> void (*)() {
        if constexpr (C == kind::optional) {
            return &reset_items<Cn>;
        } else {
            return &grow_items<Cn>;
        }
    }

    template<kind C, code K>
    mapper_view<bag<container_t<C, element_t<K>>>> bag_view() {
        using Cn = container_t<C, element_t<K>>;
        if constexpr (viewed(K)) {
            return mapper_view<bag<Cn>>({
                {"tag",
                 [](const bag<Cn>& b) {
                     st.parent = const_cast<bag<Cn>*>(&b);
                     return b.tag;
                 }},
                {"items", &bag<Cn>::items, view_of<K>()},
            });
        } else {
            return mapper_view<bag<Cn>>({
                {"tag",
                 [](const bag<Cn>& b) {
                     st.parent = const_cast<bag<Cn>*>(&b);
                     return b.tag;
                 }},
                {"items", &bag<Cn>::items},
            });
        }
    }

    // A tuple's elements are given no view at an entry: only the kinds
    // written without one
    inline constexpr bool supported(kind c, code k) {
        return c != kind::tuple || !viewed(k);
    }

    // The containers the code can change in place: not a fixed array's or
    // a tuple's count
    inline constexpr bool changes(kind c) {
        return c != kind::array && c != kind::tuple;
    }

    // Whether the open container keeps its elements and its order while
    // the code grows it (nodes in a list or a tree), so that the walk goes
    // on; a hashed map's growth may rehash it, and a walk that sees its
    // count change stops as at a vector's growth
    inline constexpr bool node_based(kind c) {
        return c == kind::list || c == kind::sorted_map;
    }

    // Whether the open container's change stops a walk that iterates a
    // hashed map by its own order: always a hashed map's (its count
    // changed), a vector's, a deque's or an optional's where the element is
    // read again after the code (slog's walk and the stencil's, which hold
    // a map's entries, have their own: stops_slog, stencil_stops)
    inline constexpr bool stops(kind c, bool read_after) {
        return c == kind::map || (!node_based(c) && read_after);
    }


    // The forms the reviews of 2026-11-21 named (DESIGN 1520, 1521):
    //   - a map's key whose kind is not text and whose type has a to_text,
    //     one with to_json too (core's kind custom_json), its text made by
    //     core through the type before its entry: the program's code;
    //   - a getter's returned value whose destructor is the program's code,
    //     run after the entry's emission returns.
    struct jkey {
        int32_t v = 0;
        string to_text() const {
            const int32_t x = v;
            act_now(x, 0);
            return string("j" + std::to_string(x));
        }
        static optional<jkey> from_text(const string& s) {
            return jkey{int32_t(std::stoi(std::string(s.as_string_view().substr(1))))};
        }
        encoding::json to_json() const {
            return encoding::json(int64_t(v));
        }
        static optional<jkey> from_json(const encoding::json&) {
            return nullopt;
        }
        friend bool operator==(const jkey&, const jkey&) = default;
        friend bool operator<(const jkey& a, const jkey& b) {
            return a.v < b.v;
        }
    };

    // An outer vector of holders of a map keyed by jkey: the key's text
    // grows the outer vector
    using keyed_map = sorted_map<jkey, int32_t>;
    inline mapper_view<outer<keyed_map>> keyed_view() {
        mapper_view<holder<keyed_map>> hv({{"tag", &holder<keyed_map>::tag}, {"inner", &holder<keyed_map>::inner}, {"last", &holder<keyed_map>::last}});
        return mapper_view<outer<keyed_map>>({
            {"tag",
             [](const outer<keyed_map>& o) {
                 st.parent = const_cast<outer<keyed_map>*>(&o);
                 return o.tag;
             }},
            {"rows", &outer<keyed_map>::rows, hv},
        });
    }
    inline void fill_keyed(outer<keyed_map>& v) {
        v.tag = 1;
        for (int32_t r = 0; r < 2; ++r) {
            holder<keyed_map> h;
            h.tag = r + 1;
            for (int32_t k = 0; k < 4; ++k) {
                h.inner[jkey{r * 4 + k}] = k;
            }
            h.last = r + 7;
            v.rows.push_back(h);
        }
    }

    // A getter's value whose destructor acts (field 4), in a record whose
    // next field, a text type, is read by its place after it
    struct dval {
        int32_t v = 0;
        ~dval() {
            act_now(v, 4);
        }
        void describe(field_list& f) {
            f.add("v", v);
        }
    };
    struct drow {
        int32_t id = 0;
        ptext tail;
    };
    inline mapper_view<bag<vector<drow>>> drow_view() {
        mapper_view<drow> rv({
            {"d",
             [](const drow& r) {
                 return dval{r.id};
             }},
            {"tail", &drow::tail},
        });
        return mapper_view<bag<vector<drow>>>({
            {"tag",
             [](const bag<vector<drow>>& b) {
                 st.parent = const_cast<bag<vector<drow>>*>(&b);
                 return b.tag;
             }},
            {"items", &bag<vector<drow>>::items, rv},
        });
    }
    inline void fill_drows(bag<vector<drow>>& b) {
        b.tag = 1;
        for (int32_t k = 0; k < 4; ++k) {
            drow r;
            r.id = k;
            r.tail = ptext(k + 100);
            b.items.push_back(r);
        }
    }

    // A place the program's code hands out (the review of package 1522, D1):
    // a getter, a value form or a representation that returns a reference
    // to a place below a holder the walk never stood in (an element of a
    // vector member, the value of an optional member), whose own code then
    // changes that holder. The walk reads the value from a copy it holds.
    //
    // A getter returning a reference to the first element of a vector of the
    // same record; the element's id getter grows the vector
    struct rbag {
        int32_t tag = 0;
        vector<el> items;
    };
    inline void grow_rbag() {
        auto& items = static_cast<rbag*>(st.parent)->items;
        for (int i = 0; i < 4096; ++i) {
            items.push_back(el());
        }
    }
    inline mapper_view<rbag> rbag_view() {
        return mapper_view<rbag>({
            {"tag",
             [](const rbag& b) {
                 st.parent = const_cast<rbag*>(&b);
                 return b.tag;
             }},
            {"first", [](const rbag& b) -> const el& { return b.items[0]; }, el_view()},
        });
    }
    inline void fill_rbag(rbag& b) {
        b.tag = 1;
        for (int32_t k = 0; k < 4; ++k) {
            b.items.push_back(el(k, k + 100));
        }
    }

    // The same through an optional: a reference to its value, the value's
    // own getter empties it
    struct obag {
        int32_t tag = 0;
        optional<el> one;
    };
    inline void reset_obag() {
        static_cast<obag*>(st.parent)->one.reset();
    }
    inline mapper_view<obag> obag_view() {
        return mapper_view<obag>({
            {"tag",
             [](const obag& b) {
                 st.parent = const_cast<obag*>(&b);
                 return b.tag;
             }},
            {"one", [](const obag& b) -> const el& { return *b.one; }, el_view()},
        });
    }

    // A described element whose first field's text form acts and whose
    // second is read by its place after it; a holder of a vector of them
    // and of a text type written through a view whose value form, or whose
    // representation, returns a reference to the vector's first element
    struct del {
        ptext a;
        ptext b;
        del() = default;
        del(int32_t x, int32_t y) : a(x), b(y) {}
        void describe(field_list& f) {
            f.add("a", a);
            f.add("b", b);
        }
    };
    // A text type of its own for the scalar the views are of (a view of
    // ptext would stay in force over del's own fields in slog's walk)
    struct skey {
        int32_t v = 0;
        string to_text() const {
            return string(std::to_string(v));
        }
        static optional<skey> from_text(const string& s) {
            return skey{int32_t(std::stoi(std::string(s.as_string_view())))};
        }
    };
    struct dhold {
        int32_t tag = 0;
        vector<del> dels;
        skey s;
    };
    inline void grow_dels() {
        auto& dels = static_cast<dhold*>(st.parent)->dels;
        for (int i = 0; i < 4096; ++i) {
            dels.push_back(del());
        }
    }
    inline const del& first_del(const skey&) {
        return static_cast<dhold*>(st.parent)->dels[0];
    }
    inline mapper_view<dhold> dhold_form_view() {
        return mapper_view<dhold>({
            {"tag",
             [](const dhold& h) {
                 st.parent = const_cast<dhold*>(&h);
                 return h.tag;
             }},
            {"s", &dhold::s, mapper_view<skey>([](const skey& t) -> const del& { return first_del(t); })},
        });
    }
    inline mapper_view<dhold> dhold_rep_view() {
        return mapper_view<dhold>({
            {"tag",
             [](const dhold& h) {
                 st.parent = const_cast<dhold*>(&h);
                 return h.tag;
             }},
            {"s", &dhold::s, mapper_view<skey>({{"d", [](const skey& t) -> const del& { return first_del(t); }}})},
        });
    }
    inline void fill_dhold(dhold& h) {
        h.tag = 1;
        h.dels.push_back(del(7, 8));
        h.s = skey{9};
    }

    // A ring of three records (the re-review of package 1522, N1 and R11):
    // each record's next and previous ones handed out by a getter returning
    // a reference (ring), or held by tracked_ptr members of a described type
    // (pring). A walk that copies a getter's value still sees the cycle by
    // the place the getter returned; the getters' calls and the ids' texts
    // are counted, and a walk that does not see it ends at a budget (two
    // links at 64 levels are 2^64 paths)
    struct ring {
        int32_t id = 0;
        const ring* next_p = nullptr;
        const ring* prev_p = nullptr;
    };
    inline long ring_calls = 0;   // plain data of the test
    constexpr long RingBudget = 200000;
    struct ring_budget {};
    inline const ring& ring_step(const ring* to) {
        if (++ring_calls > RingBudget) {
            throw ring_budget{};
        }
        return *to;
    }
    // links: 1 next, 2 next and previous
    inline mapper_view<ring> ring_view(int links) {
        if (links == 1) {
            return mapper_view<ring>({
                {"id", &ring::id},
                {"next", [](const ring& r) -> const ring& { return ring_step(r.next_p); }},
            });
        }
        return mapper_view<ring>({
            {"id", &ring::id},
            {"next", [](const ring& r) -> const ring& { return ring_step(r.next_p); }},
            {"prev", [](const ring& r) -> const ring& { return ring_step(r.prev_p); }},
        });
    }
    // r[0] -> r[1] -> r[2] -> r[0], ids 1, 2, 3
    inline void link_ring(ring (&r)[3]) {
        for (int i = 0; i < 3; ++i) {
            r[i].id = i + 1;
            r[i].next_p = &r[(i + 1) % 3];
            r[i].prev_p = &r[(i + 2) % 3];
        }
    }

    // The id of a pring: its text counted against the budget, as a getter's
    // call is (the walk that does not see the cycle writes it 2^64 times)
    struct ring_id {
        int32_t v = 0;
        string to_text() const {
            if (++ring_calls > RingBudget) {
                throw ring_budget{};
            }
            return string(std::to_string(v));
        }
        static optional<ring_id> from_text(const string& s) {
            return ring_id{int32_t(std::stoi(std::string(s.as_string_view())))};
        }
    };
    // The ring by tracked_ptr members, one link (Links 1) or two; managed
    // objects, the cycle the collector's to free
    template<int Links>
    struct pring {
        ring_id id;
        tracked_ptr<pring> next;
        tracked_ptr<pring> prev;
        void describe(field_list& f) {
            f.add("id", id);
            f.add("next", next);
            if constexpr (Links == 2) {
                f.add("prev", prev);
            }
        }
    };
    // r1 -> r2 -> r3 -> r1, ids 1, 2, 3, each made and released before it is
    // linked
    template<int Links>
    tracked_ptr<pring<Links>> make_pring() {
        tracked_ptr<pring<Links>> r[3] = {make_tracked<pring<Links>>(), make_tracked<pring<Links>>(), make_tracked<pring<Links>>()};
        for (int i = 0; i < 3; ++i) {
            r[i]->id.v = i + 1;
            r[i]->next = r[(i + 1) % 3];
            r[i]->prev = r[(i + 2) % 3];
        }
        return r[0];
    }
}
