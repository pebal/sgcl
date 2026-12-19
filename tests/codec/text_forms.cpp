//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The text forms of codec (DESIGN 962, 966): the symbols' encoders
// (barcode's nineteen, qr::encode), load, save, image::save and
// metadata::load only read their text and take a string_view, so
// every text a caller holds passes as it is, and a text built per call (a
// document node, a class with as_string() alone) passes through its
// as_string(), spelled at the call. qr::encode and barcode's datamatrix,
// aztec and pdf417 keep two forms, the view and span<const byte>: no
// argument converts to both, so a literal, a string, a text slice, a
// std::string and a view take the text's form and a vector<byte> or a span
// the bytes' (the template that broke a literal's tie between a string and
// bytes is gone). A char array is read as std reads it into a view, to its
// first NUL (DESIGN 980: these are functions, not constructors; an array
// without a NUL is the program's error, as with std::string_view). The task
// forms (async_load, async_save, image::async_save) keep their path past the
// call, and metadata::from_exif keeps its XMP packet in the metadata it
// returns (a string's packet the same object): they keep const string&, which
// takes every text but a std::string_view, whose copy is spelled at the call,
// string(sv) (DESIGN 985).
#include <sgcl/codec/barcode.h>
#include <sgcl/codec/files.h>
#include <sgcl/codec/metadata.h>
#include <sgcl/codec/qr.h>
#include <sgcl/core/mixin/text.h>
#include <sgcl/encoding/json.h>
#include <tests/common/temp_dir.h>
#include <tests/common/text_kinds.h>
#include <tests/types.h>

#include <cstdio>
#include <type_traits>
#include <utility>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace {
    using codec::barcode;
    using codec::qr;

    struct Viewed : mixin::text<Viewed> {   // a text of the program's with a view
        using families = sgcl::families<family::text>;
        char chars[16] = "4006381333931";
        string_view as_string_view() const noexcept { return chars; }
    };

    struct Built : mixin::text<Built> {   // a text built per call: no view
        using families = sgcl::families<family::text>;
        string as_string() const { return string("4006381333931"); }
    };

    template<class A>
    concept Encodes = requires(const A& a) {
        barcode::code128(a); barcode::gs1_128(a); barcode::gs1_datamatrix(a); barcode::ean13(a); barcode::ean8(a);
        barcode::upca(a); barcode::upce(a); barcode::itf(a); barcode::ean13(a, a); barcode::upca(a, a); barcode::upce(a, a);
        barcode::code39(a); barcode::code39(a, {.check = true}); barcode::code93(a); barcode::codabar(a); barcode::databar(a);
        barcode::databar(a, {}); barcode::databar_expanded(a); barcode::databar_expanded(a, {}); barcode::datamatrix(a);
        barcode::aztec(a); barcode::aztec(a, {.correction = 50}); barcode::pdf417(a); barcode::pdf417(a, {.level = 2});
        qr::encode(a); qr::encode(a, {.level = qr::level::high});
    };

    template<class A>
    concept ReadsPath = requires(const codec::image& im, const A& a) {
        codec::load(a); codec::load(a, {}); codec::save(im, a); codec::save(im, a, {}); im.save(a); im.save(a, {});
        codec::metadata::load(a); codec::metadata::load(a, {});
    };

    template<class A>
    concept KeepsPath = requires(const codec::image& im, const A& a) {
        codec::async_load(a); codec::async_save(im, a); im.async_save(a); im.async_save(a, {});
    };

    template<class A>
    concept KeepsPacket = requires(span<const byte> exif, const A& a) { codec::metadata::from_exif(exif, a); };

    // the bytes' form of the three barcodes and qr, without the text's
    template<class A>
    concept EncodesBytes = requires(const A& a) {
        barcode::datamatrix(a); barcode::aztec(a); barcode::pdf417(a); qr::encode(a);
    };

    template<template<class> class C>
    constexpr bool every_text = C<const char*>::value && C<char*>::value && C<char[8]>::value && C<std::string>::value
                             && C<std::string_view>::value && C<string>::value && C<string_slice>::value && C<Viewed>::value;

    // the texts a const string& takes implicitly: every one but a
    // std::string_view, explicit by DESIGN 985
    template<template<class> class C>
    constexpr bool kept_text = C<const char*>::value && C<char*>::value && C<char[8]>::value && C<std::string>::value
                            && C<string>::value && C<string_slice>::value && C<Viewed>::value;

    template<class A> struct EN { static constexpr bool value = Encodes<A>; };
    template<class A> struct RP { static constexpr bool value = ReadsPath<A>; };
    template<class A> struct KP { static constexpr bool value = KeepsPath<A>; };
    template<class A> struct KX { static constexpr bool value = KeepsPacket<A>; };

    template<class D>
    concept EncodesNode = requires(const D& j) { barcode::code128(j); };

    template<class D>
    concept LoadsNode = requires(const D& j) { codec::load(j); };

    // The symbol drawn, or what refused it: the answer every kind of text
    // must give alike
    template<class R>
    std::string drawn(const R& made) {
        return made ? std::string(made->to_svg().as_string_view()) : std::string("refused: ") + std::string(made.error().message().as_string_view());
    }
}

