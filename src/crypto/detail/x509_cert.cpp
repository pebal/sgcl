//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of the certificate's values of sgcl/crypto/x509.h, formerly detail/x509_cert.h (DESIGN 570: the compiled library; tools/move_bodies.py; DESIGN 1036)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/detail/der.h>
#include <sgcl/crypto/detail/x509_hostname.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/crypto/ed448.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/p384.h>
#include <sgcl/crypto/p521.h>
#include <sgcl/crypto/rsa.h>
#include <sgcl/crypto/x509.h>
#include <src/crypto/detail/x509_cert_state.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace sgcl::inline v1::crypto::x509 {
    bool ip_range::contains(const ip_address& a) const noexcept {
        if (a.size != address.size) {
            return false;
        }
        for (size_t i = 0; i < a.size; ++i) {
            if (((unsigned(a.bytes[i]) ^ unsigned(address.bytes[i])) & unsigned(mask.bytes[i])) != 0) {
                return false;
            }
        }
        return true;
    }
}

namespace sgcl::inline v1::crypto::x509::detail {
    auto CertParser::run() noexcept -> expected<void, error> {
        if (input.size() > max_certificate_size) {
            return unexpected<error>(fail(0, "a certificate larger than 128 KiB"));
        }
        DerReader in(reinterpret_cast<const unsigned char*>(input.data()), input.size());
        DerReader cert, tbs_el, tbs, alg_in, alg_out;
        if (!in.read(der::sequence, cert)) {
            return unexpected<error>(fail(in.offset(), "not a Certificate SEQUENCE"));
        }
        if (!in.empty()) {
            return unexpected<error>(fail(in.offset(), "data after the certificate"));
        }
        if (!cert.read_element(der::sequence, tbs_el)) {
            return unexpected<error>(fail(cert.offset(), "not a TBSCertificate SEQUENCE"));
        }
        c.tbs_at = at_of(tbs_el);
        c.tbs_size = tbs_el.size();
        tbs_el.read(der::sequence, tbs);
        // version [0] EXPLICIT INTEGER DEFAULT v1
        DerReader ver;
        bool present;
        if (!tbs.read_optional(der::context0, ver, present)) {
            return unexpected<error>(fail(tbs.offset(), "a malformed version"));
        }
        if (present) {
            uint64_t v;
            if (!ver.read_small_unsigned(v) || !ver.empty() || v > 2) {
                return unexpected<error>(fail(ver.offset(), "a version other than 1, 2 or 3"));
            }
            c.version = int(v) + 1;
        }
        // serialNumber: an INTEGER in its shortest form. A negative one
        // is taken, as OpenSSL takes it and Go did before 1.23: a root
        // of the system's bundle (EC-ACC) has one
        DerReader serial;
        size_t serial_at = tbs.offset();
        if (!tbs.read(der::integer, serial) || serial.size() == 0
            || (serial.size() > 1 && ((serial.data()[0] == 0x00 && (serial.data()[1] & 0x80) == 0) || (serial.data()[0] == 0xff && (serial.data()[1] & 0x80) != 0)))) {
            return unexpected<error>(fail(serial_at, "a serial number that is not an INTEGER in its shortest form"));
        }
        c.serial = copy(serial.data(), serial.size());
        // signature: the AlgorithmIdentifier, byte for byte the outer one
        size_t alg_at = tbs.offset();
        if (!tbs.read(der::sequence, alg_in)) {
            return unexpected<error>(fail(alg_at, "a malformed signature algorithm"));
        }
        size_t outer_at = cert.offset();
        if (!cert.read(der::sequence, alg_out)) {
            return unexpected<error>(fail(outer_at, "a malformed signature algorithm"));
        }
        if (alg_in.size() != alg_out.size() || std::memcmp(alg_in.data(), alg_out.data(), alg_in.size()) != 0) {
            return unexpected<error>(fail(outer_at, "the inner and the outer signature algorithms differ"));
        }
        if (auto a = signature_algorithm_of(alg_out); !a) {
            return unexpected<error>(a.error());
        }
        // issuer
        DerReader issuer_el;
        size_t issuer_at = tbs.offset();
        if (!tbs.read_element(der::sequence, issuer_el)) {
            return unexpected<error>(fail(issuer_at, "a malformed issuer name"));
        }
        c.issuer_at = issuer_at;
        c.issuer_size = issuer_el.size();
        if (!parse_name(issuer_el, c.issuer) || !issuer_el.empty()) {
            return unexpected<error>(fail(issuer_at, "a malformed issuer name"));
        }
        // validity
        DerReader validity;
        size_t validity_at = tbs.offset();
        if (!tbs.read(der::sequence, validity) || !validity.read_time(c.not_before) || !validity.read_time(c.not_after) || !validity.empty()) {
            return unexpected<error>(fail(validity_at, "a malformed validity: the times are UTCTime YYMMDDHHMMSSZ or GeneralizedTime YYYYMMDDHHMMSSZ"));
        }
        // subject
        DerReader subject_el;
        size_t subject_at = tbs.offset();
        if (!tbs.read_element(der::sequence, subject_el)) {
            return unexpected<error>(fail(subject_at, "a malformed subject name"));
        }
        c.subject_at = subject_at;
        c.subject_size = subject_el.size();
        if (!parse_name(subject_el, c.subject) || !subject_el.empty()) {
            return unexpected<error>(fail(subject_at, "a malformed subject name"));
        }
        // subjectPublicKeyInfo
        size_t spki_at = tbs.offset();
        DerReader spki_el;
        if (!tbs.read_element(der::sequence, spki_el)) {
            return unexpected<error>(fail(spki_at, "a malformed SubjectPublicKeyInfo"));
        }
        c.spki_at = spki_at;
        c.spki_size = spki_el.size();
        if (auto k = public_key_of(spki_el, spki_at); !k) {
            return unexpected<error>(k.error());
        }
        // issuerUniqueID [1], subjectUniqueID [2]: version 2 and 3 only
        // (IMPLICIT BIT STRING: primitive, its content a BIT STRING's)
        for (unsigned char t : {der::implicit1, der::implicit2}) {
            if (tbs.peek(t)) {
                DerReader id;
                size_t id_at = tbs.offset();
                if (c.version < 2 || !tbs.read(t, id)) {
                    return unexpected<error>(fail(id_at, "a malformed unique identifier"));
                }
                const unsigned char* p = id.data();
                size_t n = id.size();
                if (n == 0 || p[0] > 7 || (n == 1 && p[0] != 0) || (n > 1 && (p[n - 1] & ((1u << p[0]) - 1)) != 0)) {
                    return unexpected<error>(fail(id_at, "a malformed unique identifier"));
                }
            }
        }
        // extensions [3]: version 3 only
        if (tbs.peek(der::context3)) {
            size_t ext_at = tbs.offset();
            DerReader wrap, list;
            if (c.version < 3 || !tbs.read(der::context3, wrap) || !wrap.read(der::sequence, list) || !wrap.empty()) {
                return unexpected<error>(fail(ext_at, "malformed extensions, or extensions in a version 1 or 2 certificate"));
            }
            if (auto e = extensions_of(list); !e) {
                return unexpected<error>(e.error());
            }
        }
        if (!tbs.empty()) {
            return unexpected<error>(fail(tbs.offset(), "data after the TBSCertificate's fields"));
        }
        // signatureValue
        const unsigned char* sig;
        size_t sig_n;
        unsigned unused;
        size_t sig_at = cert.offset();
        if (!cert.read_bit_string(sig, sig_n, unused) || !cert.empty()) {
            return unexpected<error>(fail(sig_at, "a malformed signature"));
        }
        c.signature = copy(sig, sig_n);
        c.signature_whole = unused == 0;
        return {};
    }

