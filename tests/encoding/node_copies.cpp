//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A node container of std's read through a view's value form, the copies
// the graph tools and the writers make of its elements (package 1567).
// Each case that may read freed memory runs in a child process of its own.
#include <tests/types.h>

#include <sgcl/core/collector.h>
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/range.h>
#include <sgcl/encoding/cbor.h>
#include <sgcl/encoding/graph.h>
#include <sgcl/encoding/json.h>

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

using namespace sgcl;
using namespace sgcl::encoding;

// A std map whose value is a composite (a pair, a tuple, an array of texts,
// an optional of a vector of texts) under a view whose value form stands
// over the text: a tool gives the entry (from copies of the map's entries
// made first since package 1576; core's key order before, each entry found
// again by its key) and then reads the value's parts one after another; the
// first part's value form erases the map's entry and takes the freed blocks
// back. A later part given from the erased value's place is a read of freed
// memory (the getter tells it by its argument's address)
namespace node_copies {
    constexpr int Entries = 8;

    // plain data of the test's own
    struct parts_state {
        void* m = nullptr;
        void (*erase)(void* m, const std::string& key) = nullptr;
        std::string victim;         // the key whose first part's form erases
        std::string erased;         // the key it erases: the victim's own, or one ahead
        bool armed = false;
        bool fired = false;
        // the erased value's place (its node's, or its vector's buffer); the
        // tools' one scratch value takes its blocks at the first entry, before
        // the erase, and is filled again in place, so a part given from this
        // place is read from freed memory, never from a copy made after it
        const char* lo = nullptr;
        const char* hi = nullptr;
        int seen_dead = 0;          // a part given from the erased value's place
        int seen_ahead = 0;         // a part of the entry erased ahead given after its erase
        int getters = 0;
    };
    parts_state ps;

    std::string key_of(int i) {
        return "k" + std::to_string(1000 + i);
    }

    std::string first_of(const std::string& key) {
        return "first-" + key;
    }

    std::string second_of(const std::string& key) {
        return "second-" + key;
    }

    // the freed blocks taken back, filled: blocks of the sizes of a node and
    // of its texts, kept to the child's end
    void take_back() {
        static void* kept[256];
        for (int i = 0; i < 256; ++i) {
            const size_t n = size_t(16 + (i % 8) * 16);
            char* q = static_cast<char*>(std::malloc(n));
            for (size_t j = 0; q && j < n; ++j) {
                q[j] = 0x5a;
            }
            kept[i] = q;
        }
    }

    int64_t part_getter(const std::string& s) {
        ++ps.getters;
        const char* at = reinterpret_cast<const char*>(&s);
        if (at >= ps.lo && at < ps.hi) {
            ++ps.seen_dead;
            return 0;
        }
        const int64_t v = int64_t(s.size());
        if (ps.fired && ps.erased != ps.victim && (s == first_of(ps.erased) || s == second_of(ps.erased))) {
            ++ps.seen_ahead;
        }
        if (ps.armed && s == first_of(ps.victim)) {
            ps.armed = false;
            ps.fired = true;
            const std::string key = ps.erased;   // s may die in the erase
            ps.erase(ps.m, key);
            take_back();
            collector::force_collect(true);
        }
        return v;
    }

    using pair_v = std::pair<std::string, std::string>;
    using tuple_v = std::tuple<std::string, std::string>;
    using array_v = std::array<std::string, 2>;
    using optvec_v = std::optional<std::vector<std::string>>;

    template<class V>
    V parts_value(const std::string& key, const char* tail) {
        const std::string a = first_of(key) + tail;
        const std::string b = second_of(key) + tail;
        if constexpr (std::is_same_v<V, optvec_v>) {
            return V(std::vector<std::string>{a, b});
        } else if constexpr (std::is_same_v<V, array_v>) {
            return V{a, b};
        } else {
            return V(a, b);
        }
    }

