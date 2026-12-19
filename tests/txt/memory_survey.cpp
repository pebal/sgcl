//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The memory survey, part 2 (DESIGN 558): txt's suspicions T1-T17 of
// .agent/handoff/audit/reports/memory-survey-part1.md (written C1-C17 in its
// appendix), each shown on today's code by a test whose assertion is the
// bound the fixed code must meet, derived in the comment above it. The tests
// are disabled until their fix lands; each prints its numbers on one line,
// "memory-survey <id>: ...", before it asserts; the package close-txt fixed
// them all and enabled the tests. What is counted (memory_meter.h):
// the calling thread's operator new in every build, the managed slots in Debug
// only; txt's lent scratch (detail/lent.h: malloc) is counted by neither, and
// none of the suspicions below lives there. A test whose amount is the
// managed heap skips in Release; one whose amount is partly unmanaged
// measures the unmanaged part alone there (ms_which), against the same bound.
// Each measured call is made once before its meter, on the same input: the
// first call that takes pages of a kind the process has not used yet (an
// element type, a size class) makes the engine's page headers, in 64 KiB
// slabs never given back (src/core/detail/header_slab.cpp, an aligned
// operator new: counted in every build), and a call run first in its
// process (a shuffled order) counts them as its own: T7's 2 MB output, run
// first, 1 198 224 unmanaged bytes in Release against 10 272 after the call
// (RULES 7 "Memory per unit": a test warms up first). A bound in bytes is
// the library's in a Debug or Release build, checked only where
// memory_meter::bounds_checked: under a sanitizer every malloc is counted
// and the managed slots carry redzones (T7's string: 2 405 216 managed
// bytes under ASan, 2 262 384 in Debug); the tests print their figures and
// check the rest there, as EXPECT_MEMORY_LINEAR checks the growth alone.
#include <sgcl/core/vector.h>
#include <sgcl/txt.h>
#include <src/txt/detail/catalog.h>     // the .po reader's entries measured
#include <src/txt/html_state.h>       // the library's own headers: the arenas' nodes measured
#include <src/txt/markdown_state.h>
#include <tests/common/memory_meter.h>
#include <tests/common/plain_per_object.h>
#include <tests/types.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <random>
#include <string>
#include <string_view>

namespace {
    using memory_linearity::Options;
    using memory_linearity::Result;

    // a bound the test checks itself (two shapes compared): the meter's own is left open
    constexpr double MsOpen = 1e18;

    // the default bound of a txt fuzz harness (tests/fuzz/memory_bounds.txt:
    // a harness not listed is a parser's, peak 64 x the input + 1 MB)
    size_t ms_fuzz_bound(size_t input) {
        return 64 * input + (size_t(1) << 20);
    }

    // the managed heap is counted in Debug only: there both, else the unmanaged part
    memory_linearity::memory ms_which() {
        return memory_meter::managed_counted ? memory_linearity::memory::total : memory_linearity::memory::unmanaged;
    }

    string ms_s(const std::string& t) {
        return string(std::string_view(t));
    }

    std::string ms_fields(const Result& r) {
        char t[512];
        std::snprintf(t, sizeof t,
                      "{skipped=%d n=%zu kn=%zu peak_n=%zu peak_kn=%zu allocated_n=%zu allocated_kn=%zu "
                      "peak_per_unit=%.1f allocated_per_unit=%.1f peak_ratio=%.2f allocated_ratio=%.2f}",
                      int(r.skipped), r.n, r.n * r.o.factor, r.at_n.peak_bytes, r.at_kn.peak_bytes, r.at_n.allocated_bytes,
                      r.at_kn.allocated_bytes, r.peak_per_unit, r.allocated_per_unit, r.peak_ratio, r.allocated_ratio);
        return t;
    }

    std::string ms_fields(const memory_meter& m) {
        char t[256];
        std::snprintf(t, sizeof t, "peak=%zu allocated=%zu unmanaged_peak=%zu unmanaged_allocated=%zu managed=%zu",
                      m.peak_bytes(), m.allocated_bytes(), m.unmanaged().peak_bytes, m.unmanaged().allocated_bytes,
                      m.managed().allocated_bytes);
        return t;
    }

    void ms_line(const char* id, const std::string& fields) {
        std::printf("memory-survey %s: %s managed_counted=%d\n", id, fields.c_str(), int(memory_meter::managed_counted));
        std::fflush(stdout);
    }

    // ---- T1: Markdown tables ----

    // a GFM table: a header of `columns` cells, its delimiter row, then
    // `rows` rows of one character ("x"), each one padded to the header
    std::string ms_md_table(size_t columns, size_t rows) {
        std::string t = "|";
        for (size_t c = 0; c < columns; ++c) {
            t += "a|";
        }
        t += "\n|";
        for (size_t c = 0; c < columns; ++c) {
            t += "-|";
        }
        t += "\n";
        for (size_t r = 0; r < rows; ++r) {
            t += "x\n";
        }
        return t;
    }

    // What one padded empty cell costs at the most, from the structures'
    // sizes: its arena node (txt::detail::md::Tree::nodes, a std::vector
    // doubling: at a reallocation the old block and the new one, 3 nodes held
    // for each node at the worst, 1 + 2 + 4 + ... allocated, under 4), its
    // index in Blocks::leaves (an int, the same doubling); in Debug also the
    // managed node (MarkdownNodeData), its slot in the row's children and its
    // entry of MarkdownBuilder's todo list (a pair<int, tracked_ptr> of 16 B,
    // the managed vector doubling: under 4 entries allocated an entry).
    double ms_md_cell(double arena_factor) {
        double b = arena_factor * (double(sizeof(txt::detail::md::Node)) + sizeof(int));
        if (memory_meter::managed_counted) {
            b += double(sizeof(txt::detail::MarkdownNodeData)) + sizeof(txt::markdown_node) + 4.0 * 16;
        }
        return b;
    }

    // ---- T2, T3: the HTML tree ----

    // twelve formatting elements three times over: the list of active
    // formatting elements keeps all 36 (the Noah's Ark clause keeps three of
    // a kind), 180 bytes
    std::string ms_html_formatting() {
        static const char* const names[] = {"b", "big", "code", "em", "font", "i", "s", "small", "strike", "strong", "tt", "u"};
        std::string t;
        for (const char* n : names) {
            for (int k = 0; k < 3; ++k) {
                t += '<';
                t += n;
                t += '>';
            }
        }
        return t;
    }

    // "<p>", the formatting elements (or none), then "<p>x" `reps` times:
    // each <p> closes the p before it, popping the formatting elements from
    // the stack while they stay in the list, and each x makes all of them again
    std::string ms_html_reopened(size_t reps, bool formatting) {
        std::string t = "<p>";
        if (formatting) {
            t += ms_html_formatting();
        }
        for (size_t i = 0; i < reps; ++i) {
            t += "<p>x";
        }
        return t;
    }

    // ---- T9, T17: two texts ----

    struct MsTexts {
        string a, b;
    };

    std::string ms_letters(size_t n, uint32_t seed, char from, int count) {
        std::mt19937 rng(seed);
        std::string t(n, ' ');
        for (auto& c : t) {
            c = char(from + int(rng() % uint32_t(count)));
        }
        return t;
    }
}

