//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/settings.h>
#include <sgcl/core/string.h>

#include <cstdint>

namespace sgcl::inline v1::codec {
    // A symbol's place in a structured append: a message too long for one
    // symbol, spread over several that a reader joins (QR's structured
    // append, Data Matrix's and Aztec's, Macro PDF417's control block).
    // What qr::part and barcode::part give of a symbol read.
    struct structured_append {
        uint32_t index = 0;   // the symbol's position in the sequence, from 0
        uint32_t count = 0;   // the symbols of the sequence; 0 when the symbol does not say
        string id;            // what ties the sequence's symbols together: QR's parity and Data Matrix's file id
                              // in decimal, Aztec's message id, Macro PDF417's file id
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::codec::structured_append) == 16);
    static_assert(alignof(sgcl::codec::structured_append) == 8);
}
#endif
// ABI layout end
