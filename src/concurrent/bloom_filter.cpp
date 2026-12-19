//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/concurrent/bloom_filter.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/concurrent/bloom_filter.h>
#include <sgcl/concurrent/detail/sketch.h>
#include <sgcl/concurrent/error.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/atomic_ref.h>
#include <sgcl/core/dynamic_array.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/vector.h>

#include <atomic>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>

namespace sgcl::inline v1::concurrent {
    namespace detail {
        uint64_t bloom_popcount(const uint64_t* w, size_t n) noexcept {
            uint64_t total = 0;
            size_t i = 0;
#if defined(__aarch64__) && !defined(SGCL_CONCURRENT_PORTABLE) && !SGCL_SKETCH_TSAN
            for (; i + 8 <= n; i += 8) {   // 64 bytes: four cnt, the counts widened once; plain loads beside other threads' ORs, a count that is an estimate under them anyway (the scalar loop under TSan)
                uint8x16_t a = vcntq_u8(vreinterpretq_u8_u64(vld1q_u64(w + i)));
                uint8x16_t b = vcntq_u8(vreinterpretq_u8_u64(vld1q_u64(w + i + 2)));
                uint8x16_t c = vcntq_u8(vreinterpretq_u8_u64(vld1q_u64(w + i + 4)));
                uint8x16_t d = vcntq_u8(vreinterpretq_u8_u64(vld1q_u64(w + i + 6)));
                uint16x8_t s = vpaddlq_u8(vaddq_u8(vaddq_u8(a, b), vaddq_u8(c, d)));   // at most 32 per byte
                total += vaddlvq_u16(s);
            }
#endif
            for (; i < n; ++i) {
                total += uint64_t(std::popcount(detail::sketch_load(w[i])));
            }
            return total;
        }
    }

    bloom_filter::bloom_filter(size_t expected_items, double false_positive_rate)
    : _s(make_tracked<detail::BloomState>()) {
        if (!(false_positive_rate > 0 && false_positive_rate < 1)) {
            throw std::invalid_argument("sgcl::concurrent::bloom_filter: a false positive rate outside (0, 1)");
        }
        double n = expected_items ? double(expected_items) : 1.0;
        double ln2 = 0.6931471805599453;
        double m = std::ceil(-n * std::log(false_positive_rate) / (ln2 * ln2));
        if (!(m <= MaxBits)) {   // NaN and infinity too: checked before m is converted
            throw std::invalid_argument("sgcl::concurrent::bloom_filter: a shape of more than 2^40 bits (too many items for the rate)");
        }
        double k = std::round(m / n * ln2);
        _shape(m, k < 1 ? 1 : k > 64 ? 64 : unsigned(k));
    }

    bloom_filter bloom_filter::with_size(size_t bits, unsigned hashes) {
        if (hashes < 1 || hashes > 64) {
            throw std::invalid_argument("sgcl::concurrent::bloom_filter: hashes from 1 to 64");
        }
        if (bits > uint64_t(MaxBits)) {   // a multiple of 64: rounded up, the bound itself stays
            throw std::invalid_argument("sgcl::concurrent::bloom_filter: more than 2^40 bits");
        }
        return bloom_filter(double(bits), hashes, Shape{});
    }

    double bloom_filter::approximate_count() const noexcept {
        double m = double(_s->bits);
        double x = double(detail::bloom_popcount(_s->words.data(), _s->words.size()));
        if (x >= m) {
            return std::numeric_limits<double>::infinity();
        }
        return -m / double(_s->hashes) * std::log1p(-x / m);
    }

