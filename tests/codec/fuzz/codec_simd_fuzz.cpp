//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The codec's vector kernels (simd.h: NEON, SSE2) against their plain twins
// on any bytes: the first picks the kernel, the rest are its input. The
// dispatching entry (the vector road with the plain one on what it leaves)
// and the plain road give the same bytes; every buffer is allocated to its
// exact length, so a vector load or store past an end is AddressSanitizer's.
//   0  IDCT islow: 64 coefficients and 64 quantizers, an 8x8 block out
//   1  YCbCr to RGB: three planes of a third of the rest each
//   2  PNG unfilter: the filter and the bytes per pixel from the next byte,
//      a raw row and the prior row of half the rest each
//   3  FDCT islow and quantization: 64 samples, a stride, 64 quantizers
//      (the encoder's: 1..255)
//   4  RGB to YCbCr: pixels of three bytes
//   5  subsampling across (4:2:2) and both ways (4:2:0): two rows of an
//      even length
//   6  the encoder's mask of nonzero coefficients: 64 coefficients
//   7  the encoder's block made ready for the coder: 64 coefficients
//   8  the decoder's upsampling (h2, v2 both ways, h2v2): a row and the
//      one near it, half the rest each
//   9  VP8L's predictors that read the pixel to the left: a mode, a row
//      above and a row of residuals
//  10  image's eight transforms (orient.h): the bytes of a pixel, the
//      transform and the sides from the next bytes, the pixels the rest
//  11  the VP8 encoder's residue DCT, quantizer and squared error: two
//      blocks of pixels, the quantizers and first from the next bytes
//  12  the PNG encoder's filters and score in one pass: the filter and bpp
//      from the next byte, a row and the row above of half the rest each
//  13  Radiance HDR's runs: RGBE words to floats, and floats (the rest's
//      bytes as floats) to planes and to words
//  14  PIZ's wavelet both ways: the sides and 14/16-bit from the next
//      bytes, a channel of one word a sample against the same at a stride
//      of two (the plain road)
//  15  EXR's predictor: split and join of the rest, against the plain loops
//  16  EXR's line split into channels: the channels, their order and the
//      sample width from the next byte
//  17  VP8L's encoder residuals: a mode, a row above and a row
//  18  the conversion table's hand kernels against the template: the pair
//      from the next byte, the pixels the rest
//  19  BMP's 24-bit B/R swap
//  20  DWA's forward DCT: 64 floats from the rest's bytes
#include <src/codec/detail/bmp_codec.h>
#include <src/codec/detail/exr_codec.h>
#include <src/codec/detail/exr_codecs.h>
#include <src/codec/detail/exr_dwa.h>
#include <src/codec/detail/hdr_codec.h>
#include <src/codec/detail/jpeg_color.h>
#include <src/codec/detail/jpeg_fdct.h>
#include <src/codec/detail/jpeg_idct.h>
#include <src/codec/detail/orient.h>
#include <src/codec/detail/png_filter.h>
#include <src/codec/detail/vp8_encoder.h>
#include <src/codec/detail/vp8l_simd.h>
#include <sgcl/codec/detail/pixels.h>
#include <sgcl/core/detail/bytes.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

namespace {
    using namespace sgcl::codec::detail;
    using bytes = std::unique_ptr<uint8_t[]>;

    bytes copy(const uint8_t* data, size_t n) {
        bytes b(new uint8_t[n]);
        if (n) {
            sgcl::detail::copy_bytes(b.get(), data, n);
        }
        return b;
    }

    void idct_case(const uint8_t* data, size_t size) {
        int16_t coef[64] = {};
        uint16_t quant[64] = {};
        sgcl::detail::copy_bytes(coef, data, std::min(size, sizeof coef));
        if (size > sizeof coef) {
            sgcl::detail::copy_bytes(quant, data + sizeof coef, std::min(size - sizeof coef, sizeof quant));
        }
        // a zero quantizer is not in any file (DQT refuses it), but the
        // kernels need not care: both roads multiply by it
        bytes a(new uint8_t[64]), b(new uint8_t[64]);
        idct_islow_plain(coef, quant, a.get(), 8);
        idct_islow(coef, quant, b.get(), 8);
        if (std::memcmp(a.get(), b.get(), 64) != 0) {
            std::abort();
        }
    }

