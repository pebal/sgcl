//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// record_batch::of over a map and a list whose values run the program's code
// (package 1559, DESIGN 1511, 1514): a value's text type, written in the
// middle of the value, erases the entry or the element being written, erases
// others ahead of the walk and behind it, or grows the container, then
// collects twice. Every value carries a word its destructor overwrites and
// its second text checks it (dead): the walk reads nothing destroyed, passes
// over what was erased ahead of it, gives none of what was added, and throws
// std::logic_error where its open entry or element was erased. A map of the
// program's own type is found again by its keys (core's key order): erased
// and added entries likewise, its open entry the stated limit (a map of std
// holds plain values alone, which run none of the program's code).
// Each case is a test of its own, so that one that crashes on the old code
// is a result of its own.
#include <tests/office/common.h>
#include <sgcl/core/collector.h>
#include <sgcl/core/list.h>
#include <sgcl/core/map.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/sorted_set.h>

#include <cstdint>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

namespace office = sgcl::office;

namespace {
    constexpr uint64_t Live = 0x6c69766568656c64ull;
    constexpr uint64_t Dead = 0x6465616468656c64ull;

    // One case's state, plain data of the test's own: the text whose code
    // acts (its id), the act, the rows it acts on (a raw place)
    struct state_t {
        int64_t target = -1;
        bool fired = false;
        int dead = 0;
        void (*act)() = nullptr;
        void* rows = nullptr;
    };
    state_t st;

    struct watched {
        uint64_t magic = Live;

        watched() = default;
        watched(const watched&) = default;
        watched& operator=(const watched&) = default;
        ~watched() {
            *reinterpret_cast<volatile uint64_t*>(&magic) = Dead;
        }
    };

    void seen(const watched& w) {
        if (*reinterpret_cast<const volatile uint64_t*>(&w.magic) != Live) {
            ++st.dead;
        }
    }

    void fire(int64_t id) {
        if (st.fired || id != st.target || !st.act) {
            return;
        }
        st.fired = true;
        st.act();
        sgcl::collector::force_collect(true);
        sgcl::collector::force_collect(true);
    }

    // A text type: its to_text, the program's code, checks it is alive and
    // acts; nothing of it is read after its code ran
    struct htext : watched {
        int64_t id = 0;

        sgcl::string to_text() const {
            seen(*this);
            sgcl::string text(std::to_string(id));
            fire(id);
            return text;
        }

        static sgcl::optional<htext> from_text(const sgcl::string& s) {
            htext t;
            t.id = std::stoll(std::string(s.as_string_view()));
            return t;
        }
    };

    // A value: its first text acts, its second is read after it (a value
    // destroyed meanwhile is seen dead there)
    struct hv : watched {
        int64_t id = 0;
        htext a;
        htext b;
        int64_t tail = 0;

        void describe(sgcl::field_list& f) {
            f.add("id", id);
            f.add("a", a);
            f.add("b", b);
            f.add("tail", tail);
        }

        friend bool operator<(const hv& x, const hv& y) noexcept {
            return x.id < y.id;
        }
    };

    hv make_hv(int64_t id) {
        hv v;
        v.id = id;
        v.a.id = id + 1;
        v.b.id = id + 2;
        v.tail = id + 7;
        return v;
    }

    std::string key_of(int k) {
        char key[8];
        std::snprintf(key, sizeof(key), "k%02d", k);
        return key;
    }

    // A map of the program's own type (its iteration and find its code)
    struct own_map {
        using key_type = sgcl::string;
        using mapped_type = hv;
        sgcl::sorted_map<sgcl::string, hv> m;

        auto begin() const {
            return m.begin();
        }
        auto end() const {
            return m.end();
        }
        size_t size() const {
            return m.size();
        }
        auto find(const sgcl::string& k) const {
            return m.find(k);
        }
        void insert_or_assign(sgcl::string&& k, hv&& v) {
            m.insert_or_assign(std::move(k), std::move(v));
        }
        void erase(const sgcl::string& k) {
            m.erase(k);
        }
    };

    template<class M>
    struct mrow {
        int64_t id = 0;
        M m;
        int64_t tail = 0;

        void describe(sgcl::field_list& f) {
            f.add("id", id);
            f.add("m", m);
            f.add("tail", tail);
        }
    };

    template<class M>
    typename M::key_type map_key(int k) {
        return typename M::key_type(key_of(k));
    }

    // Row r's values: id 1000 (r + 1) + 10 k under key k00 .. k07
    template<class M>
    sgcl::vector<mrow<M>> mrows() {
        sgcl::vector<mrow<M>> rows;
        for (int r = 0; r < 2; ++r) {
            mrow<M> row;
            row.id = r;
            for (int k = 0; k < 8; ++k) {
                row.m.insert_or_assign(map_key<M>(k), make_hv(1000 * (r + 1) + 10 * k));
            }
            row.tail = r + 7;
            rows.push_back(row);
        }
        return rows;
    }