    auto CertParser::read_signature_algorithm(DerReader alg, signature_algorithm& out, string& oid_out) noexcept -> expected<void, error> {
        DerReader o;
        if (!alg.read_oid(o)) {
            return unexpected<error>(fail(alg.offset(), "a malformed signature algorithm OID"));
        }
        oid_out = string(oid_text(o.data(), o.size()));
        out = signature_algorithm::unknown;
        DerReader params = alg;
        bool no_params = alg.empty();
        if (!no_params) {
            DerReader rest = alg, any;
            unsigned char tag;
            if (!rest.read_any(tag, any) || !rest.empty()) {
                return unexpected<error>(fail(alg.offset(), "malformed parameters of the signature algorithm"));
            }
        }
        bool null_params = false;
        if (!no_params) {
            static constexpr unsigned char nothing[1] = {};
            DerReader p = alg;
            null_params = p.read_exact(der::null, nothing, 0) && p.empty();
        }
        auto set = [&](signature_algorithm a) {
            out = a;
        };
        bool plain = no_params || null_params;
        if (oid::is(o, oid::md2_rsa) && plain) set(signature_algorithm::md2_with_rsa);
        else if (oid::is(o, oid::md5_rsa) && plain) set(signature_algorithm::md5_with_rsa);
        else if (oid::is(o, oid::sha1_rsa) && plain) set(signature_algorithm::sha1_with_rsa);
        else if (oid::is(o, oid::sha256_rsa) && plain) set(signature_algorithm::sha256_with_rsa);
        else if (oid::is(o, oid::sha384_rsa) && plain) set(signature_algorithm::sha384_with_rsa);
        else if (oid::is(o, oid::sha512_rsa) && plain) set(signature_algorithm::sha512_with_rsa);
        else if (oid::is(o, oid::ecdsa_sha1) && plain) set(signature_algorithm::ecdsa_with_sha1);
        else if (oid::is(o, oid::ecdsa_sha256) && plain) set(signature_algorithm::ecdsa_with_sha256);
        else if (oid::is(o, oid::ecdsa_sha384) && plain) set(signature_algorithm::ecdsa_with_sha384);
        else if (oid::is(o, oid::ecdsa_sha512) && plain) set(signature_algorithm::ecdsa_with_sha512);
        else if (oid::is(o, oid::ed25519) && no_params) set(signature_algorithm::ed25519);
        else if (oid::is(o, oid::ed448) && no_params) set(signature_algorithm::ed448);
        else if (oid::is(o, oid::rsa_pss) && !no_params) set(pss_of(params));
        return {};
    }

