//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/core/detail/cell_block.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/cell_block.h>

#include <cstddef>
#include <cstdint>

#if defined(__aarch64__) && defined(__ARM_NEON)
#include <arm_neon.h>
#endif

namespace sgcl::inline v1::detail {
    bool CellBlock::all_free() const noexcept {
        for (auto& s : slots) {
            if (word(s) != (uintptr_t)&s) {
                return false;
            }
        }
        return true;
    }

    void CellBlock::fill_page(void* data, size_t bytes) noexcept {
        auto words = (uintptr_t*)data;
        auto count = bytes / sizeof(uintptr_t);
#if defined(__aarch64__) && defined(__ARM_NEON)
        const uint64x2_t two = vdupq_n_u64(2 * sizeof(uintptr_t));
        const uint64x2_t four = vdupq_n_u64(4 * sizeof(uintptr_t));
        uint64x2_t v = {(uint64_t)words, (uint64_t)(words + 1)};
        for (size_t i = 0; i < count; i += 4) {
            vst1q_u64((uint64_t*)(words + i), v);
            vst1q_u64((uint64_t*)(words + i + 2), vaddq_u64(v, two));
            v = vaddq_u64(v, four);
        }
#else
        for (size_t i = 0; i < count; ++i) {
            words[i] = (uintptr_t)(words + i);
        }
#endif
    }
}
