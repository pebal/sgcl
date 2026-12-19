//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// DES and 3DES (FIPS 46-3), RC2 (RFC 2268), decryption for the legacy
// password-based encryptions (legacy_cipher.h). The tables are the
// standards' own, as they print them.
#include <src/crypto/detail/legacy_cipher.h>
#include <sgcl/crypto/secure_zero.h>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::crypto::detail {
    namespace {
        // FIPS 46-3: the initial permutation, the permutation P, the two
        // permuted choices of the key schedule and the left shifts. Bits
        // are numbered from 1, the leftmost
        constexpr uint8_t Ip[64] = {58, 50, 42, 34, 26, 18, 10, 2, 60, 52, 44, 36, 28, 20, 12, 4, 62, 54, 46, 38, 30, 22,
                                    14, 6,  64, 56, 48, 40, 32, 24, 16, 8, 57, 49, 41, 33, 25, 17, 9,  1,  59, 51, 43, 35,
                                    27, 19, 11, 3,  61, 53, 45, 37, 29, 21, 13, 5, 63, 55, 47, 39, 31, 23, 15, 7};

        constexpr uint8_t P[32] = {16, 7, 20, 21, 29, 12, 28, 17, 1, 15, 23, 26, 5, 18, 31, 10,
                                   2,  8, 24, 14, 32, 27, 3,  9,  19, 13, 30, 6, 22, 11, 4,  25};

        constexpr uint8_t Pc1[56] = {57, 49, 41, 33, 25, 17, 9,  1,  58, 50, 42, 34, 26, 18, 10, 2,  59, 51, 43,
                                     35, 27, 19, 11, 3,  60, 52, 44, 36, 63, 55, 47, 39, 31, 23, 15, 7,  62, 54,
                                     46, 38, 30, 22, 14, 6,  61, 53, 45, 37, 29, 21, 13, 5,  28, 20, 12, 4};

        constexpr uint8_t Pc2[48] = {14, 17, 11, 24, 1,  5,  3,  28, 15, 6,  21, 10, 23, 19, 12, 4,
                                     26, 8,  16, 7,  27, 20, 13, 2,  41, 52, 31, 37, 47, 55, 30, 40,
                                     51, 45, 33, 48, 44, 49, 39, 56, 34, 53, 46, 42, 50, 36, 29, 32};

        constexpr uint8_t Shifts[16] = {1, 1, 2, 2, 2, 2, 2, 2, 1, 2, 2, 2, 2, 2, 2, 1};

        // The S-boxes, four rows of sixteen each
        constexpr uint8_t S[8][64] = {
            {14, 4,  13, 1,  2,  15, 11, 8,  3,  10, 6,  12, 5,  9,  0,  7,  0,  15, 7,  4,  14, 2,
             13, 1,  10, 6,  12, 11, 9,  5,  3,  8,  4,  1,  14, 8,  13, 6,  2,  11, 15, 12, 9,  7,
             3,  10, 5,  0,  15, 12, 8,  2,  4,  9,  1,  7,  5,  11, 3,  14, 10, 0,  6,  13},
            {15, 1,  8,  14, 6,  11, 3,  4,  9,  7,  2,  13, 12, 0,  5,  10, 3,  13, 4,  7,  15, 2,
             8,  14, 12, 0,  1,  10, 6,  9,  11, 5,  0,  14, 7,  11, 10, 4,  13, 1,  5,  8,  12, 6,
             9,  3,  2,  15, 13, 8,  10, 1,  3,  15, 4,  2,  11, 6,  7,  12, 0,  5,  14, 9},
            {10, 0,  9,  14, 6,  3,  15, 5,  1,  13, 12, 7,  11, 4,  2,  8,  13, 7,  0,  9,  3,  4,
             6,  10, 2,  8,  5,  14, 12, 11, 15, 1,  13, 6,  4,  9,  8,  15, 3,  0,  11, 1,  2,  12,
             5,  10, 14, 7,  1,  10, 13, 0,  6,  9,  8,  7,  4,  15, 14, 3,  11, 5,  2,  12},
            {7,  13, 14, 3,  0,  6,  9,  10, 1,  2,  8,  5,  11, 12, 4,  15, 13, 8,  11, 5,  6,  15,
             0,  3,  4,  7,  2,  12, 1,  10, 14, 9,  10, 6,  9,  0,  12, 11, 7,  13, 15, 1,  3,  14,
             5,  2,  8,  4,  3,  15, 0,  6,  10, 1,  13, 8,  9,  4,  5,  11, 12, 7,  2,  14},
            {2,  12, 4,  1,  7,  10, 11, 6,  8,  5,  3,  15, 13, 0,  14, 9,  14, 11, 2,  12, 4,  7,
             13, 1,  5,  0,  15, 10, 3,  9,  8,  6,  4,  2,  1,  11, 10, 13, 7,  8,  15, 9,  12, 5,
             6,  3,  0,  14, 11, 8,  12, 7,  1,  14, 2,  13, 6,  15, 0,  9,  10, 4,  5,  3},
            {12, 1,  10, 15, 9,  2,  6,  8,  0,  13, 3,  4,  14, 7,  5,  11, 10, 15, 4,  2,  7,  12,
             9,  5,  6,  1,  13, 14, 0,  11, 3,  8,  9,  14, 15, 5,  2,  8,  12, 3,  7,  0,  4,  10,
             1,  13, 11, 6,  4,  3,  2,  12, 9,  5,  15, 10, 11, 14, 1,  7,  6,  0,  8,  13},
            {4,  11, 2,  14, 15, 0,  8,  13, 3,  12, 9,  7,  5,  10, 6,  1,  13, 0,  11, 7,  4,  9,
             1,  10, 14, 3,  5,  12, 2,  15, 8,  6,  1,  4,  11, 13, 12, 3,  7,  14, 10, 15, 6,  8,
             0,  5,  9,  2,  6,  11, 13, 8,  1,  4,  10, 7,  9,  5,  0,  15, 14, 2,  3,  12},
            {13, 2,  8,  4,  6,  15, 11, 1,  10, 9,  3,  14, 5,  0,  12, 7,  1,  15, 13, 8,  10, 3,
             7,  4,  12, 5,  6,  11, 0,  14, 9,  2,  7,  11, 4,  1,  9,  12, 14, 2,  0,  6,  10, 13,
             15, 3,  5,  8,  2,  1,  14, 7,  4,  10, 8,  13, 15, 12, 9,  0,  3,  5,  6,  11}};

        // Each S-box joined with P: the 32-bit output of the f function's
        // part of box i for a 6-bit input as it comes (b1..b6: row b1 b6,
        // column b2..b5)
        struct SpTables {
            uint32_t t[8][64];
        };

        constexpr SpTables make_sp() {
            SpTables r{};
            for (int i = 0; i < 8; ++i) {
                for (int v = 0; v < 64; ++v) {
                    const int row = ((v >> 4) & 2) | (v & 1);
                    const int col = (v >> 1) & 15;
                    const uint32_t pre = uint32_t(S[i][row * 16 + col]) << (28 - 4 * i);
                    uint32_t post = 0;
                    for (int j = 0; j < 32; ++j) {
                        post |= ((pre >> (32 - P[j])) & 1u) << (31 - j);
                    }
                    r.t[i][v] = post;
                }
            }
            return r;
        }

        constexpr SpTables Sp = make_sp();

        struct Fp {
            uint8_t t[64];
        };

        constexpr Fp make_fp() {
            Fp r{};
            for (int j = 0; j < 64; ++j) {
                r.t[Ip[j] - 1] = uint8_t(j + 1);
            }
            return r;
        }

        constexpr Fp InverseIp = make_fp();

        // out's bit j (from 1, leftmost of n_out) is in's bit table[j] (of in_bits)
        inline uint64_t permute(uint64_t in, const uint8_t* table, int n_out, int in_bits) noexcept {
            uint64_t out = 0;
            for (int j = 0; j < n_out; ++j) {
                out = out << 1 | ((in >> (in_bits - table[j])) & 1u);
            }
            return out;
        }

        // The entry of index idx, every entry read
        inline uint32_t lookup64(const uint32_t* t, uint32_t idx) noexcept {
            uint32_t r = 0;
            for (uint32_t j = 0; j < 64; ++j) {
                const uint32_t m = 0u - (((j ^ idx) - 1u) >> 31);
                r |= t[j] & m;
            }
            return r;
        }

        inline uint32_t rotl32(uint32_t x, unsigned n) noexcept {
            return n == 0 ? x : (x << n) | (x >> (32 - n));
        }

        inline uint32_t rotl28(uint32_t x, unsigned n) noexcept {
            return ((x << n) | (x >> (28 - n))) & 0x0FFFFFFFu;
        }

        inline uint64_t load_be64(const uint8_t* p) noexcept {
            uint64_t v = 0;
            for (int i = 0; i < 8; ++i) {
                v = v << 8 | p[i];
            }
            return v;
        }

        inline void store_be64(uint8_t* p, uint64_t v) noexcept {
            for (int i = 7; i >= 0; --i) {
                p[i] = uint8_t(v);
                v >>= 8;
            }
        }
    }

    void des_schedule(const uint8_t* key8, DesKey& out) noexcept {
        const uint64_t cd = permute(load_be64(key8), Pc1, 56, 64);
        uint32_t c = uint32_t(cd >> 28) & 0x0FFFFFFFu, d = uint32_t(cd) & 0x0FFFFFFFu;
        for (int r = 0; r < 16; ++r) {
            c = rotl28(c, Shifts[r]);
            d = rotl28(d, Shifts[r]);
            const uint64_t k48 = permute(uint64_t(c) << 28 | d, Pc2, 48, 56);
            for (int i = 0; i < 8; ++i) {
                out.k[r][i] = uint8_t((k48 >> (42 - 6 * i)) & 63u);
            }
        }
        secure_zero(&c, sizeof c);
        secure_zero(&d, sizeof d);
    }

    uint64_t des_block(const DesKey& k, uint64_t block, bool decrypt) noexcept {
        const uint64_t ip = permute(block, Ip, 64, 64);
        uint32_t l = uint32_t(ip >> 32), r = uint32_t(ip);
        for (int round = 0; round < 16; ++round) {
            const uint8_t* sk = k.k[decrypt ? 15 - round : round];
            uint32_t f = 0;
            for (unsigned i = 0; i < 8; ++i) {
                // E: group i is R's bits 4i .. 4i+5 (from 1, cyclic)
                const uint32_t g = (rotl32(r, (4 * i + 31) % 32) >> 26) ^ sk[i];
                f |= lookup64(Sp.t[i], g);
            }
            const uint32_t t = l ^ f;
            l = r;
            r = t;
        }
        return permute(uint64_t(r) << 32 | l, InverseIp.t, 64, 64);
    }

    void des_cbc_decrypt(const DesKey* keys, int count, const uint8_t* iv8, const uint8_t* in, uint8_t* out, size_t n) noexcept {
        uint64_t prev = load_be64(iv8);
        for (size_t at = 0; at + 8 <= n; at += 8) {
            const uint64_t c = load_be64(in + at);
            uint64_t p;
            if (count == 3) {
                p = des_block(keys[0], des_block(keys[1], des_block(keys[2], c, true), false), true);
            } else {
                p = des_block(keys[0], c, true);
            }
            store_be64(out + at, p ^ prev);
            prev = c;
        }
    }

    namespace {
        // RFC 2268 §2: PITABLE, a permutation of the bytes from the digits of pi
        constexpr uint8_t PiTable[256] = {
            0xd9, 0x78, 0xf9, 0xc4, 0x19, 0xdd, 0xb5, 0xed, 0x28, 0xe9, 0xfd, 0x79, 0x4a, 0xa0, 0xd8, 0x9d,
            0xc6, 0x7e, 0x37, 0x83, 0x2b, 0x76, 0x53, 0x8e, 0x62, 0x4c, 0x64, 0x88, 0x44, 0x8b, 0xfb, 0xa2,
            0x17, 0x9a, 0x59, 0xf5, 0x87, 0xb3, 0x4f, 0x13, 0x61, 0x45, 0x6d, 0x8d, 0x09, 0x81, 0x7d, 0x32,
            0xbd, 0x8f, 0x40, 0xeb, 0x86, 0xb7, 0x7b, 0x0b, 0xf0, 0x95, 0x21, 0x22, 0x5c, 0x6b, 0x4e, 0x82,
            0x54, 0xd6, 0x65, 0x93, 0xce, 0x60, 0xb2, 0x1c, 0x73, 0x56, 0xc0, 0x14, 0xa7, 0x8c, 0xf1, 0xdc,
            0x12, 0x75, 0xca, 0x1f, 0x3b, 0xbe, 0xe4, 0xd1, 0x42, 0x3d, 0xd4, 0x30, 0xa3, 0x3c, 0xb6, 0x26,
            0x6f, 0xbf, 0x0e, 0xda, 0x46, 0x69, 0x07, 0x57, 0x27, 0xf2, 0x1d, 0x9b, 0xbc, 0x94, 0x43, 0x03,
            0xf8, 0x11, 0xc7, 0xf6, 0x90, 0xef, 0x3e, 0xe7, 0x06, 0xc3, 0xd5, 0x2f, 0xc8, 0x66, 0x1e, 0xd7,
            0x08, 0xe8, 0xea, 0xde, 0x80, 0x52, 0xee, 0xf7, 0x84, 0xaa, 0x72, 0xac, 0x35, 0x4d, 0x6a, 0x2a,
            0x96, 0x1a, 0xd2, 0x71, 0x5a, 0x15, 0x49, 0x74, 0x4b, 0x9f, 0xd0, 0x5e, 0x04, 0x18, 0xa4, 0xec,
            0xc2, 0xe0, 0x41, 0x6e, 0x0f, 0x51, 0xcb, 0xcc, 0x24, 0x91, 0xaf, 0x50, 0xa1, 0xf4, 0x70, 0x39,
            0x99, 0x7c, 0x3a, 0x85, 0x23, 0xb8, 0xb4, 0x7a, 0xfc, 0x02, 0x36, 0x5b, 0x25, 0x55, 0x97, 0x31,
            0x2d, 0x5d, 0xfa, 0x98, 0xe3, 0x8a, 0x92, 0xae, 0x05, 0xdf, 0x29, 0x10, 0x67, 0x6c, 0xba, 0xc9,
            0xd3, 0x00, 0xe6, 0xcf, 0xe1, 0x9e, 0xa8, 0x2c, 0x63, 0x16, 0x01, 0x3f, 0x58, 0xe2, 0x89, 0xa9,
            0x0d, 0x38, 0x34, 0x1b, 0xab, 0x33, 0xff, 0xb0, 0xbb, 0x48, 0x0c, 0x5f, 0xb9, 0xb1, 0xcd, 0x2e,
            0xc5, 0xf3, 0xdb, 0x47, 0xe5, 0xa5, 0x9c, 0x77, 0x0a, 0xa6, 0x20, 0x68, 0xfe, 0x7f, 0xc1, 0xad};

        constexpr bool is_permutation() {
            bool seen[256] = {};
            for (uint8_t v : PiTable) {
                if (seen[v]) {
                    return false;
                }
                seen[v] = true;
            }
            return true;
        }

        static_assert(is_permutation(), "PITABLE is a permutation of the bytes");

        inline uint8_t pi(uint32_t idx) noexcept {
            uint32_t r = 0;
            for (uint32_t j = 0; j < 256; ++j) {
                const uint32_t m = 0u - (((j ^ idx) - 1u) >> 31);
                r |= PiTable[j] & m;
            }
            return uint8_t(r);
        }

        inline uint16_t word64(const uint16_t* k, uint32_t idx) noexcept {
            uint32_t r = 0;
            for (uint32_t j = 0; j < 64; ++j) {
                const uint32_t m = 0u - (((j ^ idx) - 1u) >> 31);
                r |= k[j] & m;
            }
            return uint16_t(r);
        }

        inline uint16_t rol16(uint16_t x, unsigned n) noexcept {
            return uint16_t((x << n) | (x >> (16 - n)));
        }

        inline uint16_t ror16(uint16_t x, unsigned n) noexcept {
            return uint16_t((x >> n) | (x << (16 - n)));
        }

        constexpr unsigned Rot[4] = {1, 2, 3, 5};
    }

    void rc2_schedule(const uint8_t* key, size_t len, unsigned t1, Rc2Key& out) noexcept {
        uint8_t l[128] = {};
        for (size_t i = 0; i < len; ++i) {
            l[i] = key[i];
        }
        const unsigned t8 = (t1 + 7) / 8;
        const unsigned tm = 0xFFu >> (8 * t8 - t1);
        for (size_t i = len; i < 128; ++i) {
            l[i] = pi(uint8_t(l[i - 1] + l[i - len]));
        }
        l[128 - t8] = pi(l[128 - t8] & tm);
        for (int i = 127 - int(t8); i >= 0; --i) {
            l[i] = pi(l[i + 1] ^ l[i + t8]);
        }
        for (int i = 0; i < 64; ++i) {
            out.k[i] = uint16_t(l[2 * i] | l[2 * i + 1] << 8);
        }
        secure_zero(l, sizeof l);
    }

    void rc2_encrypt_block(const Rc2Key& k, const uint8_t* in8, uint8_t* out8) noexcept {
        uint16_t r[4];
        for (int i = 0; i < 4; ++i) {
            r[i] = uint16_t(in8[2 * i] | in8[2 * i + 1] << 8);
        }
        unsigned j = 0;
        auto mix = [&] {
            for (int i = 0; i < 4; ++i) {
                r[i] = uint16_t(r[i] + k.k[j] + (r[(i + 3) & 3] & r[(i + 2) & 3]) + (~r[(i + 3) & 3] & r[(i + 1) & 3]));
                ++j;
                r[i] = rol16(r[i], Rot[i]);
            }
        };
        auto mash = [&] {
            for (int i = 0; i < 4; ++i) {
                r[i] = uint16_t(r[i] + word64(k.k, r[(i + 3) & 3] & 63u));
            }
        };
        for (int n = 0; n < 5; ++n) {
            mix();
        }
        mash();
        for (int n = 0; n < 6; ++n) {
            mix();
        }
        mash();
        for (int n = 0; n < 5; ++n) {
            mix();
        }
        for (int i = 0; i < 4; ++i) {
            out8[2 * i] = uint8_t(r[i]);
            out8[2 * i + 1] = uint8_t(r[i] >> 8);
        }
    }

    void rc2_decrypt_block(const Rc2Key& k, const uint8_t* in8, uint8_t* out8) noexcept {
        uint16_t r[4];
        for (int i = 0; i < 4; ++i) {
            r[i] = uint16_t(in8[2 * i] | in8[2 * i + 1] << 8);
        }
        int j = 63;
        auto rmix = [&] {
            for (int i = 3; i >= 0; --i) {
                r[i] = ror16(r[i], Rot[i]);
                r[i] = uint16_t(r[i] - k.k[j] - (r[(i + 3) & 3] & r[(i + 2) & 3]) - (~r[(i + 3) & 3] & r[(i + 1) & 3]));
                --j;
            }
        };
        auto rmash = [&] {
            for (int i = 3; i >= 0; --i) {
                r[i] = uint16_t(r[i] - word64(k.k, r[(i + 3) & 3] & 63u));
            }
        };
        for (int n = 0; n < 5; ++n) {
            rmix();
        }
        rmash();
        for (int n = 0; n < 6; ++n) {
            rmix();
        }
        rmash();
        for (int n = 0; n < 5; ++n) {
            rmix();
        }
        for (int i = 0; i < 4; ++i) {
            out8[2 * i] = uint8_t(r[i]);
            out8[2 * i + 1] = uint8_t(r[i] >> 8);
        }
    }

    void rc2_cbc_decrypt(const Rc2Key& k, const uint8_t* iv8, const uint8_t* in, uint8_t* out, size_t n) noexcept {
        uint8_t prev[8], c[8], p[8];
        for (int i = 0; i < 8; ++i) {
            prev[i] = iv8[i];
        }
        for (size_t at = 0; at + 8 <= n; at += 8) {
            for (int i = 0; i < 8; ++i) {
                c[i] = in[at + i];
            }
            rc2_decrypt_block(k, c, p);
            for (int i = 0; i < 8; ++i) {
                out[at + i] = uint8_t(p[i] ^ prev[i]);
                prev[i] = c[i];
            }
        }
        secure_zero(p, sizeof p);
    }
}
