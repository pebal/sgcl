//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// slog's walks of a list, a set or a map whose elements run the program's
// code, on core's held iteration (DESIGN 1511, 1544): the text form (Go's
// %+v) and the JSON form (json.Marshal's) of a value whose element's getter,
// or whose key's text, erases the entry the walk stands on, erases another
// entry, or grows the container. Nothing destroyed is read; an entry erased
// before it is written is passed over, one added is not given, and the entry
// being written erased by its own code makes the value the error's text of
// DESIGN 1529, nothing thrown. A container core holds no element of (the
// program's own) is walked as before, by calls. Also: an omit_empty enum
// whose own operator== would grow the vector holding its record, never
// called (DESIGN 1650, #64: an enum's emptiness is its underlying value;
// DESIGN 1544 read it as the program's code), and a program's map that core's
// held key order refuses, through every path of slog that writes a map
// (DESIGN 1550: nothing thrown out of a log call).
#include <tests/common/memory_meter.h>
#include <tests/common/small_stack.h>
#include <tests/slog/common.h>
#include <tests/txt/kept_places.h>
#include <sgcl/core/collector.h>
#include <sgcl/core/list.h>
#include <sgcl/core/map.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/encoding/json.h>
#include <sgcl/immutable/map.h>
#include <sgcl/slog/detail/render.h>   // Lines::Keep, what a thread keeps of its line between records

#include <algorithm>
#include <cstdio>
#include <map>
#include <stdexcept>
#include <string>

namespace slog_held {
    using namespace kept_places;

    struct outcome {
        int fired = 0;
        int seen_dead = 0;
        bool threw = false;
        std::string out;
        std::string body;   // the line from "msg" on: the time's digits stand before it
    };

    const char* form(bool json) {
        return json ? "JSON" : "text";
    }

    constexpr const char* ErrorText = "!ERROR:slog: the program's code changed the value while it was written";

    // One record through the text logger or the JSON logger, inside a frame
    // that never touched the value; any exception out of the log call is
    // the test's failure (threw)
    template<class F>
    SGCL_NOINLINE outcome run(bool json, F&& make) {
        outcome o;
        off_frame([&] {
            io::buffer out;
            slog::logger lg(slog::options{.out = out, .level = slog::level(-100), .json = json, .utc = true});
            try {
                make(lg);
            } catch (...) {
                o.threw = true;
            }
            o.out = slog_test::text_of(out);
            o.body = o.out.substr(std::min(o.out.find("msg"), o.out.size()));
            o.fired = st.fired;
            o.seen_dead = st.seen_dead;
            st.armed = false;
            st.parent = nullptr;
        });
        return o;
    }

    bool whole_line(const std::string& s, bool json) {
        if (s.empty() || s.back() != '\n' || s.find('\n') != s.size() - 1) {
            return false;
        }
        return !json || encoding::json::parse(string(s.substr(0, s.size() - 1))).has_value();
    }

    // The error's text as the value of b's member items, once
    bool says_changed(const outcome& o, bool json) {
        const std::string v = std::string(json ? "\"items\":\"" : "b.items=\"") + ErrorText + "\"";
        return !o.threw && whole_line(o.out, json) && o.out.find(v) != std::string::npos && o.out.find(ErrorText, o.out.find(v) + v.size()) == std::string::npos
            && o.out.find(json ? "\"post\":22" : " post=22") != std::string::npos;
    }

    // A text type of a map's key: its to_text checks it is alive and acts
    // (field 0 of its id)
    struct pkey {
        int32_t v = 0;
        pkey() {
            lives(this, true);
        }
        explicit pkey(int32_t x) : v(x) {
            lives(this, true);
        }
        pkey(const pkey& o) : v(o.v) {
            lives(this, true);
        }
        pkey& operator=(const pkey& o) {
            v = o.v;
            return *this;
        }
        ~pkey() {
            lives(this, false);
        }
        string to_text() const {
            const int32_t x = v;
            check(this);
            act_now(x, 0);
            return string("k" + std::to_string(x));
        }
        static optional<pkey> from_text(const string& s) {
            return pkey(int32_t(std::stoi(std::string(s.as_string_view().substr(1)))));
        }
        friend bool operator<(const pkey& a, const pkey& b) {
            return a.v < b.v;
        }
    };

    // The program's own list (any range with a value_type: core reads it by
    // calls, ElementHold::calls) and its own map (no find)
    struct plist {
        using value_type = el;
        list<el> l;
        auto begin() const {
            return l.begin();
        }
        auto end() const {
            return l.end();
        }
        auto begin() {
            return l.begin();
        }
        auto end() {
            return l.end();
        }
        size_t size() const {
            return l.size();
        }
        void push_back(const el& e) {
            l.push_back(e);
        }
        void clear() {
            l.clear();
        }
    };