    template<class M>
    void erase_parts(void* p, const std::string& key) {
        M& m = *static_cast<M*>(p);
        auto it = m.find(key);
        if (it == m.end()) {
            return;
        }
        if constexpr (std::is_same_v<typename M::mapped_type, optvec_v>) {
            ps.lo = reinterpret_cast<const char*>(it->second->data());
            ps.hi = ps.lo + it->second->size() * sizeof(std::string);
        } else {
            ps.lo = reinterpret_cast<const char*>(&it->second);
            ps.hi = ps.lo + sizeof(it->second);
        }
        m.erase(it);
    }

    template<class M>
    struct parts_bag {
        M m;
        int64_t z = 7;

        void describe(field_list& f) {
            f.add("m", m);
            f.add("z", z);
        }
    };

    // the view of the call: a value form over every text of the value (a
    // map's keys are texts of their own, which no view reads)
    mapper_view<std::string> parts_view() {
        return mapper_view<std::string>(part_getter);
    }

    // the program's order, which makes the map's calls_program true
    struct programs_less {
        bool operator()(const std::string& a, const std::string& b) const noexcept {
            return a < b;
        }
    };

    enum class tool { debug_string, diff_fields, deep_hash, deep_equal, validate, json, cbor };
    constexpr int Tools = 7;

    const char* name_of(tool t) {
        const char* names[Tools] = {"debug_string", "diff_fields", "deep_hash", "deep_equal", "validate", "json", "cbor"};
        return names[int(t)];
    }

    // What validate goes into: the same form as a record of the number (a
    // form that gives a number alone holds nothing to check, and its getter
    // is not run), which its constraint holds for
    struct part_record {
        int64_t n = 0;

        void describe(field_list& f) {
            f.add("n", n).min(1);
        }
    };

    mapper_view<std::string> record_view() {
        return mapper_view<std::string>([](const std::string& s) { return part_record{part_getter(s)}; });
    }

    // How often a tool calls the getter for a part of each value: debug_string,
    // deep_hash and validate once for a; deep_equal once for a and for b;
    // diff_fields for a and for b, a pair's, a tuple's and an array's parts
    // compared first and, where they differ, written after by debug_string's
    // text (a pair and a tuple whole)
    template<class M>
    constexpr int part_calls(tool t) {
        using V = typename M::mapped_type;
        constexpr bool whole = std::is_same_v<V, pair_v> || std::is_same_v<V, tuple_v>;
        switch (t) {
            case tool::deep_equal:
                return 2 * 2 * Entries;
            case tool::diff_fields:
                // whole: the first part of both sides tells them apart, then
                // every part written
                return whole ? (2 + 4) * Entries : 4 * Entries;
            default:
                return 2 * Entries;
        }
    }

