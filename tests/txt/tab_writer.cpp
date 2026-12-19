//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// txt::align_tabs and txt::tab_writer against Go's text/tabwriter: the
// tables of tests/txt/tab_vectors.h (tools/tab_vectors.py) aligned whole and
// written a byte at a time; then the widths of a terminal (wide and
// combining characters, where Go counts code points), the options one by
// one, the streaming and the boundaries.
#include <sgcl/core/collector.h>
#include <src/txt/tab_writer_state.h>
#include <tests/common/let_go_plain.h>
#include <tests/common/plain_bytes.h>
#include <tests/types.h>
#include <tests/txt/tab_vectors.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>

namespace {
    string s(const char* t) {
        return string(t);
    }

    std::string str(const string& t) {
        return std::string(t.as_string_view());
    }

    std::string aligned(const char* text, const txt::tab_options& o = {}) {
        return str(txt::align_tabs(s(text), o));
    }
}

TEST(TabWriter_Tests, GoVectors) {
    size_t n = 0;
    for (const auto& v : TabVectors) {
        txt::tab_options o{.min_width = v.min_width, .tab_width = v.tab_width, .padding = v.padding,
                           .pad_char = v.pad_char, .align_right = (v.flags & 4) != 0,
                           .discard_empty_columns = (v.flags & 8) != 0, .tab_indent = (v.flags & 16) != 0,
                           .filter_html = (v.flags & 1) != 0, .strip_escape = (v.flags & 2) != 0,
                           .debug = (v.flags & 32) != 0};
        std::string text(v.text, v.text_size), want(v.result, v.result_size);
        EXPECT_EQ(str(txt::align_tabs(string(std::string_view(text)), o)), want) << text;
        // a byte at a time
        txt::tab_writer w(o);
        std::string got;
        for (char c : text) {
            got += str(w.write(string(std::string_view(&c, 1))));
        }
        got += str(w.flush());
        EXPECT_EQ(got, want) << text;
        ++n;
    }
    EXPECT_EQ(n, 1000u);
}

TEST(TabWriter_Tests, Basics) {
    EXPECT_EQ(aligned("a\tb\tc\naaa\tbbbbb\tc\n"), "a   b     c\naaa bbbbb c\n");
    // the last cell of a line is in no column
    EXPECT_EQ(aligned("a\tlong last\nbbb\tc\n"), "a   long last\nbbb c\n");
    // a line of one cell ends the block: the next columns start afresh
    EXPECT_EQ(aligned("a\tb\n\nccc\td\n"), "a b\n\nccc d\n");
    // a form feed ends every column, and is written as a line feed
    EXPECT_EQ(aligned("a\tb\fccc\td\n"), "a b\nccc d\n");
    // nested blocks: column 1 only where the lines have it
    EXPECT_EQ(aligned("a\tb\tc\naa\tb\nx\tyyyy\tz\n"), "a  b c\naa b\nx  yyyy z\n");
    // no line feed at the end: the last line written as it is
    EXPECT_EQ(aligned("a\tb\nccc\td"), "a   b\nccc d");
    EXPECT_EQ(aligned(""), "");
    EXPECT_EQ(aligned("no tabs\n"), "no tabs\n");
    EXPECT_EQ(aligned("\t\t\n"), "  \n");
}

TEST(TabWriter_Tests, TerminalWidths) {
    // a wide character takes two columns, a combining mark none
    EXPECT_EQ(aligned("名前\tsize\nab\t1\n"), "名前 size\nab   1\n");
    EXPECT_EQ(aligned("e\xCC\x81\tx\nab\ty\n"), "e\xCC\x81  x\nab y\n");
    EXPECT_EQ(aligned("ąę\tx\nabc\ty\n"), "ąę  x\nabc y\n");
    // invalid UTF-8: a byte one column, as Go counts it
    EXPECT_EQ(aligned("\xC3\tx\nab\ty\n"), "\xC3  x\nab y\n");
    // an emoji is wide
    EXPECT_EQ(aligned("\xF0\x9F\x99\x82\tx\nabc\ty\n"), "\xF0\x9F\x99\x82  x\nabc y\n");
}