// memory survey T1: measured 32.4 KB peak, 49.4 KB allocated per byte above a 1-column table (Debug; 14.7 KB peak in Release) on 675b0e0e2; fixed in close-txt
//
// A GFM table pads every row shorter than its header with empty cells, out
// of an allowance of max(input bytes, 2^19) cells for the document
// (src/txt/detail/markdown.h, Blocks::run: pad_left = max(size, 2^19) before
// close-txt).
// Under that floor a 400-column header turns each "x\n" row (2 bytes) into
// 399 padded cells, about 200 cells a byte. Measured: markdown_document::parse
// (the arena and, in Debug, the managed tree), unit = an input byte, n = 200
// and 800 bytes of rows (100 and 400 rows: 40 000 and 160 000 cells, both
// under the floor), compared with the same rows under a one-column header
// (no padding: the cost of the rows themselves).
//
// The fix (part 1: pad_left = size / 4 + 4096; close-txt took size / 8 + 2048,
// a padded cell costing about 300 bytes with its managed node in Debug and
// in the fuzzing's build, where 4096 cells alone passed the 1 MB of the
// harness's bound) allows a fraction of a padded cell a byte past a constant: the per-byte cost may exceed the
// one-column table's by at most 0.25 x what a cell costs at the most
// (ms_md_cell: peak with the arena's 3 nodes a node at a reallocation,
// allocated with its 4) + 16 bytes. Rows past the allowance become lines of
// a paragraph (a text and a soft break a line). Today: about 200 cells x
// 100-300 bytes, 20-60 KB a byte.
// Adjusted with the fix (close-txt): the padded cells counted against the
// allowance, and the memory against the same lines read as a paragraph
// (the same header and delimiter, a blank line, the lines) at each size:
// the one-column table part 1 compared with is cheaper a line than a
// paragraph, and a slope between two sizes falls on the arena's doublings.
TEST(TxtMemorySurvey, T1_TablePaddingPerByte) {
    // The cells first, counted: the empty ones the rows were padded with,
    // at most the allowance (an operation counter, no meter's rounding),
    // and the rest of the lines a paragraph
    for (size_t rows : {size_t(100), size_t(400), size_t(4000), size_t(40000)}) {
        const std::string doc = ms_md_table(400, rows);
        auto html = txt::markdown_to_html(ms_s(doc));
        size_t cells = 0;
        for (size_t at = html.as_string_view().find("<td"); at != std::string_view::npos; at = html.as_string_view().find("<td", at + 1)) {
            ++cells;
        }
        const size_t padded_rows = cells / 400, allowance = doc.size() / 8 + 2048;
        EXPECT_LE(padded_rows * 399, allowance) << rows;
        EXPECT_GT((padded_rows + 1) * 399, allowance) << rows;   // the allowance spent: one more row would pass it
    }
    // The memory: what the padded rows add to the same lines read as a
    // paragraph, at most the allowance's cells at what a cell costs at the
    // most (the arena's 3 nodes a node at a reallocation) + 64 KiB, and once
    // more the paragraph's own: the padded nodes may take the arena (a
    // std::vector doubling) past a capacity the paragraph's stayed under,
    // its old and new blocks then three times the nodes (measured at 4000
    // rows: 12 003 nodes in room for 19 456, against 8 803 in 9 728). The
    // slope part 1 asked for falls between those doublings: measured at
    // each size instead
    auto parse = [](const string& text) { return txt::markdown_document::parse(text); };
    for (size_t rows : {size_t(100), size_t(400), size_t(4000)}) {
        const string padded = ms_s(ms_md_table(400, rows));
        std::string p = ms_md_table(400, 0) + "\n";
        for (size_t r = 0; r < rows; ++r) {
            p += "x\n";
        }
        const string paragraph = ms_s(p);
        (void)parse(padded);
        memory_meter ms;
        auto ds = parse(padded);
        ms.stop();
        memory_meter mb;
        auto db = parse(paragraph);
        mb.stop();
        const double allowance = double(padded.size() / 8 + 2048);
        const double bound = allowance * ms_md_cell(3) + 65536;
        char extra[160];
        std::snprintf(extra, sizeof extra, " rows=%zu input=%zu padded_peak=%zu paragraph_peak=%zu bound_excess=%.0f", rows,
                      padded.size(), ms.peak_bytes(), mb.peak_bytes(), bound);
        ms_line("T1", extra);
        if (memory_meter::bounds_checked) {
            EXPECT_LE(double(ms.peak_bytes()), 2.0 * double(mb.peak_bytes()) + bound) << rows;
        }
    }
}

// memory survey T1: measured 93.7 MB peak from a 4084-byte document (Debug; 47.4 MB unmanaged in Release) on 675b0e0e2; fixed in close-txt
//
// The fuzz-sized case: a 500-column header and delimiter (2004 bytes) and
// 1040 rows of "x\n", 4084 bytes, 518 960 padded cells (under the 2^19
// floor, so every row is padded). The same bytes with a mode byte of 0x01
// (tables) are the markdown_fuzz seed memory-survey-T1. Measured:
// markdown_document::parse alone. Bound (part 1): the txt harnesses' fuzz bound, 64 x
// the input + 1 MiB (1.31 MB); the fix's allowance is 4084 / 4 + 4096 = 5117
// cells here (about 1 MB at the most per ms_md_cell), the other 1028 rows a
// paragraph of two nodes a line. Today: about 80 MB (part 1). With the
// allowance close-txt took, 4084 / 8 + 2048 = 2558 cells; and the bound
// adjusted with the fix, as the test above: a document of the fuzzing's
// build costs more than 64 bytes a byte without any padding (a line of
// "x" is two nodes of the document, about 300 bytes each there: the
// harness's row in tests/fuzz/memory_bounds.txt says so), so what the
// padding may add is measured against the same lines read as a paragraph.
TEST(TxtMemorySurvey, T1_TablePaddingFuzzShape) {
    const string doc = ms_s(ms_md_table(500, 1040));
    std::string p = ms_md_table(500, 0) + "\n";
    for (int r = 0; r < 1040; ++r) {
        p += "x\n";
    }
    const string paragraph = ms_s(p);
    (void)txt::markdown_document::parse(doc);
    memory_meter mb;
    auto db = txt::markdown_document::parse(paragraph);
    mb.stop();
    memory_meter m;
    auto d = txt::markdown_document::parse(doc);
    m.stop();
    // as T1_TablePaddingPerByte: the same lines read as a paragraph (twice:
    // the arena's doubling), and the allowance's cells at what a cell
    // costs at the most. Before the fix: 80-94 MB
    const double bound = 2.0 * double(mb.peak_bytes()) + double(doc.size() / 8 + 2048) * ms_md_cell(3) + 65536;
    ms_line("T1", "fuzz_shape input=" + std::to_string(doc.size()) + " " + ms_fields(m) + " paragraph_peak=" +
                      std::to_string(mb.peak_bytes()) + " bound=" + std::to_string(size_t(bound)));
    if (memory_meter::bounds_checked) {
        EXPECT_LE(double(m.peak_bytes()), bound);
    }
}

// memory survey T2: measured 357 B peak, 484 B allocated per byte above plain paragraphs (Debug) on 675b0e0e2; fixed in close-txt
//
// The list of active formatting elements is made again for every text after
// a <p> closed them, out of a budget of max(64 x input, 2^20) steps at 64 a
// element (src/txt/detail/html_tree.h: _remake, remake_cost): about one element
// remade per input byte, each an arena node (html::Node, std::vector
// doubling) and in Debug a managed node. Shape: "<p>", 36 formatting
// elements, then "<p>x" n/4 times; each x would remake 36 (576 steps a byte,
// past the 64 the budget gives, so the budget runs out after a ninth of the
// text and about one element a byte is remade). n = 20 000 and 80 000 bytes,
// both past the 2^20 floor (16 384 bytes). Compared with the same "<p>x"
// without the formatting elements: the cost of the paragraphs themselves.
// Measured: html_document::parse, unit = an input byte.
//
// The fix (part 1): the budget charged in bytes made (sizeof(Node) + an
// estimate of the managed node + attributes), at most 16 x input + 64 KB.
// What the remade elements hold may then pass the paragraphs' own cost by
// 16 bytes a byte, times the arena's growth: 3 at a reallocation (peak), 4
// allocated in all: 48 and 64. Today: about one element a byte, 300-600 bytes.
TEST(TxtMemorySurvey, T2_RemadeFormattingPerByte) {
    auto shape = [](size_t n) { return ms_s(ms_html_reopened(n / 4, true)); };
    auto base = [](size_t n) { return ms_s(ms_html_reopened(n / 4, false)); };
    auto parse = [](const string& text) { return txt::html_document::parse(text); };
    Options o{.n = 20000, .factor = 4, .peak_per_unit = MsOpen, .allocated_per_unit = MsOpen, .which = ms_which(), .repeats = 2};
    Result s = memory_linearity::measure(shape, parse, o);
    Result b = memory_linearity::measure(base, parse, o);
    const double peak_bound = 16.0 * 3;
    const double allocated_bound = 16.0 * 4;
    char extra[192];
    std::snprintf(extra, sizeof extra, " excess_peak_per_byte=%.1f excess_allocated_per_byte=%.1f bound_peak=%.1f bound_allocated=%.1f",
                  s.peak_per_unit - b.peak_per_unit, s.allocated_per_unit - b.allocated_per_unit, peak_bound, allocated_bound);
    ms_line("T2", "formatting=" + ms_fields(s) + " plain=" + ms_fields(b) + extra);
    if (s.skipped) {
        GTEST_SKIP() << s.reason;
    }
    if (!s.bounds_checked) {
        return;
    }
    EXPECT_LE(s.peak_per_unit - b.peak_per_unit, peak_bound) << s.describe() << b.describe();
    EXPECT_LE(s.allocated_per_unit - b.allocated_per_unit, allocated_bound) << s.describe() << b.describe();
}