TEST(CodecTextForms_Tests, ReadOnlyFormsTakeEveryText) {
    static_assert(every_text<EN> && every_text<RP>);
    static_assert(!Encodes<Built> && !ReadsPath<Built>);
    static_assert(!Encodes<int*> && !ReadsPath<double>);
    // a document node is a text built per call: its as_string() at the call
    static_assert(!EncodesNode<encoding::json> && !LoadsNode<encoding::json>);
    static_assert(requires(const encoding::json& j) { barcode::code128(j.as_string()); codec::load(j.as_string()); });
    encoding::json j = encoding::json::parse(R"({"gtin": "4006381333931"})").value();
    EXPECT_EQ(drawn(barcode::ean13(j["gtin"].as_string())), drawn(barcode::ean13(Viewed())));
    EXPECT_EQ(drawn(barcode::ean13(Built().as_string())), drawn(barcode::ean13("4006381333931")));
}

// The task forms keep the path until the task runs, from_exif its packet:
// const string&, every text a string converts from implicitly (a string of a
// text built per call too; a std::string_view's copy spelled at the call,
// string(sv), DESIGN 985), no null pointer
TEST(CodecTextForms_Tests, KeptFormsStayStrings) {
    static_assert(kept_text<KP> && KeepsPath<Built> && kept_text<KX> && KeepsPacket<Built>);
    static_assert(!KeepsPath<std::nullptr_t> && !KeepsPacket<std::nullptr_t>);
    static_assert(!KeepsPath<std::string_view> && KeepsPath<string>);
}

// from_exif keeps a string's packet as it is, the same object; every other
// kind of the same text gives the same packet
TEST(CodecTextForms_Tests, FromExifKeepsTheCallersPacket) {
    const string packet("<x:xmpmeta xmlns:x=\"adobe:ns:meta/\"/>");
    EXPECT_EQ(codec::metadata::from_exif({}, packet).xmp().data(), packet.data());
    sgcl_test::same_as_string(sgcl_test::each_text("<x:xmpmeta xmlns:x=\"adobe:ns:meta/\"/>", [](const auto& t) {
        return std::string(codec::metadata::from_exif({}, t).xmp().as_string_view());
    }));
    const std::string_view view = "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\"/>";
    EXPECT_EQ(codec::metadata::from_exif({}, string(view)).xmp(), view);
    // a packet ending in NULs (some writers pad it) is kept without them: a copy
    const string padded = string::concat(view, string(size_t(2), '\0'));
    ASSERT_EQ(padded.size(), view.size() + 2);
    EXPECT_EQ(codec::metadata::from_exif({}, padded).xmp(), view);
    EXPECT_TRUE(codec::metadata::from_exif({}).xmp().empty());
}

// Text the metadata keeps is handed out as it is kept (RULES 4 "Text out",
// DESIGN 1009 D6): xmp() the state's string by reference, the eight text
// fields their optional by reference; the same object at each call and in
// every copy of the handle, no copy made
TEST(CodecTextForms_Tests, KeptTextIsHandedOutByReference) {
    using M = const codec::metadata&;
    static_assert(std::is_same_v<decltype(std::declval<M>().xmp()), const string&>);
    static_assert(std::is_same_v<decltype(std::declval<M>().make()), const optional<string>&>);
    static_assert(std::is_same_v<decltype(std::declval<M>().model()), const optional<string>&>);
    static_assert(std::is_same_v<decltype(std::declval<M>().lens_make()), const optional<string>&>);
    static_assert(std::is_same_v<decltype(std::declval<M>().lens_model()), const optional<string>&>);
    static_assert(std::is_same_v<decltype(std::declval<M>().software()), const optional<string>&>);
    static_assert(std::is_same_v<decltype(std::declval<M>().artist()), const optional<string>&>);
    static_assert(std::is_same_v<decltype(std::declval<M>().copyright()), const optional<string>&>);
    static_assert(std::is_same_v<decltype(std::declval<M>().description()), const optional<string>&>);
    const string packet("<x:xmpmeta xmlns:x=\"adobe:ns:meta/\"/>");
    const codec::metadata m = codec::metadata::from_exif({}, packet);
    EXPECT_EQ(&m.xmp(), &m.xmp());
    EXPECT_EQ(m.xmp().data(), packet.data());
    const codec::metadata copy = m;
    EXPECT_EQ(&copy.xmp(), &m.xmp());
    EXPECT_EQ(&copy.make(), &m.make());
    EXPECT_FALSE(m.make());
    // a moved-from handle is the same handle (its word copied)
    codec::metadata moved = m;
    const codec::metadata to = std::move(moved);
    EXPECT_EQ(&to.xmp(), &m.xmp());
    EXPECT_EQ(&moved.xmp(), &m.xmp());
}

