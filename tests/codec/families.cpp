//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// codec: the families of the module (DESIGN 650, 734, 790; MIXINS.md §9):
// every file format of images lists codec::family::image_format by its
// line, qr and barcode codec::family::symbol, and meets the contract
// (codec/family.h); a type outside the family does not, a look-alike of the
// program's with the methods and no line is refused and so is a liar with
// the line and not the contract (membership is nominal); every operation of
// each family is called through the form a function takes — a template
// parameter for the formats (a family of types), `const
// req::declares<codec::family::symbol> auto&` for the symbols — on every
// member and on a minimal class of the test's own with the line and the
// contract alone (decode with and without its decode_options, DESIGN 1021
// point 6); the formats are empty aggregates without a base, the
// symbols one-word handles, as before; a function of the program's over any
// format encodes and decodes through each lossless one, pixel for pixel.
#include <sgcl/io/stream.h>
#include <tests/codec/common.h>

#include <cstdint>
#include <type_traits>

using namespace sgcl;
using codec::pixel_format;

namespace {
    using sgcl::req::declares;
    namespace kf = codec::family;

    // ------------------------------------------------------------ the program's classes
    // A format of the program's: a 1x1 gray image whose one pixel is the
    // file's first byte (an empty file is unexpected_end; a limit of no
    // pixels too_large); read from a stream, the first byte read
    struct MinFormat {
        using families = sgcl::families<kf::image_format>;

        static expected<codec::image, codec::error> decode(span<const byte> data, const codec::decode_options& o = {}) {
            if (data.empty()) {
                return unexpected<codec::error>(codec::error(codec::errc::unexpected_end, 0));
            }
            if (o.limits.max_pixels < 1) {
                return unexpected<codec::error>(codec::error(codec::errc::too_large, 0));
            }
            codec::image im(1, 1, pixel_format::gray8);
            im.pixels()[0] = data[0];
            return im;
        }

        static expected<codec::image, codec::error> decode(const io::reader& in, const codec::decode_options& o = {}) {
            byte b[1];
            auto n = in.read(span<byte>(b, 1));
            if (!n) {
                return unexpected<codec::error>(codec::error(n.error(), 0));
            }
            return decode(span<const byte>(b, *n), o);
        }
    };

    struct LookAlikeFormat {
        static expected<codec::image, codec::error> decode(const slice<const byte>&, const codec::decode_options& = {}) noexcept;
        static expected<codec::image, codec::error> decode(const io::reader&, const codec::decode_options& = {}) noexcept;
    };

    struct LiarFormat {   // no decode of a stream
        using families = sgcl::families<kf::image_format>;

        static expected<codec::image, codec::error> decode(const slice<const byte>&, const codec::decode_options& = {}) noexcept;
    };

    struct NoOptionsFormat {   // no decode with options (DESIGN 1021 point 6: heif and jxl had none)
        using families = sgcl::families<kf::image_format>;

        static expected<codec::image, codec::error> decode(span<const byte>) noexcept;
        static expected<codec::image, codec::error> decode(const io::reader&) noexcept;
    };

    // A symbol of the program's: found where the image's first pixel is
    // dark (below 128), its text "min", its data those three bytes
    struct MinSymbol {
        using families = sgcl::families<kf::symbol>;

        static expected<MinSymbol, codec::error> read(const codec::image& im) {
            auto all = read_all(im);
            if (all.empty()) {
                return unexpected<codec::error>(codec::error(codec::errc::not_found, 0));
            }
            return all[0];
        }

        static vector<MinSymbol> read_all(const codec::image& im) {
            vector<MinSymbol> v;
            auto px = im.pixels();
            if (!px.empty() && uint8_t(px[0]) < 128) {
                v.push_back(MinSymbol{});
            }
            return v;
        }

        string text() const {
            return string("min");
        }

        vector<byte> data() const {
            return vector<byte>{byte('m'), byte('i'), byte('n')};
        }

        array<math::point, 4> corners() const noexcept {
            return {};
        }

        string to_svg() const {
            return string("<svg/>");
        }
    };

    struct LookAlikeSymbol {
        static expected<LookAlikeSymbol, codec::error> read(const codec::image&);
        static vector<LookAlikeSymbol> read_all(const codec::image&);
        string text() const;
        vector<byte> data() const;
        array<math::point, 4> corners() const noexcept;
        string to_svg() const;
    };

