//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <sgcl/compress/detail/counted_engine.h>
#include <src/core/detail/counted_memory.h>

#include <cstddef>
#include <utility>

namespace sgcl::inline v1::compress::detail {
    // The engines lie in public headers, which cannot include the counted
    // allocator's header of src/ (DESIGN 1400, decision 1): their holders
    // reach its counted_note through this one call
    void counted_engine_note(ptrdiff_t bytes) noexcept {
        sgcl::detail::counted_note(bytes);
    }

    CountedBytes& CountedBytes::operator=(CountedBytes&& other) noexcept {
        CountedBytes taken(std::move(other));   // its destructor gives back the figure held here before
        std::swap(_noted, taken._noted);
        return *this;
    }
}
