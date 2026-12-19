//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/core/detail/string_data.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/maker.h>
#include <sgcl/core/detail/metadata.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/string_data.h>
#include <sgcl/core/detail/type_info.h>
#include <sgcl/core/unique_ptr.h>

#include <atomic>
#include <cstddef>
#include <cstdio>
#include <exception>

namespace sgcl::inline v1::detail {
    alignas(config::cache_line_size) constinit std::atomic<unsigned> StringPools::slots[StringClassCount] = {};

    alignas(config::cache_line_size) constinit std::atomic<Metadata*> StringPools::metadata[StringClassCount] = {};

    void StringMaker::string_fill_past_bound(size_t used, size_t bound) noexcept {
        std::fprintf(stderr, "sgcl: a string's fill wrote %zu characters into room for %zu\n", used, bound);
        std::terminate();
    }

    auto StringMaker::_unfilled_large(size_t bytes) noexcept -> Slot {
        for (size_t i = 0; i < StringLargeClasses; ++i) {
            if (bytes <= string_large_class(i)) {
                return make_unfilled_slot((unsigned)(StringSmallClasses + i));
            }
        }
        // never traced, so never a pointer in it (string_data.h, DESIGN 679)
        static_assert(!TypeInfo<StringByte>::MayContainTracked && TypeInfo<StringByte>::IsString);
        return Slot(unique_ptr<StringByte>(Maker<StringByte[]>::make_tracked_data(bytes)));
    }
}