    template<class M>
    M& target_map() {
        return (*static_cast<sgcl::vector<mrow<M>>*>(st.rows))[1].m;
    }

    // The acts on row 1's map, from the text a of k03's value (id 2031)
    template<class M>
    void erase_open() {
        target_map<M>().erase(map_key<M>(3));
    }

    template<class M>
    void erase_around() {
        target_map<M>().erase(map_key<M>(5));   // ahead of the walk
        target_map<M>().erase(map_key<M>(1));   // behind it
    }

    template<class M>
    void grow() {
        auto& m = target_map<M>();
        for (int i = 0; i < 4096; ++i) {
            char key[8];
            std::snprintf(key, sizeof(key), "z%04d", i);
            m.insert_or_assign(typename M::key_type(std::string(key)), make_hv(900000 + 10 * i));
        }
    }

    struct outcome {
        bool threw = false;
        bool ok = false;
        bool fired = false;
        int dead = 0;
        std::string what;
        std::vector<std::string> keys;   // row 1's map's keys, or its list's ids, in the order written
    };

    std::string text_of(const outcome& o) {
        std::string keys;
        for (const auto& k : o.keys) {
            keys += (keys.empty() ? "" : " ") + k;
        }
        return std::string("fired ") + (o.fired ? "1" : "0") + " threw " + (o.threw ? "1" : "0") + " ok " + (o.ok ? "1" : "0") + " dead " +
               std::to_string(o.dead) + " [" + keys + "]" + (o.what.empty() ? "" : " (" + o.what.substr(0, 160) + ")");
    }

    // The keys of a map's JSON object (k.. and z..) in the order written
    std::vector<std::string> keys_in(const std::string& json) {
        std::vector<std::string> keys;
        for (size_t at = json.find('"'); at != std::string::npos; at = json.find('"', at + 1)) {
            const size_t end = json.find('"', at + 1);
            if (end == std::string::npos) {
                break;
            }
            std::string word = json.substr(at + 1, end - at - 1);
            if (!word.empty() && (word[0] == 'k' || word[0] == 'z') && word.size() >= 3) {
                keys.push_back(word);
            }
            at = end;
        }
        return keys;
    }

    template<class Rows>
    outcome write(Rows& rows, void (*act)(), int64_t target, const char* column) {
        outcome o;
        st = state_t{};
        st.target = target;
        st.act = act;
        st.rows = &rows;
        try {
            auto b = office::record_batch::of(rows);
            o.ok = bool(b);
            if (!b) {
                o.what = std::string(b.error().message().as_string_view());
            } else {
                auto c = b->column(sgcl::string_view(column));
                if (c) {
                    auto j = c->to_json(1);
                    if (j) {
                        const std::string text(j->to_string().as_string_view());
                        if (j->is_array()) {
                            for (size_t i = 0; i < j->size(); ++i) {
                                o.keys.push_back(std::to_string((*j)[i]["id"].as_int(-1)));
                            }
                        } else {
                            o.keys = keys_in(text);
                        }
                    }
                }
            }
        } catch (const std::logic_error& e) {
            o.threw = true;
            o.what = e.what();
        }
        o.fired = st.fired;
        o.dead = st.dead;
        st = state_t{};
        return o;
    }

    template<class M>
    outcome write_map(void (*act)()) {
        auto rows = mrows<M>();
        return write(rows, act, 2031, "m");
    }

    const std::vector<std::string> all_keys = {"k00", "k01", "k02", "k03", "k04", "k05", "k06", "k07"};
    const std::vector<std::string> around_keys = {"k00", "k01", "k02", "k03", "k04", "k06", "k07"};

    // The open entry erased by its own value's code: the walk throws before
    // it reads the value again
    template<class M>
    void expect_open_erased_throws(const char* name) {
        const outcome o = write_map<M>(&erase_open<M>);
        std::printf("%s, its open entry erased: %s\n", name, text_of(o).c_str());
        EXPECT_TRUE(o.fired);
        EXPECT_EQ(o.dead, 0) << text_of(o);
        EXPECT_TRUE(o.threw) << text_of(o);
        EXPECT_NE(o.what.find("the program's code changed the value while it was walked"), std::string::npos) << o.what;
    }

    // An entry ahead erased: passed over; one behind: written before it
    template<class M>
    void expect_around_passed_over(const char* name) {
        const outcome o = write_map<M>(&erase_around<M>);
        std::printf("%s, an entry ahead and one behind erased: %s\n", name, text_of(o).c_str());
        EXPECT_TRUE(o.fired);
        EXPECT_EQ(o.dead, 0) << text_of(o);
        EXPECT_TRUE(o.ok) << text_of(o);
        EXPECT_EQ(o.keys, around_keys) << text_of(o);
    }

