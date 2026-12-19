//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/core/detail/env.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/env.h>

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

namespace sgcl::inline v1::detail {
    unsigned env_unsigned(const char* name, unsigned fallback) noexcept {
        const char* text = std::getenv(name);
        if (!text || !*text) {
            return fallback;
        }
        // a digit first: strtoull skips white space and takes a sign, so
        // " -0" read as 0 and "+5" as 5 (audit core-cont 5)
        if (!env_digit(text[0])) {
            std::fprintf(stderr, "[sgcl] %s=%s ignored: not a number\n", name, text);
            return fallback;
        }
        char* end = nullptr;
        errno = 0;
        unsigned long long value = std::strtoull(text, &end, 10);
        if (errno || end == text || *end || value > 0xFFFFFFFFull) {
            std::fprintf(stderr, "[sgcl] %s=%s ignored: not a number\n", name, text);
            return fallback;
        }
        return unsigned(value);
    }

    EnvSize env_size_or_percent(const char* name) noexcept {
        EnvSize out;
        const char* text = std::getenv(name);
        if (!text || !*text) {
            return out;
        }
        char* end = nullptr;
        errno = 0;
        unsigned long long value = std::strtoull(text, &end, 10);
        // a digit first (env_digit): " -1" read 2^64 - 1, a ceiling of
        // everything, and no line said so (audit core-cont 5)
        bool ok = env_digit(text[0]) && !errno && end != text && value != 0;
        uint64_t scale = 1;
        bool percent = false;
        if (ok && *end) {
            switch (*end) {
                case 'k': case 'K': scale = uint64_t(1) << 10; break;
                case 'm': case 'M': scale = uint64_t(1) << 20; break;
                case 'g': case 'G': scale = uint64_t(1) << 30; break;
                case '%': percent = true; break;
                default: ok = false; break;
            }
            if (ok && end[1]) {
                ok = false;   // one suffix, nothing after it
            }
        }
        if (ok && percent && value > 100) {
            ok = false;
        }
        if (ok && !percent && value > ~uint64_t(0) / scale) {
            ok = false;
        }
        if (!ok) {
            std::fprintf(stderr, "[sgcl] %s=%s ignored: bytes (K, M, G) or a percentage (1%%..100%%)\n", name, text);
            return out;
        }
        out.set = true;
        out.percent = percent;
        out.value = percent ? value : value * scale;
        return out;
    }
}
