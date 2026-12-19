//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The model of clone under the program's code that changes a container
// while clone copies it (package 1508): a bag of every container kind, its
// elements read through the program's code (an entry's getter, a value form,
// a type's own text, a describe object by object), each call checking that
// what it is given is alive and not a place the change left, and the one
// call armed changing the container (erasing the others, erasing the open
// element, growing it, resetting or switching the holder). What clone must
// then do (expect_of) is the page's (docs/sgcl/encoding/clone.md), never the
// implementation's. Used by tests/encoding/graph_clone.cpp and the fuzz
// harness tests/encoding/fuzz/graph_clone_fuzz.cpp.
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/collector.h>
#include <sgcl/core/deque.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/list.h>
#include <sgcl/core/map.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/set.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/sorted_set.h>
#include <sgcl/core/string.h>
#include <sgcl/core/variant.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/graph.h>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

namespace graph_clone {
    using namespace sgcl;
    using namespace sgcl::encoding;

    // A frame of its own for a case: the words it leaves behind lie on dead
    // stack, not in the caller's frame
    template<class F>
    SGCL_NOINLINE void case_frame(F&& f) {
        f();
    }

    // Told around what a case builds and changes, whose size follows the
    // case, not an input (the fuzz harness pauses its memory meter)
    inline void (*building)(bool) = nullptr;

    inline void built(bool on) {
        if (building) {
            building(on);
        }
    }

    constexpr uint64_t Alive = 0xA11CEA11CEull;
    constexpr uint64_t Dead = 0xDEADull;
    constexpr int64_t First = 1000;
    constexpr int64_t Items = 64;

    // Where the program's code runs, what it does, where the elements lie
    enum class code : uint8_t { getter, value_form, own_text, describe };
    enum class does : uint8_t { erase_others, erase_open, grow, reset_holder };
    enum class kind : uint8_t { vector, deque, list, sorted_set, hashed_set, sorted_map, hashed_map, optional, variant, keyed_map };

    struct cbag;

    // The watch: armed for one element (its id) and one kind of the
    // program's code, which then changes the target's container once; every
    // call of the program's code checks that what it is given is alive and
    // not a place the change left (stale), else counts it dead
    struct watch_t {
        bool armed = false;
        bool fired = false;
        code site = code::getter;
        does what = does::erase_others;
        kind where = kind::vector;
        int64_t at_id = 0;
        cbag* target = nullptr;
        std::vector<const void*> stale;
        int dead = 0;
    };
    inline watch_t watch;

    void act(code c, int64_t id, const void* at, uint64_t magic);

    struct citem;

    // Told by every element's describe where a test sets it (the kinds
    // outside the product, tests/encoding/graph_clone.cpp)
    inline void (*described)(const citem&) = nullptr;

    // A value form's way: a stamp, read and written as its id
    struct cstamp {
        int64_t id = 0;
        uint64_t magic = Alive;

        cstamp() = default;
        cstamp(const cstamp&) = default;
        cstamp(cstamp&&) = default;
        cstamp& operator=(const cstamp&) = default;
        cstamp& operator=(cstamp&&) = default;
        ~cstamp() {
            *static_cast<volatile uint64_t*>(&magic) = Dead;
        }

        void describe(field_list& f) {
            f.add("id", id);
        }
    };

    // A type's own text
    struct ctext {
        int64_t id = 0;
        uint64_t magic = Alive;

        ctext() = default;
        ctext(const ctext&) = default;
        ctext(ctext&&) = default;
        ctext& operator=(const ctext&) = default;
        ctext& operator=(ctext&&) = default;
        ~ctext() {
            *static_cast<volatile uint64_t*>(&magic) = Dead;
        }

        sgcl::string to_text() const {
            const int64_t own = id;   // read first: the code below may destroy this object (DESIGN 1667)
            act(code::own_text, id, this, magic);
            return sgcl::string(std::to_string(own));
        }

        static sgcl::optional<ctext> from_text(const sgcl::string& s) {
            ctext t;
            t.id = std::stoll(std::string(s.as_string_view()));
            return t;
        }
    };

    // The element: described object by object (it has virtual functions),
    // so that its describe is the program's code at each element
    struct citem {
        int64_t id = 0;
        cstamp st;
        ctext label;
        int64_t tail = 0;
        uint64_t magic = Alive;

        citem() = default;
        citem(const citem&) = default;
        citem(citem&&) = default;
        citem& operator=(const citem&) = default;
        citem& operator=(citem&&) = default;
        virtual ~citem() {
            *static_cast<volatile uint64_t*>(&magic) = Dead;
        }

        virtual void describe(field_list& f) {
            act(code::describe, id, this, magic);
            if (described) {
                described(*this);
            }
            f.add("id", id);
            f.add("st", st);
            f.add("label", label);
            f.add("tail", tail);
        }

