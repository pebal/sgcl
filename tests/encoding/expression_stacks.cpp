//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The expression languages of the encodings as code over stacks of their
// own (DESIGN 545, 546, 549; batch B3): XPath, JSONPath and I-Regexp are
// parsed by a shunting-yard or a loop over explicit stacks into code in
// reverse Polish notation, and run by a loop over a stack of values, the
// nesting of a predicate's path inside a predicate through a stack of
// frames of the run's own. Each test runs on a thread of 128 KB (musl's
// default; small_stack makes it larger under a sanitizer, as its frames
// are), and each ended the process with a stack overflow before: the parser
// recursed for each level of parentheses, predicates and filters and
// refused past 256 or 128 of them, and the evaluator walked a tree of the
// expression by recursion with no bound at all — a or a or ..., 1+1+...,
// a|a|... a frame for each operand. The answers are derived by hand (in
// each test's comment).
#include <tests/encoding/common.h>
#include <tests/common/memory_meter.h>
#include <tests/common/plain_per_object.h>
#include <tests/common/small_stack.h>

#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

using namespace sgcl::encoding;
using namespace enc_test;
using small_stack::on_stack;

namespace {
    constexpr size_t Stack = 128 * 1024;

    xml document(std::string_view text) {
        return xml::parse(string(text)).value();
    }

    // n copies of `item` joined by `between`
    std::string joined(const std::string& item, const std::string& between, size_t n) {
        std::string s;
        s.reserve((item.size() + between.size()) * n);
        for (size_t i = 0; i < n; ++i) {
            if (i) {
                s += between;
            }
            s += item;
        }
        return s;
    }

    // `open` n times, `middle`, `close` n times
    std::string nested(const std::string& open, const std::string& middle, const std::string& close, size_t n) {
        std::string s;
        s.reserve((open.size() + close.size()) * n + middle.size());
        for (size_t i = 0; i < n; ++i) {
            s += open;
        }
        s += middle;
        for (size_t i = 0; i < n; ++i) {
            s += close;
        }
        return s;
    }
}

// ---------------------------------------------------------------- XPath

// Chains of 100 000 operands: the tree of the old parser was left-deep,
// its evaluation a frame for each operand. Over <a/> (the root's child a):
// a is a node-set of one node, b none
TEST(ExpressionStacks, XPathChainsOf100000Operands) {
    const size_t n = 100000;
    on_stack([&] {
        const xml t = document("<a/>");
        // or: true at the first operand; true only at the last; and: false at the last
        EXPECT_TRUE(xpath(string(joined("a", " or ", n))).boolean_of(t));
        EXPECT_TRUE(xpath(string(joined("b", " or ", n - 1) + " or a")).boolean_of(t));
        EXPECT_FALSE(xpath(string(joined("a", " and ", n - 1) + " and b")).boolean_of(t));
        EXPECT_TRUE(xpath(string(joined("a", " and ", n))).boolean_of(t));
        // 1+1+...: n
        EXPECT_EQ(xpath(string(joined("1", "+", n))).number_of(t), double(n));
        // 1-1-...: left to right, 1 - (n - 1)
        EXPECT_EQ(xpath(string(joined("1", " - ", n))).number_of(t), 1.0 - double(n - 1));
        // a|a|...: the one node
        auto u = xpath(string(joined("a", "|", n))).select(t);
        ASSERT_EQ(u.size(), 1u);
        EXPECT_EQ(u[0], t);
        // comparisons in a chain: ((true() = true()) = true()) ... stays true
        EXPECT_TRUE(xpath(string(joined("true()", " = ", n))).boolean_of(t));
    }, Stack);
}

// 10 000 parentheses one in another, and a right-deep sum 10 000 deep whose
// operands wait on the stack of values: 1, and 10 000
TEST(ExpressionStacks, XPathParenthesesTenThousandDeep) {
    const size_t n = 10000;
    on_stack([&] {
        const xml t = document("<a/>");
        EXPECT_EQ(xpath(string(nested("(", "1", ")", n))).number_of(t), 1.0);
        EXPECT_EQ(xpath(string(nested("1+(", "1", ")", n))).number_of(t), double(n + 1));
        EXPECT_EQ(xpath(string(nested("-(", "1", ")", n))).number_of(t), 1.0);   // an even number of '-'
        EXPECT_EQ(xpath(string("count(" + nested("(", "a", ")", n) + ")")).number_of(t), 1.0);
        // an error at its place inside them: the token after the operand
        auto bad = xpath::parse(string(nested("(", "1 2", ")", n)));
        ASSERT_FALSE(bad);
        EXPECT_EQ(bad.error().code(), errc::syntax);
        EXPECT_EQ(bad.error().offset(), n + 2);
        auto cut = xpath::parse(string(std::string(n, '(') + "1"));
        ASSERT_FALSE(cut);
        EXPECT_EQ(cut.error().code(), errc::unexpected_end);
    }, Stack);
}

