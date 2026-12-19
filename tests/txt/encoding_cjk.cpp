//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// txt::encoding's multi byte encodings (DESIGN 538, [25]) and txt::decoder.
// The tables are the WHATWG's own indexes; the oracle is golang.org/x/text,
// an implementation of the same standard from other hands
// (tests/txt/encoding_cjk_tests.h), and the error handling is held to the
// standard's algorithms case by case.
#include <tests/common/memory_meter.h>
#include <tests/types.h>
#include <tests/txt/encoding_cjk_tests.h>

#include <sgcl/txt/encodings/all.h>

#include <algorithm>
#include <cstring>
#include <set>
#include <string>
#include <tuple>
#include <vector>

namespace {
    uint64_t fnv(const void* p, size_t n, uint64_t h = 14695981039346656037ull) {
        auto* b = static_cast<const uint8_t*>(p);
        for (size_t i = 0; i < n; ++i) {
            h ^= b[i];
            h *= 1099511628211ull;
        }
        return h;
    }

    vector<byte> bytes(std::initializer_list<int> list) {
        vector<byte> out;
        for (int b : list) {
            out.push_back(byte(b));
        }
        return out;
    }

    std::string str(const vector<byte>& v) {
        return std::string(reinterpret_cast<const char*>(v.data()), v.size());
    }

    txt::encoding named(const char* name) {
        auto e = txt::encoding_from_name(string(name));
        EXPECT_TRUE(e.has_value()) << name;
        return e ? *e : txt::encoding::utf8;
    }

    // The cells where the Encoding Standard and Go differ by a rule of the
    // standard (ucd::CjkExempts, found by tools/encoding_cjk_oracle.go from
    // the standard's index files, never from this library): the comparison
    // with Go leaves out these cells alone, and every one of them is held
    // to the standard's rule below (ExemptCellsFollowTheStandard)
    bool exempt(const char* encoding, char kind, uint32_t cell) {
        // the ranges are written in ascending order of cell within one
        // encoding and kind: the last one starting at or before the cell
        static const auto sorted = [] {
            std::vector<const ucd::CjkExempt*> all;
            for (const auto& x : ucd::CjkExempts) {
                all.push_back(&x);
            }
            std::stable_sort(all.begin(), all.end(), [](auto* a, auto* b) {
                int c = std::strcmp(a->encoding, b->encoding);
                return c ? c < 0 : a->kind != b->kind ? a->kind < b->kind : a->first < b->first;
            });
            return all;
        }();
        auto it = std::upper_bound(sorted.begin(), sorted.end(), std::make_tuple(encoding, kind, cell),
                                   [](const auto& key, const ucd::CjkExempt* x) {
                                       int c = std::strcmp(std::get<0>(key), x->encoding);
                                       return c ? c < 0 : std::get<1>(key) != x->kind ? std::get<1>(key) < x->kind
                                                                                       : std::get<2>(key) < x->first;
                                   });
        if (it == sorted.begin()) {
            return false;
        }
        auto* x = *--it;
        return std::strcmp(x->encoding, encoding) == 0 && x->kind == kind && cell <= x->last;
    }

    const char* const Multi[] = {"shift_jis", "euc-jp", "iso-2022-jp", "gbk", "gb18030", "big5", "euc-kr"};
}

TEST(EncodingCjk_Tests, EveryTwoByteSequenceAgainstGo) {
    size_t rows = 0, differences = 0;
    for (const auto& row : ucd::CjkRows) {
        auto e = named(row.encoding);
        uint64_t h = 14695981039346656037ull;
        for (int t = 0x40; t <= 0xFE; ++t) {
            if (row.lead <= 0xFF && exempt(row.encoding, 'd', row.lead << 8 | uint32_t(t))) {
                continue;
            }
            vector<byte> in = row.lead > 0xFF ? bytes({0x8F, int(row.lead & 0xFF), t}) : bytes({int(row.lead), t});
            auto out = txt::decode(in, e, txt::strict);
            if (out) {
                h = fnv(out->data(), out->size(), h);
            } else {
                uint8_t none = 0xFF;
                h = fnv(&none, 1, h);
            }
        }
        if (h != row.hash && ++differences <= 20) {
            ADD_FAILURE() << row.encoding << ": the lead byte 0x" << std::hex << row.lead << " decodes otherwise";
        }
        ++rows;
    }
    EXPECT_EQ(differences, 0u);
    EXPECT_EQ(rows, std::size(ucd::CjkRows));
}

TEST(EncodingCjk_Tests, EveryCodePointAgainstGo) {
    size_t differences = 0;
    for (const auto& block : ucd::CjkBlocks) {
        auto e = named(block.encoding);
        uint64_t h = 14695981039346656037ull;
        for (char32_t c = block.first; c < block.first + 4096; ++c) {
            if ((c >= 0xD800 && c < 0xE000) || exempt(block.encoding, 'e', uint32_t(c))) {
                continue;
            }
            char buf[utf8::max_width];
            string text(std::string_view(buf, utf8::encode(c, buf)));
            auto out = txt::encode(text, e);
            // a '?' that is not the question mark is a character the encoding cannot write
            if (c != U'?' && out.size() == 1 && out[0] == byte('?')) {
                uint8_t none[] = {0x00, 0xFF};
                h = fnv(none, 2, h);
            } else {
                h = fnv(out.data(), out.size(), h);
            }
        }
        if (h != block.hash && ++differences <= 20) {
            ADD_FAILURE() << block.encoding << ": the block of U+" << std::hex << unsigned(block.first)
                          << " encodes otherwise";
        }
    }
    EXPECT_EQ(differences, 0u);
}

