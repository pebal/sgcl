//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The graph tools walk a map in its keys' order (DESIGN 1550): a program's
// own map type with no find, whose values cannot be copied and have a text
// of their own, the first value's to_text erasing two later entries of the
// same map. Before DESIGN 1550 core gathered every value's place and gave
// them across the program's code, so debug_string handed the erased values'
// places to their to_text after their destruction; now core refuses that
// walk with a logic_error naming the map's type and the missing find, before
// any entry is written. Each value carries a canary its destructor
// overwrites, at an offset past what the system allocator writes into a
// freed block.
#include <tests/encoding/common.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/string.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

using namespace sgcl::encoding;

namespace graph_program_map_test {
    constexpr uint64_t Alive = 0xA11CEA11CEA11CEull;
    constexpr uint64_t Destroyed = 0xDEADDEADDEADDEADull;

    struct program_map;

    // the map the value of v 1 erases from, once; the reads of a value whose
    // canary is not alive
    program_map* erase_from = nullptr;
    int freed_reads = 0;
    // the same erase in another map type, once
    void (*erase_hook)() = nullptr;

    struct val {
        int v = 0;
        uint64_t pad[4] = {};
        uint64_t mark = Alive;

        val() = default;
        explicit val(int x) : v(x) {}
        val(const val&) = delete;
        val& operator=(const val&) = delete;
        val(val&& o) noexcept : v(o.v) {}
        val& operator=(val&& o) noexcept {
            v = o.v;
            return *this;
        }
        ~val() {
            *static_cast<volatile uint64_t*>(&mark) = Destroyed;
        }

        string to_text() const;
        static optional<val> from_text(const string&) {
            return val{};
        }
    };

    // A map of the program's: iteration, size, insertion and erase, no find
    struct program_map {
        using key_type = int64_t;
        using mapped_type = val;
        using value_type = std::pair<const int64_t, val>;
        using iterator = std::map<int64_t, val>::iterator;
        using const_iterator = std::map<int64_t, val>::const_iterator;

        std::map<int64_t, val> m;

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
        val& operator[](int64_t k) {
            return m[k];
        }
        void erase(int64_t k) {
            m.erase(k);
        }
    };

    string val::to_text() const {
        if (*static_cast<const volatile uint64_t*>(&mark) != Alive) {
            ++freed_reads;
            return string("freed");
        }
        if (v == 1 && erase_from) {
            program_map* m = erase_from;
            erase_from = nullptr;
            m->erase(103);
            m->erase(105);
        }
        if (v == 1 && erase_hook) {
            void (*h)() = erase_hook;
            erase_hook = nullptr;
            h();
        }
        return string(std::to_string(v));
    }

    struct holder {
        program_map m;

        void describe(field_list& f) {
            f.add("m", m);
        }
    };

    template<class M>
    concept finds = requires(const M& m) { m.find(typename M::key_type{}); };
    static_assert(!finds<program_map> && !std::is_copy_constructible_v<val>);
}

using namespace graph_program_map_test;

// debug_string refuses the key-ordered walk of such a map: a logic_error
// naming the map's type and find, no to_text run, nothing erased, no value
// read after its destruction. On the code before DESIGN 1550 the walk ran
// and gave the destroyed values of 103 and 105 to their to_text
TEST(GraphProgramMap, DebugStringRefusesInsteadOfReadingErased) {
    holder h;
    for (int i = 1; i <= 6; ++i) {
        h.m[100 + i] = val(i);
    }
    erase_from = &h.m;
    freed_reads = 0;
    std::string what;
    std::string text;
    try {
        text = std::string(debug_string(h).as_string_view());
    } catch (const std::logic_error& e) {
        what = e.what();
    }
    std::printf("text: %s\nwhat: %s\n", text.c_str(), what.c_str());
    EXPECT_EQ(freed_reads, 0) << text;
    EXPECT_NE(what.find("program_map"), std::string::npos) << what;
    EXPECT_NE(what.find("find"), std::string::npos) << what;
    EXPECT_EQ(h.m.size(), 6u);   // no to_text ran: the walk was refused before the first entry
    erase_from = nullptr;
}