// Text and bytes: two forms, each argument reaching one of them alone
TEST(CodecTextForms_Tests, TextAndBytesTakeTheirOwnForms) {
    static_assert(every_text<EN>);
    static_assert(EncodesBytes<vector<byte>> && EncodesBytes<span<const byte>> && EncodesBytes<span<byte>> && EncodesBytes<std::vector<byte>>);
    static_assert(EncodesBytes<array<byte, 4>> && EncodesBytes<slice<const byte>>);
    static_assert(!EncodesBytes<vector<char>> && !EncodesBytes<std::vector<char>> && !EncodesBytes<vector<int>>);
    // a QR code tells the forms apart: a text of digits is a numeric
    // segment, its bytes one byte segment, a larger symbol
    const char digits[] = "0123456789012345678901234567890123456789";
    const string kept(digits);
    const vector<byte> bytes(kept.as_span().begin(), kept.as_span().end());
    const std::vector<byte> std_bytes(kept.as_span().begin(), kept.as_span().end());
    const int text_version = value_of(qr::encode(digits)).version();
    EXPECT_EQ(value_of(qr::encode(kept)).version(), text_version);
    EXPECT_EQ(value_of(qr::encode(kept.substr(0))).version(), text_version);
    EXPECT_EQ(value_of(qr::encode(std::string(digits))).version(), text_version);
    EXPECT_EQ(value_of(qr::encode(std::string_view(digits))).version(), text_version);
    const int bytes_version = value_of(qr::encode(bytes)).version();
    EXPECT_LT(text_version, bytes_version);
    EXPECT_EQ(value_of(qr::encode(span<const byte>(bytes))).version(), bytes_version);
    EXPECT_EQ(value_of(qr::encode(std_bytes)).version(), bytes_version);
    EXPECT_EQ(value_of(qr::encode(kept.as_span())).version(), bytes_version);
    // the barcodes encode a text's characters and the same bytes alike
    EXPECT_EQ(drawn(barcode::datamatrix(digits)), drawn(barcode::datamatrix(bytes)));
    EXPECT_EQ(drawn(barcode::aztec(kept)), drawn(barcode::aztec(span<const byte>(bytes))));
    EXPECT_EQ(drawn(barcode::pdf417(std::string(digits))), drawn(barcode::pdf417(std_bytes)));
}

// A char array goes to the view as std makes one of it: up to its first NUL
TEST(CodecTextForms_Tests, ACharArrayIsReadToItsNul) {
    char room[32] = "Data Matrix 2026";   // NULs after the text
    char cut[16] = {'A', 'z', 't', 'e', 'c', '\0', 'x', 'y'};
    EXPECT_EQ(drawn(barcode::datamatrix(room)), drawn(barcode::datamatrix("Data Matrix 2026")));
    EXPECT_EQ(drawn(barcode::aztec(cut)), drawn(barcode::aztec("Aztec")));
    EXPECT_EQ(drawn(qr::encode(room)), drawn(qr::encode(string("Data Matrix 2026"))));
}