// memory survey T2: measured 14.9 MB peak from 2003 bytes (Debug; 12.5 MB in Release) on 675b0e0e2; fixed in close-txt
//
// The floor case at fuzz size: "<p>", the 36 formatting elements and 455 of
// "<p>x", 2003 bytes: the 2^20 floor allows 16 384 elements remade, which 455
// paragraphs of 36 spend (part 1: 8-10 MB). The html_fuzz seed
// memory-survey-T2 is the same shape at 4083 bytes (975 paragraphs, mode byte
// 0: the parse path). Measured: html_document::parse alone. Bound: the fuzz
// bound, 64 x the input + 1 MiB (1.18 MB); after the fix at most 16 x 2003 +
// 64 KB is remade.
TEST(TxtMemorySurvey, T2_RemadeFormattingFuzzShape) {
    const string doc = ms_s(ms_html_reopened(455, true));
    (void)txt::html_document::parse(doc);   // what a process makes once (above)
    memory_meter m;
    auto d = txt::html_document::parse(doc);
    m.stop();
    ms_line("T2", "fuzz_shape input=" + std::to_string(doc.size()) + " " + ms_fields(m));
    if (memory_meter::bounds_checked) {
        EXPECT_LE(m.peak_bytes(), ms_fuzz_bound(doc.size()));
    }
}

// memory survey T3: measured 687 B peak, 857 B allocated per element (Debug; 505 / 676 in Release) on 675b0e0e2; fixed in close-txt
//
// Every node of the HTML tree carries the DOCTYPE's public and system ids
// and its own copy of the tag name: the arena's html::Node has four
// std::strings (name, data, public_id, system_id), the managed HtmlNodeData
// four strings and a managed copy of the name for every element, and
// html::preprocess copies the input even when it has no CR and is valid
// UTF-8. Shape: "<p>" x n (each <p> closes the one before: n elements, no
// text), unit = an element (3 bytes), n = 1024 and 4096: the arena (no
// reserve, push_back doubling) holds 1028 and 4100 nodes, just past a power
// of two at both sizes, so its capacity is about twice the nodes and the
// reallocation holds three nodes a node at the worst. Measured:
// html_document::parse.
//
// The fix (part 1): the DOCTYPE fields on the tree, the name an index of 4
// bytes into a per-tree table and an interned managed string, preprocess
// returning the view. A fixed node is sizeof(html::Node) - 3 std::strings +
// 8 (the index, at the node's alignment): peak 3 of them an element, 4
// allocated; in Debug also the managed node without two string words (+ 8 for
// its size class), its children slot (an html_node) and its entry of
// HtmlBuilder's todo list (pair<int, tracked_ptr>, 16 B, a managed vector
// doubling: 4 allocated an entry); + 16. Today: the full node, the name copy
// and 3 bytes of preprocess copy an element (part 1: 120-200 B a byte).
TEST(TxtMemorySurvey, T3_HtmlNodeFootprint) {
    // the sizes on 675b0e0e2, before the fix: html::Node 168 bytes,
    // HtmlNodeData 88 (the fix's bound is derived from them, not from the
    // fixed structures)
    const double old_node = 168, old_managed = 88;
    const double node = old_node - 3.0 * sizeof(std::string) + 8;
    double managed = 0;
    if (memory_meter::managed_counted) {
        managed = old_managed - 2.0 * sizeof(string) + 8 + sizeof(txt::html_node) + 4.0 * 16;
    }
    EXPECT_LE(double(sizeof(txt::detail::html::Node)), node);
    EXPECT_LE(double(sizeof(txt::detail::HtmlNodeData)), old_managed - 2.0 * sizeof(string) + 8);
    auto gen = [](size_t n) {
        std::string t;
        for (size_t i = 0; i < n; ++i) {
            t += "<p>";
        }
        return ms_s(t);
    };
    auto parse = [](const string& text) { return txt::html_document::parse(text); };
    Options o{.n = 1024, .factor = 4, .peak_per_unit = 3 * node + managed + 16, .allocated_per_unit = 4 * node + managed + 16,
              .which = ms_which()};
    Result r = memory_linearity::measure(gen, parse, o);
    char extra[160];
    std::snprintf(extra, sizeof extra, " sizeof_node=%zu sizeof_managed=%zu bound_peak=%.1f bound_allocated=%.1f",
                  sizeof(txt::detail::html::Node), sizeof(txt::detail::HtmlNodeData), o.peak_per_unit, o.allocated_per_unit);
    ms_line("T3", "per_element=" + ms_fields(r) + extra);
    if (r.skipped) {
        GTEST_SKIP() << r.reason;
    }
    EXPECT_TRUE(r.ok) << r.describe();
}

// memory survey T4: measured 52 B managed per byte of NULs (an error per byte) on 675b0e0e2; fixed in close-txt
//
// With collect_errors every parse error becomes an html_parse_error whose
// code is a managed copy of a constant (txt/html.h, HtmlBuilder::document:
// string(t.errors[k].code)), about 25 characters each. Shape: n NUL bytes
// (the tokenizer's unexpected-null-character, and the tree's in body, both
// per byte; the NUL itself is ignored: no node). n = 4096 and 16 384, unit =
// an input byte, managed memory only (the copies; skipped in Release, where
// it is not counted). The errors a byte, e, are counted from a parse of 1000
// NULs, not assumed.
//
// The fix (part 1): one managed string per distinct code and document. The
// managed memory a byte is then the errors' array alone, e x
// sizeof(html_parse_error) (an exact dynamic_array), + 2 for its rounding.
// Today: e x (16 + a string object of about 48 bytes).
TEST(TxtMemorySurvey, T4_ParseErrorCodesCopied) {
    txt::html_options opts;
    opts.collect_errors = true;
    double e = 0;
    {
        auto probe = txt::html_document::parse(ms_s(std::string(1000, '\0')), opts);
        e = double(probe.errors().size()) / 1000;
    }
    auto gen = [](size_t n) { return ms_s(std::string(n, '\0')); };
    auto parse = [&opts](const string& text) { return txt::html_document::parse(text, opts); };
    const double bound = e * double(sizeof(txt::html_parse_error)) + 2;
    Options o{.n = 4096, .factor = 4, .peak_per_unit = bound, .allocated_per_unit = bound, .which = memory_linearity::memory::managed};
    Result r = memory_linearity::measure(gen, parse, o);
    char extra[96];
    std::snprintf(extra, sizeof extra, " errors_per_byte=%.3f bound=%.1f", e, bound);
    ms_line("T4", "managed=" + ms_fields(r) + extra);
    if (r.skipped) {
        GTEST_SKIP() << r.reason;
    }
    EXPECT_TRUE(r.ok) << r.describe();
}