        friend bool operator==(const citem& a, const citem& b) noexcept {
            return a.id == b.id;
        }
        friend bool operator<(const citem& a, const citem& b) noexcept {
            return a.id < b.id;
        }
    };

    struct chash {
        size_t operator()(const citem& i) const noexcept {
            return std::hash<int64_t>()(i.id);
        }
    };

    // A map key of a text of its own: core runs its from_text for every key
    // when it puts the copy's entries into the map (take_entries), the
    // program's code (RULES 14, pitfall 35). The key whose id is
    // ckey::refused refuses its own text (a test sets it)
    struct ckey {
        int64_t id = 0;

        sgcl::string to_text() const {
            return sgcl::string(std::to_string(id));
        }

        static sgcl::optional<ckey> from_text(const sgcl::string& s) {
            ckey k;
            k.id = std::stoll(std::string(s.as_string_view()));
            if (k.id == refused) {
                return sgcl::nullopt;
            }
            return k;
        }

        friend bool operator<(const ckey& a, const ckey& b) noexcept {
            return a.id < b.id;
        }
        friend bool operator==(const ckey& a, const ckey& b) noexcept {
            return a.id == b.id;
        }

        static inline int64_t refused = -1;   // the key whose text does not read back (a test sets it)
    };

    inline citem item(int64_t id) {
        citem i;
        i.id = id;
        i.st.id = id;
        i.label.id = id;
        i.tail = id + 4000;
        return i;
    }

    struct cbag {
        int64_t tag = 0;
        sgcl::vector<citem> v;
        sgcl::deque<citem> d;
        sgcl::list<citem> l;
        sgcl::sorted_set<citem> ss;
        sgcl::set<citem, chash> hs;
        sgcl::sorted_map<int64_t, citem> sm;
        sgcl::map<int64_t, citem> hm;
        sgcl::optional<citem> o;
        sgcl::variant<int64_t, citem> va;
        sgcl::vector<cbag> down;   // the levels by value
        sgcl::sorted_map<ckey, citem> km;

        void describe(field_list& f) {
            f.add("tag", tag);
            f.add("v", v);
            f.add("d", d);
            f.add("l", l);
            f.add("ss", ss);
            f.add("hs", hs);
            f.add("sm", sm);
            f.add("hm", hm);
            f.add("o", o);
            f.add("va", va);
            f.add("down", down);
            f.add("km", km);
        }
    };

    // The places of the elements of the bag's container k (each element's,
    // its stamp's and its text's)
    inline std::vector<const void*> places(const cbag& b, kind k) {
        std::vector<const void*> out;
        auto add = [&](const citem& i) {
            out.push_back(&i);
            out.push_back(&i.st);
            out.push_back(&i.label);
        };
        switch (k) {
            case kind::vector:
                for (const citem& i : b.v) {
                    add(i);
                }
                break;
            case kind::deque:
                for (const citem& i : b.d) {
                    add(i);
                }
                break;
            case kind::list:
                for (const citem& i : b.l) {
                    add(i);
                }
                break;
            case kind::sorted_set:
                for (const citem& i : b.ss) {
                    add(i);
                }
                break;
            case kind::hashed_set:
                for (const citem& i : b.hs) {
                    add(i);
                }
                break;
            case kind::sorted_map:
                for (const auto& [key, i] : b.sm) {
                    add(i);
                }
                break;
            case kind::hashed_map:
                for (const auto& [key, i] : b.hm) {
                    add(i);
                }
                break;
            case kind::optional:
                if (b.o) {
                    add(*b.o);
                }
                break;
            case kind::variant:
                if (const citem* i = sgcl::get_if<citem>(&b.va)) {
                    add(*i);
                }
                break;
            case kind::keyed_map:
                for (const auto& [key, i] : b.km) {
                    add(i);
                }
                break;
        }
        return out;
    }

    // The ids of the container k in its iteration's order
    inline std::vector<int64_t> ids(const cbag& b, kind k) {
        std::vector<int64_t> out;
        const std::vector<const void*> p = places(b, k);
        for (size_t i = 0; i < p.size(); i += 3) {
            out.push_back(static_cast<const citem*>(p[i])->id);
        }
        return out;
    }

    // The elements a growth adds (4096 by default; a test of small growths sets it)
    inline size_t grow_by = 4096;