// Every cell the comparison with Go leaves out, held to the rule of the
// standard it was left out by (the letters of tools/encoding_cjk_oracle.go):
//  U  the decoder gives a Private Use code point: Shift_JIS 8836..10715 by
//     arithmetic (12.3.1: "0xE000 − 8836 + pointer"), gb18030 by its index;
//     and gb18030 and GBK write such a code point by those rows of the index
//     as two bytes (10.2.2 step 6), which decode to it again
//  J  EUC-JP writes no code point of index jis0212 alone (12.1.2: the
//     encoder asks index jis0208 only)
//  H  Big5 writes no code point whose pointers are all below 5024 (11.1.2:
//     index Big5 pointer excludes them)
//  X  the gb18030 encoder refuses U+E5E5 (10.2.2 step 3)
//  S  Shift_JIS writes U+0080 as 0x80 (12.3.2), and Shift_JIS and
//     EUC-JP write U+00A5 as 0x5C, U+203E as 0x7E and U+2212 as U+FF0D's
//  P, G  the standard's choice of pointer and GB18030-2022: held by
//     EveryCodePointComesBackOrIsTheStandardsOneWayMapping (the code point
//     comes back) and Gb18030WritesItsPrivateUseTable
TEST(EncodingCjk_Tests, ExemptCellsFollowTheStandard) {
    size_t cells = 0;
    for (const auto& x : ucd::CjkExempts) {
        auto e = named(x.encoding);
        for (uint32_t cell = x.first; cell <= x.last; ++cell) {
            ++cells;
            if (x.kind == 'd') {
                auto out = txt::decode(bytes({int(cell >> 8), int(cell & 0xFF)}), e, txt::strict);
                if (x.reason == 'U') {     // decoded to the Private Use Area
                    ASSERT_TRUE(out.has_value()) << x.encoding << " " << std::hex << cell;
                    auto c = utf8::decode(out->as_string_view(), 0).first;
                    EXPECT_TRUE(c >= 0xE000 && c <= 0xF8FF) << x.encoding << " " << std::hex << cell;
                }
                continue;
            }
            char buf[utf8::max_width];
            string text(std::string_view(buf, utf8::encode(char32_t(cell), buf)));
            auto out = str(txt::encode(text, e));
            switch (x.reason) {
            case 'U':
                EXPECT_EQ(out.size(), 2u) << x.encoding << " U+" << std::hex << cell;
                EXPECT_EQ(txt::decode(txt::encode(text, e), e), text) << x.encoding << " U+" << std::hex << cell;
                break;
            case 'J':
            case 'H':
            case 'X':
                EXPECT_EQ(out, "?") << x.encoding << " U+" << std::hex << cell;
                break;
            case 'S': {
                std::string want = cell == 0x80 ? "\x80" : cell == 0xA5 ? "\x5C" : cell == 0x203E ? "\x7E"
                                 : str(txt::encode("\uFF0D", e));
                EXPECT_EQ(out, want) << x.encoding << " U+" << std::hex << cell;
                break;
            }
            default:
                break;
            }
        }
    }
    EXPECT_GT(cells, 10000u);
}

// Every code point an encoding writes comes back from the decoder, but for
// the standard's one-way mappings: U+E5E5 (refused), the 18 rows of the
// gb18030 encoder's table (10.2.2 step 5: the bytes decode by the index of
// GB18030-2022), U+00A5, U+203E and U+2212 in Shift_JIS and EUC-JP (written
// as 0x5C, 0x7E and U+FF0D's, which decode to themselves), and ISO-2022-JP's
// half-width katakana (written as the full-width ones, 12.2.2)
TEST(EncodingCjk_Tests, EveryCodePointComesBackOrIsTheStandardsOneWayMapping) {
    auto one_way = [](txt::encoding e, char32_t c) {
        using txt::encoding;
        if ((e == encoding::gb18030 || e == encoding::gbk) && ((c >= 0xE78D && c <= 0xE796) || c == 0xE81E || c == 0xE826
            || c == 0xE82B || c == 0xE82C || c == 0xE832 || c == 0xE843 || c == 0xE854 || c == 0xE864)) {
            return true;
        }
        if ((e == encoding::shift_jis || e == encoding::euc_jp || e == encoding::iso_2022_jp)
            && (c == 0xA5 || c == 0x203E || c == 0x2212)) {
            return e != encoding::iso_2022_jp || c == 0x2212;    // ISO-2022-JP writes ¥ and ‾ in Roman
        }
        return e == encoding::iso_2022_jp && c >= 0xFF61 && c <= 0xFF9F;
    };
    for (auto* name : Multi) {
        auto e = named(name);
        size_t written = 0, failures = 0;
        for (char32_t c = 0; c <= 0x10FFFF; ++c) {
            if ((c >= 0xD800 && c < 0xE000) || one_way(e, c)) {
                continue;
            }
            char buf[utf8::max_width];
            string text(std::string_view(buf, utf8::encode(c, buf)));
            auto out = txt::encode(text, e);
            if (c != U'?' && out.size() == 1 && out[0] == byte('?')) {
                continue;                                            // not written
            }
            ++written;
            if (txt::decode(out, e) != text && ++failures <= 10) {
                ADD_FAILURE() << name << " U+" << std::hex << unsigned(c) << " does not come back";
            }
        }
        EXPECT_EQ(failures, 0u) << name;
        EXPECT_GT(written, 7000u) << name;
    }
}