// Predicates 10 000 deep, each run for the node the one around it is at:
// the evaluation as deep as the expression. /* is the element a; its
// self::* is a again, so each level's predicate is true down to the
// innermost one: self::* keeps a, self::b does not
TEST(ExpressionStacks, XPathPredicatesTenThousandDeep) {
    const size_t n = 10000;
    on_stack([&] {
        const xml t = document("<a/>");
        // a path as a predicate: whether it has a node
        EXPECT_EQ(xpath(string("/*[" + nested("self::*[", "self::*", "]", n - 1) + "]")).select(t).size(), 1u);
        EXPECT_EQ(xpath(string("/*[" + nested("self::*[", "self::b", "]", n - 1) + "]")).select(t).size(), 0u);
        // a value of the path compared: count(...) = 1 at each level
        EXPECT_EQ(xpath(string("/*[" + nested("count(self::*[", "self::*", "]) = 1", n - 1) + "]")).select(t).size(), 1u);
        // positions: [1] at each level keeps a
        EXPECT_EQ(xpath(string("/*[" + nested("self::*[1][", "self::*", "]", n - 1) + "]")).select(t).size(), 1u);
        // a filter's predicates: (/*)[(/*)[...]]
        EXPECT_EQ(xpath(string(nested("(/*)[", "/*", "]", n))).select(t).size(), 1u);
    }, Stack);
}

// ---------------------------------------------------------------- JSONPath

// Filters 10 000 deep over arrays 10 001 deep (A1 = [], A(k) = [A(k-1)]).
// F1 = @ holds for any node, F(m) = @[?F(m-1)] for a node with a child that
// F(m-1) holds for: for A(k) when k >= m. $[?F(m)] over A(k) selects the
// root's child A(k-1) when k - 1 >= m: one node for k = 10 001, none for
// k = 10 000; the run goes down the whole depth either way
TEST(ExpressionStacks, JsonPathFiltersTenThousandDeep) {
    const size_t m = 10000;
    json::options o;
    o.max_depth = uint32_t(m + 2);
    const json deep = json::parse(string(std::string(m + 1, '[') + std::string(m + 1, ']')), o).value();
    const json shallower = json::parse(string(std::string(m, '[') + std::string(m, ']')), o).value();
    const std::string query = "$[?" + nested("@[?", "@", "]", m - 1) + "]";
    on_stack([&] {
        auto q = json_path::parse(string(query));
        ASSERT_TRUE(q) << q.error().message();
        auto one = q->nodes(deep);
        ASSERT_EQ(one.size(), 1u);
        EXPECT_EQ(one[0].path, string("$[0]"));
        EXPECT_EQ(q->select(shallower).size(), 0u);
        // within a bound of the nodes: each level's query selects one node
        json_path::options few;
        few.max_nodes = 100;
        auto over = q->select(deep, few);
        ASSERT_FALSE(over);
        EXPECT_EQ(over.error().code(), errc::limit_exceeded);
    }, Stack);
}

// Parentheses, negations and functions 10 000 deep, chains of 100 000
// operands of && and ||, over {"a": 1}: @.a exists, @.b does not
TEST(ExpressionStacks, JsonPathParenthesesAndChains) {
    const size_t n = 10000;
    const json v = json::parse(string(R"([{"a": 1}, {"b": 2}])")).value();
    on_stack([&] {
        auto count = [&](const std::string& filter) -> size_t {
            auto q = json_path::parse(string("$[?" + filter + "]"));
            EXPECT_TRUE(q) << q.error().message();
            return q ? q->select(v).size() : size_t(-1);
        };
        EXPECT_EQ(count(nested("(", "@.a", ")", n)), 1u);
        EXPECT_EQ(count(nested("!(", "@.a", ")", n)), 1u);       // an even number of '!': @.a
        EXPECT_EQ(count(nested("!(", "@.a", ")", n - 1)), 1u);   // an odd one: !@.a, the second element
        EXPECT_EQ(count(nested("(@.b || ", "@.a", ")", n)), 2u);   // @.b || @.a: both
        EXPECT_EQ(count(nested("length(", "@.a", ")", n) + " == 1"), 0u);   // length(1) is Nothing
        EXPECT_EQ(count(joined("@.a", " || ", 100000)), 1u);
        EXPECT_EQ(count(joined("@.b", " || ", 100000) + " || @.a"), 2u);
        EXPECT_EQ(count(joined("@.a", " && ", 100000)), 1u);
        EXPECT_EQ(count(joined("@.a", " && ", 100000) + " && @.b"), 0u);
        EXPECT_EQ(count(joined("@.a && @.b", " || ", 50000)), 0u);
        // an error at its place inside them
        auto bad = json_path::parse(string("$[?" + nested("(", "@.a @", ")", n) + "]"));
        ASSERT_FALSE(bad);
        EXPECT_EQ(bad.error().offset(), 3 + n + 4);   // the '@' where ')' is expected
    }, Stack);
}

