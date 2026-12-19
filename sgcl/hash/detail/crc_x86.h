//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // IWYU pragma: keep (needed by x86-64); SGCL_API

#include <sgcl/hash/detail/crc_fold.h>   // IWYU pragma: keep (needed by x86-64)
#include <sgcl/core/detail/cpu.h>   // IWYU pragma: keep (needed by x86-64)

// The x86-64 path of the CRCs: the folding of crc_arm64.h on PCLMULQDQ
// (the cpu::aes() gate: AES-NI with PCLMULQDQ, SSSE3, SSE 4.1), every
// polynomial and width through crc_fold_any (crc_fold.h): four independent
// 16-byte lanes 64 bytes a step, one lane over the whole blocks left, the
// last part of a block shifted in by pshufb, Barrett's reduction at the
// end; a model whose bytes go in most significant bit first has their bits
// reversed by two nibble lookups (pshufb). x86 has a CRC-32 instruction
// for Castagnoli's polynomial alone (SSE 4.2, behind cpu::wide()): it takes
// CRC-32C's inputs under 128 bytes. SGCL_HASH_PORTABLE takes it out.
#if defined(SGCL_CPU_X86) && !defined(SGCL_HASH_PORTABLE)
#define SGCL_HASH_X86 1

namespace sgcl::inline v1::hash::detail {
    // The register after p[0, n), any n, of the model whose constants k
    // are, in the 64-bit reflected frame; with msb_first each byte's bits
    // reversed on the way in
    SGCL_API SGCL_TARGET_X86_AES
    uint64_t crc_fold_any(const CrcFoldConstants& k, uint64_t reg, const unsigned char* p, size_t n, bool msb_first) noexcept;

    // CRC-32C by the crc32 instruction, eight bytes a step, then four, two, one
    SGCL_API SGCL_TARGET_X86_WIDE
    uint32_t crc32c_sse42(uint32_t reg, const unsigned char* p, size_t n) noexcept;
}
#endif
