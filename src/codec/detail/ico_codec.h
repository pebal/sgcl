//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the decoder and the encoder of
// sgcl/codec/ico.h, which its source and the module's other sources
// instantiate
#include <sgcl/codec/error.h>
#include <sgcl/codec/ico.h>
#include <sgcl/codec/image.h>
#include <sgcl/codec/options.h>
#include <sgcl/codec/png.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <src/codec/detail/bmp_codec.h>
#include <src/codec/detail/output.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

namespace sgcl::inline v1::codec {
    namespace detail {
        // An entry of an icon's directory
        struct IcoEntry {
            uint32_t width;
            uint32_t height;
            uint32_t bits;
            uint32_t size;
            uint32_t offset;
        };

        inline error ico_fail(errc code, uint64_t at, const char* what) noexcept {
            return error(code, at, string(what));
        }

        // The directory of an ICO or CUR file (6 bytes, then 16 an entry):
        // false with the error; every entry inside the data
        SGCL_API bool ico_directory(span<const byte> data, std::vector<IcoEntry>& entries, error& err) noexcept;

        // One entry's image: PNG when it begins with PNG's signature, else a
        // BMP without its file header (its height doubled, an AND mask
        // after its pixels)
        SGCL_API expected<image, error> ico_entry(span<const byte> data, const IcoEntry& e, const decode_options& o) noexcept;

        // The pixels an entry's own header claims, read without decoding the
        // entry (the directory's sides stop at 256 and need not be the
        // image's): PNG's IHDR, or the BMP's DIB header with its height
        // halved for the AND mask. 0 for a header cut short, of a size BMP
        // does not have or of a side of zero, which the entry's decoder
        // then reports
        SGCL_API uint64_t ico_entry_pixels(span<const byte> data, const IcoEntry& e) noexcept;

        // The most bytes an ICO file holds: the directory's offsets and sizes
        // are 32 bits
        inline constexpr uint64_t IcoFileMax = 0xFFFFFFFFu;

        // The file into a sink: each image an entry, PNG inside for a side
        // of 256, a 32-bit BMP with its AND mask below. most: the largest
        // file, IcoFileMax but in the tests; past it invalid_argument
        // before anything is written (an offset would wrap)
        template<class Sink>
        bool ico_encode(span<const image> images, const IcoOptions& o, Sink& sink, uint64_t most = IcoFileMax) noexcept(NothrowSink<Sink>) {
            if (images.size() == 0 || images.size() > 65535) {
                sink.failure = error(errc::invalid_argument, 0, "ico: no image, or more than a directory holds");
                return false;
            }
            for (const image& im : images) {
                if (im.width() > 256 || im.height() > 256) {
                    sink.failure = error(errc::invalid_argument, 0, "ico: a side past 256 pixels, more than an entry holds");
                    return false;
                }
            }
            std::vector<std::vector<uint8_t>> parts;
            for (const image& im : images) {
                std::vector<uint8_t> part;
                if (im.width() == 256 || im.height() == 256) {
                    auto f = png::encode(im);
                    if (!f) {
                        sink.failure = f.error();
                        return false;
                    }
                    const auto* b = reinterpret_cast<const uint8_t*>(f->data());
                    part.assign(b, b + f->size());
                } else {
                    vector<byte> v;
                    VectorSink vs{v, nullopt};
                    if (!bmp_encode(im, vs, true)) {
                        sink.failure = vs.failure ? *vs.failure : error(errc::invalid_argument, 0, "ico: an entry BMP does not hold");
                        return false;
                    }
                    const auto* b = reinterpret_cast<const uint8_t*>(v.data());
                    part.assign(b, b + v.size());
                }
                parts.push_back(std::move(part));
            }
            // the whole file within 32-bit offsets, checked before the
            // directory is written
            uint64_t total = 6 + 16 * uint64_t(parts.size());
            for (const auto& part : parts) {
                total += part.size();
            }
            if (total > most) {
                sink.failure = error(errc::invalid_argument, 0, "ico: a file past 4 GB");
                return false;
            }
            std::vector<uint8_t> head(6 + 16 * parts.size(), 0);
            head[2] = o.cursor ? 2 : 1;
            head[4] = uint8_t(parts.size());
            head[5] = uint8_t(parts.size() >> 8);
            uint64_t offset = head.size();
            for (size_t i = 0; i < parts.size(); ++i) {
                uint8_t* e = head.data() + 6 + 16 * i;
                const image& im = images[i];
                e[0] = uint8_t(im.width() == 256 ? 0 : im.width());
                e[1] = uint8_t(im.height() == 256 ? 0 : im.height());
                if (o.cursor) {
                    e[4] = uint8_t(o.hotspot_x);
                    e[5] = uint8_t(o.hotspot_x >> 8);
                    e[6] = uint8_t(o.hotspot_y);
                    e[7] = uint8_t(o.hotspot_y >> 8);
                } else {
                    e[4] = 1;    // planes
                    e[6] = 32;   // bits
                }
                const uint32_t size = uint32_t(parts[i].size());
                for (int k = 0; k < 4; ++k) {
                    e[8 + k] = uint8_t(size >> (8 * k));
                    e[12 + k] = uint8_t(uint32_t(offset) >> (8 * k));
                }
                offset += size;
            }
            if (!sink.put(head.data(), head.size())) {
                return false;
            }
            for (const auto& part : parts) {
                if (!sink.put(part.data(), part.size())) {
                    return false;
                }
            }
            return true;
        }
    }
}