    auto CertParser::pss_of(DerReader alg) noexcept -> signature_algorithm {
        DerReader seq;
        if (!alg.read(der::sequence, seq) || !alg.empty()) {
            return signature_algorithm::unknown;
        }
        // a hash AlgorithmIdentifier: the OID and NULL or nothing
        auto hash_of = [](DerReader& r, int& which) {
            DerReader h, o;
            if (!r.read(der::sequence, h) || !h.read_oid(o)) {
                return false;
            }
            static constexpr unsigned char nothing[1] = {};
            if (!h.empty() && !(h.read_exact(der::null, nothing, 0) && h.empty())) {
                return false;
            }
            which = oid::is(o, oid::sha256) ? 256 : oid::is(o, oid::sha384) ? 384 : oid::is(o, oid::sha512) ? 512 : 0;
            return which != 0;
        };
        int hash = 0, mgf_hash = 0;
        uint64_t salt = 20, trailer = 1;
        DerReader f;
        bool present;
        if (!seq.read_optional(der::context0, f, present) || !present || !hash_of(f, hash) || !f.empty()) {
            return signature_algorithm::unknown;   // SHA-1 by default: not taken
        }
        DerReader mgf, mo;
        if (!seq.read_optional(der::context1, f, present) || !present || !f.read(der::sequence, mgf) || !f.empty() || !mgf.read_oid(mo)
            || !oid::is(mo, oid::mgf1) || !hash_of(mgf, mgf_hash) || !mgf.empty()) {
            return signature_algorithm::unknown;
        }
        if (!seq.read_optional(0xa2, f, present) || (present && (!f.read_small_unsigned(salt) || !f.empty()))) {
            return signature_algorithm::unknown;
        }
        if (!seq.read_optional(der::context3, f, present) || (present && (!f.read_small_unsigned(trailer) || !f.empty()))) {
            return signature_algorithm::unknown;
        }
        if (!seq.empty() || mgf_hash != hash || trailer != 1 || salt != uint64_t(hash / 8)) {
            return signature_algorithm::unknown;
        }
        return hash == 256 ? signature_algorithm::sha256_with_rsa_pss : hash == 384 ? signature_algorithm::sha384_with_rsa_pss : signature_algorithm::sha512_with_rsa_pss;
    }

    auto CertParser::public_key_of(DerReader el, size_t at) noexcept -> expected<void, error> {
        DerReader spki, alg, o;
        const unsigned char* kp;
        size_t kn;
        unsigned unused;
        if (!el.read(der::sequence, spki) || !spki.read(der::sequence, alg) || !alg.read_oid(o) || !spki.read_bit_string(kp, kn, unused) || !spki.empty()) {
            return unexpected<error>(fail(at, "a malformed SubjectPublicKeyInfo"));
        }
        if (!alg.empty()) {
            DerReader rest = alg, params;
            unsigned char tag;
            if (!rest.read_any(tag, params) || !rest.empty()) {
                return unexpected<error>(fail(at, "malformed parameters of the public key's algorithm"));
            }
        }
        c.key._algorithm = string(oid_text(o.data(), o.size()));
        span<const byte> der = input.subspan(at, c.spki_size);
        auto take = [&](auto&& r, auto index) -> expected<void, error> {
            if (r) {
                c.key._key.template emplace<decltype(index)::value>(std::move(*r));
                return {};
            }
            if (r.error().code() == errc::malformed) {
                return unexpected<error>(error(errc::malformed, uint64_t(at), r.error().message()));
            }
            c.key_error = r.error().message();
            return {};
        };
        if (oid::is(o, oid::rsa_encryption)) {
            return take(crypto::rsa::public_key::from_pkix_der(der), std::integral_constant<size_t, 1>());
        }
        if (oid::is(o, oid::ec_public_key)) {
            DerReader a2 = alg, curve;
            if (a2.read_oid(curve) && oid::is(curve, oid::prime256v1)) {
                return take(crypto::p256::public_key::from_pkix_der(der), std::integral_constant<size_t, 2>());
            }
            if (oid::is(curve, oid::secp384r1)) {
                return take(crypto::p384::public_key::from_pkix_der(der), std::integral_constant<size_t, 3>());
            }
            if (oid::is(curve, oid::secp521r1)) {
                return take(crypto::p521::public_key::from_pkix_der(der), std::integral_constant<size_t, 5>());
            }
            c.key_error = string("an elliptic curve the module does not have");
            return {};
        }
        if (oid::is(o, oid::ed25519)) {
            return take(crypto::ed25519::public_key::from_pkix_der(der), std::integral_constant<size_t, 4>());
        }
        if (oid::is(o, oid::ed448)) {
            return take(crypto::ed448::public_key::from_pkix_der(der), std::integral_constant<size_t, 6>());
        }
        return {};
    }

