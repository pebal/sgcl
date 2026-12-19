//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The scans of the text and JSON handlers over values long enough to reach
// the blocks of sixteen bytes (src/core/detail/text_simd.h): one special at
// every place from 0 to 70 between plain runs. The expected forms are Go's
// log/slog: the text handler quotes a value with a space, '=', '"', a
// control or invalid UTF-8 and writes it as strconv.Quote does ('\\' and
// DEL alone need no quotes); the JSON handler escapes '"', '\\' and the
// controls and writes invalid UTF-8 as U+FFFD.
#include <tests/slog/common.h>

#include <string>

namespace {
    constexpr int64_t At = 1790604301123456789;   // 2026-09-28T14:05:01.123456789Z
}

TEST(SlogEscapeRuns_Tests, ASpecialAtEveryPlace) {
    struct Special {
        const char* in;
        bool quoted;          // by the text handler
        const char* text;     // inside the text handler's value
        const char* json;     // inside the JSON string
    };
    const Special specials[] = {
        {"\"", true, "\\\"", "\\\""},
        {"\\", false, "\\", "\\\\"},
        {"\n", true, "\\n", "\\n"},
        {"\x01", true, "\\x01", "\\u0001"},
        {"=", true, "=", "="},
        {" ", true, " ", " "},
        {"\x7f", false, "\x7f", "\x7f"},
        {"\xC3\xA9", false, "\xC3\xA9", "\xC3\xA9"},
        {"\xFF", true, "\\xff", "\xEF\xBF\xBD"},
    };
    slog_test::FixedTime at(At);
    for (size_t k = 0; k <= 70; ++k) {
        for (const Special& sp : specials) {
            std::string a(k, 'a'), b(40, 'b');
            std::string value = a + sp.in + b;
            auto [text, json] = slog_test::both([&](const slog::logger& l) { l.info("m", "k", value); });
            std::string v = a + sp.text + b;
            EXPECT_EQ(text, "time=2026-09-28T14:05:01.123Z level=INFO msg=m k=" + (sp.quoted ? "\"" + v + "\"" : v) + "\n")
                << k << " " << int(uint8_t(sp.in[0]));
            EXPECT_EQ(json, "{\"time\":\"2026-09-28T14:05:01.123456789Z\",\"level\":\"INFO\",\"msg\":\"m\",\"k\":\"" + a + sp.json + b +
                                "\"}\n")
                << k << " " << int(uint8_t(sp.in[0]));
        }
    }
}
