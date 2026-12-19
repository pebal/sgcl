//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/cpu.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/hash/detail/crc.h>
#include <sgcl/hash/detail/crc_arm64.h>
#include <sgcl/hash/detail/crc_x86.h>   // IWYU pragma: keep (needed by x86-64)

#include <cstddef>

namespace sgcl::inline v1::hash::detail {
    // Whether crc_fold_any (crc_fold.h) may run: PMULL on arm64, PCLMULQDQ
    // on x86-64
#if defined(SGCL_HASH_ARM64)
    SGCL_INLINE_HOT bool crc_fold_ready() noexcept {
        return sgcl::detail::cpu::crypto();
    }
#elif defined(SGCL_HASH_X86)
    SGCL_INLINE_HOT bool crc_fold_ready() noexcept {
        return sgcl::detail::cpu::aes();
    }
#endif

    // The register after p[0, n) by the fastest path the processor has:
    // arm64's folding and CRC instructions behind cpu::crypto(); on x86-64
    // Castagnoli's CRC-32 instruction (SSE 4.2, behind cpu::wide()) under
    // 128 bytes, folding behind cpu::aes() from 32 bytes up; slicing by
    // eight elsewhere
    template<class T, T Poly>
    SGCL_INLINE_HOT T crc_update(T reg, const unsigned char* p, size_t n) noexcept {
#if defined(SGCL_HASH_ARM64)
        if (sgcl::detail::cpu::crypto()) {
            if constexpr (sizeof(T) == 4) {
                return crc32_update_arm64<Poly>(reg, p, n);
            } else {
                return crc64_update_arm64<Poly>(reg, p, n);
            }
        }
#elif defined(SGCL_HASH_X86)
        if constexpr (sizeof(T) == 4 && Poly == 0x82F63B78u) {
            if (n >= 8 && n < 128 && sgcl::detail::cpu::wide()) {
                return crc32c_sse42(reg, p, n);
            }
        }
        if (n >= 32 && sgcl::detail::cpu::aes()) {
            return T(crc_fold_any(crc_fold_of<uint64_t(Poly)>, reg, p, n, false));
        }
#endif
        return crc_update_portable<T, Poly>(reg, p, n);
    }
}
