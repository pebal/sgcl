//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/x25519.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/detail/der25519.h>
#include <sgcl/crypto/detail/edwards25519.h>
#include <sgcl/crypto/detail/field25519.h>
#include <sgcl/crypto/detail/keys.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/crypto/x25519.h>

#include <cstdint>
#include <cstring>

namespace sgcl::inline v1::crypto::x25519 {
    namespace detail {
        void scalarmult(unsigned char* out, const unsigned char* scalar, const unsigned char* point) noexcept {
            unsigned char k[32];
            std::memcpy(k, scalar, 32);
            clamp(k);
            Fe x1 = fe_from_bytes(point);   // bit 255 ignored
            Fe x2 = fe_one(), z2 = fe_zero();
            Fe x3 = x1, z3 = fe_one();
            uint64_t swap = 0;
            for (int t = 254; t >= 0; --t) {
                uint64_t bit = (k[t >> 3] >> (t & 7)) & 1;
                swap ^= bit;
                uint64_t m = mask_of(swap);
                fe_cswap(x2, x3, m);
                fe_cswap(z2, z3, m);
                swap = bit;
                Fe a = fe_add(x2, z2);
                Fe aa = fe_sq(a);
                Fe b = fe_sub(x2, z2);
                Fe bb = fe_sq(b);
                Fe e = fe_sub(aa, bb);
                Fe c = fe_add(x3, z3);
                Fe d = fe_sub(x3, z3);
                Fe da = fe_mul(d, a);
                Fe cb = fe_mul(c, b);
                x3 = fe_sq(fe_add(da, cb));
                z3 = fe_mul(x1, fe_sq(fe_sub(da, cb)));
                x2 = fe_mul(aa, bb);
                z2 = fe_mul(e, fe_add(aa, fe_mul_small(e, 121665)));
            }
            uint64_t m = mask_of(swap);
            fe_cswap(x2, x3, m);
            fe_cswap(z2, z3, m);
            fe_to_bytes(out, fe_mul(x2, fe_invert(z2)));
            secure_zero(k, sizeof k);
            fe_wipe(x2);
            fe_wipe(z2);
            fe_wipe(x3);
            fe_wipe(z3);
        }

        void scalarmult_base(unsigned char* out, const unsigned char* scalar) noexcept {
            unsigned char k[32];
            std::memcpy(k, scalar, 32);
            clamp(k);
            GeP3 p = ge_scalarmult_base(k);
            Fe u = fe_mul(fe_add(p.Z, p.Y), fe_invert(fe_sub(p.Z, p.Y)));
            fe_to_bytes(out, u);
            secure_zero(k, sizeof k);
            secure_zero_object(p);
        }
    }

    expected<private_key, error> private_key::from_pkcs8_der(span<const byte> der) noexcept {
        private_key k;
        bool has_public = false;
        unsigned char given[32];
        auto r = detail::der_read_pkcs8(der, detail::oid_x25519, detail::bytes(k._secret.data()), has_public, given);
        if (!r) {
            return unexpected<error>(r.error());
        }
        k._derive();
        if (has_public && std::memcmp(given, k._public._bytes.data(), 32) != 0) {
            return unexpected<error>(error(errc::invalid_key, string("the public key is not the private key's")));
        }
        return k;
    }

    auto private_key::shared_secret(const x25519::public_key& peer) const -> expected<secret<32>, error> {
        _check();
        auto out = detail::SecretAccess::make<32>();
        detail::scalarmult(detail::SecretAccess::data(out), detail::bytes(_secret.data()), detail::bytes(peer._bytes.data()));
        const array<byte, 32> zero{};
        if (constant_time::equal(out.bytes(), zero)) {
            return unexpected<error>(error(errc::invalid_key, string("the shared secret is zero: the peer's key is of small order")));
        }
        return out;
    }
}

namespace sgcl::inline v1::crypto::x25519 {
    void private_key::_check() const {
        static constexpr array<byte, 32> none{};
        if (_public._bytes == none) {
            detail::moved_from("sgcl::crypto::x25519::private_key");
        }
    }
}

namespace sgcl::inline v1::crypto::x25519 {
    auto public_key::to_pkix_der() const noexcept -> vector<byte> {
        return detail::der_pkix(detail::oid_x25519, detail::bytes(_bytes.data()));
    }
}
