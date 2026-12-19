//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// codec's frames over bytes in memory as the pair of RULES §4 "Bytes and
// elements in" (DESIGN 887, 1011): decode_frames, png::frames, gif::frames and
// webp::frames take a member of family::bytes, whose as_slice() they keep
// with its owner, and a span<const byte> for bytes from anywhere else, which
// they copy once into a buffer the frames' state owns. What each form keeps
// is shown by reading the frames to their end after a collection with the
// source gone (a span's bytes overwritten first); the expected frames are
// the canvases the encoders were given, which GIF without dithering (four
// colours), APNG and lossless WebP keep exactly. Text without an owner
// matches neither form, at compile time.
#include <tests/codec/common.h>
#include <tests/common/memory_meter.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

using namespace sgcl;
using codec::pixel_format;

namespace {
    // A class of the test's own declaring family::bytes, with an as_slice()
    // of its own: its bytes are a managed buffer it holds
    class own_bytes {
    public:
        using families = sgcl::families<sgcl::family::bytes>;

        explicit own_bytes(const sgcl::vector<byte>& b) : _bytes(b) {
        }

        span<const byte> as_span() const noexcept {
            return _bytes.as_span();
        }

        slice<const byte> as_slice() const noexcept {
            return _bytes.as_slice();
        }

    private:
        sgcl::vector<byte> _bytes;
    };

    // The minimal member (MIXINS §9): the line and the contract alone,
    // as_span() over plain storage inside the object, no as_slice(); a
    // slice made of it copies the bytes, explicitly
    class span_only {
    public:
        using families = sgcl::families<sgcl::family::bytes>;

        span<const byte> as_span() const noexcept {
            return span<const byte>(_bytes.data(), _size);
        }

        void fill(span<const byte> b) noexcept {
            _size = std::min(b.size(), _bytes.size());
            std::copy_n(b.begin(), _size, _bytes.begin());
        }

        void clear() noexcept {
            _bytes.fill(byte{0});
        }

    private:
        std::array<byte, 1024> _bytes{};
        size_t _size = 0;
    };

    // A member whose as_span() may throw: the member form is not noexcept
    // over it
    class throwing_span {
    public:
        using families = sgcl::families<sgcl::family::bytes>;

        span<const byte> as_span() const {
            return {};
        }
    };

    // The same methods without the line: not a member
    class undeclared_bytes {
    public:
        span<const byte> as_span() const noexcept {
            return {};
        }

        slice<const byte> as_slice() const noexcept {
            return {};
        }
    };

    template<class T>
    concept DecodeFramesTakes = requires(const T& t) { codec::decode_frames(t); };
    template<class T>
    concept GifFramesTakes = requires(const T& t) { codec::gif::frames(t); };
    template<class T>
    concept PngFramesTakes = requires(const T& t) { codec::png::frames(t); };
    template<class T>
    concept WebpFramesTakes = requires(const T& t) { codec::webp::frames(t); };
    template<class T>
    concept AllFourTake = DecodeFramesTakes<T> && GifFramesTakes<T> && PngFramesTakes<T> && WebpFramesTakes<T>;
    template<class T>
    concept NoneTakes = !DecodeFramesTakes<T> && !GifFramesTakes<T> && !PngFramesTakes<T> && !WebpFramesTakes<T>;