    void ycc_case(const uint8_t* data, size_t size) {
        const size_t n = size / 3;
        bytes y = copy(data, n), cb = copy(data + n, n), cr = copy(data + 2 * n, n);
        bytes a(new uint8_t[3 * n]), b(new uint8_t[3 * n]);
        ycc_to_rgb_plain(y.get(), cb.get(), cr.get(), a.get(), n);
        ycc_to_rgb(y.get(), cb.get(), cr.get(), b.get(), n);
        if (n && std::memcmp(a.get(), b.get(), 3 * n) != 0) {
            std::abort();
        }
    }

    void unfilter_case(const uint8_t* data, size_t size) {
        if (size == 0) {
            return;
        }
        static constexpr unsigned depths[] = {1, 2, 3, 4, 6, 8};
        const uint8_t type = uint8_t(data[0] % 5);
        const unsigned bpp = depths[(data[0] / 5) % 6];
        ++data;
        --size;
        const size_t n = size / 2 / bpp * bpp;
        bytes raw = copy(data, n), prior = copy(data + n, n);
        bytes a(new uint8_t[n]), b(new uint8_t[n]);
        unfilter_plain(type, raw.get(), prior.get(), a.get(), n, bpp);
        unfilter(type, raw.get(), prior.get(), b.get(), n, bpp);
        if (n && std::memcmp(a.get(), b.get(), n) != 0) {
            std::abort();
        }
    }

    void fdct_case(const uint8_t* data, size_t size) {
        if (size == 0) {
            return;
        }
        const size_t stride = 8 + data[0] % 8;
        ++data;
        --size;
        bytes in(new uint8_t[7 * stride + 8]);
        std::memset(in.get(), 0, 7 * stride + 8);
        sgcl::detail::copy_bytes(in.get(), data, std::min(size, 7 * stride + 8));
        int32_t a[64], b[64];
        fdct_islow_plain(in.get(), stride, a);
        fdct_islow(in.get(), stride, b);
        if (std::memcmp(a, b, sizeof a) != 0) {
            std::abort();
        }
        uint16_t table[64];
        for (int i = 0; i < 64; ++i) {
            const size_t k = 7 * stride + 8 + size_t(i);
            table[i] = uint16_t(1 + (k < size ? data[k] : i) % 255);
        }
        int16_t qa[64], qb[64];
        quantize_plain(a, table, qa);
        quantize(a, QuantSteps(table), qb);
        if (std::memcmp(qa, qb, sizeof qa) != 0) {
            std::abort();
        }
    }

    void rgb_case(const uint8_t* data, size_t size) {
        const size_t n = size / 3;
        bytes rgb = copy(data, 3 * n);
        bytes y0(new uint8_t[n]), cb0(new uint8_t[n]), cr0(new uint8_t[n]);
        bytes y1(new uint8_t[n]), cb1(new uint8_t[n]), cr1(new uint8_t[n]);
        rgb_to_ycc_plain(rgb.get(), y0.get(), cb0.get(), cr0.get(), n);
        rgb_to_ycc(rgb.get(), y1.get(), cb1.get(), cr1.get(), n);
        if (n && (std::memcmp(y0.get(), y1.get(), n) != 0 || std::memcmp(cb0.get(), cb1.get(), n) != 0 || std::memcmp(cr0.get(), cr1.get(), n) != 0)) {
            std::abort();
        }
    }

    void downsample_case(const uint8_t* data, size_t size) {
        const size_t n = size / 4;
        bytes a = copy(data, 2 * n), b = copy(data + 2 * n, 2 * n);
        bytes p(new uint8_t[n]), v(new uint8_t[n]);
        downsample::h2v1_plain(a.get(), p.get(), n);
        downsample::h2v1(a.get(), v.get(), n);
        if (n && std::memcmp(p.get(), v.get(), n) != 0) {
            std::abort();
        }
        downsample::h2v2_plain(a.get(), b.get(), p.get(), n);
        downsample::h2v2(a.get(), b.get(), v.get(), n);
        if (n && std::memcmp(p.get(), v.get(), n) != 0) {
            std::abort();
        }
    }

    void mask_case(const uint8_t* data, size_t size) {
        int16_t z[64] = {};
        sgcl::detail::copy_bytes(z, data, std::min(size, sizeof z));
        if (nonzero_mask(z) != nonzero_mask_plain(z)) {
            std::abort();
        }
    }

