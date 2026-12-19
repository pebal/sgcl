//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/handle_word.h>   // the atomic protocol

#include <sgcl/core/aliases.h>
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
#include <limits>

namespace sgcl::inline v1::concurrent {
    // The count-min sketch (Cormode and Muthukrishnan 2005): how often a
    // key was added, from depth rows of width counters, a key adding to
    // one counter of each row and its count read as the least of them. An
    // estimate is never below the true count, and above it by more than
    // ε·N (N all the counts added) with a probability under δ, for a width
    // of e/ε and a depth of ln(1/δ). The positions are double hashing of
    // one XXH3-128 of the key, one per row, reduced by multiply-shift. The
    // counters are 64-bit and added to atomically, so any number of
    // threads add and ask at once. No conservative update (Estan and
    // Varghese: only the counters below the new least raised): two
    // updates of one key at once that read the same least would raise
    // to the same value and lose a count, an estimate under the truth,
    // and a lock across the rows would cost every add its freedom from
    // locks. A handle: one tracked word to the counters, copies sharing
    // them, clone() copying them.
    //
    // A limit for keys an adversary chooses: the hash is XXH3 with seed 0,
    // the same in every process, so that a sketch written by to_bytes reads
    // back anywhere. Whoever knows that may compute keys offline whose
    // counters are a chosen key's in every row, and add those to raise the
    // chosen key's estimate as far as they like (an estimate is never
    // below the truth; nothing bounds it above under chosen keys). The
    // sketch does not catch it. The decision holds while the keys come from
    // the program or a raised estimate gives an outsider nothing; for keys
    // from outside where it does (rate limits, heavy hitters), the program
    // hashes each key with a keyed function of its own first and adds
    // that. Lifting it here would take a keyed seed per sketch, which
    // breaks the pinned format of to_bytes and the test that pins the hash.
    namespace detail {
        struct CmsState {
            // ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
            static void _abi_layout() noexcept {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
                static_assert(sizeof(CmsState) == 40);
                static_assert(alignof(CmsState) == 8);
                static_assert(offsetof(CmsState, width) == 0);
                static_assert(offsetof(CmsState, depth) == 8);
                static_assert(offsetof(CmsState, total) == 16);
                static_assert(offsetof(CmsState, counters) == 24);
#pragma GCC diagnostic pop
            }
#endif
            // ABI layout end
            uint64_t width = 1;
            uint64_t depth = 1;
            uint64_t total = 0;
            dynamic_array<uint64_t> counters;   // depth rows of width
        };
    }

    class count_min_sketch {
    public:
        using families = sgcl::families<family::sketch>;

        // A sketch whose estimate is within ε·N of the true count with a
        // probability of 1 - δ: width ceil(e/ε), depth ceil(ln(1/δ));
        // invalid_argument for ε or δ outside (0, 1), and for a shape past
        // what with_size takes (a depth over 64, more than 2^40 counters):
        // the width and the depth computed in double and checked before
        // either is converted
        SGCL_API explicit count_min_sketch(double epsilon = 0.001, double delta = 0.01);

        // A sketch of depth rows of width counters: width at least one,
        // depth from 1 to 64 (invalid_argument otherwise)
        SGCL_API static count_min_sketch with_size(size_t width, size_t depth);

        // count more of the key
        SGCL_INLINE_HOT void add(string_view key, uint64_t count = 1) noexcept {
            _add(detail::sketch_hash128(key.data(), key.size()), count);
        }

        // The key's bytes, contiguous bytes (sgcl::byte): a slice of
        // bytes, a vector<byte>, a std::vector or std::array of bytes, an
        // array of bytes; a text gives its bytes by as_span()
        SGCL_INLINE_HOT void add(span<const byte> key, uint64_t count = 1) noexcept {
            _add(detail::sketch_hash128(key.data(), key.size()), count);
        }

        SGCL_INLINE_HOT void add(uint64_t key, uint64_t count = 1) noexcept {
            unsigned char b[8];
            detail::sketch_le64(key, b);
            _add(detail::sketch_hash128(b, 8), count);
        }

        // How often the key was added, never less than the truth
        SGCL_INLINE_HOT uint64_t estimate(string_view key) const noexcept {
            return _estimate(detail::sketch_hash128(key.data(), key.size()));
        }

        SGCL_INLINE_HOT uint64_t estimate(span<const byte> key) const noexcept {
            return _estimate(detail::sketch_hash128(key.data(), key.size()));
        }

        SGCL_INLINE_HOT uint64_t estimate(uint64_t key) const noexcept {
            unsigned char b[8];
            detail::sketch_le64(key, b);
            return _estimate(detail::sketch_hash128(b, 8));
        }

        // All the counts added, N
        SGCL_INLINE_HOT uint64_t total() const noexcept {
            return detail::sketch_load(_s->total);
        }

        SGCL_INLINE_HOT size_t width() const noexcept {
            return size_t(_s->width);
        }

        SGCL_INLINE_HOT size_t depth() const noexcept {
            return size_t(_s->depth);
        }

        // The other's counts added to these, as if every count added there
        // had been added here. invalid_argument for a sketch of another
        // shape; a sketch merged into itself counts everything twice
        SGCL_API void merge(const count_min_sketch& other);

        // Every counter zero
        SGCL_API void clear() noexcept;

        // A sketch of its own with the same counters
        SGCL_API count_min_sketch clone() const;

        // The sketch as bytes: "SGCM", the version 1, three zero bytes,
        // the width, the depth and the total in 8 bytes each, then the
        // counters row by row, little-endian
        SGCL_API vector<byte> to_bytes() const;

        // A sketch from to_bytes' bytes: the shape and the size checked
        // before the counters are allocated
        SGCL_API static expected<count_min_sketch, error> from_bytes(const slice<const byte>& bytes) noexcept;

        SGCL_INLINE_HOT friend bool operator==(const count_min_sketch& a, const count_min_sketch& b) noexcept {
            return a._s == b._s;
        }

    private:
        struct Shape {};

        SGCL_API count_min_sketch(size_t width, size_t depth, Shape);

        SGCL_API void _shape(uint64_t width, uint64_t depth);

        SGCL_INLINE_HOT void _add(detail::SketchHash h, uint64_t count) noexcept {
            uint64_t* c = _s->counters.data();
            const uint64_t w = _s->width;
            uint64_t x = h.low;
            for (uint64_t row = 0, d = _s->depth; row < d; ++row, x += h.high) {
                std::atomic_ref<uint64_t>(c[row * w + detail::sketch_reduce(x, w)]).fetch_add(count, std::memory_order_relaxed);
            }
            std::atomic_ref<uint64_t>(_s->total).fetch_add(count, std::memory_order_relaxed);
        }

        SGCL_INLINE_HOT uint64_t _estimate(detail::SketchHash h) const noexcept {
            const uint64_t* c = _s->counters.data();
            const uint64_t w = _s->width;
            uint64_t least = std::numeric_limits<uint64_t>::max();
            uint64_t x = h.low;
            for (uint64_t row = 0, d = _s->depth; row < d; ++row, x += h.high) {
                uint64_t v = detail::sketch_load(c[row * w + detail::sketch_reduce(x, w)]);
                least = v < least ? v : least;
            }
            return least;
        }

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT count_min_sketch(sgcl::detail::FromWord, const tracked_ptr<detail::CmsState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::CmsState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::CmsState>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<detail::CmsState> _s;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::concurrent::count_min_sketch) == 8);
    static_assert(alignof(sgcl::concurrent::count_min_sketch) == 8);
}
#endif
// ABI layout end