    // The map grown by 4096 entries: none of them given, every entry it
    // had written once
    template<class M>
    void expect_growth_not_given(const char* name) {
        const outcome o = write_map<M>(&grow<M>);
        std::printf("%s, grown by 4096 entries: %s\n", name, text_of(o).substr(0, 300).c_str());
        EXPECT_TRUE(o.fired);
        EXPECT_EQ(o.dead, 0) << text_of(o).substr(0, 300);
        EXPECT_TRUE(o.ok) << text_of(o).substr(0, 300);
        EXPECT_EQ(o.keys, all_keys) << text_of(o).substr(0, 300);
    }

    using lib_map = sgcl::map<sgcl::string, hv>;
    using lib_sorted = sgcl::sorted_map<sgcl::string, hv>;
}

// ---- a map of the library's (a node container: held) ----

TEST(OfficeArrowHeldWalks, AHashedMapsOpenEntryErased) {
    expect_open_erased_throws<lib_map>("map");
}

TEST(OfficeArrowHeldWalks, AHashedMapsEntriesAroundErased) {
    expect_around_passed_over<lib_map>("map");
}

TEST(OfficeArrowHeldWalks, AHashedMapGrown) {
    expect_growth_not_given<lib_map>("map");
}

TEST(OfficeArrowHeldWalks, ASortedMapsOpenEntryErased) {
    expect_open_erased_throws<lib_sorted>("sorted_map");
}

TEST(OfficeArrowHeldWalks, ASortedMapsEntriesAroundErased) {
    expect_around_passed_over<lib_sorted>("sorted_map");
}

TEST(OfficeArrowHeldWalks, ASortedMapGrown) {
    expect_growth_not_given<lib_sorted>("sorted_map");
}

// ---- a map of the program's own type: found again by its keys ----

TEST(OfficeArrowHeldWalks, AProgramsOwnMapsEntriesAroundErased) {
    expect_around_passed_over<own_map>("the program's own map");
}

TEST(OfficeArrowHeldWalks, AProgramsOwnMapGrown) {
    expect_growth_not_given<own_map>("the program's own map");
}

namespace {
    // ---- a list column ----

    template<class L>
    struct lrow {
        int64_t id = 0;
        L items;
        int64_t tail = 0;

        void describe(sgcl::field_list& f) {
            f.add("id", id);
            f.add("items", items);
            f.add("tail", tail);
        }
    };

    template<class L>
    void add_element(L& l, hv v) {
        if constexpr (requires { l.push_back(v); }) {
            l.push_back(std::move(v));
        } else {
            l.insert(std::move(v));
        }
    }

    // Row r's elements: id 1000 (r + 1) + 10 k, k 0 .. 7, in that order
    template<class L>
    sgcl::vector<lrow<L>> lrows() {
        sgcl::vector<lrow<L>> rows;
        for (int r = 0; r < 2; ++r) {
            lrow<L> row;
            row.id = r;
            for (int k = 0; k < 8; ++k) {
                add_element(row.items, make_hv(1000 * (r + 1) + 10 * k));
            }
            row.tail = r + 7;
            rows.push_back(row);
        }
        return rows;
    }

    template<class L>
    L& target_list() {
        return (*static_cast<sgcl::vector<lrow<L>>*>(st.rows))[1].items;
    }

    template<class L>
    void erase_id(int64_t id) {
        auto& l = target_list<L>();
        for (auto it = l.begin(); it != l.end(); ++it) {
            if (it->id == id) {
                l.erase(it);
                return;
            }
        }
    }

    template<class L>
    void erase_open_element() {
        erase_id<L>(2030);
    }

    template<class L>
    void erase_elements_around() {
        erase_id<L>(2050);   // ahead of the walk
        erase_id<L>(2010);   // behind it
    }

    template<class L>
    void grow_list() {
        auto& l = target_list<L>();
        for (int i = 0; i < 4096; ++i) {
            add_element(l, make_hv(900000 + 10 * i));
        }
    }

    template<class L>
    outcome write_list(void (*act)()) {
        auto rows = lrows<L>();
        return write(rows, act, 2031, "items");
    }

    const std::vector<std::string> all_ids = {"2000", "2010", "2020", "2030", "2040", "2050", "2060", "2070"};
    const std::vector<std::string> around_ids = {"2000", "2010", "2020", "2030", "2040", "2060", "2070"};

    template<class L>
    void expect_open_element_erased_throws(const char* name) {
        const outcome o = write_list<L>(&erase_open_element<L>);
        std::printf("%s, its open element erased: %s\n", name, text_of(o).c_str());
        EXPECT_TRUE(o.fired);
        EXPECT_EQ(o.dead, 0) << text_of(o);
        EXPECT_TRUE(o.threw) << text_of(o);
        EXPECT_NE(o.what.find("the program's code changed the value while it was walked"), std::string::npos) << o.what;
    }

