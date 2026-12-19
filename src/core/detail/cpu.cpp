//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/core/detail/cpu.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/cpu.h>

#if defined(SGCL_CPU_ARM64) && defined(__linux__)
#include <sys/auxv.h>
#endif

namespace sgcl::inline v1::detail::cpu {
#if defined(SGCL_CPU_ARM64) && defined(__linux__)
    // UNTESTED: built and run on the Linux machine
    bool hwcap_has(unsigned long bits) noexcept {
        return (::getauxval(AT_HWCAP) & bits) == bits;
    }
#endif

    // The queries alone, whatever the library's own target: a unit whose
    // target decides the gate never calls these (cpu.h)
#if (defined(SGCL_CPU_ARM64))
    bool crypto_detected() noexcept {
        // HWCAP_AES, HWCAP_PMULL, HWCAP_SHA1, HWCAP_SHA2, HWCAP_CRC32: bits 3 to 7
        static const bool has = query("hw.optional.arm.FEAT_AES", 1ul << 3) && query("hw.optional.arm.FEAT_PMULL", 1ul << 4) &&
                                query("hw.optional.arm.FEAT_SHA1", 1ul << 5) && query("hw.optional.arm.FEAT_SHA256", 1ul << 6) &&
                                query("hw.optional.armv8_crc32", 1ul << 7);
        return has;
    }
#endif

#if (defined(SGCL_CPU_X86))
    bool wide_detected() noexcept {
        static const bool has = bits(cpuid(1).c, {9, 19, 20, 23, 28, 29}) && bits(cpuid(7).b, {3, 5, 8}) && bits(cpuid(0x80000001u).c, {5}) &&
                                (saved_state() & 0x6) == 0x6;
        return has;
    }
#endif
}