TEST(EncodingCjk_Tests, TheTextsOfGosTestDataBothWays) {
    for (const auto& t : ucd::CjkTexts) {
        auto e = named(t.encoding);
        string text(t.text);
        auto out = txt::encode(text, e);
        EXPECT_EQ(out.size(), t.encoded_size) << t.encoding;
        EXPECT_EQ(fnv(out.data(), out.size()), t.encoded_hash) << t.encoding;
        auto back = txt::decode(out, e, txt::strict);
        ASSERT_TRUE(back.has_value()) << t.encoding;
        EXPECT_EQ(*back, text) << t.encoding;
        // and in pieces of every size from one to seven bytes
        for (size_t piece = 1; piece <= 7; ++piece) {
            txt::decoder d(e);
            std::string joined;
            for (size_t at = 0; at < out.size(); at += piece) {
                joined += d.decode(out.as_slice().subslice(at, piece)).as_string_view();
            }
            joined += d.finish().as_string_view();
            ASSERT_EQ(joined, std::string(text.as_string_view())) << t.encoding << " in pieces of " << piece;
        }
    }
}

TEST(EncodingCjk_Tests, TheNamesOfTheStandard) {
    using txt::encoding;
    EXPECT_EQ(named("Shift_JIS"), encoding::shift_jis);
    EXPECT_EQ(named("windows-31j"), encoding::shift_jis);
    EXPECT_EQ(named("SJIS"), encoding::shift_jis);
    EXPECT_EQ(named("x-euc-jp"), encoding::euc_jp);
    EXPECT_EQ(named("ISO-2022-JP"), encoding::iso_2022_jp);
    EXPECT_EQ(named("GB2312"), encoding::gbk);
    EXPECT_EQ(named("chinese"), encoding::gbk);
    EXPECT_EQ(named("GB18030"), encoding::gb18030);
    EXPECT_EQ(named("Big5-HKSCS"), encoding::big5);
    EXPECT_EQ(named("ks_c_5601-1987"), encoding::euc_kr);
    EXPECT_EQ(named("windows-949"), encoding::euc_kr);
    EXPECT_STREQ(txt::name_of(encoding::shift_jis), "shift_jis");
    EXPECT_STREQ(txt::name_of(encoding::euc_kr), "euc-kr");
    // the WHATWG's "replacement" labels are no encoding here
    for (const char* name : {"iso-2022-kr", "hz-gb-2312", "iso-2022-cn", "iso-2022-cn-ext"}) {
        EXPECT_FALSE(txt::encoding_from_name(string(name)).has_value()) << name;
    }
    for (auto* name : Multi) {
        EXPECT_TRUE(txt::has_tables(named(name))) << name;
    }
    EXPECT_TRUE(txt::has_tables(encoding::windows1250));
    EXPECT_TRUE(txt::has_tables(encoding::utf8));
}

TEST(EncodingCjk_Tests, TheExamplesOfThePage) {
    string text = "日本語のテキスト";
    EXPECT_EQ(str(txt::encode(text, txt::encoding::shift_jis)),
              "\x93\xFA\x96\x7B\x8C\xEA\x82\xCC\x83\x65\x83\x4C\x83\x58\x83\x67");
    EXPECT_EQ(str(txt::encode(text, txt::encoding::euc_jp)),
              "\xC6\xFC\xCB\xDC\xB8\xEC\xA4\xCE\xA5\xC6\xA5\xAD\xA5\xB9\xA5\xC8");
    EXPECT_EQ(str(txt::encode(text, txt::encoding::iso_2022_jp)),
              "\x1B$BF|K\\8l$N%F%-%9%H\x1B(B");
    EXPECT_EQ(str(txt::encode("中文😀", txt::encoding::gb18030)), "\xD6\xD0\xCE\xC4\x94\x39\xFC\x36");
    EXPECT_EQ(str(txt::encode("中文😀", txt::encoding::gbk)), "\xD6\xD0\xCE\xC4?");
    EXPECT_EQ(str(txt::encode("繁體中文", txt::encoding::big5)), "\xC1\x63\xC5\xE9\xA4\xA4\xA4\xE5");
    EXPECT_EQ(str(txt::encode("한국어", txt::encoding::euc_kr)), "\xC7\xD1\xB1\xB9\xBE\xEE");
}

TEST(EncodingCjk_Tests, ShiftJisAsTheStandardReadsIt) {
    auto d = [](std::initializer_list<int> b) { return txt::decode(bytes(b), txt::encoding::shift_jis); };
    EXPECT_EQ(d({0x5C, 0x7E, 0x80}), "\\~\xC2\x80");                // ASCII as itself, 0x80 is U+0080
    EXPECT_EQ(d({0xA1}), "｡");                                       // half-width katakana
    EXPECT_EQ(d({0xDF}), "ﾟ");
    EXPECT_EQ(d({0x81, 0x20}), "\xEF\xBF\xBD ");                     // a trail that is ASCII is read again
    EXPECT_EQ(d({0x81, 0xFF}), "\xEF\xBF\xBD");                      // one that is not is taken
    EXPECT_EQ(d({0x81}), "\xEF\xBF\xBD");                            // a lead at the end
    EXPECT_EQ(d({0xA0, 0xFD, 0xFE, 0xFF}), "\xEF\xBF\xBD\xEF\xBF\xBD\xEF\xBF\xBD\xEF\xBF\xBD");
    EXPECT_EQ(d({0xF0, 0x40}), "\xEE\x80\x80");                      // the user-defined area: U+E000
    EXPECT_EQ(d({0xF9, 0xFC}), "\xEE\x9D\x97");                      // ... to U+E757, the last of it
    // the encoder: the yen and the overline, the minus, what it cannot write
    EXPECT_EQ(str(txt::encode("¥‾", txt::encoding::shift_jis)), "\\~");
    EXPECT_EQ(str(txt::encode("−", txt::encoding::shift_jis)), "\x81\x7C");
    EXPECT_EQ(str(txt::encode("\xEE\x80\x80", txt::encoding::shift_jis)), "?");   // not written back
    // a code point of the NEC selection of IBM extensions is written by its IBM pointer
    auto sel = txt::decode(bytes({0xED, 0x40}), txt::encoding::shift_jis);
    EXPECT_EQ(str(txt::encode(sel, txt::encoding::shift_jis)).substr(0, 1), "\xFA");
}

