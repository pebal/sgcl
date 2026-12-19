//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// detail/text_checks.h (DESIGN 540, group e): the checks of a value put into
// a line of a protocol, and the escape of text on its way to a terminal or
// a log. Every byte value at every position of a short text, against a
// plain reference; the boundaries (empty, the byte at each end), and UTF-8
// of every width, invalid sequences and the C1 controls for the escape.
#include <tests/types.h>
#include <sgcl/core/detail/text_checks.h>
#include <src/core/detail/text_checks.h>   // the StringBuilder sink

#include <cstdio>
#include <string>
#include <string_view>

using sgcl::detail::append_escaped_controls;
using sgcl::detail::escape_controls;
using sgcl::detail::has_control;
using sgcl::detail::has_line_break_or_nul;
using sgcl::detail::is_token;
using sgcl::detail::needs_escape;

namespace {
    std::string_view sv(const char* s, size_t n) {
        return std::string_view(s, n);
    }
}

TEST(DetailTextChecks, LineBreakOrNul) {
    EXPECT_FALSE(has_line_break_or_nul(""));
    EXPECT_FALSE(has_line_break_or_nul("plain text, with\ttab and DEL\x7F"));
    EXPECT_TRUE(has_line_break_or_nul("a\r\nb"));
    EXPECT_TRUE(has_line_break_or_nul("\r"));
    EXPECT_TRUE(has_line_break_or_nul("\n"));
    EXPECT_TRUE(has_line_break_or_nul(sv("\0", 1)));
    EXPECT_TRUE(has_line_break_or_nul(sv("abc\0", 4)));        // at the end
    EXPECT_TRUE(has_line_break_or_nul("\nabc"));               // at the start
    // every byte at every position of a 33-byte text (past any block of 16 or 32)
    for (int b = 0; b < 256; ++b) {
        const bool bad = b == '\r' || b == '\n' || b == 0;
        for (size_t at = 0; at < 33; ++at) {
            std::string s(33, 'x');
            s[at] = char(b);
            ASSERT_EQ(has_line_break_or_nul(s), bad) << b << " at " << at;
        }
    }
}

TEST(DetailTextChecks, Control) {
    EXPECT_FALSE(has_control(""));
    EXPECT_FALSE(has_control("visible ~ text \xC3\xA9"));
    EXPECT_TRUE(has_control("a\tb"));
    EXPECT_FALSE(has_control("a\tb", true));
    EXPECT_TRUE(has_control("a\t\x01", true));
    for (int b = 0; b < 256; ++b) {
        const bool control = b < 0x20 || b == 0x7F;
        for (size_t at : {size_t(0), size_t(7), size_t(16)}) {
            std::string s(17, 'y');
            s[at] = char(b);
            ASSERT_EQ(has_control(s), control) << b;
            ASSERT_EQ(has_control(s, true), control && b != '\t') << b;
        }
    }
}

TEST(DetailTextChecks, Token) {
    EXPECT_FALSE(is_token(""));
    EXPECT_TRUE(is_token("GET"));
    EXPECT_TRUE(is_token("x-custom_Name.1!#$%&'*+^`|~"));
    EXPECT_FALSE(is_token("a b"));
    EXPECT_FALSE(is_token("a:b"));
    EXPECT_FALSE(is_token("a\r\n"));
    const std::string_view tchar = "!#$%&'*+-.^_`|~";
    for (int b = 0; b < 256; ++b) {
        const bool alnum = (b >= '0' && b <= '9') || (b >= 'a' && b <= 'z') || (b >= 'A' && b <= 'Z');
        const bool t = alnum || (b != 0 && tchar.find(char(b)) != std::string_view::npos);
        std::string s = "ab";
        s += char(b);
        ASSERT_EQ(is_token(s), t) << b;
        ASSERT_EQ(is_token(std::string(1, char(b))), t) << b;
    }
    static_assert(is_token("constexpr"));
}