    auto CertParser::extensions_of(DerReader list) noexcept -> expected<void, error> {
        size_t count = 0;
        while (!list.empty()) {
            size_t at = list.offset();
            DerReader ext, o, value;
            bool critical = false;
            if (++count > max_extensions) {
                return unexpected<error>(fail(at, "more than 64 extensions"));
            }
            if (!list.read(der::sequence, ext) || !ext.read_oid(o)) {
                return unexpected<error>(fail(at, "a malformed extension"));
            }
            if (ext.peek(der::boolean) && !ext.read_bool(critical)) {
                return unexpected<error>(fail(ext.offset(), "a malformed extension's critical flag"));
            }
            if (!ext.read(der::octet_string, value) || !ext.empty()) {
                return unexpected<error>(fail(ext.offset(), "a malformed extension's value"));
            }
            extension e;
            e.oid = string(oid_text(o.data(), o.size()));
            for (auto& seen : c.extensions) {
                if (seen.oid == e.oid) {
                    return unexpected<error>(fail(at, "an extension given twice"));
                }
            }
            e.critical = critical;
            e.value = copy(value.data(), value.size());
            c.extensions.push_back(std::move(e));
            bool unhandled = false;
            if (auto r = extension_of(o, critical, value, unhandled); !r) {
                return r;
            }
            if (critical && unhandled) {
                c.unhandled_critical.push_back(string(oid_text(o.data(), o.size())));
            }
        }
        return {};
    }

