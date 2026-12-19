//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// OpenEXR on any bytes: the first byte picks the format asked for (the
// file's own or one of the 13) and whether codec::decode tells it by its
// magic; the file read from memory and through a stream fed in pieces of the
// size the last byte picks, the two alike (the same pixels, or an error of
// the same code). Seeds: files of every compression, scanlines and tiles,
// mipmaps and two parts, made by the module and by OpenEXR's tools
// (seeds/exr_decode/).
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
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1) {
        return 0;
    }
    const unsigned want = data[0] % 15, sniffed = data[0] / 15 % 2;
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
    if (sniffed) {
        alike(codec::decode(in, o), codec::decode(stream, o));
    } else {
        alike(codec::exr::decode(in, o), codec::exr::decode(stream, o));
    }
    return 0;
}