// memory survey T5: measured 9.5 KB peak, 15.8 KB allocated per nested element on 675b0e0e2; fixed in close-txt
//
// Past MemoAfter steps the CSS matcher remembers its descendant walks per
// (complex, k, anchor) key in a std::unordered_map of every node passed
// (txt/css.h: CssMatcher::_walks, any_before). A first compound that matches
// nothing ("x div div ... div") makes every walk false, so each of the K-1
// keys fills with every element: N x (K-1) entries of about 40-48 bytes (a
// node of the map and its bucket). Selector "x" + " div" x 200 (201
// compounds) over n nested <div>s, n = 500 and 2000 (the document parsed
// before, not measured), unit = an element. Measured: css_selector::select,
// unmanaged (the memo; in both builds).
//
// The fix (part 1): elements numbered once per selection, each (complex, k)
// memo two bits an element in a flat vector: 200 x 2 / 8 = 50 bytes an
// element, twice that at the vector's doubling (peak), 4 times allocated in
// all, + 16 for the walk's own vectors. Today: about 8 KB an element.
TEST(TxtMemorySurvey, T5_SelectorWalkMemo) {
    const size_t compounds = 201;
    std::string text = "x";
    for (size_t k = 1; k < compounds; ++k) {
        text += " div";
    }
    auto sel = txt::css_selector::parse(ms_s(text));
    ASSERT_TRUE(sel.has_value());
    auto gen = [](size_t n) {
        std::string t;
        for (size_t i = 0; i < n; ++i) {
            t += "<div>";
        }
        return txt::html_document::parse(ms_s(t));
    };
    auto matching = [&sel](const txt::html_document& d) { return sel->select(d); };
    const double memo = 2.0 * double(compounds - 1) / 8;
    Options o{.n = 500, .factor = 4, .peak_per_unit = 2 * memo + 16, .allocated_per_unit = 4 * memo + 16,
              .which = memory_linearity::memory::unmanaged};
    Result r = memory_linearity::measure(gen, matching, o);
    ms_line("T5", "per_element=" + ms_fields(r));
    if (r.skipped) {
        GTEST_SKIP() << r.reason;
    }
    EXPECT_TRUE(r.ok) << r.describe();
}

// memory survey T5: measured 5.0 MB peak from 4092 bytes on 675b0e0e2; fixed in close-txt
//
// The fuzz-sized case, as the css_fuzz seed memory-survey-T5 has it: the
// selector "x" + " div" x 200 (801 bytes), a NUL, "<div>" x 658 (3290
// bytes), 4092 bytes in all: about 658 x 200 - 200^2 / 2 = 111 600 memo
// entries, about 5 MB (part 1: 4.8 MB). Measured: select alone (unmanaged:
// the memo). Bound: the fuzz bound, 64 x 4092 + 1 MiB (1.31 MB); after the
// fix 658 x 50 bytes.
TEST(TxtMemorySurvey, T5_SelectorWalkMemoFuzzShape) {
    std::string text = "x";
    for (int k = 0; k < 200; ++k) {
        text += " div";
    }
    std::string html;
    for (int i = 0; i < 658; ++i) {
        html += "<div>";
    }
    auto sel = txt::css_selector::parse(ms_s(text));
    ASSERT_TRUE(sel.has_value());
    auto doc = txt::html_document::parse(ms_s(html));
    (void)sel->select(doc);   // what a process makes once (above)
    memory_meter m;
    auto found = sel->select(doc);
    m.stop();
    const size_t input = text.size() + 1 + html.size();
    ms_line("T5", "fuzz_shape input=" + std::to_string(input) + " found=" + std::to_string(found.size()) + " " + ms_fields(m));
    EXPECT_TRUE(found.empty());
    if (memory_meter::bounds_checked) {
        EXPECT_LE(m.peak_bytes(), ms_fuzz_bound(input));
    }
}

// memory survey T6: measured 3.6 KB peak, 6.3 KB allocated per pattern byte; growth ratio 8 for 4x on 675b0e0e2; fixed in close-txt
//
// multi_search's automaton is a dense table of states x byte classes
// (txt/multi_search.h: MultiSearchData::next, add_state), 4 bytes a class: up
// to 1 KB a state when the patterns use every byte value, and patterns of
// random bytes are nearly a state a byte. Shape: 16 patterns of n/16 bytes
// over the byte values 0-254 (the first 255 bytes of the stream every one of
// them once, so that there are 256 classes at both sizes, the rest random;
// not all 256 values: the 256th distinct byte would wrap class_of, a
// uint8_t, to 0 — a defect of its own, reported beside this survey), n =
// 4096 and 16 384, unit = a pattern byte. Measured: the multi_searcher's construction, unmanaged (the
// tables are std::vectors inside the managed data; in both builds).
//
// The fix (part 1): dense rows only for shallow states, the rest sparse
// (an edge of 5 bytes, most states have one) beside the output, link and
// depth words (12 bytes) and the build's fail and queue (8): about 25 bytes
// a state, 64 with the vectors' doubling (peak), 128 allocated in all.
// Today: 1 KB and more a byte.
TEST(TxtMemorySurvey, T6_DenseAutomaton) {
    auto gen = [](size_t n) {
        std::mt19937 rng(6);
        std::string stream(n, '\0');
        for (size_t j = 0; j < n; ++j) {
            stream[j] = char(j < 255 ? uint8_t(j) : uint8_t(rng() % 255));
        }
        vector<string> patterns;
        const size_t each = n / 16;
        for (size_t k = 0; k < 16; ++k) {
            patterns.push_back(string(std::string_view(stream).substr(k * each, each)));
        }
        return patterns;
    };
    auto build = [](const vector<string>& patterns) { return txt::multi_searcher(patterns); };
    Options o{.n = 4096, .factor = 4, .peak_per_unit = 64, .allocated_per_unit = 128, .which = memory_linearity::memory::unmanaged};
    Result r = memory_linearity::measure(gen, build, o);
    ms_line("T6", "per_pattern_byte=" + ms_fields(r));
    if (r.skipped) {
        GTEST_SKIP() << r.reason;
    }
    EXPECT_TRUE(r.ok) << r.describe();
}

// memory survey T7: measured growth ratio 22.6 for 4x input (quadratic), 20.7 KB peak per unit at 4000 on 675b0e0e2; fixed in close-txt
//
// align_tabs pads every cell of a column block to the block's widest cell
// (src/txt/tab_writer.cpp: TabCore::format), so one wide cell over lines that
// keep the column ("\t\n", 2 bytes) makes width x lines of output: the
// output is quadratic in the input, as Go's text/tabwriter's (the owner's
// decision, DESIGN 564 point 5: no cap on a column's width). What the fix
// owes is the memory: the output held once, in the string returned, and
// nothing else past the input's own structures. Shape: "x" x n + "\t\n" +
// "\t\n" x n (3n + 2 bytes), n = 1000 and 4000, default options (pad_char ' ',
// padding 1). Measured: align_tabs (in Debug the managed result too).
//
// Bound: the output's bytes once (the result's object, written straight
// into: TextOut::expect), and per byte of input what the cells cost: two
// TabCells of 24 bytes a line (the tab-ended empty cell and the line's
// last one; std::vector doubling: 3 at a reallocation, 4 allocated), the
// line's start (8, the same), block_of (4, exact), the buffer's copy of the
// text (1, doubling: 3): 144 + 24 + 4 + 3 = 175 a line, 3 bytes, about 60 a
// byte; + 64 KiB. Before: the output in a std::string grown by doubling
// (up to 3 x) and its managed copy (1 x).
TEST(TxtMemorySurvey, T7_TabBlockOutputHeldOnce) {
    for (size_t n : {size_t(1000), size_t(4000)}) {
        std::string t(n, 'x');
        t += "\t\n";
        for (size_t i = 0; i < n; ++i) {
            t += "\t\n";
        }
        const string text = ms_s(t);
        (void)txt::align_tabs(text);   // what a process makes once (above)
        memory_meter m;
        auto out = txt::align_tabs(text);
        m.stop();
        const size_t output = out.size();
        const size_t bound = output + 64 * text.size() + (size_t(64) << 10);
        ms_line("T7", "n=" + std::to_string(n) + " input=" + std::to_string(text.size()) + " output=" + std::to_string(output) +
                          " bound=" + std::to_string(bound) + " " + ms_fields(m));
        // n + 1 lines of the column's width n + 1 and a line feed
        EXPECT_EQ(output, (n + 1) * (n + 2)) << "the output's size";
        if (memory_meter::bounds_checked) {
            EXPECT_LE(m.peak_bytes(), bound);
            EXPECT_LE(m.allocated_bytes(), bound + 64 * text.size());
        }
    }
}