    auto bloom_filter::to_bytes() const -> vector<byte> {
        size_t n = _s->words.size();
        vector<byte> out(16 + 8 * n);
        unsigned char* p = reinterpret_cast<unsigned char*>(out.data());
        p[0] = 'S';
        p[1] = 'G';
        p[2] = 'B';
        p[3] = 'F';
        p[4] = detail::SketchVersion;
        p[5] = (unsigned char)_s->hashes;
        detail::sketch_le64(_s->bits, p + 8);
        const uint64_t* w = _s->words.data();
        for (size_t i = 0; i < n; ++i) {
            detail::sketch_le64(detail::sketch_load(w[i]), p + 16 + 8 * i);
        }
        return out;
    }

    expected<bloom_filter, error> bloom_filter::from_bytes(const slice<const byte>& bytes) noexcept {
        if (auto e = detail::sketch_check_header(bytes, "SGBF", 16)) {
            return unexpected(*e);
        }
        const unsigned char* p = reinterpret_cast<const unsigned char*>(bytes.data());
        unsigned k = p[5];
        if (k < 1 || k > 64) {
            return unexpected(error("a Bloom filter's hashes from 1 to 64", 5));
        }
        if (p[6] != 0 || p[7] != 0) {
            return unexpected(error("a reserved byte of a Bloom filter not zero", p[6] ? 6 : 7));
        }
        uint64_t m = detail::sketch_read64(p + 8);
        if (m < 64 || m % 64 != 0) {
            return unexpected(error("a Bloom filter's bits not a positive multiple of 64", 8));
        }
        if (m > uint64_t(MaxBits)) {
            return unexpected(error("a Bloom filter of more than 2^40 bits", 8));
        }
        if (m / 8 != bytes.size() - 16 || (bytes.size() - 16) % 8 != 0) {
            return unexpected(error("a Bloom filter's size does not match its bits", bytes.size()));
        }
        bloom_filter f(double(m), k, Shape{});
        uint64_t* w = f._s->words.data();
        for (size_t i = 0, n = f._s->words.size(); i < n; ++i) {
            w[i] = detail::sketch_read64(p + 16 + 8 * i);
        }
        return f;
    }

    void bloom_filter::_shape(double bits, unsigned hashes) {
        double m = bits < 64 ? 64 : bits;   // at most MaxBits: the callers refused more
        uint64_t words = (uint64_t(m) + 63) / 64;
        _s->bits = words * 64;
        _s->hashes = hashes;
        _s->words = dynamic_array<uint64_t>(size_t(words));
    }
}

namespace sgcl::inline v1::concurrent {
    double bloom_filter::false_positive_rate() const noexcept {
        double x = double(detail::bloom_popcount(_s->words.data(), _s->words.size()));
        return std::pow(x / double(_s->bits), double(_s->hashes));
    }

    void bloom_filter::clear() noexcept {
        uint64_t* w = _s->words.data();
        for (size_t i = 0, n = _s->words.size(); i < n; ++i) {
            atomic_ref<uint64_t>(w[i]).store(0, std::memory_order_relaxed);
        }
    }

    bloom_filter bloom_filter::clone() const {
        bloom_filter c(double(_s->bits), _s->hashes, Shape{});
        c.merge(*this);
        return c;
    }

    bloom_filter::bloom_filter(double bits, unsigned hashes, Shape)
    : _s(make_tracked<detail::BloomState>()) {
        _shape(bits, hashes);
    }
}

namespace sgcl::inline v1::concurrent {
    void bloom_filter::merge(const bloom_filter& other) {
        if (other._s->bits != _s->bits || other._s->hashes != _s->hashes) {
            throw std::invalid_argument("sgcl::concurrent::bloom_filter::merge: a filter of another shape");
        }
        uint64_t* mine = _s->words.data();
        const uint64_t* theirs = other._s->words.data();
        for (size_t i = 0, n = _s->words.size(); i < n; ++i) {
            uint64_t t = detail::sketch_load(theirs[i]);
            atomic_ref<uint64_t> w(mine[i]);
            if (t & ~w.load(std::memory_order_relaxed)) {
                w.fetch_or(t, std::memory_order_relaxed);
            }
        }
    }
}