    void coded_case(const uint8_t* data, size_t size) {
        int16_t block[64] = {};
        sgcl::detail::copy_bytes(block, data, std::min(size, sizeof block));
        CodedBlock a, b;
        coded_block_plain(block, a);
        coded_block(block, b);
        if (std::memcmp(a.z, b.z, sizeof a.z) != 0 || std::memcmp(a.bits, b.bits, sizeof a.bits) != 0 ||
            std::memcmp(a.size, b.size, sizeof a.size) != 0 || a.mask != b.mask) {
            std::abort();
        }
    }

    void upsample_case(const uint8_t* data, size_t size) {
        const size_t n = size / 2;
        if (n < 3) {
            return;
        }
        bytes row = copy(data, n), near = copy(data + n, n);
        bytes a(new uint8_t[2 * n]), b(new uint8_t[2 * n]);
        auto same = [&](size_t len) {
            if (std::memcmp(a.get(), b.get(), len) != 0) {
                std::abort();
            }
        };
        upsample::h2_plain(row.get(), a.get(), n);
        upsample::h2(row.get(), b.get(), n);
        same(2 * n);
        upsample::h2v2_plain(row.get(), near.get(), a.get(), n);
        upsample::h2v2(row.get(), near.get(), b.get(), n);
        same(2 * n);
        for (bool lower : {false, true}) {
            upsample::v2_plain(row.get(), near.get(), lower, a.get(), n);
            upsample::v2(row.get(), near.get(), lower, b.get(), n);
            same(n);
        }
    }

    // VP8L's predictors that read L: a mode, then a row above and a row of
    // residuals from the rest, the run by mode against the plain road
    void predict_left_case(const uint8_t* data, size_t size) {
        if (size < 1) {
            return;
        }
        static constexpr unsigned modes[] = {1, 5, 6, 7, 10, 11, 12, 13};
        const unsigned mode = modes[data[0] % 8];
        ++data;
        --size;
        const size_t n = size / 8;
        if (n < 1) {
            return;
        }
        std::vector<uint32_t> top(n + 2), a(n + 1), b(n + 1);
        for (size_t i = 0; i < n + 2; ++i) {
            uint32_t v = 0;
            sgcl::detail::copy_bytes(&v, data + 4 * (i % (2 * n)), 4);
            top[i] = v;
        }
        for (size_t i = 0; i < n + 1; ++i) {
            uint32_t v = 0;
            sgcl::detail::copy_bytes(&v, data + 4 * ((n + i) % (2 * n)), 4);
            a[i] = v;
        }
        b = a;
        sgcl::codec::detail::vp8l::predict_left_run_plain(mode, a.data() + 1, top.data() + 1, n);
        sgcl::codec::detail::vp8l::predict_left_run(mode, b.data() + 1, top.data() + 1, n);
        if (a != b) {
            std::abort();
        }
    }
}

namespace {
    // image's transforms: the vector road against the plain one
    void orient_case(const uint8_t* data, size_t size) {
        if (size < 4) {
            return;
        }
        static constexpr unsigned sizes[] = {1, 2, 3, 4, 6, 8};
        const unsigned b = sizes[data[0] % 6];
        const unsigned o = 1 + data[1] % 8;
        const size_t w = 1 + data[2] % 80, h = 1 + data[3] % 80;
        data += 4;
        size -= 4;
        const size_t n = w * h * b;
        bytes src(new uint8_t[n]), x(new uint8_t[n]), y(new uint8_t[n]);
        for (size_t i = 0; i < n; ++i) {
            src[i] = size ? data[i % size] : uint8_t(i);
        }
        orient::apply(src.get(), w, h, b, o, x.get());
        orient::apply_plain(src.get(), w, h, b, o, y.get());
        if (std::memcmp(x.get(), y.get(), n) != 0) {
            std::abort();
        }
    }

