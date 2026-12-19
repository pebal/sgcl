//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/codec/detail/float_pixels.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/codec/detail/float_pixels.h>

#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::codec::detail {
    float float_at_least(double x) noexcept {
        float f = float(x);
        if (double(f) < x) {
            f = std::nextafter(f, 2.0f);
        }
        return f;
    }

    Srgb8Tables* make_srgb8_tables() noexcept {
        auto* t = new Srgb8Tables;
        for (unsigned k = 0; k < 256; ++k) {
            t->to_linear[k] = float(srgb_to_linear(k / 255.0));
        }
        t->thresholds[0] = 0.0f;
        for (unsigned k = 1; k < 256; ++k) {
            t->thresholds[k] = float_at_least(srgb_to_linear((k - 0.5) / 255.0));
        }
        t->thresholds[256] = 2.0f;
        unsigned k = 0;
        t->coarse[0] = 0;
        for (size_t i = 1; i < Srgb8Tables::Buckets; ++i) {
            const float low = std::bit_cast<float>(Srgb8Tables::Base + uint32_t(i - 1) * (1u << 15));
            while (k < 255 && t->thresholds[k + 1] <= low) {
                ++k;
            }
            t->coarse[i] = uint8_t(k);
        }
        return t;
    }

    const float* make_srgb16_table() noexcept {
        auto* t = new float[65536];
        for (unsigned k = 0; k < 65536; ++k) {
            t[k] = float(srgb_to_linear(k / 65535.0));
        }
        return t;
    }
}

namespace sgcl::inline v1::codec::detail {
    const Srgb8Tables& srgb8_tables() noexcept {
        static const Srgb8Tables* const t = make_srgb8_tables();
        return *t;
    }
}

namespace sgcl::inline v1::codec::detail {
    const float* srgb16_table() noexcept {
        static const float* const t = make_srgb16_table();
        return t;
    }
}
