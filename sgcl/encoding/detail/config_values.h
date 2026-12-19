//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/maker.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/unique_ptr.h>

#include <cstddef>
#include <cstdint>
#include <string_view>

// What the configuration formats (dotenv, ini) share: their entries in one
// managed buffer, and the typed reading of a value's text
namespace sgcl::inline v1::encoding::detail {
    using namespace sgcl::detail;

    // A managed buffer of copies of the n T's, its owner; none for n == 0
    template<class T>
    tracked_ptr<const void> config_buffer(const T* first, size_t n) noexcept {
        tracked_ptr<const void> owner;
        if (n) {
            auto u = unique_ptr<T>(Maker<T[]>::make_tracked_data(n));
            T* p = u.get();
            for (size_t i = 0; i < n; ++i) {
                Maker<T>::construct(p + i, first[i]);
            }
            owner = std::move(u);
        }
        return owner;
    }

    // A managed buffer of the n T's make(i) gives, made in place: no
    // staging vector of them first
    template<class T, class Make>
    tracked_ptr<const void> config_buffer_made(size_t n, Make&& make) {
        tracked_ptr<const void> owner;
        if (n) {
            auto u = unique_ptr<T>(Maker<T[]>::make_tracked_data(n));
            T* p = u.get();
            for (size_t i = 0; i < n; ++i) {
                Maker<T>::construct(p + i, make(i));
            }
            owner = std::move(u);
        }
        return owner;
    }

    SGCL_INLINE_HOT std::string_view config_trim(std::string_view s) noexcept {
        while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) {
            s.remove_prefix(1);
        }
        while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) {
            s.remove_suffix(1);
        }
        return s;
    }

    // A decimal integer with an optional sign, blanks around it passed over
    SGCL_API optional<int64_t> config_int(std::string_view s) noexcept;

    // A decimal float (inf and nan among them), blanks around it passed over
    SGCL_API optional<double> config_double(std::string_view s) noexcept;

    // true, yes, on, 1 and false, no, off, 0, in any case (configparser's
    // getboolean)
    SGCL_API optional<bool> config_bool(std::string_view s) noexcept;
}
