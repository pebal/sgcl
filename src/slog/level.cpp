//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/slog/level.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/slog/level.h>

#include <cstddef>

namespace sgcl::inline v1::slog {
    namespace detail {
        size_t level_text(char* out, level l) noexcept {
            int v = int(l);
            const char* name;
            int base;
            if (v < int(level::info)) {
                name = "DEBUG";
                base = int(level::debug);
            } else if (v < int(level::warn)) {
                name = "INFO";
                base = int(level::info);
            } else if (v < int(level::error)) {
                name = "WARN";
                base = int(level::warn);
            } else {
                name = "ERROR";
                base = int(level::error);
            }
            size_t n = 0;
            while (name[n]) {
                out[n] = name[n];
                ++n;
            }
            int d = v - base;
            if (d != 0) {
                out[n++] = d < 0 ? '-' : '+';
                unsigned a = unsigned(d < 0 ? -d : d);
                char digits[4];
                int k = 0;
                do {
                    digits[k++] = char('0' + a % 10);
                    a /= 10;
                } while (a);
                while (k) {
                    out[n++] = digits[--k];
                }
            }
            return n;
        }
    }
}
