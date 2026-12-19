//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/math/geometry.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/math/geometry.h>

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace sgcl::inline v1::math {
    int_rect rect::rounded_out() const noexcept {
        auto edge = [](float v, bool up) {
            double e = up ? std::ceil(double(v)) : std::floor(double(v));
            return int64_t(std::clamp(e, double(INT32_MIN), double(INT32_MAX)));
        };
        int64_t l = edge(x, false);
        int64_t t = edge(y, false);
        int64_t r = std::max(edge(x + width, true), l);
        int64_t b = std::max(edge(y + height, true), t);
        return {int32_t(l), int32_t(t), int32_t(std::min<int64_t>(r - l, INT32_MAX)), int32_t(std::min<int64_t>(b - t, INT32_MAX))};
    }

    auto affine::apply(const rect& r) const noexcept -> rect {
        point p[4] = {apply(point(r.x, r.y)), apply(point(r.right(), r.y)), apply(point(r.x, r.bottom())),
                      apply(point(r.right(), r.bottom()))};
        float l = std::min({p[0].x, p[1].x, p[2].x, p[3].x});
        float t = std::min({p[0].y, p[1].y, p[2].y, p[3].y});
        float rr = std::max({p[0].x, p[1].x, p[2].x, p[3].x});
        float bb = std::max({p[0].y, p[1].y, p[2].y, p[3].y});
        return {l, t, rr - l, bb - t};
    }
}
