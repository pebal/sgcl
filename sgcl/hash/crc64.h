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

// The two 64-bit CRCs. crc64 is CRC-64/XZ of the CRC catalogue: the one xz
// and 7z write, and the one Go calls crc64.ECMA. The name is not Go's on
// purpose: the catalogue has a CRC-64/ECMA-182 too, over the same
// polynomial but neither reflected nor inverted, with another result for
// the same bytes, and a crc64_ecma here would send whoever checks the
// catalogue to the wrong one. crc64_iso is CRC-64/GO-ISO, Go's crc64.ISO,
// the polynomial of ISO 3309, for agreeing with data Go wrote.
//
// Everything else is as the 32-bit CRCs have it: the register and nothing
// more, value() without ending anything, resume(v) that goes on from a
// saved CRC, combine().
namespace sgcl::inline v1::hash {
    class crc64 : public mixin::hasher<crc64> {
    public:
        using families = sgcl::families<hash::family::hasher>;
        using hasher::update;

        static constexpr size_t digest_size = 8;
        static constexpr size_t block_size = 1;

        crc64() noexcept = default;

        // Going on from the CRC of what came before: crc.resume(v), where a
        // one-argument constructor elsewhere (xxh3, maphash) is a seed
        SGCL_INLINE_HOT static crc64 resume(uint64_t value) noexcept {
            crc64 h;
            h._register = ~value;
            return h;
        }

        SGCL_INLINE_HOT void update(span<const byte> data) noexcept {
            _register = detail::crc_update<uint64_t, Polynomial>(_register, detail::bytes(data.data()), data.size());
        }

        SGCL_INLINE_HOT uint64_t value() const noexcept {
            return ~_register;
        }

        // The CRC as bytes, the most significant first (Go's Sum; xz stores
        // it the other way round, from value())
        SGCL_INLINE_HOT array<byte, 8> digest() const noexcept {
            return detail::big_endian<8>(value());
        }

        SGCL_INLINE_HOT void reset() noexcept {
            _register = ~uint64_t(0);
        }

        // The CRC of A followed by B, from the CRC of A, the CRC of B and
        // the length of B in bytes
        SGCL_INLINE_HOT static constexpr uint64_t combine(uint64_t first, uint64_t second, uint64_t second_length) noexcept {
            return detail::crc_combine<uint64_t, Polynomial>(first, second, second_length);
        }

    private:
        static constexpr uint64_t Polynomial = 0xC96C5795D7870F42ull;   // ECMA-182's 0x42F0E1EBA9EA3693 reflected

        uint64_t _register = ~uint64_t(0);
    };

    class crc64_iso : public mixin::hasher<crc64_iso> {
    public:
        using families = sgcl::families<hash::family::hasher>;
        using hasher::update;

        static constexpr size_t digest_size = 8;
        static constexpr size_t block_size = 1;

        crc64_iso() noexcept = default;

        SGCL_INLINE_HOT static crc64_iso resume(uint64_t value) noexcept {
            crc64_iso h;
            h._register = ~value;
            return h;
        }

        SGCL_INLINE_HOT void update(span<const byte> data) noexcept {
            _register = detail::crc_update<uint64_t, Polynomial>(_register, detail::bytes(data.data()), data.size());
        }

        SGCL_INLINE_HOT uint64_t value() const noexcept {
            return ~_register;
        }

        SGCL_INLINE_HOT array<byte, 8> digest() const noexcept {
            return detail::big_endian<8>(value());
        }

        SGCL_INLINE_HOT void reset() noexcept {
            _register = ~uint64_t(0);
        }

        SGCL_INLINE_HOT static constexpr uint64_t combine(uint64_t first, uint64_t second, uint64_t second_length) noexcept {
            return detail::crc_combine<uint64_t, Polynomial>(first, second, second_length);
        }

    private:
        static constexpr uint64_t Polynomial = 0xD800000000000000ull;   // x^64 + x^4 + x^3 + x + 1 (0x1B) reflected

        uint64_t _register = ~uint64_t(0);
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::hash::crc64) == 8);
    static_assert(alignof(sgcl::hash::crc64) == 8);
    static_assert(sizeof(sgcl::hash::crc64_iso) == 8);
    static_assert(alignof(sgcl::hash::crc64_iso) == 8);
}
#endif
// ABI layout end