// ---------------------------------------------------------------- I-Regexp

// The translation of I-Regexp is a loop over the pattern, a count of the
// groups open, so that 10 000 groups one in another cost no stack. A
// pattern of more than 64 is refused (and matches nothing) as before: not
// the translation's bound but txt::regex's, which reads a pattern by
// recursion and on a thread of 128 KB overflows at about 64 groups in
// Debug (MaxGroups, until batch B4). The old translation recursed, so a
// refusal there needed 65 frames of its own
TEST(ExpressionStacks, IRegexpGroupsTenThousandDeep) {
    const size_t n = 10000;
    on_stack([&] {
        // IRegexp keeps a view of its pattern: each pattern named
        const std::string groups = nested("(", "a", ")", n);
        EXPECT_FALSE(encoding::detail::IRegexp(groups).translate());
        const std::string alternatives = nested("(b|", "a", ")*", n);
        EXPECT_FALSE(encoding::detail::IRegexp(alternatives).translate());
        const std::string most = nested("(b|", "a", ")*", 64);
        auto a = encoding::detail::IRegexp(most).translate();
        ASSERT_TRUE(a);
        EXPECT_EQ(*a, nested("(?:b|", "a", ")*", 64));
        const std::string past = nested("(", "a", ")", 65);
        EXPECT_FALSE(encoding::detail::IRegexp(past).translate());
        // one after another, each closed: no depth
        const std::string flat = joined("(a)", "", n);
        auto f = encoding::detail::IRegexp(flat).translate();
        ASSERT_TRUE(f);
        EXPECT_EQ(*f, joined("(?:a)", "", n));
        const std::string open = std::string(n, '(') + "a";
        EXPECT_FALSE(encoding::detail::IRegexp(open).translate());
        const std::string closed = "a" + std::string(n, ')');
        EXPECT_FALSE(encoding::detail::IRegexp(closed).translate());
        const json v = json::parse(string(R"(["a", "b"])")).value();
        auto q = json_path::parse(string("$[?match(@, '" + groups + "')]"));
        ASSERT_TRUE(q);
        EXPECT_EQ(q->select(v).size(), 0u);
    }, Stack);
    // 64 groups compiled by txt::regex and matched (on the main thread: its
    // recursion, not this one's, passes 128 KB in Debug)
    const json v = json::parse(string(R"(["a", "b"])")).value();
    auto q64 = json_path::parse(string("$[?match(@, '" + nested("(", "a", ")", 64) + "')]"));
    ASSERT_TRUE(q64);
    EXPECT_EQ(q64->select(v).size(), 1u);
}

// ---------------------------------------------------------------- memory per level

// What the limits of 256 and 128 levels hid: the memory a level of nesting
// takes while the expression is compiled, and while it runs (predicates over
// <a/>, filters over arrays as deep). Measured by the memory meter
// (tests/common/memory_meter.h, DESIGN 556): the bytes the call allocates on
// its thread, unmanaged (operator new) and managed (the engine's Debug
// counter), at n levels and at 4n, a level's cost the difference over the 3n
// levels between, so that what does not grow with the depth cancels. The
// text, the document and, for a run, the compiled expression are made before
// the measurement. Managed memory is counted in Debug builds only: in Release
// the tests are skipped (the meter says why); under ASan and TSan only the
// growth is checked (redzones, exact requests); UBSan, GCC's or Clang's,
// changes no allocation, and the bounds hold there as in Debug.
//
// Each bound is the sum of what a level holds, from the layouts (the sizes
// in each comment: the parsers' and the runs' frames, private, by their
// fields; the compiled lists' entries by sizeof below), and the allocator's
// rounding over the 3n levels (Rounding). The parse reserves each of its
// stacks for its own kind's levels, counted in its first pass over the text
// (DESIGN 554): a level of parentheses allocates its mark alone. The runs
// make room for their frames at once for the depth of predicates or
// filters (doubled, a deep run took 8% more time). Each bound is also at
// most what the pages promise as resident (xpath/parse.md, json_path/parse.md, the
// READMEs' How it works: 24 bytes a level of XPath's parentheses, 48 of
// JSONPath's, 160 a predicate or a filter while it compiles, 384 a level
// while it runs): what is allocated bounds what is resident, so the check
// holds the pages' numbers too (static_assert next to each bound).
namespace {
    // A run's input: the compiled expression and what it runs over
    struct XPathRun {
        xml tree;
        xpath expression;
    };

