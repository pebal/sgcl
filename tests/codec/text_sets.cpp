//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The text forms of qr::encode and barcode::datamatrix, aztec and pdf417
// (DESIGN 662, 966): a literal, a char array, a char pointer, a std::string,
// a string and a piece of a string are each encoded as the text they are,
// through the string_view form, as the string's encodes it; bytes go as a
// span<const byte>, unchanged (for qr in one byte segment, where a text of
// digits is a numeric one). No argument converts to both forms
// (tests/codec/text_forms.cpp holds the forms both ways).
#include <tests/types.h>
#include <tests/common/text_kinds.h>
#include <sgcl/codec/barcode.h>
#include <sgcl/codec/qr.h>

#include <string>

using namespace sgcl;
using sgcl_test::each_text;
using sgcl_test::same_as_string;

namespace {
    // The symbol drawn, or what refused it
    template<class R>
    std::string drawn(const R& made) {
        return made ? std::string(made->to_svg().as_string_view()) : std::string("refused: ") + std::string(made.error().message().as_string_view());
    }
}

TEST(CodecTextSets_Tests, QrEncode) {
    same_as_string(each_text("Zażółć 0123456789", [](const auto& t) { return drawn(codec::qr::encode(t)); }));
    same_as_string(each_text("0123456789", [](const auto& t) { return drawn(codec::qr::encode(t, {.level = codec::qr::level::high})); }));
    // a text of digits is a numeric segment, its bytes one byte segment: two symbols
    auto text = codec::qr::encode("0123456789012345678901234567890123456789");
    auto bytes = codec::qr::encode(sgcl::string("0123456789012345678901234567890123456789").as_span());
    ASSERT_TRUE(text);
    ASSERT_TRUE(bytes);
    EXPECT_LT(text->version(), bytes->version());
    EXPECT_EQ(text->text(), bytes->text());
}

TEST(CodecTextSets_Tests, BarcodeDatamatrix) {
    same_as_string(each_text("Data Matrix 2026", [](const auto& t) { return drawn(codec::barcode::datamatrix(t)); }));
}

TEST(CodecTextSets_Tests, BarcodeAztec) {
    same_as_string(each_text("Aztec 2026", [](const auto& t) { return drawn(codec::barcode::aztec(t)); }));
    same_as_string(each_text("Aztec 2026", [](const auto& t) { return drawn(codec::barcode::aztec(t, {.correction = 50})); }));
}

TEST(CodecTextSets_Tests, BarcodePdf417) {
    same_as_string(each_text("PDF417 2026", [](const auto& t) { return drawn(codec::barcode::pdf417(t)); }));
}
