//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/family.h>
#include <sgcl/hash/detail/bytes.h>
#include <sgcl/hash/detail/crc.h>
#include <sgcl/hash/detail/crc_arm64.h>
#include <sgcl/hash/detail/crc_paths.h>
#include <sgcl/hash/detail/crc_x86.h>   // IWYU pragma: keep (needed by x86-64: the macros its #if lines test there)
#include <sgcl/hash/family.h>
#include <sgcl/hash/mixin/hasher.h>

#include <cstddef>
#include <cstdint>

// Any CRC of the Rocksoft model (Ross Williams, "A Painless Guide to CRC
// Error Detection Algorithms", the parameters of the CRC catalogue of
// reveng): a width of 1 to 64 bits, the polynomial in its normal form
// without the top bit, the register's start, whether the bytes go in
// reflected and the register comes out reflected, and what the result is
// XORed with. crc_model holds the six; its named constants are the
// catalogue's models under the catalogue's names (and the aliases a
// protocol's text uses: crc16_ccitt_false for CRC-16/IBM-3740), every one
// checked against the catalogue's "check" value, the CRC of "123456789".
//
// The paths. A named model has a table of 256 entries made by the
// compiler, one lookup a byte, and on arm64 and x86-64 folding by
// carry-less multiplication from 8 bytes up (detail/crc_fold.h: every
// width, both bit orders); the reflected models of 32 and 64 bits go
// through the engine of crc32 and crc64 instead: slicing by eight, and
// folding from 32 bytes up (the CRC-32 instructions for ISO-HDLC and
// ISCSI). A model of the
// program's own, not in the catalogue, has a table of 16 entries made when
// the hasher is (two lookups a byte, nothing computed before). The register
// is a uint64_t: reflected in its low bits, else at the top of the word,
// so that one shift serves every width.
namespace sgcl::inline v1::hash {
    struct crc_model {
        unsigned width = 32;                 // 1..64
        uint64_t poly = 0x04C11DB7;          // the normal form, without x^width
        uint64_t init = 0xFFFFFFFF;          // the register's start, unreflected
        bool refin = true;                   // the bytes go in least significant bit first
        bool refout = true;                  // the register comes out reflected
        uint64_t xorout = 0xFFFFFFFF;        // XORed into the result
        uint8_t catalogue = 0;               // set by the named models: the table the compiler made; 0 for the program's own

        friend constexpr bool operator==(const crc_model& a, const crc_model& b) noexcept {
            return a.width == b.width && a.poly == b.poly && a.init == b.init && a.refin == b.refin && a.refout == b.refout && a.xorout == b.xorout;
        }

        // The catalogue's models (https://reveng.sourceforge.io/crc-catalogue/)
        static const crc_model crc4_g_704, crc5_usb, crc7_mmc, crc8_smbus, crc8, crc8_maxim_dow, crc8_autosar, crc8_bluetooth,
            crc8_cdma2000, crc8_i_432_1, crc8_sae_j1850, crc8_wcdma, crc8_rohc, crc8_dvb_s2, crc10_atm, crc11_flexray, crc15_can,
            crc16_arc, crc16_modbus, crc16_xmodem, crc16_ibm_3740, crc16_ccitt_false, crc16_kermit, crc16_ccitt, crc16_ibm_sdlc,
            crc16_x_25, crc16_usb, crc16_dnp, crc16_maxim_dow, crc16_genibus, crc16_mcrf4xx, crc16_spi_fujitsu, crc16_umts,
            crc16_dect_r, crc16_t10_dif, crc16_en_13757, crc16_profibus, crc24_openpgp, crc24_ble, crc32_iso_hdlc, crc32_iscsi,
            crc32_bzip2, crc32_mpeg_2, crc32_cksum, crc32_jamcrc, crc32_autosar, crc32_base91_d, crc32_aixm, crc32_xfer,
            crc32_cd_rom_edc, crc64_xz, crc64_ecma_182, crc64_go_iso, crc64_we, crc64_redis, crc64_nvme;
    };
}

namespace sgcl::inline v1::hash::detail {
    SGCL_INLINE_HOT constexpr uint64_t crc_mask(unsigned width) noexcept {
        return width >= 64 ? ~uint64_t(0) : (uint64_t(1) << width) - 1;
    }