// Maps keyed by a type of the program's own text (review of DESIGN 1550,
// O1 and R2): its keys' texts are the program's code. Before DESIGN 1562
// the graph tools took them entry by entry, a test of the open values after
// each, sorted the entries themselves and handed every gathered value's
// place on across the program's code: a value the first value's to_text
// erased was read after its destruction (debug_string and diff_fields both
// ways, deep_equal by places), on the tip 276ddcda6 and on cdf32ed5e alike;
// DESIGN 1550 kept each entry of the library's node maps, and left a map that
// holds nothing on its own places. Now core's walk takes the keys' texts,
// the open values' test after each, each find of the program's and each
// value (detail::ValueOps::for_each_entry_checked), in the form core's table
// names for the map (key_order):
// - the library's sorted_map (a node map): its nodes held for the call, an
//   entry erased meanwhile passed over;
// - a map that holds nothing with find: each entry found again by its key,
//   an entry erased meanwhile passed over;
// - one without find whose entries copy: given from copies;
// - one without find whose entries cannot be copied: refused by the walks
//   in key order by calls (core's logic_error naming the map's type and
//   find, before any key's text), served by the walks that keep places.
// By places the tools keep each value's place past the walk of its map (the
// pages' stated limit), which no test here runs with an erase
namespace graph_program_map_test {
    struct pkey {
        int64_t k = 0;

        string to_text() const {
            return string(std::to_string(k));
        }
        static optional<pkey> from_text(const string& s) {
            return pkey{std::stoll(std::string(s.as_string_view()))};
        }
        friend bool operator==(const pkey&, const pkey&) = default;
        friend auto operator<=>(const pkey&, const pkey&) = default;
    };

    // A record that moves and cannot be copied, described object by object
    // (a virtual destructor): its describe is the program's code, which
    // validate runs as the other tools do, and erases as val's to_text does
    struct rv {
        int v = 0;
        uint64_t pad[4] = {};
        uint64_t mark = Alive;

        rv() = default;
        explicit rv(int x) : v(x) {}
        rv(const rv&) = delete;
        rv& operator=(const rv&) = delete;
        rv(rv&& o) noexcept : v(o.v) {}
        rv& operator=(rv&& o) noexcept {
            v = o.v;
            return *this;
        }
        virtual ~rv() {
            *static_cast<volatile uint64_t*>(&mark) = Destroyed;
        }

        void describe(field_list& f) {
            if (*static_cast<const volatile uint64_t*>(&mark) != Alive) {
                ++freed_reads;
            } else if (v == 1 && erase_hook) {
                void (*h)() = erase_hook;
                erase_hook = nullptr;
                h();
            }
            f.add("v", v);
        }
    };

    template<class V>
    struct text_keyed_map {
        using key_type = pkey;
        using mapped_type = V;
        using value_type = std::pair<const pkey, V>;
        using iterator = typename std::map<pkey, V>::iterator;
        using const_iterator = typename std::map<pkey, V>::const_iterator;

        std::map<pkey, V> m;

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
        V& operator[](const pkey& k) {
            return m[k];
        }
        void erase(const pkey& k) {
            m.erase(k);
        }
    };

    static_assert(!finds<text_keyed_map<val>>);

    // The same with find by key (core does not take std's containers of
    // values with a text of their own: a program's map stands for one)
    template<class V>
    struct finding_map : text_keyed_map<V> {
        typename text_keyed_map<V>::const_iterator find(const pkey& k) const {
            return this->m.find(k);
        }
    };

    static_assert(finds<finding_map<val>>);

    template<class M>
    struct keyed_holder {
        M m;

        void describe(field_list& f) {
            f.add("m", m);
        }
    };

    // the map the hook erases 103 and 105 from
    void* erase_keyed = nullptr;

    struct keyed_outcome {
        bool threw = false;
        std::string what;
        int freed = 0;
        size_t left = 0;
    };

    template<class M>
    keyed_holder<M> keyed_six() {
        keyed_holder<M> h;
        for (int i = 1; i <= 6; ++i) {
            h.m[pkey{100 + i}] = typename M::mapped_type(i);
        }
        return h;
    }

    template<class M>
    using keyed_tool = void (*)(keyed_holder<M>&, keyed_holder<M>&);