    // The members of the family, each kept as its as_slice() gives it
    static_assert(AllFourTake<sgcl::vector<byte>>);
    static_assert(AllFourTake<string>);
    static_assert(AllFourTake<string_slice>);
    static_assert(AllFourTake<slice<const byte>>);
    static_assert(AllFourTake<own_bytes>);
    static_assert(AllFourTake<sgcl::array<byte, 4>>);   // no as_slice(): copied once
    static_assert(AllFourTake<span_only>);               // the same
    static_assert(AllFourTake<throwing_span>);
    // The copy of a member without as_slice() is spelled: a slice is made of
    // it explicitly, never by an implicit conversion
    static_assert(std::is_constructible_v<slice<const byte>, const span_only&>);
    static_assert(!std::is_convertible_v<const span_only&, slice<const byte>>);
    static_assert(!std::is_convertible_v<const sgcl::array<byte, 4>&, slice<const byte>>);
    // Bytes from anywhere else, through the span
    static_assert(AllFourTake<std::vector<byte>>);
    static_assert(AllFourTake<std::array<byte, 4>>);
    static_assert(AllFourTake<std::span<const byte>>);
    static_assert(AllFourTake<byte[4]>);
    // Text without an owner is not a file's bytes: neither form
    static_assert(NoneTakes<std::string_view>);
    static_assert(NoneTakes<const char*>);
    static_assert(NoneTakes<std::string>);
    static_assert(NoneTakes<char[4]>);
    static_assert(NoneTakes<std::vector<char>>);
    static_assert(NoneTakes<undeclared_bytes>);
    static_assert(NoneTakes<int>);
    // An expected of a member passed whole (DESIGN 1079): the expected form
    // takes its value to the member form, kept with its owner as `*e` is,
    // one holding text (a string, a piece) included, which before 1079
    // converted to nothing either form took and did not compile
    // (tests/api/expected_forms.cpp has every pair; expected_kept.cpp what
    // the frames keep). An expected of bytes outside the family still
    // converts to the span and is copied
    static_assert(AllFourTake<expected<sgcl::vector<byte>, codec::error>>);
    static_assert(AllFourTake<expected<string, codec::error>>);
    static_assert(AllFourTake<expected<string_slice, codec::error>>);
    static_assert(AllFourTake<expected<std::vector<byte>, codec::error>>);
    static_assert(NoneTakes<expected<std::string, codec::error>>);
    static_assert(AllFourTake<string> && AllFourTake<string_slice>);   // `*` on them

    // The member form is noexcept where the member's slice is made without
    // throwing, as the slice form was; the span form is noexcept
    static_assert(noexcept(codec::decode_frames(std::declval<const sgcl::vector<byte>&>())));
    static_assert(noexcept(codec::gif::frames(std::declval<const own_bytes&>())));
    static_assert(noexcept(codec::png::frames(std::declval<const sgcl::array<byte, 4>&>())));
    static_assert(noexcept(codec::webp::frames(std::declval<span<const byte>>())));
    static_assert(noexcept(codec::decode_frames(std::declval<span<const byte>>())));
    static_assert(noexcept(codec::gif::frames(std::declval<const span_only&>())));
    // ... and not noexcept where the member's as_span() may throw
    static_assert(!noexcept(codec::decode_frames(std::declval<const throwing_span&>())));
    static_assert(!noexcept(codec::gif::frames(std::declval<const throwing_span&>())));
    static_assert(!noexcept(codec::png::frames(std::declval<const throwing_span&>())));
    static_assert(!noexcept(codec::webp::frames(std::declval<const throwing_span&>())));

    enum class kind { gif, png, webp };
    constexpr kind kinds[] = {kind::gif, kind::png, kind::webp};

    const char* name_of(kind k) {
        return k == kind::gif ? "gif" : k == kind::png ? "png" : "webp";
    }

    // Three canvases of 6x4, opaque, four colours, each shifted
    sgcl::vector<codec::frame> canvases() {
        static constexpr uint8_t colors[4][3] = {{200, 30, 30}, {30, 200, 30}, {30, 30, 200}, {240, 240, 240}};
        sgcl::vector<codec::frame> out;
        for (uint32_t k = 0; k < 3; ++k) {
            codec::image im(6, 4, pixel_format::rgba8);
            for (uint32_t y = 0; y < 4; ++y) {
                auto row = im.row(y);
                for (uint32_t x = 0; x < 6; ++x) {
                    const auto& c = colors[(x + y + k) % 4];
                    row[x * 4 + 0] = byte(c[0]);
                    row[x * 4 + 1] = byte(c[1]);
                    row[x * 4 + 2] = byte(c[2]);
                    row[x * 4 + 3] = byte(255);
                }
            }
            out.push_back({im, duration(std::chrono::milliseconds(100))});
        }
        return out;
    }

    sgcl::vector<byte> file_of(kind k) {
        const auto c = canvases();
        switch (k) {
            case kind::gif: return codec::gif::encode(c, {.dither = false}).value();
            case kind::png: return codec::png::encode(c).value();
            default: return codec::webp::encode(c, {.lossless = true}).value();
        }
    }

    // One of the four functions: decode_frames (sniffed) or the format's own
    template<class X>
    expected<codec::frames, codec::error> call(bool sniffed, kind k, const X& x) {
        if (sniffed) {
            return codec::decode_frames(x);
        }
        switch (k) {
            case kind::gif: return codec::gif::frames(x);
            case kind::png: return codec::png::frames(x);
            default: return codec::webp::frames(x);
        }
    }

