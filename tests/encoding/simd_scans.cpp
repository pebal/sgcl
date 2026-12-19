//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The sixteen-byte scans of the encoding module (package simd-encoding)
// against byte-at-a-time oracles written here from the definitions: every
// byte value at every place of texts of 0..80 bytes, from unaligned starts;
// and the parsers and writers that use them on long random texts, against
// oracles of their own (the UTF-8 one follows RFC 3629 §4).
#include <tests/encoding/json_common.h>
#include <tests/encoding/xml_common.h>
#include <sgcl/encoding/detail/text_scan.h>
#include <sgcl/encoding/detail/xml_names.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/encoding/hex.h>
#include <sgcl/encoding/pem.h>
#include <sgcl/encoding/csv.h>
#include <sgcl/encoding/content_line.h>
#include <sgcl/encoding/email.h>
#include <sgcl/encoding/plist.h>
#include <tests/common/linearity.h>
#include <tests/encoding/document_values.h>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <functional>
#include <random>
#include <string>
#include <vector>

using namespace json_test;
using sgcl::encoding::errc;
namespace ed = sgcl::encoding::detail;

namespace {
    using Scan = const char* (*)(const char*, const char*) noexcept;

    // The first byte at or after p for which `stop` holds, a byte at a time
    const char* oracle_scan(const char* p, const char* end, const std::function<bool(uint8_t)>& stop) {
        while (p != end && !stop(uint8_t(*p))) {
            ++p;
        }
        return p;
    }

    // Every byte value at every place of a text of each length up to 80
    // whose other bytes the scan passes over, read from 16 starts: the
    // scan finds what the oracle finds. `filler` is a byte the scan passes.
    void every_byte_everywhere(Scan scan, const std::function<bool(uint8_t)>& stop, char filler, const char* name) {
        std::vector<char> buf(16 + 96);
        for (size_t start : {0, 1, 7, 15}) {
            for (size_t n = 0; n <= 80; ++n) {
                for (size_t at = 0; at < n; ++at) {
                    for (int b = 0; b < 256; ++b) {
                        std::fill(buf.begin(), buf.end(), filler);
                        char* p = buf.data() + start;
                        p[at] = char(b);
                        // a stop past the end must not be seen
                        p[n] = '\0';
                        const char* got = scan(p, p + n);
                        const char* want = oracle_scan(p, p + n, stop);
                        ASSERT_EQ(got - p, want - p) << name << " start " << start << " n " << n << " at " << at << " byte " << b;
                    }
                }
                const char* p = buf.data() + start;
                std::fill(buf.begin(), buf.end(), filler);
                ASSERT_EQ(scan(p, p + n) - p, ptrdiff_t(n)) << name << " n " << n;
            }
        }
    }

    // Random texts of every byte value, a scan from every start: the
    // same answer as the oracle
    void random_texts(Scan scan, const std::function<bool(uint8_t)>& stop, const char* name) {
        std::mt19937 rng(20261014);
        for (int round = 0; round < 300; ++round) {
            size_t n = rng() % 300;
            std::string s(n, ' ');
            // mostly bytes the scans pass over, so the runs are long
            for (auto& c : s) {
                c = rng() % 16 == 0 ? char(rng() % 256) : char('a' + rng() % 26);
            }
            for (size_t i = 0; i <= n; ++i) {
                const char* p = s.data() + i;
                ASSERT_EQ(scan(p, s.data() + n) - p, oracle_scan(p, s.data() + n, stop) - p) << name << " " << n << " " << i;
            }
        }
    }

    bool xml_control(uint8_t b) {
        return b < 0x20 && b != '\t' && b != '\n';
    }

    const char* any_of_csv(const char* p, const char* end) noexcept {
        return ed::find_any_of(p, end, ',', '"', '\n', '\r');
    }
    const char* any_of_quote(const char* p, const char* end) noexcept {
        return ed::find_any_of(p, end, '"', '\n', '\r', '"');
    }

    struct Case {
        const char* name;
        Scan scan;
        std::function<bool(uint8_t)> stop;
    };

    std::vector<Case> cases() {
        using ed::XmlBytes;
        return {
            {"json_string_stop", ed::json_string_stop, [](uint8_t b) { return b == '"' || b == '\\' || b < 0x20 || b >= 0x80; }},
            {"json_string_end", ed::json_string_end, [](uint8_t b) { return b == '"' || b == '\\' || b < 0x20; }},
            {"find_any_of csv", any_of_csv, [](uint8_t b) { return b == ',' || b == '"' || b == '\n' || b == '\r'; }},
            {"find_any_of quote", any_of_quote, [](uint8_t b) { return b == '"' || b == '\n' || b == '\r'; }},
            // the XML runs are the complements of the table's classes
            {"xml_text_stop", ed::xml_text_stop, [](uint8_t b) { return !(XmlBytes[b] & ed::XmlText); }},
            {"xml_value_stop", ed::xml_value_stop, [](uint8_t b) { return !(XmlBytes[b] & ed::XmlValue); }},
            {"xml_plain_stop", ed::xml_plain_stop, [](uint8_t b) { return !(XmlBytes[b] & ed::XmlPlain); }},
            {"xml_text_end", ed::xml_text_end,
             [](uint8_t b) { return xml_control(b) || b == '<' || b == '&' || b == ']' || b == 0xEF; }},
        };
    }

    // --- UTF-8 (RFC 3629 §4) ---