    // The low `width` bits of v in reverse order (width 1..64): the word
    // reversed, one instruction where the compiler has it (rbit on arm64),
    // six swaps elsewhere, then shifted down
    SGCL_INLINE_HOT constexpr uint64_t crc_reflect(uint64_t v, unsigned width) noexcept {
#if defined(__has_builtin)
#if __has_builtin(__builtin_bitreverse64)
        return __builtin_bitreverse64(v) >> (64 - width);
#endif
#endif
        v = ((v >> 1) & 0x5555555555555555ull) | ((v & 0x5555555555555555ull) << 1);
        v = ((v >> 2) & 0x3333333333333333ull) | ((v & 0x3333333333333333ull) << 2);
        v = ((v >> 4) & 0x0F0F0F0F0F0F0F0Full) | ((v & 0x0F0F0F0F0F0F0F0Full) << 4);
        v = ((v >> 8) & 0x00FF00FF00FF00FFull) | ((v & 0x00FF00FF00FF00FFull) << 8);
        v = ((v >> 16) & 0x0000FFFF0000FFFFull) | ((v & 0x0000FFFF0000FFFFull) << 16);
        return ((v >> 32) | (v << 32)) >> (64 - width);
    }

    // A table of 256 entries: reflected, the register in its low bits and
    // the polynomial reflected; else the register at the top of the word
    struct CrcByteTable {
        uint64_t t[256];
    };

    constexpr CrcByteTable crc_byte_table(const crc_model& m) noexcept {
        CrcByteTable out {};
        if (m.refin) {
            const uint64_t p = crc_reflect(m.poly, m.width);
            for (unsigned i = 0; i < 256; ++i) {
                uint64_t r = i;
                for (int b = 0; b < 8; ++b) {
                    r = (r >> 1) ^ (p & (uint64_t(0) - (r & 1)));
                }
                out.t[i] = r;
            }
        } else {
            const uint64_t p = m.poly << (64 - m.width);
            for (unsigned i = 0; i < 256; ++i) {
                uint64_t r = uint64_t(i) << 56;
                for (int b = 0; b < 8; ++b) {
                    r = (r << 1) ^ (p & (uint64_t(0) - (r >> 63)));
                }
                out.t[i] = r;
            }
        }
        return out;
    }

    // The register after p[0, n) by a table of 256
    SGCL_INLINE_HOT uint64_t crc_bytes(const uint64_t* t, bool reflected, uint64_t r, const unsigned char* p, size_t n) noexcept {
        if (reflected) {
            for (size_t i = 0; i < n; ++i) {
                r = (r >> 8) ^ t[(r ^ p[i]) & 0xFF];
            }
        } else {
            for (size_t i = 0; i < n; ++i) {
                r = (r << 8) ^ t[(r >> 56) ^ p[i]];
            }
        }
        return r;
    }

    // ... and by a table of 16, four bits at a time
    SGCL_INLINE_HOT uint64_t crc_nibbles(const uint64_t* t, bool reflected, uint64_t r, const unsigned char* p, size_t n) noexcept {
        if (reflected) {
            for (size_t i = 0; i < n; ++i) {
                r = (r >> 4) ^ t[(r ^ p[i]) & 0xF];
                r = (r >> 4) ^ t[(r ^ (p[i] >> 4)) & 0xF];
            }
        } else {
            for (size_t i = 0; i < n; ++i) {
                r = (r << 4) ^ t[(r >> 60) ^ (p[i] >> 4)];
                r = (r << 4) ^ t[(r >> 60) ^ (p[i] & 0xF)];
            }
        }
        return r;
    }

    SGCL_API void crc_nibble_table(const crc_model& m, uint64_t* t) noexcept;

    // The engine of crc32 and crc64 for a reflected model of 32 or 64 bits:
    // slicing by eight, folding where the processor has carry-less
    // multiplication from 32 bytes up (the CRC-32 instructions only know
    // ISO-HDLC's and ISCSI's polynomials: for another one the fold)
    template<uint32_t Poly>
    inline uint64_t crc_engine32(uint64_t r, const unsigned char* p, size_t n) noexcept {
        if constexpr (Poly == 0xEDB88320u || Poly == 0x82F63B78u) {
            return crc_update<uint32_t, Poly>(uint32_t(r), p, n);
        } else {
#if defined(SGCL_HASH_ARM64) || defined(SGCL_HASH_X86)
            if (n >= 32 && crc_fold_ready()) {
                return crc_fold_any(crc_fold_of<Poly>, r, p, n, false);
            }
#endif
            return crc_update_portable<uint32_t, Poly>(uint32_t(r), p, n);
        }
    }