TEST(CodecTextForms_Tests, EveryKindEncodesAlike) {
    using sgcl_test::each_text_and_view;
    using sgcl_test::same_as_string_and_view;
    same_as_string_and_view(each_text_and_view("SGCL-128 0123", [](const auto& t) { return drawn(barcode::code128(t)); }));
    same_as_string_and_view(each_text_and_view("(01)09501101530003(17)140704(10)AB-123", [](const auto& t) { return drawn(barcode::gs1_128(t)); }));
    same_as_string_and_view(each_text_and_view("(01)09501101530003(17)140704(10)AB-123", [](const auto& t) { return drawn(barcode::gs1_datamatrix(t)); }));
    same_as_string_and_view(each_text_and_view("400638133393", [](const auto& t) { return drawn(barcode::ean13(t)); }));
    same_as_string_and_view(each_text_and_view("9638507", [](const auto& t) { return drawn(barcode::ean8(t)); }));
    same_as_string_and_view(each_text_and_view("03600029145", [](const auto& t) { return drawn(barcode::upca(t)); }));
    same_as_string_and_view(each_text_and_view("0425261", [](const auto& t) { return drawn(barcode::upce(t)); }));
    same_as_string_and_view(each_text_and_view("12345678901231", [](const auto& t) { return drawn(barcode::itf(t)); }));
    same_as_string_and_view(each_text_and_view("12", [](const auto& t) { return drawn(barcode::ean13("400638133393", t)); }));
    same_as_string_and_view(each_text_and_view("400638133393", [](const auto& t) { return drawn(barcode::ean13(t, "12")); }));
    same_as_string_and_view(each_text_and_view("12345", [](const auto& t) { return drawn(barcode::upca("03600029145", t)); }));
    same_as_string_and_view(each_text_and_view("12", [](const auto& t) { return drawn(barcode::upce("0425261", t)); }));
    same_as_string_and_view(each_text_and_view("SGCL-39", [](const auto& t) { return drawn(barcode::code39(t)); }));
    same_as_string_and_view(each_text_and_view("Code 93", [](const auto& t) { return drawn(barcode::code93(t)); }));
    same_as_string_and_view(each_text_and_view("A40156B", [](const auto& t) { return drawn(barcode::codabar(t)); }));
    same_as_string_and_view(each_text_and_view("0950110153000", [](const auto& t) { return drawn(barcode::databar(t)); }));
    same_as_string_and_view(each_text_and_view("(01)09501101530003(3103)000123", [](const auto& t) { return drawn(barcode::databar_expanded(t)); }));
    same_as_string_and_view(each_text_and_view("Data Matrix 2026", [](const auto& t) { return drawn(barcode::datamatrix(t)); }));
    same_as_string_and_view(each_text_and_view("Aztec 2026", [](const auto& t) { return drawn(barcode::aztec(t)); }));
    same_as_string_and_view(each_text_and_view("PDF417 2026", [](const auto& t) { return drawn(barcode::pdf417(t)); }));
    same_as_string_and_view(each_text_and_view("Zażółć 0123456789", [](const auto& t) { return drawn(qr::encode(t)); }));
    // a text the encoder refuses, refused alike
    same_as_string_and_view(each_text_and_view("12a", [](const auto& t) { return drawn(barcode::ean13(t)); }));
}

TEST(CodecTextForms_Tests, EveryKindNamesThePathAlike) {
    const sgcl_test::TempDir dir("codec-text-forms");
    const std::string base = (dir.path() / "image").string();
    codec::image im(3, 2, codec::pixel_format::rgb8);
    // the path of each kind: base + ".png", a piece of a longer string among them
    char text[256];
    std::snprintf(text, sizeof text, "%s.png", base.c_str());
    const std::string path(text);
    auto saved = [&](const auto& t) {
        std::filesystem::remove(path);
        const bool ok = bool(codec::save(im, t)) && std::filesystem::exists(path);
        std::filesystem::remove(path);
        const bool own = bool(im.save(t, {.quality = 90})) && std::filesystem::exists(path);
        return ok && own;
    };
    auto loaded = [&](const auto& t) {
        auto back = codec::load(t);
        return back ? std::to_string(back->width()) + "x" + std::to_string(back->height()) : std::string("refused");
    };
    auto meta = [&](const auto& t) { return bool(codec::metadata::load(t)); };
    // a literal is no kind here (the path is made at run time); every other kind is
    auto each = [&](auto&& f) {
        std::vector<decltype(f(path))> out;
        sgcl::string kept(path.c_str());
        sgcl::string wrapped = sgcl::string::concat("<<", kept, ">>");
        char array[256];
        std::snprintf(array, sizeof array, "%s", path.c_str());
        out.push_back(f(path.c_str()));
        out.push_back(f(array));
        out.push_back(f(path));
        out.push_back(f(std::string_view(path)));
        out.push_back(f(kept));
        out.push_back(f(wrapped.substr(2, path.size())));
        return out;
    };
    for (bool ok : each(saved)) {
        EXPECT_TRUE(ok);
    }
    ASSERT_TRUE(codec::save(im, path));
    for (const auto& s : each(loaded)) {
        EXPECT_EQ(s, "3x2");
    }
    for (bool ok : each(meta)) {
        EXPECT_TRUE(ok);
    }
}