TEST(EncodingCjk_Tests, EucJpAsTheStandardReadsIt) {
    auto d = [](std::initializer_list<int> b) { return txt::decode(bytes(b), txt::encoding::euc_jp); };
    EXPECT_EQ(d({0x8E, 0xA1}), "｡");
    EXPECT_EQ(d({0x8E, 0xE0}), "\xEF\xBF\xBD");                      // not katakana: both bytes taken
    EXPECT_EQ(d({0x8F, 0xA2, 0xAF}), "˘");                           // JIS X 0212
    EXPECT_EQ(d({0x8F, 0xA2}), "\xEF\xBF\xBD");
    EXPECT_EQ(d({0xA1, 0x41}), "\xEF\xBF\xBD" "A");
    EXPECT_EQ(str(txt::encode("ｱ", txt::encoding::euc_jp)), "\x8E\xB1");
    // JIS X 0212 is read and never written
    EXPECT_EQ(str(txt::encode("˘", txt::encoding::euc_jp)), "?");
}

TEST(EncodingCjk_Tests, Iso2022JpAndItsStates) {
    auto d = [](std::initializer_list<int> b) { return txt::decode(bytes(b), txt::encoding::iso_2022_jp); };
    EXPECT_EQ(d({'a', 0x1B, '$', 'B', 0x46, 0x7C, 0x1B, '(', 'B', 'b'}), "a日b");
    EXPECT_EQ(d({0x1B, '(', 'J', 0x5C, 0x7E}), "¥‾");                 // Roman
    EXPECT_EQ(d({0x1B, '(', 'I', 0x31}), "ｱ");                        // katakana
    EXPECT_EQ(d({0x1B, '$', '@', 0x46, 0x7C}), "日");                 // the older escape
    // two escapes with nothing between: the second is an error (the output flag)
    EXPECT_EQ(d({0x1B, '(', 'J', 0x1B, '(', 'B', 'a'}), "\xEF\xBF\xBD" "a");
    // an escape nobody knows: the escape is an error, the rest read again
    EXPECT_EQ(d({0x1B, '(', 'Z', 'a'}), "\xEF\xBF\xBD(Za");
    EXPECT_EQ(d({0x0E}), "\xEF\xBF\xBD");
    // a lead at the end of the text, and a byte the state does not read
    EXPECT_EQ(d({0x1B, '$', 'B', 0x46}), "\xEF\xBF\xBD");
    // A byte the trailing byte state does not read is an error and is not read
    // again (the Encoding Standard, 12.2.1, trailing byte, "Otherwise: set
    // ISO-2022-JP decoder state to leading byte and return error"): 46 is a
    // lead, 0A in the trailing state is the one error, and the end in the
    // leading byte state is finished
    EXPECT_EQ(d({0x1B, '$', 'B', 0x46, 0x0A}), "\xEF\xBF\xBD");
    // 30 a lead, 0A the error, 41 a lead again, and the end in the trailing
    // byte state the second error ("end-of-queue: set the state to leading
    // byte and return error")
    EXPECT_EQ(d({0x1B, '$', 'B', 0x30, 0x0A, 0x41}), "\xEF\xBF\xBD\xEF\xBF\xBD");
    EXPECT_EQ(d({0x1B}), "\xEF\xBF\xBD");
    EXPECT_EQ(d({0x1B, '$'}), "\xEF\xBF\xBD$");
    // the encoder: back to ASCII at the end, Roman for the yen, katakana as full width
    EXPECT_EQ(str(txt::encode("日", txt::encoding::iso_2022_jp)), "\x1B$BF|\x1B(B");
    EXPECT_EQ(str(txt::encode("¥a", txt::encoding::iso_2022_jp)), "\x1B(J\\a\x1B(B");
    EXPECT_EQ(str(txt::encode("ｱ", txt::encoding::iso_2022_jp)), "\x1B$B%\"\x1B(B");
    EXPECT_EQ(str(txt::encode("日☃", txt::encoding::iso_2022_jp)), "\x1B$BF|\x1B(B?");
    EXPECT_EQ(str(txt::encode("\x1B", txt::encoding::iso_2022_jp)), "?");
    EXPECT_EQ(str(txt::encode("", txt::encoding::iso_2022_jp)), "");
}