    // The length of the well-formed sequence at i, or 0
    size_t oracle_sequence(std::string_view s, size_t i) {
        auto in = [](unsigned b, unsigned lo, unsigned hi) { return b >= lo && b <= hi; };
        auto b = [&](size_t k) { return i + k < s.size() ? unsigned(uint8_t(s[i + k])) : 0x100u; };
        unsigned c0 = b(0);
        if (c0 <= 0x7F) {
            return 1;
        }
        if (in(c0, 0xC2, 0xDF)) {
            return in(b(1), 0x80, 0xBF) ? 2 : 0;
        }
        unsigned lo = 0x80, hi = 0xBF;
        if (c0 == 0xE0) {
            lo = 0xA0;
        } else if (c0 == 0xED) {
            hi = 0x9F;
        } else if (c0 == 0xF0) {
            lo = 0x90;
        } else if (c0 == 0xF4) {
            hi = 0x8F;
        }
        if (in(c0, 0xE0, 0xEF)) {
            return in(b(1), lo, hi) && in(b(2), 0x80, 0xBF) ? 3 : 0;
        }
        if (in(c0, 0xF0, 0xF4)) {
            return in(b(1), lo, hi) && in(b(2), 0x80, 0xBF) && in(b(3), 0x80, 0xBF) ? 4 : 0;
        }
        return 0;
    }

    const std::string_view Replacement = "\xEF\xBF\xBD";

    // A piece of a string's content: plain ASCII, an escape, a sequence of
    // each width, or bytes that are not UTF-8 (an overlong form, a
    // surrogate, past U+10FFFF, a sequence cut short, a stray byte)
    std::string piece(std::mt19937& rng, bool bad) {
        static const char* const good[] = {"abc", "Hello, world ", "x", "\xC5\xBC", "\xC3\xA9t\xC3\xA9", "\xE2\x82\xAC",
                                           "\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E", "\xF0\x9F\x98\x80", "\xEF\xBF\xBD",
                                           "\\n", "\\u00e9", "\\\"", "0123456789abcdef0123"};
        static const char* const wrong[] = {"\xC0\xAF", "\xED\xA0\x80", "\xF4\x90\x80\x80", "\xC3(", "\xE2\x82(", "\x80",
                                            "\xFF", "\xF5\x80", "\xE0\x80\x80", "\xF0\x8F\xBF\xBF"};
        if (bad) {
            return wrong[rng() % std::size(wrong)];
        }
        return good[rng() % std::size(good)];
    }

    // The content as JSON reads it: escapes decoded, each byte that begins
    // no sequence replaced by U+FFFD; the offset (in the content) of the
    // first such byte, or npos
    std::string oracle_decode(std::string_view s, size_t& first_bad) {
        std::string out;
        first_bad = std::string_view::npos;
        size_t i = 0;
        while (i < s.size()) {
            if (s[i] == '\\') {
                char e = s[i + 1];
                if (e == 'n') {
                    out += '\n';
                    i += 2;
                } else if (e == '"') {
                    out += '"';
                    i += 2;
                } else {   // é
                    out += "\xC3\xA9";
                    i += 6;
                }
                continue;
            }
            size_t n = oracle_sequence(s, i);
            if (n == 0) {
                if (first_bad == std::string_view::npos) {
                    first_bad = i;
                }
                out += Replacement;
                ++i;
                continue;
            }
            out.append(s, i, n);
            i += n;
        }
        return out;
    }

    // A string as JSON writes it (Go's rules): '"' '\\' and the controls
    // escaped, with html also < > &, each byte that begins no sequence as
    // U+FFFD
    std::string oracle_write(std::string_view s, bool html) {
        static const char hex[] = "0123456789abcdef";
        std::string out = "\"";
        size_t i = 0;
        while (i < s.size()) {
            auto c = uint8_t(s[i]);
            if (c >= 0x80) {
                size_t n = oracle_sequence(s, i);
                if (n == 0) {
                    out += Replacement;
                    ++i;
                } else {
                    out.append(s, i, n);
                    i += n;
                }
                continue;
            }
            if (c == '"' || c == '\\') {
                out += '\\';
                out += char(c);
            } else if (c == '\n') {
                out += "\\n";
            } else if (c == '\r') {
                out += "\\r";
            } else if (c == '\t') {
                out += "\\t";
            } else if (c == '\b') {
                out += "\\b";
            } else if (c == '\f') {
                out += "\\f";
            } else if (c < 0x20 || (html && (c == '<' || c == '>' || c == '&'))) {
                out += "\\u00";
                out += hex[c >> 4];
                out += hex[c & 15];
            } else {
                out += char(c);
            }
            ++i;
        }
        return out + "\"";
    }

    // The value of a one-string document read through a stream in pieces
    // of n bytes (0: whole)
    std::optional<std::string> string_in_pieces(const std::string& doc, size_t n, const json::options& o, sgcl::encoding::error* err) {
        sgcl::tracked_ptr<json::reader> r = n ? sgcl::make_tracked<json::reader>(sgcl::make_tracked<enc_test::dribble>(doc, n), o)
                                              : sgcl::make_tracked<json::reader>(text(doc), o);
        auto v = r->read();
        if (!v) {
            if (r->last_error()) {
                *err = *r->last_error();
            }
            return std::nullopt;
        }
        return std::string(exact_string(*v)->as_string_view());
    }
}

TEST(EncodingSimdScans_Tests, EveryByteAtEveryPlace) {
    for (auto& c : cases()) {
        // a filler every scan passes over
        every_byte_everywhere(c.scan, c.stop, 'a', c.name);
    }
}

TEST(EncodingSimdScans_Tests, RandomTexts) {
    for (auto& c : cases()) {
        random_texts(c.scan, c.stop, c.name);
    }
}

