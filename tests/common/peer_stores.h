//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The tables of peer stores (package 1270, DESIGN 1270): one table a module,
// tests/<module>/peer_stores.cpp, a row for every store rules_lint G6 lists
// in the module (a container of a state that a function of the library
// grows), and tests/tools/peer_stores_test.py holding the two together: a
// G6 row with no row here, or a row here naming no G6 row, fails it.
//
//     const peer_stores::row Rows[] = {
//         {"sgcl::compress::detail::XzReaderState::_records", peer_stores::source::input,
//          peer_stores::grows::one_store, "one record a block, a block 12 B of input or more",
//          "one input, one reader", {&xz_records}, {}},
//     };
//     PEER_STORES_TABLE(PeerStores_Compress, Rows)
//
// A row says where the store's units come from:
//   - peer: a peer's requests over time (a server's, a client's, a session's
//     state). Its check fills it from the peer's side at n and at 4n units:
//     its size against the stated bound, the bytes kept per unit, the work of
//     one operation, and with two peers one peer's share of the bound;
//   - input: one input the library reads (an archive's header, a pattern, a
//     terminal's lines). Its check reads inputs of n and 4n units: the store
//     against the bound the input gives it, the work and the bytes per unit;
//     the share is the input's own (one reader);
//   - format: one input, bounded by a field of the format (a two-bit count):
//     no input makes more, so there is no n against 4n to read;
//   - program: the program's own calls fill it (a writer's records, a
//     command's pipes, the simulation's disk): no peer reaches it unless the
//     program passes a peer's data on, which its own limits bound;
// and `bound` names the bound and where it stands.
//
// A row also says which dimension its units grow (`grows`): one store's
// size (a set of n members, a sheet of n merged cells), the number of
// stores (n sets of one member each), or both. A peer or input row has a
// check for each dimension it names, which grows that one at n and at 4n:
// `one` fills ONE store to n units, `many` makes n stores; a check that
// grows the other dimension cannot fail for the store's own growth. A
// store whose size the format or the library holds to a small constant
// (four filters a block) grows in the number of stores alone. A row of a
// store that
// misses its bound, its share or grows its work faster than n log n names
// the defect in `known` (file:line, the figures at n and at 4n): its check
// still runs and must still see the failure, so the table passes today,
// fails on a new store or a new failure, and fails when a fix lands until
// the row drops its mark.
//
// The checks count, never time (RULES 7 "Under load"): the work through
// linearity::measure (instructions retired, the whole process's), the bytes
// through memory_linearity::measure (managed bytes in Debug builds only: a
// Release run checks the work and the bound and reports the bytes as not
// measured).
#pragma once

#include <tests/common/linearity.h>
#include <tests/common/memory_meter.h>

#include <gtest/gtest.h>

#include <cctype>
#include <cstdio>
#include <string>
#include <vector>

namespace peer_stores {
    enum class source {
        peer,
        input,
        format,
        program,
    };

    // The dimension a peer or an input grows
    enum class grows {
        one_store,   // one store's size: n units in one store
        stores,      // the number of stores: n stores, each a few units
        both,
    };

    struct row;

    // A check of one dimension, and the known failure it must still see
    struct check_of {
        void (*check)(const row&) = nullptr;   // nullptr: the dimension is not grown (or a format or program row)
        const char* known = nullptr;           // a known failure: the defect, its figures at n and 4n; or nullptr
    };

    struct row {
        const char* store;            // the G6 row: the field's qualified name
        source from;
        grows dimension;
        const char* bound;            // the bound and where it stands
        const char* share;            // one client's share of it, or why none applies
        check_of one;                 // ONE store filled to n and 4n units
        check_of many;                // n and 4n stores
        const char* known = nullptr;  // set by run(): the known failure of the check that runs
    };

    inline const char* name_of(grows g) {
        switch (g) {
            case grows::one_store: return "one store's size";
            case grows::stores: return "the number of stores";
            default: return "both";
        }
    }

    inline const char* name_of(source s) {
        switch (s) {
            case source::peer: return "peer";
            case source::input: return "input";
            case source::format: return "format";
            default: return "program";
        }
    }