    // The frames read to their end, in a frame of its own: true when they
    // are the canvases, pixel for pixel
    SGCL_NOINLINE bool reads_the_canvases(const expected<codec::frames, codec::error>& f) {
        if (!f) {
            return false;
        }
        const auto want = canvases();
        codec::frames clip = *f;
        size_t i = 0;
        for (;;) {
            auto next = clip.next();
            if (!next) {
                return false;
            }
            if (!*next) {
                break;
            }
            if (i >= want.size()) {
                return false;
            }
            const codec::image& got = (*next)->picture;
            const auto a = got.pixels();
            const auto b = want[i].picture.pixels();
            if (got.width() != 6 || got.height() != 4 || got.format() != pixel_format::rgba8 ||
                !std::equal(a.begin(), a.end(), b.begin(), b.end())) {
                return false;
            }
            ++i;
        }
        return i == want.size();
    }

    // The sources, each made, given and let go of in a frame of its own;
    // a span's bytes are overwritten before they go
    SGCL_NOINLINE expected<codec::frames, codec::error> from_vector(bool sniffed, kind k) {
        const sgcl::vector<byte> v = file_of(k);
        return call(sniffed, k, v);
    }

    SGCL_NOINLINE expected<codec::frames, codec::error> from_slice(bool sniffed, kind k) {
        const slice<const byte> s = file_of(k).as_slice();
        return call(sniffed, k, s);
    }

    SGCL_NOINLINE expected<codec::frames, codec::error> from_string(bool sniffed, kind k) {
        const auto v = file_of(k);
        const string s(reinterpret_cast<const char*>(v.data()), v.size());
        return call(sniffed, k, s);
    }

    // A piece of a longer string: the frames keep the whole string
    SGCL_NOINLINE expected<codec::frames, codec::error> from_piece(bool sniffed, kind k) {
        const auto v = file_of(k);
        const std::string whole = "head" + std::string(reinterpret_cast<const char*>(v.data()), v.size()) + "tail";
        const string text(whole);
        const string_slice piece = text.as_slice(4, v.size());
        return call(sniffed, k, piece);
    }

    SGCL_NOINLINE expected<codec::frames, codec::error> from_own(bool sniffed, kind k) {
        const own_bytes b(file_of(k));
        return call(sniffed, k, b);
    }

    SGCL_NOINLINE expected<codec::frames, codec::error> from_std_vector(bool sniffed, kind k) {
        const auto v = file_of(k);
        std::vector<byte> plain(v.begin(), v.end());
        auto r = call(sniffed, k, plain);
        std::fill(plain.begin(), plain.end(), byte{0});
        return r;
    }

    SGCL_NOINLINE expected<codec::frames, codec::error> from_stack(bool sniffed, kind k) {
        const auto v = file_of(k);
        byte buffer[1024];
        EXPECT_LE(v.size(), sizeof buffer);
        std::copy(v.begin(), v.end(), buffer);
        auto r = call(sniffed, k, span<const byte>(buffer, v.size()));
        std::fill(std::begin(buffer), std::end(buffer), byte{0});
        collector::clear_stack();
        return r;
    }

    SGCL_NOINLINE expected<codec::frames, codec::error> from_std_span(bool sniffed, kind k) {
        const auto v = file_of(k);
        std::vector<byte> plain(v.begin(), v.end());
        auto r = call(sniffed, k, std::span<const byte>(plain));
        std::fill(plain.begin(), plain.end(), byte{0});
        return r;
    }

    // The members without as_slice(): form (1) copies their bytes once into
    // a buffer of the frames' own (the slice's explicit constructor); the
    // source is overwritten before it goes. The array holds the file and
    // zeros after it, which the frames are given too
    SGCL_NOINLINE expected<codec::frames, codec::error> from_span_only(bool sniffed, kind k) {
        const auto v = file_of(k);
        EXPECT_LE(v.size(), 1024u);
        span_only b;
        b.fill(v.as_span());
        auto r = call(sniffed, k, b);
        b.clear();
        collector::clear_stack();
        return r;
    }

