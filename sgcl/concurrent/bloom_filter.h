//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/handle_word.h>   // the atomic protocol

#include <sgcl/core/aliases.h>
#include <sgcl/core/atomic_ref.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/dynamic_array.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/concurrent/detail/sketch.h>
#include <sgcl/concurrent/error.h>
#include <sgcl/concurrent/family.h>

#include <atomic>
#include <cstddef>
#include <cstdint>

#if defined(__aarch64__)
#include <arm_neon.h>
#endif

namespace sgcl::inline v1::concurrent {
    // A Bloom filter: m bits and k hashes, an element added by setting its
    // k bits and asked by looking at them, so an answer of no is certain
    // and one of yes is wrong at the rate the shape gives. The k positions
    // are Kirsch and Mitzenmacher's double hashing of one XXH3-128 of the
    // key (h1 + i·h2, each reduced by multiply-shift over the whole m), the
    // classic filter whose m and k are the textbook optimum for n elements
    // and a rate p: m = -n ln p / ln²2, k = m/n ln 2. A bit is set by an
    // atomic OR of its word, after a look that finds it unset, so any
    // number of threads add and ask at once and a filter that is mostly
    // set is mostly read. A handle: one tracked word to the bits, copies
    // sharing them, clone() copying them.
    //
    // A limit for keys an adversary chooses: the hash is XXH3 with seed 0,
    // the same in every process, so that a filter written by to_bytes reads
    // back anywhere. Whoever knows that may compute keys offline: keys that
    // land on bits already set (a false positive forged for a key never
    // added), or a few keys that set chosen bits (the rate raised for every
    // other key). The filter does not catch it. The decision holds while the
    // keys come from the program or the filter's answer guards nothing an
    // outsider gains from; for keys from outside where a wrong yes matters,
    // the program hashes each key with a keyed function of its own first
    // (hash::siphash, a MAC under its secret) and adds that. Lifting it here
    // would take a keyed seed per filter, which breaks the pinned format of
    // to_bytes (a filter read back needs its key) and the test that pins
    // the hash.
    namespace detail {
        struct BloomState {
            // ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
            static void _abi_layout() noexcept {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
                static_assert(sizeof(BloomState) == 32);
                static_assert(alignof(BloomState) == 8);
                static_assert(offsetof(BloomState, bits) == 0);
                static_assert(offsetof(BloomState, hashes) == 8);
                static_assert(offsetof(BloomState, words) == 16);
#pragma GCC diagnostic pop
            }
#endif
            // ABI layout end
            uint64_t bits = 64;     // m, a multiple of 64
            unsigned hashes = 1;    // k
            dynamic_array<uint64_t> words;
        };

        // The bits set: popcount word by word (cnt on arm64), or NEON's
        // cnt over 16 bytes with the sums added in the lanes, measured the
        // faster on arm64 for a filter of more than a few words
        SGCL_API uint64_t bloom_popcount(const uint64_t* w, size_t n) noexcept;
    }

    class bloom_filter {
    public:
        using families = sgcl::families<family::sketch>;

        // A filter of the optimal shape for `expected_items` elements and a
        // rate of false positives: invalid_argument for a rate outside
        // (0, 1) and for a shape of more than 2^40 bits (m computed in
        // double and checked before it is converted, MaxBits); an expected
        // count of zero is one
        SGCL_API explicit bloom_filter(size_t expected_items, double false_positive_rate = 0.01);

        // A filter of `bits` bits (rounded up to a multiple of 64, at least
        // 64) and `hashes` positions an element: invalid_argument for
        // hashes outside 1 to 64 and for more than 2^40 bits (MaxBits)
        SGCL_API static bloom_filter with_size(size_t bits, unsigned hashes);

        // Sets the key's bits: true when one of them was unset, the key
        // certainly not added before (a false answer may be a false
        // positive)
        SGCL_INLINE_HOT bool add(string_view key) noexcept {
            return _add(detail::sketch_hash128(key.data(), key.size()));
        }

        // The key's bytes, contiguous bytes (sgcl::byte): a slice of
        // bytes, a vector<byte>, a std::vector or std::array of bytes, an
        // array of bytes; a text gives its bytes by as_span()
        SGCL_INLINE_HOT bool add(span<const byte> key) noexcept {
            return _add(detail::sketch_hash128(key.data(), key.size()));
        }

        SGCL_INLINE_HOT bool add(uint64_t key) noexcept {
            unsigned char b[8];
            detail::sketch_le64(key, b);
            return _add(detail::sketch_hash128(b, 8));
        }

