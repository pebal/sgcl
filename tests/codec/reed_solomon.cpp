//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// codec: the Reed–Solomon decoder every reader of symbols shares
// (detail/gf_rs.h). Each field the symbologies use — QR's GF(256) of 0x11D
// from a^0, Data Matrix's GF(256) of 0x12D from a^1, Aztec's GF(16) to
// GF(4096), PDF417's GF(929) of 3 — held to the writers' own check words:
// a message encoded by the writer's code, then errors and erasures thrown in
// at random up to the capacity (2 errors + erasures <= checks) must come
// back exact; past it the decoder must refuse or return a codeword (never
// claim success on a word whose syndromes are not zero).
#include <src/codec/detail/aztec.h>
#include <src/codec/detail/gf_rs.h>
#include <src/codec/detail/pdf417.h>
#include <src/codec/detail/qr_encoder.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <random>
#include <vector>

using namespace sgcl::codec::detail;

namespace {
    // A field and how its writer makes check words of a message
    struct Code {
        const char* name;
        unsigned symbols;   // the field's elements
        unsigned first;     // the generator's first root's power
        std::vector<unsigned> (*check)(const std::vector<unsigned>& data, size_t n);
    };

    std::vector<unsigned> qr_check(const std::vector<unsigned>& data, size_t n) {
        std::vector<uint8_t> d(data.begin(), data.end()), e(n);
        qr_rs_remainder(d.data(), d.size(), qr_rs_generator(int(n)), e.data());
        return std::vector<unsigned>(e.begin(), e.end());
    }

    std::vector<unsigned> dm_check(const std::vector<unsigned>& data, size_t n) {
        return GaloisField(8, 0x12D).check(data, n);
    }

    template<int Bits>
    std::vector<unsigned> aztec_check(const std::vector<unsigned>& data, size_t n) {
        return GaloisField(Bits, aztec::field_polynomial(Bits)).check(data, n);
    }

    std::vector<unsigned> pdf_check(const std::vector<unsigned>& data, size_t n) {
        return pdf417::check(data, n);
    }

    template<class Field>
    void exercise(const Field& f, const Code& c, size_t length, size_t checks, std::mt19937& rng) {
        std::uniform_int_distribution<unsigned> value(0, c.symbols - 1);
        std::vector<unsigned> data(length - checks);
        for (auto& v : data) {
            v = value(rng);
        }
        std::vector<unsigned> word = data;
        const std::vector<unsigned> ec = c.check(data, checks);
        word.insert(word.end(), ec.begin(), ec.end());
        // an untouched word: nothing changed
        {
            std::vector<unsigned> w = word;
            ASSERT_EQ(rs_correct(f, w, checks, c.first, {}, checks), 0) << c.name;
            ASSERT_EQ(w, word);
        }
        // errors and erasures within the capacity
        for (int trial = 0; trial < 20; ++trial) {
            std::vector<size_t> pos(length);
            for (size_t i = 0; i < length; ++i) {
                pos[i] = i;
            }
            std::shuffle(pos.begin(), pos.end(), rng);
            const size_t erasures = std::uniform_int_distribution<size_t>(0, checks)(rng);
            const size_t errors = std::uniform_int_distribution<size_t>(0, (checks - erasures) / 2)(rng);
            std::vector<unsigned> w = word;
            std::vector<size_t> erased(pos.begin(), pos.begin() + ptrdiff_t(erasures));
            for (size_t i = 0; i < erasures + errors; ++i) {
                w[pos[i]] = (w[pos[i]] + 1 + value(rng) % (c.symbols - 1)) % c.symbols;
            }
            const int fixed = rs_correct(f, w, checks, c.first, erased, checks);
            ASSERT_GE(fixed, 0) << c.name << " length " << length << " checks " << checks << " erasures " << erasures << " errors " << errors;
            ASSERT_EQ(w, word) << c.name;
        }
        // past the capacity: refused, or a word of zero syndromes
        for (int trial = 0; trial < 10; ++trial) {
            std::vector<unsigned> w = word;
            for (size_t i = 0; i < checks / 2 + 2 && i < length; ++i) {
                const size_t at = std::uniform_int_distribution<size_t>(0, length - 1)(rng);
                w[at] = value(rng);
            }
            std::vector<unsigned> copy = w;
            const int fixed = rs_correct(f, w, checks, c.first, {}, checks);
            if (fixed >= 0) {
                std::vector<unsigned> again = w;
                EXPECT_EQ(rs_correct(f, again, checks, c.first, {}, checks), 0) << c.name << ": a success that is no codeword";
            } else {
                EXPECT_EQ(w, copy) << c.name << ": a refusal that changed the word";
            }
        }
    }
}