    SGCL_NOINLINE expected<codec::frames, codec::error> from_array(bool sniffed, kind k) {
        const auto v = file_of(k);
        EXPECT_LE(v.size(), 1024u);
        sgcl::array<byte, 1024> a{};
        std::copy(v.begin(), v.end(), a.begin());
        auto r = call(sniffed, k, a);
        std::fill(a.begin(), a.end(), byte{0});
        collector::clear_stack();
        return r;
    }

    struct source {
        const char* name;
        expected<codec::frames, codec::error> (*make)(bool, kind);
    };

    constexpr source sources[] = {{"vector<byte>", from_vector},
                                  {"slice<const byte>", from_slice},
                                  {"string", from_string},
                                  {"string_slice", from_piece},
                                  {"own_bytes", from_own},
                                  {"span_only (no as_slice: copied)", from_span_only},
                                  {"array<byte, 1024> (no as_slice: copied)", from_array},
                                  {"std::vector<byte>", from_std_vector},
                                  {"a stack array", from_stack},
                                  {"std::span", from_std_span}};

    // What a call answers: its error's code at the call, or at the first
    // next(), or the frames
    std::string answer(const expected<codec::frames, codec::error>& f) {
        if (!f) {
            return "call: " + std::to_string(int(f.error().code()));
        }
        codec::frames clip = *f;
        auto next = clip.next();
        if (!next) {
            return "next: " + std::to_string(int(next.error().code()));
        }
        return *next ? "a frame" : "no frame";
    }
}

// Each of the four functions, each form, each kind of source: the frames
// read to their end after a collection with the source gone; what they
// read from is what they hold (the member's owner; the copy form (1) makes
// of a member without as_slice(), the minimal class and an array; or the
// span's copy)
TEST(CodecFramesForms_Tests, EachFormKeepsWhatItReads) {
    for (kind k : kinds) {
        for (bool sniffed : {false, true}) {
            for (const source& s : sources) {
                auto f = s.make(sniffed, k);
                collector::clear_stack();
                collector::force_collect(true);
                EXPECT_TRUE(reads_the_canvases(f)) << (sniffed ? "decode_frames" : name_of(k)) << " of a " << name_of(k) << " from "
                                                   << s.name;
            }
        }
    }
}

// The member form keeps the member's own buffer, no copy: the vector's
// buffer stays alive while the frames do, after the vector is gone, and is
// collected once the frames are let go of
TEST(CodecFramesForms_Tests, TheMemberFormHoldsTheMembersOwner) {
    for (kind k : kinds) {
        for (bool sniffed : {false, true}) {
            sgcl::weak_ptr<const void> buffer;
            optional<expected<codec::frames, codec::error>> held;
            off_frame([&] {
                const sgcl::vector<byte> v = file_of(k);
                buffer = v.as_slice().owner();
                held = call(sniffed, k, v);
            });
            collector::clear_stack();
            collector::force_collect(true);
            EXPECT_FALSE(buffer.expired()) << name_of(k) << (sniffed ? " through decode_frames" : "");
            off_frame([&] { EXPECT_TRUE(reads_the_canvases(*held)); });
            held.reset();
            collector::clear_stack();
            collector::force_collect(true);
            EXPECT_TRUE(buffer.expired()) << name_of(k) << (sniffed ? " through decode_frames" : "");
        }
    }
}

// Empty bytes and one byte: each form answers as the other, the empty
// input of a member without an owner included, at the call. decode_frames
// finds no signature (errc::unsupported, as for any other format); a
// format's own entry, as its page's return value says: no byte, or the 'G'
// that starts GIF's signature, ends before the header (errc::unexpected_end;
// WebP's 12 bytes of RIFF header too), and a first byte that is not PNG's
// 0x89 is not a PNG (errc::corrupt)
TEST(CodecFramesForms_Tests, NoBytesAndOneByte) {
    for (size_t n : {size_t(0), size_t(1)}) {
        for (kind k : kinds) {
            for (bool sniffed : {false, true}) {
                const sgcl::vector<byte> member(n, byte{'G'});
                const std::vector<byte> plain(n, byte{'G'});
                const byte stack[1] = {byte{'G'}};
                const std::string a = answer(call(sniffed, k, member));
                const std::string b = answer(call(sniffed, k, plain));
                const std::string c = answer(call(sniffed, k, span<const byte>(stack, n)));
                const std::string d = answer(call(sniffed, k, slice<const byte>(member)));
                const std::string what = std::string(sniffed ? "decode_frames" : name_of(k)) + " of " + std::to_string(n);
                EXPECT_EQ(a, b) << what;
                EXPECT_EQ(a, c) << what;
                EXPECT_EQ(a, d) << what;
                const codec::errc want = sniffed ? codec::errc::unsupported
                                         : n == 1 && k == kind::png ? codec::errc::corrupt
                                                                    : codec::errc::unexpected_end;
                EXPECT_EQ(a, "call: " + std::to_string(int(want))) << what;
            }
        }
    }
}

