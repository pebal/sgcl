//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/codec/detail/simd.h>
#include <sgcl/core/detail/os.h>
#include <src/codec/detail/exr_codecs.h>
#include <sgcl/compress/detail/inflate.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

// DWAA and DWAB, OpenEXR's lossy compressions (32 and 256 lines a block):
// each channel of a block falls into one of three classes by the rules the
// block carries (a channel name's last part after its dot, and its pixel
// type), and each class is a stream of its own:
//
//   - DCT: half floats (a float made half first) taken to a perceptual
//     space (x^(1/2.2) up to 1, 1 + ln(x)/2.2 above, the sign kept), an R,
//     G and B of one layer to BT.709's Y'CbCr, then 8 × 8 blocks of the
//     orthonormal DCT whose coefficients are halves: the DC of each block
//     in a stream of its own (zlib after ZIP's predictor), the 63 AC in
//     zig-zag order, runs of zeros as 0xff00 | length and the rest of a
//     block's zeros as 0xff00, in a stream coded with PIZ's Huffman code
//     (or zlib). The decoder takes the coefficients as they are: the loss
//     is all in the encoder, which keeps of each coefficient the half of
//     the fewest bits within a tolerance (the level times the JPEG table's
//     entry, Annex K, over its least).
//   - RLE: each sample's bytes into planes, byte 0 of every sample, then
//     byte 1..., the planes of every such channel run-length coded as RLE
//     compression codes them, then zlib (alpha, by the default rules).
//   - the rest: the samples as they are, channel after channel, in zlib.
//
// A block: eleven 64-bit sizes (little-endian), the rules (version 2: a
// 16-bit size counting itself, then each rule a name's suffix, a byte of
// its class, its index among R, G and B and its case, a byte of its pixel
// type), then the streams: the rest, AC, DC, RLE. The color sets go first
// in the DCT streams (in the order of their first channel), then the lone
// DCT channels, each in channel order.
namespace sgcl::inline v1::codec::detail::openexr {
    enum DwaField : int {
        DwaVersion,
        DwaUnknownRaw,
        DwaUnknownPacked,
        DwaAcPacked,
        DwaDcPacked,
        DwaRlePacked,
        DwaRleUnpacked,
        DwaRleRaw,
        DwaAcCount,
        DwaDcCount,
        DwaAcCompression,
        DwaFields
    };

    inline constexpr size_t DwaHeadSize = 8 * DwaFields;

    enum class DwaScheme : uint8_t { unknown, dct, rle };

    enum class DwaStatus : uint8_t { ok, corrupt, unsupported, too_large };

    struct DwaRule {
        std::string suffix;
        int csc = -1;   // 0, 1, 2: R, G, B of a color set; -1 none
        DwaScheme scheme = DwaScheme::unknown;
        bool nocase = false;
        int type = 1;
    };

    // The rules OpenEXR's encoder applies (and writes those of its
    // channels): R, G, B, Y, BY, RY of halves and floats by the DCT, A of
    // every type by RLE
    SGCL_API const std::vector<DwaRule>& dwa_default_rules();

    // The perceptual curve both ways as tables of every half (a NaN or an
    // infinity 0), and the DCT's basis: c[k][n] = a(k) cos((2n + 1)kπ/16),
    // a(0) = √(1/8), a(k) = 1/2
    struct DwaTables {
        uint16_t to_linear[65536];
        uint16_t to_nonlinear[65536];
        float basis[8][8];
        float basis_t[8][8];   // transposed: the forward DCT's rows on the vector road
    };

    SGCL_API DwaTables* make_dwa_tables() noexcept;

    // Made at the first DWA block and kept for the process (a table, never freed)
    inline const DwaTables& dwa_tables() noexcept {
        static const DwaTables* const t = make_dwa_tables();
        return *t;
    }