    struct JsonPathRun {
        json value;
        json_path query;
    };

    // The allocator's rounding over the 3n levels between the measurements,
    // for each block that grows with the depth: one past 127 KB at the
    // larger depth is whole 16 KB pages (macOS; 4 KB on glibc, whose mmap
    // threshold is 128 KB), a smaller one its size class, within 4 KB; a
    // managed buffer past a page whole 8 KB pages (the engine's large objects)
    constexpr double Rounding(size_t n, unsigned large, unsigned small, unsigned managed = 0) {
        return (large * 16384.0 + small * 4096.0 + managed * 8192.0) / (3.0 * double(n));
    }

    // The engine's page-header block (64 KB), taken on the calling thread
    // when the query's managed copy (json_path::parse keeps its text) needs
    // a new page while the collector is behind: under load, once in a
    // measurement, over the 3n units between them (fix-jsonpath-reserve
    // review: 19 against 20 allocations beside burners). Not the parse's
    constexpr double Slab(size_t n) {
        return 65536.0 / (3.0 * double(n));
    }

    namespace enc_detail = sgcl::encoding::detail;

    // The room a managed vector made at once for n elements has: n rounded
    // up to the allocator's size class, or to whole pages (sgcl::vector's
    // reserve); a list that grew to n has more (DESIGN 886: the lists are
    // managed)
    template<class T>
    size_t room_for(size_t n) {
        sgcl::vector<T> v;
        v.reserve(n);
        return v.capacity();
    }

    // Every list of the compiled query exactly its room: the count over the
    // text (the parse's first pass) made each at its use, and none grew
    void expect_exact_room(const std::string& q) {
        auto d = sgcl::make_tracked<enc_detail::JsonPathData>();
        enc_detail::JsonPathParser p(q, *d);
        sgcl::encoding::error failed;
        ASSERT_TRUE(p.parse(failed)) << q.substr(0, 80);
        EXPECT_EQ(d->queries.capacity(), room_for<enc_detail::JpQuery>(d->queries.size()));
        EXPECT_EQ(d->segments.capacity(), room_for<enc_detail::JpSegment>(d->segments.size()));
        EXPECT_EQ(d->selectors.capacity(), room_for<enc_detail::JpSelector>(d->selectors.size()));
        EXPECT_EQ(d->slices.capacity(), room_for<enc_detail::JpSlice>(d->slices.size()));
        EXPECT_EQ(d->code.capacity(), room_for<enc_detail::JpCode>(d->code.size()));
        EXPECT_EQ(d->fragments.capacity(), room_for<enc_detail::JpFragment>(d->fragments.size()));
    }

    // What the compiled query's managed lists hold past their elements per
    // level over the 3n levels between the measurements (DESIGN 886: the
    // lists are managed, each in the room room_for gives, its size class or
    // whole 64 KiB pages past a page), from the lists the parse makes of the
    // query at n and at 4n levels
    double json_path_room(const std::string& at_n, const std::string& at_4n, size_t n) {
        auto past = [](const std::string& q) {
            auto d = sgcl::make_tracked<enc_detail::JsonPathData>();
            enc_detail::JsonPathParser p(q, *d);
            sgcl::encoding::error failed;
            EXPECT_TRUE(p.parse(failed)) << q.substr(0, 80);
            auto room = [](const auto& v) { return double((v.capacity() - v.size()) * sizeof(*v.data())); };
            return room(d->queries) + room(d->segments) + room(d->selectors) + room(d->slices) + room(d->code) + room(d->fragments);
        };
        return (past(at_4n) - past(at_n)) / (3.0 * double(n));
    }

    static_assert(sizeof(enc_detail::XpCode) == 8 && sizeof(enc_detail::XpFragment) == 20 && sizeof(enc_detail::XpPath) == 12
                  && sizeof(enc_detail::XpStep) == 40, "the XPath layouts the bounds below sum");
    static_assert(sizeof(enc_detail::JpQuery) == 12 && sizeof(enc_detail::JpSegment) == 12 && sizeof(enc_detail::JpSelector) == 16
                  && sizeof(enc_detail::JpFragment) == 8 && sizeof(enc_detail::JpCode) == 8, "the JSONPath layouts the bounds below sum");
    static_assert(sizeof(enc_detail::JpNode) == 48 && sizeof(enc_detail::JpValue) == 40, "the JSONPath run's layouts the bound below sums");
}

