//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/unique_deleter.h>

#include <memory>   // std::unique_ptr

namespace sgcl::inline v1::detail {
    template<class T>
    using UniquePtr = std::unique_ptr<T, UniqueDeleter>;
}