// memory survey T7: measured 7.3 MB peak, 2.1 MB output from 4092 bytes on 675b0e0e2; fixed in close-txt
//
// The fuzz-sized case, as the tab_writer_fuzz seed memory-survey-T7 has it
// (option bytes 0x40 0x00 0x00: padding 1, pad_char ' ', no flags): "x" x 2000
// + "\t\n" + "\t\n" x 1045, 4092 bytes, 1046 lines of 2001 padded bytes and
// the line feed, 2.09 MB of output (part 1: 6 MB with the std::string's
// growth and the managed copy). Measured: align_tabs. Bound: the tab_writer
// harness's row of tests/fuzz/memory_bounds.txt (a unit of the input and
// the output: 8 x (4092 + the output) + 1 MiB), which this is held to
// well under: the output once and 64 bytes an input byte + 64 KiB, as above.
TEST(TxtMemorySurvey, T7_TabBlockFuzzShape) {
    std::string t(2000, 'x');
    t += "\t\n";
    for (int i = 0; i < 1045; ++i) {
        t += "\t\n";
    }
    const string text = ms_s(t);
    (void)txt::align_tabs(text);   // what a process makes once (above)
    memory_meter m;
    auto out = txt::align_tabs(text);
    m.stop();
    ms_line("T7", "fuzz_shape input=" + std::to_string(text.size()) + " output=" + std::to_string(out.size()) + " " + ms_fields(m));
    EXPECT_EQ(out.size(), size_t(1046) * 2002);
    if (memory_meter::bounds_checked) {
        EXPECT_LE(m.peak_bytes(), out.size() + 64 * text.size() + (size_t(64) << 10));
    }
}

// memory survey T8: measured capacity 3.1-3.3 x size for to_utf32/to_utf16/encode on 675b0e0e2; fixed in close-txt
//
// encode, to_utf16 and to_utf32 size their result for the worst case
// (txt/encoding.h: out.resize(v.size() * 2 / 3 / 4, or v.size())) and resize
// it down to what was written, and sgcl::vector::resize down keeps the
// capacity (core/vector.h: resize destroys, never reallocates): the result
// holds the worst case for its life. Input: n = 100 000 x U+4E2D (300 000
// bytes); also the same text and one invalid byte to UTF-8. Measured: the
// results' capacity against their size (no meter: what is held, in both
// builds).
//
// The fix (part 1): copy into an exact buffer when under half is used, as
// decode does (StringAccess::bounded), or shrink_to_fit: capacity <= 2 x
// size. Today 3x: to_utf32 1.2 MB for 400 KB, to_utf16 600 KB for 200 KB,
// utf32le 1.2 MB for 400 KB, utf8 with an invalid byte 900 KB for 300 KB.
TEST(TxtMemorySurvey, T8_WorstCaseCapacityKept) {
    std::string cjk;
    for (int i = 0; i < 100000; ++i) {
        cjk += "\xE4\xB8\xAD";   // U+4E2D
    }
    const string text = ms_s(cjk);
    const string invalid = ms_s(cjk + "\xFF");
    auto u32 = txt::to_utf32(text);
    auto u16 = txt::to_utf16(text);
    auto e32 = txt::encode(text, txt::encoding::utf32le);
    auto e8 = txt::encode(invalid, txt::encoding::utf8);
    char line[512];
    std::snprintf(line, sizeof line,
                  "input=%zu to_utf32={size=%zu capacity=%zu retained=%zu} to_utf16={size=%zu capacity=%zu retained=%zu} "
                  "encode_utf32le={size=%zu capacity=%zu retained=%zu} encode_utf8_invalid={size=%zu capacity=%zu retained=%zu}",
                  text.size(), u32.size(), u32.capacity(), (u32.capacity() - u32.size()) * sizeof(char32_t), u16.size(), u16.capacity(),
                  (u16.capacity() - u16.size()) * sizeof(char16_t), e32.size(), e32.capacity(), e32.capacity() - e32.size(), e8.size(),
                  e8.capacity(), e8.capacity() - e8.size());
    ms_line("T8", line);
    EXPECT_LE(u32.capacity(), 2 * u32.size());
    EXPECT_LE(u16.capacity(), 2 * u16.size());
    EXPECT_LE(e32.capacity(), 2 * e32.size());
    EXPECT_LE(e8.capacity(), 2 * e8.size());
}

// memory survey T9: measured 84 B peak, 101 B allocated per input byte on 675b0e0e2; fixed in close-txt
//
// diff_chars keeps a 16-byte Unit for each code point (txt/diff.h: chars_of,
// a std::vector without a reserve: doubling), interns them through an
// open-addressing table of 32-byte slots at a power of two >= 2 x the units
// (intern: 64-128 bytes a unit), then an int id and a mark a unit. Shape:
// two texts of n/2 random letters, the second the first with its middle
// letter changed (the edit script is three edits: the output is constant),
// n = 65 536 and 262 144, unit = an input byte (a and b together). Measured:
// diff_chars, unmanaged (in both builds).
//
// The fix (part 1): a code point is its own id (no table), units as
// uint32_t begin offsets reserved exactly (4), the ids (4) and the marks (1):
// 9 bytes a unit; Myers' arrays are sized by the cost limit (the square
// root of the units), not by the units. Bound 20 peak (part 1), 32 allocated
// (a doubling of the 9 bytes). Today: 100-180.
TEST(TxtMemorySurvey, T9_DiffCharsScratch) {
    auto gen = [](size_t n) {
        std::string a = ms_letters(n / 2, 9, 'a', 26);
        std::string b = a;
        b[b.size() / 2] = b[b.size() / 2] == 'a' ? 'b' : 'a';
        return MsTexts{ms_s(a), ms_s(b)};
    };
    auto diff = [](const MsTexts& t) { return txt::diff_chars(t.a, t.b); };
    Options o{.n = 65536, .factor = 4, .peak_per_unit = 20, .allocated_per_unit = 32, .which = memory_linearity::memory::unmanaged};
    Result r = memory_linearity::measure(gen, diff, o);
    ms_line("T9", "per_byte=" + ms_fields(r));
    if (r.skipped) {
        GTEST_SKIP() << r.reason;
    }
    EXPECT_TRUE(r.ok) << r.describe();
}

// memory survey T10: measured 8 B -> a 100,001-digit result, 360 KB peak on 675b0e0e2; fixed in close-txt
//
// The scientific style's exponent (capped at 100 000) is spelled out as zeros
// in the exact decimal text (src/txt/number_parse.cpp: NumberParser::canonical):
// "1E100000", 8 bytes, makes a 100 001-byte result. The owner kept the
// contract of the exact value, bounded by the existing limit of the exponent
// (DESIGN 564 point 6; docs/sgcl/txt/parse_decimal.md says so). What the fix
// owes is the call's memory: the decimal text written once into a buffer of
// its size and copied once into the result (before: the zeros, the digits and
// their concatenation as temporaries, then the copy, 3.6 x the result).
// Measured: parse_decimal("1E100000", "en", scientific), the whole call
// (unmanaged, and managed in Debug), against the same call on "1E5", both
// after one call that makes what a thread makes once. Bound: the result at
// most the digits and 100 002 bytes; the call's peak the "1E5" call's and
// twice the result (the buffer and the returned string), each rounded up by
// half of it at the most (malloc's 16 KiB steps, the managed size classes),
// + 4 KiB.
TEST(TxtMemorySurvey, T10_ExponentSpelledOut) {
    txt::locale en("en");
    txt::number_options sci{.style = txt::number_style::scientific};
    const string short_exponent("1E5");
    const string long_exponent("1E100000");
    (void)txt::parse_decimal(short_exponent, en, sci);   // what a process makes once (above)
    (void)txt::parse_decimal(long_exponent, en, sci);
    memory_meter m0;
    auto r0 = txt::parse_decimal(short_exponent, en, sci);
    m0.stop();
    memory_meter m1;
    auto r1 = txt::parse_decimal(long_exponent, en, sci);
    m1.stop();
    const size_t result_bound = 1 + 100002;
    const size_t result = r1 ? r1->size() : 0;
    ms_line("T10", "input=" + std::to_string(long_exponent.size()) + " result=" + std::to_string(result) + " small={" + ms_fields(m0) +
                       "} large={" + ms_fields(m1) + "} result_bound=" + std::to_string(result_bound));
    ASSERT_TRUE(r0.has_value());
    ASSERT_TRUE(r1.has_value());
    EXPECT_EQ(result, 100001u);   // the exact value: a one and 100 000 zeros
    EXPECT_LE(result, result_bound);
    // malloc's medium blocks are rounded up to 16 KiB on macOS and the
    // managed string to its size class (100 001 bytes take 131 072 in
    // Debug): each of the two up to half the result more
    if (memory_meter::bounds_checked) {
        EXPECT_LE(m1.peak_bytes(), m0.peak_bytes() + 3 * result + 4096);
    }
    // past the limit the text is refused
    EXPECT_FALSE(txt::parse_decimal(string("1E100001"), en, sci).has_value());
}