// Long strings of UTF-8 of every width, escapes and bytes that are not
// UTF-8, read whole and in pieces: strictly the error at the first bad byte,
// with allow_invalid_utf8 U+FFFD for each byte that begins no sequence
TEST(EncodingSimdScans_Tests, JsonStringsOfUtf8AsTheOracleReadsThem) {
    std::mt19937 rng(7);
    json::options lenient;
    lenient.allow_invalid_utf8 = true;
    for (int round = 0; round < 400; ++round) {
        std::string content;
        size_t pieces = rng() % 40;
        bool any_bad = round % 2 == 1;
        size_t bad_at = any_bad ? rng() % (pieces + 1) : size_t(-1);
        for (size_t k = 0; k <= pieces; ++k) {
            content += piece(rng, k == bad_at);
        }
        std::string doc = "\"" + content + "\"";
        size_t first_bad;
        std::string want = oracle_decode(content, first_bad);
        for (size_t n : {size_t(0), size_t(1), size_t(3), size_t(17)}) {
            sgcl::encoding::error e;
            auto strict = string_in_pieces(doc, n, json::options(), &e);
            if (first_bad == std::string_view::npos) {
                ASSERT_TRUE(strict) << round << " " << n;
                EXPECT_EQ(*strict, want) << round << " " << n;
            } else {
                ASSERT_FALSE(strict) << round << " " << n;
                EXPECT_EQ(e.code(), errc::invalid_utf8) << round << " " << n;
                EXPECT_EQ(e.offset(), first_bad + 1) << round << " " << n;
            }
            auto loose = string_in_pieces(doc, n, lenient, &e);
            ASSERT_TRUE(loose) << round << " " << n;
            EXPECT_EQ(*loose, want) << round << " " << n;
        }
    }
}

// Long random strings written, plain and for HTML: what the oracle writes
TEST(EncodingSimdScans_Tests, JsonStringsWrittenAsTheOracleWritesThem) {
    std::mt19937 rng(11);
    for (int round = 0; round < 600; ++round) {
        std::string s;
        size_t pieces = rng() % 30;
        for (size_t k = 0; k <= pieces; ++k) {
            switch (rng() % 6) {
                case 0: s += piece(rng, true); break;
                case 1: s += char(rng() % 0x20); break;
                case 2: s += "<a href=\"x\">&amp;</a>"; break;
                default: s += piece(rng, false); break;
            }
        }
        for (bool html : {false, true}) {
            std::string out;
            ed::write_string(out, s, html);
            EXPECT_EQ(out, oracle_write(s, html)) << round << " " << html;
        }
    }
}

namespace {
    // The text of a document read by the XML reader (whole, or through a
    // stream in pieces of n bytes), its text tokens joined, and its error
    std::string xml_text_of(const std::string& doc, size_t n, sgcl::optional<sgcl::encoding::error>& err) {
        using sgcl::encoding::xml;
        auto read = [&](xml::reader& r) {
            std::string text;
            while (auto t = r.next()) {
                if (t->type() == xml::token::kind::text) {
                    text.append(t->text().data(), t->text().size());
                }
            }
            err = r.last_error();
            return text;
        };
        if (n == 0) {
            xml::reader r{sgcl::string(doc)};
            return read(r);
        }
        xml::reader r(sgcl::make_tracked<enc_test::dribble>(doc, n));
        return read(r);
    }
}

// Character data of every width of UTF-8, with references, line ends and
// bytes XML refuses, read whole and in pieces: the oracle's text, or the
// error at the first character refused (invalid_utf8 for bytes that are
// not UTF-8, invalid_character for U+FFFE, U+FFFF and a control)
TEST(EncodingSimdScans_Tests, XmlTextOfUtf8AsTheOracleReadsIt) {
    struct Piece {
        std::string_view raw, text;
        errc code;   // errc() when it is good
    };
    const Piece good[] = {{"abc", "abc", errc()}, {"Hello, world ", "Hello, world ", errc()}, {"\r\n", "\n", errc()},
                          {"&amp;", "&", errc()}, {"&#x17C;", "\xC5\xBC", errc()}, {"]", "]", errc()}, {"\t", "\t", errc()},
                          {"\xC5\xBC\xC3\xB3\xC5\x82w", "\xC5\xBC\xC3\xB3\xC5\x82w", errc()},
                          {"\xE6\x97\xA5\xE6\x9C\xAC", "\xE6\x97\xA5\xE6\x9C\xAC", errc()},
                          {"\xF0\x9F\x98\x80", "\xF0\x9F\x98\x80", errc()}, {"\xEF\xBF\xBD", "\xEF\xBF\xBD", errc()},
                          {"\xEF\xBC\xA1", "\xEF\xBC\xA1", errc()}, {"\xC2\x85", "\xC2\x85", errc()},
                          {"0123456789abcdef0123456789", "0123456789abcdef0123456789", errc()}};
    const Piece bad[] = {{"\xEF\xBF\xBE", "", errc::invalid_character}, {"\xEF\xBF\xBF", "", errc::invalid_character},
                         {"\x01", "", errc::invalid_character}, {"\xC0\xAF", "", errc::invalid_utf8},
                         {"\x80", "", errc::invalid_utf8}, {"\xED\xA0\x80", "", errc::invalid_utf8},
                         {"\xC3(", "", errc::invalid_utf8}, {"\xF4\x90\x80\x80", "", errc::invalid_utf8}};
    std::mt19937 rng(5);
    for (int round = 0; round < 400; ++round) {
        std::string content, want;
        size_t pieces = rng() % 40;
        bool any_bad = round % 2 == 1;
        size_t bad_at = any_bad ? rng() % (pieces + 1) : size_t(-1);
        size_t bad_offset = 0;
        errc bad_code = errc();
        for (size_t k = 0; k <= pieces; ++k) {
            const Piece& p = k == bad_at ? bad[rng() % std::size(bad)] : good[rng() % std::size(good)];
            if (k == bad_at) {
                bad_offset = 3 + content.size();
                bad_code = p.code;
            }
            content += p.raw;
            want += p.text;
        }
        std::string doc = "<a>" + content + "</a>";
        for (size_t n : {size_t(0), size_t(1), size_t(3), size_t(17)}) {
            sgcl::optional<sgcl::encoding::error> err;
            std::string got = xml_text_of(doc, n, err);
            if (!any_bad) {
                ASSERT_FALSE(err) << round << " " << n << " " << err->message().c_str();
                EXPECT_EQ(got, want) << round << " " << n;
            } else {
                ASSERT_TRUE(err) << round << " " << n;
                EXPECT_EQ(err->code(), bad_code) << round << " " << n;
                EXPECT_EQ(err->offset(), bad_offset) << round << " " << n;
            }
        }
    }
}