    struct pmap {
        using key_type = string;
        using mapped_type = el;
        using value_type = std::pair<const string, el>;
        using iterator = sorted_map<string, el>::iterator;
        using const_iterator = sorted_map<string, el>::const_iterator;
        sorted_map<string, el> m;
        iterator begin() {
            return m.begin();
        }
        iterator end() {
            return m.end();
        }
        const_iterator begin() const {
            return m.begin();
        }
        const_iterator end() const {
            return m.end();
        }
        size_t size() const {
            return m.size();
        }
        el& operator[](const string& k) {
            return m[k];
        }
        void erase(const string& k) {
            m.erase(k);
        }
    };

    template<class Cn>
    constexpr bool is_seq = requires(Cn& c) { c.push_back(el()); };

    template<class Cn>
    constexpr bool text_keys = requires { requires std::is_same_v<typename Cn::key_type, string>; };

    // Four elements, ids 0 to 3, tails 100 to 103; a map's keys k0 to k3
    template<class Cn>
    void fill(Cn& c) {
        for (int32_t k = 0; k < 4; ++k) {
            if constexpr (is_seq<Cn>) {
                c.push_back(el(k, k + 100));
            } else if constexpr (text_keys<Cn>) {
                c[string("k" + std::to_string(k))] = el(k, k + 100);
            } else {
                c[pkey(k)] = el(k, k + 100);
            }
        }
    }

    // The element of id `id` erased from the bag's container
    template<class Cn, int32_t Id>
    void erase_id() {
        auto& c = static_cast<bag<Cn>*>(st.parent)->items;
        if constexpr (is_seq<Cn>) {
            auto& l = [&]() -> auto& {
                if constexpr (requires { c.l; }) {
                    return c.l;
                } else {
                    return c;
                }
            }();
            for (auto i = l.begin(); i != l.end(); ++i) {
                if (i->id == Id) {
                    l.erase(i);
                    return;
                }
            }
        } else if constexpr (text_keys<Cn>) {
            c.erase(string("k" + std::to_string(Id)));
        } else {
            c.erase(pkey(Id));
        }
    }

    // 64 elements added, ids 1000 on, tails 2000 on
    template<class Cn>
    void grow() {
        auto& c = static_cast<bag<Cn>*>(st.parent)->items;
        for (int32_t k = 0; k < 64; ++k) {
            if constexpr (is_seq<Cn>) {
                c.push_back(el(1000 + k, 2000 + k));
            } else if constexpr (text_keys<Cn>) {
                c[string("z" + std::to_string(k))] = el(1000 + k, 2000 + k);
            } else {
                c[pkey(1000 + k)] = el(1000 + k, 2000 + k);
            }
        }
    }

    // The bag written through a view: its tag's getter notes it, its items
    // elements read by el_view's getters
    template<class Cn>
    mapper_view<bag<Cn>> view() {
        return mapper_view<bag<Cn>>({
            {"tag",
             [](const bag<Cn>& b) {
                 st.parent = const_cast<bag<Cn>*>(&b);
                 return b.tag;
             }},
            {"items", &bag<Cn>::items, el_view()},
        });
    }

    // The value logged with act armed on element 1's field (0: its id's
    // getter, or its key's to_text; 1: its tail's getter)
    template<class Cn>
    outcome log_bag(bool json, void (*act)(), int field) {
        return run(json, [&](slog::logger& lg) {
            bag<Cn> b;
            b.tag = 1;
            fill(b.items);
            st = state_t{&b, act, true, 1, field};
            lg.info("m", "pre", 11, "b", slog::value(b, view<Cn>()), "post", 22);
        });
    }

    // What a held walk promises: the element being written erased by its
    // own getter, the error's text in the value's place
    template<class Cn>
    void erases_itself(const char* name) {
        for (bool json : {false, true}) {
            const outcome o = log_bag<Cn>(json, &erase_id<Cn, 1>, 0);
            EXPECT_EQ(o.fired, 1) << name << ' ' << form(json);
            EXPECT_EQ(o.seen_dead, 0) << name << ' ' << form(json) << ": " << o.out;
            EXPECT_TRUE(says_changed(o, json)) << name << ' ' << form(json) << ": " << o.out;
        }
    }

