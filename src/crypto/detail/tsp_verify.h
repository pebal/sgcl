//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): token::verify_digest's body,
// shared with the advanced signatures (detail/esig_core.h), which verify
// many tokens against one pool of intermediates
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/expected.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/hash_id.h>
#include <sgcl/crypto/tsp.h>

namespace sgcl::inline v1::crypto::detail::cms {
    class SignerIndex;
}

namespace sgcl::inline v1::crypto::tsp::detail {
    // token::verify_digest. pooled: o.chain.intermediates holds
    // o.certificates already and is the caller's to grow: the token's own
    // certificates are added to it (the pool keeps each once) rather than
    // a pool of o.certificates, o.chain.intermediates and the token's built
    // for the call, which made each of many tokens cost every certificate
    // of the signature (the review of c1-g13's C1)
    // signers: o.certificates indexed (the caller's, made once), for a token
    // that does not carry its signer's certificate
    SGCL_API expected<verified, error> verify_token_digest(const token& t, hash_id hash, span<const byte> digest, const verify_options& o, bool pooled,
                                                           const crypto::detail::cms::SignerIndex* signers = nullptr);
}