    template<uint64_t Poly>
    inline uint64_t crc_engine64(uint64_t r, const unsigned char* p, size_t n) noexcept {
        return crc_update<uint64_t, Poly>(r, p, n);
    }

    // What the hasher takes of a named model: its table, and the engine of
    // crc32 and crc64 when it has one
    using CrcEngine = uint64_t (*)(uint64_t, const unsigned char*, size_t) noexcept;

    struct CrcNamed {
        crc_model model;
        CrcByteTable table;
        CrcEngine engine;
    };

    // The engine of a reflected model of 32 or 64 bits, by its polynomial
    // reflected; nullptr for the rest
    template<unsigned Width, uint64_t Poly, bool Ref>
    constexpr CrcEngine crc_engine_of() noexcept {
        if constexpr (Ref && Width == 32) {
            return &crc_engine32<uint32_t(crc_reflect(Poly, 32))>;
        } else if constexpr (Ref && Width == 64) {
            return &crc_engine64<crc_reflect(Poly, 64)>;
        } else {
            return nullptr;
        }
    }

    // The catalogue: index 0 is none; model i has catalogue = i
#define SGCL_HASH_CRC_MODEL(id, w, p, i, ri, ro, x) \
    CrcNamed{crc_model{w, p, i, ri, ro, x, id}, crc_byte_table(crc_model{w, p, i, ri, ro, x, id}), crc_engine_of<w, p, ri && ro>()}

