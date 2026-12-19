//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/family.h>
#include <sgcl/hash/detail/bytes.h>
#include <sgcl/hash/detail/xxh3.h>
#include <sgcl/hash/family.h>
#include <sgcl/hash/mixin/hasher.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <type_traits>

// The hash of a hash table in the process (Go's hash/maphash): fast, and
// seeded once per process with a random seed, so that which keys share a
// bucket is not known outside the process and differs from run to run.
// Its values are for the process that made them: the algorithm behind them
// is not promised and may change between versions (today it is XXH3-64
// with the process's seed), and a value written to a file or sent away is
// the job of xxh3_64. An explicit seed gives the same values in every run,
// for a test.
//
// The seed of the process comes from the key of the library's own hash of
// strings (core/detail/hash_bytes.h, drawn once from std::random_device),
// through one folded product of two of its words, so that the key is not
// read back from it: one draw of entropy a process, and the environment
// variable SGCL_HASH_SEED, which fixes that key, fixes this seed too.
//
// Not a defence that can be argued: a seeded fast hash makes collisions
// hard to guess from outside, as Go's and Rust's tables are seeded, but
// its values can give the seed away to whoever sees them next to their
// keys. Keys from an adversary who may see hashes take siphash.
namespace sgcl::inline v1::hash {
    namespace detail {
        struct MaphashSeed {
            uint64_t seed;
            unsigned char secret[Xxh3SecretSize];   // the seed's, made once
        };

        // The process's seed once it is made: every of() reads it inline,
        // one acquire load, and only the first use goes out of line
        SGCL_API extern constinit std::atomic<const MaphashSeed*> maphash_process_seed;

        SGCL_API const MaphashSeed& maphash_seed_slow() noexcept;

        SGCL_INLINE_HOT const MaphashSeed& maphash_seed() noexcept {
            const MaphashSeed* s = maphash_process_seed.load(std::memory_order_acquire);
            return s ? *s : maphash_seed_slow();
        }
    }

    class maphash : public mixin::hasher<maphash> {
        friend class mixin::hasher<maphash>;

    public:
        using families = sgcl::families<hash::family::hasher>;
        using hasher::update;

        static constexpr size_t digest_size = 8;
        static constexpr size_t block_size = 64;

        // With the process's seed: every maphash in the process agrees
        SGCL_INLINE_HOT maphash() noexcept
        : _state(detail::maphash_seed().seed) {
        }

        // With this seed: the same values in every run
        SGCL_INLINE_HOT explicit maphash(uint64_t seed) noexcept
        : _state(seed) {
        }

        SGCL_INLINE_HOT void update(span<const byte> data) noexcept {
            _state.update(detail::bytes(data.data()), data.size());
        }

        // The bytes of a value as they lie in memory, in the machine's
        // order: the parts of a key that are not text (a number, a pair of
        // coordinates) without writing them out first. Only here, since a
        // maphash value never leaves the process; and only for a type every
        // byte of which is its value (no padding, no float, whose +0 and −0
        // are equal and differ in their bytes)
        template<class T>
        requires std::has_unique_object_representations_v<T>
        SGCL_INLINE_HOT void update_value(const T& value) noexcept {
            _state.update(reinterpret_cast<const unsigned char*>(std::addressof(value)), sizeof(T));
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

        // the one-shot form of() calls: `maphash::of(key)`, `maphash::of(key, seed)`
        SGCL_INLINE_HOT static uint64_t _of(span<const byte> data) noexcept {
            const auto& process = detail::maphash_seed();
            return detail::xxh3_64(detail::bytes(data.data()), data.size(), process.seed, process.secret);
        }

        SGCL_INLINE_HOT static uint64_t _of(span<const byte> data, uint64_t seed) noexcept {
            return detail::xxh3_64(detail::bytes(data.data()), data.size(), seed);
        }
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::hash::maphash) == 552);
    static_assert(alignof(sgcl::hash::maphash) == 8);
}
#endif
// ABI layout end