    // Another entry, not yet written, erased: passed over, nothing said
    template<class Cn>
    void erases_another(const char* name) {
        for (bool json : {false, true}) {
            const outcome o = log_bag<Cn>(json, &erase_id<Cn, 2>, 1);
            EXPECT_EQ(o.fired, 1) << name << ' ' << form(json);
            EXPECT_EQ(o.seen_dead, 0) << name << ' ' << form(json) << ": " << o.out;
            EXPECT_FALSE(o.threw) << name;
            EXPECT_TRUE(whole_line(o.out, json)) << name << ' ' << form(json) << ": " << o.out;
            EXPECT_EQ(o.out.find(ErrorText), std::string::npos) << name << ' ' << form(json) << ": " << o.out;
            EXPECT_EQ(o.body.find("102"), std::string::npos) << name << ' ' << form(json) << ": " << o.out;
            EXPECT_NE(o.body.find("101"), std::string::npos) << name << ' ' << form(json) << ": " << o.out;
            EXPECT_NE(o.body.find("103"), std::string::npos) << name << ' ' << form(json) << ": " << o.out;
        }
    }

    // The container grown by an element's getter: the added elements not
    // given, the rest written, nothing said
    template<class Cn>
    void grown(const char* name) {
        for (bool json : {false, true}) {
            const outcome o = log_bag<Cn>(json, &grow<Cn>, 1);
            EXPECT_EQ(o.fired, 1) << name << ' ' << form(json);
            EXPECT_EQ(o.seen_dead, 0) << name << ' ' << form(json) << ": " << o.out;
            EXPECT_FALSE(o.threw) << name;
            EXPECT_TRUE(whole_line(o.out, json)) << name << ' ' << form(json) << ": " << o.out.substr(0, 300);
            EXPECT_EQ(o.out.find(ErrorText), std::string::npos) << name << ' ' << form(json) << ": " << o.out.substr(0, 300);
            EXPECT_EQ(o.body.find("2000"), std::string::npos) << name << ' ' << form(json) << ": " << o.out.substr(0, 300);
            EXPECT_NE(o.body.find("103"), std::string::npos) << name << ' ' << form(json) << ": " << o.out.substr(0, 300);
        }
    }
}

using namespace slog_held;

// The library's list: held by its nodes
TEST(SlogHeldWalks, ListElementErasesItself) {
    erases_itself<list<el>>("list");
}

TEST(SlogHeldWalks, ListElementErasesAnother) {
    erases_another<list<el>>("list");
}

TEST(SlogHeldWalks, ListGrown) {
    grown<list<el>>("list");
}

// The library's sorted map: its entries held by their nodes
TEST(SlogHeldWalks, SortedMapValueErasesItsEntry) {
    erases_itself<sorted_map<string, el>>("sorted map");
}

TEST(SlogHeldWalks, SortedMapValueErasesAnother) {
    erases_another<sorted_map<string, el>>("sorted map");
}

TEST(SlogHeldWalks, SortedMapGrown) {
    grown<sorted_map<string, el>>("sorted map");
}

// The library's hashed map: an erase or an insert no longer ends the value
// (an insert may rehash it: the entries are held, not iterated)
TEST(SlogHeldWalks, HashedMapValueErasesItsEntry) {
    erases_itself<map<string, el>>("map");
}

TEST(SlogHeldWalks, HashedMapValueErasesAnother) {
    erases_another<map<string, el>>("map");
}

TEST(SlogHeldWalks, HashedMapGrown) {
    grown<map<string, el>>("map");
}

// An immutable map, of which core holds the version whole (DESIGN 1511,
// 1544): an element's getter that puts another map in the field holding it,
// a collection forced, has the walk write the version it began with, nothing
// destroyed read, nothing said
namespace slog_held {
    using imap = immutable::map<string, el>;

    void replace_imap() {
        static_cast<bag<imap>*>(st.parent)->items = imap();
        collector::force_collect(true);
    }
}

TEST(SlogHeldWalks, AnImmutableMapReplacedByAValuesGetter) {
    for (bool json : {false, true}) {
        const outcome o = run(json, [&](slog::logger& lg) {
            bag<imap> b;
            b.tag = 1;
            for (int32_t k = 0; k < 4; ++k) {
                b.items = b.items.set(string("k" + std::to_string(k)), el(k, k + 100));
            }
            st = state_t{&b, &replace_imap, true, 1, 1};
            lg.info("m", "pre", 11, "b", slog::value(b, view<imap>()), "post", 22);
        });
        EXPECT_EQ(o.fired, 1) << form(json);
        EXPECT_EQ(o.seen_dead, 0) << form(json) << ": " << o.out;
        EXPECT_FALSE(o.threw);
        EXPECT_TRUE(whole_line(o.out, json)) << o.out;
        EXPECT_EQ(o.out.find(ErrorText), std::string::npos) << o.out;
        for (const char* t : {"100", "101", "102", "103"}) {
            EXPECT_NE(o.out.find(t), std::string::npos) << form(json) << ' ' << t << ": " << o.out;
        }
    }
}

