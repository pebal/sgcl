//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/math/algebra.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/math/algebra.h>

#include <cmath>

namespace sgcl::inline v1::math {
    mat4 mat4::rotation(const vec3& axis, float radians) noexcept {
        vec3 n = axis.normalized();
        if (n.length_squared() == 0) {
            return {};
        }
        float s = std::sin(radians);
        float c = std::cos(radians);
        float t = 1 - c;
        // Rodrigues: c·I + s·[n]× + t·n nᵀ
        return {{t * n.x * n.x + c, t * n.x * n.y + s * n.z, t * n.x * n.z - s * n.y, 0},
                {t * n.x * n.y - s * n.z, t * n.y * n.y + c, t * n.y * n.z + s * n.x, 0},
                {t * n.x * n.z + s * n.y, t * n.y * n.z - s * n.x, t * n.z * n.z + c, 0},
                {0, 0, 0, 1}};
    }

    mat4 mat4::look_at(const vec3& eye, const vec3& target, const vec3& up) noexcept {
        vec3 f = (target - eye).normalized();   // forward, the camera's -z
        vec3 s = f.cross(up).normalized();      // right, its x
        vec3 u = s.cross(f);                    // its y
        return {{s.x, u.x, -f.x, 0}, {s.y, u.y, -f.y, 0}, {s.z, u.z, -f.z, 0}, {-s.dot(eye), -u.dot(eye), f.dot(eye), 1}};
    }

    mat4 mat4::perspective(float fov_y, float aspect, float z_near, float z_far) noexcept {
        float y = 1 / std::tan(fov_y / 2);
        float x = y / aspect;
        // z_clip / w_clip from 0 at -z_near to 1 at -z_far, w_clip = -z_eye
        float a = std::isinf(z_far) ? -1 : z_far / (z_near - z_far);
        float b = std::isinf(z_far) ? -z_near : z_near * z_far / (z_near - z_far);
        return {{x, 0, 0, 0}, {0, y, 0, 0}, {0, 0, a, -1}, {0, 0, b, 0}};
    }

    float mat4::determinant() const noexcept {
        const mat4& m = *this;
        auto e = [&](int r, int c) {
            return double(m(r, c));
        };
        double s0 = e(0, 0) * e(1, 1) - e(1, 0) * e(0, 1);
        double s1 = e(0, 0) * e(1, 2) - e(1, 0) * e(0, 2);
        double s2 = e(0, 0) * e(1, 3) - e(1, 0) * e(0, 3);
        double s3 = e(0, 1) * e(1, 2) - e(1, 1) * e(0, 2);
        double s4 = e(0, 1) * e(1, 3) - e(1, 1) * e(0, 3);
        double s5 = e(0, 2) * e(1, 3) - e(1, 2) * e(0, 3);
        double c5 = e(2, 2) * e(3, 3) - e(3, 2) * e(2, 3);
        double c4 = e(2, 1) * e(3, 3) - e(3, 1) * e(2, 3);
        double c3 = e(2, 1) * e(3, 2) - e(3, 1) * e(2, 2);
        double c2 = e(2, 0) * e(3, 3) - e(3, 0) * e(2, 3);
        double c1 = e(2, 0) * e(3, 2) - e(3, 0) * e(2, 2);
        double c0 = e(2, 0) * e(3, 1) - e(3, 0) * e(2, 1);
        return float(s0 * c5 - s1 * c4 + s2 * c3 + s3 * c2 - s4 * c1 + s5 * c0);
    }
}
