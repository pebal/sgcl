//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the hash of
// sgcl/crypto/bcrypt.h and its text form, which its source and the fuzz
// harness call
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/encoding/base64.h>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::crypto {
    namespace detail {
        inline constexpr encoding::base64 bcrypt_base64 =
            encoding::base64("./ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789", nullopt).lenient();

        // The 23 bytes of a bcrypt hash of the key (the password, its NUL,
        // at most 72 bytes) under a salt of 16 bytes and a cost
        SGCL_API void bcrypt_raw(const uint8_t* key, size_t key_size, const uint8_t* salt, uint32_t cost, uint8_t* out) noexcept;

        // The password and its NUL, cut at 72 bytes
        struct BcryptKey {
            uint8_t bytes[72];
            size_t size;

            SGCL_API explicit BcryptKey(span<const byte> password) noexcept;

            BcryptKey(const BcryptKey&) = delete;
            BcryptKey& operator=(const BcryptKey&) = delete;

            ~BcryptKey() {
                secure_zero(bytes, sizeof bytes);
            }
        };

        struct BcryptHash {
            uint32_t cost;
            uint8_t salt[16];
            uint8_t hash[23];
        };

        // $2a$, $2b$ or $2y$, two digits of cost, '$', 22 + 31 characters of
        // bcrypt's base64: 60 in all
        SGCL_API expected<void, error> bcrypt_parse(string_view text, BcryptHash& out) noexcept;

        SGCL_API string bcrypt_format(uint32_t cost, const uint8_t* salt, const uint8_t* hash);
    }
}