    // The inverse DCT of a block of coefficients (natural order) in place:
    // the rows, a row of zeros skipped, then the columns, eight lanes at a
    // time; a block of its first row alone (smooth down its columns) is that
    // row over √8 on every line
    SGCL_API void dwa_idct_portable(float (&b)[64], const float (&c)[8][8]) noexcept;

#if defined(SGCL_CODEC_NEON) || defined(SGCL_CODEC_SSE2)
    // The same on NEON or SSE2 (the minimum of each, no gate): a line of
    // eight in two vectors, the basis's rows held in sixteen, each pass a
    // sum of eight multiply-adds by a lane (SSE2: a multiply and an add, in
    // the plain road's order), the lines of a pass independent
    SGCL_API void dwa_idct(float (&b)[64], const float (&c)[8][8]) noexcept;
#else
    SGCL_INLINE_HOT void dwa_idct(float (&b)[64], const float (&c)[8][8]) noexcept {
        dwa_idct_portable(b, c);
    }
#endif

    // The forward DCT of a block of samples in place (natural order): the
    // plain road, and the vector road (NEON, SSE2) with the basis
    // transposed too (ct), each line eight lanes in two vectors, the
    // products summed in the plain road's order (NEON fused, as clang
    // fuses the plain loop there; SSE2 a multiply and an add)
    SGCL_API void dwa_fdct_portable(float (&b)[64], const float (&c)[8][8]) noexcept;

#if defined(SGCL_CODEC_NEON) || defined(SGCL_CODEC_SSE2)
    SGCL_API void dwa_fdct(float (&b)[64], const float (&c)[8][8], const float (&ct)[8][8]) noexcept;
#else
    SGCL_INLINE_HOT void dwa_fdct(float (&b)[64], const float (&c)[8][8], const float (&)[8][8]) noexcept {
        dwa_fdct_portable(b, c);
    }
#endif

    // A channel's class and, for a color set's member, its set
    struct DwaSet {
        int comps;
        size_t ch[3];
    };

    // What decoding keeps from block to block: the buffers, and the last
    // rules seen, parsed (a file's blocks carry the same ones)
    struct DwaState {
        HufDecoder huf;
        std::vector<uint16_t> ac, dc;
        std::vector<uint8_t> tmp, rle, rle_raw, unknown;
        std::vector<uint8_t> rule_bytes;
        std::vector<DwaRule> rules;
        bool have_rules = false;
        // the channels' classes by the rules (dwa_schemes), made when the
        // rules are, and the sets of the block
        std::vector<DwaScheme> scheme;
        std::vector<int> csc;
        std::vector<size_t> group;
        size_t groups = 0;
        std::vector<long> slots;
        std::vector<DwaSet> sets;
    };

    SGCL_INLINE_HOT uint64_t dwa_le64(const uint8_t* p) noexcept {
        return uint64_t(le32(p)) | uint64_t(le32(p + 4)) << 32;
    }

    // The channels' classes by the rules, which depend on the rules, the
    // names and the types alone (a file's, the same in every block): each
    // channel's scheme (the first rule of the name's suffix and the
    // channel's type), its place in a color set (csc: R, G, B; -1 none) and
    // its color group (the channels of one prefix with a place, numbered in
    // the order of their first channel; SIZE_MAX none), `groups` of them;
    // false for a DCT rule of UINT. Made once for the rules of a file, in
    // time (channels + rules) × log(rules): the rules sorted by their type
    // and suffix (the ones of any case by it in lower case), with their
    // places, and each channel's first rule found by a search in each.
    // Made for each block by comparing every channel with every rule, 4096
    // channels and 1024 rules were 4 million comparisons a block of a few
    // bytes, and blocks of two sets of rules taking turns made it so again
    SGCL_API bool dwa_schemes(const std::vector<DwaRule>& rules, const std::vector<std::string_view>& names, const std::vector<BlockChannel>& bc,
                            std::vector<DwaScheme>& scheme, std::vector<int>& csc, std::vector<size_t>& group, size_t& groups,
                            std::vector<uint8_t>* used = nullptr);

    // The sets of a block (its sizes may split a set): a group's R, G and
    // B (the first channel of each place) when the three hold the same
    // samples in the block, in the order of their group, then the lone DCT
    // channels in channel order; linear in the channels
    SGCL_API void dwa_sets(const std::vector<BlockChannel>& bc, const std::vector<DwaScheme>& scheme, const std::vector<int>& csc,
                         const std::vector<size_t>& group, size_t groups, std::vector<long>& slots, std::vector<DwaSet>& sets);

