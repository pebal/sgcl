//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// libjpeg-turbo's reading of a JPEG as tools/codec_oracle.c reads it for
// the unit tests (the integer IDCT, fancy upsampling) and without block
// smoothing (its "jpegns" form): the module does not smooth the blocks of a
// progression that stops early (detail/jpeg_decoder.h), and a whole one
// libjpeg does not smooth either; from memory, for the codec harnesses that
// hold the module to it bit for bit: jpeg_decode_fuzz (a file both decode
// cleanly) and jpeg_encode_fuzz (libjpeg reads what the module writes, to
// the samples the module reads), every sample. libjpeg-turbo runs its C
// code (JSIMD_FORCENONE, set below before its first use; finding quality-1
// Q10): its SIMD IDCT's 16-bit lanes part ways from its C code in a block
// whose output leaves [-512, 511], where the module wraps its sums as the C
// code's range limit wraps them. The harness links libjpeg
// (tests/fuzz/libs.sh: <jpeglib.h>).
#pragma once

#include <tests/fuzz/memory.h>

#include <cstdio>   // before jpeglib.h, which uses FILE

#include <jpeglib.h>

#include <csetjmp>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace sgcl_fuzz {
    // libjpeg-turbo's C code, not its SIMD: read once, when it first sets
    // up (simd/*/jsimd.c), which is after the program's start
    inline const int libjpeg_c_code_only = ::setenv("JSIMD_FORCENONE", "1", 1);

    struct jpeg_failure {
        jpeg_error_mgr base;
        jmp_buf jump;
        bool warned = false;
    };

    // libjpeg-turbo's samples of a gray or three-component file (RGB),
    // decoded as the unit tests' oracle decodes; false when it refuses the
    // file, warns while decoding it, or it has another number of components
    // or is past 4 million pixels
    inline bool libjpeg_decode(const uint8_t* data, size_t size, std::vector<uint8_t>& out, uint32_t& w, uint32_t& h, int& channels) {
        (void)libjpeg_c_code_only;
        sgcl_fuzz::unmetered off;   // libjpeg's memory is not the library's (tests/fuzz/memory.h)
        jpeg_decompress_struct d;
        jpeg_failure e;
        d.err = jpeg_std_error(&e.base);
        e.base.error_exit = [](j_common_ptr c) {
            longjmp(reinterpret_cast<jpeg_failure*>(c->err)->jump, 1);
        };
        e.base.emit_message = [](j_common_ptr c, int level) {
            if (level < 0) {
                reinterpret_cast<jpeg_failure*>(c->err)->warned = true;
            }
        };
        if (setjmp(e.jump)) {
            jpeg_destroy_decompress(&d);
            return false;
        }
        jpeg_create_decompress(&d);
        jpeg_mem_src(&d, data, static_cast<unsigned long>(size));
        if (jpeg_read_header(&d, TRUE) != JPEG_HEADER_OK || (d.num_components != 1 && d.num_components != 3) ||
            uint64_t(d.image_width) * d.image_height > (1u << 22)) {
            jpeg_destroy_decompress(&d);
            return false;
        }
        d.dct_method = JDCT_ISLOW;
        d.do_fancy_upsampling = TRUE;
        d.do_block_smoothing = FALSE;
        d.out_color_space = d.num_components == 1 ? JCS_GRAYSCALE : JCS_RGB;
        jpeg_start_decompress(&d);
        const size_t row = size_t(d.output_width) * d.output_components;
        out.assign(row * d.output_height, 0);
        while (d.output_scanline < d.output_height) {
            unsigned char* line = out.data() + row * d.output_scanline;
            if (jpeg_read_scanlines(&d, &line, 1) != 1) {
                break;
            }
        }
        const bool whole = d.output_scanline == d.output_height;
        if (whole) {
            jpeg_finish_decompress(&d);
        }
        w = d.output_width;
        h = d.output_height;
        channels = d.output_components;
        jpeg_destroy_decompress(&d);
        return whole && !e.warned;
    }
}
