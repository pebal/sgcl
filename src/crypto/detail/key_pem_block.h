//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the private key's block of a PEM
// text, found and not yet decoded, which key_pem.cpp and pkcs8.cpp share

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/expected.h>
#include <sgcl/crypto/error.h>

#include <string_view>

namespace sgcl::inline v1::crypto::detail {
    struct KeyPemBlock {
        std::string_view label;   // one of KeyLabels, or "ENCRYPTED PRIVATE KEY"
        std::string_view body;    // between the BEGIN and the END line: headers (RFC 1421) and base64
        bool encrypted = false;   // an ENCRYPTED PRIVATE KEY
    };

    // The first block of a private key's label, as read_key_pem finds it
    SGCL_API expected<KeyPemBlock, error> find_key_pem(span<const byte> text, std::string_view prefix) noexcept;
}
