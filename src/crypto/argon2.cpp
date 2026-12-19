//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/argon2.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/crypto/argon2.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/secure_zero.h>
#include <src/crypto/detail/argon2.h>
#include <sgcl/crypto/detail/bytes.h>
#include <src/crypto/detail/password_hash.h>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::crypto {
    auto argon2::derive(span<const byte> password, span<const byte> salt, size_t n, const options& o) -> secret_bytes {
        _check(password.size(), salt.size(), n, o);
        secret_bytes out(n);
        _derive(out.as_span().data(), n, password, salt, o, o.secret);
        return out;
    }

    auto argon2::generate(span<const byte> password, const options& o) -> string {
        if (o.associated_data.size() != 0) {
            throw invalid_argument("sgcl::crypto::argon2: a PHC string has no place for associated data");
        }
        unsigned char salt[16];
        random::fill(span<byte>(reinterpret_cast<byte*>(salt), sizeof salt));
        _check(password.size(), sizeof salt, 32, o);
        unsigned char hash[32];
        _derive(reinterpret_cast<byte*>(hash), sizeof hash, password, span<const byte>(reinterpret_cast<const byte*>(salt), sizeof salt), o,
                o.secret);
        string phc = detail::argon2_phc_format(uint32_t(o.variant), o.memory, o.iterations, o.parallelism, salt, sizeof salt, hash, sizeof hash);
        detail::secure_zero(hash, sizeof hash);
        return phc;
    }

    auto argon2::verify(span<const byte> password, string_view phc,
                                                      span<const byte> secret) noexcept -> expected<void, error> {
        return verify(password, phc, secret, limits{});
    }

    auto argon2::verify(span<const byte> password, string_view phc,
                                                      span<const byte> secret, const limits& l) noexcept -> expected<void, error> {
        detail::Argon2Phc parsed;
        if (auto e = detail::argon2_phc_parse(phc, parsed); !e) {
            return unexpected(e.error());
        }
        if (parsed.memory > l.max_memory || parsed.iterations > l.max_iterations || parsed.parallelism > l.max_parallelism) {
            const char* what = parsed.memory > l.max_memory           ? "sgcl::crypto::argon2: memory past limits::max_memory"
                               : parsed.iterations > l.max_iterations ? "sgcl::crypto::argon2: passes past limits::max_iterations"
                                                                      : "sgcl::crypto::argon2: lanes past limits::max_parallelism";
            detail::secure_zero_object(parsed);
            return unexpected(error(errc::unsupported, what));
        }
        if (uint64_t(password.size()) > 0xffffffffu || uint64_t(secret.size()) > 0xffffffffu) {
            detail::secure_zero_object(parsed);
            return unexpected(error(errc::authentication, "sgcl::crypto::argon2: the password does not match"));
        }
        options o;
        o.variant = argon2::variant(parsed.variant);
        o.memory = parsed.memory;
        o.iterations = parsed.iterations;
        o.parallelism = parsed.parallelism;
        unsigned char mine[detail::argon2_phc_max_hash];
        _derive(reinterpret_cast<byte*>(mine), parsed.hash_size, password,
                span<const byte>(reinterpret_cast<const byte*>(parsed.salt), parsed.salt_size), o, secret);
        bool ok = detail::equal_bytes(mine, parsed.hash, parsed.hash_size);
        detail::secure_zero(mine, sizeof mine);
        detail::secure_zero_object(parsed);
        if (!ok) {
            return unexpected(error(errc::authentication, "sgcl::crypto::argon2: the password does not match"));
        }
        return {};
    }

    void argon2::_check(size_t password, size_t salt, size_t n, const options& o) {
        if (o.iterations == 0) {
            throw invalid_argument("sgcl::crypto::argon2: no iterations");
        }
        if (o.parallelism == 0 || o.parallelism > 0xffffffu) {
            throw invalid_argument("sgcl::crypto::argon2: parallelism outside 1 to 2^24 - 1");
        }
        if (uint64_t(o.memory) < 8ull * o.parallelism) {
            throw invalid_argument("sgcl::crypto::argon2: less memory than 8 KiB a lane");
        }
        if (salt < 8 || salt > 0xffffffffu) {
            throw invalid_argument("sgcl::crypto::argon2: a salt shorter than 8 bytes");
        }
        if (n < 4 || n > 0xffffffffu) {
            throw invalid_argument("sgcl::crypto::argon2: an output shorter than 4 bytes");
        }
        if (uint64_t(password) > 0xffffffffu || uint64_t(o.secret.size()) > 0xffffffffu
            || uint64_t(o.associated_data.size()) > 0xffffffffu) {
            throw invalid_argument("sgcl::crypto::argon2: a password, a secret or associated data past 2^32 - 1 bytes");
        }
    }
}

namespace sgcl::inline v1::crypto {
    void argon2::derive_to(span<byte> out, span<const byte> password, span<const byte> salt, const options& o) {
        _check(password.size(), salt.size(), out.size(), o);
        _derive(out.data(), out.size(), password, salt, o, o.secret);
    }

    void argon2::_derive(byte* out, size_t n, span<const byte> password, span<const byte> salt,
                     const options& o, span<const byte> secret) noexcept {
        detail::Argon2Params p{detail::bytes(password.data()), password.size(), detail::bytes(salt.data()), salt.size(),
                               detail::bytes(secret.data()), secret.size(), detail::bytes(o.associated_data.data()),
                               o.associated_data.size(), uint32_t(o.variant), o.memory, o.iterations, o.parallelism};
        detail::Argon2Run run(p);
        run.run(detail::bytes(out), uint32_t(n));
    }
}
