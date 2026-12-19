//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/crypto/error.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>

#include <cstddef>

// bcrypt (Provos and Mazières, "A Future-Adaptable Password Scheme",
// USENIX 1999), Go's golang.org/x/crypto/bcrypt: the password hash of
// OpenBSD and of most web frameworks of the last twenty years, eksblowfish
// keyed 2^cost times by the password and a salt, which then encrypts
// "OrpheanBeholderScryDoubt" 64 times. A hash is OpenBSD's string of 60
// characters, $2b$10$ and 22 characters of salt and 31 of hash in bcrypt's
// own base64; $2a$ and $2y$ are read as $2b$.
//
// bcrypt reads at most 72 bytes of a password (with its terminating NUL,
// 72 of the key): generate refuses a longer one, as Go does, where a cut
// would make two passwords one; verify cuts it, as every implementation
// does, so that the hashes other programs made of long passwords verify.
//
// Blowfish reads its S-boxes at indices made of the key, as every bcrypt
// does: no table-driven Blowfish is constant time. The hashes are compared
// in constant time.
namespace sgcl::inline v1::crypto {
    class bcrypt {
    public:
        static constexpr int min_cost = 4;
        static constexpr int max_cost = 31;
        static constexpr int default_cost = 10;
        static constexpr size_t max_password_size = 72;

        // The most a stored hash may make verify spend. A hash from a user
        // (an import, an htpasswd upload) can ask cost 31, 2^31 rounds,
        // which pins a core for days; a program that verifies such hashes
        // sets the cost its own hashes use. A hash past the limit is
        // errc::unsupported before any round is run. The default is the
        // format's own cap: no limit beyond it
        struct limits {
            int max_cost = 31;
        };

        // A hash of password for storage: 16 random bytes of salt and 2^cost
        // rounds, as "$2b$" cost "$" salt hash, 60 characters. A password
        // longer than 72 bytes is errc::invalid_key (bcrypt would read 72 of
        // it); a cost outside 4 to 31 is std::invalid_argument
        SGCL_API static expected<string, error> generate(span<const byte> password, int cost = default_cost);

        // Whether password is the one hash was made from ($2a$, $2b$, $2y$,
        // any cost), compared in constant time; the first 72 bytes of the
        // password count. Success, or errc::authentication for another
        // password, errc::malformed for a string that is not a bcrypt hash,
        // errc::unsupported for $2$ and $2x$ and for a cost past the
        // caller's limits
        [[nodiscard]] SGCL_API static expected<void, error> verify(span<const byte> password, string_view hash) noexcept;

        [[nodiscard]] SGCL_API static expected<void, error> verify(span<const byte> password, string_view hash,
                                                          const limits& l) noexcept;

        // The cost hash was made with, Go's bcrypt.Cost: what tells a
        // program to make a new hash at the next login when its cost is
        // raised. The errors of verify for a string that is not a hash
        SGCL_API static expected<int, error> cost(string_view hash) noexcept;
    };
}