// (((...1...))): a level is its mark on the operators' stack, 8 bytes (Op:
// a place in 48 bits, the code and the precedence); nothing compiled. One
// block grows with the depth (80 KB at 10 000 levels). Measured at 2 500 and
// 10 000 levels: 8.2 B allocated a level (peak the same); 75.2 when the
// parse reserved every stack for the depth.
TEST(ExpressionStacks, XPathParenthesesMemoryALevel) {
    constexpr size_t n = 2500;
    constexpr double Level = 8 + Rounding(n, 0, 1);
    static_assert(Level <= 24, "xpath/parse.md: at most 24 bytes a level of parentheses");
    auto gen = [](size_t k) { return string(nested("(", "1", ")", k)); };
    EXPECT_MEMORY_LINEAR(gen, [](const string& e) { return xpath::parse(e).has_value(); },
                         memory_linearity::Options{.n = n, .peak_per_unit = Level, .allocated_per_unit = Level});
}

// $[?(((...@...)))]: a level is a group's frame, 20 bytes (GroupFrame: its
// conjunctions' and disjunctions' marks and its place), and its kind, 1.
// Two blocks grow (200 KB and 10 KB at 10 000 levels). Measured at 2 500 and
// 10 000 levels: 20.7 B allocated a level (peak the same); 93.8 before.
TEST(ExpressionStacks, JsonPathParenthesesMemoryALevel) {
    constexpr size_t n = 2500;
    constexpr double Level = 20 + 1 + Rounding(n, 1, 1);
    static_assert(Level <= 48, "json_path/parse.md: at most 48 bytes a level of parentheses");
    auto gen = [](size_t k) { return string("$[?" + nested("(", "@", ")", k) + "]"); };
    EXPECT_MEMORY_LINEAR(gen, [](const string& q) { return json_path::parse(q).has_value(); },
                         memory_linearity::Options{.n = n, .peak_per_unit = Level, .allocated_per_unit = Level});
}

// /*[self::*[...self::*...]]: a level is, while it compiles, the predicate's
// mark (8), the step's PathExpr frame (PathFrame, 24) and its kind (1), and,
// compiled, a step (XpStep), a path (XpPath), a predicate's fragment
// (XpFragment) and its index (4), four instructions (XpCode: the path's start
// and steps, the jump past the predicate, the filter) and the name *, 1 byte.
// At 10 000 levels four blocks pass 127 KB (the steps, the code, the frames,
// the fragments), five do not (Rounding). Measured at 2 500 and 10 000 levels: 144.3 B
// allocated a level (peak the same); 186.3 before.
TEST(ExpressionStacks, XPathPredicatesMemoryALevel) {
    constexpr size_t n = 2500;
    constexpr double Level = 8 + 24 + 1 + sizeof(enc_detail::XpStep) + sizeof(enc_detail::XpPath) + sizeof(enc_detail::XpFragment) + 4
                             + 4 * sizeof(enc_detail::XpCode) + 1 + Rounding(n, 4, 5);
    static_assert(Level <= 160, "xpath/parse.md: at most 160 bytes a level of predicates while it compiles");
    auto gen = [](size_t k) { return string("/*[" + nested("self::*[", "self::*", "]", k - 1) + "]"); };
    EXPECT_MEMORY_LINEAR(gen, [](const string& e) { return xpath::parse(e).has_value(); },
                         memory_linearity::Options{.n = n, .peak_per_unit = Level, .allocated_per_unit = Level});
}

// $[?@[?...@...]]: a level is, while it compiles, a query's frame
// (QueryFrame, 16), its filter's group (GroupFrame, 20), two kinds, the
// query's segment and selector being read (JpSegment, JpSelector) and the
// fragment around the filter (4), and, compiled, the query (JpQuery), its
// segment and selector, the filter's fragment (JpFragment) and an
// instruction (JpCode: the query). At 10 000 levels three of the parse's
// plain blocks pass 127 KB (the groups, the query frames, the selectors
// read), three do not (the kinds, the segments read, the fragments); the
// compiled lists are managed (DESIGN 886), in their room (json_path_room).
// Measured at 2 500 and 10 000 levels: 128.5 B allocated a level (peak the
// same); 185.3 before; 143.4 with the lists managed, against 134.2 held
// and 16.8 of the lists' room (Debug, 2026-10-31).
TEST(ExpressionStacks, JsonPathFiltersMemoryALevel) {
    constexpr size_t n = 2500;
    constexpr double Held = 16 + 20 + 2 + sizeof(enc_detail::JpSegment) + sizeof(enc_detail::JpSelector) + 4 + sizeof(enc_detail::JpQuery)
                            + sizeof(enc_detail::JpSegment) + sizeof(enc_detail::JpSelector) + sizeof(enc_detail::JpFragment)
                            + sizeof(enc_detail::JpCode) + Rounding(n, 3, 3);
    auto text = [](size_t k) { return "$[?" + nested("@[?", "@", "]", k - 1) + "]"; };
    const double room = json_path_room(text(n), text(4 * n), n);
    const double Level = Held + room;
    std::printf("json_path filters: %.1f B a level held, %.1f B of the lists' room\n", Held, room);
    EXPECT_LE(Level, 160.0) << "json_path/parse.md: at most 160 bytes a level of filters while it compiles";
    auto gen = [&](size_t k) { return string(text(k)); };
    EXPECT_MEMORY_LINEAR(gen, [](const string& q) { return json_path::parse(q).has_value(); },
                         memory_linearity::Options{.n = n, .peak_per_unit = Level, .allocated_per_unit = Level});
}