TEST(TabWriter_Tests, Options) {
    EXPECT_EQ(aligned("a\tb\nccc\td\n", {.min_width = 6}), "a     b\nccc   d\n");
    EXPECT_EQ(aligned("a\tb\nccc\td\n", {.padding = 3}), "a     b\nccc   d\n");
    EXPECT_EQ(aligned("a\tb\nccc\td\n", {.pad_char = '.'}), "a...b\nccc.d\n");
    EXPECT_EQ(aligned("a\tb\nccc\td\n", {.align_right = true}), "   ab\n cccd\n");
    // tabs: columns at tab stops, cells left-aligned whatever align_right says
    EXPECT_EQ(aligned("a\tb\nccccccccc\td\n", {.pad_char = '\t', .align_right = true}),
              "a\t\tb\nccccccccc\td\n");
    EXPECT_EQ(aligned("a\tb\n", {.tab_width = 4, .pad_char = '\t'}), "a\tb\n");
    EXPECT_EQ(aligned("a\tb\n", {.tab_width = 0, .pad_char = '\t'}), "ab\n");
    EXPECT_EQ(aligned("a\tb\tc\n", {.debug = true}), "a |b |c\n");
    EXPECT_EQ(aligned("a\tb\fc\td\n", {.debug = true}), "a |b\n---\nc |d\n");
    // leading empty cells as tabs
    EXPECT_EQ(aligned("\tx\n\t\ty\n", {.tab_indent = true}), "\tx\n\t\ty\n");
    // an empty column of soft tabs dropped; a hard tab keeps it
    EXPECT_EQ(aligned("a\v\vb\nc\v\vd\n", {.discard_empty_columns = true}), "a b\nc d\n");
    EXPECT_EQ(aligned("a\t\tb\nc\t\td\n", {.discard_empty_columns = true}), "a  b\nc  d\n");
    // HTML: a tag no width, an entity one
    EXPECT_EQ(aligned("<b>a</b>\tx\n&amp;bc\ty\n", {.filter_html = true}), "<b>a</b>   x\n&amp;bc y\n");
    // escapes: their text one piece, its tabs included; stripped or kept
    EXPECT_EQ(aligned("\xFF" "a\tb\xFF\tx\nc\ty\n"), "\xFF" "a\tb\xFF x\nc   y\n");
    EXPECT_EQ(aligned("\xFF" "a\tb\xFF\tx\nc\ty\n", {.strip_escape = true}), "a\tb x\nc   y\n");
}

TEST(TabWriter_Tests, Streaming) {
    txt::tab_writer w;
    EXPECT_TRUE(w.write(s("a\tb\n")).empty());           // the block is open
    EXPECT_EQ(str(w.write(s("ccc\td\ne\n"))), "a   b\nccc d\ne\n");
    EXPECT_TRUE(w.write(s("x\ty")).empty());
    EXPECT_EQ(str(w.flush()), "x y");
    EXPECT_TRUE(w.flush().empty());
    // a form feed gives back what it ended
    EXPECT_EQ(str(w.write(s("p\tq\f"))), "p q\n");
    // copies share the writer
    txt::tab_writer copy = w;
    EXPECT_TRUE(copy.write(s("1\t2\n")).empty());
    EXPECT_EQ(str(w.flush()), "1 2\n");
    // a cell cut inside a code point and inside an escape
    txt::tab_writer cut;
    std::string got;
    for (const char* piece : {"\xC4", "\x85\t", "x\n\xFF", "a\tb", "\xFF\ty\nzzz\t", "w\n", "\n"}) {
        got += str(cut.write(s(piece)));
    }
    got += str(cut.flush());
    EXPECT_EQ(got, str(txt::align_tabs(s("\xC4\x85\tx\n\xFF" "a\tb\xFF\ty\nzzz\tw\n\n"))));
    // a default writer flushes nothing
    txt::tab_writer none;
    EXPECT_TRUE(none.flush().empty());
}

TEST(TabWriter_Tests, Large) {
    std::string text;
    for (int i = 0; i < 20000; ++i) {
        text += std::to_string(i) + "\t" + std::string(size_t(i % 13), 'x') + "\tend\n";
    }
    std::string out = str(txt::align_tabs(string(std::string_view(text))));
    // every line: the number padded to 6, the xs to 13
    EXPECT_EQ(out.substr(0, out.find('\n')), "0" + std::string(5 + 13, ' ') + "end");
    EXPECT_EQ(out.find('\t'), std::string::npos);
    size_t lines = 0;
    for (char c : out) {
        lines += c == '\n';
    }
    EXPECT_EQ(lines, 20000u);
}

