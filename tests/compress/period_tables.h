//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Tables of records as a program's binary holds them, every shape drawn from
// one seed by splitmix64: records of 4, 8, 12 or 16 bytes, a little-endian
// 32-bit counter rising by a drawn step, then constant bytes, so that the
// bytes repeat every record but for the counter's low byte (and the next on
// a carry); one to three tables, each with constants of its own, after a
// run of code-like bytes (a skewed alphabet) or none. The optimal parser's
// prices wrapped below 0 on such data, and the frames of three of these
// shapes did not decode to their input (DESIGN 1497: seeds 711, 238, 560).
// Used by tests/compress/zstd.cpp and tests/compress/fuzz/zstd_fuzz.cpp.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>

namespace compress_test {
    class PeriodTables {
    public:
        explicit PeriodTables(uint64_t seed) noexcept
        : _state(seed) {
        }

        // The input of the seed
        std::string make() {
            static constexpr size_t Periods[] = {8, 8, 8, 12, 16, 4};
            static constexpr size_t Sizes[] = {16384, 32768, 65536, 131072, 262144};
            static constexpr size_t Prefixes[] = {0, 0, 4096, 32768};
            static constexpr uint32_t Spans[] = {16, 64, 128, 256, 1024};
            const size_t period = Periods[_next() % 6];
            const size_t size = Sizes[_next() % 5];
            const size_t prefix = Prefixes[_next() % 4];
            const uint32_t least = uint32_t(1 + _next() % 64);
            const uint32_t span = Spans[_next() % 5];
            const size_t tables = size_t(1 + _next() % 3);
            std::string out;
            out.reserve(size + period);
            for (size_t i = 0; i < std::min(prefix, size / 2); ++i) {
                const uint64_t r = _next();
                out.push_back(char((r & 0x100) ? (r & 0x1F) : ((r >> 16) & 0xFF)));
            }
            uint32_t counter = uint32_t(_next() & 0xFFFFFF);
            const size_t per_table = (size - out.size()) / tables;
            for (size_t t = 0; t < tables; ++t) {
                char constant[12];
                for (size_t k = 0; k < period - 4; ++k) {
                    constant[k] = char(_next() & 0xFF);
                }
                const size_t end = out.size() + per_table;
                while (out.size() < end) {
                    counter += least + uint32_t(_next() % span);
                    for (unsigned k = 0; k < 4; ++k) {
                        out.push_back(char((counter >> (8 * k)) & 0xFF));
                    }
                    out.append(constant, period - 4);
                }
            }
            if (out.size() > size) {
                out.resize(size);
            }
            return out;
        }

    private:
        uint64_t _next() noexcept {
            _state += 0x9E3779B97F4A7C15ull;
            uint64_t z = _state;
            z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
            z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
            return z ^ (z >> 31);
        }

        uint64_t _state;
    };
}