// memory survey T11: measured 147 MB of thread lists for a 1,126-byte pattern over 305 bytes on 675b0e0e2; fixed in close-txt
//
// A match with captures runs every group's slots in every live thread
// (txt/detail/regex_vm.h: rows of ncap words), and a list that outgrows its
// first 16 rows moves to a block of Program::listed rows (_grow:
// make_unique_for_overwrite, operator new, counted at its full size; the
// rows nobody writes are not resident, 21.7 MB resident by the team's
// measure for 2000 b's). The pattern of the module's own test: "(a?)" x 250
// + "b{1000}" x 18 (listed > 18 000 rows, ncap = 502), over "hello" + "b" x
// 300 (a few hundred live threads). Measured: regex::find (ncap = every
// group), unmanaged; the matcher's first block is the thread's lent scratch
// (malloc), counted by neither.
//
// The fix (part 1): copy-on-write capture sets, or captures in a second pass
// with a budget of max(1 MB, 64 x (pattern + text)) on rows x ncap. Bound:
// that budget + 64 KiB (the slots of find, ncap words, and what the match
// keeps). Today: two blocks of 18 000 x 502 words, about 146 MB counted.
TEST(TxtMemorySurvey, T11_ThreadListsOfAllGroups) {
    std::string pattern;
    for (int i = 0; i < 250; ++i) {
        pattern += "(a?)";
    }
    for (int i = 0; i < 18; ++i) {
        pattern += "b{1000}";
    }
    auto re = txt::regex::compile(ms_s(pattern));
    ASSERT_TRUE(re.has_value());
    const string text = ms_s("hello" + std::string(300, 'b'));
    (void)re->find(text);   // what a process makes once (above)
    memory_meter m;
    auto found = re->find(text);
    m.stop();
    const size_t bound = std::max<size_t>(size_t(1) << 20, 64 * (pattern.size() + text.size())) + (size_t(64) << 10);
    ms_line("T11", "pattern=" + std::to_string(pattern.size()) + " input=" + std::to_string(text.size()) + " matched=" +
                       std::to_string(int(found.has_value())) + " " + ms_fields(m) + " bound=" + std::to_string(bound));
    EXPECT_FALSE(found.has_value());
    if (memory_meter::bounds_checked) {
        EXPECT_LE(m.unmanaged().peak_bytes, bound);
    }
}

// memory survey T12: measured 328 B managed per U+FDFA byte on 675b0e0e2; fixed in close-txt
//
// collated_text keeps every collation element with the byte offsets of the
// text it came from (txt/collate.h: detail::Placed, 20 bytes: an 8-byte
// Element, two 5-byte offsets, flags), so U+FDFA (3 bytes, 18 elements)
// keeps 18 copies of the same offsets. The places vector is managed,
// reserved at the text's bytes and then doubling past it: 6 elements a byte
// take it n -> 2n -> 4n -> 8n, 15 elements allocated a byte (the managed
// peak is what was allocated). Shape: U+FDFA x n/3, n = 3000 and 12 000
// bytes, unit = a byte. Measured: collated_text(root collator, text),
// managed (skipped in Release).
//
// The fix (part 1): offsets once per code point beside elements of
// sizeof(Element) + a flag byte: with the same growth 15 x (sizeof(Element)
// + 1) a byte, and the code point's two offsets (10 bytes a code point,
// under 4 x 10 / 3 a byte with a doubling) + 2. 18 elements for U+FDFA is
// the DUCET's expansion of its 18 code points (not checked here: fewer would
// lower today's number and the bound alike). Today: 15 x 20 = 300.
TEST(TxtMemorySurvey, T12_CollationOffsetsPerElement) {
    txt::collator root;
    auto gen = [](size_t n) {
        std::string t;
        for (size_t i = 0; i < n / 3; ++i) {
            t += "\xEF\xB7\xBA";   // U+FDFA
        }
        return ms_s(t);
    };
    auto weigh = [&root](const string& text) { return txt::collated_text(root, text); };
    const double bound = 15.0 * (double(sizeof(txt::detail::Element)) + 1) + 4.0 * 10 / 3 + 2;
    Options o{.n = 3000, .factor = 4, .peak_per_unit = bound, .allocated_per_unit = bound, .which = memory_linearity::memory::managed};
    Result r = memory_linearity::measure(gen, weigh, o);
    char extra[96];
    std::snprintf(extra, sizeof extra, " sizeof_placed=%zu bound=%.1f", sizeof(txt::detail::Placed), bound);
    ms_line("T12", "per_byte=" + ms_fields(r) + extra);
    if (r.skipped) {
        GTEST_SKIP() << r.reason;
    }
    EXPECT_TRUE(r.ok) << r.describe();
}

// memory survey T13: measured 3.2 B peak, 4.0 B allocated per byte of to_string on 675b0e0e2; fixed in close-txt
//
// The serialization is written into a std::string that grows by doubling
// and then copied into the managed result (txt/html.h:
// html_document::to_string; the same in text, inner_html, outer_html,
// sanitize_html): at the last reallocation the old and the new block (1.5-3
// x the output) and then the managed copy (1 x). Shape: n / 64 paragraphs
// "<p>" + 57 x "a" + "</p>" (64 bytes each; the serialization is the input
// and 39 bytes of html/head/body), parsed before; n = 65 536 and 262 144,
// unit = a byte. Measured: to_string, both kinds (skipped in Release: the
// fix moves the bytes from one kind to the other).
//
// The fix (part 1: the module's two-pass rule, note 158): the size first,
// then the text written once into the managed string: 1 byte a byte; or a
// std::string reserved exactly and its copy: 2. Bound: 2 + 0.25 for the
// managed buffer's page rounding, peak and allocated. Today: peak 2.5-4,
// allocated 3-5.
TEST(TxtMemorySurvey, T13_HtmlSerializationCopied) {
    auto gen = [](size_t n) {
        std::string t;
        for (size_t i = 0; i < n / 64; ++i) {
            t += "<p>";
            t.append(57, 'a');
            t += "</p>";
        }
        return txt::html_document::parse(ms_s(t));
    };
    auto serialize = [](const txt::html_document& d) { return d.to_string(); };
    Options o{.n = 65536, .factor = 4, .peak_per_unit = 2.25, .allocated_per_unit = 2.25};
    Result r = memory_linearity::measure(gen, serialize, o);
    ms_line("T13", "to_string_per_byte=" + ms_fields(r));
    if (r.skipped) {
        GTEST_SKIP() << r.reason;
    }
    EXPECT_TRUE(r.ok) << r.describe();
}

