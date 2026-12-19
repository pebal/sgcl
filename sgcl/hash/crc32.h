//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/family.h>
#include <sgcl/hash/detail/bytes.h>
#include <sgcl/hash/detail/crc.h>
#include <sgcl/hash/detail/crc_paths.h>
#include <sgcl/hash/family.h>
#include <sgcl/hash/mixin/hasher.h>

#include <cstddef>
#include <cstdint>

// The two 32-bit CRCs. crc32 is CRC-32/ISO-HDLC of the CRC catalogue, the
// one zlib, gzip, zip, PNG and Ethernet carry and Go calls crc32.IEEE;
// crc32c is CRC-32/ISCSI, Castagnoli's polynomial, the one of iSCSI, ext4,
// Btrfs, SCTP, LevelDB and gRPC and Go's crc32.Castagnoli. Two types rather
// than one with a polynomial, since a program that needs one of them needs
// that one by name.
//
// Both hold four bytes and nothing else: the register. value() is the CRC
// and the hasher goes on after it; crc32::resume(v) goes on from a CRC saved
// earlier (Go's crc32.Update), and combine() makes the CRC of two pieces
// joined from the CRCs of the pieces, which is how a large buffer is
// hashed on several threads.
namespace sgcl::inline v1::hash {
    class crc32 : public mixin::hasher<crc32> {
    public:
        using families = sgcl::families<hash::family::hasher>;
        using hasher::update;

        static constexpr size_t digest_size = 4;
        static constexpr size_t block_size = 1;

        crc32() noexcept = default;

        // Going on from the CRC of what came before: crc.resume(v), where a
        // one-argument constructor elsewhere (xxh3, maphash) is a seed
        SGCL_INLINE_HOT static crc32 resume(uint32_t value) noexcept {
            crc32 h;
            h._register = ~value;
            return h;
        }

        SGCL_INLINE_HOT void update(span<const byte> data) noexcept {
            _register = detail::crc_update<uint32_t, Polynomial>(_register, detail::bytes(data.data()), data.size());
        }

        SGCL_INLINE_HOT uint32_t value() const noexcept {
            return ~_register;
        }

        // The CRC as bytes, the most significant first (Go's Sum). gzip and
        // zip store it the other way round, from value()
        SGCL_INLINE_HOT array<byte, 4> digest() const noexcept {
            return detail::big_endian<4>(value());
        }

        SGCL_INLINE_HOT void reset() noexcept {
            _register = ~uint32_t(0);
        }

        // The CRC of A followed by B, from the CRC of A, the CRC of B and
        // the length of B in bytes
        SGCL_INLINE_HOT static constexpr uint32_t combine(uint32_t first, uint32_t second, uint64_t second_length) noexcept {
            return detail::crc_combine<uint32_t, Polynomial>(first, second, second_length);
        }

    private:
        static constexpr uint32_t Polynomial = 0xEDB88320u;   // 0x04C11DB7 reflected

        uint32_t _register = ~uint32_t(0);
    };

    class crc32c : public mixin::hasher<crc32c> {
    public:
        using families = sgcl::families<hash::family::hasher>;
        using hasher::update;

        static constexpr size_t digest_size = 4;
        static constexpr size_t block_size = 1;

        crc32c() noexcept = default;

        SGCL_INLINE_HOT static crc32c resume(uint32_t value) noexcept {
            crc32c h;
            h._register = ~value;
            return h;
        }

        SGCL_INLINE_HOT void update(span<const byte> data) noexcept {
            _register = detail::crc_update<uint32_t, Polynomial>(_register, detail::bytes(data.data()), data.size());
        }

        SGCL_INLINE_HOT uint32_t value() const noexcept {
            return ~_register;
        }

        SGCL_INLINE_HOT array<byte, 4> digest() const noexcept {
            return detail::big_endian<4>(value());
        }

        SGCL_INLINE_HOT void reset() noexcept {
            _register = ~uint32_t(0);
        }

        SGCL_INLINE_HOT static constexpr uint32_t combine(uint32_t first, uint32_t second, uint64_t second_length) noexcept {
            return detail::crc_combine<uint32_t, Polynomial>(first, second, second_length);
        }

    private:
        static constexpr uint32_t Polynomial = 0x82F63B78u;   // 0x1EDC6F41 reflected

        uint32_t _register = ~uint32_t(0);
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::hash::crc32) == 4);
    static_assert(alignof(sgcl::hash::crc32) == 4);
    static_assert(sizeof(sgcl::hash::crc32c) == 4);
    static_assert(alignof(sgcl::hash::crc32c) == 4);
}
#endif
// ABI layout end