    auto CertParser::extension_of(const DerReader& o, bool critical, DerReader value, bool& unhandled) noexcept -> expected<void, error> {
        size_t at = value.offset();
        static constexpr unsigned char ce[] = {0x55, 0x1d};   // 2.5.29
        if (o.size() == 3 && std::memcmp(o.data(), ce, 2) == 0) {
            switch (o.data()[2]) {
                case 14: {   // subjectKeyIdentifier
                    DerReader id;
                    if (critical) {
                        return unexpected<error>(fail(at, "a subject key identifier marked critical"));
                    }
                    if (!value.read(der::octet_string, id) || !value.empty()) {
                        return unexpected<error>(fail(at, "a malformed subject key identifier"));
                    }
                    c.subject_key_id = copy(id.data(), id.size());
                    return {};
                }
                case 15: {   // keyUsage
                    const unsigned char* p;
                    size_t n;
                    unsigned unused;
                    if (!value.read_bit_string(p, n, unused) || !value.empty()) {
                        return unexpected<error>(fail(at, "a malformed key usage"));
                    }
                    uint16_t bits = 0;
                    for (unsigned i = 0; i < 9; ++i) {
                        if (i / 8 < n && (p[i / 8] >> (7 - i % 8) & 1)) {
                            bits = uint16_t(bits | 1u << i);
                        }
                    }
                    c.has_key_usage = true;
                    c.key_usage_bits = bits;
                    return {};
                }
                case 17: {   // subjectAltName
                    if (auto r = san_of(value); !r) {
                        return r;
                    }
                    c.has_san = true;
                    c.san_at = at;
                    c.san_size = value.size();
                    unhandled = c.dns_names.empty() && c.email_addresses.empty() && c.ip_addresses.empty() && c.uris.empty();
                    return {};
                }
                case 19: {   // basicConstraints
                    DerReader seq;
                    if (!value.read(der::sequence, seq) || !value.empty()) {
                        return unexpected<error>(fail(at, "malformed basic constraints"));
                    }
                    if (seq.peek(der::boolean) && !seq.read_bool(c.is_ca)) {
                        return unexpected<error>(fail(at, "malformed basic constraints"));
                    }
                    if (seq.peek(der::integer)) {
                        uint64_t n;
                        if (!seq.read_small_unsigned(n)) {
                            return unexpected<error>(fail(at, "a malformed path length constraint"));
                        }
                        c.max_path_len = int64_t(n);
                    }
                    if (!seq.empty()) {
                        return unexpected<error>(fail(at, "malformed basic constraints"));
                    }
                    c.basic_constraints_valid = true;
                    return {};
                }
                case 30:     // nameConstraints
                    return name_constraints_of(value, critical, unhandled);
                case 31:     // cRLDistributionPoints
                    return crl_distribution_points_of(value);
                case 32:     // certificatePolicies
                    return policies_of(value);
                case 33:     // policyMappings: read, not enforced
                case 36:     // policyConstraints
                case 54: {   // inhibitAnyPolicy
                    DerReader any;
                    unsigned char tag;
                    if (!value.read_any(tag, any) || !value.empty()) {
                        return unexpected<error>(fail(at, "a malformed policy extension"));
                    }
                    unhandled = true;   // policy validation is not done: refused where critical
                    return {};
                }
                case 35: {   // authorityKeyIdentifier
                    if (critical) {
                        return unexpected<error>(fail(at, "an authority key identifier marked critical"));
                    }
                    DerReader seq, id;
                    bool present;
                    if (!value.read(der::sequence, seq) || !value.empty() || !seq.read_optional(der::implicit0, id, present)) {
                        return unexpected<error>(fail(at, "a malformed authority key identifier"));
                    }
                    if (present) {
                        c.authority_key_id = copy(id.data(), id.size());
                    }
                    while (!seq.empty()) {
                        DerReader skip;
                        unsigned char tag;
                        if (!seq.read_any(tag, skip)) {
                            return unexpected<error>(fail(at, "a malformed authority key identifier"));
                        }
                    }
                    return {};
                }
                case 37:     // extKeyUsage
                    return ext_key_usage_of(value);
                default:
                    break;
            }
        } else if (oid::is(o, oid::authority_info_access)) {
            if (critical) {
                return unexpected<error>(fail(at, "authority information access marked critical"));
            }
            return authority_info_access_of(value);
        } else if (oid::is(o, oid::tls_feature)) {
            return tls_feature_of(value);
        }
        unhandled = true;
        return {};
    }

    auto CertParser::location_of(const DerReader& gn, size_t at, vector<string>& out, const char* what) noexcept -> expected<void, error> {
        if (!ia5_valid(gn.data(), gn.size())) {
            return unexpected<error>(fail(at, what));
        }
        if (out.size() == max_access_locations) {
            return unexpected<error>(fail(at, "more than 64 locations of one kind"));
        }
        out.push_back(text(gn));
        return {};
    }

    auto CertParser::authority_info_access_of(DerReader value) noexcept -> expected<void, error> {
        size_t at = value.offset();
        const char* what = "malformed authority information access";
        DerReader seq;
        if (!value.read(der::sequence, seq) || !value.empty()) {
            return unexpected<error>(fail(at, what));
        }
        while (!seq.empty()) {
            DerReader ad, method, gn;
            unsigned char tag;
            size_t dat = seq.offset();
            if (!seq.read(der::sequence, ad) || !ad.read_oid(method) || !ad.read_any(tag, gn) || !ad.empty()) {
                return unexpected<error>(fail(dat, what));
            }
            if (tag != 0x86) {
                continue;
            }
            if (oid::is(method, oid::ad_ocsp)) {
                if (auto r = location_of(gn, dat, c.ocsp_servers, what); !r) {
                    return r;
                }
            } else if (oid::is(method, oid::ad_ca_issuers)) {
                if (auto r = location_of(gn, dat, c.issuing_certificate_urls, what); !r) {
                    return r;
                }
            }
        }
        return {};
    }