// Long strings of every kind of byte YAML escapes or keeps (controls, DEL,
// NEL, NBSP, the line and paragraph separators, BOM, U+FFFE, quotes,
// backslashes, blanks, flow indicators, ': ' and ' #') written and read
// back: the same strings (read(write(x)) == x), longer than a block
TEST(EncodingSimdScans_Tests, YamlLongStringsReadBack) {
    using sgcl::encoding::yaml;
    static const char* const pieces[] = {"plain words ", "a: b", " #c", "x,y[z]{w}", "\"q\"", "'s'", "back\\slash", "\t",
                                         "\n", "\r\n", "\x01", "\x7f", "\xc2\x85", "\xc2\xa0", "\xc2\x9f", "\xe2\x80\xa8",
                                         "\xe2\x80\xa9", "\xef\xbb\xbf", "\xef\xbf\xbe", "\xc5\xbc\xc3\xb3\xc5\x82w",
                                         "\xe6\x97\xa5\xe6\x9c\xac", "0123456789abcdefghij", "  "};
    std::mt19937 rng(3);
    for (int round = 0; round < 1500; ++round) {
        std::string s;
        size_t n = 1 + rng() % 24;
        for (size_t k = 0; k < n; ++k) {
            s += pieces[rng() % std::size(pieces)];
        }
        sgcl::vector<yaml> items;
        items.push_back(yaml(sgcl::string(s)));
        items.push_back(yaml::sequence(sgcl::vector<yaml>{yaml(sgcl::string(s))}));
        yaml v = yaml::sequence(items);
        auto text = v.to_string();
        auto back = yaml::parse(text);
        ASSERT_TRUE(back) << text.as_string_view() << ": " << back.error().message().as_string_view();
        ASSERT_EQ(*back, v) << text.as_string_view();
    }
}

// Plain and quoted scalars longer than a block, in block and flow
// collections, against the values the generator made them from
TEST(EncodingSimdScans_Tests, YamlScalarsAsTheOracleReadsThem) {
    using sgcl::encoding::yaml;
    // words a plain scalar takes as they are (a ':' or '#' inside a word,
    // UTF-8), joined by single spaces
    static const char* const words[] = {"alpha", "b:c", "d#e", "x-y", "\xc5\xbc\xc3\xb3\xc5\x82w", "\xe6\x97\xa5\xe6\x9c\xac",
                                        "0123456789abcdefghijk", "q'q", "r\"r", "s\\s"};
    std::mt19937 rng(9);
    for (int round = 0; round < 500; ++round) {
        std::string plain;
        size_t n = 1 + rng() % 12;
        for (size_t k = 0; k < n; ++k) {
            plain += (k ? " " : "") + std::string(words[rng() % std::size(words)]);
        }
        plain = "w" + plain;   // never a number, a boolean or an indicator first
        // a single-quoted form: '' for a quote; a double-quoted one: \" and \\ escaped
        std::string single, dbl;
        for (char c : plain) {
            single += c == '\'' ? std::string("''") : std::string(1, c);
            dbl += c == '"' || c == '\\' ? "\\" + std::string(1, c) : std::string(1, c);
        }
        // in a flow collection a plain scalar may not hold its indicators
        // (none of the words has one) nor ": "
        std::string doc = "p: " + plain + "\nf: [" + plain + ", " + plain + "]\ns: '" + single + "'\nd: \"" + dbl + "\"\n";
        auto v = yaml::parse(sgcl::string(doc));
        ASSERT_TRUE(v) << doc << v.error().message().as_string_view();
        EXPECT_EQ(exact_string((*v)["p"]), sgcl::string(plain)) << doc;
        EXPECT_EQ(exact_string((*v)["f"][0]), sgcl::string(plain)) << doc;
        EXPECT_EQ(exact_string((*v)["f"][1]), sgcl::string(plain)) << doc;
        EXPECT_EQ(exact_string((*v)["s"]), sgcl::string(plain)) << doc;
        EXPECT_EQ(exact_string((*v)["d"]), sgcl::string(plain)) << doc;
    }
}