    // exit codes: 0 every part given from what the map held, nothing of the
    // erased value; 1 a part given from the erased value's place; 2 the
    // getter never fired; 3 the tool threw or refused; 4 a getter called
    // other than part_calls says (two parts an entry); 5 another answer than
    // from the values as they stood. ahead: the key the victim's first part
    // erases, -1 its own;
    // the entry erased ahead is given as it stood when the walk began, from
    // the copies made first (package 1576: core's found form before, which
    // passed it over), never from its freed place
    template<class M>
    int run_parts(tool t, int victim, const char* kind, int ahead = -1) {
        parts_bag<M> a;
        parts_bag<M> b;   // diff_fields' after: each part one character longer, so b's getters never fire; deep_equal's: a's own
        parts_bag<M> as_was;
        for (int i = 0; i < Entries; ++i) {
            a.m.emplace(key_of(i), parts_value<typename M::mapped_type>(key_of(i), ""));
            b.m.emplace(key_of(i), parts_value<typename M::mapped_type>(key_of(i), t == tool::deep_equal ? "" : "b"));
            as_was.m.emplace(key_of(i), parts_value<typename M::mapped_type>(key_of(i), ""));
        }
        const mapper_view<std::string> v = parts_view();
        ps = parts_state{};
        const size_t hash_was = deep_hash(as_was, v);
        bool right = true;
        ps = parts_state{};
        ps.m = &a.m;
        ps.erase = &erase_parts<M>;
        ps.victim = key_of(victim);
        ps.erased = key_of(ahead < 0 ? victim : ahead);
        ps.armed = true;
        bool threw = false;
        std::string what;
        try {
            switch (t) {
                case tool::debug_string:
                    what = std::string(debug_string(a, v).as_string_view());
                    break;
                case tool::diff_fields:
                    what = std::to_string(diff_fields(a, b, v).size()) + " changes";
                    right = what == std::to_string(std::is_same_v<typename M::mapped_type, pair_v> || std::is_same_v<typename M::mapped_type, tuple_v> ? Entries : 2 * Entries) + " changes";
                    break;
                case tool::deep_hash: {
                    const size_t h = deep_hash(a, v);
                    what = std::to_string(h);
                    right = h == hash_was;
                    break;
                }
                case tool::deep_equal:
                    right = deep_equal(a, b, v);
                    what = right ? "equal" : "not equal";
                    break;
                case tool::validate: {
                    const size_t n = validate(a, record_view()).size();
                    what = std::to_string(n) + " errors";
                    right = n == 0;
                    break;
                }
                case tool::json: {
                    auto r = json::stringify(a, v);
                    threw = !r;
                    what = r ? std::string(r->as_string_view()) : std::string(r.error().message().as_string_view());
                    break;
                }
                case tool::cbor: {
                    auto r = cbor::encode(a, v);
                    threw = !r;
                    what = r ? std::to_string(r->size()) + " bytes" : std::string(r.error().message().as_string_view());
                    break;
                }
            }
        } catch (const std::exception& e) {
            threw = true;
            what = e.what();
        }
        std::printf("PARTS %s %s entry %d erasing %d: fired %d getters %d dead %d ahead %d%s %s\n", name_of(t), kind, victim, ahead < 0 ? victim : ahead,
                    int(ps.fired), ps.getters, ps.seen_dead, ps.seen_ahead, threw ? " threw:" : "", what.c_str());
        std::fflush(stdout);
        if (ps.seen_dead) {
            return 1;
        }
        if (threw) {
            return 3;
        }
        if (!ps.fired) {
            return 2;
        }
        // every entry's two parts given, the one erased ahead too, from its
        // copy (b's as well)
        if (ps.getters != part_calls<M>(t)) {
            return 4;
        }
        return right ? 0 : 5;
    }

    constexpr int PartKinds = 12;
    const char* part_kind_of(int k) {
        const char* names[PartKinds] = {"map of pairs", "map of tuples", "map of arrays", "map of optional vectors",
                                        "unordered_map of pairs", "unordered_map of tuples", "unordered_map of arrays", "unordered_map of optional vectors",
                                        "map under the program's less of pairs", "map under the program's less of tuples",
                                        "map under the program's less of arrays", "map under the program's less of optional vectors"};
        return names[k];
    }

    template<class V>
    using ordered_m = std::map<std::string, V>;
    template<class V>
    using hashed_m = std::unordered_map<std::string, V>;
    template<class V>
    using programs_m = std::map<std::string, V, programs_less>;

    int run_part_kind(int k, tool t, int victim, int ahead = -1) {
        const char* kind = part_kind_of(k);
        switch (k) {
            case 0: return run_parts<ordered_m<pair_v>>(t, victim, kind, ahead);
            case 1: return run_parts<ordered_m<tuple_v>>(t, victim, kind, ahead);
            case 2: return run_parts<ordered_m<array_v>>(t, victim, kind, ahead);
            case 3: return run_parts<ordered_m<optvec_v>>(t, victim, kind, ahead);
            case 4: return run_parts<hashed_m<pair_v>>(t, victim, kind, ahead);
            case 5: return run_parts<hashed_m<tuple_v>>(t, victim, kind, ahead);
            case 6: return run_parts<hashed_m<array_v>>(t, victim, kind, ahead);
            case 7: return run_parts<hashed_m<optvec_v>>(t, victim, kind, ahead);
            case 8: return run_parts<programs_m<pair_v>>(t, victim, kind, ahead);
            case 9: return run_parts<programs_m<tuple_v>>(t, victim, kind, ahead);
            case 10: return run_parts<programs_m<array_v>>(t, victim, kind, ahead);
            default: return run_parts<programs_m<optvec_v>>(t, victim, kind, ahead);
        }
    }