// A key's own text (to_text, the program's code) erasing its entry, or
// another one, or growing the map, before any entry is written: an erased
// entry passed over, an added one not given, nothing said
TEST(SlogHeldWalks, AKeysTextErasesItsEntry) {
    using Cn = sorted_map<pkey, el>;
    for (bool json : {false, true}) {
        const outcome o = log_bag<Cn>(json, &erase_id<Cn, 1>, 0);
        EXPECT_EQ(o.fired, 1) << form(json);
        EXPECT_EQ(o.seen_dead, 0) << form(json) << ": " << o.out;
        EXPECT_FALSE(o.threw);
        EXPECT_TRUE(whole_line(o.out, json)) << o.out;
        EXPECT_EQ(o.out.find(ErrorText), std::string::npos) << o.out;
        EXPECT_EQ(o.body.find("101"), std::string::npos) << form(json) << ": " << o.out;
        EXPECT_NE(o.body.find("103"), std::string::npos) << form(json) << ": " << o.out;
    }
}

TEST(SlogHeldWalks, AKeysTextErasesAnother) {
    using Cn = sorted_map<pkey, el>;
    for (bool json : {false, true}) {
        const outcome o = log_bag<Cn>(json, &erase_id<Cn, 2>, 0);
        EXPECT_EQ(o.fired, 1) << form(json);
        EXPECT_EQ(o.seen_dead, 0) << form(json) << ": " << o.out;
        EXPECT_FALSE(o.threw);
        EXPECT_TRUE(whole_line(o.out, json)) << o.out;
        EXPECT_EQ(o.out.find(ErrorText), std::string::npos) << o.out;
        EXPECT_EQ(o.body.find("102"), std::string::npos) << form(json) << ": " << o.out;
        EXPECT_NE(o.body.find("103"), std::string::npos) << form(json) << ": " << o.out;
    }
}

TEST(SlogHeldWalks, AKeysTextGrowsTheMap) {
    using Cn = sorted_map<pkey, el>;
    for (bool json : {false, true}) {
        const outcome o = log_bag<Cn>(json, &grow<Cn>, 0);
        EXPECT_EQ(o.fired, 1) << form(json);
        EXPECT_EQ(o.seen_dead, 0) << form(json) << ": " << o.out.substr(0, 300);
        EXPECT_FALSE(o.threw);
        EXPECT_TRUE(whole_line(o.out, json)) << o.out.substr(0, 300);
        EXPECT_EQ(o.out.find(ErrorText), std::string::npos) << o.out.substr(0, 300);
        EXPECT_EQ(o.body.find("2000"), std::string::npos) << form(json) << ": " << o.out.substr(0, 300);
    }
}

// The program's own list and map (no node core can hold: read by calls, as
// on the base): another element erased and the container grown are
// written whole with nothing destroyed read; the element being written
// erased by its own code is the stated limit (core's iteration of the
// program's container steps on from it), not run here
TEST(SlogHeldWalks, AProgramsListAndMapAsBefore) {
    for (bool json : {false, true}) {
        for (const outcome& o : {log_bag<plist>(json, &erase_id<plist, 2>, 1), log_bag<plist>(json, &grow<plist>, 1), log_bag<pmap>(json, &erase_id<pmap, 2>, 1),
                                 log_bag<pmap>(json, &grow<pmap>, 1)}) {
            EXPECT_EQ(o.fired, 1) << form(json);
            EXPECT_EQ(o.seen_dead, 0) << form(json) << ": " << o.out.substr(0, 300);
            EXPECT_FALSE(o.threw);
            EXPECT_TRUE(whole_line(o.out, json)) << o.out.substr(0, 300);
        }
    }
}