    inline constexpr CrcNamed crc_catalogue[] = {
        SGCL_HASH_CRC_MODEL(0, 32, 0x04C11DB7, 0xFFFFFFFF, true, true, 0xFFFFFFFF),   // (none: unused)
        SGCL_HASH_CRC_MODEL(1, 4, 0x3, 0x0, true, true, 0x0),                          // CRC-4/G-704
        SGCL_HASH_CRC_MODEL(2, 5, 0x05, 0x1F, true, true, 0x1F),                       // CRC-5/USB
        SGCL_HASH_CRC_MODEL(3, 7, 0x09, 0x0, false, false, 0x0),                       // CRC-7/MMC
        SGCL_HASH_CRC_MODEL(4, 8, 0x07, 0x00, false, false, 0x00),                     // CRC-8/SMBUS
        SGCL_HASH_CRC_MODEL(5, 8, 0x31, 0x00, true, true, 0x00),                       // CRC-8/MAXIM-DOW
        SGCL_HASH_CRC_MODEL(6, 8, 0x2F, 0xFF, false, false, 0xFF),                     // CRC-8/AUTOSAR
        SGCL_HASH_CRC_MODEL(7, 8, 0xA7, 0x00, true, true, 0x00),                       // CRC-8/BLUETOOTH
        SGCL_HASH_CRC_MODEL(8, 8, 0x9B, 0xFF, false, false, 0x00),                     // CRC-8/CDMA2000
        SGCL_HASH_CRC_MODEL(9, 8, 0x07, 0x00, false, false, 0x55),                     // CRC-8/I-432-1
        SGCL_HASH_CRC_MODEL(10, 8, 0x1D, 0xFF, false, false, 0xFF),                    // CRC-8/SAE-J1850
        SGCL_HASH_CRC_MODEL(11, 8, 0x9B, 0x00, true, true, 0x00),                      // CRC-8/WCDMA
        SGCL_HASH_CRC_MODEL(12, 8, 0x07, 0xFF, true, true, 0x00),                      // CRC-8/ROHC
        SGCL_HASH_CRC_MODEL(13, 8, 0xD5, 0x00, false, false, 0x00),                    // CRC-8/DVB-S2
        SGCL_HASH_CRC_MODEL(14, 10, 0x233, 0x000, false, false, 0x000),                // CRC-10/ATM
        SGCL_HASH_CRC_MODEL(15, 11, 0x385, 0x01A, false, false, 0x000),                // CRC-11/FLEXRAY
        SGCL_HASH_CRC_MODEL(16, 15, 0x4599, 0x0000, false, false, 0x0000),             // CRC-15/CAN
        SGCL_HASH_CRC_MODEL(17, 16, 0x8005, 0x0000, true, true, 0x0000),               // CRC-16/ARC
        SGCL_HASH_CRC_MODEL(18, 16, 0x8005, 0xFFFF, true, true, 0x0000),               // CRC-16/MODBUS
        SGCL_HASH_CRC_MODEL(19, 16, 0x1021, 0x0000, false, false, 0x0000),             // CRC-16/XMODEM
        SGCL_HASH_CRC_MODEL(20, 16, 0x1021, 0xFFFF, false, false, 0x0000),             // CRC-16/IBM-3740
        SGCL_HASH_CRC_MODEL(21, 16, 0x1021, 0x0000, true, true, 0x0000),               // CRC-16/KERMIT
        SGCL_HASH_CRC_MODEL(22, 16, 0x1021, 0xFFFF, true, true, 0xFFFF),               // CRC-16/IBM-SDLC
        SGCL_HASH_CRC_MODEL(23, 16, 0x8005, 0xFFFF, true, true, 0xFFFF),               // CRC-16/USB
        SGCL_HASH_CRC_MODEL(24, 16, 0x3D65, 0x0000, true, true, 0xFFFF),               // CRC-16/DNP
        SGCL_HASH_CRC_MODEL(25, 16, 0x8005, 0x0000, true, true, 0xFFFF),               // CRC-16/MAXIM-DOW
        SGCL_HASH_CRC_MODEL(26, 16, 0x1021, 0xFFFF, false, false, 0xFFFF),             // CRC-16/GENIBUS
        SGCL_HASH_CRC_MODEL(27, 16, 0x1021, 0xFFFF, true, true, 0x0000),               // CRC-16/MCRF4XX
        SGCL_HASH_CRC_MODEL(28, 16, 0x1021, 0x1D0F, false, false, 0x0000),             // CRC-16/SPI-FUJITSU
        SGCL_HASH_CRC_MODEL(29, 16, 0x8005, 0x0000, false, false, 0x0000),             // CRC-16/UMTS
        SGCL_HASH_CRC_MODEL(30, 16, 0x0589, 0x0000, false, false, 0x0001),             // CRC-16/DECT-R
        SGCL_HASH_CRC_MODEL(31, 16, 0x8BB7, 0x0000, false, false, 0x0000),             // CRC-16/T10-DIF
        SGCL_HASH_CRC_MODEL(32, 16, 0x3D65, 0x0000, false, false, 0xFFFF),             // CRC-16/EN-13757
        SGCL_HASH_CRC_MODEL(33, 16, 0x1DCF, 0xFFFF, false, false, 0xFFFF),             // CRC-16/PROFIBUS
        SGCL_HASH_CRC_MODEL(34, 24, 0x864CFB, 0xB704CE, false, false, 0x000000),       // CRC-24/OPENPGP
        SGCL_HASH_CRC_MODEL(35, 24, 0x00065B, 0x555555, true, true, 0x000000),         // CRC-24/BLE
        SGCL_HASH_CRC_MODEL(36, 32, 0x04C11DB7, 0xFFFFFFFF, true, true, 0xFFFFFFFF),   // CRC-32/ISO-HDLC
        SGCL_HASH_CRC_MODEL(37, 32, 0x1EDC6F41, 0xFFFFFFFF, true, true, 0xFFFFFFFF),   // CRC-32/ISCSI
        SGCL_HASH_CRC_MODEL(38, 32, 0x04C11DB7, 0xFFFFFFFF, false, false, 0xFFFFFFFF), // CRC-32/BZIP2
        SGCL_HASH_CRC_MODEL(39, 32, 0x04C11DB7, 0xFFFFFFFF, false, false, 0x00000000), // CRC-32/MPEG-2
        SGCL_HASH_CRC_MODEL(40, 32, 0x04C11DB7, 0x00000000, false, false, 0xFFFFFFFF), // CRC-32/CKSUM
        SGCL_HASH_CRC_MODEL(41, 32, 0x04C11DB7, 0xFFFFFFFF, true, true, 0x00000000),   // CRC-32/JAMCRC
        SGCL_HASH_CRC_MODEL(42, 32, 0xF4ACFB13, 0xFFFFFFFF, true, true, 0xFFFFFFFF),   // CRC-32/AUTOSAR
        SGCL_HASH_CRC_MODEL(43, 32, 0xA833982B, 0xFFFFFFFF, true, true, 0xFFFFFFFF),   // CRC-32/BASE91-D
        SGCL_HASH_CRC_MODEL(44, 32, 0x814141AB, 0x00000000, false, false, 0x00000000), // CRC-32/AIXM
        SGCL_HASH_CRC_MODEL(45, 32, 0x000000AF, 0x00000000, false, false, 0x00000000), // CRC-32/XFER
        SGCL_HASH_CRC_MODEL(46, 32, 0x8001801B, 0x00000000, true, true, 0x00000000),   // CRC-32/CD-ROM-EDC
        SGCL_HASH_CRC_MODEL(47, 64, 0x42F0E1EBA9EA3693, ~uint64_t(0), true, true, ~uint64_t(0)),      // CRC-64/XZ
        SGCL_HASH_CRC_MODEL(48, 64, 0x42F0E1EBA9EA3693, 0, false, false, 0),                          // CRC-64/ECMA-182
        SGCL_HASH_CRC_MODEL(49, 64, 0x000000000000001B, ~uint64_t(0), true, true, ~uint64_t(0)),      // CRC-64/GO-ISO
        SGCL_HASH_CRC_MODEL(50, 64, 0x42F0E1EBA9EA3693, ~uint64_t(0), false, false, ~uint64_t(0)),    // CRC-64/WE
        SGCL_HASH_CRC_MODEL(51, 64, 0xAD93D23594C935A9, 0, true, true, 0),                            // CRC-64/REDIS
        SGCL_HASH_CRC_MODEL(52, 64, 0xAD93D23594C93659, ~uint64_t(0), true, true, ~uint64_t(0)),      // CRC-64/NVME
    };
#undef SGCL_HASH_CRC_MODEL
}