namespace {
    // A GIF of one 1x1 image whose data runs about n bytes in sub-blocks of
    // 255 (never decoded by the call): what the frames read at the call is
    // the header, the table and the image's descriptor
    std::vector<byte> gif_of_size(size_t n) {
        std::vector<byte> out;
        auto put = [&](std::initializer_list<int> bytes) {
            for (int b : bytes) {
                out.push_back(byte(b));
            }
        };
        put({'G', 'I', 'F', '8', '9', 'a', 1, 0, 1, 0, 0x80, 0, 0});   // 1x1, a global table of 2
        put({0, 0, 0, 255, 255, 255});
        put({0x2C, 0, 0, 0, 0, 1, 0, 1, 0, 0});   // the image's descriptor
        put({2});                                // the LZW code size
        for (size_t left = n; left > 0;) {
            const size_t k = std::min<size_t>(left, 255);
            out.push_back(byte(k));
            out.insert(out.end(), k, byte{0x55});
            left -= k;
        }
        put({0, 0x3B});
        return out;
    }
}

// One copy of the input, no more: the span form's managed bytes per unit of
// n are one (the copy into a buffer of the frames' own; n counts the image's
// data, the file is n + n / 255 sub-block lengths + 32 bytes; a block past
// 64 KiB is rounded up to 64 KiB at most, under 1/12 of a byte a unit between
// n = 256 KiB and 4n), the bound 1.125; the member form's none (the vector's
// buffer kept, nothing copied). Printed by this code: the span forms 330 216 B
// in 2 allocations at n and 1 116 648 B at 4n, 1.0 B a unit; the member form
// 2 536 B in 1 allocation (the frames' state) at both. Managed memory,
// counted in Debug only (this program has an operator new of its own: the
// meter's plain count is not linked in)
TEST(CodecFramesForms_Tests, TheSpanFormCopiesTheInputOnce) {
    if (!memory_meter::managed_counted) {
        GTEST_SKIP() << "managed memory is counted in Debug only";
    }
    auto gen = [](size_t n) { return gif_of_size(n); };
    auto span_gif = [](const std::vector<byte>& file) {
        auto f = codec::gif::frames(span<const byte>(file));
        EXPECT_TRUE(f);
        return f;
    };
    auto span_sniffed = [](const std::vector<byte>& file) {
        auto f = codec::decode_frames(span<const byte>(file));
        EXPECT_TRUE(f);
        return f;
    };
    auto member_gen = [](size_t n) {
        const auto plain = gif_of_size(n);
        return sgcl::vector<byte>(from_range, span<const byte>(plain));
    };
    auto member_gif = [](const sgcl::vector<byte>& file) {
        auto f = codec::gif::frames(file);
        EXPECT_TRUE(f);
        return f;
    };
    const memory_linearity::Options one_copy{.n = 256 << 10, .peak_per_unit = 1.125, .allocated_per_unit = 1.125,
                                             .which = memory_linearity::memory::managed, .repeats = 2};
    const memory_linearity::Options no_copy{.n = 256 << 10, .peak_per_unit = 0.01, .allocated_per_unit = 0.01,
                                            .which = memory_linearity::memory::managed, .repeats = 2};
    const memory_linearity::Result results[] = {memory_linearity::measure(gen, span_gif, one_copy),
                                                memory_linearity::measure(gen, span_sniffed, one_copy),
                                                memory_linearity::measure(member_gen, member_gif, no_copy)};
    const char* names[] = {"gif::frames(span)", "decode_frames(span)", "gif::frames(vector<byte>)"};
    for (size_t k = 0; k < 3; ++k) {
        std::printf("%s: %s", names[k], results[k].describe().c_str());
        EXPECT_TRUE(results[k].ok) << names[k] << ": " << results[k].describe();
    }
}