// Values nothing changes: a held walk writes what the base wrote (the
// lines of the base, taken on 4445ffdc4)
TEST(SlogHeldWalks, UnchangedValuesAsTheBaseWrote) {
    const auto line = [](bool json, auto tag) {
        using Cn = typename decltype(tag)::type;
        return run(json, [](slog::logger& lg) {
            bag<Cn> b;
            b.tag = 1;
            fill(b.items);
            lg.info("m", "b", slog::value(b, view<Cn>()));
        });
    };
    struct L {
        using type = list<el>;
    };
    struct S {
        using type = sorted_map<string, el>;
    };
    struct H {
        using type = map<string, el>;
    };
    struct K {
        using type = sorted_map<pkey, el>;
    };
    const std::string items = "[{id:0 tail:100} {id:1 tail:101} {id:2 tail:102} {id:3 tail:103}]";
    const std::string entries = "map[k0:{id:0 tail:100} k1:{id:1 tail:101} k2:{id:2 tail:102} k3:{id:3 tail:103}]";
    EXPECT_NE(line(false, L{}).out.find("b.tag=1 b.items=\"" + items + "\"\n"), std::string::npos) << line(false, L{}).out;
    EXPECT_NE(line(false, S{}).out.find("b.tag=1 b.items=\"" + entries + "\"\n"), std::string::npos) << line(false, S{}).out;
    EXPECT_NE(line(false, H{}).out.find("b.tag=1 b.items=\"" + entries + "\"\n"), std::string::npos) << line(false, H{}).out;
    EXPECT_NE(line(false, K{}).out.find("b.tag=1 b.items=\"" + entries + "\"\n"), std::string::npos) << line(false, K{}).out;
    const std::string jitems = "[{\"id\":0,\"tail\":100},{\"id\":1,\"tail\":101},{\"id\":2,\"tail\":102},{\"id\":3,\"tail\":103}]";
    const std::string jentries = "{\"k0\":{\"id\":0,\"tail\":100},\"k1\":{\"id\":1,\"tail\":101},\"k2\":{\"id\":2,\"tail\":102},\"k3\":{\"id\":3,\"tail\":103}}";
    EXPECT_NE(line(true, L{}).out.find("\"b\":{\"tag\":1,\"items\":" + jitems + "}}\n"), std::string::npos) << line(true, L{}).out;
    EXPECT_NE(line(true, S{}).out.find("\"b\":{\"tag\":1,\"items\":" + jentries + "}}\n"), std::string::npos) << line(true, S{}).out;
    EXPECT_NE(line(true, H{}).out.find("\"b\":{\"tag\":1,\"items\":" + jentries + "}}\n"), std::string::npos) << line(true, H{}).out;
    EXPECT_NE(line(true, K{}).out.find("\"b\":{\"tag\":1,\"items\":" + jentries + "}}\n"), std::string::npos) << line(true, K{}).out;
}

// An omit_empty enum whose own operator== grows the vector holding its
// record at its second call: core's emptiness test of an enum reads its
// underlying value (omit_empty's page, DESIGN 1650 #64) and never calls it,
// so the JSON writer writes the value whole, the enum left out where its
// value is 0, nothing grown and nothing destroyed read. Package 1544 wrote
// this test when core compared an enum with T{} by ==, which found this
// operator: the walk took the test for core's own and read the record's
// next member from the freed block; slog marks an enum's test plain now
// (empty_plain), which holds only while core calls no operator of the
// program there, and the count of calls guards that
namespace slog_held_enum {
    enum class ekind : int32_t { none = 0, some = 1 };
    inline int eq_calls = 0;
    bool operator==(ekind a, ekind b) {
        if (++eq_calls == 2) {
            act_now(st.fire_id, st.fire_field);
        }
        return int32_t(a) == int32_t(b);
    }

    struct erow {
        int32_t id = 0;
        ekind k = ekind::some;
        ptext t;
        erow() = default;
        erow(int32_t i, int32_t) : id(i), t(i + 1000) {}
        void describe(field_list& f) {
            f.add("id", id);
            f.add("k", k).omit_empty();
            f.add("t", t);
        }
    };
}

TEST(SlogHeldWalks, AnEnumsOwnEqualityIsNeverCalledByOmitEmpty) {
    using namespace slog_held_enum;
    using C = vector<erow>;
    const outcome o = run(true, [](slog::logger& lg) {
        bag<C> b;
        b.tag = 1;
        for (int32_t k = 0; k < 4; ++k) {
            b.items.push_back(erow(k, 0));
        }
        b.items[2].k = ekind::none;   // left out: its underlying value is 0
        eq_calls = 0;
        st = state_t{&b, &grow_items<C>, true, 77, 9};
        auto v = mapper_view<bag<C>>({
            {"tag",
             [](const bag<C>& x) {
                 st.parent = const_cast<bag<C>*>(&x);
                 return x.tag;
             }},
            {"items", &bag<C>::items},
        });
        lg.info("m", "pre", 11, "b", slog::value(b, v), "post", 22);
    });
    EXPECT_EQ(eq_calls, 0) << "the program's operator== asked";
    EXPECT_EQ(o.fired, 0);
    EXPECT_EQ(o.seen_dead, 0) << o.out.substr(0, 300);
    EXPECT_FALSE(o.threw);
    EXPECT_TRUE(whole_line(o.out, true)) << o.out;
    EXPECT_EQ(o.out.find(ErrorText), std::string::npos) << o.out;
    size_t written = 0;
    for (size_t at = o.out.find("\"k\":1"); at != std::string::npos; at = o.out.find("\"k\":1", at + 1)) {
        ++written;
    }
    EXPECT_EQ(written, 3u) << o.out;
    EXPECT_NE(o.out.find("{\"id\":2,\"t\""), std::string::npos) << o.out;
    EXPECT_NE(o.out.find("\"post\":22"), std::string::npos) << o.out;
}