    template<class L>
    void expect_elements_around_passed_over(const char* name) {
        const outcome o = write_list<L>(&erase_elements_around<L>);
        std::printf("%s, an element ahead and one behind erased: %s\n", name, text_of(o).c_str());
        EXPECT_TRUE(o.fired);
        EXPECT_EQ(o.dead, 0) << text_of(o);
        EXPECT_TRUE(o.ok) << text_of(o);
        EXPECT_EQ(o.keys, around_ids) << text_of(o);
    }

    template<class L>
    void expect_list_growth_not_given(const char* name) {
        const outcome o = write_list<L>(&grow_list<L>);
        std::printf("%s, grown by 4096 elements: %s\n", name, text_of(o).substr(0, 300).c_str());
        EXPECT_TRUE(o.fired);
        EXPECT_EQ(o.dead, 0) << text_of(o).substr(0, 300);
        EXPECT_TRUE(o.ok) << text_of(o).substr(0, 300);
        EXPECT_EQ(o.keys, all_ids) << text_of(o).substr(0, 300);
    }

    using lib_list = sgcl::list<hv>;
    using lib_set = sgcl::sorted_set<hv>;
}

// ---- a list and a set of the library's (node containers: held) ----

TEST(OfficeArrowHeldWalks, AListsOpenElementErased) {
    expect_open_element_erased_throws<lib_list>("list");
}

TEST(OfficeArrowHeldWalks, AListsElementsAroundErased) {
    expect_elements_around_passed_over<lib_list>("list");
}

TEST(OfficeArrowHeldWalks, AListGrown) {
    expect_list_growth_not_given<lib_list>("list");
}

TEST(OfficeArrowHeldWalks, ASortedSetsOpenElementErased) {
    expect_open_element_erased_throws<lib_set>("sorted_set");
}

TEST(OfficeArrowHeldWalks, ASortedSetsElementsAroundErased) {
    expect_elements_around_passed_over<lib_set>("sorted_set");
}

TEST(OfficeArrowHeldWalks, ASortedSetGrown) {
    expect_list_growth_not_given<lib_set>("sorted_set");
}

// ---- nothing changed: the same columns as a map in key order already ----

TEST(OfficeArrowHeldWalks, UnchangedMapsAndListsWriteTheirEntriesInOrder) {
    {
        auto rows = mrows<lib_map>();
        const outcome o = write(rows, nullptr, -1, "m");
        EXPECT_TRUE(o.ok) << text_of(o);
        EXPECT_EQ(o.keys, all_keys) << text_of(o);
    }
    {
        auto rows = mrows<own_map>();
        const outcome o = write(rows, nullptr, -1, "m");
        EXPECT_TRUE(o.ok) << text_of(o);
        EXPECT_EQ(o.keys, all_keys) << text_of(o);
    }
    {
        auto rows = lrows<lib_list>();
        const outcome o = write(rows, nullptr, -1, "items");
        EXPECT_TRUE(o.ok) << text_of(o);
        EXPECT_EQ(o.keys, all_ids) << text_of(o);
    }
}

// ---- a node given another key: the review of round 0 (D1, D2) ----
//
// A value's code takes the other entries' nodes out of the map (extract),
// gives each a new key of the same length through the node handle and puts it
// back: each is the same node, linked again (held_in answers true), while the
// characters of its old key have no holder left. Two collections free them,
// and 100 000 new keys of the same length, added to the map, take their slots.
// The walk writes its entries in the order of the keys it gathered: an entry
// whose key is no longer the one gathered is passed over, as one erased and
// added again is, and none of the added is written. So the entries the walk
// wrote before the act (k00 .. k02) and the one being written (k03) stand, and
// no freed key's characters and no key the map no longer holds are written.

namespace rekey {
    struct state_t {
        int64_t target = -1;
        bool fired = false;
        void (*act)() = nullptr;
        void* rows = nullptr;
    };
    state_t st;

    void fire(int64_t id) {
        if (st.fired || id != st.target || !st.act) {
            return;
        }
        st.fired = true;
        st.act();
    }

    struct rtext {
        int64_t id = 0;

        sgcl::string to_text() const {
            sgcl::string text(std::to_string(id));
            fire(id);
            return text;
        }

        static sgcl::optional<rtext> from_text(const sgcl::string& s) {
            rtext t;
            t.id = std::stoll(std::string(s.as_string_view()));
            return t;
        }
    };

    struct rv {
        int64_t id = 0;
        rtext a;

        void describe(sgcl::field_list& f) {
            f.add("id", id);
            f.add("a", a);
        }
    };

    template<class M>
    struct rrow {
        int64_t id = 0;
        M m;

