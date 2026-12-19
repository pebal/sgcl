//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the reading of a PEM block over
// a view of the text, which pem::parse and the readers of other modules (the
// certificate pool of crypto/x509.h) share. The block's bytes are decoded
// straight into the room the caller gives, the type and the place are views
// of the text: a reading that keeps no block (the pool keeps a certificate's
// DER, not the block) makes no managed string and no managed buffer of it
// (the memory survey of 2026-10-11, K5)

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/expected.h>
#include <sgcl/encoding/error.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace sgcl::inline v1::encoding::detail {
    // The header lines of RFC 1421 as read: a name and a value, trimmed as
    // pem::headers() holds them only after pem_trim of the value
    using PemHeaders = std::vector<pair<std::string, std::string>>;

    // Room for n bytes of a block, given by the caller: the bytes are
    // written there and then counted (PemBlock::size)
    using PemRoom = uint8_t* (*)(void* context, size_t n);

    struct PemBlock {
        bool found = false;      // false: no BEGIN line at or after from
        std::string_view label;  // the type, a view of the text
        size_t size = 0;         // the bytes written into the room
        size_t next = 0;         // where the text after the block starts
    };

    // The block that starts first at or after from, read as pem::parse
    // reads it: its headers appended to headers, its bytes decoded into the
    // room. An error has its offset in v and its line and column in v.
    // Throws logic_error only when the room's decoding overruns the bound
    // it was given (never: the bound is the base64's)
    SGCL_API expected<PemBlock, error> pem_block(std::string_view v, size_t from, PemHeaders& headers, PemRoom room, void* context);
}
