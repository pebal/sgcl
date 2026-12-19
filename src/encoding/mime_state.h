//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/encoding/mime.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/core/aliases.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/mime.h>

namespace sgcl::inline v1::encoding {
    namespace detail {
        struct MimeData {
            string type;
            string subtype;
            // the parse's vector's buffer taken over, the elements dying with
            // it: a slice params() gave outlives the type
            // (detail::VectorRelease, DESIGN 1069)
            slice<const mime::parameter> params;
        };
    }
}
namespace sgcl::inline v1::encoding {
    namespace detail {
        struct DataUrlData {
            mime type;
            vector<byte> bytes;
        };
    }
}