    // the VP8 encoder's kernels: the vector road against the plain one
    void vp8_case(const uint8_t* data, size_t size) {
        if (size < 35) {
            return;
        }
        static constexpr int16_t qs[] = {4, 7, 8, 30, 64, 157, 200, 314};
        const vp8::Quantizer4 k(qs[data[0] % 8], qs[(data[0] >> 3) % 8]);
        const int first = data[1] & 1;
        uint8_t src[16], pred[16];
        sgcl::detail::copy_bytes(src, data + 2, 16);
        sgcl::detail::copy_bytes(pred, data + 18, 16);
        int16_t a[16], c[16];
        vp8::residue_dct(src, 4, pred, 4, a);
        vp8::residue_dct_plain(src, 4, pred, 4, c);
        if (std::memcmp(a, c, sizeof a) != 0) {
            std::abort();
        }
        int16_t la[16], lc[16], da[16], dc[16];
        if (vp8::quantize(a, first, k, la, da) != vp8::quantize_plain(a, first, k, lc, dc) || std::memcmp(la, lc, sizeof la) != 0 ||
            std::memcmp(da, dc, sizeof da) != 0) {
            std::abort();
        }
        if (vp8::sse(src, 4, pred, 4, 4, 4) != vp8::sse_plain(src, 4, pred, 4, 4, 4)) {
            std::abort();
        }
        const size_t n = std::min<size_t>(size - 34, 256);
        if (n == 256) {
            if (vp8::sse(data + 34, 16, data + 34, 16, 16, 16) != 0) {
                std::abort();
            }
        }
    }
}

namespace {
    void same(bool equal) {
        if (!equal) {
            std::abort();
        }
    }

    void png_filter_case(const uint8_t* data, size_t size) {
        if (size < 1) {
            return;
        }
        static constexpr unsigned bpps[] = {1, 2, 3, 4, 6, 8};
        const uint8_t type = uint8_t(data[0] % 5);
        const unsigned bpp = bpps[(data[0] / 5) % 6];
        const size_t n = (size - 1) / 2;
        const uint8_t* x = data + 1;
        const uint8_t* prior = data + 1 + n;
        bytes a(new uint8_t[n + 1]), b(new uint8_t[n + 1]);
        same(filter_scored(type, x, prior, a.get(), n, bpp) == filter_scored_plain(type, x, prior, b.get(), n, bpp));
        same(std::memcmp(a.get(), b.get(), n) == 0);
        same(score(x, n) == score_plain(x, n));
    }

    void hdr_case(const uint8_t* data, size_t size) {
        const size_t n = size / 4;
        std::unique_ptr<float[]> a(new float[3 * n + 1]), b(new float[3 * n + 1]);
        rgbe_to_float_run(data, a.get(), n);
        for (size_t j = 0; j < n; ++j) {
            rgbe_to_float(data + 4 * j, b.get() + 3 * j);
        }
        same(n == 0 || std::memcmp(a.get(), b.get(), 3 * n * sizeof(float)) == 0);
        const size_t m = size / 12;   // pixels of three floats
        std::unique_ptr<float[]> f(new float[3 * m + 1]);
        if (m) {
            sgcl::detail::copy_bytes(f.get(), data, 12 * m);
        }
        bytes x(new uint8_t[4 * m + 1]), y(new uint8_t[4 * m + 1]);
        for (bool planar : {true, false}) {
            float_to_rgbe_run(f.get(), m, x.get(), planar);
            for (size_t j = 0; j < m; ++j) {
                uint8_t q[4];
                float_to_rgbe(f[3 * j], f[3 * j + 1], f[3 * j + 2], q);
                for (size_t c = 0; c < 4; ++c) {
                    y[planar ? c * m + j : 4 * j + c] = q[c];
                }
            }
            same(m == 0 || std::memcmp(x.get(), y.get(), 4 * m) == 0);
        }
    }

    void piz_case(const uint8_t* data, size_t size) {
        if (size < 3) {
            return;
        }
        const size_t nx = 1 + data[0] % 64, ny = 1 + data[1] % 64;
        const uint16_t mx = data[2] & 1 ? 0xffff : 0x3fff;
        data += 3;
        size -= 3;
        std::unique_ptr<uint16_t[]> one(new uint16_t[nx * ny]), two(new uint16_t[2 * nx * ny]);
        for (size_t i = 0; i < nx * ny; ++i) {
            const uint16_t v = size >= 2 ? uint16_t((data[(2 * i) % size] | data[(2 * i + 1) % size] << 8) & mx) : uint16_t(i & mx);
            one[i] = v;
            two[2 * i] = v;
            two[2 * i + 1] = 0;
        }
        openexr::wav2_encode(one.get(), nx, 1, ny, nx, mx);
        openexr::wav2_encode(two.get(), nx, 2, ny, 2 * nx, mx);
        for (size_t i = 0; i < nx * ny; ++i) {
            same(one[i] == two[2 * i]);
        }
        openexr::wav2_decode(one.get(), nx, 1, ny, nx, mx);
        openexr::wav2_decode(two.get(), nx, 2, ny, 2 * nx, mx);
        for (size_t i = 0; i < nx * ny; ++i) {
            same(one[i] == two[2 * i]);
        }
    }