// The gb18030 encoder's table of the Encoding Standard (10.2.2, step 5), row
// by row as the standard prints it: the Private Use code points GB18030-2005
// wrote as two bytes are written so still, by GBK too, though the index of
// GB18030-2022 decodes those bytes as other code points (FE59 is U+9FB4). The
// old encoder sent them to the four byte ranges (U+E81E to 83 36 CA 30, which
// decodes to U+E81F) and GBK wrote '?'
TEST(EncodingCjk_Tests, Gb18030WritesItsPrivateUseTable) {
    struct row {
        char32_t c;
        int lead, trail;
    };
    const row table[] = {
        {0xE78D, 0xA6, 0xD9}, {0xE78E, 0xA6, 0xDA}, {0xE78F, 0xA6, 0xDB}, {0xE790, 0xA6, 0xDC},
        {0xE791, 0xA6, 0xDD}, {0xE792, 0xA6, 0xDE}, {0xE793, 0xA6, 0xDF}, {0xE794, 0xA6, 0xEC},
        {0xE795, 0xA6, 0xED}, {0xE796, 0xA6, 0xF3}, {0xE81E, 0xFE, 0x59}, {0xE826, 0xFE, 0x61},
        {0xE82B, 0xFE, 0x66}, {0xE82C, 0xFE, 0x67}, {0xE832, 0xFE, 0x6D}, {0xE843, 0xFE, 0x7E},
        {0xE854, 0xFE, 0x90}, {0xE864, 0xFE, 0xA0},
    };
    for (auto& r : table) {
        char buf[utf8::max_width];
        string text(std::string_view(buf, utf8::encode(r.c, buf)));
        for (auto e : {txt::encoding::gb18030, txt::encoding::gbk}) {
            EXPECT_EQ(str(txt::encode(text, e)), str(bytes({r.lead, r.trail})))
                << txt::name_of(e) << " U+" << std::hex << unsigned(r.c);
        }
    }
    // and the bytes decode by the index, one way (index gb18030: pointer
    // 7182, A6 D9, is U+FE10; pointer 23775, FE 59, is U+9FB4)
    EXPECT_EQ(txt::decode(bytes({0xA6, 0xD9}), txt::encoding::gb18030), "\uFE10");
    EXPECT_EQ(txt::decode(bytes({0xFE, 0x59}), txt::encoding::gb18030), "\u9FB4");
}

TEST(EncodingCjk_Tests, Gb18030AndGbk) {
    auto d = [](std::initializer_list<int> b) { return txt::decode(bytes(b), txt::encoding::gb18030); };
    EXPECT_EQ(d({0x80}), "€");
    EXPECT_EQ(d({0x81, 0x30, 0x81, 0x30}), "\xC2\x80");              // the first four byte sequence
    EXPECT_EQ(d({0x84, 0x31, 0xA4, 0x39}), "\xEF\xBF\xBF");          // the last of the BMP
    EXPECT_EQ(d({0x90, 0x30, 0x81, 0x30}), "\xF0\x90\x80\x80");      // U+10000
    EXPECT_EQ(d({0xE3, 0x32, 0x9A, 0x35}), "\xF4\x8F\xBF\xBF");      // U+10FFFF
    EXPECT_EQ(d({0xE3, 0x32, 0x9A, 0x36}), "\xEF\xBF\xBD");          // past it
    EXPECT_EQ(d({0x84, 0x31, 0xA5, 0x30}), "\xEF\xBF\xBD");          // between the ranges
    EXPECT_EQ(d({0x81, 0x30, 0x81, 0x20}), "\xEF\xBF\xBD" "0\xEF\xBF\xBD ");   // the bytes read again
    EXPECT_EQ(d({0x81, 0x30, 0x20}), "\xEF\xBF\xBD" "0 ");
    EXPECT_EQ(d({0x81}), "\xEF\xBF\xBD");
    EXPECT_EQ(d({0xFF}), "\xEF\xBF\xBD");
    EXPECT_EQ(str(txt::encode("€", txt::encoding::gbk)), "\x80");
    EXPECT_EQ(str(txt::encode("€", txt::encoding::gb18030)), "\xA2\xE3");
    EXPECT_EQ(str(txt::encode("\xEE\x97\xA5", txt::encoding::gb18030)), "?");   // U+E5E5
    EXPECT_EQ(str(txt::encode("\xF4\x8F\xBF\xBF", txt::encoding::gb18030)), "\xE3\x32\x9A\x35");
    // what gbk decodes is what gb18030 does
    EXPECT_EQ(txt::decode(bytes({0x81, 0x30, 0x81, 0x30}), txt::encoding::gbk), "\xC2\x80");
}

TEST(EncodingCjk_Tests, Big5AndItsFourPairs) {
    auto d = [](std::initializer_list<int> b) { return txt::decode(bytes(b), txt::encoding::big5); };
    EXPECT_EQ(d({0x88, 0x62}), "Ê̄");
    EXPECT_EQ(d({0x88, 0x64}), "Ê̌");
    EXPECT_EQ(d({0x88, 0xA3}), "ê̄");
    EXPECT_EQ(d({0x88, 0xA5}), "ê̌");
    EXPECT_EQ(d({0x87, 0x40}), "䏰");                               // HKSCS
    EXPECT_EQ(d({0x88, 0x45}), "\xF0\xA0\x84\x8C");                  // HKSCS in plane 2: U+2010C
    EXPECT_EQ(d({0xA4, 0x40}), "一");
    EXPECT_EQ(d({0xA4, 0x30}), "\xEF\xBF\xBD" "0");
    EXPECT_EQ(d({0x80}), "\xEF\xBF\xBD");
    // the encoder writes the last pointer of the six written twice
    EXPECT_EQ(str(txt::encode("═", txt::encoding::big5)), "\xF9\xF9");
    EXPECT_EQ(str(txt::encode("一", txt::encoding::big5)), "\xA4\x40");
}

TEST(EncodingCjk_Tests, EucKr) {
    auto d = [](std::initializer_list<int> b) { return txt::decode(bytes(b), txt::encoding::euc_kr); };
    EXPECT_EQ(d({0xB0, 0xA1}), "가");
    EXPECT_EQ(d({0x81, 0x41}), "갂");                                // windows-949's extension
    EXPECT_EQ(d({0x81, 0x30}), "\xEF\xBF\xBD" "0");
    EXPECT_EQ(d({0xFF}), "\xEF\xBF\xBD");
    EXPECT_EQ(d({0x80}), "\xEF\xBF\xBD");
    EXPECT_EQ(str(txt::encode("가갂", txt::encoding::euc_kr)), "\xB0\xA1\x81\x41");
}

