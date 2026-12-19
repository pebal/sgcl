//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/detail/der25519.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/detail/der.h>
#include <sgcl/crypto/detail/der25519.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/secure_zero.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

namespace sgcl::inline v1::crypto::detail {
    secret_bytes der_pkcs8(unsigned char oid, const unsigned char* key) noexcept {
        return der_pkcs8_sized(oid, key, 32);
    }

    secret_bytes der_pkcs8_sized(unsigned char oid, const unsigned char* key, size_t n) noexcept {
        const unsigned char head[16] = {0x30, (unsigned char)(14 + n), 0x02, 0x01, 0x00, 0x30, 0x05, 0x06, 0x03, 0x2b,
                                        0x65, oid, 0x04, (unsigned char)(n + 2), 0x04, (unsigned char)n};
        secret_bytes out(16 + n);
        auto* d = reinterpret_cast<unsigned char*>(out.as_span().data());
        std::memcpy(d, head, 16);
        sgcl::detail::copy_bytes(d + 16, key, n);
        return out;
    }

    vector<byte> der_pkix_sized(unsigned char oid, const unsigned char* key, size_t n) noexcept {
        unsigned char d[12 + 64] = {0x30, (unsigned char)(10 + n), 0x30, 0x05, 0x06, 0x03, 0x2b, 0x65, oid, 0x03, (unsigned char)(n + 1), 0x00};
        sgcl::detail::copy_bytes(d + 12, key, n);
        return der_bytes(d, 12 + n);
    }
    expected<void, error> der_algorithm(DerReader& r, unsigned char oid) noexcept {
        DerReader alg, id;
        if (!r.read(der::sequence, alg)) {
            return unexpected<error>(der_malformed(r, "DER: the algorithm is not a SEQUENCE"));
        }
        if (!alg.read(der::object_identifier, id)) {
            return unexpected<error>(der_malformed(alg, "DER: the algorithm has no OID"));
        }
        const unsigned char* o = id.data();
        if (id.size() != 3 || o[0] != 0x2b || o[1] != 0x65 || o[2] != oid) {
            return unexpected<error>(error(errc::unsupported, uint64_t(id.offset()), string("the key is of another algorithm")));
        }
        if (!alg.empty()) {
            return unexpected<error>(der_malformed(alg, "DER: the algorithm has parameters (RFC 8410 forbids them)"));
        }
        return {};
    }

    expected<void, error> der_read_pkix(span<const byte> der, unsigned char oid, unsigned char* key) noexcept {
        return der_read_pkix_sized(der, oid, key, 32);
    }

    expected<void, error> der_read_pkix_sized(span<const byte> der, unsigned char oid, unsigned char* key, size_t n) noexcept {
        DerReader top(reinterpret_cast<const unsigned char*>(der.data()), der.size()), r, bits;
        if (!top.read(der::sequence, r) || !top.empty()) {
            return unexpected<error>(error(errc::malformed, 0, string("DER: not one SEQUENCE")));
        }
        if (auto a = der_algorithm(r, oid); !a) {
            return unexpected<error>(a.error());
        }
        if (!r.read(der::bit_string, bits) || bits.size() != n + 1 || bits.data()[0] != 0) {
            return unexpected<error>(error(errc::invalid_key, uint64_t(r.offset()), string("the public key is not a BIT STRING of " + std::to_string(n) + " bytes")));
        }
        if (!r.empty()) {
            return unexpected<error>(der_malformed(r, "DER: data after the public key"));
        }
        sgcl::detail::copy_bytes(key, bits.data() + 1, n);
        return {};
    }

    expected<void, error> der_read_pkcs8(span<const byte> der, unsigned char oid, unsigned char* key,
                                                bool& has_public, unsigned char* public_key) noexcept {
        return der_read_pkcs8_sized(der, oid, key, 32, has_public, public_key, 32);
    }

    expected<void, error> der_read_pkcs8_sized(span<const byte> der, unsigned char oid, unsigned char* key, size_t n,
                                               bool& has_public, unsigned char* public_key, size_t public_n) noexcept {
        static constexpr unsigned char v0[] = {0}, v1[] = {1};
        has_public = false;
        DerReader top(reinterpret_cast<const unsigned char*>(der.data()), der.size()), r, outer, inner;
        if (!top.read(der::sequence, r) || !top.empty()) {
            return unexpected<error>(error(errc::malformed, 0, string("DER: not one SEQUENCE")));
        }
        bool version1 = false;
        if (!r.read_exact(der::integer, v0, 1)) {
            if (!r.read_exact(der::integer, v1, 1)) {
                return unexpected<error>(der_malformed(r, "DER: the version is not 0 or 1"));
            }
            version1 = true;
        }
        if (auto a = der_algorithm(r, oid); !a) {
            return unexpected<error>(a.error());
        }
        size_t at = r.offset();
        if (!r.read(der::octet_string, outer) || !outer.read(der::octet_string, inner) || inner.size() != n || !outer.empty()) {
            return unexpected<error>(error(errc::invalid_key, uint64_t(at), string("the private key is not an OCTET STRING of " + std::to_string(n) + " bytes")));
        }
        sgcl::detail::copy_bytes(key, inner.data(), n);
        if (r.peek(der::context0)) {   // [0] attributes: skipped
            DerReader attributes;
            if (!r.read(der::context0, attributes)) {
                secure_zero(key, n);
                return unexpected<error>(der_malformed(r, "DER: the attributes cannot be read"));
            }
        }
        if (!r.empty()) {
            DerReader bits;
            if (!version1 || !r.read(der::implicit1, bits) || bits.size() != public_n + 1 || bits.data()[0] != 0 || !r.empty()) {
                secure_zero(key, n);
                return unexpected<error>(der_malformed(r, "DER: data after the private key"));
            }
            has_public = true;
            sgcl::detail::copy_bytes(public_key, bits.data() + 1, public_n);
        }
        return {};
    }
}