// The parse's lists are reserved once from a count over the text, and a
// token counts only where the grammar lets it make what it is counted for
// (fix-jsonpath-reserve): a '[' a segment where a segment may start and
// its first selector follows, a '.' where a name or '*' follows. Before,
// every '[' reserved a segment and a selector twice (the query's lists and
// the parse's own) and a group's frame and its kind, 78 bytes, and every
// '.' its segment and selector twice, 57, wherever it stood: $ and 50 000
// '[', refused at its second byte, held 3.9 MB a parse (the json_path
// harness parses twice: 7.82 MB past its bound's 7.45). Stray '[', '.' and
// both hold nothing a byte now (a block's size class at most, under the
// meter's resolution), 1 a unit allowed and the engine's page-header block
// under load (Slab). Measured unmanaged (the query's text is managed): 0.0
// a unit each; before, 77.8, 56.8 and 133.5 (a unit of two bytes).
TEST(ExpressionStacks, JsonPathReserveStrayBracketsAndDots) {
    for (const char* unit : {"[", ".", "[."}) {
        SCOPED_TRACE(unit);
        auto gen = [unit](size_t k) {
            std::string q = "$";
            for (size_t i = 0; i < k; ++i) {
                q += unit;
            }
            return string(q);
        };
        EXPECT_MEMORY_LINEAR(gen, [](const string& q) { return json_path::parse(q).has_value(); },
                             memory_linearity::Options{.n = 10000, .peak_per_unit = 1 + Slab(10000), .allocated_per_unit = 1 + Slab(10000),
                                                       .which = memory_linearity::memory::unmanaged});
    }
}

// A query of segments holds each twice while it is parsed: on the parse's
// own lists until the query ends, then on the query's (a segment, 12 bytes,
// and its selector, 16, on each), and an index its slice (JpSlice, 24): a
// [0] 80 bytes (3 of the text), a .a 56 and its name's byte (the names'
// string, by doubling: 3 at a copy, old and new at once). Five blocks pass
// 127 KB at 40 000 segments (Rounding), the names' string is a block too.
// The engine's page-header block under load beside them (Slab). Every list
// of the compiled query is exactly its room. Before, the index's digit
// reserved an instruction (8) and the name too: 88 and 64. Measured
// unmanaged: 80.8 and 58.6 held, 80.8 and 59.3 allocated a segment; before,
// 89.0 and 66.8 held.
TEST(ExpressionStacks, JsonPathReserveSegmentsMemoryASegment) {
    constexpr size_t n = 10000;
    struct Case {
        const char* unit;
        double held;
    };
    const Case cases[] = {
        {"[0]", sizeof(enc_detail::JpSegment) * 2 + sizeof(enc_detail::JpSelector) * 2 + sizeof(enc_detail::JpSlice) + Rounding(n, 5, 0) + Slab(n)},
        {".a", sizeof(enc_detail::JpSegment) * 2 + sizeof(enc_detail::JpSelector) * 2 + 3 + Rounding(n, 5, 0) + Slab(n)},
    };
    for (const Case& c : cases) {
        SCOPED_TRACE(c.unit);
        auto gen = [&c](size_t k) {
            std::string q = "$";
            for (size_t i = 0; i < k; ++i) {
                q += c.unit;
            }
            return string(q);
        };
        EXPECT_MEMORY_LINEAR(gen, [](const string& q) { return json_path::parse(q).has_value(); },
                             memory_linearity::Options{.n = n, .peak_per_unit = c.held, .allocated_per_unit = c.held + 1,
                                                       .which = memory_linearity::memory::unmanaged});
        expect_exact_room(std::string(gen(n).as_string_view()));
    }
}