namespace sgcl::inline v1::hash::detail {
    // The register after p[0, n) of a named model without crc32's or
    // crc64's engine: folding from 8 bytes where the processor has
    // carry-less multiplication (crc_fold.h; a model whose bytes go in most
    // significant bit first through its bits reversed), the table of 256
    // below that and elsewhere. 2026-10-14, M2: 8 bytes 19.7 -> 12.6 ns,
    // 64 bytes 157 -> 14.5, 4 KB 0.41 -> 36 GB/s
    // (the folding constants of the catalogue live in src/hash/crc.cpp,
    // computed there once, not in every program's translation unit)
    SGCL_API uint64_t crc_named_fold(const crc_model& m, uint64_t r, const unsigned char* p, size_t n) noexcept;

    SGCL_INLINE_HOT uint64_t crc_named_update(const CrcNamed& m, uint64_t r, const unsigned char* p, size_t n) noexcept {
#if defined(SGCL_HASH_ARM64) || defined(SGCL_HASH_X86)
        if (n >= 8 && crc_fold_ready()) {
            return crc_named_fold(m.model, r, p, n);
        }
#endif
        return crc_bytes(m.table.t, m.model.refin, r, p, n);
    }
}

namespace sgcl::inline v1::hash {
    inline constexpr crc_model crc_model::crc4_g_704 = detail::crc_catalogue[1].model;
    inline constexpr crc_model crc_model::crc5_usb = detail::crc_catalogue[2].model;
    inline constexpr crc_model crc_model::crc7_mmc = detail::crc_catalogue[3].model;
    inline constexpr crc_model crc_model::crc8_smbus = detail::crc_catalogue[4].model;
    inline constexpr crc_model crc_model::crc8 = detail::crc_catalogue[4].model;
    inline constexpr crc_model crc_model::crc8_maxim_dow = detail::crc_catalogue[5].model;
    inline constexpr crc_model crc_model::crc8_autosar = detail::crc_catalogue[6].model;
    inline constexpr crc_model crc_model::crc8_bluetooth = detail::crc_catalogue[7].model;
    inline constexpr crc_model crc_model::crc8_cdma2000 = detail::crc_catalogue[8].model;
    inline constexpr crc_model crc_model::crc8_i_432_1 = detail::crc_catalogue[9].model;
    inline constexpr crc_model crc_model::crc8_sae_j1850 = detail::crc_catalogue[10].model;
    inline constexpr crc_model crc_model::crc8_wcdma = detail::crc_catalogue[11].model;
    inline constexpr crc_model crc_model::crc8_rohc = detail::crc_catalogue[12].model;
    inline constexpr crc_model crc_model::crc8_dvb_s2 = detail::crc_catalogue[13].model;
    inline constexpr crc_model crc_model::crc10_atm = detail::crc_catalogue[14].model;
    inline constexpr crc_model crc_model::crc11_flexray = detail::crc_catalogue[15].model;
    inline constexpr crc_model crc_model::crc15_can = detail::crc_catalogue[16].model;
    inline constexpr crc_model crc_model::crc16_arc = detail::crc_catalogue[17].model;
    inline constexpr crc_model crc_model::crc16_modbus = detail::crc_catalogue[18].model;
    inline constexpr crc_model crc_model::crc16_xmodem = detail::crc_catalogue[19].model;
    inline constexpr crc_model crc_model::crc16_ibm_3740 = detail::crc_catalogue[20].model;
    inline constexpr crc_model crc_model::crc16_ccitt_false = detail::crc_catalogue[20].model;
    inline constexpr crc_model crc_model::crc16_kermit = detail::crc_catalogue[21].model;
    inline constexpr crc_model crc_model::crc16_ccitt = detail::crc_catalogue[21].model;
    inline constexpr crc_model crc_model::crc16_ibm_sdlc = detail::crc_catalogue[22].model;
    inline constexpr crc_model crc_model::crc16_x_25 = detail::crc_catalogue[22].model;
    inline constexpr crc_model crc_model::crc16_usb = detail::crc_catalogue[23].model;
    inline constexpr crc_model crc_model::crc16_dnp = detail::crc_catalogue[24].model;
    inline constexpr crc_model crc_model::crc16_maxim_dow = detail::crc_catalogue[25].model;
    inline constexpr crc_model crc_model::crc16_genibus = detail::crc_catalogue[26].model;
    inline constexpr crc_model crc_model::crc16_mcrf4xx = detail::crc_catalogue[27].model;
    inline constexpr crc_model crc_model::crc16_spi_fujitsu = detail::crc_catalogue[28].model;
    inline constexpr crc_model crc_model::crc16_umts = detail::crc_catalogue[29].model;
    inline constexpr crc_model crc_model::crc16_dect_r = detail::crc_catalogue[30].model;
    inline constexpr crc_model crc_model::crc16_t10_dif = detail::crc_catalogue[31].model;
    inline constexpr crc_model crc_model::crc16_en_13757 = detail::crc_catalogue[32].model;
    inline constexpr crc_model crc_model::crc16_profibus = detail::crc_catalogue[33].model;
    inline constexpr crc_model crc_model::crc24_openpgp = detail::crc_catalogue[34].model;
    inline constexpr crc_model crc_model::crc24_ble = detail::crc_catalogue[35].model;
    inline constexpr crc_model crc_model::crc32_iso_hdlc = detail::crc_catalogue[36].model;
    inline constexpr crc_model crc_model::crc32_iscsi = detail::crc_catalogue[37].model;
    inline constexpr crc_model crc_model::crc32_bzip2 = detail::crc_catalogue[38].model;
    inline constexpr crc_model crc_model::crc32_mpeg_2 = detail::crc_catalogue[39].model;
    inline constexpr crc_model crc_model::crc32_cksum = detail::crc_catalogue[40].model;
    inline constexpr crc_model crc_model::crc32_jamcrc = detail::crc_catalogue[41].model;
    inline constexpr crc_model crc_model::crc32_autosar = detail::crc_catalogue[42].model;
    inline constexpr crc_model crc_model::crc32_base91_d = detail::crc_catalogue[43].model;
    inline constexpr crc_model crc_model::crc32_aixm = detail::crc_catalogue[44].model;
    inline constexpr crc_model crc_model::crc32_xfer = detail::crc_catalogue[45].model;
    inline constexpr crc_model crc_model::crc32_cd_rom_edc = detail::crc_catalogue[46].model;
    inline constexpr crc_model crc_model::crc64_xz = detail::crc_catalogue[47].model;
    inline constexpr crc_model crc_model::crc64_ecma_182 = detail::crc_catalogue[48].model;
    inline constexpr crc_model crc_model::crc64_go_iso = detail::crc_catalogue[49].model;
    inline constexpr crc_model crc_model::crc64_we = detail::crc_catalogue[50].model;
    inline constexpr crc_model crc_model::crc64_redis = detail::crc_catalogue[51].model;
    inline constexpr crc_model crc_model::crc64_nvme = detail::crc_catalogue[52].model;

