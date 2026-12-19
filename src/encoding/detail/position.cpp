//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/encoding/detail/position.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/encoding/detail/position.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace sgcl::inline v1::encoding::detail {
    TextPosition position_of(std::string_view text, uint64_t offset) noexcept {
        size_t end = offset < text.size() ? size_t(offset) : text.size();
        auto first = text.data();
        auto last = first + end;
        // A count of one byte, which the compiler turns into a vector
        // loop by itself
        auto lines = std::count(first, last, '\n');
        auto start = first;
        for (auto p = last; p != first; --p) {
            if (p[-1] == '\n') {
                start = p;
                break;
            }
        }
        uint32_t column = 1;
        for (auto p = start; p != last; ++p) {
            column += (uint8_t(*p) & 0xC0) != 0x80;
        }
        return TextPosition{uint32_t(lines + 1), column};
    }
}