// Filters with their parts: a unit [?@[0] == 'x' && match(@[1], 'y')] (34
// bytes) makes three segments, three selectors and two slices, two queries
// (JpQuery, 12), a filter's fragment (JpFragment, 8, and its place around
// the next, 4) and six instructions (the two queries' values, 'x', the
// comparison, the &&, the match; a pattern given as a literal is compiled
// once, neither its literal nor the jump past it written), each counted
// exactly: 3 x 12 x 2 + 3 x 16 x 2 + 2 x 24 + 2 x 12 + 12 + 6 x 8 = 300
// bytes, the frames in the parse's own object (three levels). Seven blocks
// pass 127 KB at 16 000 units; the engine's page-header block under load
// (Slab). Every list of the compiled query is exactly its room, whatever
// the query's length (none grows past its count, none is reserved past its
// use: capacity() == size()). Before, the call's ',' reserved a selector
// twice, each index, the call's name and 'y' an instruction: 364. Measured
// unmanaged: 301.7 held and allocated a unit; 367.3 before.
TEST(ExpressionStacks, JsonPathReserveFiltersMemoryAUnit) {
    constexpr size_t n = 4000;
    constexpr double Unit = 3 * sizeof(enc_detail::JpSegment) * 2 + 3 * sizeof(enc_detail::JpSelector) * 2 + 2 * sizeof(enc_detail::JpSlice)
                            + 2 * sizeof(enc_detail::JpQuery) + sizeof(enc_detail::JpFragment) + 4 + 6 * sizeof(enc_detail::JpCode)
                            + Rounding(n, 7, 0) + Slab(n);
    auto gen = [](size_t k) {
        std::string q = "$";
        for (size_t i = 0; i < k; ++i) {
            q += "[?@[0] == 'x' && match(@[1], 'y')]";
        }
        return string(q);
    };
    EXPECT_MEMORY_LINEAR(gen, [](const string& q) { return json_path::parse(q).has_value(); },
                         memory_linearity::Options{.n = n, .peak_per_unit = Unit, .allocated_per_unit = Unit,
                                                   .which = memory_linearity::memory::unmanaged});
    expect_exact_room(std::string(gen(n).as_string_view()));
    expect_exact_room(std::string(gen(4 * n).as_string_view()));
}

// The room is exact for queries of every part (no list grows past its count
// nor keeps room it does not use): blanks, both quotes with escapes, names
// past ASCII, slices, descendants, wildcards, negations, groups, every
// function with patterns as literals and from the value, filters one in
// another, and a call's ',' 60 levels deep (the count keeps the kinds of
// the 64 innermost levels in a word; deeper a call's ',' is taken for a
// selection's, one doubling of the lists more, the reviewer's probe of 70
// levels)
TEST(ExpressionStacks, JsonPathReserveIsExact) {
    for (const char* q : {"$", "$.a", "$ .a [ 0 ]", "$[ 'a' , \"b\" ]", "$['\\'\\u00e9']", "$.\u00e9t\u00e9", "$[1:2:3, ::-1, :]", "$..a",
                          "$..[0]", "$..*", "$.*[*]", "$[?!@.a]", "$[?!(@.a || @.b) && (@.c == 1)]", "$[?(((@.a)))]",
                          "$[?length(@.a) > 1 && count(@.b[*]) == 2 && value(@.c) == 'x']", "$[?match(@.a, 'x+') || search(@.a, @.p)]",
                          "$[?@.a == true || @.b != null && @.c <= -1.5e3 || @.d >= false]", "$[?@[?@[?@ == 1]]]"}) {
        SCOPED_TRACE(q);
        expect_exact_room(q);
    }
    std::string deep = "$";
    for (int i = 0; i < 60; ++i) {
        deep += "[?@";
    }
    deep += "[?match(@.a, @.b) && search(@.c, 'd') && count(@.e[*]) == 1]";
    for (int i = 0; i < 60; ++i) {
        deep += "]";
    }
    expect_exact_room(deep);
}

// $[?((...@...))] over [1] run: a group's parentheses make no frame of the
// run (its code is in reverse Polish notation, the run nests only through
// filters and their queries), so a level of them costs the run nothing;
// the query keeps the depth of its brackets alone for the run's frames.
// Before (fix-jsonpath-reserve review, finding 2), the run made room for
// every level of parentheses as for a level of filters, about 190 bytes a
// level of two bytes of the query. Measured at 1 000 and 4 000 levels:
// 0.0 a level; before, 204.1.
TEST(ExpressionStacks, JsonPathRunParenthesesMemoryALevel) {
    constexpr size_t n = 1000;
    constexpr double Level = 1 + Rounding(n, 0, 1, 1);
    auto gen = [](size_t k) {
        return JsonPathRun{json::parse(string("[1]")).value(), json_path::parse(string("$[?" + nested("(", "@", ")", k) + "]")).value()};
    };
    EXPECT_MEMORY_LINEAR(gen, [](const JsonPathRun& r) { return r.query.select(r.value).size(); },
                         memory_linearity::Options{.n = n, .peak_per_unit = Level, .allocated_per_unit = Level});
}

