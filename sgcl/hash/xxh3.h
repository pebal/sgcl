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
#include <sgcl/hash/detail/xxh3.h>
#include <sgcl/hash/family.h>
#include <sgcl/hash/mixin/hasher.h>

#include <cstddef>
#include <cstdint>

// XXH3 (xxHash 0.8), 64 and 128 bits, with a seed: a fast hash whose values
// stay the same across versions, machines and runs, for what is written
// down — a file's identity, a key of a cache on disk, a checksum sent over
// a network. Its format has been frozen since 0.8.0 (2020), and xxhsum,
// Go's github.com/zeebo/xxh3, Rust's xxhash-rust and Python's xxhash give
// the same numbers. It is not a defence against keys chosen by an
// adversary: a table in memory keyed by what a client sends takes siphash,
// or maphash where the hashes never leave the process.
//
// A hasher holds its eight lanes, a buffer of four stripes (256 bytes) and,
// with a seed other than 0, the secret made from it: 552 bytes, a
// plain value that a copy branches. of() hashes in one call with no state
// made. detail/xxh3.h says how the algorithm goes.
namespace sgcl::inline v1::hash {
    class xxh3_64 : public mixin::hasher<xxh3_64> {
        friend class mixin::hasher<xxh3_64>;

    public:
        using families = sgcl::families<hash::family::hasher>;
        using hasher::update;

        static constexpr size_t digest_size = 8;
        static constexpr size_t block_size = 64;   // a stripe

        xxh3_64() noexcept = default;

        SGCL_INLINE_HOT explicit xxh3_64(uint64_t seed) noexcept
        : _state(seed) {
        }

        SGCL_INLINE_HOT void update(span<const byte> data) noexcept {
            _state.update(detail::bytes(data.data()), data.size());
        }

        SGCL_INLINE_HOT uint64_t value() const noexcept {
            return _state.value64();
        }

        SGCL_INLINE_HOT array<byte, 8> digest() const noexcept {
            return detail::big_endian<8>(value());
        }

        // As new, with the seed it was made with
        SGCL_INLINE_HOT void reset() noexcept {
            _state.reset();
        }

    private:
        detail::Xxh3Stream _state;

        // the one-shot form of() calls: `xxh3_64::of(data)`, `xxh3_64::of(data, seed)`
        SGCL_INLINE_HOT static uint64_t _of(span<const byte> data, uint64_t seed = 0) noexcept {
            return detail::xxh3_64(detail::bytes(data.data()), data.size(), seed);
        }
    };

    // The 128-bit XXH3: the value is the digest, 16 bytes, the high half
    // first, as xxhsum writes it (XXH128_canonical_t)
    class xxh3_128 : public mixin::hasher<xxh3_128> {
        friend class mixin::hasher<xxh3_128>;

    public:
        using families = sgcl::families<hash::family::hasher>;
        using hasher::update;

        static constexpr size_t digest_size = 16;
        static constexpr size_t block_size = 64;

        xxh3_128() noexcept = default;

        SGCL_INLINE_HOT explicit xxh3_128(uint64_t seed) noexcept
        : _state(seed) {
        }

        SGCL_INLINE_HOT void update(span<const byte> data) noexcept {
            _state.update(detail::bytes(data.data()), data.size());
        }

        SGCL_INLINE_HOT array<byte, 16> value() const noexcept {
            return detail::xxh3_128_bytes(_state.value128());
        }

        SGCL_INLINE_HOT array<byte, 16> digest() const noexcept {
            return value();
        }

        SGCL_INLINE_HOT void reset() noexcept {
            _state.reset();
        }

    private:
        detail::Xxh3Stream _state;

        SGCL_INLINE_HOT static array<byte, 16> _of(span<const byte> data, uint64_t seed = 0) noexcept {
            return detail::xxh3_128_bytes(detail::xxh3_128(detail::bytes(data.data()), data.size(), seed));
        }
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::hash::xxh3_64) == 552);
    static_assert(alignof(sgcl::hash::xxh3_64) == 8);
    static_assert(sizeof(sgcl::hash::xxh3_128) == 552);
    static_assert(alignof(sgcl::hash::xxh3_128) == 8);
    static_assert(sizeof(sgcl::hash::detail::Xxh3Stream) == 552);
    static_assert(alignof(sgcl::hash::detail::Xxh3Stream) == 8);
}
#endif
// ABI layout end