TEST(CodecReedSolomon, QrField) {
    std::mt19937 rng(1);
    const Code c{"QR GF(256)/0x11D", 256, 0, qr_check};
    for (size_t checks : {7u, 10u, 18u, 30u}) {
        for (size_t length : {checks + 1, checks + 19, size_t(150)}) {
            exercise(gf_qr(), c, length, checks, rng);
        }
    }
}

TEST(CodecReedSolomon, DataMatrixField) {
    std::mt19937 rng(2);
    const Code c{"Data Matrix GF(256)/0x12D", 256, 1, dm_check};
    for (size_t checks : {5u, 7u, 28u, 62u, 68u}) {
        for (size_t length : {checks + 3, size_t(220), size_t(255)}) {
            exercise(gf_datamatrix(), c, length, checks, rng);
        }
    }
}

TEST(CodecReedSolomon, AztecFields) {
    std::mt19937 rng(3);
    exercise(gf_aztec(4), Code{"Aztec GF(16)", 16, 1, aztec_check<4>}, 7, 5, rng);
    exercise(gf_aztec(4), Code{"Aztec GF(16)", 16, 1, aztec_check<4>}, 10, 6, rng);
    exercise(gf_aztec(6), Code{"Aztec GF(64)", 64, 1, aztec_check<6>}, 40, 12, rng);
    exercise(gf_aztec(8), Code{"Aztec GF(256)", 256, 1, aztec_check<8>}, 200, 50, rng);
    exercise(gf_aztec(10), Code{"Aztec GF(1024)", 1024, 1, aztec_check<10>}, 600, 140, rng);
    exercise(gf_aztec(12), Code{"Aztec GF(4096)", 4096, 1, aztec_check<12>}, 1400, 300, rng);
}

TEST(CodecReedSolomon, Pdf417Field) {
    std::mt19937 rng(4);
    const Code c{"PDF417 GF(929)", 929, 1, pdf_check};
    for (size_t checks : {2u, 8u, 64u, 512u}) {
        for (size_t length : {checks + 3, size_t(checks + 100), size_t(928)}) {
            if (length <= 928) {
                exercise(gf_pdf417(), c, length, checks, rng);
            }
        }
    }
}

TEST(CodecReedSolomon, Boundaries) {
    std::vector<unsigned> w = {1, 2, 3};
    // no check words: nothing to correct, nothing changed
    EXPECT_EQ(rs_correct(gf_qr(), w, 0, 0, {}, 0), 0);
    // more checks than words, or a block longer than the field: refused
    EXPECT_EQ(rs_correct(gf_qr(), w, 4, 0, {}, 4), -1);
    std::vector<unsigned> long_block(256, 0);
    long_block[0] = 1;
    EXPECT_EQ(rs_correct(gf_qr(), long_block, 10, 0, {}, 10), -1);
    // an erasure past the block, more erasures than allowed
    std::vector<unsigned> word = {5, 6};
    const auto ec = qr_check(word, 4);
    word.insert(word.end(), ec.begin(), ec.end());
    std::vector<unsigned> bad = word;
    bad[0] ^= 1;
    EXPECT_EQ(rs_correct(gf_qr(), bad, 4, 0, {9}, 4), -1);
    bad = word;
    bad[0] ^= 1;
    EXPECT_EQ(rs_correct(gf_qr(), bad, 4, 0, {0, 1, 2, 3, 4}, 4), -1);
    // a limit below the checks (what a symbology keeps for detection) refuses past it
    bad = word;
    bad[0] ^= 1;
    bad[1] ^= 1;
    EXPECT_EQ(rs_correct(gf_qr(), bad, 4, 0, {}, 2), -1);
    bad = word;
    bad[0] ^= 1;
    EXPECT_EQ(rs_correct(gf_qr(), bad, 4, 0, {}, 2), 1);
    EXPECT_EQ(bad, word);
}
