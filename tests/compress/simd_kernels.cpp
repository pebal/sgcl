//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The word and vector kernels of the compressors (NEON on arm64, SSE2 on x86-64)
// against a byte-at-a-time model written from their definitions: every
// length 0..64 and past it, unaligned starts, every byte value, the
// difference at each place.
#include <sgcl/compress/detail/bcj.h>
#include <sgcl/compress/detail/bzip2.h>
#include <sgcl/compress/detail/match_count.h>
#include <sgcl/compress/detail/zstd_match.h>

#include <gtest/gtest.h>

#include <cstdint>
#include <random>
#include <vector>

namespace detail = sgcl::compress::detail;

namespace {
    uint64_t tag_mask_model(const uint8_t* tags, uint8_t tag, unsigned row_log) {
        uint64_t mask = 0;
        for (unsigned i = 0; i < (1u << row_log); ++i) {
            if (tags[i] == tag) {
                mask |= uint64_t(1) << i;
            }
        }
        return mask;
    }

    // CRC-32/BZIP2 a bit at a time from its definition: polynomial
    // 0x04C11DB7, the bytes most significant bit first, no reflection
    uint32_t bzip2_crc_model(uint32_t r, const uint8_t* p, size_t n) {
        for (size_t i = 0; i < n; ++i) {
            r ^= uint32_t(p[i]) << 24;
            for (int k = 0; k < 8; ++k) {
                r = (r << 1) ^ (0x04C11DB7u & (0u - (r >> 31)));
            }
        }
        return r;
    }

    size_t match_count_model(const uint8_t* a, const uint8_t* b, size_t len, size_t limit) {
        while (len < limit && a[len] == b[len]) {
            ++len;
        }
        return len;
    }
}

TEST(CompressSimdKernels_Tests, TheMatchCountStopsAtTheFirstDifferenceOrTheLimit) {
    std::mt19937_64 rng(11);
    std::vector<uint8_t> a(160), b(160);
    for (size_t limit = 0; limit <= 80; ++limit) {
        for (size_t start = 0; start <= limit && start < 20; ++start) {
            for (size_t diff = start; diff <= limit + 1; ++diff) {   // limit + 1: no difference before the limit
                const size_t off_a = rng() % 16, off_b = rng() % 16;   // unaligned starts
                for (size_t i = 0; i < 100; ++i) {
                    a[off_a + i] = b[off_b + i] = uint8_t(rng());
                }
                if (diff < limit) {
                    b[off_b + diff] = uint8_t(a[off_a + diff] ^ uint8_t(1u << (rng() % 8)));
                }
                ASSERT_EQ(detail::match_count(a.data() + off_a, b.data() + off_b, start, limit),
                          match_count_model(a.data() + off_a, b.data() + off_b, start, limit))
                    << limit << " " << start << " " << diff;
            }
        }
    }
    // every byte value against every other at each of 16 places (two words)
    for (unsigned x = 0; x < 256; ++x) {
        for (unsigned y = 0; y < 256; y += 17) {
            for (size_t at = 0; at < 16; ++at) {
                std::vector<uint8_t> p(40, uint8_t(x)), q(40, uint8_t(x));
                q[at] = uint8_t(y);
                ASSERT_EQ(detail::match_count(p.data(), q.data(), 0, 40), x == y ? 40u : at);
            }
        }
    }
}

TEST(CompressSimdKernels_Tests, Lz4CountIsTheMatchCountUpToTheEnd) {
    std::vector<uint8_t> a(64, 7), b(64, 7);
    b[37] = 8;
    EXPECT_EQ(detail::lz4_count(a.data(), b.data(), a.data() + 64), 37u);
    EXPECT_EQ(detail::lz4_count(a.data(), b.data(), a.data() + 20), 20u);
    EXPECT_EQ(detail::lz4_count(a.data() + 5, b.data() + 5, a.data() + 5), 0u);
    EXPECT_EQ(detail::lz4_count(a.data() + 6, b.data() + 6, a.data() + 5), 0u);   // past the end: nothing
}