// Basic and literal TOML strings longer than a block: the value the
// generator escaped (TOML 1.0 §String), and read(write(x)) == x
TEST(EncodingSimdScans_Tests, TomlStringsAsTheOracleReadsThem) {
    using sgcl::encoding::toml;
    static const char* const pieces[] = {"plain words ", "\"", "\\", "'", "\t", "\n", "\r", "\x01", "\x1f", "\x7f",
                                         "\xc5\xbc\xc3\xb3\xc5\x82w", "\xe6\x97\xa5\xe6\x9c\xac", "\xf0\x9f\x98\x80",
                                         "0123456789abcdefghij"};
    static const char hex[] = "0123456789ABCDEF";
    std::mt19937 rng(13);
    for (int round = 0; round < 1500; ++round) {
        std::string s;
        size_t n = 1 + rng() % 24;
        for (size_t k = 0; k < n; ++k) {
            s += pieces[rng() % std::size(pieces)];
        }
        std::string basic, literal;
        bool literal_ok = true;
        for (char c : s) {
            auto b = uint8_t(c);
            if (c == '"' || c == '\\') {
                basic += '\\';
                basic += c;
            } else if (b < 0x20 || b == 0x7F) {
                basic += "\\u00";
                basic += hex[b >> 4];
                basic += hex[b & 15];
            } else {
                basic += c;
            }
            literal_ok = literal_ok && c != '\'' && (b >= 0x20 || c == '\t') && b != 0x7F;
        }
        literal = literal_ok ? s : "x";
        std::string doc = "b = \"" + basic + "\"\nl = '" + literal + "'\n";
        auto v = toml::parse(sgcl::string(doc));
        ASSERT_TRUE(v) << doc << v.error().message().as_string_view();
        EXPECT_EQ(exact_string((*v)["b"]), sgcl::string(s)) << doc;
        EXPECT_EQ(exact_string((*v)["l"]), sgcl::string(literal)) << doc;
        auto back = toml::parse(v->to_string());
        ASSERT_TRUE(back) << v->to_string().as_string_view();
        EXPECT_EQ(*back, *v);
    }
}

namespace {
    // RFC 4648 §4 (base64) and §8 (base16) by the bits, with the alphabet
    // given: the oracle of the codecs' whole blocks
    std::string oracle_radix(const std::vector<byte>& in, std::string_view alphabet, unsigned bits, bool pad) {
        std::string out;
        uint32_t acc = 0;
        unsigned have = 0;
        for (byte b : in) {
            acc = acc << 8 | uint8_t(b);
            have += 8;
            while (have >= bits) {
                out += alphabet[(acc >> (have - bits)) & ((1u << bits) - 1)];
                have -= bits;
            }
        }
        if (have) {
            out += alphabet[(acc << (bits - have)) & ((1u << bits) - 1)];
        }
        while (pad && bits == 6 && out.size() % 4) {
            out += '=';
        }
        return out;
    }
}

// base64 (standard, url, unpadded) and hex of every length to 300 and some
// long ones, across the blocks of 48 and 16 bytes: the oracle's text, the
// bytes back (hex in either case), and a character outside the alphabet at
// each kind of place refused at its offset
TEST(EncodingSimdScans_Tests, RadixBlocksAsTheOracleWritesThem) {
    using sgcl::encoding::base64;
    using sgcl::encoding::hex;
    const std::string_view std_alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    const std::string_view url_alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    std::vector<size_t> lengths;
    for (size_t n = 0; n <= 300; ++n) {
        lengths.push_back(n);
    }
    for (size_t n : {1023, 1024, 4096 + 7, 65536 + 3}) {
        lengths.push_back(n);
    }
    std::mt19937 rng(17);
    for (size_t n : lengths) {
        auto in = enc_test::input(n);
        struct Form {
            const base64* codec;
            std::string want;
        };
        const Form forms[] = {{&base64::standard, oracle_radix(in, std_alphabet, 6, true)},
                              {&base64::url, oracle_radix(in, url_alphabet, 6, true)},
                              {&base64::raw_standard, oracle_radix(in, std_alphabet, 6, false)}};
        for (auto& f : forms) {
            auto text = f.codec->encode(enc_test::as_span(in));
            ASSERT_EQ(std::string(text.as_string_view()), f.want) << n;
            auto back = f.codec->decode(text);
            ASSERT_TRUE(back) << n;
            EXPECT_EQ(enc_test::bytes_of(*back), in) << n;
            if (!f.want.empty()) {
                // a character outside the alphabet in the first, a middle or the last place
                size_t data = std::min(f.want.find('='), f.want.size());   // the characters before the padding
                for (size_t at : {size_t(0), size_t(rng() % data), data - 1}) {
                    std::string bad = f.want;
                    bad[at] = char(0x80 + rng() % 0x80);
                    auto r = f.codec->decode(sgcl::string(bad));
                    ASSERT_FALSE(r) << n << " " << at;
                    EXPECT_EQ(r.error().code(), errc::invalid_character) << n << " " << at;
                    EXPECT_EQ(r.error().offset(), at) << n << " " << at;
                }
            }
        }
        std::string want = oracle_radix(in, "0123456789abcdef", 4, false);
        auto text = hex::encode(enc_test::as_span(in));
        ASSERT_EQ(std::string(text.as_string_view()), want) << n;
        EXPECT_EQ(enc_test::bytes_of(*hex::decode(text)), in) << n;
        std::string upper = want;
        for (auto& c : upper) {
            c = char(std::toupper(uint8_t(c)));
        }
        EXPECT_EQ(enc_test::bytes_of(*hex::decode(sgcl::string(upper))), in) << n;
        if (!want.empty()) {
            std::string bad = want;
            size_t at = rng() % want.size();
            bad[at] = 'g';
            auto r = hex::decode(sgcl::string(bad));
            ASSERT_FALSE(r) << n;
            EXPECT_EQ(r.error().code(), errc::invalid_character) << n;
            EXPECT_EQ(r.error().offset(), at) << n;
        }
    }
}