// /*[self::*[...]] over <a/> run: each level's predicate runs for a, the
// evaluation as deep as the expression. The run makes room for its frames
// at once, one of each kind a level of predicates (ScanFrame 56, ExistsFrame
// 40, FilterFrame 40, StepFrame 48, StepsFrame 16, CodeFrame 24: 224 bytes,
// of which two levels take one of each), six kinds (6), a value's slot
// (Slot, 48) and four node numbers (16), and a step's count of the nodes its
// walks passed (8): 302 bytes. At 4 000 levels five blocks pass 127 KB (the
// scans, the steps, the exists, the filters, the slots), five do not.
// Measured at 1 000 and 4 000 levels: 301.1 B allocated a level (peak the
// same); 413.0 when a step's index entry, 112 bytes, was made for every step.
// The frames' room doubled instead took 175 B of peak but 8% more time.
TEST(ExpressionStacks, XPathRunMemoryALevel) {
    constexpr size_t n = 1000;
    constexpr double Level = 224 + 6 + 48 + 16 + 8 + Rounding(n, 5, 5);
    static_assert(Level <= 384, "xpath/README.md: at most 384 bytes a level of predicates while it runs");
    auto gen = [](size_t k) {
        return XPathRun{xml::parse(string("<a/>")).value(), xpath::parse(string("/*[" + nested("self::*[", "self::*", "]", k - 1) + "]")).value()};
    };
    EXPECT_MEMORY_LINEAR(gen, [](const XPathRun& r) { return r.expression.select(r.tree).size(); },
                         memory_linearity::Options{.n = n, .peak_per_unit = Level, .allocated_per_unit = Level});
}

// $[?@[?...@...]] over arrays one level deeper run (JsonPathFiltersTenThousandDeep).
// A level is a query's frame (QueryFrame, 64: its value, its path's length,
// its segment and node places), a filter's code frame (CodeFrame, 16), two
// kinds, two nodes on the queries' list (JpNode: a handle and a path) and a
// value (JpValue), 218 bytes, room made once for the depth; the list and
// the values are managed buffers, whole pages past one. Measured at 1 000
// and 4 000 levels: 215.0 B allocated a level (peak the same).
TEST(ExpressionStacks, JsonPathRunMemoryALevel) {
    constexpr size_t n = 1000;
    constexpr double Level = 64 + 16 + 2 + 2 * sizeof(enc_detail::JpNode) + sizeof(enc_detail::JpValue) + Rounding(n, 1, 2, 2);
    static_assert(Level <= 384, "json_path/README.md: at most 384 bytes a level while it runs");
    auto gen = [](size_t k) {
        json::options o;
        o.max_depth = uint32_t(k + 2);
        return JsonPathRun{json::parse(string(std::string(k + 1, '[') + std::string(k + 1, ']')), o).value(),
                           json_path::parse(string("$[?" + nested("@[?", "@", "]", k - 1) + "]")).value()};
    };
    EXPECT_MEMORY_LINEAR(gen, [](const JsonPathRun& r) { return r.query.select(r.value).size(); },
                         memory_linearity::Options{.n = n, .peak_per_unit = Level, .allocated_per_unit = Level});
}

// A compiled query keeps its lists and names in managed memory (DESIGN 886):
// the plain memory an object keeps, held. On the base (ef05910dd), by
// malloc's count of its bytes in use over the same objects (a probe):
// json_path 406 B, xpath 483 B, the lists and the names'
// texts; what stays plain is a literal's or a pattern's few fields
TEST(ExpressionStacks, CompiledQueriesKeepTheirListsInManagedMemory) {
    EXPECT_LT(plain_bytes_per_object("json_path", 1000, [](size_t i) {
        return json_path::parse(sgcl::string(std::string_view("$.store.book[?@.price < " + std::to_string(i % 50) + "].title"))).value();
    }), 64.0);
    EXPECT_LT(plain_bytes_per_object("xpath", 1000, [](size_t i) {
        return xpath::parse(sgcl::string(std::string_view("/root/a[@id='x" + std::to_string(i % 50) + "']/b"))).value();
    }), 160.0);
}
