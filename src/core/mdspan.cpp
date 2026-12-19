//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The throws of mdslice (sgcl/core/mdspan.h), out of line (DESIGN 572)
#include <sgcl/core/aliases.h>
#include <sgcl/core/mdspan.h>

namespace sgcl::inline v1::detail {
    void throw_mdslice_shape() {
        throw length_error("sgcl::mdslice: the product of the extents is not the slice's size");
    }

    void throw_mdslice_reach() {
        throw length_error("sgcl::mdslice: the extents and strides reach past the slice");
    }

    void throw_mdslice_index() {
        throw out_of_range("sgcl::mdslice: an index past its extent");
    }
}
