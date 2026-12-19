//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The memory survey, part 2 (DESIGN 558): the suspicions F10 and F11 of
// part 1 (.agent/handoff/audit/reports/memory-survey-part1.md) in fft and
// decimal, tests that show the cost on today's code and state, derived in
// their comments, the bound the fixed code must meet. Disabled until the
// fix; each prints its numbers on one line ("memory-survey <ID>: ...").
#include <tests/common/memory_meter.h>
#include <tests/types.h>
#include <sgcl/math/math.h>

#include <bit>
#include <cstdio>
#include <string>

namespace {
    void survey_print(const char* id, const memory_linearity::Result& r) {
        std::printf("memory-survey %s: n=%zu peak=%zu allocated=%zu; at %zu*n: peak=%zu allocated=%zu; per unit: peak=%.2f allocated=%.2f\n", id,
                    r.n, r.at_n.peak_bytes, r.at_n.allocated_bytes, r.o.factor, r.at_kn.peak_bytes, r.at_kn.allocated_bytes, r.peak_per_unit,
                    r.allocated_per_unit);
    }
}

// An fft plan of a power of two n (math/fft.h, fft::fft and fft_build):
// the twiddles of the transform of n (n - 1 of them: the radix-4 stages'
// (r - 1) m sum to n - 1) and of the half transform (n/2 - 1), and the n/2
// split factors, each as re and im in double and copied again in float,
// whichever precision the plan serves: 16 (n - 1) + 16 (n/2 - 1) + 16 n/2 =
// 32 n B of double and 16 n B of float: 48 B a point. Today (estimate): 48
// B a point. The fix (part 1): tables of the precision asked only (a plan
// of double here): 32 B a point; the bound 34 B a point, of peak and
// allocated, the 2 B for the stages' vectors and malloc's rounding (the
// tables' sizes are powers of two less a few bytes at n = 4096 and 16 384:
// both 4^k, so the radices are the same kind). Measured: this thread's
// operator new (the tables are std::vector inside the managed plan), Debug
// and Release.
// memory survey F10: measured 48 B per point (power of two) on 675b0e0e2; fixed in close-encio
TEST(MathMemorySurvey, F10_FftPlanHoldsFloatTablesToo) {
    auto gen = [](size_t n) {
        return n;
    };
    auto plan = [](size_t n) {
        return math::fft(n);
    };
    const auto r = memory_linearity::measure(gen, plan, memory_linearity::Options{.n = 4096, .peak_per_unit = 34, .allocated_per_unit = 34,
                                                                                 .which = memory_linearity::memory::unmanaged});
    if (r.skipped) {
        std::printf("memory-survey F10: skipped (%s)\n", r.reason.c_str());
        GTEST_SKIP() << r.reason;
    }
    survey_print("F10", r);
    EXPECT_TRUE(r.ok) << r.describe();
}

// An fft plan of a prime n (Bluestein, fft_build): an inner transform of m
// = bit_ceil(2n - 1) points (its twiddles, m - 1, in double and float), the
// chirp (n) and its spectrum (m), complex, in double and float: 24 (m - 1)
// + 24 n + 24 m B. For n = 65 537, m = 262 144: about 14.16 MB, 216 B a
// point. Today (estimate): 14.16 MB. The fix: the double tables only, the
// float copies made by the first transform of floats: 16 (m - 1) + 16 n +
// 16 m = 9 437 184 B kept (still 144 B a point: the fix keeps the
// algorithm), and while the spectrum is made the inner transform's work
// buffer (Stockham's, 16 m, given back at once): with 64 KiB of room for
// malloc's page rounding of the large blocks and the engines' small
// vectors, the bound of peak and allocated, and of what is kept the tables
// and the room. Measured: this thread's operator new, Debug and Release.
// memory survey F10: measured 280 B per point at a prime 65537 (Bluestein) on 675b0e0e2; fixed in close-encio
TEST(MathMemorySurvey, F10_BluesteinPlanHoldsFloatTablesToo) {
    constexpr size_t N = 65537;
    constexpr size_t M = std::bit_ceil(2 * N - 1);
    static_assert(M == 262144);
    if (!memory_meter::unmanaged_counted()) {
        GTEST_SKIP() << "this program has an operator new of its own";
    }
    (void)math::fft(17);   // what a process makes once
    const int64_t live0 = memory_meter_detail::start_thread().live;
    memory_meter m;
    auto plan = math::fft(N);
    m.stop();
    ASSERT_EQ(plan.size(), N);
    // the tables kept: the inner twiddles, the chirp, the spectrum in
    // double; and while the spectrum is made, the work buffer of the inner
    // transform that makes it (Stockham's, m points, given back at once)
    const size_t fixed = 16 * (M - 1) + 16 * N + 16 * M;
    const size_t work = 16 * M;
    const size_t bound = fixed + work + 64 * 1024;
    const auto u = m.unmanaged();
    const int64_t held = memory_meter_detail::start_thread().live - live0;
    std::printf("memory-survey F10: bluestein n=%zu m=%zu peak=%zu allocated=%zu held=%lld per_point=%.1f bound=%zu kept_bound=%zu\n", N, M,
                u.peak_bytes, u.allocated_bytes, (long long)held, double(u.allocated_bytes) / double(N), bound, fixed + 64 * 1024);
    EXPECT_LE(u.peak_bytes, bound);
    EXPECT_LE(u.allocated_bytes, bound);
    EXPECT_LE(held, int64_t(fixed + 64 * 1024));
}

// decimal::to_string of a long text (math/decimal.h): written into a
// std::string reserved to the exact length, then copied into the managed
// string: one unmanaged byte a character besides the result. "1e<n>" is 1
// and n zeros. Today (estimate): 1 B of unmanaged peak and allocated a
// character. The fix (part 1): written straight into the string
// (StringAccess::filled, the length known): no unmanaged memory that grows
// with the text; the bounds 0.05 B a character (nothing but rounding). The
// managed string (one character a character) is the result, printed in
// Debug. Measured: this thread's operator new, Debug and Release, at 10^5
// and 4 x 10^5 characters.
// memory survey F11: measured 0.98 B per character (the std::string before the copy) on 675b0e0e2; fixed in close-encio
TEST(MathMemorySurvey, F11_DecimalToStringCopiesItsText) {
    auto gen = [](size_t n) {
        return math::decimal::parse(string("1e" + std::to_string(n))).value();
    };
    auto text = [](const math::decimal& d) {
        return d.to_string();
    };
    const auto r = memory_linearity::measure(gen, text, memory_linearity::Options{.n = 100000, .peak_per_unit = 0.05, .allocated_per_unit = 0.05,
                                                                                 .which = memory_linearity::memory::unmanaged});
    if (r.skipped) {
        std::printf("memory-survey F11: skipped (%s)\n", r.reason.c_str());
        GTEST_SKIP() << r.reason;
    }
    survey_print("F11", r);
    if (memory_meter::managed_counted) {
        const auto d = gen(400000);
        memory_meter m;
        const string s = d.to_string();
        m.stop();
        std::printf("memory-survey F11: managed at 400001 characters: allocated=%zu (the result)\n", m.managed().allocated_bytes);
        EXPECT_EQ(s.size(), 400001u);
    }
    EXPECT_TRUE(r.ok) << r.describe();
}