TEST(EncodingCjk_Tests, StrictDecodingSaysWhereTheSequenceBegan) {
    auto at = [](txt::encoding e, std::initializer_list<int> b) {
        auto r = txt::decode(bytes(b), e, txt::strict);
        return r ? npos : r.error().offset();
    };
    EXPECT_EQ(at(txt::encoding::shift_jis, {'a', 'b', 0x81, 0x20}), 2u);
    EXPECT_EQ(at(txt::encoding::shift_jis, {'a', 0xFF}), 1u);
    EXPECT_EQ(at(txt::encoding::shift_jis, {'a', 'b', 0x81}), 2u);
    EXPECT_EQ(at(txt::encoding::gb18030, {'a', 0x81, 0x30, 0x81, 0x20}), 1u);
    EXPECT_EQ(at(txt::encoding::euc_jp, {0x8F, 0xA2}), 0u);
    EXPECT_EQ(at(txt::encoding::iso_2022_jp, {'a', 0x0E}), 1u);
    EXPECT_EQ(at(txt::encoding::big5, {0xA4, 0x40, 0xA4, 0x40}), npos);
    auto bad = txt::decode(bytes({0x81, 0x20}), txt::encoding::shift_jis, txt::strict);
    ASSERT_FALSE(bad.has_value());
    EXPECT_EQ(bad.error().from(), txt::encoding::shift_jis);
    EXPECT_EQ(bad.error().message(), "not shift_jis");
}

TEST(EncodingCjk_Tests, EmptyAndTheEdgesOfEveryEncoding) {
    for (auto* name : Multi) {
        auto e = named(name);
        EXPECT_EQ(txt::decode(vector<byte>(), e), "") << name;
        EXPECT_TRUE(txt::encode("", e).empty()) << name;
        auto strict = txt::decode(vector<byte>(), e, txt::strict);
        ASSERT_TRUE(strict.has_value()) << name;
        // ASCII is itself in every one of them
        EXPECT_EQ(txt::decode(bytes({'a', 'Z', '0', ' '}), e), "aZ0 ") << name;
        EXPECT_EQ(str(txt::encode("aZ0 ", e)), "aZ0 ") << name;
        // a character none of them writes
        EXPECT_EQ(str(txt::encode("\xF0\x9F\x98\x80", e)), std::string(e == txt::encoding::gb18030 ? "\x94\x39\xFC\x36" : "?")) << name;
        // every single byte decodes to something valid
        for (int b = 0; b < 256; ++b) {
            auto s = txt::decode(bytes({b}), e);
            EXPECT_TRUE(utf8::valid(s.as_string_view())) << name << " " << b;
        }
    }
}

TEST(EncodingCjk_Tests, ADecoderAcrossPieces) {
    // a character cut between two pieces is finished by the second
    txt::decoder sjis(txt::encoding::shift_jis);
    EXPECT_EQ(sjis.decode(bytes({'a', 0x93})), "a");
    EXPECT_EQ(sjis.decode(bytes({0xFA, 'b'})), "日b");
    EXPECT_EQ(sjis.offset(), 4u);
    EXPECT_EQ(sjis.finish(), "");
    EXPECT_EQ(sjis.offset(), 0u);
    // a lead at the end of the text is U+FFFD at finish
    EXPECT_EQ(sjis.decode(bytes({0x93})), "");
    EXPECT_EQ(sjis.finish(), "\xEF\xBF\xBD");
    // ISO-2022-JP's state goes on
    txt::decoder jis(txt::encoding::iso_2022_jp);
    EXPECT_EQ(jis.decode(bytes({0x1B, '$'})), "");
    EXPECT_EQ(jis.decode(bytes({'B', 0x46})), "");
    EXPECT_EQ(jis.decode(bytes({0x7C, 0x1B, '(', 'B', 'x'})), "日x");
    EXPECT_EQ(jis.finish(), "");
    // UTF-8, UTF-16 and UTF-32 cut anywhere
    txt::decoder u8(txt::encoding::utf8);
    EXPECT_EQ(u8.decode(bytes({0xE6, 0x97})), "");
    EXPECT_EQ(u8.decode(bytes({0xA5})), "日");
    txt::decoder u16(txt::encoding::utf16le);
    EXPECT_EQ(u16.decode(bytes({0x3D, 0xD8, 0x00})), "");
    EXPECT_EQ(u16.decode(bytes({0xDE, 'a'})), "😀");
    EXPECT_EQ(u16.finish(), "\xEF\xBF\xBD");                         // the odd byte
    txt::decoder u32(txt::encoding::utf32be);
    EXPECT_EQ(u32.decode(bytes({0, 1, 0xF6})), "");
    EXPECT_EQ(u32.decode(bytes({0x00})), "😀");
    // a single byte encoding has nothing to carry
    txt::decoder latin2(txt::encoding::iso8859_2);
    EXPECT_EQ(latin2.decode(bytes({0xB1})), "ą");
    EXPECT_EQ(latin2.from(), txt::encoding::iso8859_2);
}