    void exr_predictor_case(const uint8_t* data, size_t size) {
        bytes a(new uint8_t[size + 1]), b(new uint8_t[size + 1]), ja(new uint8_t[size + 1]), jb(new uint8_t[size + 1]);
        openexr::predict_and_split(data, size, a.get());
        openexr::predict_and_split_portable(data, size, b.get());
        same(size == 0 || std::memcmp(a.get(), b.get(), size) == 0);
        openexr::unpredict_and_join(a.get(), size, ja.get());
        openexr::unpredict_and_join_portable(b.get(), size, jb.get());
        same(size == 0 || (std::memcmp(ja.get(), jb.get(), size) == 0 && std::memcmp(ja.get(), data, size) == 0));
    }

    void split_line_case(const uint8_t* data, size_t size) {
        if (size < 1) {
            return;
        }
        const unsigned nch = data[0] & 1 ? 4 : 3;
        unsigned order[4] = {0, 1, 2, 3};
        if (data[0] & 2) {
            std::swap(order[0], order[nch - 1]);
        }
        const bool wide = data[0] & 4;
        data += 1;
        size -= 1;
        const uint32_t nx = uint32_t(size / (nch * (wide ? 4 : 2)));
        const size_t out = size_t(nx) * nch * (wide ? 4 : 2);
        // a line of samples at the address of its words, as the encoder's rows are
        std::unique_ptr<uint32_t[]> line(new uint32_t[out / 4 + 1]);
        if (out) {
            sgcl::detail::copy_bytes(line.get(), data, out);
        }
        const uint8_t* src = reinterpret_cast<const uint8_t*>(line.get());
        bytes a(new uint8_t[out + 1]), b(new uint8_t[out + 1]);
        if (wide) {
            openexr::split_line<uint32_t>(src, nx, nch, order, a.get());
            openexr::split_line_plain<uint32_t>(src, nx, nch, order, b.get());
        } else {
            openexr::split_line<uint16_t>(src, nx, nch, order, a.get());
            openexr::split_line_plain<uint16_t>(src, nx, nch, order, b.get());
        }
        same(out == 0 || std::memcmp(a.get(), b.get(), out) == 0);
    }

    void residuals_case(const uint8_t* data, size_t size) {
        if (size < 1) {
            return;
        }
        const unsigned mode = data[0] % 14;
        data += 1;
        size -= 1;
        const size_t n = size / 8 >= 1 ? size / 8 - 1 : 0;   // a row above of n + 2, a row of n + 1
        std::unique_ptr<uint32_t[]> top(new uint32_t[n + 2]), cur(new uint32_t[n + 1]), a(new uint32_t[n + 1]), b(new uint32_t[n + 1]);
        for (size_t i = 0; i < n + 2; ++i) {
            top[i] = size >= 4 ? uint32_t(data[(4 * i) % size] | data[(4 * i + 1) % size] << 8 | data[(4 * i + 2) % size] << 16 | uint32_t(data[(4 * i + 3) % size]) << 24) : uint32_t(i);
        }
        for (size_t i = 0; i < n + 1; ++i) {
            cur[i] = top[(i * 7 + 1) % (n + 2)] ^ uint32_t(i * 0x01010101u);
        }
        vp8l::residuals(mode, cur.get() + 1, top.get() + 1, a.get(), n);
        vp8l::residuals_plain(mode, cur.get() + 1, top.get() + 1, b.get(), n);
        same(n == 0 || std::memcmp(a.get(), b.get(), n * 4) == 0);
    }

    template<sgcl::codec::pixel_format S, sgcl::codec::pixel_format D>
    void convert_one(const uint8_t* data, size_t size) {
        constexpr size_t sb = bytes_per_pixel(S), db = bytes_per_pixel(D);
        const size_t n = size / sb;
        bytes a(new uint8_t[n * db + 1]), b(new uint8_t[n * db + 1]);
        auto* src = reinterpret_cast<const std::byte*>(data);
        converter(S, D)(src, reinterpret_cast<std::byte*>(a.get()), n);
        convert_pixels<S, D, false>(src, reinterpret_cast<std::byte*>(b.get()), n);
        same(n == 0 || std::memcmp(a.get(), b.get(), n * db) == 0);
    }

