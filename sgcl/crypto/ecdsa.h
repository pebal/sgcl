//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// IWYU pragma: begin_exports (ECDSA's umbrella: the three curves' headers are its API)
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/p384.h>
#include <sgcl/crypto/p521.h>
// IWYU pragma: end_exports

// ECDSA (FIPS 186-5 §6) over the NIST curves, Go's crypto/ecdsa: the keys
// are p256::private_key, p384::private_key and p521::private_key, their
// public keys verify.
// Signing takes a digest the program made (sign_digest), not a message:
// ECDSA signs any digest, its leftmost bits as many as the curve's order
// has; the signature is DER (Go's SignASN1) or r || s (sign_digest_raw).
// k is RFC 6979's, hedged with random bytes as Go does it.
// The implementation has not been through an independent cryptographic
// audit. README: docs/sgcl/crypto/ecdsa.md
