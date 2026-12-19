//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A stop of the xml writing inside an operation (DESIGN 1418, round 3; the
// re-review of round 2, R2-1 and O-r2-a): the text of an indented writing
// passes its limit at a line break (to_string's limit, a string's 4 GiB, made
// small here through the writing's own limit), the writing stops and gives
// its levels back as every stop does, and the operation that made the line
// break returns at once: end() reads no level it read before the break,
// start() takes none, comment() and instruction() write nothing. Before
// round 3, end() went on with the level it had read: a read of the freed
// block or of the stale inline levels, the depth taken from 0 to SIZE_MAX and
// a byte written before the inline levels (the reviewer's probe read a depth
// of 18446744073709551361); start() pushed a level onto the emptied blocks.
// White-box: the writing of xml::writer and xml::to_string (detail::XmlOut).
#include <sgcl/core/string.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/xml.h>

#include <gtest/gtest.h>

#include <cstddef>
#include <string>
#include <string_view>

using namespace sgcl;
using namespace sgcl::encoding;

namespace {
    using sgcl::encoding::detail::XmlOut;

    // `levels` elements open, indented by one; the innermost closed as an
    // empty tag ("/>", no line break), then the limit made 0, so that the
    // next line break passes it: the end of the innermost's parent
    void stop_inside_end(XmlOut& o, size_t levels) {
        for (size_t i = 0; i < levels; ++i) {
            o.start("a");
        }
        o.end();
        ASSERT_FALSE(o.stopped());
        ASSERT_EQ(o.depth(), levels - 1);
        o.limit = 0;
        o.end();
    }

    void expect_stopped_empty(const XmlOut& o) {
        EXPECT_TRUE(o.stopped());
        EXPECT_TRUE(o.too_long);
        EXPECT_EQ(o.depth(), 0u);
        EXPECT_TRUE(o.out.view().empty());
        ASSERT_TRUE(o.failure.has_value());
        EXPECT_EQ(o.failure->code(), errc::out_of_range);
    }
}

// Three levels: the open elements inside the writing's inline levels
TEST(EncodingCountedStops, AStopInsideEndOfInlineLevelsTakesNoLevel) {
    XmlOut o(1);
    stop_inside_end(o, 3);
    expect_stopped_empty(o);
    o.end();   // a stopped writing's end(): nothing
    EXPECT_EQ(o.depth(), 0u);
}

// Twenty levels: past the 8 inline ones, in a block the stop gives back
TEST(EncodingCountedStops, AStopInsideEndOfLevelsInABlockTakesNoLevel) {
    XmlOut o(1);
    stop_inside_end(o, 20);
    expect_stopped_empty(o);
    o.end();
    EXPECT_EQ(o.depth(), 0u);
}

// The line break of start(), comment() and instruction(): the writing stops
// there and the operation takes no level and writes nothing after the stop
// (O-r2-a: start() pushed a level onto the emptied blocks, depth 1)
TEST(EncodingCountedStops, AStopInsideStartCommentOrInstructionWritesNothing) {
    {
        XmlOut o(1);
        o.start("a");
        o.limit = 0;
        o.start("b");
        expect_stopped_empty(o);
    }
    {
        XmlOut o(1);
        o.start("a");
        o.limit = 0;
        o.comment("c");
        expect_stopped_empty(o);
    }
    {
        XmlOut o(1);
        o.start("a");
        o.limit = 0;
        o.instruction("p", "d");
        expect_stopped_empty(o);
    }
}

// The path of xml::to_string(style): a tree of 20 nested elements written
// with the thread's lent blocks (detail::XmlLent), indented, its limit just
// below the length at the first closing line, so that the stop comes inside
// end() as node() closes the tree (to_string then throws length_error on
// too_long). The limit taken from the same writing without one
TEST(EncodingCountedStops, ToStringsWritingStoppedAtAClosingLine) {
    std::string doc;
    for (int i = 0; i < 20; ++i) {
        doc += "<e" + std::to_string(i) + ">";
    }
    doc += "<last/>";
    for (int i = 19; i >= 0; --i) {
        doc += "</e" + std::to_string(i) + ">";
    }
    auto tree = xml::parse(doc);
    ASSERT_TRUE(tree);
    size_t first_close = 0;
    {
        XmlOut o(2);
        sgcl::encoding::detail::XmlLent lent(o);
        o.node(*tree);
        ASSERT_FALSE(o.stopped());
        const std::string_view text = o.out.view();
        const size_t at = text.find("/>");
        ASSERT_NE(at, std::string_view::npos);
        first_close = at + 2;   // the length the first closing line's break weighs
        EXPECT_EQ(text.substr(first_close, 1), "\n");
    }
    XmlOut o(2);
    sgcl::encoding::detail::XmlLent lent(o);
    o.limit = first_close - 1;
    o.node(*tree);
    expect_stopped_empty(o);
}
