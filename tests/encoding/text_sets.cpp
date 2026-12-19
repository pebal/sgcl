//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The text forms of mime::sniff and plist::parse (DESIGN 662, 969, 970): a
// literal, a char array, a char pointer, a std::string, a string and a piece
// of a string each give what the string's form gives (the text's bytes,
// sniffed or parsed); bytes go as a span<const byte>, unchanged. Both read
// their text as a string_view (plist::parse since DESIGN 969, mime::sniff
// since 970), which reads a pointer as std does: a null char pointer is no
// text there, so a program's possibly null pointer goes through a string,
// whose constructor reads it as the empty text.
#include <tests/types.h>
#include <tests/common/text_kinds.h>
#include <tests/encoding/document_values.h>
#include <sgcl/encoding/mime.h>
#include <sgcl/encoding/plist.h>

#include <string>

using namespace sgcl;
using namespace sgcl::encoding;
using sgcl_test::each_text;
using sgcl_test::same_as_string;

TEST(EncodingTextSets_Tests, MimeSniff) {
    // WHATWG MIME Sniffing §7.1: "<!DOCTYPE HTML" is HTML, "%PDF-" a PDF
    auto html = each_text("<!DOCTYPE html><p>", [](const auto& t) { return mime::sniff(t); });
    same_as_string(html);
    EXPECT_EQ(html[sgcl_test::StringKind], "text/html; charset=utf-8");
    same_as_string(each_text("%PDF-1.7", [](const auto& t) { return mime::sniff(t); }));
    EXPECT_EQ(mime::sniff("%PDF-1.7"), mime::sniff(sgcl::string("%PDF-1.7").as_span()));
    EXPECT_EQ(mime::sniff(string(sgcl_test::null_text())), mime::sniff(string()));
}

TEST(EncodingTextSets_Tests, PlistParse) {
    auto answers = each_text(R"(<?xml version="1.0"?><plist version="1.0"><string>hi</string></plist>)", [](const auto& t) {
        auto p = plist::parse(t);
        return p ? std::string(exact_string(*p).value_or(string("?")).as_string_view()) : std::string("refused");
    });
    same_as_string(answers);
    EXPECT_EQ(answers[sgcl_test::StringKind], "hi");
    EXPECT_FALSE(plist::parse("bplist00"));                         // a binary plist cut short, as its bytes are
    EXPECT_FALSE(plist::parse(sgcl::string("bplist00").as_span()));
}
