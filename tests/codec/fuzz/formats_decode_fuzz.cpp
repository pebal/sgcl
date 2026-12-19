//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// BMP, TIFF, ICO/CUR, QOI and Netpbm on any bytes: the first byte picks the
// format (its decoder takes the rest, whatever its signature) or none
// (codec::decode tells it by its signature); the file read from memory and
// through a stream fed in pieces of the size the last byte picks, the two
// alike (the same pixels, or an error of the same code; a WebP shorter
// than its RIFF size excepted, see below); every page of a
// TIFF and every entry of an icon read. Seeds: files of each format made by
// the module and by ffmpeg (seeds/formats_decode/).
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
    const unsigned which = data[0] % 6;
    ++data;
    --size;
    codec::decode_options o;
    o.limits.max_pixels = 1u << 20;
    o.limits.max_total_pixels = 1u << 24;   // decode_all: pages or entries that all point at one strip or PNG
    span<const std::byte> in(reinterpret_cast<const std::byte*>(data), size);
    tracked_ptr<pieces> p = make_tracked<pieces>(data, size, size ? 1 + data[size - 1] % 61u : 1);
    const io::reader stream(p);
    switch (which) {
        case 0:
            alike_cut(codec::bmp::decode(in, o), codec::bmp::decode(stream, o));
            break;
        case 1: {
            alike(codec::tiff::decode(in, o), codec::tiff::decode(stream, o));
            auto all = codec::tiff::decode_all(in, o);
            for (size_t i = 0; all && i < all->size(); ++i) {
                sgcl_fuzz::output((*all)[i].pixels().size());
            }
            break;
        }
        case 2: {
            alike(codec::ico::decode(in, o), codec::ico::decode(stream, o));
            auto all = codec::ico::decode_all(in, o);
            for (size_t i = 0; all && i < all->size(); ++i) {
                sgcl_fuzz::output((*all)[i].pixels().size());
            }
            break;
        }
        case 3:
            alike(codec::qoi::decode(in, o), codec::qoi::decode(stream, o));
            break;
        case 4:
            alike_cut(codec::pnm::decode(in, o), codec::pnm::decode(stream, o));
            break;
        default: {
            auto a = codec::decode(in, o);
            auto b = codec::decode(stream, o);
            // WebP: memory refuses data shorter than its RIFF size at once
            // (unexpected_end, as libwebp does), a stream, which cannot know
            // where its data ends, where it gets there: it may meet another
            // defect first, and fails all the same (webp/README.md; the
            // rule webp_decode_fuzz holds). Any other pair is alike
            const auto f = codec::sniff(in);
            const bool short_webp = f && *f == codec::format::webp && !a && a.error().code() == codec::errc::unexpected_end;
            if (short_webp) {
                if (b) {
                    std::abort();   // a stream took what memory knows is cut short
                }
            } else if (pixels_cut(in)) {
                alike_cut(a, b);
            } else {
                alike(a, b);
            }
            break;
        }
    }
    return 0;
}
