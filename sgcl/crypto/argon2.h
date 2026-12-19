//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/crypto/error.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>

#include <cstddef>
#include <cstdint>

// Argon2 (RFC 9106), Go's golang.org/x/crypto/argon2: the password hash of
// the Password Hashing Competition, memory-hard so that each guess of an
// attacker costs memory as well as time. Argon2id is the one to use;
// Argon2i and Argon2d are there for formats that name them.
//
// Two uses: derive, a key from a password and a salt (the raw function, as
// pbkdf2's), and generate/verify, a password stored as a PHC string,
// $argon2id$v=19$m=65536,t=3,p=4$<salt>$<hash>, which carries its variant,
// costs and salt, so that a check needs only the password and the string.
namespace sgcl::inline v1::crypto {
    class argon2 {
    public:
        // y of RFC 9106 §3.2: the variant
        enum class variant : uint8_t {
            d = 0,    // blocks chosen by the data: fastest against trade-offs, open to side channels
            i = 1,    // blocks chosen independently of the data
            id = 2    // the first half of the first pass as Argon2i, the rest as Argon2d: the recommended one
        };

        // The variant and the costs, and the optional inputs of RFC 9106
        // §3.1. The defaults are RFC 9106 §4's second recommended option,
        // for a machine without the 2 GiB of the first: Argon2id, 64 MiB, 3
        // passes, 4 lanes. The costs stand as t, m, p: the order of the
        // reference implementation's argon2_hash and Go's IDKey(time,
        // memory, threads). The secret is held by the struct, a
        // secret_bytes moved in ({.secret = read_secret("pepper")}), so a
        // pepper assigned from a temporary stays; move-only for that, read
        // through a const reference by every call
        struct options {
            argon2::variant variant = argon2::variant::id;
            uint32_t iterations = 3;            // t: passes over the memory, at least 1
            uint32_t memory = 65536;            // m: KiB of memory, at least 8 per lane
            uint32_t parallelism = 4;           // p: lanes, 1 to 2^24 - 1, run side by side on the scheduler's workers
            secret_bytes secret;                // K: a secret key (a "pepper") kept apart from the stored hashes
            slice<const byte> associated_data;  // X: data bound into the hash
        };

        // The most a stored PHC string may make verify spend. A string from
        // a user (an import, a tenant's own hashes) can ask what the format
        // allows, 4 GiB and 2^16 passes, which pins a core for hours. A
        // string past a limit is errc::unsupported, naming it, before any
        // memory is taken. The defaults are the module's caps for a
        // derivation from outside (DESIGN 1000): 256 MiB and 10 passes, the
        // memory times the passes the work one string can demand (the
        // generate defaults, 64 MiB and 3, within them); a program whose
        // own hashes ask more raises them, up to the format's caps
        struct limits {
            uint32_t max_memory = 256u * 1024;        // KiB: 256 MiB
            uint32_t max_iterations = 10;             // passes
            uint32_t max_parallelism = 255;           // lanes
        };

        // n bytes (at least 4) derived from password (at most 2^32 - 1
        // bytes) and salt (at least 8 bytes; 16 random ones as a rule), as
        // the options say; out of the RFC's ranges is std::invalid_argument
        static secret_bytes derive(span<const byte> password, span<const byte> salt, size_t n = 32) {
            return derive(password, salt, n, options{});
        }

        SGCL_API static secret_bytes derive(span<const byte> password, span<const byte> salt, size_t n, const options& o);

        // derive() into the caller's buffer: out.size() bytes, which may lie
        // over the inputs (they are hashed whole before the first byte is
        // written)
        static void derive_to(span<byte> out, span<const byte> password, span<const byte> salt) {
            derive_to(out, password, salt, options{});
        }

        SGCL_API static void derive_to(span<byte> out, span<const byte> password, span<const byte> salt,
                                       const options& o);

        // A password hash for storage: 16 random bytes of salt and 32 bytes
        // of hash under the options, as a PHC string,
        // $argon2id$v=19$m=65536,t=3,p=4$<salt>$<hash>, both in base64
        // without padding. The secret is not in the string (verify takes it
        // again); associated data has no place in it: std::invalid_argument
        static string generate(span<const byte> password) {
            return generate(password, options{});
        }

        SGCL_API static string generate(span<const byte> password, const options& o);

        // Whether password is the one the PHC string phc was generated from
        // (any variant, version 19, its costs, salt and hash), the hash
        // computed again and compared in constant time; secret is the one
        // generate had. Success, or errc::authentication for another
        // password (one past 2^32 - 1 bytes, or a secret past that, is no
        // password the RFC hashes), errc::malformed for a string that is
        // not an Argon2 PHC string, errc::unsupported for another version
        // or costs past what a stored string may ask (4 GiB of memory, 2^16
        // passes, 255 lanes) or past the caller's limits
        [[nodiscard]] SGCL_API static expected<void, error> verify(span<const byte> password, string_view phc,
                                                          span<const byte> secret = {}) noexcept;

        [[nodiscard]] SGCL_API static expected<void, error> verify(span<const byte> password, string_view phc,
                                                          span<const byte> secret, const limits& l) noexcept;

    private:
        SGCL_API static void _check(size_t password, size_t salt, size_t n, const options& o);

        // The options' costs with the secret apart: verify's is the caller's
        // slice, the others' the options' own
        SGCL_API static void _derive(byte* out, size_t n, span<const byte> password, span<const byte> salt,
                                     const options& o, span<const byte> secret) noexcept;
    };
}