    // A CRC of any model, a hasher of the module's shape: the value is the
    // CRC in the low `width` bits of a uint64_t
    class crc : public mixin::hasher<crc> {
        friend class mixin::hasher<crc>;

    public:
        using families = sgcl::families<hash::family::hasher>;
        using hasher::update;

        static constexpr size_t digest_size = 8;   // the value in eight bytes; a CRC of w bits is the last (w + 7) / 8
        static constexpr size_t block_size = 1;

        // A model out of its range (a width of 0 or past 64, a polynomial,
        // a start or a final XOR wider than the width, an even polynomial,
        // which no CRC has) is the program's mistake: std::invalid_argument
        SGCL_API explicit crc(const crc_model& m);

        SGCL_INLINE_HOT void update(span<const byte> data) noexcept {
            const unsigned char* p = detail::bytes(data.data());
            const size_t n = data.size();
            if (_named) {
                if (_named->engine) {
                    _register = _named->engine(_register, p, n);
                } else {
                    _register = detail::crc_named_update(*_named, _register, p, n);
                }
            } else {
                _register = detail::crc_nibbles(_nibbles, _model.refin, _register, p, n);
            }
        }

        // The CRC, in the low `width` bits
        SGCL_INLINE_HOT uint64_t value() const noexcept {
            const unsigned w = _model.width;
            uint64_t v;
            if (_model.refin) {
                v = _model.refout ? _register : detail::crc_reflect(_register, w);
            } else {
                v = _register >> (64 - w);
                if (_model.refout) {
                    v = detail::crc_reflect(v, w);
                }
            }
            return (v ^ _model.xorout) & detail::crc_mask(w);
        }

