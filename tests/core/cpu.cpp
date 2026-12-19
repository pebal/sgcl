//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The gates of sgcl/core/detail/cpu.h: each a constant or one question kept
// (the same answer every time), and on the machines they are known on, the
// answer the machine gives. The run prints them.
#include <gtest/gtest.h>

#include <sgcl/core/detail/cpu.h>

#include <cstdio>

namespace cpu = sgcl::detail::cpu;

TEST(Core_Cpu, TheGates) {
#if defined(SGCL_CPU_ARM64)
    std::printf("[ gates    ] arm64: crypto %d sha512 %d sha3 %d\n", cpu::crypto(), cpu::sha512(), cpu::sha3());
    EXPECT_EQ(cpu::crypto(), cpu::crypto());
    EXPECT_EQ(cpu::sha512(), cpu::sha512());
    EXPECT_EQ(cpu::sha3(), cpu::sha3());
#if defined(__APPLE__)
    // every Apple silicon processor has the crypto extension; M1 and later
    // SHA-512 and SHA-3 too
    EXPECT_TRUE(cpu::crypto());
    EXPECT_TRUE(cpu::sha512());
    EXPECT_TRUE(cpu::sha3());
#endif
#elif defined(SGCL_CPU_X86)
    std::printf("[ gates    ] x86-64: wide %d aes %d sha %d avx512 %d\n", cpu::wide(), cpu::aes(), cpu::sha(), cpu::avx512());
    EXPECT_EQ(cpu::wide(), cpu::wide());
    EXPECT_EQ(cpu::aes(), cpu::aes());
    EXPECT_EQ(cpu::sha(), cpu::sha());
    EXPECT_EQ(cpu::avx512(), cpu::avx512());
    // the gates as cpuid says them, apart
    const auto l1 = cpu::cpuid(1), l7 = cpu::cpuid(7);
    EXPECT_EQ(cpu::aes(), bool(l1.c & (1u << 25)) && bool(l1.c & (1u << 1)) && bool(l1.c & (1u << 9)) && bool(l1.c & (1u << 19)));
    EXPECT_EQ(cpu::sha(), bool(l7.b & (1u << 29)) && bool(l1.c & (1u << 9)) && bool(l1.c & (1u << 19)));
    // wide: leaf 1 ECX SSSE3 9, SSE4.1 19, SSE4.2 20, POPCNT 23, AVX 28,
    // F16C 29; leaf 7 EBX BMI1 3, AVX2 5, BMI2 8; leaf 0x80000001 ECX LZCNT
    // 5; XCR0 XMM and YMM (Intel SDM vol. 2A, CPUID)
    const auto le = cpu::cpuid(0x80000001u);
    const bool wide_bits = (l1.c & 0x30980200u) == 0x30980200u && (l7.b & 0x128u) == 0x128u && bool(le.c & (1u << 5)) &&
                           (cpu::saved_state() & 0x6) == 0x6;
    EXPECT_EQ(cpu::wide(), wide_bits);
    // the half<->float kernels behind wide need F16C
    EXPECT_TRUE(!cpu::wide() || bool(l1.c & (1u << 29)));
    // AVX-512 is never there without AVX2
    EXPECT_TRUE(!cpu::avx512() || bool(l7.b & (1u << 5)));
#else
    std::printf("[ gates    ] none: every path the portable one\n");
    SUCCEED();
#endif
}

// DESIGN 1645: where the unit's target promises a gate's features, the gate
// is a constant in the unit's own code (a constant expression: no call into
// the library, so the inline paths fold it); the library's run-time
// detection answers the same on this machine, the target running here.
// Where the target does not promise them, the gate is the detection.
TEST(Core_Cpu, TheTargetsGatesAreConstantsAndAgreeWithTheDetection) {
#if defined(SGCL_CPU_ARM64)
#if defined(__ARM_FEATURE_AES) && defined(__ARM_FEATURE_SHA2) && defined(__ARM_FEATURE_CRC32)
    static_assert(cpu::crypto(), "the target promises the crypto extension and CRC32: a constant");
    EXPECT_TRUE(cpu::crypto_detected()) << "the target's features are not the machine's";
#else
    EXPECT_EQ(cpu::crypto(), cpu::crypto_detected());
#endif
    EXPECT_EQ(cpu::crypto_detected(), cpu::crypto_detected());
#if defined(__APPLE__)
    EXPECT_TRUE(cpu::crypto_detected());   // every Apple silicon processor
#endif
#elif defined(SGCL_CPU_X86)
#if defined(__AVX2__) && defined(__BMI__) && defined(__BMI2__) && defined(__F16C__) && defined(__LZCNT__) && defined(__POPCNT__) && defined(__SSE4_2__)
    static_assert(cpu::wide(), "the target promises the wide set: a constant");
    EXPECT_TRUE(cpu::wide_detected()) << "the target's features are not the machine's";
#else
    EXPECT_EQ(cpu::wide(), cpu::wide_detected());
#endif
    EXPECT_EQ(cpu::wide_detected(), cpu::wide_detected());
#else
    SUCCEED();
#endif
}
