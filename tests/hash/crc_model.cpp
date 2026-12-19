//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// hash::crc of the Rocksoft model: every named model's check value from the
// CRC catalogue (the CRC of "123456789"), and every one against a reference
// written here a bit at a time from the model's definition (Williams'
// "Painless Guide", section 15) over the four patterns, whole and in
// pieces; the named path (the compiler's table, the crc32/crc64 engine for
// the reflected 32- and 64-bit models, folding from 128 bytes) against the
// path of a model of one's own (a table of 16); the module's crc32,
// crc32c, crc64 and crc64_iso, which are four of the models; the models
// out of range; digest, reset, model().
#include <tests/hash/common.h>

#include <random>
#include <stdexcept>

namespace {
    using namespace hash_test;
    using hash::crc;
    using hash::crc_model;

    // The definition: the register shifted a bit at a time, the message's
    // bits in (reflected per byte when refin), the result reflected when
    // refout, XORed with xorout
    uint64_t reference(const crc_model& m, const unsigned char* p, size_t n) {
        const uint64_t top = uint64_t(1) << (m.width - 1);
        const uint64_t mask = m.width == 64 ? ~uint64_t(0) : (uint64_t(1) << m.width) - 1;
        uint64_t r = m.init;
        for (size_t i = 0; i < n; ++i) {
            uint8_t b = p[i];
            for (int k = 0; k < 8; ++k) {
                const int bit = m.refin ? (b >> k) & 1 : (b >> (7 - k)) & 1;
                const bool out = (r & top) != 0;
                r = (r << 1) & mask;
                if (out != bool(bit)) {
                    r ^= m.poly;
                }
            }
        }
        if (m.refout) {
            uint64_t v = 0;
            for (unsigned i = 0; i < m.width; ++i) {
                v = v << 1 | ((r >> i) & 1);
            }
            r = v;
        }
        return (r ^ m.xorout) & mask;
    }

    struct Named {
        const char* name;
        const crc_model& model;
        uint64_t check;
    };