    template<class M>
    keyed_outcome keyed_run(bool places, keyed_tool<M> f, bool erase = true) {
        keyed_outcome o;
        keyed_holder<M> a = keyed_six<M>();
        keyed_holder<M> b = keyed_six<M>();
        freed_reads = 0;
        erase_keyed = &a.m;
        erase_hook = !erase ? nullptr : +[] {
            M& m = *static_cast<M*>(erase_keyed);
            m.erase(pkey{103});
            m.erase(pkey{105});
        };
        sgcl::encoding::detail::graph_walks_by_places = places;
        try {
            f(a, b);
        } catch (const std::logic_error& e) {
            o.threw = true;
            o.what = e.what();
        }
        sgcl::encoding::detail::graph_walks_by_places = false;
        erase_hook = nullptr;
        erase_keyed = nullptr;
        o.freed = freed_reads;
        o.left = a.m.size();
        return o;
    }

    template<class M>
    struct keyed_tools {
        const char* name;
        keyed_tool<M> run;
        bool key_order;   // walks the map in its keys' order
    };

    template<class M>
    std::vector<keyed_tools<M>> every_tool() {
        return {
            {"debug_string", [](keyed_holder<M>& a, keyed_holder<M>&) { (void)debug_string(a); }, true},
            {"deep_hash", [](keyed_holder<M>& a, keyed_holder<M>&) { (void)deep_hash(a); }, false},
            {"deep_equal", [](keyed_holder<M>& a, keyed_holder<M>& b) { (void)deep_equal(a, b); }, true},
            {"diff_fields", [](keyed_holder<M>& a, keyed_holder<M>& b) { (void)diff_fields(a, b); }, true},
            {"validate", [](keyed_holder<M>& a, keyed_holder<M>&) { (void)validate(a); }, true},
        };
    }
}

// A map that holds nothing, keyed by the program's text, of texts and of
// records, with find and without: every tool serves it, by calls and by
// places, its six entries, nothing destroyed read (nothing erased), but the
// map without find whose entries cannot be copied (val and rv), which the
// walks in key order by calls refuse with core's logic_error before any
// key's text (debug_string and diff_fields, and validate where it walks the
// map's values, records), as they refuse such a map keyed by the library's
// keys (DESIGN 1562, Q1; on the tip it was served from its own places, and
// a value that erased another entry was then read after its destruction:
// CoreKeyOrderForm_ValueErasesAnotherEntryOfAMapThatHoldsNothing)
TEST(GraphProgramMap, KeysOfTheProgramsTextMapThatHoldsNothingServed) {
    auto run = []<class M>(const char* map, bool refused_kind, bool records) {
        for (const keyed_tools<M>& t : every_tool<M>()) {
            for (bool places : {false, true}) {
                const keyed_outcome o = keyed_run<M>(places, t.run, false);
                const std::string how = std::string(map) + " " + t.name + (places ? " by places" : " by calls");
                std::printf("%s: %s, %d freed reads, %zu entries left; %s\n", how.c_str(), o.threw ? "refused" : "served", o.freed, o.left, o.what.c_str());
                const std::string_view tool(t.name);
                const bool refused = refused_kind && !places && (tool == "debug_string" || tool == "diff_fields" || (tool == "validate" && records));
                EXPECT_EQ(o.threw, refused) << how << ": " << o.what;
                if (refused) {
                    EXPECT_NE(o.what.find("find"), std::string::npos) << how << ": " << o.what;
                }
                EXPECT_EQ(o.freed, 0) << how;
                EXPECT_EQ(o.left, 6u) << how;
            }
        }
    };
    run.template operator()<text_keyed_map<val>>("texts without find", true, false);
    run.template operator()<text_keyed_map<rv>>("records without find", true, true);
    run.template operator()<finding_map<val>>("texts with find", false, false);
    run.template operator()<finding_map<rv>>("records with find", false, true);
}