    // The work of f over gen(n) grows no faster than linearly (factor 4: at
    // most 6 times), or, for a known failure, still does
    template<class Gen, class F>
    void work(const row& r, Gen gen, F f, linearity::Options o = {}) {
        const linearity::Result res = linearity::measure(gen, f, o);
        linearity::report(res.describe());
        if (r.known) {
            EXPECT_FALSE(res.linear) << r.store << ": the known failure is gone (" << r.known
                                     << "); drop the row's mark: " << res.describe();
        } else {
            EXPECT_TRUE(res.linear) << r.store << ": " << res.describe();
        }
    }

    // The bytes f keeps for gen(n) grow linearly, each unit within the
    // row's bytes; a build that does not count managed memory says so and
    // checks nothing (RULES 7: memory per unit in Debug)
    template<class Gen, class F>
    void memory(const row& r, Gen gen, F f, memory_linearity::Options o) {
        const memory_linearity::Result res = memory_linearity::measure(gen, f, o);
        if (!res.skipped) {
            // the figures a bound is derived from (RULES 7, "Memory per unit")
            std::printf("[peer_stores] %s: %s\n", r.store, res.describe().c_str());
        }
        if (res.skipped) {
            std::printf("[peer_stores] %s: bytes not measured: %s\n", r.store, res.reason.c_str());
            return;
        }
        if (r.known) {
            EXPECT_FALSE(res.ok) << r.store << ": the known failure is gone (" << r.known << "): " << res.describe();
        } else {
            EXPECT_TRUE(res.ok) << r.store << ": " << res.describe();
        }
    }

    // A gtest name of a store: its letters and digits
    inline std::string test_name(const row& r) {
        std::string s;
        for (const char* p = r.store; *p; ++p) {
            s += std::isalnum(static_cast<unsigned char>(*p)) ? *p : '_';
        }
        return s;
    }

    // A row is whole: a store, a bound, a share; a check where the units
    // come from outside, none where they do not
    inline void run(const row& r) {
        ASSERT_NE(r.store, nullptr);
        ASSERT_TRUE(r.bound && *r.bound) << r.store << ": a store without a stated bound is a defect by itself";
        ASSERT_TRUE(r.share && *r.share) << r.store << ": a row says one client's share, or why none applies";
        if (r.from == source::peer || r.from == source::input) {
            // a check for each dimension the row names, and none for a dimension it does not
            const bool one = r.dimension != grows::stores;
            const bool many = r.dimension != grows::one_store;
            ASSERT_EQ(r.one.check != nullptr, one)
                << r.store << ": a store grown in " << name_of(r.dimension) << " has a check filling one store: " << one;
            ASSERT_EQ(r.many.check != nullptr, many)
                << r.store << ": a store grown in " << name_of(r.dimension) << " has a check of n stores: " << many;
            ASSERT_TRUE(!r.one.known || one) << r.store << ": a known failure of a dimension not checked";
            ASSERT_TRUE(!r.many.known || many) << r.store << ": a known failure of a dimension not checked";
            if (one) {
                row c = r;
                c.known = r.one.known;
                std::printf("[peer_stores] %s: one store at n and 4n\n", r.store);
                r.one.check(c);
            }
            if (many) {
                row c = r;
                c.known = r.many.known;
                std::printf("[peer_stores] %s: n and 4n stores\n", r.store);
                r.many.check(c);
            }
        } else {
            EXPECT_TRUE(!r.one.check && !r.many.check) << r.store << ": a " << name_of(r.from) << " row has no check";
            EXPECT_TRUE(!r.one.known && !r.many.known) << r.store << ": a " << name_of(r.from) << " row has no check to see a failure";
        }
    }
}

// One test a row, named after the store
#define PEER_STORES_TABLE(Suite, Rows)                                                          \
    class Suite : public ::testing::TestWithParam<const ::peer_stores::row*> {};                \
    TEST_P(Suite, Row) {                                                                        \
        ::peer_stores::run(*GetParam());                                                        \
    }                                                                                           \
    INSTANTIATE_TEST_SUITE_P(Table, Suite,                                                      \
                             ::testing::ValuesIn([] {                                           \
                                 std::vector<const ::peer_stores::row*> v;                      \
                                 for (const auto& r : Rows) v.push_back(&r);                    \
                                 return v;                                                      \
                             }()),                                                              \
                             [](const ::testing::TestParamInfo<const ::peer_stores::row*>& i) { \
                                 return ::peer_stores::test_name(*i.param);                     \
                             })