TEST(EncodingCjk_Tests, ADecoderStrictKeepsItsStateOnAnError) {
    txt::decoder d(txt::encoding::shift_jis);
    ASSERT_TRUE(d.decode(bytes({'a', 'b'}), txt::strict).has_value());
    auto bad = d.decode(bytes({'c', 0x81, 0x20}), txt::strict);
    ASSERT_FALSE(bad.has_value());
    EXPECT_EQ(bad.error().offset(), 3u);                              // counted from the first byte given
    EXPECT_EQ(d.offset(), 2u);                                        // as before the call
    auto good = d.decode(bytes({'c', 0x93, 0xFA}), txt::strict);
    ASSERT_TRUE(good.has_value());
    EXPECT_EQ(*good, "c日");
    // a sequence cut short at the end
    ASSERT_TRUE(d.decode(bytes({0x93}), txt::strict).has_value());
    auto end = d.finish(txt::strict);
    ASSERT_FALSE(end.has_value());
    EXPECT_EQ(end.error().offset(), 5u);
    // UTF-8 strict across pieces
    txt::decoder u8(txt::encoding::utf8);
    ASSERT_TRUE(u8.decode(bytes({'a', 0xE6}), txt::strict).has_value());
    auto broken = u8.decode(bytes({'b'}), txt::strict);
    ASSERT_FALSE(broken.has_value());
    EXPECT_EQ(broken.error().offset(), 1u);
}

// A copy clones the state (the owner, 2026-10-17): copied in the middle of a
// sequence, each side finishes it with what it is given, and neither changes
// the other's waiting bytes or offset
TEST(EncodingCjk_Tests, ACopyIsADecoderOfItsOwn) {
    txt::decoder a(txt::encoding::big5);
    EXPECT_EQ(a.decode(bytes({0xA4})), "");                          // a lead waits
    txt::decoder b = a;
    EXPECT_EQ(b.decode(bytes({0x40})), "一");                        // A4 40
    EXPECT_EQ(b.offset(), 2u);
    EXPECT_EQ(a.offset(), 1u);                                       // the original's lead still waits
    EXPECT_EQ(a.decode(bytes({0xA1})), "丑");                        // A4 A1: pointer 5558 of index-big5
    EXPECT_EQ(b.finish(), "");
    EXPECT_EQ(a.offset(), 2u);
    // ISO-2022-JP's state: copied inside the kanji mode
    txt::decoder j(txt::encoding::iso_2022_jp);
    EXPECT_EQ(j.decode(bytes({0x1B, '$', 'B', 0x46})), "");
    txt::decoder k(txt::encoding::utf8);
    k = j;                                                           // a copy by assignment
    EXPECT_EQ(k.from(), txt::encoding::iso_2022_jp);
    EXPECT_EQ(k.decode(bytes({0x7C})), "日");
    EXPECT_EQ(j.decode(bytes({0x7C, 0x1B, '(', 'B'})), "日");        // j still waited on its own second byte
    EXPECT_EQ(k.finish(txt::strict).value(), "");                    // k ends in the kanji mode: nothing waits
    EXPECT_EQ(j.finish(), "");
    // a UTF-8 sequence cut by the piece, cloned
    txt::decoder u(txt::encoding::utf8);
    EXPECT_EQ(u.decode(bytes({0xE6, 0x97})), "");
    txt::decoder v(u);
    EXPECT_EQ(v.decode(bytes({0xA5})), "日");
    EXPECT_EQ(u.finish(), "\xEF\xBF\xBD");                          // the original still holds the cut sequence
    EXPECT_EQ(v.finish(), "");
}

// A move takes the state over; the decoder moved from is empty (it decodes
// nothing, its encoding UTF-8 and its offset 0) until one is assigned to it.
// A self-assignment, by copy or by move, keeps the state
TEST(EncodingCjk_Tests, AMovedFromDecoderAndASelfAssignment) {
    txt::decoder a(txt::encoding::shift_jis);
    EXPECT_EQ(a.decode(bytes({0x93})), "");
    txt::decoder b = std::move(a);
    EXPECT_EQ(b.decode(bytes({0xFA})), "日");                        // the lead came along
    EXPECT_EQ(a.from(), txt::encoding::utf8);                        // NOLINT(bugprone-use-after-move)
    EXPECT_EQ(a.offset(), 0u);                                       // NOLINT(bugprone-use-after-move)
    EXPECT_EQ(a.decode(bytes({'x'})), "");                           // NOLINT(bugprone-use-after-move)
    EXPECT_EQ(a.decode(bytes({'x'}), txt::strict).value(), "");      // NOLINT(bugprone-use-after-move)
    EXPECT_EQ(a.finish(), "");                                       // NOLINT(bugprone-use-after-move)
    EXPECT_EQ(a.finish(txt::strict).value(), "");                    // NOLINT(bugprone-use-after-move)
    txt::decoder c = a;                                              // a copy of an empty one is empty
    EXPECT_EQ(c.decode(bytes({'y'})), "");
    a = b;                                                           // assigned to, a decoder again
    EXPECT_EQ(a.from(), txt::encoding::shift_jis);
    EXPECT_EQ(a.decode(bytes({'z'})), "z");
    txt::decoder d(txt::encoding::euc_kr);
    d = std::move(c);                                                // an empty one moved in empties it
    EXPECT_EQ(d.from(), txt::encoding::utf8);
    // self-assignment
    txt::decoder s(txt::encoding::gb18030);
    EXPECT_EQ(s.decode(bytes({0x81, 0x30})), "");
    auto& alias = s;
    s = alias;
    EXPECT_EQ(s.offset(), 2u);
    s = std::move(alias);
    EXPECT_EQ(s.offset(), 2u);
    EXPECT_EQ(s.decode(bytes({0x81, 0x30})), "\u0080");               // 81 30 81 30, the first range
}