// The O1 case on a map that holds nothing, keyed by the program's text: the
// first value's code erases two later entries while the walk in the keys'
// order by calls goes on. On the tip 4445ffdc4 the erased values are read
// after their destruction (debug_string and diff_fields, and validate over
// records), deep_hash and deep_equal by calls not (their own order, and b's
// places); now each entry is found again or copied, and the kind with
// neither is refused (DESIGN 1562)
TEST(GraphProgramMap, CoreKeyOrderForm_ValueErasesAnotherEntryOfAMapThatHoldsNothing) {
    auto run = []<class M>(const char* map) {
        for (const keyed_tools<M>& t : every_tool<M>()) {
            const keyed_outcome o = keyed_run<M>(false, t.run);
            const std::string how = std::string(map) + " " + t.name;
            std::printf("%s by calls: %s, %d freed reads, %zu entries left; %s\n", how.c_str(), o.threw ? "refused" : "served", o.freed, o.left, o.what.c_str());
            EXPECT_EQ(o.freed, 0) << how;
        }
    };
    run.template operator()<text_keyed_map<val>>("texts without find");
    run.template operator()<text_keyed_map<rv>>("records without find");
    run.template operator()<finding_map<val>>("texts with find");
    run.template operator()<finding_map<rv>>("records with find");
}

// The library's node map keyed by the program's text, walked by calls: every
// tool served, the two entries the first value's to_text erased passed over,
// nothing destroyed read
TEST(GraphProgramMap, KeysOfTheProgramsTextKeptWhereTheMapAllows) {
    auto run = []<class M>(const char* map) {
        for (const keyed_tools<M>& t : every_tool<M>()) {
            const keyed_outcome o = keyed_run<M>(false, t.run);
            const std::string how = std::string(map) + " " + t.name;
            std::printf("%s by calls: %s, %d freed reads, %zu entries left; %s\n", how.c_str(), o.threw ? "refused" : "served", o.freed, o.left, o.what.c_str());
            EXPECT_FALSE(o.threw) << how << ": " << o.what;
            EXPECT_EQ(o.freed, 0) << how;
        }
    };
    run.template operator()<sgcl::sorted_map<pkey, val>>("sorted_map of texts");
    run.template operator()<sgcl::sorted_map<pkey, rv>>("sorted_map of records");
}

// What debug_string writes of the node map whose first value's to_text erases
// two later entries: the four still there, in the keys' order
TEST(GraphProgramMap, KeysOfTheProgramsTextNodeMapWritten) {
    using M = sgcl::sorted_map<pkey, val>;
    keyed_holder<M> a = keyed_six<M>();
    freed_reads = 0;
    erase_keyed = &a.m;
    erase_hook = [] {
        M& m = *static_cast<M*>(erase_keyed);
        m.erase(pkey{103});
        m.erase(pkey{105});
    };
    const std::string text(debug_string(a).as_string_view());
    erase_hook = nullptr;
    erase_keyed = nullptr;
    std::printf("%s\n", text.c_str());
    EXPECT_EQ(freed_reads, 0) << text;
    EXPECT_EQ(text.find("103"), std::string::npos) << text;
    EXPECT_EQ(text.find("105"), std::string::npos) << text;
    const size_t k1 = text.find("101"), k2 = text.find("102"), k4 = text.find("104"), k6 = text.find("106");
    ASSERT_NE(k6, std::string::npos) << text;
    EXPECT_TRUE(k1 < k2 && k2 < k4 && k4 < k6) << text;
}

// A map that holds nothing, walked by a tool that keeps each value's place
// past the walk of its map (review of DESIGN 1550 round 1, R1): core's copied
// form gives places into copies it destroys when its walk returns, so the
// tools keep no place it gave; they take the map's own places, in its keys'
// order, for every key kind (of the language and of the program's text).
// On the tip 276ddcda6 the int64 keys' form kept core's places (debug_string,
// deep_equal and diff_fields by places, and deep_equal's b and diff_fields'
// after by calls read destroyed copies); round 1 part 1b did the same for
// keys of the program's text
namespace graph_program_map_test {
    int copies_freed = 0;

    // a value that copies; its destructor overwrites the canary
    struct cval {
        int v = 0;
        uint64_t pad[4] = {};
        uint64_t mark = Alive;

        cval() = default;
        explicit cval(int x) : v(x) {}
        cval(const cval& o) : v(o.v) {}
        cval& operator=(const cval& o) {
            v = o.v;
            return *this;
        }
        ~cval() {
            *static_cast<volatile uint64_t*>(&mark) = Destroyed;
        }
        string to_text() const {
            if (*static_cast<const volatile uint64_t*>(&mark) != Alive) {
                ++copies_freed;
                return string("freed");
            }
            return string(std::to_string(v));
        }
        static optional<cval> from_text(const string&) {
            return cval{};
        }
    };