// memory survey T13: measured 2.0 B per byte on 675b0e0e2; fixed in close-txt
//
// to_upper_full of an ASCII text in the root locale copies the whole text
// into a std::string, changes it there and copies it into the managed result
// (txt/case.h: detail::ascii_cased): 2 bytes a byte. Shape: n lowercase
// letters, n = 65 536 and 262 144, unit = a byte. Measured: to_upper_full,
// both kinds (skipped in Release).
//
// The fix (part 1): written straight into the managed string
// (StringAccess::filled): 1 byte a byte, + 0.25 for the page rounding.
// Today: 2.
TEST(TxtMemorySurvey, T13_AsciiCaseCopied) {
    auto gen = [](size_t n) {
        std::string t(n, 'a');
        for (size_t i = 0; i < n; ++i) {
            t[i] = char('a' + int(i % 26));
        }
        return ms_s(t);
    };
    auto upper = [](const string& text) { return txt::to_upper_full(text); };
    Options o{.n = 65536, .factor = 4, .peak_per_unit = 1.25, .allocated_per_unit = 1.25};
    Result r = memory_linearity::measure(gen, upper, o);
    ms_line("T13", "to_upper_per_byte=" + ms_fields(r));
    if (r.skipped) {
        GTEST_SKIP() << r.reason;
    }
    EXPECT_TRUE(r.ok) << r.describe();
}

// memory survey T14: measured 262 B peak, 429 B allocated per occurrence on 675b0e0e2; fixed in close-txt
//
// message_format keeps every argument's name three times: in the parser's
// std::vector<std::string> names, appended to MessageData::text (a copy of
// the runs beside the managed pattern), and as a managed string of
// MessageData::names, one per occurrence, never deduplicated
// (txt/message_format.h: MessageParser::argument, MessageParser::make).
// Shape: "{abcdefghijklmnop}" x n (18 bytes an occurrence), n = 1025 and 4100
// (just past a power of two: the vectors' capacity about twice their size at
// both), unit = an occurrence. Measured: message_format::parse, both kinds in
// Debug, the unmanaged part in Release.
//
// The fix (part 1): names as offsets into the pattern, deduplicated (one
// name here, whatever n). What an occurrence costs then is its MfNode in the
// message's node list (a std::vector doubling: 3 while it grows from 1024 to
// 2048, or 4096 to 8192, at the last occurrence; its doublings allocate
// under 4) and in MessageData::nodes, inserted whole, in managed memory
// since DESIGN 886: n nodes in the room of a managed vector (whole 64 KiB
// pages past a page: 1025 x 48 B in one page, 4100 x 48 in four, 4/3 of a
// node an occurrence). Peak 3 x sizeof(MfNode) + that room + 16, allocated
// 4 x sizeof(MfNode) + the room + 16; measured in Debug 207.8 and 255.8 B
// (2026-10-31). Before the fix also 24-72 bytes of std::string slots, 16-32
// of text and in Debug about 40 of managed name.
TEST(TxtMemorySurvey, T14_MessageArgumentNamesCopied) {
    txt::locale en("en");
    auto gen = [](size_t n) {
        std::string t;
        for (size_t i = 0; i < n; ++i) {
            t += "{abcdefghijklmnop}";
        }
        return ms_s(t);
    };
    auto parse = [&en](const string& pattern) { return txt::message_format::parse(pattern, en); };
    const double node = double(sizeof(txt::detail::MfNode));
    auto room = [](size_t k) {
        sgcl::vector<txt::detail::MfNode> v;
        v.reserve(k);
        return double(v.capacity() * sizeof(txt::detail::MfNode));
    };
    const double kept = (room(4100) - room(1025)) / (3 * 1025.0);
    Options o{.n = 1025, .factor = 4, .peak_per_unit = 3 * node + kept + 16, .allocated_per_unit = 4 * node + kept + 16, .which = ms_which()};
    Result r = memory_linearity::measure(gen, parse, o);
    char extra[96];
    std::snprintf(extra, sizeof extra, " sizeof_mfnode=%zu", sizeof(txt::detail::MfNode));
    ms_line("T14", "message_per_occurrence=" + ms_fields(r) + extra);
    if (r.skipped) {
        GTEST_SKIP() << r.reason;
    }
    EXPECT_TRUE(r.ok) << r.describe();
}

// memory survey T14: measured 44.4 B per segment (bound 40) on 675b0e0e2; fixed in close-txt
//
// A stencil's path keeps a managed string for every segment
// (txt/stencil.h: _names.push_back(string(...))), though the texts are
// offsets into _source. Shape: "{{" + ".abcdefghijklmnop" x n + "}}" (17
// bytes a segment), n = 1000 and 4000, unit = a segment. Measured:
// stencil::parse, both kinds (skipped in Release: the copies are managed).
//
// The fix (part 1): a segment an (offset, size) pair of 4-byte words into
// _source, 8 bytes, in a vector that doubles: under 4 x 8 allocated (the
// meter's managed peak is what was allocated) + 8. Today: the vector's slot
// (8, doubling) and a string object of 8 + 16 + 1 bytes in its size class.
TEST(TxtMemorySurvey, T14_StencilPathNamesCopied) {
    auto gen = [](size_t n) {
        std::string t = "{{";
        for (size_t i = 0; i < n; ++i) {
            t += ".abcdefghijklmnop";
        }
        t += "}}";
        return ms_s(t);
    };
    auto parse = [](const string& source) { return txt::stencil::parse(source); };
    Options o{.n = 1000, .factor = 4, .peak_per_unit = 40, .allocated_per_unit = 40};
    Result r = memory_linearity::measure(gen, parse, o);
    ms_line("T14", "stencil_per_segment=" + ms_fields(r));
    if (r.skipped) {
        GTEST_SKIP() << r.reason;
    }
    EXPECT_TRUE(r.ok) << r.describe();
}

// memory survey T15: measured 16.8 MB reserved for a 1 MiB .mo declaring 131,069 strings on 675b0e0e2; fixed in close-txt
//
// The .mo reader reserves the header's count of entries before it has read
// one (txt/catalog.h: catalog::parse_mo, entries.reserve(n)); the count is
// checked only as n x 8 <= the file. A 1 MiB file whose header claims n =
// (size - 20) / 8 entries in tables at offset 20 (both: allowed) and whose
// first string is no string (its NUL would be the magic's first byte):
// parse_mo fails at the first entry, after the reserve of n x
// sizeof(CatalogEntry). Measured: parse_mo, unmanaged.
//
// The fix (part 1): reserve min(n, size / 18) (an entry of two separate
// tables needs two 8-byte rows and two NULs): peak <= (size / 18 + 1) x
// sizeof(CatalogEntry) + 4 KiB (the error). A reserve that waits for the
// strings (growth by doubling) is far under it. Today: n x sizeof, 2.25
// times the bound.
// Bound adjusted with the fix (fix-mem-pa), when the meter counted malloc's
// whole block (malloc_size) and macOS gave a request of 7 456 512 bytes a
// block of 7 471 104 in a fresh process, of 11 010 048 after the suite's
// other tests in Release and of 12 582 912 in Debug (a larger free block
// handed out), so the bound is twice the request and 4 KiB: 14.9 MB,
// against the reserve of 16.8 MB before (n x 128; a valid file of msgfmt's
// is reserved exactly, n <= size / 18 there). Since DESIGN 1109 the meter
// cuts a plain new block of 32 KiB or more to its request's size class
// (memory_meter_new.cpp, to_size_class), 7 471 104 B here; the bound set
// under the old count is kept until it is measured again.
TEST(TxtMemorySurvey, T15_MoReserveBeforeStrings) {
    const size_t size = size_t(1) << 20;
    std::string file(size, '\0');
    auto put = [&](size_t at, uint32_t v) {
        for (int k = 0; k < 4; ++k) {
            file[at + size_t(k)] = char(uint8_t(v >> (8 * k)));
        }
    };
    const uint32_t n = uint32_t((size - 20) / 8);
    put(0, 0x950412deu);   // little-endian magic
    put(4, 0);             // revision
    put(8, n);
    put(12, 20);           // the ids' table
    put(16, 20);           // the translations' table
    const span<const byte> mo(reinterpret_cast<const byte*>(file.data()), file.size());
    (void)txt::catalog::parse_mo(mo);   // what a process makes once (above)
    memory_meter m;
    auto c = txt::catalog::parse_mo(mo);
    m.stop();
    const size_t bound = (size / 18 + 1) * sizeof(txt::detail::CatalogEntry) * 2 + 4096;
    ms_line("T15", "input=" + std::to_string(size) + " declared=" + std::to_string(n) + " sizeof_entry=" +
                       std::to_string(sizeof(txt::detail::CatalogEntry)) + " " + ms_fields(m) + " bound=" + std::to_string(bound));
    EXPECT_FALSE(c.has_value());
    if (memory_meter::bounds_checked) {
        EXPECT_LE(m.unmanaged().peak_bytes, bound);
    }
}