// A long PEM block in lines of 64, of 76 and of 13 with every kind of
// white space between them: the bytes back
TEST(EncodingSimdScans_Tests, PemLongBlocksRead) {
    using sgcl::encoding::pem;
    using sgcl::encoding::base64;
    for (size_t n : {size_t(47), size_t(48), size_t(1000), size_t(20000)}) {
        auto in = enc_test::input(n);
        auto b64 = std::string(base64::standard.encode(enc_test::as_span(in)).as_string_view());
        for (size_t line : {64, 76, 13}) {
            std::string text = "-----BEGIN DATA-----\n";
            const char* const spaces[] = {"\n", "\r\n", " \t\n", "\v\f\n"};
            for (size_t i = 0, k = 0; i < b64.size(); i += line, ++k) {
                text += b64.substr(i, line) + spaces[k % 4];
            }
            text += "-----END DATA-----\n";
            auto r = pem::parse(sgcl::string(text));
            ASSERT_TRUE(r) << n << " " << line << " " << r.error().message().as_string_view();
            EXPECT_EQ(enc_test::bytes_of(r->bytes()), in) << n << " " << line;
        }
    }
}

// The integers of JSON literals of 1 to 21 digits, both signs, random and
// at the limits of int64 and uint64: what std::from_chars reads (the
// oracle), eight digits a step or not
TEST(EncodingSimdScans_Tests, IntegerLiteralsAsFromCharsReadsThem) {
    std::mt19937_64 rng(23);
    std::vector<std::string> lits = {"0", "-0", "9223372036854775807", "9223372036854775808", "-9223372036854775808",
                                     "-9223372036854775809", "18446744073709551615", "18446744073709551616",
                                     "99999999", "100000000", "12345678", "1234567890123456789", "99999999999999999999"};
    for (int digits = 1; digits <= 21; ++digits) {
        for (int k = 0; k < 200; ++k) {
            std::string d(1, char('1' + rng() % 9));
            for (int j = 1; j < digits; ++j) {
                d += char('0' + rng() % 10);
            }
            lits.push_back(d);
            lits.push_back("-" + d);
        }
    }
    for (auto& lit : lits) {
        // inside a longer text, as the parser hands it over
        std::string text = lit + ",\"next\": 1";
        auto r = ed::integer_of(std::string_view(text.data(), lit.size()));
        int64_t i = 0;
        uint64_t u = 0;
        const char* end = lit.data() + lit.size();
        bool fits_i = std::from_chars(lit.data(), end, i).ec == std::errc();
        bool fits_u = lit[0] != '-' && std::from_chars(lit.data(), end, u).ec == std::errc();
        if (fits_i) {
            ASSERT_EQ(int(r.fit), int(ed::IntegerFit::int64)) << lit;
            EXPECT_EQ(r.i, i) << lit;
        } else if (fits_u) {
            ASSERT_EQ(int(r.fit), int(ed::IntegerFit::uint64)) << lit;
            EXPECT_EQ(r.u, u) << lit;
        } else {
            EXPECT_EQ(int(r.fit), int(ed::IntegerFit::none)) << lit;
        }
    }
}

// Random values (nested, strings with brackets, braces, escaped quotes and
// backslashes, long runs) one a line, read by reader::read whole and in
// pieces: each the value json::parse makes of its line
TEST(EncodingSimdScans_Tests, JsonExtentsOfRandomValues) {
    std::mt19937 rng(29);
    std::function<std::string(int)> make = [&](int depth) -> std::string {
        switch (depth > 3 ? rng() % 3 : rng() % 5) {
            case 0: return std::to_string(rng() % 100000);
            case 1: {
                static const char* const parts[] = {"plain", "}]", "{[", "\\\"", "\\\\", "\\u007b", "0123456789abcdefghijklmnop", " "};
                std::string s = "\"";
                for (int k = int(rng() % 12); k > 0; --k) {
                    s += parts[rng() % std::size(parts)];
                }
                return s + "\"";
            }
            case 2: return "true";
            case 3: {
                std::string s = "[";
                for (int k = int(rng() % 5); k > 0; --k) {
                    s += make(depth + 1) + (k > 1 ? ", " : "");
                }
                return s + "]";
            }
            default: {
                std::string s = "{";
                for (int k = int(rng() % 5); k > 0; --k) {
                    s += "\"k" + std::to_string(k) + "\": " + make(depth + 1) + (k > 1 ? ", " : "");
                }
                return s + "}";
            }
        }
    };
    std::vector<std::string> lines;
    std::string ndjson;
    for (int i = 0; i < 300; ++i) {
        lines.push_back(i % 2 ? "[" + make(1) + ", " + make(1) + "]" : "{\"v\": " + make(1) + "}");
        ndjson += lines.back() + "\n";
    }
    for (size_t n : {size_t(0), size_t(1), size_t(5), size_t(64), size_t(1000)}) {
        sgcl::tracked_ptr<json::reader> r = n ? sgcl::make_tracked<json::reader>(sgcl::make_tracked<enc_test::dribble>(ndjson, n))
                                              : sgcl::make_tracked<json::reader>(text(ndjson));
        size_t i = 0;
        while (r->more()) {
            auto v = r->read();
            ASSERT_TRUE(v) << n << " " << i;
            ASSERT_LT(i, lines.size());
            EXPECT_EQ(*v, *json::parse(text(lines[i]))) << n << " " << lines[i];
            ++i;
        }
        EXPECT_EQ(i, lines.size()) << n;
        EXPECT_FALSE(r->last_error()) << n;
    }
}

