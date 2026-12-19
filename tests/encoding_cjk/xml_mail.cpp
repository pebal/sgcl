//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// XML and mail in the multi byte encodings of txt (DESIGN 538, [25]): a
// program of its own, because it includes their tables
// (sgcl/txt/encodings/all.h), which tests_encoding does not — there the same
// declarations are refused as unsupported, which is what a program without
// the tables gets.
#include <tests/types.h>
#include <tests/encoding/xml_common.h>

#include <sgcl/txt/encodings/all.h>

#include <string>

namespace {
    std::string raw(const vector<byte>& v) {
        return std::string(reinterpret_cast<const char*>(v.data()), v.size());
    }
}

TEST(XmlMultiByte_Tests, ADeclarationOfAMultiByteEncoding) {
    for (auto [enc, name] : {std::pair{txt::encoding::shift_jis, "Shift_JIS"}, std::pair{txt::encoding::euc_jp, "EUC-JP"},
                             std::pair{txt::encoding::iso_2022_jp, "ISO-2022-JP"}, std::pair{txt::encoding::gb18030, "GB18030"},
                             std::pair{txt::encoding::gbk, "GB2312"}, std::pair{txt::encoding::big5, "Big5"},
                             std::pair{txt::encoding::euc_kr, "EUC-KR"}}) {
        std::string text = enc == txt::encoding::big5 ? "繁體" : enc == txt::encoding::euc_kr ? "한국어"
                         : enc == txt::encoding::gb18030 || enc == txt::encoding::gbk ? "中文" : "日本語";
        std::string doc = std::string("<?xml version='1.0' encoding='") + name + "'?><a>" + text + "</a>";
        auto bytes = raw(txt::encode(string(doc), enc));
        std::string want = "S {}a\nT \"" + text + "\"\nE {}a\n";
        auto d = xml_test::dump(bytes);
        ASSERT_TRUE(d.ok) << name << ": " << (d.error ? d.error->message().as_string_view() : std::string_view());
        EXPECT_EQ(d.tokens.substr(d.tokens.find("S {}a")), want) << name;
        // a byte at a time: a character cut by every read is whole again
        for (size_t piece : {1, 2, 3, 7}) {
            auto s = xml_test::dump_stream(bytes, piece);
            ASSERT_TRUE(s.ok) << name << " " << piece;
            EXPECT_EQ(s.tokens, d.tokens) << name << " " << piece;
        }
    }
}

TEST(XmlMultiByte_Tests, ABadSequenceIsAReplacementCharacter) {
    // a lead byte with a trail that cannot follow it, inside a text
    std::string doc = "<?xml version='1.0' encoding='Shift_JIS'?><a>\x81\x20</a>";
    auto d = xml_test::dump(doc);
    ASSERT_TRUE(d.ok);
    EXPECT_NE(d.tokens.find("\xEF\xBF\xBD "), std::string::npos);
    // a document cut in the middle of a character ends with one
    auto cut = xml_test::dump(std::string("<?xml version='1.0' encoding='EUC-KR'?><a>\xB0"));
    EXPECT_FALSE(cut.ok);
}

TEST(MailMultiByte_Tests, Iso2022JpIsNotItsBytes) {
    // the subject in an encoded word and the body in 7 bit ISO-2022-JP, as
    // Japanese mail has been written since RFC 1468
    std::string body = raw(txt::encode(string("日本語のメール"), txt::encoding::iso_2022_jp));
    std::string subject = raw(txt::encode(string("件名"), txt::encoding::iso_2022_jp));
    auto b64 = [](const std::string& s) {
        static const char* abc = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        std::string out;
        size_t i = 0;
        for (; i + 2 < s.size(); i += 3) {
            uint32_t v = uint32_t(uint8_t(s[i])) << 16 | uint32_t(uint8_t(s[i + 1])) << 8 | uint8_t(s[i + 2]);
            out += {abc[v >> 18], abc[(v >> 12) & 63], abc[(v >> 6) & 63], abc[v & 63]};
        }
        if (i + 1 == s.size()) {
            uint32_t v = uint32_t(uint8_t(s[i])) << 16;
            out += {abc[v >> 18], abc[(v >> 12) & 63], '=', '='};
        } else if (i + 2 == s.size()) {
            uint32_t v = uint32_t(uint8_t(s[i])) << 16 | uint32_t(uint8_t(s[i + 1])) << 8;
            out += {abc[v >> 18], abc[(v >> 12) & 63], abc[(v >> 6) & 63], '='};
        }
        return out;
    };
    std::string text = "From: a@example.com\r\nSubject: =?ISO-2022-JP?B?" + b64(subject) + "?=\r\n"
                       "MIME-Version: 1.0\r\nContent-Type: text/plain; charset=ISO-2022-JP\r\n"
                       "Content-Transfer-Encoding: 7bit\r\n\r\n" + body + "\r\n";
    auto m = encoding::email::parse(string(text));
    ASSERT_TRUE(m.has_value());
    EXPECT_EQ(m->subject(), "件名");
    EXPECT_EQ(m->text(), "日本語のメール\n");                         // text(): the line breaks LF (email/text.md)
    // a charset of Shift_JIS in an encoded word too
    std::string sjis = raw(txt::encode(string("日本"), txt::encoding::shift_jis));
    std::string q;
    for (unsigned char c : sjis) {
        char hex[4];
        std::snprintf(hex, sizeof(hex), "=%02X", c);
        q += hex;
    }
    auto n = encoding::email::parse(string("Subject: =?Shift_JIS?Q?" + q + "?=\r\n\r\n"));
    ASSERT_TRUE(n.has_value());
    EXPECT_EQ(n->subject(), "日本");
}