    auto CertParser::crl_distribution_points_of(DerReader value) noexcept -> expected<void, error> {
        size_t at = value.offset();
        const char* what = "malformed CRL distribution points";
        DerReader seq;
        if (!value.read(der::sequence, seq) || !value.empty()) {
            return unexpected<error>(fail(at, what));
        }
        while (!seq.empty()) {
            DerReader dp;
            size_t dat = seq.offset();
            if (!seq.read(der::sequence, dp)) {
                return unexpected<error>(fail(dat, what));
            }
            DerReader name;
            bool present;
            if (!dp.read_optional(der::context0, name, present)) {
                return unexpected<error>(fail(dat, what));
            }
            if (present) {
                DerReader full;
                bool has_full;
                if (!name.read_optional(der::context0, full, has_full)) {
                    return unexpected<error>(fail(dat, what));
                }
                if (has_full) {
                    while (!full.empty()) {
                        DerReader gn;
                        unsigned char tag;
                        if (!full.read_any(tag, gn)) {
                            return unexpected<error>(fail(dat, what));
                        }
                        if (tag == 0x86) {
                            if (auto r = location_of(gn, dat, c.crl_distribution_points, what); !r) {
                                return r;
                            }
                        }
                    }
                } else {
                    DerReader rdn;
                    if (!name.read(der::context1, rdn)) {
                        return unexpected<error>(fail(dat, what));
                    }
                }
                if (!name.empty()) {
                    return unexpected<error>(fail(dat, what));
                }
            }
            while (!dp.empty()) {   // reasons [1], cRLIssuer [2]
                DerReader skip;
                unsigned char tag;
                if (!dp.read_any(tag, skip) || (tag != 0x81 && tag != 0xa2)) {
                    return unexpected<error>(fail(dat, what));
                }
            }
        }
        return {};
    }

    auto CertParser::tls_feature_of(DerReader value) noexcept -> expected<void, error> {
        size_t at = value.offset();
        DerReader seq;
        if (!value.read(der::sequence, seq) || !value.empty()) {
            return unexpected<error>(fail(at, "a malformed TLS feature extension"));
        }
        size_t count = 0;
        while (!seq.empty()) {
            uint64_t f;
            if (++count > max_access_locations || !seq.read_small_unsigned(f)) {
                return unexpected<error>(fail(at, "a malformed TLS feature extension"));
            }
            c.must_staple |= f == 5;
        }
        return {};
    }

