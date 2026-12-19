//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The tag of ECDSA's deterministic signature, which the private keys of
// p256.h, p384.h and p521.h take: a public header of its own, so that none
// of the three includes another (DESIGN 1036)
#pragma once

namespace sgcl::inline v1::crypto {
    // The tag of ECDSA's deterministic signature (RFC 6979 without the
    // random bytes): sign_digest(digest, crypto::deterministic)
    struct deterministic_t {
        explicit deterministic_t() = default;
    };
    inline constexpr deterministic_t deterministic{};
}