namespace {
    // A record's fields with their places, and the error, as the reader
    // reads them: <line:column>field joined by \x1f, a record a line
    std::string csv_read(sgcl::encoding::csv::reader& r) {
        std::string out;
        while (auto row = r.next()) {
            for (size_t i = 0; i < row->size(); ++i) {
                auto [line, column] = row->position(i);
                out += (i ? "\x1f<" : "<") + std::to_string(line) + ":" + std::to_string(column) + ">";
                out.append((*row)[i].as_string_view());
            }
            out += '\n';
        }
        if (auto& e = r.last_error()) {
            out += "!" + std::to_string(e->line()) + ":" + std::to_string(e->column()) + "\n";
        }
        return out;
    }

    size_t code_points_of(std::string_view s) {
        size_t n = 0;
        for (char c : s) {
            n += (uint8_t(c) & 0xC0) != 0x80;
        }
        return n;
    }
}

// Records of fields of every width of UTF-8, long and short, some quoted,
// across the blocks of 64 bytes, read whole and in pieces: each field at
// the line and column (in code points) the generator put it, and a bare
// quote put into one unquoted field refused at its column
TEST(EncodingSimdScans_Tests, CsvFieldsAtTheirColumns) {
    using sgcl::encoding::csv;
    static const char* const words[] = {"a", "id", "\xC5\xBC\xC3\xB3\xC5\x82w", "\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E",
                                        "\xF0\x9F\x98\x80", "0123456789abcdefghijklmnopqrstuvwxyz0123456789abcdefghijklmnopqrstuvwxyz",
                                        "user@example.com", ""};
    std::mt19937 rng(31);
    for (int round = 0; round < 300; ++round) {
        bool bad = round % 3 == 2;
        std::string text, want;
        size_t records = 1 + rng() % 12, fields = 1 + rng() % 6;
        size_t bad_record = rng() % records, bad_field = rng() % fields;
        bool failed = false;
        for (size_t r = 0; r < records && !failed; ++r) {
            size_t column = 1;
            std::string line;
            for (size_t f = 0; f < fields; ++f) {
                std::string value = "v";   // never an empty line, which is no record
                for (int k = int(rng() % 4); k > 0; --k) {
                    value += words[rng() % std::size(words)];
                }
                bool quoted = rng() % 4 == 0;
                if (f) {
                    text += ',';
                    line += '\x1f';
                    ++column;
                }
                if (bad && r == bad_record && f == bad_field) {
                    // a quote inside an unquoted field: the error's column is the quote's
                    text += "x" + value + "\"y";
                    want += "!" + std::to_string(r + 1) + ":" + std::to_string(column + 1 + code_points_of(value)) + "\n";
                    failed = true;
                    break;
                }
                line += "<" + std::to_string(r + 1) + ":" + std::to_string(column) + ">" + value;
                if (quoted) {
                    text += "\"" + value + "\"";
                    column += code_points_of(value) + 2;
                } else {
                    text += value;
                    column += code_points_of(value);
                }
            }
            if (!failed) {
                text += "\n";
                want += line + "\n";
            }
        }
        if (failed) {
            // the records before the bad one are read, then the error
            text += "\n";
        }
        for (size_t n : {size_t(0), size_t(1), size_t(7), size_t(100)}) {
            csv::options o;
            o.same_field_count = false;
            std::string got;
            if (n == 0) {
                csv::reader r(sgcl::string(text), o);
                got = csv_read(r);
            } else {
                csv::reader r(sgcl::make_tracked<enc_test::dribble>(text, n), o);
                got = csv_read(r);
            }
            EXPECT_EQ(got, want) << round << " " << n << "\n" << text;
        }
    }
}

// The escapes of content lines (RFC 5545 §3.3.11), mail line endings
// (RFC 5322 §2.3) and plist text, on long random texts: the oracles'
// outputs, and a text escaped reads back
TEST(EncodingSimdScans_Tests, LineAndEscapeRunsAsTheOraclesWriteThem) {
    using sgcl::encoding::content_line;
    static const char* const pieces[] = {"plain words here ", "\\", ";", ",", "\n", "\r", "\r\n", "&", "<", ">", "\t",
                                         "\x01", "\x7f", "\xc5\xbc\xc3\xb3\xc5\x82w", "0123456789abcdefghijklmnopqrstuv"};
    std::mt19937 rng(37);
    for (int round = 0; round < 1500; ++round) {
        std::string s;
        for (int k = int(1 + rng() % 30); k > 0; --k) {
            s += pieces[rng() % std::size(pieces)];
        }
        // content line: \ ; , escaped, LF as \n, CR dropped (a CRLF is one break)
        std::string esc;
        for (char c : s) {
            if (c == '\\' || c == ';' || c == ',') {
                esc += '\\';
                esc += c;
            } else if (c == '\n') {
                esc += "\\n";
            } else if (c != '\r') {
                esc += c;
            }
        }
        EXPECT_EQ(ed::cl_escape(s), esc) << round;
        std::string unesc;
        for (size_t i = 0; i < esc.size(); ++i) {
            if (esc[i] == '\\' && i + 1 < esc.size()) {
                char c = esc[++i];
                unesc += c == 'n' || c == 'N' ? '\n' : c;
            } else {
                unesc += esc[i];
            }
        }
        EXPECT_EQ(ed::cl_unescape(esc), unesc) << round;
        // a value with controls written: each control (but tab) and DEL a space
        std::string written;
        for (char c : s) {
            written += ed::cl_value_char(uint8_t(c)) ? c : ' ';
        }
        std::string line(content_line("X-A", sgcl::string(s)).to_string().as_string_view());
        std::string unfolded;
        for (size_t i = 0; i < line.size(); ++i) {
            if (line.compare(i, 3, "\r\n ") == 0) {
                i += 2;
            } else {
                unfolded += line[i];
            }
        }
        EXPECT_EQ(unfolded, "X-A:" + written + "\r\n") << round;
        // a value with a control refused at its place
        auto parsed = content_line::parse(sgcl::string("X-A:" + s));
        size_t bad = 0;
        while (bad < s.size() && ed::cl_value_char(uint8_t(s[bad]))) {
            ++bad;
        }
        EXPECT_EQ(bool(parsed), bad == s.size()) << round;
        // mail: every line ending, CR, LF or CRLF, one CRLF
        std::string crlf;
        for (size_t i = 0; i < s.size(); ++i) {
            if (s[i] == '\r' || s[i] == '\n') {
                crlf += "\r\n";
                i += s[i] == '\r' && i + 1 < s.size() && s[i + 1] == '\n';
            } else {
                crlf += s[i];
            }
        }
        auto m = ed::mail_crlf(s);
        EXPECT_EQ(std::string(reinterpret_cast<const char*>(m.data()), m.size()), crlf) << round;
        // plist: & < > and CR as references
        std::string pl, want_pl;
        ed::plist_escape(pl, s);
        for (char c : s) {
            want_pl += c == '&' ? "&amp;" : c == '<' ? "&lt;" : c == '>' ? "&gt;" : c == '\r' ? "&#13;" : std::string(1, c);
        }
        EXPECT_EQ(pl, want_pl) << round;
    }
}