TEST(EncodingCjk_Tests, EveryPieceSizeGivesTheWholeText) {
    // every encoding, a text with every kind of sequence, cut everywhere
    string text = "a日¥ｱ中€😀一한ê̄‾~\\";
    for (auto* name : Multi) {
        auto e = named(name);
        auto encoded = txt::encode(text, e);
        auto whole = txt::decode(encoded, e);
        for (size_t cut = 0; cut <= encoded.size(); ++cut) {
            txt::decoder d(e);
            std::string joined(d.decode(encoded.as_slice().subslice(0, cut)).as_string_view());
            joined += d.decode(encoded.as_slice().subslice(cut)).as_string_view();
            joined += d.finish().as_string_view();
            ASSERT_EQ(joined, std::string(whole.as_string_view())) << name << " cut at " << cut;
        }
    }
}

TEST(EncodingCjk_Tests, ALeadAloneInADecoder) {
    vector<byte> one = bytes({0x81});
    txt::decoder d(txt::encoding::shift_jis);
    EXPECT_EQ(d.decode(one), "");
    EXPECT_EQ(d.finish(), "\xEF\xBF\xBD");
}

// DESIGN 408: a decoder at its boundaries — nothing given, nothing waiting,
// an empty piece in the middle of a sequence, the strict forms with nothing
// wrong, the offset across a finish
TEST(EncodingCjk_Tests, ADecoderAtItsBoundaries) {
    for (auto* name : Multi) {
        auto e = named(name);
        txt::decoder d(e);
        EXPECT_EQ(d.from(), e);
        EXPECT_EQ(d.offset(), 0u);
        EXPECT_EQ(d.decode(vector<byte>()), "") << name;
        EXPECT_EQ(d.finish(), "") << name;
        auto none = d.finish(txt::strict);
        ASSERT_TRUE(none.has_value()) << name;
        EXPECT_EQ(*none, "");
        auto empty = d.decode(vector<byte>(), txt::strict);
        ASSERT_TRUE(empty.has_value()) << name;
        EXPECT_EQ(*empty, "");
    }
    // an empty piece between the two bytes of a character changes nothing
    txt::decoder d(txt::encoding::shift_jis);
    EXPECT_EQ(d.decode(bytes({0x93})), "");
    EXPECT_EQ(d.decode(vector<byte>()), "");
    EXPECT_EQ(d.offset(), 1u);
    EXPECT_EQ(d.decode(bytes({0xFA})), "日");
    EXPECT_EQ(d.offset(), 2u);
    EXPECT_EQ(d.finish(), "");
    EXPECT_EQ(d.offset(), 0u);
    // and the offset of an error counts from the finish before it
    auto bad = d.decode(bytes({'a', 0x80}), txt::strict);
    ASSERT_TRUE(bad.has_value());                                     // 0x80 is a character of Shift_JIS
    EXPECT_EQ(*bad, "a\u0080");
}

// The decoded text is written once into a string of three bytes a byte of
// the input (and 16) at the most, and when it took less than half of that
// it is copied into one of its size (StringAccess::bounded). Shift_JIS writes
// a kanji of two bytes as three of UTF-8, just under half of the room: a
// unit (one kanji, two bytes) is 6 bytes of room and 3 of the copy, 9 in
// all, which the managed heap's size classes round up (measured 12.4 bytes
// a unit, Debug, 2026-10-17); the bound 14 is that and the rounding of the
// larger size. Managed: counted in Debug; Release has no managed counter
// and skips
TEST(EncodingCjk_Tests, DecodingIsThreeBytesAByteAtTheMost) {
    auto gen = [](size_t n) {
        vector<byte> out;
        for (size_t i = 0; i < n; ++i) {
            out.push_back(byte(0x93));
            out.push_back(byte(0xFA));
        }
        return out;
    };
    auto f = [](const vector<byte>& in) { return txt::decode(in, txt::encoding::shift_jis); };
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.peak_per_unit = 14, .allocated_per_unit = 14});
}

// The encoder writes into room of four bytes a byte of the text (ISO-2022-JP's
// escape and a byte for a letter between two kanji; gb18030's four bytes for
// three of UTF-8), and gives the room back with a copy of the bytes written
// when they took under half of it. A kanji is three bytes of text and two of
// Shift_JIS: 12 bytes of room and the copy of 2, 14 a unit, which the
// managed heap's size classes round up. Managed: counted in Debug; Release
// has no managed counter and skips
TEST(EncodingCjk_Tests, EncodingIsFourBytesAByteOfTextAtTheMost) {
    auto gen = [](size_t n) {
        std::string s;
        for (size_t i = 0; i < n; ++i) {
            s += "日";
        }
        return string(s);
    };
    auto f = [](const string& text) { return txt::encode(text, txt::encoding::shift_jis); };
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.peak_per_unit = 20, .allocated_per_unit = 20});
}

// ISO-2022-JP's worst mix: a yen sign and an ASCII letter in turn, each pair
// three bytes of text and eight of output (ESC ( J, 5C, ESC ( B, the letter),
// over half of the room of 12, which is kept: 12 a unit, the size classes'
// rounding and the vector's own block (measured 18.4 bytes a unit in two
// allocations, Debug, 2026-10-17; the bound 20 is the kanji's above)
TEST(EncodingCjk_Tests, Iso2022JpEncodingOfItsWorstMix) {
    auto gen = [](size_t n) {
        std::string s;
        for (size_t i = 0; i < n; ++i) {
            s += "¥a";
        }
        return string(s);
    };
    auto f = [](const string& text) { return txt::encode(text, txt::encoding::iso_2022_jp); };
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.peak_per_unit = 20, .allocated_per_unit = 20});
}
