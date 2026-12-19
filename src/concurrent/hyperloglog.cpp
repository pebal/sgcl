//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/concurrent/hyperloglog.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/concurrent/detail/sketch.h>
#include <sgcl/concurrent/error.h>
#include <sgcl/concurrent/hyperloglog.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/dynamic_array.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/vector.h>

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>

namespace sgcl::inline v1::concurrent {
    namespace detail {
        void hll_histogram(const uint8_t* r, size_t m, uint32_t out[66]) noexcept {
            uint32_t c[4][66] = {};
            size_t i = 0;
            for (; i < m && (reinterpret_cast<uintptr_t>(r + i) & 7) != 0; ++i) {
                ++c[0][hll_load(r[i])];
            }
            for (; i + 8 <= m; i += 8) {
                uint64_t w = sketch_load(*reinterpret_cast<const uint64_t*>(r + i));   // the registers' bytes, little-endian
                ++c[0][w & 0xff];
                ++c[1][w >> 8 & 0xff];
                ++c[2][w >> 16 & 0xff];
                ++c[3][w >> 24 & 0xff];
                ++c[0][w >> 32 & 0xff];
                ++c[1][w >> 40 & 0xff];
                ++c[2][w >> 48 & 0xff];
                ++c[3][w >> 56];
            }
            for (; i < m; ++i) {
                ++c[0][hll_load(r[i])];
            }
            for (int k = 0; k < 66; ++k) {
                out[k] = c[0][k] + c[1][k] + c[2][k] + c[3][k];
            }
        }

        double hll_sigma(double x) noexcept {
            if (x == 1) {
                return std::numeric_limits<double>::infinity();
            }
            double y = 1, z = x, previous;
            do {
                x *= x;
                previous = z;
                z += x * y;
                y += y;
            } while (z != previous);
            return z;
        }

        double hll_tau(double x) noexcept {
            if (x == 0 || x == 1) {
                return 0;
            }
            double y = 1, z = 1 - x, previous;
            do {
                x = std::sqrt(x);
                previous = z;
                y *= 0.5;
                z -= (1 - x) * (1 - x) * y;
            } while (z != previous);
            return z / 3;
        }
    }

    hyperloglog::hyperloglog(unsigned precision)
    : _s(make_tracked<detail::HllState>()) {
        if (precision < 4 || precision > 18) {
            throw std::invalid_argument("sgcl::concurrent::hyperloglog: a precision from 4 to 18");
        }
        _s->precision = precision;
        _s->registers = dynamic_array<uint8_t>(size_t(1) << precision);
    }

    double hyperloglog::estimate() const noexcept {
        const unsigned p = _s->precision;
        const unsigned q = 64 - p;
        uint32_t counts[66] = {};
        const size_t m = _s->registers.size();
        detail::hll_histogram(_s->registers.data(), m, counts);
        double dm = double(m);
        double z = dm * detail::hll_tau(1 - double(counts[q + 1]) / dm);
        for (unsigned k = q; k >= 1; --k) {
            z = 0.5 * (z + double(counts[k]));
        }
        z += dm * detail::hll_sigma(double(counts[0]) / dm);
        constexpr double AlphaInf = 0.7213475204444817;   // 1 / (2 ln 2)
        return AlphaInf * dm * dm / z;
    }

    auto hyperloglog::to_bytes() const -> vector<byte> {
        size_t m = _s->registers.size();
        vector<byte> out(8 + m);
        unsigned char* o = reinterpret_cast<unsigned char*>(out.data());
        o[0] = 'S';
        o[1] = 'G';
        o[2] = 'H';
        o[3] = 'L';
        o[4] = detail::SketchVersion;
        o[5] = (unsigned char)_s->precision;
        const uint8_t* r = _s->registers.data();
        for (size_t i = 0; i < m; ++i) {
            o[8 + i] = detail::hll_load(r[i]);
        }
        return out;
    }

    expected<hyperloglog, error> hyperloglog::from_bytes(const slice<const byte>& bytes) noexcept {
        if (auto e = detail::sketch_check_header(bytes, "SGHL", 8)) {
            return unexpected(*e);
        }
        const unsigned char* p = reinterpret_cast<const unsigned char*>(bytes.data());
        unsigned precision = p[5];
        if (precision < 4 || precision > 18) {
            return unexpected(error("a HyperLogLog's precision from 4 to 18", 5));
        }
        if (p[6] != 0 || p[7] != 0) {
            return unexpected(error("a reserved byte of a HyperLogLog not zero", p[6] ? 6 : 7));
        }
        size_t m = size_t(1) << precision;
        if (bytes.size() - 8 != m) {
            return unexpected(error("a HyperLogLog's size does not match its precision", bytes.size()));
        }
        unsigned most = 64 - precision + 1;
        for (size_t i = 0; i < m; ++i) {
            if (p[8 + i] > most) {
                return unexpected(error("a HyperLogLog's register past the most a hash gives", 8 + i));
            }
        }
        hyperloglog h(precision);
        uint8_t* r = h._s->registers.data();
        for (size_t i = 0; i < m; ++i) {
            r[i] = p[8 + i];
        }
        return h;
    }
}

namespace sgcl::inline v1::concurrent {
    void hyperloglog::clear() noexcept {
        uint8_t* r = _s->registers.data();
        for (size_t i = 0, m = _s->registers.size(); i < m; ++i) {
            std::atomic_ref<uint8_t>(r[i]).store(0, std::memory_order_relaxed);
        }
    }

    hyperloglog hyperloglog::clone() const {
        hyperloglog c(_s->precision);
        c.merge(*this);
        return c;
    }
}

namespace sgcl::inline v1::concurrent {
    void hyperloglog::merge(const hyperloglog& other) {
        if (other._s->precision != _s->precision) {
            throw std::invalid_argument("sgcl::concurrent::hyperloglog::merge: a sketch of another precision");
        }
        uint8_t* mine = _s->registers.data();
        const uint8_t* theirs = other._s->registers.data();
        const size_t m = _s->registers.size();
        size_t i = 0;
#if defined(__aarch64__) && !defined(SGCL_CONCURRENT_PORTABLE) && !SGCL_SKETCH_TSAN
        for (; i + 16 <= m; i += 16) {   // the 16 registers compared at once, a CAS only where the other is higher (plain loads beside the adds: a register only ever rises, and the CAS below settles it)
            uint8x16_t t = vld1q_u8(theirs + i);
            uint8x16_t higher = vcgtq_u8(t, vld1q_u8(mine + i));
            if (vmaxvq_u8(higher) == 0) {
                continue;
            }
            for (size_t j = i; j < i + 16; ++j) {
                detail::hll_raise(mine[j], detail::hll_load(theirs[j]));
            }
        }
#endif
        for (; i < m; ++i) {
            detail::hll_raise(mine[i], detail::hll_load(theirs[i]));
        }
    }
}