    // The change: on the target's container k, from the element `id`'s own code
    inline void change(cbag& b, kind k, does what, int64_t id) {
        switch (what) {
            case does::erase_others:
                for (int64_t j = First; j < First + Items; ++j) {
                    if (j == id) {
                        continue;
                    }
                    switch (k) {
                        case kind::vector:
                            std::erase_if(b.v, [j](const citem& e) noexcept { return e.id == j; });
                            break;
                        case kind::deque:
                            std::erase_if(b.d, [j](const citem& e) noexcept { return e.id == j; });
                            break;
                        case kind::list:
                            b.l.remove_if([j](const citem& e) noexcept { return e.id == j; });
                            break;
                        case kind::sorted_set:
                            b.ss.erase(item(j));
                            break;
                        case kind::hashed_set:
                            b.hs.erase(item(j));
                            break;
                        case kind::sorted_map:
                            b.sm.erase(j);
                            break;
                        case kind::hashed_map:
                            b.hm.erase(j);
                            break;
                        case kind::keyed_map:
                            b.km.erase(ckey{j});
                            break;
                        default:
                            break;
                    }
                }
                break;
            case does::erase_open:
                if (k == kind::vector) {
                    std::erase_if(b.v, [id](const citem& e) noexcept { return e.id == id; });
                } else {
                    std::erase_if(b.d, [id](const citem& e) noexcept { return e.id == id; });
                }
                break;
            case does::grow:
                for (int64_t j = 9000; j < 9000 + int64_t(grow_by); ++j) {
                    switch (k) {
                        case kind::vector:
                            b.v.push_back(item(j));
                            break;
                        case kind::deque:
                            b.d.push_back(item(j));
                            break;
                        case kind::list:
                            b.l.push_back(item(j));
                            break;
                        case kind::sorted_set:
                            b.ss.insert(item(j));
                            break;
                        case kind::hashed_set:
                            b.hs.insert(item(j));
                            break;
                        case kind::sorted_map:
                            b.sm.try_emplace(j, item(j));
                            break;
                        case kind::hashed_map:
                            b.hm.try_emplace(j, item(j));
                            break;
                        case kind::keyed_map:
                            b.km.try_emplace(ckey{j}, item(j));
                            break;
                        default:
                            break;
                    }
                }
                break;
            case does::reset_holder:
                if (k == kind::optional) {
                    b.o.reset();
                } else {
                    b.va = int64_t(7);
                }
                break;
        }
    }

    inline void act(code c, int64_t id, const void* at, uint64_t magic) {
        watch_t& w = watch;
        if (magic != Alive || std::find(w.stale.begin(), w.stale.end(), at) != w.stale.end()) {
            ++w.dead;
            return;
        }
        if (!w.armed || c != w.site || id != w.at_id) {
            return;
        }
        w.armed = false;
        w.fired = true;
        cbag& b = *w.target;
        built(true);
        const std::vector<const void*> before = places(b, w.where);
        change(b, w.where, w.what, id);
        const std::vector<const void*> after = places(b, w.where);
        built(false);
        for (const void* p : before) {
            if (std::find(after.begin(), after.end(), p) == after.end()) {
                w.stale.push_back(p);
            }
        }
        collector::force_collect(true);
        collector::force_collect(true);
    }

    // The bag at depth levels - 1 under top (through down, one element a
    // level) holding the 64 elements in its container k
    inline cbag* fill(cbag& top, kind k, size_t levels) {
        cbag* b = &top;
        for (size_t i = 1; i < levels; ++i) {
            b->down.push_back(cbag{});
            b = &b->down[0];
        }
        for (int64_t j = First; j < First + Items; ++j) {
            switch (k) {
                case kind::vector:
                    b->v.push_back(item(j));
                    break;
                case kind::deque:
                    b->d.push_back(item(j));
                    break;
                case kind::list:
                    b->l.push_back(item(j));
                    break;
                case kind::sorted_set:
                    b->ss.insert(item(j));
                    break;
                case kind::hashed_set:
                    b->hs.insert(item(j));
                    break;
                case kind::sorted_map:
                    b->sm.try_emplace(j, item(j));
                    break;
                case kind::hashed_map:
                    b->hm.try_emplace(j, item(j));
                    break;
                case kind::optional:
                    if (j == First) {
                        b->o = item(j);
                    }
                    break;
                case kind::variant:
                    if (j == First) {
                        b->va = item(j);
                    }
                    break;
                case kind::keyed_map:
                    b->km.try_emplace(ckey{j}, item(j));
                    break;
            }
        }
        return b;
    }

    inline const cbag& deepest(const cbag& top, size_t levels) {
        const cbag* b = &top;
        for (size_t i = 1; i < levels; ++i) {
            b = &b->down[0];
        }
        return *b;
    }

    // The getter's, the value form's and the setters' way: clone through a
    // mapper (the call's mapper over every bag; the item's under each
    // container's entry, down to the first pointer)
    inline mapper<cstamp> stamp_form() {
        return mapper<cstamp>([](cstamp& s, int64_t v) { s.id = v; }, [](const cstamp& s) {
            const auto read_first = s.id;   // read first: the code below may destroy it (DESIGN 1667)
            act(code::value_form, s.id, &s, s.magic);
            return read_first;
        });
    }