// The end of a run before a sequence the data's end cuts: every lead byte
// with every count of its continuations (whole: the run's end stays)
TEST(EncodingSimdScans_Tests, Utf8WholeEndStopsBeforeACutSequence) {
    const std::string text = "ab";
    for (std::string lead : {"\xC3", "\xE2", "\xF0"}) {
        const size_t width = lead[0] == '\xC3' ? 2 : lead[0] == '\xE2' ? 3 : 4;
        for (size_t have = 1; have <= width; ++have) {
            std::string s = text + lead + std::string(have - 1, '\x80');
            const char* w = ed::utf8_whole_end(s.data(), s.data() + s.size());
            EXPECT_EQ(size_t(w - s.data()), have == width ? s.size() : text.size()) << width << " " << have;
        }
    }
    const std::string ascii = "abc", lone = "a\x80\x80\x80\x80";
    EXPECT_EQ(ed::utf8_whole_end(ascii.data(), ascii.data() + 3), ascii.data() + 3);
    EXPECT_EQ(ed::utf8_whole_end(lone.data(), lone.data() + lone.size()), lone.data() + lone.size());
    const std::string cut = "\xE2\x82";
    EXPECT_EQ(ed::utf8_whole_end(cut.data(), cut.data() + 2), cut.data());
}

// Review H1 (2026-10-14): a run of UTF-8 the whole-run check refused (a bad
// byte near its end, or a stream's data that ends inside a sequence) was
// checked again from each later high byte, O(run^2): 256 KB written took
// 2 s. Each is timed at n and 4n (linear 4, quadratic 16)
TEST(EncodingSimdScans_Tests, RefusedUtf8RunsTakeLinearTime) {
    auto run = [](size_t n, std::string_view unit, std::string_view tail) {
        std::string s;
        s.reserve(n * unit.size() + tail.size());
        for (size_t i = 0; i < n; ++i) {
            s += unit;
        }
        s += tail;
        return s;
    };
    linearity::Options o{.n = 4096};
    // writer: "é"*n and a byte that is not UTF-8
    EXPECT_LINEAR([&](size_t n) { return run(n, "\xC3\xA9", "\xFF"); },
                  [](const std::string& s) {
                      std::string out;
                      ed::write_string(out, s, false);
                      return out.size();
                  }, o);
    // reader, strict: "aé"*n, a bad byte, the quote
    EXPECT_LINEAR([&](size_t n) { return run(n, "a\xC3\xA9", "\xFF\""); },
                  [](const std::string& s) {
                      const char* p = s.data();
                      ed::StringScan state;
                      std::string scratch;
                      errc code{};
                      auto status = ed::scan_string(s.data(), p, s.data() + s.size(), true, state, scratch, false, code);
                      EXPECT_EQ(status, ed::ScanStatus::failed);
                      return size_t(p - s.data());
                  }, o);
    // reader, a stream's piece of valid text that ends inside a sequence
    EXPECT_LINEAR([&](size_t n) { return run(n, "a\xC3\xA9", "\xC3"); },
                  [](const std::string& s) {
                      const char* p = s.data();
                      ed::StringScan state;
                      std::string scratch;
                      errc code{};
                      auto status = ed::scan_string(s.data(), p, s.data() + s.size(), false, state, scratch, false, code);
                      EXPECT_EQ(status, ed::ScanStatus::more);
                      EXPECT_EQ(size_t(p - s.data()), s.size() - 1);
                      return size_t(p - s.data());
                  }, o);
    // XML text with a bad byte at its end
    EXPECT_LINEAR([&](size_t n) { return sgcl::string("<a>" + run(n, "a\xC3\xA9", "\xFF</a>")); },
                  [](const sgcl::string& s) {
                      auto r = sgcl::encoding::xml::parse(s);
                      EXPECT_FALSE(r);
                      return bool(r);
                  }, o);
}