TEST(CompressSimdKernels_Tests, TheTagMaskIsTheBytesEqualToTheTag) {
    std::mt19937_64 rng(7);
    std::vector<uint8_t> buf(64 + 16 + 64);
    for (unsigned row_log = 4; row_log <= 6; ++row_log) {
        for (int round = 0; round < 3000; ++round) {
            // a few values, so that many bytes match; sometimes every byte value
            const unsigned spread = round % 3 == 0 ? 256 : 3;
            for (auto& b : buf) {
                b = uint8_t(rng() % spread);
            }
            const uint8_t* tags = buf.data() + rng() % 16;   // unaligned starts
            const uint8_t tag = round % 2 ? tags[rng() % (1u << row_log)] : uint8_t(rng());
            ASSERT_EQ(detail::zstd_tag_mask(tags, tag, row_log), tag_mask_model(tags, tag, row_log)) << row_log;
        }
        // all equal, none equal, each single place, at every tag value
        for (unsigned v = 0; v < 256; ++v) {
            std::vector<uint8_t> row(64, uint8_t(v));
            ASSERT_EQ(detail::zstd_tag_mask(row.data(), uint8_t(v), row_log), tag_mask_model(row.data(), uint8_t(v), row_log));
            ASSERT_EQ(detail::zstd_tag_mask(row.data(), uint8_t(v + 1), row_log), 0u);
            for (unsigned i = 0; i < (1u << row_log); ++i) {
                std::vector<uint8_t> one(64, uint8_t(v + 1));
                one[i] = uint8_t(v);
                ASSERT_EQ(detail::zstd_tag_mask(one.data(), uint8_t(v), row_log), uint64_t(1) << i);
            }
        }
    }
}

TEST(CompressSimdKernels_Tests, TheBzip2CrcAtEveryLength) {
    std::mt19937_64 rng(17);
    std::vector<uint8_t> data(700);
    for (auto& b : data) {
        b = uint8_t(rng());
    }
    for (size_t n = 0; n <= 600; ++n) {
        const uint8_t* p = data.data() + rng() % 64;
        const uint32_t start = uint32_t(rng());
        ASSERT_EQ(detail::bzip2_crc_update(start, p, n), bzip2_crc_model(start, p, n)) << n;
        ASSERT_EQ(detail::bzip2_crc_update(0xFFFFFFFFu, p, n), bzip2_crc_model(0xFFFFFFFFu, p, n)) << n;
    }
    // "123456789": the catalogue's check value of CRC-32/BZIP2 (start and final XOR all ones)
    const char* check = "123456789";
    EXPECT_EQ(~detail::bzip2_crc_update(0xFFFFFFFFu, reinterpret_cast<const uint8_t*>(check), 9), 0xFC891918u);
    std::vector<uint8_t> nines(100, '9');
    EXPECT_EQ(detail::bzip2_crc_update(0xFFFFFFFFu, nines.data(), 100), bzip2_crc_model(0xFFFFFFFFu, nines.data(), 100));
}

TEST(CompressSimdKernels_Tests, TheBcjOpcodeSearchFindsTheFirstE8OrE9) {
    std::mt19937_64 rng(23);
    std::vector<uint8_t> buf(200);
    for (int round = 0; round < 400; ++round) {
        const unsigned spread = round % 4 == 0 ? 256 : 60;   // every byte value, or E8/E9 rare
        for (auto& b : buf) {
            b = rng() % spread == 0 ? uint8_t(0xE8 + rng() % 2) : uint8_t(rng() % 0xE8);
            if (spread == 256) {
                b = uint8_t(rng());
            }
        }
        for (size_t last = 0; last < 100; ++last) {
            const size_t from = rng() % (last + 2);   // from may be last + 1: nothing to search
            size_t want = from;
            while (want <= last && (buf[want] & 0xFE) != 0xE8) {
                ++want;
            }
            ASSERT_EQ(detail::bcj_x86_next(buf.data(), from, last), want) << round << " " << from << " " << last;
        }
    }
    // each place of a 16-byte step, both opcodes, among bytes that differ in one bit (E8^1 = E9, EA, F8, 68)
    for (size_t at = 0; at < 40; ++at) {
        for (uint8_t op : {uint8_t(0xE8), uint8_t(0xE9)}) {
            std::vector<uint8_t> v(48, 0xEA);
            for (size_t i = 0; i < v.size(); i += 3) {
                v[i] = 0x68;
            }
            v[at] = op;
            ASSERT_EQ(detail::bcj_x86_next(v.data(), 0, 43), at <= 43 ? at : 44u) << at;
        }
    }
}
