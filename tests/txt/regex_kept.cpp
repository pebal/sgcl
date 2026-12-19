//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// txt::regex: the program a compiled regex keeps (DESIGN 1378), in managed
// memory: what a regex let go of leaves in plain memory, and the program read
// after a collection at its boundaries. Through the public API alone, so that
// the tests also build over the code before the change (the old-code check)
#include <sgcl/core/collector.h>
#include <sgcl/txt/regex.h>
#include <tests/common/memory_meter.h>
#include <tests/types.h>

#include <stdexcept>
#include <string>
#include <string_view>

using namespace sgcl;

namespace {
    string of(std::string_view s) {
        return string(s.data(), s.size());
    }
}

// What a regex let go of keeps until the collector takes its state (DESIGN
// 1378, RULES 3.2): its program is managed memory, which the collector's
// trigger counts, and the compiler's working program, plain, is the
// compile's own and freed by it. The unit is one regex compiled and let go
// of, with no collection between; the plain memory the loop allocates on
// this thread and does not free (the peak; what a sweep frees on the
// collector's thread stays counted here) is bounded per regex. A regex
// holds none; the bound is the engine's, as for the readers let go of
// (tests/encoding/token_handles.cpp, reader_bound): the heads of the pages
// the managed programs take are kept in slabs of 64 KiB of plain memory,
// made on the thread that needs a new page as the heap grows, 4 096 B a
// regex leaving room for three slabs over the 48 regexes the run of 4n
// adds, and the growth's ratio counting amounts below four slabs (256 KiB)
// as that much. Allocated: a compile of (?:a{1000}){19} (18 bytes, 19 003
// instructions) writes its working program, 19 003 x 16 = 304 048 bytes,
// the first-bytes walk's mark a byte an instruction (19 003) and its stack,
// and the tree's few nodes and counts: 330 000, so 340 000 a regex; "a" a
// few hundred bytes. At 722e5efc8 the program a regex keeps was that plain
// working program, freed by the sweep alone: the peak grew by 304 KB a
// regex, and this test fails there (the figures in the progress file). The
// control is the same loop of "a", whose program is a few instructions
namespace {
    struct LetGoRegexes {
        string pattern;
        size_t count;
    };

    size_t compile_and_let_go(const LetGoRegexes& g) {
        size_t ok = 0;
        for (size_t i = 0; i < g.count; ++i) {
            auto re = txt::regex::compile(g.pattern);
            ok += re ? re->program_size() : 0;
        }
        return ok;
    }

    memory_linearity::Options let_go_bound(size_t allocated) {
        return memory_linearity::Options{.n = 16, .peak_per_unit = 4096, .allocated_per_unit = double(allocated),
                                         .which = memory_linearity::memory::unmanaged, .resolution = size_t(256) << 10};
    }
}

TEST(Regex_Tests, ARegexLetGoOfKeepsNoPlainMemory) {
    EXPECT_MEMORY_LINEAR([](size_t n) { return LetGoRegexes{of("(?:a{1000}){19}"), n}; }, compile_and_let_go,
                         let_go_bound(340000));
    EXPECT_MEMORY_LINEAR([](size_t n) { return LetGoRegexes{of("a"), n}; }, compile_and_let_go, let_go_bound(4096));
}

// The program a regex keeps, at its boundaries, read after a collection that
// keeps the regex (its blocks are managed, held by the state alone): the
// ceiling, 20 000 instructions; the empty pattern (three instructions, no
// class, no name, no required run: no block but the instructions'); a
// literal read by the compiler and compiled again where the program runs,
// with a class reaching past ASCII (its items in the program's block), a
// group name and a required run; a pattern of many classes, each with its
// own items; a copy, a moved-from regex (the same handle) and an empty one,
// as regex's page says
TEST(Regex_Tests, AKeptProgramReadsTheSameAfterACollection) {
    const auto ceiling = txt::regex::compile(of("(?:a{1000}){19}a{997}"));
    ASSERT_TRUE(ceiling);
    EXPECT_EQ(ceiling->program_size(), 20000u);
    const auto empty = txt::regex::compile(of(""));
    ASSERT_TRUE(empty);
    EXPECT_EQ(empty->program_size(), 3u);
    const txt::regex literal("(?<w>\\p{Greek}+)-kot");
    std::string classes_text;
    for (int i = 0; i < 300; ++i) {
        char32_t c = char32_t(0x100 + i);
        classes_text += "[";
        classes_text += char(0xC0 | (c >> 6));
        classes_text += char(0x80 | (c & 0x3F));
        classes_text += "x]";
    }
    const auto many = txt::regex::compile(of(classes_text));
    ASSERT_TRUE(many);
    txt::regex moved = literal;
    txt::regex moved_to = std::move(moved);
    sgcl::collector::force_collect(true);
    sgcl::collector::force_collect(true);

    const string as(std::string(19997, 'a'));
    EXPECT_TRUE(ceiling->full_match(as));
    EXPECT_FALSE(ceiling->full_match(string(std::string(19996, 'a'))));
    EXPECT_TRUE(empty->full_match(of("")));
    EXPECT_TRUE(empty->contains(of("x")));
    EXPECT_EQ(empty->count(of("ab")), 3u);
    const string greek = of("to αβγ-kot");
    auto m = literal.find(greek);
    ASSERT_TRUE(m);
    EXPECT_EQ(m->text().as_string_view(), "αβγ-kot");
    ASSERT_TRUE(m->group("w"));
    EXPECT_EQ(m->group("w")->as_string_view(), "αβγ");
    ASSERT_TRUE(literal.group_index("w"));
    EXPECT_EQ(*literal.group_index("w"), 1u);
    EXPECT_FALSE(literal.contains(of("αβγ-ko")));   // the required run "-kot" missing
    std::string hits;
    for (int i = 0; i < 300; ++i) {
        char32_t c = char32_t(0x100 + i);
        hits += char(0xC0 | (c >> 6));
        hits += char(0x80 | (c & 0x3F));
    }
    EXPECT_TRUE(many->full_match(of(hits)));
    hits += "y";
    EXPECT_FALSE(many->full_match(of(hits)));
    // a moved-from regex is the same handle (a move of the word is a copy)
    EXPECT_TRUE(moved == moved_to);
    EXPECT_TRUE(moved.find(greek));
    EXPECT_TRUE(moved_to.find(greek));
    const txt::regex none;
    EXPECT_FALSE(bool(none));
    EXPECT_THROW((void)none.program_size(), std::logic_error);
    EXPECT_THROW((void)none.contains(of("a")), std::logic_error);
}