    // The catalogue's check values
    const Named named[] = {
        {"CRC-4/G-704", crc_model::crc4_g_704, 0x7},
        {"CRC-5/USB", crc_model::crc5_usb, 0x19},
        {"CRC-7/MMC", crc_model::crc7_mmc, 0x75},
        {"CRC-8/SMBUS", crc_model::crc8_smbus, 0xF4},
        {"CRC-8", crc_model::crc8, 0xF4},
        {"CRC-8/MAXIM-DOW", crc_model::crc8_maxim_dow, 0xA1},
        {"CRC-8/AUTOSAR", crc_model::crc8_autosar, 0xDF},
        {"CRC-8/BLUETOOTH", crc_model::crc8_bluetooth, 0x26},
        {"CRC-8/CDMA2000", crc_model::crc8_cdma2000, 0xDA},
        {"CRC-8/I-432-1", crc_model::crc8_i_432_1, 0xA1},
        {"CRC-8/SAE-J1850", crc_model::crc8_sae_j1850, 0x4B},
        {"CRC-8/WCDMA", crc_model::crc8_wcdma, 0x25},
        {"CRC-8/ROHC", crc_model::crc8_rohc, 0xD0},
        {"CRC-8/DVB-S2", crc_model::crc8_dvb_s2, 0xBC},
        {"CRC-10/ATM", crc_model::crc10_atm, 0x199},
        {"CRC-11/FLEXRAY", crc_model::crc11_flexray, 0x5A3},
        {"CRC-15/CAN", crc_model::crc15_can, 0x059E},
        {"CRC-16/ARC", crc_model::crc16_arc, 0xBB3D},
        {"CRC-16/MODBUS", crc_model::crc16_modbus, 0x4B37},
        {"CRC-16/XMODEM", crc_model::crc16_xmodem, 0x31C3},
        {"CRC-16/IBM-3740", crc_model::crc16_ibm_3740, 0x29B1},
        {"CRC-16/CCITT-FALSE", crc_model::crc16_ccitt_false, 0x29B1},
        {"CRC-16/KERMIT", crc_model::crc16_kermit, 0x2189},
        {"CRC-16/CCITT", crc_model::crc16_ccitt, 0x2189},
        {"CRC-16/IBM-SDLC", crc_model::crc16_ibm_sdlc, 0x906E},
        {"CRC-16/X-25", crc_model::crc16_x_25, 0x906E},
        {"CRC-16/USB", crc_model::crc16_usb, 0xB4C8},
        {"CRC-16/DNP", crc_model::crc16_dnp, 0xEA82},
        {"CRC-16/MAXIM-DOW", crc_model::crc16_maxim_dow, 0x44C2},
        {"CRC-16/GENIBUS", crc_model::crc16_genibus, 0xD64E},
        {"CRC-16/MCRF4XX", crc_model::crc16_mcrf4xx, 0x6F91},
        {"CRC-16/SPI-FUJITSU", crc_model::crc16_spi_fujitsu, 0xE5CC},
        {"CRC-16/UMTS", crc_model::crc16_umts, 0xFEE8},
        {"CRC-16/DECT-R", crc_model::crc16_dect_r, 0x007E},
        {"CRC-16/T10-DIF", crc_model::crc16_t10_dif, 0xD0DB},
        {"CRC-16/EN-13757", crc_model::crc16_en_13757, 0xC2B7},
        {"CRC-16/PROFIBUS", crc_model::crc16_profibus, 0xA819},
        {"CRC-24/OPENPGP", crc_model::crc24_openpgp, 0x21CF02},
        {"CRC-24/BLE", crc_model::crc24_ble, 0xC25A56},
        {"CRC-32/ISO-HDLC", crc_model::crc32_iso_hdlc, 0xCBF43926},
        {"CRC-32/ISCSI", crc_model::crc32_iscsi, 0xE3069283},
        {"CRC-32/BZIP2", crc_model::crc32_bzip2, 0xFC891918},
        {"CRC-32/MPEG-2", crc_model::crc32_mpeg_2, 0x0376E6E7},
        {"CRC-32/CKSUM", crc_model::crc32_cksum, 0x765E7680},
        {"CRC-32/JAMCRC", crc_model::crc32_jamcrc, 0x340BC6D9},
        {"CRC-32/AUTOSAR", crc_model::crc32_autosar, 0x1697D06A},
        {"CRC-32/BASE91-D", crc_model::crc32_base91_d, 0x87315576},
        {"CRC-32/AIXM", crc_model::crc32_aixm, 0x3010BF7F},
        {"CRC-32/XFER", crc_model::crc32_xfer, 0xBD0BE338},
        {"CRC-32/CD-ROM-EDC", crc_model::crc32_cd_rom_edc, 0x6EC2EDC4},
        {"CRC-64/XZ", crc_model::crc64_xz, 0x995DC9BBDF1939FAull},
        {"CRC-64/ECMA-182", crc_model::crc64_ecma_182, 0x6C40DF5F0B497347ull},
        {"CRC-64/GO-ISO", crc_model::crc64_go_iso, 0xB90956C775A41001ull},
        {"CRC-64/WE", crc_model::crc64_we, 0x62EC59E3F1A4F00Aull},
        {"CRC-64/REDIS", crc_model::crc64_redis, 0xE9C6D914C4B8D9CAull},
        {"CRC-64/NVME", crc_model::crc64_nvme, 0xAE8B14860A799888ull},
    };

    // The model with the catalogue's index taken away: the path of a model of one's own
    crc_model own(crc_model m) {
        m.catalogue = 0;
        return m;
    }

    uint64_t in_pieces(const crc_model& m, const unsigned char* p, size_t n, size_t piece) {
        crc h(m);
        for (size_t at = 0; at < n; at += piece) {
            h.update(bytes(p + at, std::min(piece, n - at)));
        }
        return h.value();
    }
}