        void describe(sgcl::field_list& f) {
            f.add("id", id);
            f.add("m", m);
        }
    };

    // 48 characters: k03 then 45 times fill
    std::string long_key(int k, char fill) {
        char b[8];
        std::snprintf(b, sizeof(b), "k%02d", k);
        return std::string(b) + std::string(45, fill);
    }

    template<class M>
    void rekey_others() {
        auto& m = (*static_cast<sgcl::vector<rrow<M>>*>(st.rows))[0].m;
        for (int k = 0; k < 8; ++k) {
            if (k == 3) {
                continue;
            }
            auto nh = m.extract(sgcl::string(long_key(k, 'q')));
            if (nh.empty()) {
                continue;
            }
            nh.key() = sgcl::string(long_key(k, 'r'));
            m.insert(std::move(nh));
        }
        sgcl::collector::force_collect(true);
        sgcl::collector::force_collect(true);
        for (int i = 0; i < 100000; ++i) {
            char b[8];
            std::snprintf(b, sizeof(b), "z%05d", i);
            m.insert_or_assign(sgcl::string(std::string(b) + std::string(42, 'X')), rv{});
        }
    }

    template<class M>
    SGCL_NOINLINE void fill(sgcl::vector<rrow<M>>& rows) {
        rows.resize(1);
        for (int k = 0; k < 8; ++k) {
            rv v;
            v.id = 10 * k;
            v.a.id = 10 * k + 1;
            rows[0].m.insert_or_assign(sgcl::string(long_key(k, 'q')), v);
        }
    }

    // The keys written, in their order, or what the walk answered
    template<class M>
    std::vector<std::string> run(std::string& said) {
        sgcl::vector<rrow<M>> rows;
        fill(rows);
        sgcl::collector::clear_stack();   // fill's dead frame: no word of the old keys left there
        st = state_t{};
        st.target = 31;   // k03's text
        st.act = &rekey_others<M>;
        st.rows = &rows;
        std::vector<std::string> keys;
        try {
            auto b = office::record_batch::of(rows);
            if (!b) {
                said = "error: " + std::string(b.error().message().as_string_view());
            } else {
                auto j = b->column(sgcl::string_view("m"))->to_json(0);
                const std::string json(j->to_string().as_string_view());
                said = json.substr(0, 600);
                keys = keys_in(json);
            }
        } catch (const std::logic_error& e) {
            said = std::string("threw: ") + e.what();
        }
        said += st.fired ? " (fired)" : " (not fired)";
        st = state_t{};
        return keys;
    }

    const std::vector<std::string> written_keys = {long_key(0, 'q'), long_key(1, 'q'), long_key(2, 'q'), long_key(3, 'q')};
}

TEST(OfficeArrowHeldWalks, AHashedMapsNodeGivenAnotherKey) {
    std::string said;
    const auto keys = rekey::run<sgcl::map<sgcl::string, rekey::rv>>(said);
    EXPECT_EQ(said.find("XXXX"), std::string::npos) << "a freed key's characters read: " << said;
    EXPECT_EQ(keys, rekey::written_keys) << said;
}

TEST(OfficeArrowHeldWalks, ASortedMapsNodeGivenAnotherKey) {
    std::string said;
    const auto keys = rekey::run<sgcl::sorted_map<sgcl::string, rekey::rv>>(said);
    EXPECT_EQ(said.find("XXXX"), std::string::npos) << "a freed key's characters read: " << said;
    EXPECT_EQ(keys, rekey::written_keys) << said;
}

// ---- maps keyed by an integer, a bool or a text type (the review's R1-D1 of fix round 1) ----
//
// A map's value column is shaped from one default value its table stages, no
// key made: before, the shape read one entry under the key text "k", which an
// integer's, a bool's or a text type's key refusing it does not take, and every
// such map was refused ("a map whose values cannot be made"). Each key is
// written as its text into the key column, in the order of the texts (worked
// out by hand below: "-5" < "10" < "200" < "3", "false" < "true"), and read
// back by rows_as through the key type's own reading.
namespace key_kinds {
    // A key of the program's text type that refuses the text "k": "t", then
    // an integer's decimal digits
    struct tkey {
        int64_t n = 0;

        sgcl::string to_text() const {
            return sgcl::string("t" + std::to_string(n));
        }

        static sgcl::optional<tkey> from_text(const sgcl::string& s) {
            const std::string t(s.as_string_view());
            if (t.size() < 2 || t[0] != 't') {
                return sgcl::nullopt;
            }
            const size_t first = t[1] == '-' ? 2 : 1;   // "t-35": a negative number
            if (first == t.size()) {
                return sgcl::nullopt;
            }
            for (size_t i = first; i < t.size(); ++i) {
                if (t[i] < '0' || t[i] > '9') {
                    return sgcl::nullopt;
                }
            }
            return tkey{std::stoll(t.substr(1))};
        }