    void convert_case(const uint8_t* data, size_t size) {
        if (size < 1) {
            return;
        }
        using pf = sgcl::codec::pixel_format;
        const unsigned which = data[0] % 14;
        data += 1;
        size -= 1;
        switch (which) {
            case 0: convert_one<pf::gray8, pf::rgba8>(data, size); break;
            case 1: convert_one<pf::gray8, pf::rgb8>(data, size); break;
            case 2: convert_one<pf::rgba8, pf::gray8>(data, size); break;
            case 3: convert_one<pf::rgba8, pf::gray_alpha8>(data, size); break;
            case 4: convert_one<pf::rgb8, pf::rgba8>(data, size); break;
            case 5: convert_one<pf::rgba16, pf::rgba8>(data, size); break;
            case 6: convert_one<pf::rgb16, pf::rgb8>(data, size); break;
            case 7: convert_one<pf::gray_alpha16, pf::gray_alpha8>(data, size); break;
            case 8: convert_one<pf::gray16, pf::gray8>(data, size); break;
            case 9: convert_one<pf::rgba_f16, pf::rgba_f32>(data, size); break;
            case 10: convert_one<pf::rgb_f16, pf::rgb_f32>(data, size); break;
            case 11: convert_one<pf::rgba_f32, pf::rgba_f16>(data, size); break;
            case 12: convert_one<pf::rgb_f32, pf::rgb_f16>(data, size); break;
            default: convert_one<pf::rgb8, pf::gray8>(data, size); break;
        }
    }

    void bmp_case(const uint8_t* data, size_t size) {
        const size_t n = size / 3;
        bytes a(new uint8_t[3 * n + 1]), b(new uint8_t[3 * n + 1]);
        swap_rb24(data, a.get(), n);
        swap_rb24_plain(data, b.get(), n);
        same(n == 0 || std::memcmp(a.get(), b.get(), 3 * n) == 0);
    }

    void fdct_dwa_case(const uint8_t* data, size_t size) {
        float a[64] = {}, p[64];
        for (size_t i = 0; i < 64 && 2 * i + 1 < size; ++i) {
            a[i] = float(int16_t(data[2 * i] | data[2 * i + 1] << 8)) / 64.0f;
        }
        std::memcpy(p, a, sizeof a);
        const auto& t = openexr::dwa_tables();
        openexr::dwa_fdct(a, t.basis, t.basis_t);
        openexr::dwa_fdct_portable(p, t.basis);
        for (int i = 0; i < 64; ++i) {
            same(a[i] + 0.0f == p[i] + 0.0f);
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size == 0) {
        return 0;
    }
    switch (data[0] % 21) {
    case 0:
        idct_case(data + 1, size - 1);
        break;
    case 1:
        ycc_case(data + 1, size - 1);
        break;
    case 2:
        unfilter_case(data + 1, size - 1);
        break;
    case 3:
        fdct_case(data + 1, size - 1);
        break;
    case 4:
        rgb_case(data + 1, size - 1);
        break;
    case 5:
        downsample_case(data + 1, size - 1);
        break;
    case 6:
        mask_case(data + 1, size - 1);
        break;
    case 7:
        coded_case(data + 1, size - 1);
        break;
    case 8:
        upsample_case(data + 1, size - 1);
        break;
    case 9:
        predict_left_case(data + 1, size - 1);
        break;
    case 10:
        orient_case(data + 1, size - 1);
        break;
    case 12:
        png_filter_case(data + 1, size - 1);
        break;
    case 13:
        hdr_case(data + 1, size - 1);
        break;
    case 14:
        piz_case(data + 1, size - 1);
        break;
    case 15:
        exr_predictor_case(data + 1, size - 1);
        break;
    case 16:
        split_line_case(data + 1, size - 1);
        break;
    case 17:
        residuals_case(data + 1, size - 1);
        break;
    case 18:
        convert_case(data + 1, size - 1);
        break;
    case 19:
        bmp_case(data + 1, size - 1);
        break;
    case 20:
        fdct_dwa_case(data + 1, size - 1);
        break;
    default:
        vp8_case(data + 1, size - 1);
        break;
    }
    return 0;
}
