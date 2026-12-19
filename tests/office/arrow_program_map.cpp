//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A typed batch of records holding a program's own map of text keys and
// plain values, whose size() says one entry while its iteration gives forty
// (its size() and iterator are the program's code, RULES pitfall 35). The
// writer reads such a map through core's gathering by places
// (EntryOrder::sorted_plain, package 1511), which sized its room from size()
// and wrote every entry the iterator gave into it, past the frame's 16
// slots (review of DESIGN 1550, D1). Every entry is written once, in the
// keys' order.
#include <tests/office/common.h>

#include <cstdio>
#include <functional>
#include <map>
#include <string>
#include <utility>

using namespace sgcl;

namespace office_arrow_program_map_test {
    template<bool Lies>
    struct program_map {
        using key_type = std::string;
        using mapped_type = int64_t;
        using value_type = std::pair<const std::string, int64_t>;
        using iterator = std::map<std::string, int64_t, std::greater<>>::iterator;
        using const_iterator = std::map<std::string, int64_t, std::greater<>>::const_iterator;

        std::map<std::string, int64_t, std::greater<>> m;   // iterated in reverse: the order is the writer's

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
            return Lies ? 1 : m.size();   // the lying one says one entry, gives forty
        }
        int64_t& operator[](const std::string& k) {
            return m[k];
        }
    };

    template<bool Lies>
    struct row {
        program_map<Lies> counts;

        void describe(field_list& f) {
            f.add("counts", counts);
        }
    };
}

using namespace office_arrow_program_map_test;

namespace {
    template<bool Lies>
    void forty_in_key_order() {
        sgcl::vector<row<Lies>> rows(1);
        std::string expected = "{";
        for (int i = 0; i < 40; ++i) {
            char k[8];
            std::snprintf(k, sizeof k, "k%02d", i);
            rows[0].counts[k] = i;
            char e[24];
            std::snprintf(e, sizeof e, "%s\"%s\":%d", i ? "," : "", k, i);
            expected += e;
        }
        expected += "}";
        auto b = office::record_batch::of(rows);
        ASSERT_TRUE(b) << b.error().message();
        ASSERT_EQ(b->column_count(), 1u);
        EXPECT_EQ(b->schema()[0].type, office::arrow_type::map);
        EXPECT_EQ(b->column(0)->to_json(0)->to_string(), expected);
    }
}

// The control: the same map with a truthful size()
TEST(OfficeArrowProgramMap, TruthfulSizeTextKeys) {
    forty_in_key_order<false>();
}

TEST(OfficeArrowProgramMap, LyingSizeTextKeys) {
    forty_in_key_order<true>();
}