// A program's map that core's held key order refuses (no find, its values
// cannot be copied: EntryOrder::sorted throws logic_error for it, DESIGN
// 1550), on every path of slog that writes a map: the text and JSON
// handlers (a map of plain records, core's sorted_plain; a map whose values
// have JSON of their own, slog's walk in the map's own order), a handler's
// reads of the value (text(), json(), as_group()), a clone of the record
// and a logger's with(): nothing thrown out of a call
namespace slog_held_refused {
    struct rec {
        int v = 0;
        rec() = default;
        explicit rec(int x) : v(x) {}
        rec(const rec&) = delete;
        rec& operator=(const rec&) = delete;
        rec(rec&& o) noexcept : v(o.v) {}
        rec& operator=(rec&& o) noexcept {
            v = o.v;
            return *this;
        }
        void describe(field_list& f) {
            f.add("v", v);
        }
    };

    struct jval {
        int v = 0;
        jval() = default;
        explicit jval(int x) : v(x) {}
        jval(const jval&) = delete;
        jval& operator=(const jval&) = delete;
        jval(jval&& o) noexcept : v(o.v) {}
        jval& operator=(jval&& o) noexcept {
            v = o.v;
            return *this;
        }
        encoding::json to_json() const {
            return encoding::json(v);
        }
        static optional<jval> from_json(const encoding::json&) {
            return jval{};
        }
    };

    template<class V, bool Hashed>
    struct nofind_map {
        using key_type = int64_t;
        using mapped_type = V;
        using value_type = std::pair<const int64_t, V>;
        using iterator = typename std::map<int64_t, V>::iterator;
        using const_iterator = typename std::map<int64_t, V>::const_iterator;
        std::map<int64_t, V> m;
        iterator begin() {
            return m.begin();
        }
        iterator end() {
            return m.end();
        }
        const_iterator begin() const {
            return m.begin();
        }
        const_iterator end() const {
            return m.end();
        }
        size_t size() const {
            return m.size();
        }
        V& operator[](int64_t k) {
            return m[k];
        }
    };

    template<class V>
    struct nofind_hashed : nofind_map<V, true> {
        using hasher = std::hash<int64_t>;   // lint-std-hash: ok the type is named, nothing is hashed
    };

    template<class M>
    struct holder {
        M m;
        void describe(field_list& f) {
            f.add("m", m);
        }
    };

    template<class M>
    holder<M> four() {
        holder<M> h;
        for (int k : {3, 25, 100, 7}) {
            h.m[k] = typename M::mapped_type(k);
        }
        return h;
    }

    // A handler of the program that reads every value's text and JSON and
    // a group's attributes, and keeps a clone of each record
    struct reader {
        using families = sgcl::families<slog::family::handler>;
        size_t* n;
        void handle(const slog::record& r) const {
            const slog::record c = r.clone();
            for (slog::attr a : r) {
                read(a);
            }
            for (slog::attr a : c) {
                read(a);
            }
        }
        void read(const slog::attr& a) const {
            slog::value v = a.value();
            *n += v.text().size() + v.json().size();
            if (v.type() == slog::value::kind::group) {
                for (slog::attr x : v.as_group()) {
                    read(x);
                }
            }
        }
    };

    template<class M>
    void every_path(const char* name) {
        holder<M> h = four<M>();
        for (bool json : {false, true}) {
            io::buffer out;
            slog::logger lg(slog::options{.out = out, .level = slog::level(-100), .json = json, .utc = true});
            EXPECT_NO_THROW(lg.info("m", "h", h)) << name << ' ' << form(json);
            EXPECT_NO_THROW(lg.with("h", h).info("m")) << name << ' ' << form(json);
            const std::string text = slog_test::text_of(out);
            EXPECT_NE(text.find("100", text.find("msg")), std::string::npos) << name << ": " << text;
        }
        size_t n = 0;
        slog::logger lg(slog::options{.handler = slog::handler(reader{&n})});
        EXPECT_NO_THROW(lg.info("m", "h", h)) << name;
        slog::options hooked{.handler = slog::handler(reader{&n})};
        hooked.replace_attr = [](const slog::attr_path&, const slog::attr&) { return decision<slog::attr>::allow(); };
        slog::logger hl(hooked);
        EXPECT_NO_THROW(hl.info("m", "h", h)) << name;
        EXPECT_GT(n, 0u) << name;
    }
}

TEST(SlogHeldWalks, AMapCoreRefusesThrowsNothing) {
    using namespace slog_held_refused;
    every_path<nofind_map<rec, false>>("plain records");
    every_path<nofind_hashed<rec>>("plain records, hashed");
    every_path<nofind_map<jval, false>>("values with JSON");
    every_path<nofind_hashed<jval>>("values with JSON, hashed");
}