TEST(DetailTextChecks, EscapeAsciiControls) {
    EXPECT_EQ(escape_controls(""), "");
    EXPECT_EQ(escape_controls("plain \\ text"), "plain \\ text");
    EXPECT_EQ(escape_controls("a\r\nb"), "a\\x0D\\x0Ab");
    EXPECT_EQ(escape_controls("\x1b]0;title\x07"), "\\x1B]0;title\\x07");
    EXPECT_EQ(escape_controls(sv("\0", 1)), "\\x00");
    EXPECT_EQ(escape_controls("\x7F"), "\\x7F");
    EXPECT_EQ(escape_controls("\t"), "\\x09");
    for (int b = 0; b < 0x80; ++b) {
        const std::string out = escape_controls(std::string(1, char(b)));
        if (b < 0x20 || b == 0x7F) {
            char want[5];
            std::snprintf(want, sizeof want, "\\x%02X", b);
            ASSERT_EQ(out, want);
            ASSERT_TRUE(needs_escape(std::string(1, char(b))));
        } else {
            ASSERT_EQ(out, std::string(1, char(b)));
            ASSERT_FALSE(needs_escape(std::string(1, char(b))));
        }
    }
}

TEST(DetailTextChecks, EscapeUtf8) {
    // valid UTF-8 past U+009F kept: 2, 3 and 4 bytes, U+00A0, U+FFFD written out
    const std::string kept = "\xC2\xA0 \xC3\xA9 \xE2\x82\xAC \xF0\x9F\x98\x80 \xEF\xBF\xBD";
    EXPECT_EQ(escape_controls(kept), kept);
    EXPECT_FALSE(needs_escape(kept));
    // the C1 controls U+0080..U+009F: both bytes escaped
    EXPECT_EQ(escape_controls("\xC2\x80"), "\\xC2\\x80");
    EXPECT_EQ(escape_controls("a\xC2\x9B" "31mb"), "a\\xC2\\x9B31mb");   // CSI
    EXPECT_EQ(escape_controls("\xC2\x9F"), "\\xC2\\x9F");
    EXPECT_TRUE(needs_escape("\xC2\x9B"));
    // bytes that are not UTF-8: a lone continuation (0x9B, CSI to an 8-bit
    // terminal), a lead without its continuation, at the end, overlong, a
    // surrogate, past U+10FFFF, 0xFF
    EXPECT_EQ(escape_controls("\x9B"), "\\x9B");
    EXPECT_EQ(escape_controls("\xC3"), "\\xC3");
    EXPECT_EQ(escape_controls("a\xE2\x82"), "a\\xE2\\x82");
    EXPECT_EQ(escape_controls("\xC0\xAF"), "\\xC0\\xAF");
    EXPECT_EQ(escape_controls("\xED\xA0\x80"), "\\xED\\xA0\\x80");
    EXPECT_EQ(escape_controls("\xF4\x90\x80\x80"), "\\xF4\\x90\\x80\\x80");
    EXPECT_EQ(escape_controls("\xFF"), "\\xFF");
    EXPECT_EQ(escape_controls("\xC3\x0A"), "\\xC3\\x0A");          // a lead, then LF
    for (const char* bad : {"\x9B", "\xC3", "\xC0\xAF", "\xFF", "\xED\xA0\x80"}) {
        EXPECT_TRUE(needs_escape(bad)) << bad;
    }
    // every lone byte past 0x7F is escaped
    for (int b = 0x80; b < 0x100; ++b) {
        char want[5];
        std::snprintf(want, sizeof want, "\\x%02X", b);
        ASSERT_EQ(escape_controls(std::string(1, char(b))), want);
    }
    // the escaped text holds no control and no byte past ASCII that is not UTF-8
    const std::string mixed = "x\x1b[2J\xC2\x9B\x9B\xE2\x82\xAC\r\n\x7F\xC3";
    const std::string out = escape_controls(mixed);
    EXPECT_FALSE(has_control(out));
    EXPECT_TRUE(utf8::valid(out));
    EXPECT_FALSE(needs_escape(out));
    EXPECT_EQ(out, "x\\x1B[2J\\xC2\\x9B\\x9B\xE2\x82\xAC\\x0D\\x0A\\x7F\\xC3");
}