    int every_part_case(tool t) {
        GTEST_FLAG_SET(death_test_style, "threadsafe");
        int cases = 0;
        for (int k = 0; k < PartKinds; ++k) {
            for (int victim : {0, 3}) {
                EXPECT_EXIT(std::_Exit(run_part_kind(k, t, victim)), ::testing::ExitedWithCode(0), "") << name_of(t) << " " << part_kind_of(k) << " entry " << victim;
                ++cases;
            }
        }
        return cases;
    }

    // The entry ahead (k1005) erased by the first part's form of k1003: in
    // every tool and writer that takes such a map from copies of its
    // entries, written as it stood, nothing read from its freed place (the
    // review's O7 and O-R4; package 1576: passed over by core's found form
    // before)
    int every_ahead_case(tool t) {
        GTEST_FLAG_SET(death_test_style, "threadsafe");
        int cases = 0;
        for (int k = 0; k < PartKinds; ++k) {
            EXPECT_EXIT(std::_Exit(run_part_kind(k, t, 3, 5)), ::testing::ExitedWithCode(0), "") << name_of(t) << " " << part_kind_of(k);
            ++cases;
        }
        return cases;
    }

    // validate under a form that gives a number: nothing to check in what it
    // gives, so no getter runs
    int quiet_case() {
        parts_bag<ordered_m<pair_v>> a;
        for (int i = 0; i < Entries; ++i) {
            a.m.emplace(key_of(i), parts_value<pair_v>(key_of(i), ""));
        }
        ps = parts_state{};
        return validate(a, parts_view()).empty() ? ps.getters : -1;
    }
}

TEST(NodeCopiesComposite, DebugStringFirstPartsFormErasesItsEntry) {
    EXPECT_EQ(node_copies::every_part_case(node_copies::tool::debug_string), 24);
}

TEST(NodeCopiesComposite, DiffFieldsFirstPartsFormErasesItsEntry) {
    EXPECT_EQ(node_copies::every_part_case(node_copies::tool::diff_fields), 24);
}

TEST(NodeCopiesComposite, JsonFirstPartsFormErasesItsEntry) {
    EXPECT_EQ(node_copies::every_part_case(node_copies::tool::json), 24);
}

TEST(NodeCopiesComposite, CborFirstPartsFormErasesItsEntry) {
    EXPECT_EQ(node_copies::every_part_case(node_copies::tool::cbor), 24);
}

// The shape whose diff_fields came back short on 0f1c59b08 with no error (an
// unordered_map of optional vectors, the fourth entry's first text erasing
// its entry: 31 getters of 32, the freed vector's header read): the full
// result now, or the walk's logic_error, never fewer changes than the values
// differ in
namespace node_copies {
    int short_diff_case() {
        using M = hashed_m<optvec_v>;
        parts_bag<M> a;
        parts_bag<M> b;
        for (int i = 0; i < Entries; ++i) {
            a.m.emplace(key_of(i), parts_value<optvec_v>(key_of(i), ""));
            b.m.emplace(key_of(i), parts_value<optvec_v>(key_of(i), "b"));
        }
        ps = parts_state{};
        ps.m = &a.m;
        ps.erase = &erase_parts<M>;
        ps.victim = ps.erased = key_of(3);
        ps.armed = true;
        size_t changes = 0;
        try {
            changes = diff_fields(a, b, parts_view()).size();
        } catch (const std::logic_error& e) {
            std::printf("SHORT threw: %s\n", e.what());
            std::fflush(stdout);
            return ps.seen_dead ? 1 : 0;
        }
        // every text of a differs from b's by its tail: two changes an entry
        std::printf("SHORT changes %zu getters %d dead %d\n", changes, ps.getters, ps.seen_dead);
        std::fflush(stdout);
        return !ps.seen_dead && changes == size_t(2 * Entries) && ps.getters == 4 * Entries ? 0 : 1;
    }
}