    // The channels' classes and the block's sets together (the encoder's
    // one block of a given size)
    SGCL_API bool dwa_classify(const std::vector<DwaRule>& rules, const std::vector<std::string_view>& names, const std::vector<BlockChannel>& bc,
                             std::vector<DwaScheme>& scheme, std::vector<DwaSet>& sets, std::vector<uint8_t>* used = nullptr);

    // BT.709's Y'CbCr and back (the constants of OpenEXR's DWA)
    SGCL_INLINE_HOT void dwa_csc_inverse(float& r_y, float& g_cb, float& b_cr) noexcept {
        const float y = r_y, cb = g_cb, cr = b_cr;
        r_y = y + 1.5747f * cr;
        g_cb = y - 0.1873f * cb - 0.4682f * cr;
        b_cr = y + 1.8556f * cb;
    }

    SGCL_INLINE_HOT void dwa_csc_forward(float& r_y, float& g_cb, float& b_cr) noexcept {
        const float r = r_y, g = g_cb, b = b_cr;
        r_y = 0.2126f * r + 0.7152f * g + 0.0722f * b;
        g_cb = -0.1146f * r - 0.3854f * g + 0.5f * b;
        b_cr = 0.5f * r - 0.4542f * g - 0.0458f * b;
    }

    // The words of channel c begin at offset[c] of the block's words
    // (channel after channel, a 32-bit sample two words, low first)
    SGCL_API void dwa_offsets(const std::vector<BlockChannel>& bc, std::vector<size_t>& offset);

    // The rules of a version 2 block, from p (its 16-bit size) on; false
    // for rules that do not parse
    SGCL_API bool dwa_rules(const uint8_t* p, size_t n, std::vector<DwaRule>& rules);

    // One color set's or lone channel's blocks out of the DC and AC words
    // into the channels' words: false where the AC words run out
    SGCL_API bool dwa_dct_decode(const DwaSet& s, const std::vector<BlockChannel>& bc, const std::vector<size_t>& offset, uint16_t* words,
                               const uint16_t* ac, size_t ac_count, size_t& ac_at, const uint16_t* dc, const DwaTables& t) noexcept;

    // A DWA block into its channels' words (channel after channel, as
    // from_channels takes them); names are the channels' names, bc their
    // samples in this block; most the bytes its AC words may take (the
    // decoder's 16 bytes a pixel of max_pixels), too_large past it
    SGCL_API DwaStatus dwa_decode(const uint8_t* in, size_t n, const std::vector<std::string_view>& names, const std::vector<BlockChannel>& bc, uint16_t* words,
                                DwaState& st, compress::detail::InflateState& inflate, uint64_t most = UINT64_MAX);

    // --- The encoder

    // The half within tol of v with the most low bits clear (the fewest
    // to code): 0 when |v| <= tol, else v's half with its last k mantissa
    // bits rounded off for the largest k that stays within tol
    SGCL_API uint16_t dwa_quantize(float v, float tol) noexcept;

    struct DwaEncodeState {
        HufEncodeState huf;
        std::vector<uint16_t> ac, dc;
        std::vector<uint8_t> bytes, tmp;
        std::vector<DwaScheme> scheme;
        std::vector<DwaSet> sets;
        std::vector<uint8_t> used;
    };

    // The AC of a block (its halves in zig-zag order, [0] the DC) as runs
    SGCL_API void dwa_rle_ac(const uint16_t (&q)[64], std::vector<uint16_t>& ac);

    SGCL_API void dwa_append_zlib(const uint8_t* p, size_t n, std::vector<uint8_t>& out, uint64_t& size);

    // A block of channels' words (channel after channel, as to_channels
    // makes them) as DWA, appended to out; level is OpenEXR's
    // dwaCompressionLevel (45 its default). False when the AC's Huffman
    // code passes what hufCompress's nBits holds (out then not a block)
    SGCL_API bool dwa_encode(const uint16_t* words, const std::vector<BlockChannel>& bc, const std::vector<std::string_view>& names, float level,
                           std::vector<uint8_t>& out, DwaEncodeState& st);
}