    struct LiarSymbol {   // no to_svg
        using families = sgcl::families<kf::symbol>;

        static expected<LiarSymbol, codec::error> read(const codec::image&);
        static vector<LiarSymbol> read_all(const codec::image&);
        string text() const;
        vector<byte> data() const;
        array<math::point, 4> corners() const noexcept;
    };

    // ------------------------------------------------------------ membership
    template<class F>
    constexpr bool format = declares<F, kf::image_format> && !declares<F, kf::symbol>;

    static_assert(format<codec::png> && format<codec::jpeg> && format<codec::gif> && format<codec::webp> && format<codec::heif> && format<codec::tiff>
                  && format<codec::bmp> && format<codec::ico> && format<codec::qoi> && format<codec::pnm> && format<codec::hdr> && format<codec::exr>
                  && format<codec::jxl>   // read only: the system's codec has no encoder here
                  && format<MinFormat>);
    static_assert(declares<const codec::png&, kf::image_format>);   // as a parameter sees it
    static_assert(!declares<codec::image, kf::image_format>);
    static_assert(!declares<codec::frames, kf::image_format>);
    static_assert(!declares<codec::qr, kf::image_format>);
    static_assert(!declares<codec::metadata, kf::image_format>);
    static_assert(!declares<compress::level, kf::image_format>);
    static_assert(!declares<LookAlikeFormat, kf::image_format>);
    static_assert(!declares<LiarFormat, kf::image_format>);
    static_assert(!declares<NoOptionsFormat, kf::image_format>);

    static_assert(declares<codec::qr, kf::symbol> && declares<codec::barcode, kf::symbol> && declares<MinSymbol, kf::symbol>);
    static_assert(!declares<codec::image, kf::symbol>);
    static_assert(!declares<codec::structured_append, kf::symbol>);
    static_assert(!declares<LookAlikeSymbol, kf::symbol>);
    static_assert(!declares<LiarSymbol, kf::symbol>);

    // ------------------------------------------------------------ the members' layout and manners, as before (f101b1b45)
    // A format is an empty aggregate of static functions with no base now;
    // a symbol a handle of one word, copied without a throw
    template<class F>
    constexpr bool empty_value = std::is_empty_v<F> && std::is_aggregate_v<F> && std::is_standard_layout_v<F> && std::is_trivially_copyable_v<F>
                                 && std::is_nothrow_default_constructible_v<F> && std::is_nothrow_copy_constructible_v<F> && sizeof(F) == 1
                                 && std::is_same_v<decltype(F{}), F>;

    static_assert(empty_value<codec::png> && empty_value<codec::jpeg> && empty_value<codec::gif> && empty_value<codec::webp> && empty_value<codec::heif>
                  && empty_value<codec::tiff> && empty_value<codec::bmp> && empty_value<codec::ico> && empty_value<codec::qoi> && empty_value<codec::pnm>
                  && empty_value<codec::hdr> && empty_value<codec::exr> && empty_value<codec::jxl>);

    template<class S>
    constexpr bool one_word = sizeof(S) == 8 && std::is_standard_layout_v<S> && std::is_nothrow_copy_constructible_v<S> && std::is_nothrow_copy_assignable_v<S>
                              && std::is_nothrow_move_constructible_v<S> && !std::is_default_constructible_v<S>;

    static_assert(one_word<codec::qr> && one_word<codec::barcode>);
    static_assert(sgcl::req::handle<codec::qr> && sgcl::req::handle<codec::barcode>);

    // ------------------------------------------------------------ every operation through the form the library uses
    // Any format: a family of types, so a template parameter; decode of
    // bytes and of a stream
    template<class F>
    requires declares<F, kf::image_format>
    expected<codec::image, codec::error> decoded(span<const byte> file, bool streamed) {
        if (!streamed) {
            return F::decode(file);
        }
        io::buffer b(vector<byte>(from_range, file));   // the buffer keeps its bytes: a copy with its owner
        return F::decode(io::reader(b));
    }

    // The same with options (the contract's second form, DESIGN 1021 point 6)
    template<class F>
    requires declares<F, kf::image_format>
    expected<codec::image, codec::error> decoded(span<const byte> file, bool streamed, const codec::decode_options& o) {
        if (!streamed) {
            return F::decode(file, o);
        }
        io::buffer b(vector<byte>(from_range, file));
        return F::decode(io::reader(b), o);
    }

