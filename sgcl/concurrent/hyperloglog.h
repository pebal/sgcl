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
#include <bit>
#include <cstddef>
#include <cstdint>

#if defined(__aarch64__)
#include <arm_neon.h>
#endif

namespace sgcl::inline v1::concurrent {
    // HyperLogLog (Flajolet, Fusy, Gandouet, Meunier 2007): the count of
    // distinct elements estimated from 2^p registers, each the most
    // leading zeros (plus one) seen among the 64-bit XXH3 hashes routed to
    // it by their first p bits. A register is raised by an atomic maximum
    // (a load, and a compare-exchange only when the new rank is higher), so
    // any number of threads add at once and a warm sketch is mostly read.
    // The estimate is Ertl's improved estimator ("New cardinality
    // estimation algorithms for HyperLogLog sketches", 2017), which is
    // accurate from zero to the far end of 64 bits by one formula, where
    // HLL++ corrects the raw estimate by tables measured for each
    // precision; its relative standard error is 1.04/sqrt(2^p), 0.81% at
    // the default p of 14 (16 KB of registers). The registers are bytes,
    // dense from the start: no sparse form, whose conversion under
    // concurrent adds would need a lock. A handle: one tracked word to the
    // registers, copies sharing them, clone() copying them.
    //
    // A limit for keys an adversary chooses: the hash is XXH3 with seed 0,
    // the same in every process, so that a sketch written by to_bytes reads
    // back anywhere. Whoever knows that may compute keys offline with many
    // leading zeros in chosen registers (one key raises the estimate by a
    // large factor) or keys that all fall into registers already high
    // (any number of distinct keys counted as none). The sketch does not
    // catch it. The decision holds while the keys come from the program or
    // a wrong count gives an outsider nothing; for keys from outside where
    // it does, the program hashes each key with a keyed function of its own
    // first and adds that. Lifting it here would take a keyed seed per
    // sketch, which breaks the pinned format of to_bytes and the test that
    // pins the hash.
    namespace detail {
        struct HllState {
            // ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
            static void _abi_layout() noexcept {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
                static_assert(sizeof(HllState) == 24);
                static_assert(alignof(HllState) == 8);
                static_assert(offsetof(HllState, precision) == 0);
                static_assert(offsetof(HllState, registers) == 8);
#pragma GCC diagnostic pop
            }
#endif
            // ABI layout end
            unsigned precision = 14;
            dynamic_array<uint8_t> registers;
        };

        SGCL_INLINE_HOT uint8_t hll_load(const uint8_t& r) noexcept {
            return std::atomic_ref<uint8_t>(const_cast<uint8_t&>(r)).load(std::memory_order_relaxed);
        }

        // The register raised to at least rank
        SGCL_INLINE_HOT void hll_raise(uint8_t& r, uint8_t rank) noexcept {
            std::atomic_ref<uint8_t> a(r);
            uint8_t v = a.load(std::memory_order_relaxed);
            while (rank > v && !a.compare_exchange_weak(v, rank, std::memory_order_relaxed)) {
            }
        }

        // How many registers hold each rank: eight registers a load, four
        // tables of counts so that the increments of neighbours do not wait
        // for each other (4x the loop of a byte and one table: 5.7 us for
        // 2^14 registers against 23.9)
        SGCL_API void hll_histogram(const uint8_t* r, size_t m, uint32_t out[66]) noexcept;

        // Ertl's sigma and tau (2017, algorithm 6)
        SGCL_API double hll_sigma(double x) noexcept;

        SGCL_API double hll_tau(double x) noexcept;
    }

    class hyperloglog {
    public:
        using families = sgcl::families<family::sketch>;

        // 2^precision registers, precision from 4 to 18 (invalid_argument
        // otherwise): 14 by default, an error of 0.81% in 16 KB
        SGCL_API explicit hyperloglog(unsigned precision = 14);

        SGCL_INLINE_HOT void add(string_view key) noexcept {
            _add(detail::sketch_hash64(key.data(), key.size()));
        }

        // The key's bytes, contiguous bytes (sgcl::byte): a slice of
        // bytes, a vector<byte>, a std::vector or std::array of bytes, an
        // array of bytes; a text gives its bytes by as_span()
        SGCL_INLINE_HOT void add(span<const byte> key) noexcept {
            _add(detail::sketch_hash64(key.data(), key.size()));
        }

        SGCL_INLINE_HOT void add(uint64_t key) noexcept {
            unsigned char b[8];
            detail::sketch_le64(key, b);
            _add(detail::sketch_hash64(b, 8));
        }

        // The distinct elements added, estimated: zero for an empty sketch
        SGCL_API double estimate() const noexcept;

        SGCL_INLINE_HOT unsigned precision() const noexcept {
            return _s->precision;
        }

        // The union: each register the higher of the two, the estimate of
        // the elements added to either. invalid_argument for another
        // precision. A sketch merged into itself is left as it is
        SGCL_API void merge(const hyperloglog& other);

        // Every register zero
        SGCL_API void clear() noexcept;

        // A sketch of its own with the same registers
        SGCL_API hyperloglog clone() const;

        // The sketch as bytes: "SGHL", the version 1, p, two zero bytes,
        // then the 2^p registers
        SGCL_API vector<byte> to_bytes() const;

        // A sketch from to_bytes' bytes: the precision and the size checked
        // before the registers are allocated, every register's rank after
        SGCL_API static expected<hyperloglog, error> from_bytes(const slice<const byte>& bytes) noexcept;

        SGCL_INLINE_HOT friend bool operator==(const hyperloglog& a, const hyperloglog& b) noexcept {
            return a._s == b._s;
        }

    private:
        // The register of the hash's first p bits raised to the leading
        // zeros of the rest, plus one (64 - p + 1 when the rest is zero)
        SGCL_INLINE_HOT void _add(uint64_t h) noexcept {
            const unsigned p = _s->precision;
            const uint64_t index = h >> (64 - p);
            const uint64_t rest = (h << p) | (uint64_t(1) << (p - 1));   // a stop bit: at most 64 - p + 1
            const uint8_t rank = uint8_t(std::countl_zero(rest) + 1);
            uint8_t& r = _s->registers.data()[index];
            if (rank > detail::hll_load(r)) {
                detail::hll_raise(r, rank);
            }
        }

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT hyperloglog(sgcl::detail::FromWord, const tracked_ptr<detail::HllState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::HllState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::HllState>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<detail::HllState> _s;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::concurrent::hyperloglog) == 8);
    static_assert(alignof(sgcl::concurrent::hyperloglog) == 8);
}
#endif
// ABI layout end
