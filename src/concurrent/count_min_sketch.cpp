//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/concurrent/count_min_sketch.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/concurrent/count_min_sketch.h>
#include <sgcl/concurrent/detail/sketch.h>
#include <sgcl/concurrent/error.h>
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
#include <stdexcept>

namespace sgcl::inline v1::concurrent {
    count_min_sketch::count_min_sketch(double epsilon, double delta)
    : _s(make_tracked<detail::CmsState>()) {
        if (!(epsilon > 0 && epsilon < 1) || !(delta > 0 && delta < 1)) {
            throw std::invalid_argument("sgcl::concurrent::count_min_sketch: epsilon and delta in (0, 1)");
        }
        const double width = std::ceil(2.718281828459045 / epsilon);
        const double depth = std::ceil(std::log(1 / delta));
        if (!(depth <= 64) || !(width * depth <= double(uint64_t(1) << 40))) {
            throw std::invalid_argument("sgcl::concurrent::count_min_sketch: epsilon or delta too small (a depth of at most 64, at most 2^40 counters)");
        }
        _shape(uint64_t(width), uint64_t(depth));
    }

    count_min_sketch count_min_sketch::with_size(size_t width, size_t depth) {
        if (width < 1 || depth < 1 || depth > 64 || width > (size_t(1) << 40) / depth) {
            throw std::invalid_argument("sgcl::concurrent::count_min_sketch: a width of at least 1, a depth from 1 to 64");
        }
        return count_min_sketch(width, depth, Shape{});
    }

    auto count_min_sketch::to_bytes() const -> vector<byte> {
        size_t n = _s->counters.size();
        vector<byte> out(32 + 8 * n);
        unsigned char* p = reinterpret_cast<unsigned char*>(out.data());
        p[0] = 'S';
        p[1] = 'G';
        p[2] = 'C';
        p[3] = 'M';
        p[4] = detail::SketchVersion;
        detail::sketch_le64(_s->width, p + 8);
        detail::sketch_le64(_s->depth, p + 16);
        detail::sketch_le64(detail::sketch_load(_s->total), p + 24);
        const uint64_t* c = _s->counters.data();
        for (size_t i = 0; i < n; ++i) {
            detail::sketch_le64(detail::sketch_load(c[i]), p + 32 + 8 * i);
        }
        return out;
    }

    expected<count_min_sketch, error> count_min_sketch::from_bytes(const slice<const byte>& bytes) noexcept {
        if (auto e = detail::sketch_check_header(bytes, "SGCM", 32)) {
            return unexpected(*e);
        }
        const unsigned char* p = reinterpret_cast<const unsigned char*>(bytes.data());
        for (size_t i = 5; i < 8; ++i) {
            if (p[i] != 0) {
                return unexpected(error("a reserved byte of a count-min sketch not zero", i));
            }
        }
        uint64_t width = detail::sketch_read64(p + 8);
        uint64_t depth = detail::sketch_read64(p + 16);
        if (width < 1 || width > (uint64_t(1) << 40)) {
            return unexpected(error("a count-min sketch's width from 1 to 2^40", 8));
        }
        if (depth < 1 || depth > 64) {
            return unexpected(error("a count-min sketch's depth from 1 to 64", 16));
        }
        if ((bytes.size() - 32) % 8 != 0 || (bytes.size() - 32) / 8 != width * depth) {
            return unexpected(error("a count-min sketch's size does not match its shape", bytes.size()));
        }
        count_min_sketch s(size_t(width), size_t(depth), Shape{});
        s._s->total = detail::sketch_read64(p + 24);
        uint64_t* c = s._s->counters.data();
        for (size_t i = 0, n = s._s->counters.size(); i < n; ++i) {
            c[i] = detail::sketch_read64(p + 32 + 8 * i);
        }
        return s;
    }
}

namespace sgcl::inline v1::concurrent {
    void count_min_sketch::clear() noexcept {
        uint64_t* c = _s->counters.data();
        for (size_t i = 0, n = _s->counters.size(); i < n; ++i) {
            std::atomic_ref<uint64_t>(c[i]).store(0, std::memory_order_relaxed);
        }
        std::atomic_ref<uint64_t>(_s->total).store(0, std::memory_order_relaxed);
    }

    count_min_sketch count_min_sketch::clone() const {
        count_min_sketch c(size_t(_s->width), size_t(_s->depth), Shape{});
        c.merge(*this);
        return c;
    }

    count_min_sketch::count_min_sketch(size_t width, size_t depth, Shape)
    : _s(make_tracked<detail::CmsState>()) {
        _shape(width, depth);
    }

    void count_min_sketch::_shape(uint64_t width, uint64_t depth) {
        _s->width = width < 1 ? 1 : width;
        _s->depth = depth < 1 ? 1 : depth > 64 ? 64 : depth;
        _s->counters = dynamic_array<uint64_t>(size_t(_s->width * _s->depth));
    }
}

namespace sgcl::inline v1::concurrent {
    void count_min_sketch::merge(const count_min_sketch& other) {
        if (other._s->width != _s->width || other._s->depth != _s->depth) {
            throw std::invalid_argument("sgcl::concurrent::count_min_sketch::merge: a sketch of another shape");
        }
        uint64_t* mine = _s->counters.data();
        const uint64_t* theirs = other._s->counters.data();
        for (size_t i = 0, n = _s->counters.size(); i < n; ++i) {
            if (uint64_t t = detail::sketch_load(theirs[i])) {
                std::atomic_ref<uint64_t>(mine[i]).fetch_add(t, std::memory_order_relaxed);
            }
        }
        std::atomic_ref<uint64_t>(_s->total).fetch_add(detail::sketch_load(other._s->total), std::memory_order_relaxed);
    }
}