TEST(NodeCopiesComposite, DiffFieldsNeverComesBackShort) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(std::_Exit(node_copies::short_diff_case()), ::testing::ExitedWithCode(0), "");
}

TEST(NodeCopiesComposite, AnEntryErasedAheadIsWrittenAsItStood) {
    using namespace node_copies;
    for (tool t : {tool::debug_string, tool::diff_fields, tool::deep_hash, tool::deep_equal, tool::validate, tool::json, tool::cbor}) {
        EXPECT_EQ(every_ahead_case(t), 12) << name_of(t);
    }
}

// The same three tools called no value form of a value that is no record
// before package 1653, against their pages: they take it as debug_string
// does, with the same copies
TEST(NodeCopiesComposite, DeepHashFirstPartsFormErasesItsEntry) {
    EXPECT_EQ(node_copies::every_part_case(node_copies::tool::deep_hash), 24);
}

TEST(NodeCopiesComposite, DeepEqualFirstPartsFormErasesItsEntry) {
    EXPECT_EQ(node_copies::every_part_case(node_copies::tool::deep_equal), 24);
}

TEST(NodeCopiesComposite, ValidateFirstPartsFormErasesItsEntry) {
    EXPECT_EQ(node_copies::every_part_case(node_copies::tool::validate), 24);
}

TEST(NodeCopiesComposite, ValidateRunsNoFormThatHoldsNothingToCheck) {
    EXPECT_EQ(node_copies::quiet_case(), 0);
}

// The library's range over a program's iterator (the review's O9): core
// answers own_iteration false for it (DESIGN 1653), so it is no container
// the gathering takes: walked on its own iteration under a view as without
// one (before, counted by a walk of the iterator and then copied). Counted:
// the program's increments and dereferences in one write of 8 texts under a
// value form of the text, against the same range with no view
namespace node_copies {
    struct iter_calls {
        int steps = 0;
        int reads = 0;
    };
    iter_calls ic;

    struct siter {
        using iterator_category = std::forward_iterator_tag;
        using value_type = std::string;
        using difference_type = std::ptrdiff_t;
        using pointer = const std::string*;
        using reference = const std::string&;

        const std::string* p = nullptr;

        siter() = default;
        explicit siter(const std::string* q) : p(q) {
        }
        // what core's reading forms ask of a range's iterator (never run here)
        template<class M>
        siter(std::move_iterator<M> m) : p(std::addressof(*m.base())) {
        }

        const std::string& operator*() const {
            ++ic.reads;
            return *p;
        }

        siter& operator++() {
            ++ic.steps;
            ++p;
            return *this;
        }

        siter operator++(int) {
            siter t = *this;
            ++*this;
            return t;
        }

        friend bool operator==(const siter& a, const siter& b) noexcept {
            return a.p == b.p;
        }
    };

    struct range_bag {
        sgcl::range<siter> r;
        int64_t z = 7;

        void describe(field_list& f) {
            f.add("r", r);
            f.add("z", z);
        }
    };

    int64_t plain_form(const std::string& s) {
        return int64_t(s.size());
    }

    iter_calls range_calls(tool t, bool viewed) {
        std::vector<std::string> store;
        for (int i = 0; i < Entries; ++i) {
            store.push_back(key_of(i));
        }
        range_bag b;
        b.r = sgcl::range<siter>(siter(store.data()), siter(store.data() + store.size()));
        const mapper_view<std::string> by(plain_form);
        const mapper_view<range_bag> v({{"r", &range_bag::r, by}, {"z", &range_bag::z}});
        const mapper_view<range_bag> plain({{"r", &range_bag::r}, {"z", &range_bag::z}});
        ic = iter_calls{};
        switch (t) {
            case tool::json:
                (void)json::stringify(b, viewed ? v : plain);
                break;
            case tool::cbor:
                (void)cbor::encode(b, viewed ? v : plain);
                break;
            default:
                (void)debug_string(b, viewed ? v : plain);
                break;
        }
        return ic;
    }
}