        auto operator<=>(const tkey&) const = default;
    };

    // A record of one number: its column runs none of the program's code
    struct flat1 {
        int64_t x = 0;

        void describe(sgcl::field_list& f) {
            f.add("x", x);
        }

        bool operator==(const flat1&) const = default;
    };

    template<class M>
    struct krow {
        int64_t id = 0;
        M m;

        void describe(sgcl::field_list& f) {
            f.add("id", id);
            f.add("m", m);
        }
    };

    // The object keys of a map column's JSON, in their order, a record value's
    // field "x" left out
    std::vector<std::string> object_keys(const std::string& json) {
        std::vector<std::string> keys;
        for (size_t at = json.find('"'); at != std::string::npos; at = json.find('"', at + 1)) {
            const size_t end = json.find('"', at + 1);
            if (end == std::string::npos) {
                break;
            }
            if (end + 1 < json.size() && json[end + 1] == ':' && json.compare(at + 1, end - at - 1, "x") != 0) {
                keys.push_back(json.substr(at + 1, end - at - 1));
            }
            at = end;
        }
        return keys;
    }

    // Two rows, the second's map empty: written, its key texts in their
    // order, and read back equal
    template<class M>
    void written_and_read_back(const M& m, const std::vector<std::string>& order) {
        sgcl::vector<krow<M>> rows;
        rows.resize(2);
        rows[0].id = 1;
        rows[0].m = m;
        rows[1].id = 2;
        auto b = office::record_batch::of(rows);
        ASSERT_TRUE(b) << b.error().message();
        auto j = b->column(sgcl::string_view("m"))->to_json(0);
        ASSERT_TRUE(j) << j.error().message();
        EXPECT_EQ(object_keys(std::string(j->to_string().as_string_view())), order);
        size_t n = 0;
        for (auto& r : b->template rows_as<krow<M>>()) {
            ASSERT_TRUE(r) << r.error().message();
            ASSERT_LT(n, rows.size());
            EXPECT_EQ(r->id, rows[n].id);
            EXPECT_TRUE(r->m == rows[n].m) << "row " << n;
            EXPECT_EQ(r->m.size(), rows[n].m.size()) << "row " << n;
            ++n;
        }
        EXPECT_EQ(n, rows.size());
    }

    // A value: a number (its column runs none of the program's code: the
    // map walked by places) or a text type (its to_text the program's code:
    // the map walked with each node held, its keys' texts made and read again)
    template<class V>
    V value_of(int64_t n) {
        if constexpr (std::is_same_v<V, tkey>) {
            return tkey{n};
        } else if constexpr (std::is_same_v<V, flat1>) {
            return flat1{n};
        } else {
            return V(n);
        }
    }

    template<class M>
    M integers() {
        M m;
        for (int64_t k : {int64_t(3), int64_t(-5), int64_t(200), int64_t(10)}) {
            m.insert_or_assign(k, value_of<typename M::mapped_type>(7 * k));
        }
        return m;
    }

    template<class M>
    M bools() {
        M m;
        m.insert_or_assign(true, value_of<typename M::mapped_type>(1));
        m.insert_or_assign(false, value_of<typename M::mapped_type>(2));
        return m;
    }

    const std::vector<std::string> integer_order = {"-5", "10", "200", "3"};
    const std::vector<std::string> bool_order = {"false", "true"};
}

TEST(OfficeArrowHeldWalks, ASortedMapKeyedByAnIntegerWrittenAndReadBack) {
    using M = sgcl::sorted_map<int64_t, int64_t>;
    key_kinds::written_and_read_back(key_kinds::integers<M>(), key_kinds::integer_order);
}

TEST(OfficeArrowHeldWalks, AHashedMapKeyedByAnIntegerWrittenAndReadBack) {
    using M = sgcl::map<int64_t, int64_t>;
    key_kinds::written_and_read_back(key_kinds::integers<M>(), key_kinds::integer_order);
}

TEST(OfficeArrowHeldWalks, ASortedMapOfRecordsKeyedByAnIntegerWrittenAndReadBack) {
    using M = sgcl::sorted_map<int64_t, key_kinds::flat1>;
    key_kinds::written_and_read_back(key_kinds::integers<M>(), key_kinds::integer_order);
}

TEST(OfficeArrowHeldWalks, ASortedMapKeyedByABoolWrittenAndReadBack) {
    using M = sgcl::sorted_map<bool, int64_t>;
    key_kinds::written_and_read_back(key_kinds::bools<M>(), key_kinds::bool_order);
}

TEST(OfficeArrowHeldWalks, AHashedMapKeyedByABoolWrittenAndReadBack) {
    using M = sgcl::map<bool, int64_t>;
    key_kinds::written_and_read_back(key_kinds::bools<M>(), key_kinds::bool_order);
}