        // The value in eight bytes, the most significant first
        SGCL_INLINE_HOT array<byte, 8> digest() const noexcept {
            return detail::big_endian<8>(value());
        }

        // As new: the model's start
        SGCL_INLINE_HOT void reset() noexcept {
            _register = _model.refin ? detail::crc_reflect(_model.init, _model.width) : _model.init << (64 - _model.width);
        }

        SGCL_INLINE_HOT const crc_model& model() const noexcept {
            return _model;
        }

    private:
        SGCL_INLINE_HOT static uint64_t _of(span<const byte> data, const crc_model& m) {
            crc h(m);
            h.update(data);
            return h.value();
        }

        crc_model _model;
        const detail::CrcNamed* _named = nullptr;
        uint64_t _register = 0;
        uint64_t _nibbles[16] = {};   // a model of the program's own
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
#include <cstddef>
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::hash::crc_model) == 48);
    static_assert(alignof(sgcl::hash::crc_model) == 8);
    static_assert(offsetof(sgcl::hash::crc_model, width) == 0);
    static_assert(offsetof(sgcl::hash::crc_model, poly) == 8);
    static_assert(offsetof(sgcl::hash::crc_model, init) == 16);
    static_assert(offsetof(sgcl::hash::crc_model, refin) == 24);
    static_assert(offsetof(sgcl::hash::crc_model, refout) == 25);
    static_assert(offsetof(sgcl::hash::crc_model, xorout) == 32);
    static_assert(offsetof(sgcl::hash::crc_model, catalogue) == 40);
    static_assert(sizeof(sgcl::hash::crc) == 192);
    static_assert(alignof(sgcl::hash::crc) == 8);
}
#pragma GCC diagnostic pop
#endif
// ABI layout end
