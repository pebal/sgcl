//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/string.h>
#include <sgcl/crypto/jose.h>
#include <sgcl/encoding/json.h>

// The library's own (src/, never installed): the state of the types of
// sgcl/net/acme/key.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)

namespace sgcl::inline v1::net::acme {
    namespace detail {
        struct KeyState {
            crypto::jose::jwk key;
            string jwk;
            encoding::json jwk_value;
            string thumbprint;
            const char* alg = "ES256";

            explicit KeyState(const crypto::jose::jwk& k) noexcept
            : key(k) {
            }
        };
    }
}