TEST(DetailTextChecks, EscapeSeparatorsAndBidi) {
    // U+2028, U+2029 and the controls of bidirectional text: each byte escaped
    EXPECT_EQ(escape_controls("a\xE2\x80\xA8" "b"), "a\\xE2\\x80\\xA8b");
    EXPECT_EQ(escape_controls("\xE2\x80\xA9"), "\\xE2\\x80\\xA9");
    EXPECT_EQ(escape_controls("admin\xE2\x80\xAE" "txt.exe"), "admin\\xE2\\x80\\xAEtxt.exe");   // U+202E
    EXPECT_EQ(escape_controls("\xD8\x9C"), "\\xD8\\x9C");                                         // U+061C
    const char32_t escaped[] = {0x061C, 0x200E, 0x200F, 0x2028, 0x2029, 0x202A, 0x202B, 0x202C, 0x202D, 0x202E,
                                0x2066, 0x2067, 0x2068, 0x2069};
    for (char32_t cp : escaped) {
        char bytes[4];
        const size_t n = utf8::encode(cp, bytes);
        const std::string s(bytes, n);
        EXPECT_TRUE(needs_escape(s)) << uint32_t(cp);
        EXPECT_EQ(escape_controls(s).size(), 4 * n) << uint32_t(cp);
    }
    // their neighbours are kept
    for (char32_t cp : {char32_t(0x061B), char32_t(0x061D), char32_t(0x200D), char32_t(0x2010), char32_t(0x2027),
                        char32_t(0x202F), char32_t(0x2065), char32_t(0x206A), char32_t(0xA0)}) {
        char bytes[4];
        const size_t n = utf8::encode(cp, bytes);
        const std::string s(bytes, n);
        EXPECT_FALSE(needs_escape(s)) << uint32_t(cp);
        EXPECT_EQ(escape_controls(s), s) << uint32_t(cp);
    }
}

TEST(DetailTextChecks, AppendAndAgreement) {
    std::string out = "label: ";
    append_escaped_controls(out, "x\ny");
    EXPECT_EQ(out, "label: x\\x0Ay");
    append_escaped_controls(out, "");
    EXPECT_EQ(out, "label: x\\x0Ay");
    // needs_escape(s) exactly when the escape changes s: every pair of bytes
    for (int a = 0; a < 256; ++a) {
        for (int b = 0; b < 256; b += 3) {
            const std::string s = {char(a), char(b)};
            ASSERT_EQ(needs_escape(s), escape_controls(s) != s) << a << " " << b;
        }
    }
    static_assert(!needs_escape("plain"));
    static_assert(needs_escape("\x1b"));
}

// DESIGN 1034: one escape for both sinks. A StringBuilder gets the bytes a
// std::string gets, for every byte value 0-255 alone, after a kept prefix
// and before a kept suffix, every pair of them, and UTF-8 of every width
// (the form that kept printable ASCII alone is gone, DESIGN 1036)
TEST(DetailTextChecks, BothSinksGiveTheSameBytes) {
    using sgcl::detail::StringBuilder;
    auto both = [](std::string_view s) {
        std::string a = "<";
        StringBuilder b;
        b.append(std::string_view("<"));
        append_escaped_controls(a, s);
        append_escaped_controls(b, s);
        const sgcl::string bs = b.finish();
        EXPECT_EQ(std::string(bs.as_string_view()), a);
        return a.substr(1);
    };
    for (int v = 0; v < 256; ++v) {
        for (const std::string s : {std::string(1, char(v)), "ab" + std::string(1, char(v)) + "cd"}) {
            EXPECT_EQ(both(s), escape_controls(s)) << v;
        }
        for (int w = 0; w < 256; ++w) {
            const std::string s = {char(v), char(w)};
            ASSERT_EQ(both(s), escape_controls(s)) << v << " " << w;
        }
    }
    // UTF-8 of every width kept; a C1 control and U+202E escaped
    for (std::string_view s : {std::string_view("\xC5\xBC" "\xC3\xB3\xC5\x82w"), std::string_view("\xE2\x82\xAC"), std::string_view("\xF0\x9F\x98\x80"),
                               std::string_view("\xC2\x9B"), std::string_view("\xE2\x80\xAE"), std::string_view("")}) {
        EXPECT_EQ(both(s), escape_controls(s));
    }
    EXPECT_EQ(both("\xC5\xBC"), "\xC5\xBC");
    EXPECT_EQ(both("\xC2\x9B"), "\\xC2\\x9B");
}