    // Any format that writes: a limit of fewer pixels than its image holds
    // is too_large, from bytes and from a stream, and the default options
    // decode it; the options reach the decoder through the family
    template<class F>
    void limited(pixel_format pf) {
        SCOPED_TRACE(typeid(F).name());
        codec::image im(17, 9, pf);
        auto file = F::encode(im);
        ASSERT_TRUE(file);
        codec::decode_options few;
        few.limits.max_pixels = 17 * 9 - 1;
        for (bool streamed : {false, true}) {
            auto refused = decoded<F>(*file, streamed, few);
            ASSERT_FALSE(refused);
            EXPECT_EQ(refused.error().code(), codec::errc::too_large);
            auto whole = decoded<F>(*file, streamed, codec::decode_options{});
            ASSERT_TRUE(whole);
            EXPECT_EQ(whole->width(), 17u);
        }
    }

    // A function of the program's over any format that writes: the file of
    // im as bytes and back (encode is the class's own, asked here)
    template<class F>
    requires declares<F, kf::image_format>
    expected<codec::image, codec::error> through(const codec::image& im) {
        auto file = F::encode(im);
        if (!file) {
            return unexpected<codec::error>(file.error());
        }
        return F::decode(*file);
    }

    template<class F>
    void lossless(pixel_format pf) {
        SCOPED_TRACE(typeid(F).name());
        codec::image im(17, 9, pf);
        auto px = im.pixels();
        for (size_t i = 0; i < px.size(); ++i) {
            px[i] = byte(uint8_t(i * 37 + 11));
        }
        if (pf == pixel_format::rgba8) {
            for (size_t i = 3; i < px.size(); i += 4) {
                px[i] = byte(255);   // opaque: ICO's BMP entries and QOI keep straight alpha, every format the colors
            }
        }
        auto back = through<F>(im);
        ASSERT_TRUE(back);
        ASSERT_EQ(back->width(), 17u);
        ASSERT_EQ(back->height(), 9u);
        auto got = back->convert(pf);
        ASSERT_TRUE(got.pixels().size() == px.size());
        EXPECT_TRUE(std::equal(px.begin(), px.end(), got.pixels().begin()));
        // and decoded from a stream: the same pixels
        auto file = F::encode(im);
        ASSERT_TRUE(file);
        auto streamed = decoded<F>(*file, true);
        ASSERT_TRUE(streamed);
        auto sg = streamed->convert(pf);
        EXPECT_TRUE(std::equal(px.begin(), px.end(), sg.pixels().begin()));
    }

    // Any format: damaged data is an error of the format, from bytes and from
    // a stream alike, never a throw
    template<class F>
    void refuses_damaged() {
        SCOPED_TRACE(typeid(F).name());
        const char junk[] = "this is no image of any format at all, only words";
        span<const byte> b(reinterpret_cast<const byte*>(junk), sizeof junk - 1);
        EXPECT_FALSE((decoded<F>(b, false)));
        EXPECT_FALSE((decoded<F>(b, true)));
    }

    // Any symbol: every operation of the contract through the object
    struct Seen {
        std::string text;
        size_t bytes = 0;
        bool svg = false;
        size_t found = 0;
    };

    template<class S>
    Seen symbol_operations(const declares<kf::symbol> auto& s, const codec::image& im) {
        Seen r;
        r.text = std::string(s.text().as_string_view());
        r.bytes = s.data().size();
        (void)s.corners();
        r.svg = s.to_svg().as_string_view().find("<svg") != std::string_view::npos;
        r.found = S::read_all(im).size();
        return r;
    }
}

TEST(CodecFamilies_Tests, AnyLosslessFormatThroughTheFamily) {
    lossless<codec::png>(pixel_format::rgba8);
    lossless<codec::bmp>(pixel_format::rgb8);
    lossless<codec::qoi>(pixel_format::rgba8);
    lossless<codec::tiff>(pixel_format::rgb8);
    lossless<codec::pnm>(pixel_format::rgb8);
    lossless<codec::ico>(pixel_format::rgba8);
}

