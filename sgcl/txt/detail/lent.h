//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/lent.h>

// The thread's lent scratch lives in core (core/detail/lent.h: the formats
// of encoding use it too); txt names it as its own
namespace sgcl::inline v1::txt::detail {
    using sgcl::detail::LentKeep;
    using sgcl::detail::LentThreadKeep;
    using sgcl::detail::LentSlots;
    using sgcl::detail::ScratchVector;
    using sgcl::detail::IsScratchVector;
    using sgcl::detail::lent_arrays;
    using sgcl::detail::lent_kept_bytes;
    using sgcl::detail::Lent;
}
