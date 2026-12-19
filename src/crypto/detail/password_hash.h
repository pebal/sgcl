//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/crypto/error.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>

#include <cstddef>
#include <cstdint>
#include <string_view>

// The PHC string format of Argon2 (the Password Hashing Competition's,
// as the reference implementation writes it):
//
//   $argon2id$v=19$m=65536,t=3,p=4$<salt>$<hash>
//
// the variant's name, the version, the costs in that order as decimal
// numbers without leading zeros, the salt and the hash in base64 of the
// standard alphabet without padding. Read strictly: anything else is
// malformed; a version other than 19 and costs past what a stored string
// may make the program spend are unsupported.
namespace sgcl::inline v1::crypto::detail {
    inline constexpr size_t argon2_phc_max_salt = 64;
    inline constexpr size_t argon2_phc_max_hash = 64;
    inline constexpr uint32_t argon2_phc_max_memory = 4u * 1024 * 1024;   // KiB: 4 GiB
    inline constexpr uint32_t argon2_phc_max_iterations = 1u << 16;
    inline constexpr uint32_t argon2_phc_max_parallelism = 255;

    struct Argon2Phc {
        uint32_t variant;
        uint32_t memory;
        uint32_t iterations;
        uint32_t parallelism;
        unsigned char salt[argon2_phc_max_salt];
        size_t salt_size;
        unsigned char hash[argon2_phc_max_hash];
        size_t hash_size;
    };

    inline const char* const argon2_names[3] = {"argon2d", "argon2i", "argon2id"};

    // A cursor over the string: each step takes what it expects or fails
    struct PhcReader {
        const char* p;
        const char* end;

        SGCL_INLINE_HOT bool take(std::string_view s) noexcept {
            if (size_t(end - p) < s.size() || std::string_view(p, s.size()) != s) {
                return false;
            }
            p += s.size();
            return true;
        }

        // a decimal of up to ten digits that fits 32 bits, no leading zero
        SGCL_API bool number(uint32_t& out) noexcept;

        // the base64 up to the next '$' (or the end), decoded into out
        SGCL_API bool base64(unsigned char* out, size_t max, size_t& size, bool& too_long) noexcept;
    };

    SGCL_API expected<void, error> argon2_phc_parse(string_view text, Argon2Phc& out) noexcept;

    SGCL_INLINE_HOT size_t phc_put(char* at, std::string_view s) noexcept {
        copy_bytes(at, s.data(), s.size());
        return s.size();
    }

    SGCL_API size_t phc_put_number(char* at, uint32_t v) noexcept;

    SGCL_API string argon2_phc_format(uint32_t variant, uint32_t memory, uint32_t iterations, uint32_t parallelism,
                                    const unsigned char* salt, size_t salt_size, const unsigned char* hash, size_t hash_size);
}