    auto CertParser::san_of(DerReader value) noexcept -> expected<void, error> {
        size_t at = value.offset();
        DerReader seq;
        if (!value.read(der::sequence, seq) || !value.empty()) {
            return unexpected<error>(fail(at, "a malformed subject alternative name"));
        }
        size_t count = 0;
        while (!seq.empty()) {
            DerReader gn;
            unsigned char tag;
            size_t gat = seq.offset();
            if (++count > max_san_names) {
                return unexpected<error>(fail(gat, "more than 1024 subject alternative names"));
            }
            if (!seq.read_any(tag, gn)) {
                return unexpected<error>(fail(gat, "a malformed subject alternative name"));
            }
            switch (tag) {
                case 0x81:   // rfc822Name
                    if (!ia5_valid(gn.data(), gn.size())) {
                        return unexpected<error>(fail(gat, "an rfc822Name that is not IA5"));
                    }
                    c.email_addresses.push_back(text(gn));
                    break;
                case 0x82:   // dNSName
                    if (!ia5_valid(gn.data(), gn.size())) {
                        return unexpected<error>(fail(gat, "a dNSName that is not IA5"));
                    }
                    c.dns_names.push_back(text(gn));
                    break;
                case 0x86: { // uniformResourceIdentifier
                    std::string_view s(reinterpret_cast<const char*>(gn.data()), gn.size());
                    std::string_view host;
                    if (!ia5_valid(gn.data(), gn.size()) || !x509_names::uri_host(s, host) || (!host.empty() && !x509_names::domain_valid(host, false))) {
                        return unexpected<error>(fail(gat, "a URI that cannot be read"));
                    }
                    c.uris.push_back(text(gn));
                    break;
                }
                case 0x87: { // iPAddress
                    if (gn.size() != 4 && gn.size() != 16) {
                        return unexpected<error>(fail(gat, "an iPAddress that is not 4 or 16 bytes"));
                    }
                    // an IPv4-mapped IPv6 address (::ffff:a.b.c.d) is
                    // its IPv4 address, as Go's net.IP compares it and
                    // as an address asked is taken (address_of)
                    static constexpr unsigned char mapped[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
                    ip_address a;
                    if (gn.size() == 16 && std::memcmp(gn.data(), mapped, 12) == 0) {
                        std::memcpy(a.bytes.data(), gn.data() + 12, 4);
                        a.size = 4;
                    } else {
                        sgcl::detail::copy_bytes(a.bytes.data(), gn.data(), gn.size());
                        a.size = uint8_t(gn.size());
                    }
                    c.ip_addresses.push_back(a);
                    break;
                }
                default:     // otherName, x400Address, directoryName, ediPartyName, registeredID
                    break;
            }
        }
        return {};
    }

    auto CertParser::ext_key_usage_of(DerReader value) noexcept -> expected<void, error> {
        size_t at = value.offset();
        DerReader seq;
        if (!value.read(der::sequence, seq) || !value.empty()) {
            return unexpected<error>(fail(at, "malformed extended key usages"));
        }
        // SIZE (1..MAX) (RFC 5280 §4.2.1.12): an empty list is no list,
        // and read as none it would allow every usage (Go reads it so)
        if (seq.empty()) {
            return unexpected<error>(fail(at, "an extended key usage extension that lists no usage"));
        }
        size_t count = 0;
        while (!seq.empty()) {
            DerReader o;
            if (++count > max_ext_key_usages || !seq.read_oid(o)) {
                return unexpected<error>(fail(at, "malformed extended key usages"));
            }
            ext_key_usage u{};
            if (oid::is(o, oid::any_ext_key_usage)) {
                u = ext_key_usage::any;
            } else if (o.size() == sizeof oid::kp_prefix + 1 && std::memcmp(o.data(), oid::kp_prefix, sizeof oid::kp_prefix) == 0 && o.data()[7] >= 1 && o.data()[7] <= 9) {
                static constexpr ext_key_usage kp[] = {ext_key_usage::server_auth, ext_key_usage::client_auth, ext_key_usage::code_signing,
                    ext_key_usage::email_protection, ext_key_usage::ipsec_end_system, ext_key_usage::ipsec_tunnel, ext_key_usage::ipsec_user,
                    ext_key_usage::time_stamping, ext_key_usage::ocsp_signing};
                u = kp[o.data()[7] - 1];
            } else if (oid::is(o, oid::ms_sgc)) {
                u = ext_key_usage::microsoft_server_gated_crypto;
            } else if (oid::is(o, oid::ns_sgc)) {
                u = ext_key_usage::netscape_server_gated_crypto;
            } else if (oid::is(o, oid::ms_commercial_code_signing)) {
                u = ext_key_usage::microsoft_commercial_code_signing;
            } else if (oid::is(o, oid::ms_kernel_code_signing)) {
                u = ext_key_usage::microsoft_kernel_code_signing;
            } else {
                c.unknown_ext_key_usages.push_back(string(oid_text(o.data(), o.size())));
                continue;
            }
            c.ext_key_usages.push_back(u);
        }
        return {};
    }

    auto CertParser::policies_of(DerReader value) noexcept -> expected<void, error> {
        size_t at = value.offset();
        DerReader seq;
        if (!value.read(der::sequence, seq) || !value.empty()) {
            return unexpected<error>(fail(at, "malformed certificate policies"));
        }
        while (!seq.empty()) {
            DerReader info, o;
            if (c.policies.size() == max_policies || !seq.read(der::sequence, info) || !info.read_oid(o)) {
                return unexpected<error>(fail(at, "malformed certificate policies"));
            }
            if (!info.empty()) {
                DerReader qualifiers;
                if (!info.read(der::sequence, qualifiers) || !info.empty()) {
                    return unexpected<error>(fail(at, "malformed policy qualifiers"));
                }
            }
            string p(oid_text(o.data(), o.size()));
            for (auto& q : c.policies) {
                if (q == p) {
                    return unexpected<error>(fail(at, "a certificate policy given twice"));
                }
            }
            c.policies.push_back(p);
        }
        return {};
    }

    auto CertParser::name_constraints_of(DerReader value, bool critical, bool& unhandled) noexcept -> expected<void, error> {
        (void)critical;
        size_t at = value.offset();
        DerReader seq, permitted, excluded;
        bool has_permitted, has_excluded;
        if (!value.read(der::sequence, seq) || !value.empty() || !seq.read_optional(der::context0, permitted, has_permitted)
            || !seq.read_optional(der::context1, excluded, has_excluded) || !seq.empty()) {
            return unexpected<error>(fail(at, "malformed name constraints"));
        }
        if ((!has_permitted && !has_excluded) || (permitted.empty() && excluded.empty())) {
            return unexpected<error>(fail(at, "empty name constraints"));
        }
        // GeneralSubtrees is SIZE (1..MAX) (RFC 5280 §4.2.1.10): an empty
        // list of either kind is no list, and read as none it would lift a
        // constraint (Go reads it so)
        if ((has_permitted && permitted.empty()) || (has_excluded && excluded.empty())) {
            return unexpected<error>(fail(at, has_permitted && permitted.empty() ? "name constraints with an empty list of permitted subtrees"
                                                                                  : "name constraints with an empty list of excluded subtrees"));
        }
        size_t count = 0;
        auto subtrees = [&](DerReader list, vector<string>& dns, vector<ip_range>& ips, vector<string>& emails, vector<string>& uris) -> expected<void, error> {
            while (!list.empty()) {
                DerReader subtree, base;
                unsigned char tag;
                size_t sat = list.offset();
                if (++count > max_constraint_subtrees) {
                    return unexpected<error>(fail(sat, "more than 256 name constraint subtrees"));
                }
                if (!list.read(der::sequence, subtree) || !subtree.read_any(tag, base)) {
                    return unexpected<error>(fail(sat, "a malformed name constraint"));
                }
                // minimum [0] and maximum [1] (RFC 5280 §4.2.1.10): the
                // profile has the minimum zero and no maximum, and a critical
                // extension with other values must be processed or refused;
                // they are not processed here, so such a subtree makes the
                // extension unhandled (refused where critical; where not, the
                // base is kept as if they were absent). A minimum written as
                // zero is the default and changes nothing
                while (!subtree.empty()) {
                    DerReader field;
                    unsigned char t;
                    if (!subtree.read_any(t, field)) {
                        return unexpected<error>(fail(sat, "a malformed name constraint"));
                    }
                    bool zero_minimum = t == 0x80 && field.size() == 1 && field.data()[0] == 0;
                    if (!zero_minimum) {
                        unhandled = true;
                    }
                }
                std::string_view s(reinterpret_cast<const char*>(base.data()), base.size());
                switch (tag) {
                    case 0x82:   // dNSName
                        if (!ia5_valid(base.data(), base.size()) || !x509_names::domain_valid(s, true)) {
                            return unexpected<error>(fail(sat, "a dNSName constraint that cannot be read"));
                        }
                        dns.push_back(text(base));
                        break;
                    case 0x87: { // iPAddress: an address and a mask
                        if (base.size() != 8 && base.size() != 32) {
                            return unexpected<error>(fail(sat, "an IP constraint that is not 8 or 32 bytes"));
                        }
                        size_t half = base.size() / 2;
                        const unsigned char* p = base.data();
                        bool zero = false;
                        for (size_t i = 0; i < half; ++i) {
                            unsigned char m = p[half + i];
                            if (zero ? m != 0 : !(m == 0xff || m == 0x00 || m == 0x80 || m == 0xc0 || m == 0xe0 || m == 0xf0 || m == 0xf8 || m == 0xfc || m == 0xfe)) {
                                return unexpected<error>(fail(sat, "an IP constraint with a mask that is not ones then zeros"));
                            }
                            zero = zero || m != 0xff;
                        }
                        static constexpr unsigned char mapped[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
                        if (half == 16 && std::memcmp(p, mapped, 12) == 0) {
                            return unexpected<error>(fail(sat, "an IP constraint of an IPv4-mapped IPv6 address"));
                        }
                        ip_range r;
                        sgcl::detail::copy_bytes(r.address.bytes.data(), p, half);
                        sgcl::detail::copy_bytes(r.mask.bytes.data(), p + half, half);
                        r.address.size = r.mask.size = uint8_t(half);
                        ips.push_back(r);
                        break;
                    }
                    case 0x81: { // rfc822Name: a mailbox or a domain
                        std::string local, domain;
                        bool ok = ia5_valid(base.data(), base.size())
                               && (s.find('@') != std::string_view::npos ? x509_names::parse_mailbox(s, local, domain) : x509_names::domain_valid(s, true));
                        if (!ok) {
                            return unexpected<error>(fail(sat, "an rfc822Name constraint that cannot be read"));
                        }
                        emails.push_back(text(base));
                        break;
                    }
                    case 0x86:   // uniformResourceIdentifier: a domain
                        if (!ia5_valid(base.data(), base.size()) || x509_names::looks_like_ipv4(s) || x509_names::looks_like_ipv6(s) || !x509_names::domain_valid(s, true)) {
                            return unexpected<error>(fail(sat, "a URI constraint that cannot be read"));
                        }
                        uris.push_back(text(base));
                        break;
                    default:
                        unhandled = true;
                        break;
                }
            }
            return {};
        };
        if (auto r = subtrees(permitted, c.permitted_dns, c.permitted_ip, c.permitted_email, c.permitted_uri); !r) {
            return r;
        }
        if (auto r = subtrees(excluded, c.excluded_dns, c.excluded_ip, c.excluded_email, c.excluded_uri); !r) {
            return r;
        }
        c.has_name_constraints = true;
        return {};
    }
}

namespace sgcl::inline v1::crypto::x509::detail {
    auto CertParser::signature_algorithm_of(DerReader alg) noexcept -> expected<void, error> {
        return read_signature_algorithm(alg, c.sig_algorithm, c.sig_algorithm_oid);
    }
}