// memory survey T16: measured sizeof MarkdownNodeData 80 (bound 64), BlockState 64 (bound 40); 581 B peak per paragraph on 675b0e0e2; fixed in close-txt
//
// Every managed Markdown node carries the url, title and info of links and
// code blocks (txt/markdown.h: MarkdownNodeData, three string words), and
// every block state of the reader the aligns of a table
// (src/txt/detail/markdown.h: BlockState, a std::vector). The rule (DESIGN 554:
// frames hold only their kind's fields) is a size: the fixed
// MarkdownNodeData is its scalars (kind, align, checked, ordered, tight,
// header: 6 bytes; level, start, index: 12; 24 at the words' alignment), the
// literal, the children, the parent and one word of a side record for the
// link and code fields; the fixed BlockState is its 8 ints and 3 one-byte
// fields and an int index of the table's aligns, 40 at an int's alignment.
// Today 16 bytes more a node and 24 a block. The managed bytes a paragraph
// ("a\n\n" x n, n = 1000 and 4000; a paragraph and its text: two nodes) are
// printed for the record, not asserted.
TEST(TxtMemorySurvey, T16_MarkdownNodeFields) {
    auto gen = [](size_t n) {
        std::string t;
        for (size_t i = 0; i < n; ++i) {
            t += "a\n\n";
        }
        return ms_s(t);
    };
    auto parse = [](const string& text) { return txt::markdown_document::parse(text); };
    Options o{.n = 1000, .factor = 4, .peak_per_unit = MsOpen, .allocated_per_unit = MsOpen, .which = ms_which()};
    Result r = memory_linearity::measure(gen, parse, o);
    // the parent and the side record's word: a tracked word each
    const size_t node_bound = 24 + sizeof(string) + sizeof(dynamic_array<txt::markdown_node>) +
                              2 * sizeof(tracked_ptr<const txt::detail::MarkdownNodeData>);
    const size_t state_bound = 40;
    char extra[192];
    std::snprintf(extra, sizeof extra, " sizeof_node=%zu node_bound=%zu sizeof_block_state=%zu state_bound=%zu",
                  sizeof(txt::detail::MarkdownNodeData), node_bound, sizeof(txt::detail::md::BlockState), state_bound);
    ms_line("T16", "per_paragraph=" + ms_fields(r) + extra);
    EXPECT_LE(sizeof(txt::detail::MarkdownNodeData), node_bound);
    EXPECT_LE(sizeof(txt::detail::md::BlockState), state_bound);
}

// memory survey T17: measured 32 B per pattern byte on 675b0e0e2; fixed in close-txt
//
// Levenshtein over bytes (an ASCII text) of a pattern past 64 bytes keeps a
// row of bit masks for every byte value, 256 x words words
// (txt/distance.h: Masks<unsigned char>, _rows.assign(256 * _words, 0)):
// 32 bytes a byte of the shorter text, whatever bytes it has. Shape: two
// texts of n random letters of {a, b} (different seeds, the ends made
// different so nothing is trimmed), n = 4096 and 16 384, unit = a byte of
// the pattern. Measured: levenshtein, unmanaged (in both builds).
//
// The fix (part 1): rows for the bytes the pattern has (2) and one zero row,
// 3 x 8 bytes a 64-byte block (0.375 a byte), beside the two words a block of
// the vertical deltas (vps, vns: 0.25): 0.625 bytes a byte, bound 1 peak
// and allocated (both exact). Today: 32.25.
TEST(TxtMemorySurvey, T17_LevenshteinByteRows) {
    auto gen = [](size_t n) {
        std::string a = ms_letters(n, 17, 'a', 2);
        std::string b = ms_letters(n, 71, 'a', 2);
        a.front() = 'a';
        b.front() = 'b';
        a.back() = 'a';
        b.back() = 'b';
        return MsTexts{ms_s(a), ms_s(b)};
    };
    auto edits = [](const MsTexts& t) { return txt::levenshtein(t.a, t.b); };
    Options o{.n = 4096, .factor = 4, .peak_per_unit = 1, .allocated_per_unit = 1, .which = memory_linearity::memory::unmanaged};
    Result r = memory_linearity::measure(gen, edits, o);
    ms_line("T17", "per_pattern_byte=" + ms_fields(r));
    if (r.skipped) {
        GTEST_SKIP() << r.reason;
    }
    EXPECT_TRUE(r.ok) << r.describe();
}

// The compiled forms keep their tables in managed
// memory (DESIGN 886: a handle let go of is counted by the collector's
// trigger): the plain memory an object keeps, held. The figures of the base
// (ef05910dd), by malloc's count of its bytes in use over the same objects (a
// probe): multi_searcher of 100 words 9946 B,
// catalog of 50 messages 2544 B, message_format 628 B, regex_set of 10
// patterns 9512 B, transliterator 675 B, tab_writer with 100 lines pending
// 19460 B. A regex's program and regex_set's joined one are managed too
// since DESIGN 1378: 0 B of plain memory an object for both (at 722e5efc8
// a regex of a pattern of a class and a counted repetition kept 1 680 B,
// regex_set of 10 patterns 2 720 B, the program's instructions and
// classes; the bound of both, 256, fails there). What stays plain: each
// object's few small fields. The tab_writer's block, managed by DESIGN 886,
// is counted plain memory since DESIGN 1419 (malloc's, which this figure
// would read): its test is TabWriter_Tests.AWriterLetGoOfMidTableIsCounted
TEST(TxtMemorySurvey, CompiledFormsKeepTheirTablesInManagedMemory) {
    EXPECT_LT(plain_bytes_per_object("regex, a class and a counted repetition", 300, [](size_t i) {
        return txt::regex::compile(sgcl::string(std::string_view("w" + std::to_string(i % 3) + "[a-z\\p{Greek}]+\\d{2,40}"))).value();
    }), 256.0);
    EXPECT_LT(plain_bytes_per_object("multi_searcher, 100 words", 200, [](size_t i) {
        sgcl::vector<sgcl::string> w;
        for (int k = 0; k < 100; ++k) {
            w.push_back(sgcl::string(std::string_view("word" + std::to_string(k + i % 3))));
        }
        return txt::multi_searcher(w);
    }), 256.0);
    EXPECT_LT(plain_bytes_per_object("catalog, 50 messages", 200, [](size_t i) {
        std::string t = "msgid \"\"\nmsgstr \"Plural-Forms: nplurals=3; plural=(n==1 ? 0 : n%10>=2 && n%10<=4 && (n%100<10 || n%100>=20) ? 1 : 2);\\n\"\n";
        for (int k = 0; k < 50; ++k) {
            t += "msgid \"m" + std::to_string(k + i) + "\"\nmsgstr \"t" + std::to_string(k) + "\"\n";
        }
        return txt::catalog::parse_po(sgcl::string(std::string_view(t))).value();
    }), 256.0);
    EXPECT_LT(plain_bytes_per_object("message_format", 500, [](size_t i) {
        return txt::message_format::parse(sgcl::string(std::string_view("{n, plural, one {# file} other {# files " + std::to_string(i % 10) + "}} in {dir}")),
                                          txt::locale()).value();
    }), 64.0);
    EXPECT_LT(plain_bytes_per_object("regex_set, 10 patterns", 300, [](size_t i) {
        sgcl::vector<sgcl::string> p;
        for (int k = 0; k < 10; ++k) {
            p.push_back(sgcl::string(std::string_view("w" + std::to_string(k + i % 3) + "[a-z]+\\d{2}")));
        }
        return txt::regex_set::compile(p).value();
    }), 256.0);
    EXPECT_LT(plain_bytes_per_object("transliterator, four rules", 500, [](size_t i) {
        return txt::transliterator::from_rules(sgcl::string(std::string_view("a > b; c > d" + std::to_string(i % 7) + "; [x-z] > q; ab > ba;"))).value();
    }), 128.0);
}