// The same maps whose values run the program's code (a text type): each
// node held, the integer's and the bool's key texts made at the gathering and
// read again before each entry is written
TEST(OfficeArrowHeldWalks, AnIntegerKeyedMapOfTextValuesWrittenAndReadBack) {
    key_kinds::written_and_read_back(key_kinds::integers<sgcl::sorted_map<int64_t, key_kinds::tkey>>(), key_kinds::integer_order);
    key_kinds::written_and_read_back(key_kinds::integers<sgcl::map<int64_t, key_kinds::tkey>>(), key_kinds::integer_order);
}

TEST(OfficeArrowHeldWalks, ABoolKeyedMapOfTextValuesWrittenAndReadBack) {
    key_kinds::written_and_read_back(key_kinds::bools<sgcl::sorted_map<bool, key_kinds::tkey>>(), key_kinds::bool_order);
    key_kinds::written_and_read_back(key_kinds::bools<sgcl::map<bool, key_kinds::tkey>>(), key_kinds::bool_order);
}

// A key of the program's text type whose from_text refuses "k": the shape no
// longer asks it for a probe key
TEST(OfficeArrowHeldWalks, ASortedMapKeyedByAProgramsTextWrittenAndReadBack) {
    using M = sgcl::sorted_map<key_kinds::tkey, int64_t>;
    M m;
    for (int64_t k : {int64_t(9), int64_t(10), int64_t(2)}) {
        m.insert_or_assign(key_kinds::tkey{k}, k);
    }
    key_kinds::written_and_read_back(m, {"t10", "t2", "t9"});
}

// An integer-keyed map whose values run the program's code is walked with each
// node held: k03's value takes the other seven nodes out, gives each the key
// k + 1000 through the node handle and puts it back, collects twice and adds
// 64 entries; the re-keyed entries are passed over as erased and added again,
// the added ones are not written (arrow's twin of the stencil's
// StencilHeldMaps.AnIntegerKeyedMapsNodeGivenAnotherKey)
namespace rekey_integer {
    using rekey::st;
    using rekey::rv;
    using rekey::rrow;

    template<class M>
    void rekey_others() {
        auto& m = (*static_cast<sgcl::vector<rrow<M>>*>(st.rows))[0].m;
        for (int64_t k = 0; k < 8; ++k) {
            if (k == 3) {
                continue;
            }
            auto nh = m.extract(k);
            if (nh.empty()) {
                continue;
            }
            nh.key() = k + 1000;
            m.insert(std::move(nh));
        }
        sgcl::collector::force_collect(true);
        sgcl::collector::force_collect(true);
        for (int64_t i = 0; i < 64; ++i) {
            m.insert_or_assign(5000 + i, rv{});
        }
    }

    template<class M>
    std::vector<std::string> run(std::string& said) {
        sgcl::vector<rrow<M>> rows;
        rows.resize(1);
        for (int64_t k = 0; k < 8; ++k) {
            rv v;
            v.id = 10 * k;
            v.a.id = 10 * k + 1;
            rows[0].m.insert_or_assign(k, v);
        }
        st = rekey::state_t{};
        st.target = 31;   // k03's text
        st.act = &rekey_others<M>;
        st.rows = &rows;
        std::vector<std::string> keys;
        try {
            auto b = office::record_batch::of(rows);
            if (!b) {
                said = "error: " + std::string(b.error().message().as_string_view());
            } else {
                auto j = b->column(sgcl::string_view("m"))->to_json(0);
                const std::string json(j->to_string().as_string_view());
                said = json.substr(0, 600);
                for (const auto& k : key_kinds::object_keys(json)) {
                    if (k != "id" && k != "a") {
                        keys.push_back(k);
                    }
                }
            }
        } catch (const std::logic_error& e) {
            said = std::string("threw: ") + e.what();
        }
        said += st.fired ? " (fired)" : " (not fired)";
        st = rekey::state_t{};
        return keys;
    }

    const std::vector<std::string> written = {"0", "1", "2", "3"};
}

TEST(OfficeArrowHeldWalks, AnIntegerKeyedSortedMapsNodeGivenAnotherKey) {
    std::string said;
    const auto keys = rekey_integer::run<sgcl::sorted_map<int64_t, rekey::rv>>(said);
    EXPECT_EQ(keys, rekey_integer::written) << said;
    EXPECT_NE(said.find("(fired)"), std::string::npos) << said;
}

TEST(OfficeArrowHeldWalks, AnIntegerKeyedHashedMapsNodeGivenAnotherKey) {
    std::string said;
    const auto keys = rekey_integer::run<sgcl::map<int64_t, rekey::rv>>(said);
    EXPECT_EQ(keys, rekey_integer::written) << said;
    EXPECT_NE(said.find("(fired)"), std::string::npos) << said;
}

