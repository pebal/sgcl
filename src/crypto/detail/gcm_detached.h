//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): AES-GCM whose tag lies apart
// from its ciphertext, as CMS's AuthEnvelopedData (RFC 5083: the
// ciphertext in the EncryptedContentInfo, the tag in the mac field after
// it) and JWE (RFC 7516: the ciphertext and the tag two parts of the
// compact form) keep them. aes_gcm's seal and open take one buffer of the
// ciphertext and its tag, so the formats joined them into a copy of the
// whole ciphertext to open it, and split a sealed copy to write it (the
// memory survey of 2026-10-11, K2: 2-3 bytes a ciphertext byte). These
// work where the bytes lie: the content sealed into the output's place for
// it, the ciphertext opened from the input into the plaintext.
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>   // SGCL_API

#include <cstddef>

namespace sgcl::inline v1::crypto::detail {
    // plaintext sealed under key (16, 24 or 32 bytes) and the 12-byte
    // nonce: plaintext.size() bytes of ciphertext at out (which may be the
    // plaintext itself), 16 bytes of tag at tag. A key of another size is
    // std::invalid_argument, a plaintext past aes_gcm::max_plaintext_size
    // std::length_error, as aes_gcm's seal
    SGCL_API void gcm_seal_apart(span<const byte> key, span<const byte> nonce, span<const byte> plaintext, span<const byte> aad,
                                 unsigned char* out, unsigned char* tag);

    // ciphertext and its 16-byte tag checked under key and the 12-byte
    // nonce, then opened into out (ciphertext.size() bytes, which may be
    // the ciphertext itself). False, with out's bytes zeroed, for a tag
    // that does not match, a key of another size than AES's, a nonce of
    // another than 12 bytes or a ciphertext past aes_gcm::max_plaintext_size
    [[nodiscard]] SGCL_API bool gcm_open_apart(span<const byte> key, span<const byte> nonce, span<const byte> ciphertext,
                                               const unsigned char* tag, span<const byte> aad, unsigned char* out) noexcept;
}