TEST(CodecFamilies_Tests, EveryFormatRefusesDamagedDataThroughTheFamily) {
    refuses_damaged<codec::png>();
    refuses_damaged<codec::jpeg>();
    refuses_damaged<codec::gif>();
    refuses_damaged<codec::webp>();
    refuses_damaged<codec::heif>();
    refuses_damaged<codec::tiff>();
    refuses_damaged<codec::bmp>();
    refuses_damaged<codec::ico>();
    refuses_damaged<codec::qoi>();
    refuses_damaged<codec::pnm>();
    refuses_damaged<codec::hdr>();
    refuses_damaged<codec::exr>();
    refuses_damaged<codec::jxl>();
}

TEST(CodecFamilies_Tests, EveryFormatTakesDecodeOptionsThroughTheFamily) {
    limited<codec::png>(pixel_format::rgba8);
    limited<codec::jpeg>(pixel_format::rgb8);
    limited<codec::gif>(pixel_format::rgba8);
    limited<codec::webp>(pixel_format::rgba8);
    limited<codec::tiff>(pixel_format::rgb8);
    limited<codec::bmp>(pixel_format::rgb8);
    limited<codec::ico>(pixel_format::rgba8);
    limited<codec::qoi>(pixel_format::rgba8);
    limited<codec::pnm>(pixel_format::rgb8);
    limited<codec::hdr>(pixel_format::rgb_f32);
    limited<codec::exr>(pixel_format::rgba_f32);
    if (codec::heif::encode(codec::image(16, 16, pixel_format::rgb8))) {   // the system's HEVC encoder, where it has one
        limited<codec::heif>(pixel_format::rgb8);
    }
    // jxl writes nothing: its options through the family in tests/codec/jxl.cpp
    vector<byte> one{byte(7)};
    codec::decode_options none;
    none.limits.max_pixels = 0;
    for (bool streamed : {false, true}) {
        auto refused = decoded<MinFormat>(one.as_slice(), streamed, none);
        ASSERT_FALSE(refused);
        EXPECT_EQ(refused.error().code(), codec::errc::too_large);
    }
}

TEST(CodecFamilies_Tests, TheProgramsFormatThroughTheFamily) {
    vector<byte> file{byte(200), byte(1)};
    for (bool streamed : {false, true}) {
        auto im = decoded<MinFormat>(file.as_slice(), streamed);
        ASSERT_TRUE(im);
        EXPECT_EQ(im->width(), 1u);
        EXPECT_EQ(uint8_t(im->pixels()[0]), 200);
        auto none = decoded<MinFormat>(file.as_slice().first(0), streamed);
        ASSERT_FALSE(none);
        EXPECT_EQ(none.error().code(), codec::errc::unexpected_end);
    }
}

TEST(CodecFamilies_Tests, EverySymbolThroughTheFamily) {
    {
        auto code = codec::qr::encode("hello, family");
        ASSERT_TRUE(code);
        codec::image im = code->to_image();
        auto read = codec::qr::read(im);
        ASSERT_TRUE(read);
        auto s = symbol_operations<codec::qr>(*read, im);
        EXPECT_EQ(s.text, "hello, family");
        EXPECT_EQ(s.bytes, 13u);
        EXPECT_TRUE(s.svg);
        EXPECT_EQ(s.found, 1u);
    }
    {
        auto code = codec::barcode::code128("FAMILY-790");
        ASSERT_TRUE(code);
        codec::image im = code->to_image();
        auto read = codec::barcode::read(im);
        ASSERT_TRUE(read);
        auto s = symbol_operations<codec::barcode>(*read, im);
        EXPECT_EQ(s.text, "FAMILY-790");
        EXPECT_EQ(s.bytes, 10u);
        EXPECT_TRUE(s.svg);
        EXPECT_EQ(s.found, 1u);
    }
    {
        codec::image im(2, 2, pixel_format::gray8);
        im.pixels()[0] = byte(10);
        auto read = MinSymbol::read(im);
        ASSERT_TRUE(read);
        auto s = symbol_operations<MinSymbol>(*read, im);
        EXPECT_EQ(s.text, "min");
        EXPECT_EQ(s.bytes, 3u);
        EXPECT_TRUE(s.svg);
        EXPECT_EQ(s.found, 1u);
        im.pixels()[0] = byte(250);
        EXPECT_FALSE(MinSymbol::read(im));
    }
}
