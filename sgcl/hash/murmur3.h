//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/array.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/family.h>
#include <sgcl/hash/detail/bytes.h>
#include <sgcl/hash/family.h>
#include <sgcl/hash/mixin/hasher.h>
#include <sgcl/core/aliases.h>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>

// MurmurHash3 (Austin Appleby, SMHasher), the two variants that systems
// outside agree on: x86_32, a uint32_t (Guava's murmur3_32_fixed, Kafka's
// and Elasticsearch's routing take the same function), and x64_128, a pair
// of 64-bit halves (Cassandra's Murmur3Partitioner takes the first as a
// partition's token, Spark and Guava's Bloom filters take both). Their
// values are those of the reference implementation and of SMHasher's
// verification (0xB0F57EE3 and 0x6384BA69); a seed of 32 bits, as the
// reference has it (x64_128 starts both halves from it).
//
// Blocks of 4 and 16 bytes are mixed as they come and a block's leftover
// is kept, so update() takes the bytes in pieces of any size; value()
// mixes the tail and the length into a copy and ends nothing. A hasher is
// a plain value of 16 and 48 bytes.
namespace sgcl::inline v1::hash {
    class murmur3_32 : public mixin::hasher<murmur3_32> {
        friend class mixin::hasher<murmur3_32>;

    public:
        using families = sgcl::families<hash::family::hasher>;
        using hasher::update;

        static constexpr size_t digest_size = 4;
        static constexpr size_t block_size = 4;

        murmur3_32() noexcept = default;

        SGCL_INLINE_HOT explicit murmur3_32(uint32_t seed) noexcept
        : _seed(seed), _h(seed) {
        }

        SGCL_INLINE_HOT void update(span<const byte> data) noexcept {
            const unsigned char* p = detail::bytes(data.data());
            size_t n = data.size();
            _length += n;
            if (_held) {
                while (n && _held < 4) {
                    _tail = _tail | uint32_t(*p++) << (8 * _held++);
                    --n;
                }
                if (_held < 4) {
                    return;
                }
                _h = _block(_h, _tail);
                _held = 0;
                _tail = 0;
            }
            uint32_t h = _h;
            for (; n >= 4; p += 4, n -= 4) {
                h = _block(h, detail::load_le32(p));
            }
            _h = h;
            for (; n; --n) {
                _tail = _tail | uint32_t(*p++) << (8 * _held++);
            }
        }

        SGCL_INLINE_HOT uint32_t value() const noexcept {
            uint32_t h = _h;
            if (_held) {
                h ^= _mix_k(_tail);
            }
            h ^= uint32_t(_length);
            return _fmix(h);
        }

        SGCL_INLINE_HOT array<byte, 4> digest() const noexcept {
            return detail::big_endian<4>(value());
        }

        // As new, with the seed it was made with
        SGCL_INLINE_HOT void reset() noexcept {
            _h = _seed;
            _tail = 0;
            _held = 0;
            _length = 0;
        }

    private:
        static constexpr uint32_t C1 = 0xcc9e2d51u;
        static constexpr uint32_t C2 = 0x1b873593u;

        SGCL_INLINE_HOT static uint32_t _mix_k(uint32_t k) noexcept {
            k *= C1;
            k = std::rotl(k, 15);
            return k * C2;
        }

        SGCL_INLINE_HOT static uint32_t _block(uint32_t h, uint32_t k) noexcept {
            h ^= _mix_k(k);
            h = std::rotl(h, 13);
            return h * 5 + 0xe6546b64u;
        }

        SGCL_INLINE_HOT static uint32_t _fmix(uint32_t h) noexcept {
            h ^= h >> 16;
            h *= 0x85ebca6bu;
            h ^= h >> 13;
            h *= 0xc2b2ae35u;
            h ^= h >> 16;
            return h;
        }

        // the one-shot form of() calls: `murmur3_32::of(data)`, `murmur3_32::of(data, seed)`
        SGCL_INLINE_HOT static uint32_t _of(span<const byte> data, uint32_t seed = 0) noexcept {
            murmur3_32 m(seed);
            m.update(data);
            return m.value();
        }

        uint32_t _seed = 0;
        uint32_t _h = 0;
        uint32_t _tail = 0;     // the bytes of a block not yet whole, the first lowest
        uint32_t _held = 0;     // how many
        uint64_t _length = 0;   // taken mod 2^32 at the end, as the reference's int length
    };

    class murmur3_128 : public mixin::hasher<murmur3_128> {
        friend class mixin::hasher<murmur3_128>;

    public:
        using families = sgcl::families<hash::family::hasher>;
        using hasher::update;

        static constexpr size_t digest_size = 16;
        static constexpr size_t block_size = 16;

        murmur3_128() noexcept = default;

        SGCL_INLINE_HOT explicit murmur3_128(uint32_t seed) noexcept
        : _seed(seed), _h1(seed), _h2(seed) {
        }