TEST(Hash_CrcModel, CatalogueCheckValues) {
    const char* check = "123456789";
    const auto* p = reinterpret_cast<const unsigned char*>(check);
    for (const auto& c : named) {
        EXPECT_NE(c.model.catalogue, 0) << c.name;
        EXPECT_EQ(text(crc::of(bytes(p, 9), c.model)), text(c.check)) << c.name;
        EXPECT_EQ(text(crc::of(bytes(p, 9), own(c.model))), text(c.check)) << c.name << " (own)";
        EXPECT_EQ(text(reference(c.model, p, 9)), text(c.check)) << c.name << " (reference)";
        EXPECT_EQ(crc::of(check, c.model), c.check) << c.name << " (text)";
    }
}

// Every model over the four patterns at lengths about the paths' edges (a
// byte, a word of slicing, 128 bytes of folding, 4 KB), whole and in pieces,
// on the named path and the program's own, against the reference
TEST(Hash_CrcModel, AgainstTheReference) {
    for (const auto& c : named) {
        for (int kind = 0; kind < 4; ++kind) {
            for (size_t n : {0, 1, 7, 8, 15, 16, 63, 127, 128, 129, 255, 256, 1000, 4096}) {
                auto data = pattern(kind, n);
                const uint64_t want = reference(c.model, data.data(), n);
                ASSERT_EQ(text(crc::of(bytes(data), c.model)), text(want)) << c.name << " " << kind << " " << n;
                ASSERT_EQ(text(crc::of(bytes(data), own(c.model))), text(want)) << c.name << " own " << kind << " " << n;
                for (size_t piece : {1, 3, 8, 100}) {
                    ASSERT_EQ(in_pieces(c.model, data.data(), n, piece), want) << c.name << " " << n << " / " << piece;
                }
            }
        }
    }
}

// The named models on the folding path (8 bytes and more where the
// processor multiplies without carries; crc32's and crc64's engine from 32):
// every length to 300, so that each tail of a 16-byte block (0..15 after
// the folds), the short block, the one-lane and four-lane loops are met,
// at unaligned starts and from a register mid-stream
TEST(Hash_CrcModel, EveryLengthAgainstTheReference) {
    std::mt19937_64 rng(13);
    auto data = pattern(0, 400);
    for (const auto& c : named) {
        for (size_t n = 0; n <= 300; ++n) {
            const unsigned char* p = data.data() + rng() % 64;
            const uint64_t want = reference(c.model, p, n);
            ASSERT_EQ(text(crc::of(bytes(p, n), c.model)), text(want)) << c.name << " " << n;
            const size_t cut = n ? size_t(rng() % n) : 0;
            crc h(c.model);
            h.update(bytes(p, cut));
            h.update(bytes(p + cut, n - cut));
            ASSERT_EQ(text(h.value()), text(want)) << c.name << " " << n << " cut " << cut;
        }
    }
}

// Models of one's own: random parameters of every width, both bit orders
TEST(Hash_CrcModel, RandomModels) {
    std::mt19937_64 rng(7);
    auto data = pattern(0, 3000);
    for (int i = 0; i < 300; ++i) {
        crc_model m;
        m.width = 1 + unsigned(rng() % 64);
        const uint64_t mask = m.width == 64 ? ~uint64_t(0) : (uint64_t(1) << m.width) - 1;
        m.poly = (rng() & mask) | 1;
        m.init = rng() & mask;
        m.xorout = rng() & mask;
        m.refin = rng() & 1;
        m.refout = rng() & 1;
        const size_t n = size_t(rng() % data.size());
        EXPECT_EQ(text(crc::of(bytes(data.data(), n), m)), text(reference(m, data.data(), n))) << m.width << " " << n;
    }
}

