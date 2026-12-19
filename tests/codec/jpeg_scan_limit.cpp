//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// codec: a progressive JPEG frame of more than 500 scans is too_large
// (audit 2026-10-09 codec-a 5, owner decision 10a: libjpeg-turbo's
// TJPARAM_SCANLIMIT). A scan of a few bytes (an EOB run) walks every block
// of its component, so a file of thousands of them was minutes of work at
// 100 M pixels; here a 64 x 64 gray file: one DC scan, then AC scans of
// the band 1..63 each one EOB run over the 64 blocks.
#include <tests/codec/common.h>

#include <string>

using namespace sgcl;
using namespace codec_test;

namespace {
    std::string be16(unsigned v) {
        return std::string{char(v >> 8), char(v & 0xFF)};
    }

    // One code of one bit ("0") for `symbol`
    std::string dht(unsigned class_and_id, unsigned symbol) {
        std::string counts(16, '\0');
        counts[0] = 1;
        return std::string("\xFF\xC4", 2) + be16(20) + char(class_and_id) + counts + char(symbol);
    }

    std::string sos(unsigned ss, unsigned se) {
        return std::string("\xFF\xDA", 2) + be16(8) + char(1) + char(1) + char(0x00) + char(ss) + char(se) + char(0);
    }

    // A 64 x 64 gray progressive file of `scans` scans: the DC scan (every
    // difference 0), then scans - 1 AC scans of 1..63, each EOB6 with six
    // zero bits: a run of 64 blocks, the whole component
    std::string progressive_file(size_t scans) {
        std::string f("\xFF\xD8", 2);
        f += std::string("\xFF\xDB", 2) + be16(67) + std::string(1, '\0') + std::string(64, '\x01');
        f += std::string("\xFF\xC2", 2) + be16(11) + char(8) + be16(64) + be16(64) + char(1) + char(1) + char(0x11) + char(0);
        f += dht(0x00, 0);      // DC: a difference of category 0
        f += dht(0x10, 0x60);   // AC: EOB6
        f += sos(0, 0) + std::string(8, '\0');   // 64 blocks of the one bit "0"
        for (size_t i = 1; i < scans; ++i) {
            f += sos(1, 63) + std::string(1, '\x01');   // "0" EOB6, "000000" a run of 64, "1" padding
        }
        f += std::string("\xFF\xD9", 2);
        return f;
    }

    codec::errc code_of(const expected<codec::image, codec::error>& r) {
        return r ? codec::errc{} : r.error().code();
    }
}

TEST(CodecJpegScanLimit_Tests, MoreThan500ScansOfAProgressiveFrameAreTooLarge) {
    EXPECT_EQ(code_of(codec::jpeg::decode(bytes(progressive_file(1)))), codec::errc{});
    EXPECT_EQ(code_of(codec::jpeg::decode(bytes(progressive_file(2)))), codec::errc{});
    auto at_the_bound = codec::jpeg::decode(bytes(progressive_file(500)));
    ASSERT_TRUE(at_the_bound) << at_the_bound.error().message().as_string_view();
    EXPECT_EQ(at_the_bound->width(), 64u);
    for (size_t scans : {size_t(501), size_t(5001)}) {
        auto r = codec::jpeg::decode(bytes(progressive_file(scans)));
        ASSERT_FALSE(r) << scans;
        EXPECT_EQ(r.error().code(), codec::errc::too_large) << scans << ": " << r.error().message().as_string_view();
    }
}