    // a program's map with no find whose entries copy: core's copied form
    template<class K>
    struct copy_map {
        using key_type = K;
        using mapped_type = cval;
        using value_type = std::pair<const K, cval>;
        using iterator = typename std::map<K, cval>::iterator;
        using const_iterator = typename std::map<K, cval>::const_iterator;

        std::map<K, cval> m;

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
        cval& operator[](const K& k) {
            return m[k];
        }
    };

    static_assert(!finds<copy_map<int64_t>> && !finds<copy_map<pkey>>);

    template<class K>
    keyed_holder<copy_map<K>> copy_six() {
        keyed_holder<copy_map<K>> h;
        for (int i = 1; i <= 6; ++i) {
            h.m[K{100 + i}] = cval(i);
        }
        return h;
    }
}

TEST(GraphProgramMap, CopiedFormKeptByTheMapsOwnPlaces) {
    auto run = []<class K>(const char* keys) {
        for (bool places : {false, true}) {
            const std::string how = std::string(keys) + (places ? " by places" : " by calls");
            auto a = copy_six<K>();
            auto b = copy_six<K>();
            sgcl::encoding::detail::graph_walks_by_places = places;
            copies_freed = 0;
            const std::string text(debug_string(a).as_string_view());
            const int text_freed = copies_freed;
            copies_freed = 0;
            const bool equal = deep_equal(a, b);
            const int equal_freed = copies_freed;
            b.m[K{104}] = cval(40);
            copies_freed = 0;
            const auto diff = diff_fields(a, b);
            const int diff_freed = copies_freed;
            sgcl::encoding::detail::graph_walks_by_places = false;
            std::printf("%s: debug_string %d freed (%s), deep_equal %d freed (%d), diff_fields %d freed (%zu)\n", how.c_str(), text_freed, text.c_str(), equal_freed,
                        int(equal), diff_freed, size_t(diff.size()));
            EXPECT_EQ(text_freed, 0) << how;
            EXPECT_EQ(equal_freed, 0) << how;
            EXPECT_EQ(diff_freed, 0) << how;
            EXPECT_TRUE(equal) << how;
            ASSERT_EQ(diff.size(), 1u) << how;
            const size_t k1 = text.find("101"), k3 = text.find("103"), k6 = text.find("106");
            ASSERT_NE(k6, std::string::npos) << how << ": " << text;
            EXPECT_TRUE(k1 < k3 && k3 < k6) << how << ": " << text;
        }
    };
    run.template operator()<int64_t>("int64 keys");
    run.template operator()<pkey>("keys of the program's text");
}

// A key's to_text that destroys the map's holder (an optional reset), on a
// map that holds nothing keyed by the program's text, walked by calls in its
// keys' order (review of DESIGN 1550 round 1, R2), in each form core gives
// it: with find (core's found form, which on 4445ffdc4's core took every
// key's text before it found the first entry, then found in the destroyed
// map: round 1 part 1b wrote {m: {}} from it), without find of copyable
// entries (core's copies). Core's walk calls the open values' test after
// each key's text (DESIGN 1562): debug_string refuses with that test's
// logic_error, nothing destroyed read. The kind of entries that cannot be
// copied is refused by core before any key's text (Q1): no to_text runs,
// the holder stays
namespace graph_program_map_test {
    void (*reset_hook)() = nullptr;

    struct dkey {
        int64_t k = 0;

        string to_text() const {
            if (reset_hook) {
                void (*f)() = reset_hook;
                reset_hook = nullptr;
                f();
            }
            return string(std::to_string(k));
        }
        static optional<dkey> from_text(const string& s) {
            return dkey{std::stoll(std::string(s.as_string_view()))};
        }
        friend bool operator==(const dkey&, const dkey&) = default;
        friend auto operator<=>(const dkey&, const dkey&) = default;
    };

    struct dmap : copy_map<dkey> {
        const_iterator find(const dkey& k) const {
            return m.find(k);
        }
    };

    // no find, entries that cannot be copied
    struct nocopy_dmap {
        using key_type = dkey;
        using mapped_type = val;
        using value_type = std::pair<const dkey, val>;
        using iterator = std::map<dkey, val>::iterator;
        using const_iterator = std::map<dkey, val>::const_iterator;