        SGCL_INLINE_HOT void update(span<const byte> data) noexcept {
            const unsigned char* p = detail::bytes(data.data());
            size_t n = data.size();
            _length += n;
            if (_held) {
                const size_t k = std::min<size_t>(n, 16 - _held);
                for (size_t i = 0; i < k; ++i) {
                    _tail[_held + i] = p[i];
                }
                _held += uint32_t(k);
                p += k;
                n -= k;
                if (_held < 16) {
                    return;
                }
                _block(_h1, _h2, detail::load_le64(_tail), detail::load_le64(_tail + 8));
                _held = 0;
            }
            uint64_t h1 = _h1, h2 = _h2;
            for (; n >= 16; p += 16, n -= 16) {
                _block(h1, h2, detail::load_le64(p), detail::load_le64(p + 8));
            }
            _h1 = h1;
            _h2 = h2;
            for (size_t i = 0; i < n; ++i) {
                _tail[i] = p[i];
            }
            _held = uint32_t(n);
        }

        // h1 and h2 as the reference leaves them: Cassandra's token is h1 as
        // a signed number; the 16 bytes others compare (Guava's asBytes,
        // Python's mmh3.hash_bytes) are the two little-endian, digest()'s
        SGCL_INLINE_HOT pair<uint64_t, uint64_t> value() const noexcept {
            uint64_t h1 = _h1, h2 = _h2;
            if (_held) {
                // the tail's bytes as two little-endian words, the missing ones 0
                uint64_t k1 = 0, k2 = 0;
                for (uint32_t i = 0; i < _held; ++i) {
                    if (i < 8) {
                        k1 |= uint64_t(_tail[i]) << (8 * i);
                    } else {
                        k2 |= uint64_t(_tail[i]) << (8 * (i - 8));
                    }
                }
                if (_held > 8) {
                    k2 *= C2;
                    k2 = std::rotl(k2, 33);
                    k2 *= C1;
                    h2 ^= k2;
                }
                k1 *= C1;
                k1 = std::rotl(k1, 31);
                k1 *= C2;
                h1 ^= k1;
            }
            h1 ^= _length;
            h2 ^= _length;
            h1 += h2;
            h2 += h1;
            h1 = _fmix(h1);
            h2 = _fmix(h2);
            h1 += h2;
            h2 += h1;
            return {h1, h2};
        }

        // h1 and h2, each little-endian: the reference's 16 bytes of output
        SGCL_INLINE_HOT array<byte, 16> digest() const noexcept {
            const auto [h1, h2] = value();
            array<byte, 16> out;
            for (int i = 0; i < 8; ++i) {
                out[size_t(i)] = byte(uint8_t(h1 >> (8 * i)));
                out[size_t(8 + i)] = byte(uint8_t(h2 >> (8 * i)));
            }
            return out;
        }

        SGCL_INLINE_HOT void reset() noexcept {
            _h1 = _h2 = _seed;
            _held = 0;
            _length = 0;
        }

    private:
        static constexpr uint64_t C1 = 0x87c37b91114253d5ull;
        static constexpr uint64_t C2 = 0x4cf5ad432745937full;

        SGCL_INLINE_HOT static void _block(uint64_t& h1, uint64_t& h2, uint64_t k1, uint64_t k2) noexcept {
            k1 *= C1;
            k1 = std::rotl(k1, 31);
            k1 *= C2;
            h1 ^= k1;
            h1 = std::rotl(h1, 27);
            h1 += h2;
            h1 = h1 * 5 + 0x52dce729u;
            k2 *= C2;
            k2 = std::rotl(k2, 33);
            k2 *= C1;
            h2 ^= k2;
            h2 = std::rotl(h2, 31);
            h2 += h1;
            h2 = h2 * 5 + 0x38495ab5u;
        }

        SGCL_INLINE_HOT static uint64_t _fmix(uint64_t k) noexcept {
            k ^= k >> 33;
            k *= 0xff51afd7ed558ccdull;
            k ^= k >> 33;
            k *= 0xc4ceb9fe1a85ec53ull;
            k ^= k >> 33;
            return k;
        }

        SGCL_INLINE_HOT static pair<uint64_t, uint64_t> _of(span<const byte> data, uint32_t seed = 0) noexcept {
            murmur3_128 m(seed);
            m.update(data);
            return m.value();
        }

        uint32_t _seed = 0;
        uint32_t _held = 0;     // the bytes of a block not yet whole
        uint64_t _h1 = 0;
        uint64_t _h2 = 0;
        uint64_t _length = 0;
        unsigned char _tail[16] = {};
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::hash::murmur3_32) == 24);
    static_assert(alignof(sgcl::hash::murmur3_32) == 8);
    static_assert(sizeof(sgcl::hash::murmur3_128) == 48);
    static_assert(alignof(sgcl::hash::murmur3_128) == 8);
}
#endif
// ABI layout end
