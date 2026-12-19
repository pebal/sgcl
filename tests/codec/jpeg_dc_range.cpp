//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// codec: the DC predictor of the JPEG decoder past the range of int
// (audit 2026-10-09 codec-a 12). The DC differences of category 15 are
// summed block after block; a file of gray blocks each of the largest
// difference passes int after 65 539 of them, and a progressive DC scan
// with the point transform Al = 13 passes it at the shift after 9. Both
// were signed overflow (undefined; UBSan with signed-integer-overflow and
// shift traps on the old code). Now: a sequential file adds in unsigned
// (the same coefficients, as libjpeg-turbo lets it wrap), a progressive
// one is corrupt when the sum leaves int (libjpeg-turbo's
// JERR_BAD_DCT_COEF) and shifts in unsigned. The files are written here:
// one DC code of one bit for category 15 (and one AC code for EOB).
#include <tests/codec/common.h>

#include <string>

using namespace sgcl;
using namespace codec_test;

namespace {
    // Bits into entropy-coded bytes, most significant first, 0xFF stuffed
    // with 0x00, the last byte padded with ones
    struct bit_writer {
        std::string out;
        unsigned byte = 0;
        int count = 0;

        void put(unsigned bits, int n) {
            for (int i = n - 1; i >= 0; --i) {
                byte = byte << 1 | ((bits >> i) & 1);
                if (++count == 8) {
                    out += char(byte);
                    if (byte == 0xFF) {
                        out += char(0);
                    }
                    byte = 0;
                    count = 0;
                }
            }
        }

        std::string end() {
            while (count) {
                put(1, 1);
            }
            return out;
        }
    };

    std::string be16(unsigned v) {
        return std::string{char(v >> 8), char(v & 0xFF)};
    }

    // A gray JPEG of w x h pixels (multiples of 8) whose blocks each carry
    // the DC difference `diff` (+32767 or -32767, category 15). Sequential:
    // every block's AC an EOB. Progressive: the DC first scan alone, with
    // the point transform al
    std::string dc_file(unsigned w, unsigned h, bool progressive, int diff, unsigned al = 0) {
        std::string f("\xFF\xD8", 2);
        f += std::string("\xFF\xDB", 2) + be16(67) + std::string(1, '\0') + std::string(64, '\x01');
        f += std::string("\xFF", 1) + char(progressive ? 0xC2 : 0xC0) + be16(11) + char(8) + be16(h) + be16(w) + char(1) + char(1) + char(0x11) + char(0);
        auto dht = [](unsigned class_and_id, unsigned symbol) {
            std::string counts(16, '\0');
            counts[0] = 1;   // one code of one bit: "0"
            return std::string("\xFF\xC4", 2) + be16(20) + char(class_and_id) + counts + char(symbol);
        };
        f += dht(0x00, 15);
        if (!progressive) {
            f += dht(0x10, 0x00);   // EOB
        }
        f += std::string("\xFF\xDA", 2) + be16(8) + char(1) + char(1) + char(0x00) + char(0) + char(progressive ? 0 : 63) + char(progressive ? al : 0);
        bit_writer b;
        const unsigned bits = diff > 0 ? 0x7FFFu : 0u;   // EXTEND: 15 ones +32767, 15 zeros -32767
        for (unsigned i = 0, n = (w / 8) * (h / 8); i < n; ++i) {
            b.put(0, 1);
            b.put(bits, 15);
            if (!progressive) {
                b.put(0, 1);
            }
        }
        f += b.end();
        f += std::string("\xFF\xD9", 2);
        return f;
    }

    codec::errc code_of(const expected<codec::image, codec::error>& r) {
        return r ? codec::errc{} : r.error().code();
    }
}

// A progressive DC scan whose sum leaves int is corrupt; 65 538 blocks of
// the largest difference stay within it and decode (the boundary), so do
// 65 538 of the smallest
TEST(CodecJpegDcRange_Tests, AProgressiveSumPastIntIsCorrupt) {
    // 256 x 257 blocks: 65 792
    auto up = codec::jpeg::decode(bytes(dc_file(2048, 2056, true, 32767)));
    ASSERT_FALSE(up);
    EXPECT_EQ(up.error().code(), codec::errc::corrupt) << up.error().message().as_string_view();
    auto down = codec::jpeg::decode(bytes(dc_file(2048, 2056, true, -32767)));
    ASSERT_FALSE(down);
    EXPECT_EQ(down.error().code(), codec::errc::corrupt) << down.error().message().as_string_view();
    // 66 x 993 blocks: 65 538, a sum of 2^31 - 2 at the last
    EXPECT_EQ(code_of(codec::jpeg::decode(bytes(dc_file(528, 7944, true, 32767)))), codec::errc{});
    EXPECT_EQ(code_of(codec::jpeg::decode(bytes(dc_file(528, 7944, true, -32767)))), codec::errc{});
}

// The point transform's shift past int (16 blocks at Al = 13: 9 of them
// pass 2^31) is a shift in unsigned, not undefined: the file decodes
TEST(CodecJpegDcRange_Tests, APointTransformPastIntDecodes) {
    for (unsigned al : {0u, 1u, 12u, 13u}) {
        for (int diff : {32767, -32767}) {
            auto r = codec::jpeg::decode(bytes(dc_file(32, 32, true, diff, al)));
            ASSERT_TRUE(r) << al << " " << diff << ": " << r.error().message().as_string_view();
            EXPECT_EQ(r->width(), 32u);
            EXPECT_EQ(r->height(), 32u);
        }
    }
}

// A sequential file past int adds in unsigned: it decodes, as libjpeg-turbo
// decodes it (the coefficient keeps the low 16 bits of the sum)
TEST(CodecJpegDcRange_Tests, ASequentialSumPastIntDecodes) {
    for (int diff : {32767, -32767}) {
        auto r = codec::jpeg::decode(bytes(dc_file(2048, 2056, false, diff)));
        ASSERT_TRUE(r) << diff << ": " << r.error().message().as_string_view();
        EXPECT_EQ(r->width(), 2048u);
        EXPECT_EQ(r->height(), 2056u);
    }
}
