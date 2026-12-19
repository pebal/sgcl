//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The memory survey, part 2 (DESIGN 558): the suspicion F9 of part 1
// (.agent/handoff/audit/reports/memory-survey-part1.md) in the zone
// registry, a test that shows the cost on today's code and states, derived
// in its comment, the bound the fixed code must meet. Disabled until the
// fix; it prints its numbers on one line ("memory-survey F9: ...").
#include <sgcl/time/time.h>
#include <tests/common/memory_meter.h>
#include <tests/types.h>

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace {
    using sgcl::byte;
    using sgcl::slice;
    using sgcl::string;

    void survey_u32(std::string& b, uint32_t v) {
        b += char(v >> 24);
        b += char(v >> 16);
        b += char(v >> 8);
        b += char(v);
    }

    // A TZif file of version 2 (RFC 9636): two transitions (CET to CEST at
    // 1000 + seed, back at 2 000 000 + seed: a file of its own for each
    // seed), no footer, and `leaps` leap-second records, which the reader
    // checks and passes over (time/detail/tzif.h): bytes of the file no
    // zone keeps, 8 a record in the 32-bit block and 12 in the 64-bit one
    std::string survey_tzif(uint32_t seed, uint32_t leaps) {
        const int64_t at[2] = {1000 + int64_t(seed), 2000000 + int64_t(seed)};
        const uint8_t type_of[2] = {1, 0};
        const std::string chars("CET\0CEST\0", 9);
        std::string b;
        auto header = [&] {
            b += "TZif";
            b += '2';
            b += std::string(15, '\0');
            survey_u32(b, 0);       // isutcnt
            survey_u32(b, 0);       // isstdcnt
            survey_u32(b, leaps);   // leapcnt
            survey_u32(b, 2);       // timecnt
            survey_u32(b, 2);       // typecnt
            survey_u32(b, uint32_t(chars.size()));
        };
        auto block = [&](int width) {
            for (int64_t t : at) {
                if (width == 8) {
                    survey_u32(b, uint32_t(uint64_t(t) >> 32));
                }
                survey_u32(b, uint32_t(t));
            }
            for (uint8_t i : type_of) {
                b += char(i);
            }
            survey_u32(b, 3600);   // CET
            b += char(0);
            b += char(0);
            survey_u32(b, 7200);   // CEST
            b += char(1);
            b += char(4);
            b += chars;
            for (uint32_t k = 0; k < leaps; ++k) {
                const int64_t occurrence = 100 + int64_t(k) * 10;   // ascending, from 0 on
                if (width == 8) {
                    survey_u32(b, uint32_t(uint64_t(occurrence) >> 32));
                }
                survey_u32(b, uint32_t(occurrence));
                survey_u32(b, k + 1);
            }
        };
        header();
        block(4);
        header();
        block(8);
        b += "\n\n";   // an empty footer
        return b;
    }

    size_t survey_live_managed() {
        size_t bytes = 0;
        for (auto& s : collector::get_type_statistics()) {
            bytes += s.live_bytes;
        }
        return bytes;
    }
}

// zone::from_tzif (time/zone.h): the registry's key of a foreign zone is
// compose_key({"T", name, bytes}), the whole file copied into a managed
// string that by_content keeps while the zone lives (and, the zone gone,
// until a sweep). Files of 4160 bytes (two transitions, 200 leap-second
// records the zone does not keep): each live zone holds its file again.
// Today (estimate): the zone's data (about 500 B) and the key (4160 B and
// its header, a slot of 4.5-5 KiB): about 5 KiB a zone. The fix (part 1):
// the key is the name, the size and a 128-bit keyed digest of the bytes,
// never the bytes. A zone then holds its ZoneData (the object with its
// rule, about 150 B), its vectors (3 transitions' room: 24 + 6 B; 4
// types: 64 B), two abbreviations (a slot each), the key (the name, a size
// and 16 bytes: one small slot), the map's node and its share of the
// buckets, and its slot in the test's vector (8 B): some 600 B; the bound
// 1024 B a zone. Measured: managed memory live after a full collection,
// 256 distinct zones alive (Debug and Release).
// memory survey F9: measured 4.9 KB held per zone of a 4160-byte TZif (the blob in the key) on 675b0e0e2; fixed in close-encio
TEST(TimeMemorySurvey, F9_ForeignZoneKeyHoldsTheFileBytes) {
    constexpr uint32_t Zones = 256, Leaps = 200;
    std::vector<std::string> files;
    for (uint32_t i = 0; i < Zones; ++i) {
        files.push_back(survey_tzif(i, Leaps));
    }
    const string name("T");
    sgcl::vector<sgcl::time::zone> kept;
    kept.reserve(Zones);
    const size_t before = survey_live_managed();
    size_t made = 0;
    off_frame([&] {   // no word of the calls left in this frame to keep their garbage
        for (const std::string& f : files) {
            auto z = sgcl::time::zone::from_tzif(span<const byte>(reinterpret_cast<const byte*>(f.data()), f.size()), name);
            if (z) {
                kept.push_back(*z);
                ++made;
            }
        }
    });
    const size_t after = survey_live_managed();
    ASSERT_EQ(made, size_t(Zones));
    const size_t held = after > before ? after - before : 0;
    const double per_zone = double(held) / Zones;
    std::printf("memory-survey F9: zones=%u file=%zu held=%zu per_zone=%.1f bound=1024\n", Zones, files[0].size(), held, per_zone);
    EXPECT_LE(per_zone, 1024.0);
}