TEST(NodeCopiesLibraryRange, TheProgramsIteratorRunsAsWithNoView) {
    using namespace node_copies;
    for (tool t : {tool::debug_string, tool::json, tool::cbor}) {
        const iter_calls with = range_calls(t, true);
        const iter_calls without = range_calls(t, false);
        std::printf("RANGE %s: under the value form steps %d reads %d; no view steps %d reads %d\n", name_of(t), with.steps, with.reads, without.steps,
                    without.reads);
        // one walk (cbor: its count, the head of its array, then its
        // writer), whatever the view
        EXPECT_EQ(with.steps, Entries * (t == tool::cbor ? 2 : 1)) << name_of(t);
        EXPECT_EQ(without.steps, Entries * (t == tool::cbor ? 2 : 1)) << name_of(t);
    }
}

// The library's range over a SINGLE-PASS iterator of the program's (an input
// iterator over a stream: every copy shares the stream's position, so a
// second walk from the kept begin finds the stream at its end). Core's count
// of it (the range's size(), std::ranges::distance) was a walk that consumed
// the stream, and every walk that counts first then found nothing (on
// 0f1c59b08 and b233a9cd7: debug_string and json::stringify under a value
// form of the text an empty array, cbor::encode under it an array head of 0
// with nothing after it, with no view a head of 8 with nothing after it).
// Since DESIGN 1571 core refuses such a range at compile time, its message
// naming the type: what a walk would be given cannot be run, so the test is
// the concept the refusal asks, both ways (a range over a forward iterator
// of the program's, siter above, is taken)
namespace node_copies {
    struct text_stream {
        const std::vector<std::string>* texts = nullptr;
        size_t at = 0;
    };

    struct input_iter {
        using iterator_concept = std::input_iterator_tag;
        using iterator_category = std::input_iterator_tag;
        using value_type = std::string;
        using difference_type = std::ptrdiff_t;
        using pointer = const std::string*;
        using reference = const std::string&;

        text_stream* s = nullptr;   // null: the end

        input_iter() = default;
        explicit input_iter(text_stream* t) : s(t) {
        }
        // what core's reading forms ask of a range's iterator (never run here)
        template<class M>
        input_iter(std::move_iterator<M>) {
        }

        const std::string& operator*() const {
            ++ic.reads;
            return (*s->texts)[s->at];
        }

        input_iter& operator++() {
            ++ic.steps;
            ++s->at;
            return *this;
        }

        void operator++(int) {
            ++*this;
        }

        bool done() const noexcept {
            return !s || s->at >= s->texts->size();
        }

        friend bool operator==(const input_iter& a, const input_iter& b) noexcept {
            return a.done() == b.done();
        }
    };

    static_assert(std::input_iterator<input_iter> && !std::forward_iterator<input_iter>);

    static_assert(!sgcl::detail::MultiPassSequence<sgcl::range<input_iter>>, "a range over a single-pass iterator is refused");
    static_assert(sgcl::detail::MultiPassSequence<sgcl::range<siter>>, "a range over a forward iterator is taken");
    static_assert(sgcl::detail::MultiPassSequence<sgcl::vector<std::string>>);
    static_assert(sgcl::detail::MultiPassSequence<int64_t>, "the refusal names the kind: a type that is no sequence passes");
}

TEST(NodeCopiesLibraryRange, ASinglePassIteratorIsRefusedAtCompileTime) {
    // the properties are the static_asserts above; a range over a forward
    // iterator is still written whole (TheProgramsIteratorRunsAsWithNoView)
    using namespace node_copies;
    EXPECT_FALSE(sgcl::detail::MultiPassSequence<sgcl::range<input_iter>>);
    EXPECT_TRUE(sgcl::detail::MultiPassSequence<sgcl::range<siter>>);
}