// A writer that flushed a large block keeps no more than 64 KiB of each of its
// three buffers (the text, the cells, the lines' starts) until its next block:
// a writer made per batch and left to the collector held the whole block's
// working memory until a collection (final A/B 2026-10-14, txt.tab_writer.lines:
// RSS +37..51%). 10 000 lines of 4 cells, 2.1 MB held before the flush.
// The block lives in counted plain memory (DESIGN 1419): the collector's
// trigger counts it while the writer holds it, and the flush gives back at
// once, with no collection, what passes the keep. On the code before
// DESIGN 1419 the block was managed and the count did not move.
TEST(TabWriter_Tests, AFlushedWriterGivesALargeBlockBack) {
    vector<string> lines;
    for (int i = 0; i < 10000; ++i) {
        lines.push_back(string(std::string_view("file_" + std::to_string(i) + ".txt\t" + std::to_string(i * 37 % 100000) +
                                                "\trw-\t2026-10-01\n")));
    }
    txt::tab_writer w;
    auto one_block = [&] {
        size_t written = 0;
        for (const auto& l : lines) {
            written += w.write(l).size();
        }
        return written;
    };
    (void)one_block();   // the engine's first large buffers and tables, made once
    (void)w.flush();
    const size_t counted0 = counted_plain_bytes();
    EXPECT_EQ(one_block(), 0u);   // one block, held to the flush
    const size_t held = counted_plain_bytes();
    size_t out_size = 0;
    {
        string out = w.flush();
        out_size = out.size();
    }
    const size_t kept = counted_plain_bytes();
    std::printf("tab_writer: counted %zu B held, %zu B after the flush (from %zu), output %zu B\n", held, kept, counted0, out_size);
    EXPECT_GT(held, counted0 + (size_t(1) << 20));
    EXPECT_LE(kept, counted0 + 3 * (size_t(64) << 10) + 4096);
    // the next block works as the first did
    EXPECT_TRUE(w.write(s("x\ty\n")).empty());
    EXPECT_EQ(str(w.flush()), "x y\n");
}

// A writer let go of in the middle of a table, 100 lines of 4 cells pending
// and no flush: what it gathered (the text, the cells, the lines' starts)
// waits for its sweep in counted plain memory (DESIGN 1419), so that a loop
// of such writers brings the collector's cycle by its own growth. Against a
// control loop of writers made with the same lines as strings, none
// written: the counted bytes a writer more are, to the byte, what the three
// blocks of a TabCore fed the same lines asked for (the twin: the same
// class over std::vector, TabCoreOf::block_bytes), so that one of the three
// left on the ordinary allocator shows by its size (the review's mutant of
// _line_start: 1 016 bytes a writer less); the held bytes a writer more are
// at most what those blocks take of the heap and the engine's slack
// (tests/common/let_go_plain.h: counted_block, the counted allocator's head
// of 16 bytes a block included in a library with assertions, which takes
// the text's 16 384-byte block over its class there: 16 927 B held a
// writer without assertions, 19 799 with them, at n 200). Before DESIGN 1419 the buffers were
// managed: 0 counted bytes a writer; before DESIGN 886 they were plain and
// uncounted (19 460 B a writer, the memory survey's probe).
TEST(TabWriter_Tests, AWriterLetGoOfMidTableIsCounted) {
    constexpr int Lines = 100;
    auto line = [](size_t i, int k) {
        return "file" + std::to_string(size_t(k) + i) + "\t" + std::to_string(k * 997) + "\trw-r--r--\t2026-10-31\n";
    };
    for (size_t n : {size_t(200), size_t(800)}) {
        double requested = 0;   // the twins' blocks over the loop, asked for and taken: written minus made
        double taken = 0;
        auto lines_of = [&](size_t i) {
            vector<string> v;
            for (int k = 0; k < Lines; ++k) {
                v.push_back(string(std::string_view(line(i, k))));
            }
            return v;
        };
        auto twin = [&](size_t i, bool written, double sign) {
            txt::detail::TabCore core{txt::tab_options{}};
            if (written) {
                txt::detail::TextOut out;
                for (int k = 0; k < Lines; ++k) {
                    core.write(line(i, k), out);
                }
            }
            for (size_t b : core.block_bytes()) {
                requested += sign * double(b);
                taken += sign * counted_block(b);
            }
        };
        auto written = [&](size_t i) {
            auto v = lines_of(i);
            txt::tab_writer w;
            for (const auto& l : v) {
                (void)w.write(l);
            }
            twin(i, true, 1.0);
        };
        auto control = [&](size_t i) {
            auto v = lines_of(i);
            txt::tab_writer w;
            twin(i, false, -1.0);
        };
        LetGoPlain r = let_go_plain("tab_writer_100_lines", n, written);
        LetGoPlain c = let_go_plain("tab_writer_none_written", n, control);
        // the twins ran once in each loop's warm-up and once measured
        requested /= 2.0 * double(n);
        taken /= 2.0 * double(n);
        EXPECT_NEAR(r.counted - c.counted, requested, 1.0) << "n=" << n;
        EXPECT_LE(r.held - c.held, taken + engine_slack(r, c)) << "n=" << n << " taken " << taken << " slack " << engine_slack(r, c);
    }
}
