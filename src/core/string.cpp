//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/core/string.h that are neither templates, hot nor short
// (DESIGN 572: compile time)
#include <sgcl/core/string.h>

#include <cstddef>
#include <string_view>
#include <system_error>

namespace sgcl::inline v1::detail {

    number_error number_failure(std::string_view text, const char* end, std::errc ec) noexcept {
        if (text.empty()) {
            return number_error(number_error::reason::empty, 0);
        }
        if (ec == std::errc::result_out_of_range) {
            return number_error(number_error::reason::out_of_range, size_t(end - text.data()));   // from_chars gives where the number ends
        }
        if (ec != std::errc()) {
            return number_error(number_error::reason::not_a_number, 0);
        }
        return number_error(number_error::reason::trailing, size_t(end - text.data()));
    }
}
