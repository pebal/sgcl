//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// libpng's reading of a PNG as tools/codec_oracle.c reads it for the unit
// tests (expanded to RGBA, 16 bits kept, interlace undone), from memory,
// for the codec harnesses that hold the module to it: png_decode_fuzz (a
// file both decode, the same pixels) and png_encode_fuzz (what the module
// writes, libpng reads to the same pixels). The harness links libpng
// (tests/fuzz/libs.sh: <png.h>).
#pragma once

#include <tests/fuzz/memory.h>

#include <png.h>

#include <csetjmp>
#include <cstdint>
#include <cstring>
#include <vector>

namespace sgcl_fuzz {
    struct png_memory {
        const uint8_t* data;
        size_t size;
        size_t at = 0;
    };

    // libpng's reading of the file as tools/codec_oracle.c reads it: RGBA,
    // 8 or 16 bits a channel (big-endian); false when libpng refuses it or
    // it is past 4 million pixels (where the library's limit refuses it)
    inline bool libpng_decode(const uint8_t* data, size_t size, std::vector<uint8_t>& out, uint32_t& w, uint32_t& h, int& depth) {
        sgcl_fuzz::unmetered off;   // libpng's memory is not the library's (tests/fuzz/memory.h)
        png_structp p = png_create_read_struct(PNG_LIBPNG_VER_STRING, nullptr, [](png_structp q, png_const_charp) { png_longjmp(q, 1); }, [](png_structp, png_const_charp) {});
        png_infop info = png_create_info_struct(p);
        png_memory in{data, size};
        std::vector<png_bytep> rows;
        if (setjmp(png_jmpbuf(p))) {
            png_destroy_read_struct(&p, &info, nullptr);
            return false;
        }
        png_set_read_fn(p, &in, [](png_structp q, png_bytep b, size_t n) {
            auto* m = static_cast<png_memory*>(png_get_io_ptr(q));
            if (n > m->size - m->at) {
                png_error(q, "end of data");
            }
            std::memcpy(b, m->data + m->at, n);
            m->at += n;
        });
        png_set_user_limits(p, 1u << 16, 1u << 16);
        png_read_info(p, info);
        w = png_get_image_width(p, info);
        h = png_get_image_height(p, info);
        if (uint64_t(w) * h > (1u << 22)) {
            png_destroy_read_struct(&p, &info, nullptr);
            return false;
        }
        const int bits = png_get_bit_depth(p, info);
        const int color = png_get_color_type(p, info);
        png_set_expand(p);
        if (color == PNG_COLOR_TYPE_GRAY || color == PNG_COLOR_TYPE_GRAY_ALPHA) {
            png_set_gray_to_rgb(p);
        }
        depth = bits == 16 ? 16 : 8;
        png_set_add_alpha(p, depth == 16 ? 0xFFFF : 0xFF, PNG_FILLER_AFTER);
        png_set_interlace_handling(p);
        png_read_update_info(p, info);
        const size_t row = png_get_rowbytes(p, info);
        if (row != size_t(w) * 4 * (depth / 8)) {
            png_destroy_read_struct(&p, &info, nullptr);
            return false;
        }
        out.assign(row * h, 0);
        rows.resize(h);
        for (uint32_t y = 0; y < h; ++y) {
            rows[y] = out.data() + row * y;
        }
        png_read_image(p, rows.data());
        png_read_end(p, nullptr);
        png_destroy_read_struct(&p, &info, nullptr);
        return true;
    }
}