// Memory per unit (RULES 7; DESIGN 1544): a log call writing a library list
// and a library map of n elements whose getters run the program's code,
// through the text handler and the JSON handler. What a held walk keeps an
// element, all of it working memory of the call:
//  - a list (held_elements): its place, 8 bytes of a ::operator new block
//    reserved to the count once, and its node's word, 8 bytes, past the
//    sixteenth in one managed vector reserved to the count once;
//  - a map (held_entries): its entry (key's and value's places, its text's
//    offset and length: 32 bytes) in a block reserved to the count, its word
//    (8 bytes, managed past sixteen), its place in the order of the keys'
//    texts (4 bytes, reserved to the count) and its key's text ("k" and up
//    to four digits here: 5 bytes) in a block that doubles.
// Slack, stated: a ::operator new block a quarter above its request for
// its size class (Rounding, as tests/slog/redact.cpp's bound), a managed
// block up to twice its request (size classes 1.33 to 2 apart, RULES 3.6 f),
// the doubling keys' block 4 times their bytes allocated (every block of
// the doubling: at most twice the last, the last at most twice the bytes)
// and 3 times at its peak (the old block beside the new one). The line is
// slog's buffer, grown by malloc and realloc, which only the address
// sanitizer's hooks count (tests/common/memory_meter.h); a thread keeps it
// between records up to 64 KiB (sgcl/slog/detail/render.h: Lines::Keep) and
// lets go of a larger one after its record, so a record of more grows it
// again at every call. n is 256 so that the record at 4n stays under the
// keep (checked before the measure): the unmeasured first call grows the
// line, no measured call does, and the walk alone is measured in every
// build. At n = 1024 the record at 4n (4096 elements) passed 64 KiB, and
// under the sanitizer the line's growth at 4n alone (none at n) made the
// peak x7.65 (map) and x15.92 (list) for the walk's x4 (DESIGN 1667).
// Managed bytes are counted in Debug builds only
namespace slog_held {
    constexpr double PlaceBytes = sizeof(void*);
    constexpr double WordBytes = sizeof(tracked_ptr<const void>);
    constexpr double EntryBytes = 4 * sizeof(size_t);   // key, value, text, text_n
    constexpr double OrderBytes = sizeof(uint32_t);
    constexpr double KeyBytes = 5;
    constexpr double Rounding = 1.25;
    constexpr double ManagedClass = 2;

    constexpr double ListPeak = PlaceBytes * Rounding + WordBytes * ManagedClass;   // 26
    constexpr double MapPeak = (EntryBytes + OrderBytes) * Rounding + WordBytes * ManagedClass + KeyBytes * 3;   // 76
    constexpr double MapAllocated = (EntryBytes + OrderBytes) * Rounding + WordBytes * ManagedClass + KeyBytes * 4;   // 81

    template<class Cn>
    void expect_held_walk_linear(const char* name) {
        if (!memory_meter::managed_counted) {
            GTEST_SKIP() << "managed allocations are counted in Debug builds only (sgcl/core/detail/memory_counters.h)";
        }
        constexpr bool seq = is_seq<Cn>;
        const auto v = view<Cn>();
        for (bool json : {false, true}) {
            slog::logger lg(slog::options{.out = io::discard, .json = json});
            auto gen = [](size_t n) {
                bag<Cn> b;
                b.tag = 1;
                for (size_t k = 0; k < n; ++k) {
                    if constexpr (seq) {
                        b.items.push_back(el(int32_t(k), int32_t(k + 100)));
                    } else {
                        b.items[string("k" + std::to_string(k))] = el(int32_t(k), int32_t(k + 100));
                    }
                }
                return b;
            };
            constexpr size_t N = 256;
            {
                io::buffer out;
                slog::logger whole(slog::options{.out = out, .json = json});
                const bag<Cn> b = gen(4 * N);
                whole.info("m", "b", slog::value(b, v));
                const size_t record = slog_test::text_of(out).size();
                std::printf("held walk %s %s: the record at 4n is %zu bytes\n", name, form(json), record);
                ASSERT_LT(record, slog::detail::Lines::Keep) << name << ' ' << form(json) << ": the line would be grown at every measured call";
            }
            const double peak = seq ? ListPeak : MapPeak;
            const double allocated = seq ? ListPeak : MapAllocated;
            const memory_linearity::Result r = memory_linearity::measure(gen, [&](const bag<Cn>& b) {
                lg.info("m", "b", slog::value(b, v));
                return true;
            }, memory_linearity::Options{.n = N, .peak_per_unit = peak, .allocated_per_unit = allocated});
            ASSERT_FALSE(r.skipped) << r.reason;
            std::printf("held walk %s %s: %.1f B peak, %.1f B allocated an element (bounds %.1f, %.1f)\n", name, form(json), r.peak_per_unit,
                        r.allocated_per_unit, peak, allocated);
            EXPECT_TRUE(r.ok) << name << ' ' << form(json) << ": " << r.describe();
        }
    }
}