namespace short_size {
    // A record of plain fields: its column runs none of the program's code
    struct flat {
        int64_t x = 0;
        int64_t y = 0;

        void describe(sgcl::field_list& f) {
            f.add("x", x);
            f.add("y", y);
        }
    };

    // A map of the program's own type whose size() says fewer entries than
    // its iteration gives (a mistake of the program's)
    struct short_map {
        using key_type = sgcl::string;
        using mapped_type = flat;
        sgcl::sorted_map<sgcl::string, flat> m;
        bool honest = false;

        auto begin() const {
            return m.begin();
        }
        auto end() const {
            return m.end();
        }
        size_t size() const {
            return honest ? m.size() : 1;
        }
        auto find(const sgcl::string& k) const {
            return m.find(k);
        }
        void insert_or_assign(sgcl::string&& k, flat&& v) {
            m.insert_or_assign(std::move(k), std::move(v));
        }
    };

    struct srow {
        int64_t id = 0;
        short_map m;

        void describe(sgcl::field_list& f) {
            f.add("id", id);
            f.add("m", m);
        }
    };

    // The entries written of a map of 200, or -1 where the batch was refused
    long entries(bool honest) {
        sgcl::vector<srow> rows;
        rows.resize(1);
        rows[0].m.honest = honest;
        for (int k = 0; k < 200; ++k) {
            char b[8];
            std::snprintf(b, sizeof(b), "k%03d", k);
            rows[0].m.insert_or_assign(sgcl::string(std::string(b)), flat{k, k});
        }
        auto b = office::record_batch::of(rows);
        if (!b) {
            return -1;
        }
        return long(b->column(sgcl::string_view("m"))->to_json(0)->size());
    }
}

// A program's own map of records of plain fields is written by places, which
// its iteration gives (core gathers them into a list that grows with what the
// iteration gives, package 1550): a size() that under-reports changes
// nothing, every one of the 200 entries is written (on round 0's code the
// places were sized by size(), and the 200 overran its frame)
TEST(OfficeArrowHeldWalks, AProgramsMapUnderReportingItsSize) {
    EXPECT_EQ(short_size::entries(true), 200);
    EXPECT_EQ(short_size::entries(false), 200);
}

// ---- the key column's 2 GB (DESIGN 1559, the review's D4) ----
//
// A key column's offsets are int32: keys that together pass 2^31 - 1 bytes
// are refused ("keys past 2 GB in a column"), where the base wrote the
// offsets wrapped; the value texts' column of the same file refuses the same
// way. Two keys of 1 100 000 000 bytes, shared by both halves (a string's copy
// shares its characters): about 4.5 GB of memory for a few seconds (the keys,
// the column up to the first key, a value's text copied once). It runs in an
// optimized build only: an assertion build fills the managed buffers far
// slower, and under the sanitizers the shadow of 4.5 GB comes on top of it.
#if defined(NDEBUG) && !defined(SGCL_ASAN) && !defined(SGCL_TSAN) && !(defined(__has_feature) && __has_feature(undefined_behavior_sanitizer))
namespace big_keys {
    struct krow {
        sgcl::map<sgcl::string, int64_t> m;

        void describe(sgcl::field_list& f) {
            f.add("m", m);
        }
    };

    struct trow {
        sgcl::string s;

        void describe(sgcl::field_list& f) {
            f.add("s", s);
        }
    };
}

TEST(OfficeArrowHeldWalks, KeysPastTwoGigabytesInAColumnRefused) {
    constexpr size_t N = 1100000000;   // two of them: 2 200 000 000 > 2^31 - 1
    sgcl::string a, b;
    {
        std::string s(N, 'x');
        s[0] = 'a';
        a = sgcl::string(s);
        s[0] = 'b';
        b = sgcl::string(s);
    }
    {
        sgcl::vector<big_keys::krow> rows;
        rows.resize(1);
        rows[0].m.insert_or_assign(a, 1);
        rows[0].m.insert_or_assign(b, 2);
        auto batch = office::record_batch::of(rows);
        ASSERT_FALSE(bool(batch)) << "a key column past 2^31 - 1 bytes written (its int32 offsets wrapped)";
        EXPECT_NE(std::string(batch.error().message().as_string_view()).find("keys past 2 GB in a column"), std::string::npos)
            << batch.error().message().as_string_view();
    }
    {
        sgcl::vector<big_keys::trow> rows;
        rows.resize(2);
        rows[0].s = a;
        rows[1].s = b;
        auto batch = office::record_batch::of(rows);
        ASSERT_FALSE(bool(batch)) << "a text column past 2^31 - 1 bytes written";
        EXPECT_NE(std::string(batch.error().message().as_string_view()).find("texts past 2 GB in a column"), std::string::npos)
            << batch.error().message().as_string_view();
    }
}
#endif
