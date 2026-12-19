//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Radiance HDR and PFM on any bytes: the first byte picks the decoder
// (hdr, pnm for PFM, or codec::decode by the signature) and the format asked
// for (the file's own or one of the 13); the file read from memory and
// through a stream fed in pieces of the size the last byte picks, the two
// alike (the same pixels, or an error of the same code). Seeds: files of both
// formats made by the module and by ffmpeg (seeds/hdr_decode/).
#include <sgcl/codec/codec.h>
#include <tests/fuzz/memory.h>

#include <cstdlib>
#include <cstring>

namespace {
    using namespace sgcl;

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

    bool same(const codec::image& a, const codec::image& b) {
        return a.width() == b.width() && a.height() == b.height() && a.format() == b.format() &&
               std::memcmp(a.pixels().data(), b.pixels().data(), a.pixels().size()) == 0;
    }

    void alike(const expected<codec::image, codec::error>& a, const expected<codec::image, codec::error>& b) {
        sgcl_fuzz::output((a ? a->pixels().size() : 0) + (b ? b->pixels().size() : 0));   // what the library produced (tests/fuzz/memory.h)
        if (bool(a) != bool(b) || (a && !same(*a, *b)) || (!a && a.error().code() != b.error().code())) {
            std::abort();
        }
    }

    // BMP, PNM and PFM: memory refuses data shorter than the pixels take at
    // once (unexpected_end), a stream, which reads ahead a sixteenth of them
    // only, where it gets there: it may meet another defect first, and
    // fails all the same (DESIGN 560). Any other pair is alike
    void alike_cut(const expected<codec::image, codec::error>& a, const expected<codec::image, codec::error>& b) {
        if (!a && a.error().code() == codec::errc::unexpected_end) {
            if (b) {
                std::abort();   // a stream took what memory knows is cut short
            }
        } else {
            alike(a, b);
        }
    }

    bool pixels_cut(span<const std::byte> in) {
        const auto f = codec::sniff(in);
        return f && (*f == codec::format::bmp || *f == codec::format::pnm);
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1) {
        return 0;
    }
    const unsigned which = data[0] % 3, want = data[0] / 3 % 15;
    ++data;
    --size;
    codec::decode_options o;
    o.limits.max_pixels = 1u << 20;
    o.limits.max_metadata = 1u << 16;
    if (want < 13) {
        o.want = codec::pixel_format(want);
    }
    // the libFuzzer buffer itself: an overread is ASan's to see
    span<const std::byte> in(reinterpret_cast<const std::byte*>(data), size);
    tracked_ptr<pieces> p = make_tracked<pieces>(data, size, size ? 1 + data[size - 1] % 61u : 1);
    const io::reader stream(p);
    switch (which) {
        case 0:
            alike(codec::hdr::decode(in, o), codec::hdr::decode(stream, o));
            break;
        case 1:
            alike_cut(codec::pnm::decode(in, o), codec::pnm::decode(stream, o));
            break;
        default: {
            // WebP (codec::decode by the signature): memory refuses data
            // shorter than its RIFF size at once, a stream where it gets
            // there, maybe at another defect first (the rule of
            // formats_decode_fuzz and webp_decode_fuzz)
            const auto f = codec::sniff(in);
            // the system's decoders (ImageIO: HEIF, AVIF, JPEG XL) have
            // harnesses of their own, whose rows take what the system
            // allocates (memory_bounds.txt): here its working buffers
            // weighed against this row (19 bytes, a JPEG XL codestream
            // signature: 68 MB in all, 2026-10-14)
            if (f && (*f == codec::format::heif || *f == codec::format::avif || *f == codec::format::jxl)) {
                return 0;
            }
            if (pixels_cut(in) || (f && *f == codec::format::webp)) {
                alike_cut(codec::decode(in, o), codec::decode(stream, o));
            } else {
                alike(codec::decode(in, o), codec::decode(stream, o));
            }
            break;
        }
    }
    return 0;
}
