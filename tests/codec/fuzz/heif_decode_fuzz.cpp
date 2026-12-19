//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// HEIF and AVIF on any bytes (macOS): the module's wrapping of ImageIO, not
// ImageIO's decoder, is what is fuzzed:
//
//   - sniff on every prefix of the input agrees with itself (a longer head
//     never unsays a format);
//   - the file from memory and through a stream of pieces: taken or refused
//     alike, the same image;
//   - the limits: a canvas past 4 million pixels too_large, never decoded;
//     a limit of metadata below the profile too_large;
//   - every pixel format asked for: the image of the native one converted;
//   - one image in eight decoded, encoded again and decoded: taken (when the system
//     has an encoder), the same size.
//
// A difference aborts; a crash is the sanitizers'.
//
//   SGCL_FUZZ_LIBS="-framework ImageIO -framework CoreGraphics -framework CoreFoundation -framework Accelerate" \
//       tests/fuzz/run.sh tests/codec/fuzz/heif_decode_fuzz.cpp 300
//
// libFuzzer's 5 s an input (run.sh) is ample, no `// fuzz timeout:` line:
// the slowest input of 34 236 in memory mode, 273 s at 4 KB and 1 MB
// inputs, took under a second (stat::slowest_unit_time_sec 0; DESIGN
// 953). An input that runs past it is taken for a file the system's
// decoder does not end until measured otherwise (the 7 s timeout of the
// stage close's pass did not end at all). Such files are refused before ImageIO sees them
// (detail/heif_guard.h): an HEVC slice whose entry points lie past its data
// made VideoToolbox wait for ever (regress_entry_point_past_slice*, the
// fuzzer's own); one whose QP lies outside its range, or whose entry
// points are fewer than the tiles and rows its CTBs reach, made it spin
// for ever (regress_slice_qp_outside_range.heic, the fuzzer's own, and
// regress_entry_points_short_of_rows.heic, made from it).
//
// Seeds: seeds/heif_decode/ (PngSuite images made HEIC by sips, AVIF by
// ImageIO, the module's own HEIC, and the regressions); the dictionary
// tests/fuzz/dict/heif_decode.dict (the boxes of ISOBMFF and HEIF).
#include <sgcl/codec/codec.h>
#include <tests/fuzz/memory.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace {
    using namespace sgcl;

    constexpr uint64_t MaxPixels = uint64_t(1) << 22;

    void check(bool ok, const char* what) {
        if (!ok) {
            std::fprintf(stderr, "heif_decode_fuzz: %s\n", what);
            std::abort();
        }
    }

    struct pieces {
        using families = sgcl::families<io::family::reader>;

        const uint8_t* data;
        size_t size;
        size_t step;
        size_t at = 0;

        expected<size_t, io::error> read(span<std::byte> b) {
            size_t n = std::min({step, b.size(), size - at});
            std::memcpy(b.data(), data + at, n);
            at += n;
            return n;
        }
    };

    bool same_pixels(const codec::image& a, const codec::image& b) {
        auto p = a.pixels(), q = b.pixels();
        return a.width() == b.width() && a.height() == b.height() && a.format() == b.format() && p.size() == q.size() &&
               std::memcmp(p.data(), q.data(), p.size()) == 0;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    const span<const byte> bytes(reinterpret_cast<const byte*>(data), size);
    // sniff: a longer head never unsays what a shorter one said
    optional<codec::format> said;
    for (size_t n = 0; n <= std::min<size_t>(size, codec::detail::SniffBytes); ++n) {
        auto f = codec::sniff(span<const byte>(bytes.data(), n));
        if (said) {
            check(f && *f == *said, "sniff unsays a format on a longer head");
        }
        said = f;
    }
    if (!said || (*said != codec::format::heif && *said != codec::format::avif)) {
        return 0;
    }
    const codec::decode_options d{.limits = {.max_pixels = MaxPixels}};
    auto ours = codec::decode(bytes, d);
    // the stream: the same answer, the same image
    tracked_ptr<pieces> p = make_tracked<pieces>(data, size, size ? size_t(data[size - 1]) % 61 + 1 : 1);
    auto streamed = codec::decode(io::reader(p), d);
    check(bool(ours) == bool(streamed), "a stream answers otherwise than memory");
    if (ours) {
        sgcl_fuzz::output(ours->pixels().size() + streamed->pixels().size());   // what the library produced (tests/fuzz/memory.h)
        check(same_pixels(*ours, *streamed), "a stream's image is not memory's");
    } else {
        check(ours.error().code() == streamed.error().code(), "a stream's error is not memory's");
        const auto c = ours.error().code();
        check(c == codec::errc::corrupt || c == codec::errc::unexpected_end || c == codec::errc::unsupported || c == codec::errc::too_large,
              "an error of another kind");
        return 0;
    }
    check(uint64_t(ours->width()) * ours->height() <= MaxPixels, "an image past max_pixels");
    // every format asked for: the native image converted
    for (auto f : {codec::pixel_format::gray8, codec::pixel_format::rgba8, codec::pixel_format::rgb16, codec::pixel_format::cmyk8}) {
        codec::decode_options as = d;
        as.want = f;
        auto asked = codec::decode(bytes, as);
        check(bool(asked), "a format asked for refuses what the native one takes");
        sgcl_fuzz::output(2 * asked->pixels().size());   // and convert()'s image of the same size
        check(same_pixels(*asked, ours->convert(f)), "a format asked for is not the native image converted");
    }
    // a limit of metadata below the profile
    if (!ours->icc().empty()) {
        codec::decode_options tight = d;
        tight.limits.max_metadata = ours->icc().size() - 1;
        auto small = codec::decode(bytes, tight);
        check(!small && small.error().code() == codec::errc::too_large, "a profile past max_metadata taken");
    }
    // encoded again (when the system encodes), and read back
    if (data[size - 1] % 8 != 0) {   // one input in eight: the encoder is the slow half
        return 0;
    }
    auto again = codec::heif::encode(*ours);
    if (again) {
        auto back = codec::heif::decode(span<const byte>(again->data(), again->size()));
        check(bool(back), "the module's own file refused");
        check(back->width() == ours->width() && back->height() == ours->height(), "the module's own file of another size");
    } else {
        check(again.error().code() == codec::errc::unsupported, "an image the encoder refuses");
    }
    return 0;
}