// Four of the models are the module's crc32, crc32c, crc64 and crc64_iso
TEST(Hash_CrcModel, TheModuleCrcs) {
    for (size_t n : {0, 5, 64, 127, 128, 1000, 100000}) {
        auto data = pattern(0, n);
        EXPECT_EQ(crc::of(bytes(data), crc_model::crc32_iso_hdlc), hash::crc32::of(bytes(data))) << n;
        EXPECT_EQ(crc::of(bytes(data), crc_model::crc32_iscsi), hash::crc32c::of(bytes(data))) << n;
        EXPECT_EQ(crc::of(bytes(data), crc_model::crc64_xz), hash::crc64::of(bytes(data))) << n;
        EXPECT_EQ(crc::of(bytes(data), crc_model::crc64_go_iso), hash::crc64_iso::of(bytes(data))) << n;
    }
}

// What the constructor refuses; a wrong catalogue index is not trusted
TEST(Hash_CrcModel, ModelsOutOfRange) {
    EXPECT_THROW(crc(crc_model{.width = 0}), std::invalid_argument);
    EXPECT_THROW(crc(crc_model{.width = 65}), std::invalid_argument);
    EXPECT_THROW(crc(crc_model{.width = 8, .poly = 0x107, .init = 0, .xorout = 0}), std::invalid_argument);    // poly past the width
    EXPECT_THROW(crc(crc_model{.width = 8, .poly = 0x07, .init = 0x100, .xorout = 0}), std::invalid_argument); // init past the width
    EXPECT_THROW(crc(crc_model{.width = 8, .poly = 0x07, .init = 0, .xorout = 0x1FF}), std::invalid_argument); // xorout past the width
    EXPECT_THROW(crc(crc_model{.width = 8, .poly = 0x06, .init = 0, .xorout = 0}), std::invalid_argument);     // even
    EXPECT_THROW((void)crc::of("x", crc_model{.width = 70}), std::invalid_argument);
    // the index of CRC-16/MODBUS on the parameters of CRC-16/XMODEM: XMODEM computed
    crc_model lie = crc_model::crc16_xmodem;
    lie.catalogue = crc_model::crc16_modbus.catalogue;
    crc h(lie);
    EXPECT_EQ(h.model().catalogue, 0);
    EXPECT_EQ(crc::of("123456789", lie), 0x31C3u);
    crc_model past = crc_model::crc8;
    past.catalogue = 250;
    EXPECT_EQ(crc::of("123456789", past), 0xF4u);
    // equality is the six parameters
    EXPECT_TRUE(crc_model::crc16_x_25 == crc_model::crc16_ibm_sdlc);
    EXPECT_TRUE(own(crc_model::crc16_arc) == crc_model::crc16_arc);
    EXPECT_FALSE(crc_model::crc16_arc == crc_model::crc16_modbus);
}

// value() ends nothing, digest() is the value in eight big-endian bytes,
// reset() starts again, a copy branches, model() is the model
TEST(Hash_CrcModel, TheHasher) {
    static_assert(crc::digest_size == 8 && crc::block_size == 1);
    static_assert(std::is_trivially_copyable_v<crc>);
    static_assert(sgcl::req::declares<crc, hash::family::hasher>);
    crc h(crc_model::crc24_openpgp);
    h.update("1234");
    crc branch = h;
    h.update("56789");
    EXPECT_EQ(h.value(), 0x21CF02u);
    EXPECT_EQ(h.value(), 0x21CF02u);
    auto d = h.digest();
    EXPECT_EQ(text(d), "000000000021cf02");
    branch.update("5");
    EXPECT_EQ(branch.value(), crc::of("12345", crc_model::crc24_openpgp));
    h.reset();
    EXPECT_EQ(h.value(), crc::of("", crc_model::crc24_openpgp));
    EXPECT_TRUE(h.model() == crc_model::crc24_openpgp);
    // the default model: CRC-32/ISO-HDLC's parameters, the program's own path
    crc def{crc_model{}};
    def.update("123456789");
    EXPECT_EQ(def.value(), 0xCBF43926u);
    EXPECT_EQ(def.model().catalogue, 0);
}