        std::map<dkey, val> m;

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
        val& operator[](const dkey& k) {
            return m[k];
        }
    };

    static_assert(finds<dmap> && !finds<copy_map<dkey>> && !finds<nocopy_dmap>);

    template<class M>
    struct optional_holder {
        optional<M> m;

        void describe(field_list& f) {
            f.add("m", m);
        }
    };

    void* reset_target = nullptr;
}

TEST(GraphProgramMap, KeyTextDestroysTheHolderOfAMapThatHoldsNothing) {
    auto run = []<class M>(const char* map, bool refused) {
        optional_holder<M> x;
        x.m.emplace();
        for (int i = 1; i <= 6; ++i) {
            (*x.m)[dkey{100 + i}] = typename M::mapped_type(i);
        }
        reset_target = &x;
        reset_hook = [] { static_cast<optional_holder<M>*>(reset_target)->m.reset(); };
        copies_freed = 0;
        freed_reads = 0;
        std::string what;
        std::string text;
        try {
            text = std::string(debug_string(x).as_string_view());
        } catch (const std::logic_error& e) {
            what = e.what();
        }
        reset_hook = nullptr;
        reset_target = nullptr;
        std::printf("%s: text: %s; what: %s; freed %d\n", map, text.c_str(), what.c_str(), copies_freed + freed_reads);
        EXPECT_EQ(copies_freed + freed_reads, 0) << map;
        if (refused) {
            EXPECT_NE(what.find("a map with no find(key)"), std::string::npos) << map << ": " << what;
            EXPECT_TRUE(x.m.has_value()) << map;
        } else {
            EXPECT_NE(what.find("changed by the program's code"), std::string::npos) << map << ": " << what;
            EXPECT_FALSE(x.m.has_value()) << map;
        }
    };
    run.template operator()<dmap>("with find", false);
    run.template operator()<copy_map<dkey>>("without find, entries copied", false);
    run.template operator()<nocopy_dmap>("without find, entries not copied", true);
}

// A key's to_text that erases its own entry of the library's sorted_map while
// core walks the map in its own order (deep_hash) (review of DESIGN 1550
// round 1, R5): the walk held the map's nodes (core's checked walk in the
// own order, DESIGN 1562) and passes the erased entry over. On 4445ffdc4 the
// walk stepped from the unlinked node, a fault in core's iteration: the case
// runs in a child of its own
namespace graph_program_map_test {
    struct ekey;
    void (*erase_own_hook)(const ekey&) = nullptr;

    struct ekey {
        int64_t k = 0;

        string to_text() const {
            if (k == 103 && erase_own_hook) {
                void (*f)(const ekey&) = erase_own_hook;
                erase_own_hook = nullptr;
                f(*this);
            }
            return string(std::to_string(k));
        }
        static optional<ekey> from_text(const string& s) {
            return ekey{std::stoll(std::string(s.as_string_view()))};
        }
        friend bool operator==(const ekey&, const ekey&) = default;
        friend auto operator<=>(const ekey&, const ekey&) = default;
    };

    void* erase_own_from = nullptr;
}

TEST(GraphProgramMap, KeyTextErasesItsOwnEntryOfASortedMap) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(([] {
                    using M = sgcl::sorted_map<ekey, cval>;
                    keyed_holder<M> h;
                    for (int i = 1; i <= 6; ++i) {
                        h.m[ekey{100 + i}] = cval(i);
                    }
                    erase_own_from = &h.m;
                    erase_own_hook = [](const ekey& k) {
                        M& m = *static_cast<M*>(erase_own_from);
                        const ekey copy = k;
                        m.erase(copy);
                    };
                    copies_freed = 0;
                    (void)deep_hash(h);
                    erase_own_hook = nullptr;
                    erase_own_from = nullptr;
                    std::printf("freed %d, %zu entries left\n", copies_freed, size_t(h.m.size()));
                    EXPECT_EQ(copies_freed, 0);
                    EXPECT_EQ(h.m.size(), 5u);
                    std::fflush(stdout);
                    std::_Exit(::testing::Test::HasFailure() ? 1 : 0);
                }()),
                ::testing::ExitedWithCode(0), "");
}
