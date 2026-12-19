//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/ed25519.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/detail/der25519.h>
#include <sgcl/crypto/detail/edwards25519.h>
#include <sgcl/crypto/detail/field25519.h>
#include <sgcl/crypto/detail/keys.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/crypto/sha512.h>

#include <cstring>

namespace sgcl::inline v1::crypto::ed25519 {
    namespace {
        // -A of the affine point (x, y) with Z = 1, every limb in its
        // canonical form: a function of the public key alone, whichever
        // way the coordinates were reached (the decompression of the
        // encoding, or the key's own point through one inversion), so that
        // nothing in it tells of the ladder that made it (DESIGN 1484)
        detail::GeP3 minus_affine(const detail::Fe& x, const detail::Fe& y) noexcept {
            const detail::Fe xc = detail::fe_canonical(x), yc = detail::fe_canonical(y);
            return detail::GeP3{detail::fe_canonical(detail::fe_neg(xc)), yc, detail::fe_one(),
                                detail::fe_canonical(detail::fe_neg(detail::fe_mul(xc, yc)))};
        }
    }

    expected<public_key, error> public_key::from_bytes(span<const byte> bytes) noexcept {
        if (bytes.size() != public_key_size) {
            return unexpected<error>(error(errc::invalid_key, string("an Ed25519 public key is 32 bytes")));
        }
        public_key k;
        std::memcpy(k._bytes.data(), bytes.data(), public_key_size);
        detail::GeP3 a;
        if (!detail::ge_decode(a, detail::bytes(k._bytes.data()))) {
            return unexpected<error>(error(errc::invalid_key, string("not the encoding of a point of Ed25519")));
        }
        k._minus_a = minus_affine(a.X, a.Y);   // ge_decode's Z is 1
        return k;
    }

    bool public_key::_verify(span<const byte> message, span<const byte> signature) const noexcept {
        if (signature.size() != signature_size) {
            return false;
        }
        const unsigned char* sig = detail::bytes(signature.data());
        if (!detail::sc_is_canonical(sig + 32)) {
            return false;   // S >= L
        }
        // k = SHA-512(R || A || M) mod L
        unsigned char h[64], k[32];
        sha512 hash;
        hash.update(span<const byte>(signature.data(), 32));
        hash.update(_bytes);
        hash.update(message);
        detail::HashAccess::finish(hash, h);
        detail::sc_reduce(k, h);
        // R' = S·B - k·A, its encoding compared with R
        detail::GeP2 r = detail::ge_double_scalarmult_vartime(k, _minus_a, sig + 32);
        unsigned char encoded[32];
        detail::ge_encode(encoded, r);
        return std::memcmp(encoded, sig, 32) == 0;
    }

    expected<private_key, error> private_key::from_pkcs8_der(span<const byte> der) noexcept {
        unsigned char seed[32], given[32];
        bool has_public = false;
        auto r = detail::der_read_pkcs8(der, detail::oid_ed25519, seed, has_public, given);
        if (!r) {
            return unexpected<error>(r.error());
        }
        private_key k(seed);
        detail::secure_zero(seed, sizeof seed);
        if (has_public && std::memcmp(given, k._public._bytes.data(), 32) != 0) {
            return unexpected<error>(error(errc::invalid_key, string("the public key is not the private key's")));
        }
        return k;
    }

    private_key::private_key(const unsigned char* seed) noexcept {
        std::memcpy(_seed.data(), seed, 32);
        unsigned char h[64];
        sha512 hash;
        hash.update(span<const byte>(reinterpret_cast<const byte*>(seed), 32));
        detail::HashAccess::finish(hash, h);
        detail::secure_zero_object(hash);
        h[0] &= 248;
        h[31] &= 127;
        h[31] |= 64;
        std::memcpy(_scalar.data(), h, 32);
        std::memcpy(_prefix.data(), h + 32, 32);
        detail::secure_zero(h, sizeof h);
        detail::GeP3 a = detail::ge_scalarmult_base(detail::bytes(_scalar.data()));
        // the ladder's projective A tells of the scalar's digits, and the
        // public key keeps -A for as long as it lives, copied freely: A's
        // affine coordinates through the inversion its encoding takes
        // (ge_encode's steps), -A of them as from_bytes has it, the ladder's
        // point zeroed (DESIGN 1484)
        detail::Fe zi = detail::fe_invert(a.Z);
        detail::Fe x = detail::fe_mul(a.X, zi), y = detail::fe_mul(a.Y, zi);
        unsigned char* encoded = detail::bytes(_public._bytes.data());
        detail::fe_to_bytes(encoded, y);
        encoded[31] ^= static_cast<unsigned char>(detail::fe_is_negative(x) << 7);
        _public._minus_a = minus_affine(x, y);
        detail::secure_zero_object(a);
        detail::secure_zero_object(zi);
    }

    void private_key::_sign(unsigned char* out, span<const byte> message) const noexcept {
        unsigned char h[64], r[32], k[32];
        // r = SHA-512(prefix || M) mod L: the secret nonce
        sha512 hash;
        hash.update(_prefix);
        hash.update(message);
        detail::HashAccess::finish(hash, h);
        detail::sc_reduce(r, h);
        // R = r·B, in constant time
        detail::GeP3 big_r = detail::ge_scalarmult_base(r);
        detail::ge_encode(out, big_r);
        // k = SHA-512(R || A || M) mod L: public
        hash.reset();
        hash.update(span<const byte>(reinterpret_cast<const byte*>(out), 32));
        hash.update(_public._bytes);
        hash.update(message);
        detail::HashAccess::finish(hash, h);
        detail::sc_reduce(k, h);
        // S = r + k·s mod L, in constant time
        detail::sc_muladd(out + 32, k, detail::bytes(_scalar.data()), r);
        detail::secure_zero(h, sizeof h);
        detail::secure_zero(r, sizeof r);
        detail::secure_zero_object(big_r);
        detail::secure_zero_object(hash);
    }
}

namespace sgcl::inline v1::crypto::ed25519 {
    private_key private_key::clone() const {
        _check();
        private_key k;
        k._seed = _seed;
        k._scalar = _scalar;
        k._prefix = _prefix;
        k._public = _public;
        return k;
    }

    void private_key::_check() const {
        static constexpr array<byte, 32> none{};
        if (_public._bytes == none) {
            detail::moved_from("sgcl::crypto::ed25519::private_key");
        }
    }
}

namespace sgcl::inline v1::crypto::ed25519 {
    private_key& private_key::operator=(private_key&& other) noexcept {
        if (this != &other) {
            _seed = other._seed;
            _scalar = other._scalar;
            _prefix = other._prefix;
            _public = other._public;
            other._wipe();
        }
        return *this;
    }
}

namespace sgcl::inline v1::crypto::ed25519 {
    auto public_key::to_pkix_der() const noexcept -> vector<byte> {
        return detail::der_pkix(detail::oid_ed25519, detail::bytes(_bytes.data()));
    }
}