TEST(SlogHeldWalks, MemoryPerElementOfAList) {
    expect_held_walk_linear<list<el>>("list");
}

TEST(SlogHeldWalks, MemoryPerElementOfAMap) {
    expect_held_walk_linear<map<string, el>>("map");
}

// A map of the library whose key has a JSON form of its own beside its text
// (core's kind custom_json, which has no text operation in its table: core's
// point 3 of DESIGN 1544) stays in core's own iteration, as on the base: a
// value erasing its own entry ends the process there (SIGSEGV, the review of
// package 1544, D1). Disabled until core gives such a key a text operation;
// the walk then holds such a map as every node map of the library, and this
// test holds it to what a held walk promises
namespace slog_held {
    using jmap = sorted_map<jkey, el>;

    void erase_j11() {
        static_cast<bag<jmap>*>(st.parent)->items.erase(jkey{11});
    }
}

TEST(SlogHeldWalks, DISABLED_AMapOfAKeyWithJsonValueErasesItsEntry) {
    for (bool json : {false, true}) {
        const outcome o = run(json, [&](slog::logger& lg) {
            bag<jmap> b;
            b.tag = 1;
            for (int32_t k = 10; k < 14; ++k) {
                b.items[jkey{k}] = el(k - 10, k + 90);
            }
            st = state_t{&b, &erase_j11, true, 1, 0};
            lg.info("m", "pre", 11, "b", slog::value(b, view<jmap>()), "post", 22);
        });
        EXPECT_EQ(o.fired, 1) << form(json);
        EXPECT_EQ(o.seen_dead, 0) << form(json) << ": " << o.out;
        EXPECT_TRUE(says_changed(o, json)) << form(json) << ": " << o.out;
    }
}

// The held walks a hundred levels deep on a thread of 128 KB (a build with
// assertions 512 KB, as SlogKeptPlaces gives it; RULES 5, 7; the
// review of package 1544, O3): a list, a sorted map and a hashed map of their
// own node type (a type that holds itself is not plain: every level is a
// held walk), text and JSON, the lines as on the main thread
namespace slog_held {
    struct lnode {
        int32_t id = 0;
        list<lnode> kids;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("kids", kids);
        }
    };
    struct snode {
        int32_t id = 0;
        sorted_map<string, snode> kids;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("kids", kids);
        }
    };
    struct hnode {
        int32_t id = 0;
        map<string, hnode> kids;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("kids", kids);
        }
    };

    template<class N>
    void deepen(N& root) {
        N* at = &root;
        for (int32_t i = 0; i < 100; ++i) {
            if constexpr (requires { at->kids.push_back(N{}); }) {
                at->kids.push_back(N{i + 1, {}});
                at = &at->kids.front();
            } else {
                at->kids[string("k")] = N{i + 1, {}};
                at = &at->kids[string("k")];
            }
        }
    }

    // A line's text with its time taken out (the part after "msg=" or "\"msg\"")
    std::string untimed(const std::string& line) {
        const size_t at = line.find("msg");
        return at == std::string::npos ? line : line.substr(at);
    }
}

#if defined(NDEBUG)
constexpr size_t HeldDeepStack = 128 * 1024;
#else
constexpr size_t HeldDeepStack = 4 * 128 * 1024;   // a build with assertions keeps every local in a slot of its own
#endif

TEST(SlogHeldWalks, DeepHeldValuesOnASmallStack) {
    lnode l;
    snode s;
    hnode h;
    deepen(l);
    deepen(s);
    deepen(h);
    auto lines = [&] {
        std::string r;
        for (bool json : {false, true}) {
            io::buffer out;
            slog::logger lg(slog::options{.out = out, .json = json, .utc = true});
            lg.info("m", "l", l);
            lg.info("m", "s", s);
            lg.info("m", "h", h);
            const std::string text = slog_test::text_of(out);
            size_t from = 0;
            for (size_t nl = text.find('\n'); nl != std::string::npos; nl = text.find('\n', from)) {
                r += untimed(text.substr(from, nl + 1 - from));
                from = nl + 1;
            }
        }
        return r;
    };
    const std::string main_thread = lines();
    std::string small;
    small_stack::on_stack([&] { small = lines(); }, HeldDeepStack);
    EXPECT_EQ(small, main_thread);
    EXPECT_NE(main_thread.find("kids:[{id:2"), std::string::npos) << main_thread.substr(0, 300);
    EXPECT_NE(main_thread.find("kids:map[k:{id:2"), std::string::npos) << main_thread.substr(0, 300);
    EXPECT_NE(main_thread.find("h.kids=\"map[k:{id:1 kids:map[k:{id:2"), std::string::npos) << main_thread.substr(0, 300);
}