    inline mapper<citem> item_mapper() {
        return mapper<citem>({
            {"id", [](citem& i, int64_t v) { i.id = v; }, [](const citem& i) {
                 const auto read_first = i.id;   // read first: the code below may destroy it (DESIGN 1667)
                 act(code::getter, i.id, &i, i.magic);
                 return read_first;
             }},
            {"st", &citem::st, &citem::st, stamp_form()},
            {"label", &citem::label, &citem::label},
            {"tail", &citem::tail, &citem::tail},
        });
    }

    inline mapper<cbag> bag_mapper() {
        const mapper<citem> it = item_mapper();
        return mapper<cbag>({
            {"tag", &cbag::tag, &cbag::tag},
            {"v", &cbag::v, &cbag::v, it},
            {"d", &cbag::d, &cbag::d, it},
            {"l", &cbag::l, &cbag::l, it},
            {"ss", &cbag::ss, &cbag::ss, it},
            {"hs", &cbag::hs, &cbag::hs, it},
            {"sm", &cbag::sm, &cbag::sm, it},
            {"hm", &cbag::hm, &cbag::hm, it},
            {"o", &cbag::o, &cbag::o, it},
            {"va", &cbag::va, &cbag::va},
            {"down", &cbag::down, &cbag::down},
            {"km", &cbag::km, &cbag::km, it},
        });
    }

    inline size_t count_of(const cbag& b, kind k) {
        return places(b, k).size() / 3;
    }

    // What the copy is to be: thrown for, or the copy of one element (the
    // others erased ahead, passed over), or of all of them (erased behind)
    enum class expect : uint8_t { throws, one, all };

    // The two words of the throw: the program's code changed an open value
    // or an in-place copy's count; a container gave more elements than its
    // copy was made for (a growth: by the program's code, or by another
    // thread where it is a concurrent container)
    inline constexpr const char* Changed = "clone: a container was changed by the program's code while it was walked";
    inline constexpr const char* Grew = "clone: a container grew while it was copied";

    inline expect expect_of(kind k, does d, bool first) {
        switch (k) {
            case kind::list:
                // its nodes held for the walk (package 1560): the elements
                // added not given, the copy whole; one erased ahead leaves
                // the copy in place short of the count it was made with
                if (d == does::grow) {
                    return expect::all;
                }
                return d == does::erase_others && !first ? expect::all : expect::throws;
            case kind::sorted_set:
            case kind::sorted_map:
            case kind::keyed_map:
            case kind::hashed_set:
            case kind::hashed_map:
                if (d == does::grow) {
                    // a node container's nodes held for the walk (package
                    // 1560): the keys added not given, each held one copied
                    // once (before, they lay ahead and were given past the
                    // copy's room: thrown for); a hashed one's too, its count
                    // no more read again after its walk, which gives every
                    // node it held whatever the table's relinking (DESIGN
                    // 1568; on b233a9cd7 thrown for)
                    return expect::all;
                }
                return first ? expect::one : expect::all;
            default:
                return expect::throws;
        }
    }

    struct outcome {
        bool fired = false;
        bool threw = false;
        std::string why;     // a logic_error's words
        int dead = 0;
        size_t copied = 0;   // the copy's elements in its container k
        bool whole = true;   // each copied element alive, its fields of its id
    };

    inline bool whole_item(const citem& i) {
        const bool known = (i.id >= First && i.id < First + Items) || (i.id >= 9000 && i.id < 9000 + int64_t(grow_by));
        return i.magic == Alive && known && i.st.id == i.id && i.label.id == i.id && i.tail == i.id + 4000;
    }

    SGCL_NOINLINE inline outcome run(kind k, code c, does d, size_t levels, bool first, size_t grow = 4096) {
        outcome o;
        grow_by = grow;
        case_frame([&] {
            cbag top;
            built(true);
            cbag* target = fill(top, k, levels);
            built(false);
            const std::vector<int64_t> order = ids(*target, k);
            watch = watch_t{};
            watch.site = c;
            watch.what = d;
            watch.where = k;
            watch.target = target;
            watch.at_id = d == does::erase_open ? order[order.size() / 2] : first ? order.front() : order.back();
            watch.armed = true;
            try {
                cbag copy = c == code::getter || c == code::value_form ? clone(top, bag_mapper()) : clone(top);
                const cbag& at = deepest(copy, levels);
                o.copied = count_of(at, k);
                const std::vector<const void*> p = places(at, k);
                for (size_t i = 0; i < p.size(); i += 3) {
                    o.whole = o.whole && whole_item(*static_cast<const citem*>(p[i]));
                }
            } catch (const std::logic_error& e) {
                o.threw = true;
                o.why = e.what();
            }
            o.fired = watch.fired;
            o.dead = watch.dead;
            watch = watch_t{};
        });
        grow_by = 4096;
        return o;
    }
}
