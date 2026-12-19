//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <src/crypto/detail/gcm_detached.h>

#include <sgcl/core/aliases.h>
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/detail/gcm_core.h>
#include <sgcl/crypto/detail/keys.h>
#include <sgcl/crypto/gcm.h>
#include <sgcl/crypto/secure_zero.h>

#include <cstdint>

namespace sgcl::inline v1::crypto::detail {
    void gcm_seal_apart(span<const byte> key, span<const byte> nonce, span<const byte> plaintext, span<const byte> aad,
                        unsigned char* out, unsigned char* tag) {
        if (!is_aes_key_size(key.size())) {
            throw invalid_argument(key_size_message("sgcl::crypto::aes_gcm", key.size()));
        }
        if (nonce.size() != aes_gcm::nonce_size) {
            throw invalid_argument("sgcl::crypto::aes_gcm: a nonce of other than 12 bytes");
        }
        if (uint64_t(plaintext.size()) > aes_gcm::max_plaintext_size) {
            throw length_error("sgcl::crypto::aes_gcm: a plaintext longer than the cipher can seal under one nonce");
        }
        GcmKey k;
        gcm_setup(k, bytes(key.data()), key.size());
        gcm_seal_detached(k, bytes(nonce.data()), bytes(plaintext.data()), plaintext.size(), bytes(aad.data()), aad.size(), out, tag);
        secure_zero_object(k);
    }

    bool gcm_open_apart(span<const byte> key, span<const byte> nonce, span<const byte> ciphertext, const unsigned char* tag,
                        span<const byte> aad, unsigned char* out) noexcept {
        if (!is_aes_key_size(key.size()) || nonce.size() != aes_gcm::nonce_size || uint64_t(ciphertext.size()) > aes_gcm::max_plaintext_size) {
            secure_zero(out, ciphertext.size());
            return false;
        }
        GcmKey k;
        gcm_setup(k, bytes(key.data()), key.size());
        const bool ok = gcm_open(k, bytes(nonce.data()), bytes(ciphertext.data()), ciphertext.size(), tag, bytes(aad.data()), aad.size(), out);
        secure_zero_object(k);
        return ok;
    }
}