        // Whether every bit of the key is set: false is certain, true wrong
        // at the filter's rate
        SGCL_INLINE_HOT bool contains(string_view key) const noexcept {
            return _contains(detail::sketch_hash128(key.data(), key.size()));
        }

        SGCL_INLINE_HOT bool contains(span<const byte> key) const noexcept {
            return _contains(detail::sketch_hash128(key.data(), key.size()));
        }

        SGCL_INLINE_HOT bool contains(uint64_t key) const noexcept {
            unsigned char b[8];
            detail::sketch_le64(key, b);
            return _contains(detail::sketch_hash128(b, 8));
        }

        // m and k
        SGCL_INLINE_HOT size_t bit_count() const noexcept {
            return size_t(_s->bits);
        }

        SGCL_INLINE_HOT unsigned hash_count() const noexcept {
            return _s->hashes;
        }

        // The elements added, estimated from the bits set (Swamidass and
        // Baldi): -m/k ln(1 - X/m); infinity once every bit is set
        SGCL_API double approximate_count() const noexcept;

        // The rate of false positives now: (X/m)^k
        SGCL_API double false_positive_rate() const noexcept;

        // The union: every bit of other set here too, as if every element
        // added to other had been added here. invalid_argument for a filter
        // of another shape. A filter merged into itself is left as it is
        SGCL_API void merge(const bloom_filter& other);

        // Every bit unset
        SGCL_API void clear() noexcept;

        // A filter of its own with the same bits
        SGCL_API bloom_filter clone() const;

        // The filter as bytes: "SGBF", the version 1, k, two zero bytes, m
        // in 8 bytes, then the m/64 words, little-endian
        SGCL_API vector<byte> to_bytes() const;

        // A filter from to_bytes' bytes: every field checked before the
        // bits are allocated, their count from the size of the input
        SGCL_API static expected<bloom_filter, error> from_bytes(const slice<const byte>& bytes) noexcept;

        SGCL_INLINE_HOT friend bool operator==(const bloom_filter& a, const bloom_filter& b) noexcept {
            return a._s == b._s;
        }

    private:
        struct Shape {};

        // The most bits a filter has: 2^40, 128 GiB of bits, count_min_sketch's
        // bound of counters (DESIGN 1008). A shape past it is refused
        // (invalid_argument), never cut down to it: a smaller filter would
        // answer yes more often than the rate asked. A shape up to it is
        // allocated, and one past what the managed heap may hold (its
        // ceiling, by default 90% of the physical memory: about 2^38.7 bits
        // on a machine of 64 GiB) ends the program as every refused managed
        // allocation does
        static constexpr double MaxBits = double(uint64_t(1) << 40);

        SGCL_API bloom_filter(double bits, unsigned hashes, Shape);

        // m rounded up to whole words (at least one), the words zeroed
        SGCL_API void _shape(double bits, unsigned hashes);

        SGCL_INLINE_HOT bool _add(detail::SketchHash h) noexcept {
            const uint64_t m = _s->bits;
            uint64_t* w = _s->words.data();
            bool fresh = false;
            uint64_t x = h.low;
            for (unsigned i = 0, k = _s->hashes; i < k; ++i, x += h.high) {
                uint64_t bit = detail::sketch_reduce(x, m);
                uint64_t mask = uint64_t(1) << (bit & 63);
                atomic_ref<uint64_t> word(w[bit >> 6]);
                if (!(word.load(std::memory_order_relaxed) & mask)) {   // a look first: a set bit is not written
                    fresh |= !(word.fetch_or(mask, std::memory_order_relaxed) & mask);
                }
            }
            return fresh;
        }

        SGCL_INLINE_HOT bool _contains(detail::SketchHash h) const noexcept {
            const uint64_t m = _s->bits;
            const uint64_t* w = _s->words.data();
            uint64_t x = h.low;
            for (unsigned i = 0, k = _s->hashes; i < k; ++i, x += h.high) {
                uint64_t bit = detail::sketch_reduce(x, m);
                if (!(detail::sketch_load(w[bit >> 6]) >> (bit & 63) & 1)) {
                    return false;
                }
            }
            return true;
        }

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT bloom_filter(sgcl::detail::FromWord, const tracked_ptr<detail::BloomState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::BloomState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::BloomState>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<detail::BloomState> _s;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::concurrent::bloom_filter) == 8);
    static_assert(alignof(sgcl::concurrent::bloom_filter) == 8);
}
#endif
// ABI layout end
