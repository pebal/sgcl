//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/array.h>
#include <sgcl/core/detail/maker.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/page_info.h>
#include <sgcl/core/unique_ptr.h>

#include <type_traits>
#include <utility>

namespace sgcl::inline v1 {
    // noexcept as far as the allocation goes: running out of managed
    // memory ends the program (detail/page_allocator.h, object_allocator.h); only
    // T's constructor may throw
    template<class T, class ...A>
    SGCL_INLINE_HOT auto make_tracked(A&&... a) noexcept(detail::MakerBase::nothrow_constructible<std::remove_cv_t<T>, A...>) {
        static_assert(!std::is_array_v<T>, "Managed arrays are not a public type; use sgcl::vector");
        static_assert(!std::is_void_v<T>, "Cannot create an object of type void");
        static_assert(sizeof(detail::Array<sizeof(T)>) <= detail::PageDataSize, "Object is too large");
        return detail::MakerBase::adopt<T>(detail::MakerBase::make_object<T>(std::forward<A>(a)...));
    }
}
