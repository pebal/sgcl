//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of the creation part of sgcl/crypto/x509.h, formerly detail/x509_create.h, and of signing_key
// (sgcl/crypto/x509_signing_key.h) (DESIGN 570: the compiled library; tools/move_bodies.py; DESIGN 1035, 1036)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/thread.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/detail/der.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/crypto/ed448.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/hash_id.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/p384.h>
#include <sgcl/crypto/p521.h>
#include <sgcl/crypto/pkcs11.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/rsa.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/sha1.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/crypto/sha512.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/crypto/x509_signing_key.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/zone.h>
#include <src/crypto/pkcs11_state.h>
#include <src/crypto/pkcs12_state.h>

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::crypto::x509 {
    auto signing_key::public_key_der() const -> vector<byte> {
        if (_token) {
            return pkcs11::detail::token_public_key_der(pkcs11::detail::Pkcs11Access::make(_token_key));
        }
        if (_file) {
            // kept beside the key when the file was read: no secret, read
            // after the file's close() too (DESIGN 1035); a state dying in
            // the sweep that runs this thread's destructor is not read: it
            // may be destroyed already (RULES 3.8; DESIGN 1035 round 3)
            const auto* s = sgcl::detail::nonnull(_file);
            if (sgcl::detail::dies_in_sweep(s)) [[unlikely]] {
                throw std::logic_error(std::string(detail::SignerUse::closed().message().as_string_view()));
            }
            const auto& der = s->key->public_der;
            return vector<byte>(reinterpret_cast<const byte*>(der.data()), reinterpret_cast<const byte*>(der.data()) + der.size());
        }
        switch (_kind) {
            case key_kind::p256: return static_cast<const p256::private_key*>(_key)->public_key().to_pkix_der();
            case key_kind::p384: return static_cast<const p384::private_key*>(_key)->public_key().to_pkix_der();
            case key_kind::p521: return static_cast<const p521::private_key*>(_key)->public_key().to_pkix_der();
            case key_kind::ed25519: return static_cast<const ed25519::private_key*>(_key)->public_key().to_pkix_der();
            case key_kind::ed448: return static_cast<const ed448::private_key*>(_key)->public_key().to_pkix_der();
            case key_kind::rsa: return static_cast<const rsa::private_key*>(_key)->public_key().to_pkix_der();
            case key_kind::none: break;
        }
        return {};
    }

    namespace detail {
        void der_header(DerBytes& out, unsigned char tag, size_t len) {
            out.push_back(tag);
            if (len < 0x80) {
                out.push_back(static_cast<unsigned char>(len));
                return;
            }
            unsigned char k = 0;
            for (size_t l = len; l; l >>= 8) {
                ++k;
            }
            out.push_back(static_cast<unsigned char>(0x80 | k));
            for (int i = k - 1; i >= 0; --i) {
                out.push_back(static_cast<unsigned char>(len >> (8 * i)));
            }
        }

        DerBytes der_unsigned(const unsigned char* p, size_t n) {
            while (n > 1 && p[0] == 0) {
                ++p;
                --n;
            }
            DerBytes c;
            if (n == 0) {
                c.push_back(0);
            } else {
                if (p[0] & 0x80) {
                    c.push_back(0);
                }
                der_append(c, p, n);
            }
            return der_tlv(der::integer, c);
        }

        DerBytes der_small(uint64_t v) {
            unsigned char b[8];
            for (int i = 0; i < 8; ++i) {
                b[i] = static_cast<unsigned char>(v >> (56 - 8 * i));
            }
            return der_unsigned(b, 8);
        }

        bool oid_der(std::string_view dotted, DerBytes& out) {
            std::vector<uint64_t> arcs;
            size_t at = 0;
            while (at <= dotted.size()) {
                size_t dot = dotted.find('.', at);
                if (dot == std::string_view::npos) {
                    dot = dotted.size();
                }
                if (dot == at || dot - at > 19) {
                    return false;
                }
                uint64_t v = 0;
                for (size_t i = at; i < dot; ++i) {
                    if (dotted[i] < '0' || dotted[i] > '9') {
                        return false;
                    }
                    v = v * 10 + uint64_t(dotted[i] - '0');
                }
                arcs.push_back(v);
                at = dot + 1;
            }
            if (arcs.size() < 2 || arcs[0] > 2 || (arcs[0] < 2 && arcs[1] > 39) || arcs[1] > UINT64_MAX - 80) {
                return false;
            }
            auto put = [&](uint64_t v) {
                unsigned char tmp[10];
                int k = 0;
                do {
                    tmp[k++] = static_cast<unsigned char>(v & 0x7f);
                    v >>= 7;
                } while (v);
                while (k > 1) {
                    out.push_back(static_cast<unsigned char>(tmp[--k] | 0x80));
                }
                out.push_back(tmp[0]);
            };
            put(arcs[0] * 40 + arcs[1]);
            for (size_t i = 2; i < arcs.size(); ++i) {
                put(arcs[i]);
            }
            return true;
        }

        DerBytes der_oid_text(std::string_view dotted, const char* what) {
            DerBytes c;
            if (!oid_der(dotted, c)) {
                throw std::invalid_argument(std::string("sgcl::crypto::x509: ") + what + " is not an OID: " + std::string(dotted));
            }
            return der_tlv(der::object_identifier, c);
        }

        DerBytes der_directory_string(std::string_view s) {
            bool printable = true;
            for (unsigned char ch : s) {
                bool ok = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == ' ' || ch == '\'' || ch == '(' || ch == ')'
                    || ch == '+' || ch == ',' || ch == '-' || ch == '.' || ch == '/' || ch == ':' || ch == '=' || ch == '?';
                printable &= ok;
            }
            return der_tlv(printable ? der::printable_string : der::utf8_string, s);
        }

        DerBytes der_name(const string& common_name, const vector<string>& organization) {
            DerBytes rdns;
            auto rdn = [&](const DerBytes& type, std::string_view value) {
                DerBytes atv = type;
                der_append(atv, der_directory_string(value));
                der_append(rdns, der_tlv(der::set, der_tlv(der::sequence, atv)));
            };
            for (auto& o : organization) {
                rdn(der_oid(oid_o), o.as_string_view());
            }
            if (!common_name.empty()) {
                rdn(der_oid(oid_cn), common_name.as_string_view());
            }
            return der_tlv(der::sequence, rdns);
        }

        DerBytes der_time(const time::datetime& t) {
            const auto u = time::datetime::from_unix(t.unix_seconds(), time::zone::utc());
            const int y = u.year();
            char b[16];
            auto two = [](char* p, int v) {
                p[0] = char('0' + v / 10);
                p[1] = char('0' + v % 10);
            };
            size_t n = 0;
            if (y >= 1950 && y < 2050) {
                two(b, y % 100);
                n = 2;
            } else {
                two(b, y / 100);
                two(b + 2, y % 100);
                n = 4;
            }
            two(b + n, int(u.month()));
            two(b + n + 2, u.day());
            two(b + n + 4, u.hour());
            two(b + n + 6, u.minute());
            two(b + n + 8, u.second());
            b[n + 10] = 'Z';
            return der_tlv(y >= 1950 && y < 2050 ? der::utc_time : der::generalized_time, std::string_view(b, n + 11));
        }

        void require_ia5(std::string_view s, const char* what) {
            for (unsigned char ch : s) {
                if (ch >= 0x80) {
                    throw std::invalid_argument(std::string("sgcl::crypto::x509: ") + what + " is not ASCII (an IDN goes as its A-label): " + std::string(s));
                }
            }
            if (s.empty()) {
                throw std::invalid_argument(std::string("sgcl::crypto::x509: an empty ") + what);
            }
        }

        DerBytes der_san(const vector<string>& dns, const vector<ip_address>& ips, const vector<string>& emails, const vector<string>& uris) {
            DerBytes names;
            for (auto& e : emails) {
                require_ia5(e.as_string_view(), "email address");
                der_append(names, der_tlv(0x81, e.as_string_view()));
            }
            for (auto& d : dns) {
                require_ia5(d.as_string_view(), "DNS name");
                der_append(names, der_tlv(0x82, d.as_string_view()));
            }
            for (auto& u : uris) {
                require_ia5(u.as_string_view(), "URI");
                der_append(names, der_tlv(0x86, u.as_string_view()));
            }
            for (auto& a : ips) {
                if (a.size != 4 && a.size != 16) {
                    throw std::invalid_argument("sgcl::crypto::x509: an IP address of neither 4 nor 16 bytes");
                }
                der_append(names, der_tlv(0x87, reinterpret_cast<const unsigned char*>(a.bytes.data()), a.size));
            }
            return der_tlv(der::sequence, names);
        }

        DerBytes der_extension(const DerBytes& oid, bool critical, const DerBytes& value) {
            DerBytes e = oid;
            if (critical) {
                const unsigned char t[] = {der::boolean, 1, 0xff};
                der_append(e, t, 3);
            }
            der_append(e, der_tlv(der::octet_string, value));
            return der_tlv(der::sequence, e);
        }

        DerBytes der_key_usage(uint16_t bits) {
            unsigned char b[3] = {0, 0, 0};
            // bit 0 is the most significant bit of the first byte
            for (int i = 0; i < 9; ++i) {
                if (bits & (1u << i)) {
                    b[1 + i / 8] |= static_cast<unsigned char>(0x80 >> (i % 8));
                }
            }
            size_t n = b[2] ? 2 : b[1] ? 1 : 0;
            unsigned unused = 0;
            if (n) {
                unsigned char last = b[n];
                while (!(last & 1)) {
                    last >>= 1;
                    ++unused;
                }
            }
            b[0] = static_cast<unsigned char>(unused);
            return der_tlv(der::bit_string, b, n + 1);
        }

        DerBytes der_ext_key_usage(const vector<ext_key_usage>& usages) {
            DerBytes list;
            for (auto u : usages) {
                switch (u) {
                    case ext_key_usage::any: der_append(list, der_oid(oid::any_ext_key_usage)); break;
                    case ext_key_usage::microsoft_server_gated_crypto: der_append(list, der_oid(oid::ms_sgc)); break;
                    case ext_key_usage::netscape_server_gated_crypto: der_append(list, der_oid(oid::ns_sgc)); break;
                    case ext_key_usage::microsoft_commercial_code_signing: der_append(list, der_oid(oid::ms_commercial_code_signing)); break;
                    case ext_key_usage::microsoft_kernel_code_signing: der_append(list, der_oid(oid::ms_kernel_code_signing)); break;
                    default: {
                        unsigned k = unsigned(u) - unsigned(ext_key_usage::server_auth) + 1;   // 1.3.6.1.5.5.7.3.k
                        if (k < 1 || k > 9) {
                            throw std::invalid_argument("sgcl::crypto::x509: an extended key usage of no value of its enumeration");
                        }
                        DerBytes o(oid::kp_prefix, oid::kp_prefix + sizeof oid::kp_prefix);
                        o.push_back(static_cast<unsigned char>(k));
                        der_append(list, der_tlv(der::object_identifier, o));
                    }
                }
            }
            return der_tlv(der::sequence, list);
        }

        DerBytes key_identifier(span<const byte> spki) {
            DerReader in(reinterpret_cast<const unsigned char*>(spki.data()), spki.size()), seq, alg;
            const unsigned char* bits;
            size_t n;
            unsigned unused;
            if (!in.read(der::sequence, seq) || !seq.read(der::sequence, alg) || !seq.read_bit_string(bits, n, unused)) {
                throw std::invalid_argument("sgcl::crypto::x509: a public key that is not a SubjectPublicKeyInfo in DER");
            }
            auto h = sha1::of(span<const byte>(reinterpret_cast<const byte*>(bits), n));
            return DerBytes(reinterpret_cast<const unsigned char*>(h.data()), reinterpret_cast<const unsigned char*>(h.data()) + h.size());
        }

        expected<DerBytes, error> der_signed(const DerBytes& tbs, const SignerUse& use) {
            auto signed_ = SignerAccess::sign(use, as_bytes(tbs));
            if (!signed_) {
                return unexpected(signed_.error());   // the token's error, or closed
            }
            const auto& sig = *signed_;
            DerBytes body = tbs;
            der_append(body, SignerAccess::algorithm(use.key()));
            DerBytes bits;
            bits.push_back(0);
            der_append(bits, reinterpret_cast<const unsigned char*>(sig.data()), sig.size());
            der_append(body, der_tlv(der::bit_string, bits));
            return der_tlv(der::sequence, body);
        }

        bool overridden(const vector<extension>& extra, const unsigned char* o, size_t n) {
            const std::string text = oid_text(o, n);
            for (auto& e : extra) {
                if (e.oid.as_string_view() == text) {
                    return true;
                }
            }
            return false;
        }

        void der_extra(DerBytes& list, const vector<extension>& extra) {
            for (size_t i = 0; i < extra.size(); ++i) {
                for (size_t j = 0; j < i; ++j) {
                    if (extra[j].oid == extra[i].oid) {
                        throw std::invalid_argument("sgcl::crypto::x509: an extension given twice: " + std::string(extra[i].oid.as_string_view()));
                    }
                }
                const auto& e = extra[i];
                DerBytes value(reinterpret_cast<const unsigned char*>(e.value.data()), reinterpret_cast<const unsigned char*>(e.value.data()) + e.value.size());
                der_append(list, der_extension(der_oid_text(e.oid.as_string_view(), "an extension's OID"), e.critical, value));
            }
        }
    }

    std::vector<unsigned char> signing_key::_algorithm_der() const {
        using namespace detail;
        switch (_kind) {
            case key_kind::p256: return der_tlv(der::sequence, der_oid(oid::ecdsa_sha256));
            case key_kind::p384: return der_tlv(der::sequence, der_oid(oid::ecdsa_sha384));
            case key_kind::p521: return der_tlv(der::sequence, der_oid(oid::ecdsa_sha512));
            case key_kind::ed25519: return der_tlv(der::sequence, der_oid(oid::ed25519));
            case key_kind::ed448: return der_tlv(der::sequence, der_oid(oid::ed448));
            case key_kind::rsa: {
                DerBytes a = der_oid(oid::sha256_rsa);
                const unsigned char null[] = {der::null, 0};
                der_append(a, null, 2);
                return der_tlv(der::sequence, a);
            }
            case key_kind::none: break;
        }
        return {};
    }

    error detail::SignerUse::closed() {
        return error(errc::closed, string("sgcl::crypto::x509::signing_key: the key of a closed pkcs12 file"));
    }

    secret_bytes signing_key::_pkcs8_der(bool open) const {
        if (_token) {
            throw std::logic_error("sgcl::crypto::x509: a key on a PKCS #11 token is not exported");
        }
        if (!open) {   // the caller's use: a pkcs12 file's key held open against its close()
            throw std::logic_error(std::string(detail::SignerUse::closed().message().as_string_view()));   // pkcs12::encode: no error channel
        }
        switch (_kind) {
            case key_kind::p256: return static_cast<const p256::private_key*>(_key)->to_pkcs8_der();
            case key_kind::p384: return static_cast<const p384::private_key*>(_key)->to_pkcs8_der();
            case key_kind::p521: return static_cast<const p521::private_key*>(_key)->to_pkcs8_der();
            case key_kind::ed25519: return static_cast<const ed25519::private_key*>(_key)->to_pkcs8_der();
            case key_kind::ed448: return static_cast<const ed448::private_key*>(_key)->to_pkcs8_der();
            case key_kind::rsa: return static_cast<const rsa::private_key*>(_key)->to_pkcs8_der();
            case key_kind::none: break;
        }
        return {};
    }

    expected<vector<byte>, error> signing_key::_sign(bool open, span<const byte> data) const {
        if (_token) {
            // a failure of the device is data from outside: the signing
            // function's error (RULES §4 "Errors"; review 1000 O-3)
            return pkcs11::detail::token_sign_x509(pkcs11::detail::Pkcs11Access::make(_token_key), data);
        }
        if (!open) {   // the caller's use: a pkcs12 file's key held open against its close() for this signature
            return unexpected(detail::SignerUse::closed());
        }
        switch (_kind) {
            case key_kind::p256: {
                auto d = sha256::of(data);
                return static_cast<const p256::private_key*>(_key)->sign_digest(span<const byte>(d.data(), d.size()));
            }
            case key_kind::p384: {
                auto d = sha384::of(data);
                return static_cast<const p384::private_key*>(_key)->sign_digest(span<const byte>(d.data(), d.size()));
            }
            case key_kind::p521: {
                auto d = sha512::of(data);
                return static_cast<const p521::private_key*>(_key)->sign_digest(span<const byte>(d.data(), d.size()));
            }
            case key_kind::ed25519: {
                auto s = static_cast<const ed25519::private_key*>(_key)->sign(data);
                return vector<byte>(s.data(), s.data() + s.size());
            }
            case key_kind::ed448: {
                auto s = static_cast<const ed448::private_key*>(_key)->sign(data);
                return vector<byte>(s.data(), s.data() + s.size());
            }
            case key_kind::rsa: {
                auto d = sha256::of(data);
                return static_cast<const rsa::private_key*>(_key)->sign_digest(hash_id::sha256, span<const byte>(d.data(), d.size()));
            }
            case key_kind::none: break;
        }
        return vector<byte>();
    }

    namespace {
        // A certificate of the template signed under the caller's use of the
        // key, which is open
        expected<certificate, error> certificate_under(const certificate_template& t, span<const byte> subject_key, const certificate* issuer,
                                                       const detail::SignerUse& use) {
            using namespace detail;
            const signing_key& key = use.key();
            DerBytes tbs;
            // version v3
            der_append(tbs, der_tlv(der::context0, der_small(2)));
            // serialNumber
            if (t.serial_number.empty()) {
                unsigned char r[16];
                crypto::random::fill(span<byte>(reinterpret_cast<byte*>(r), 16));
                r[0] &= 0x7f;
                r[0] |= 0x40;   // 16 bytes, positive, never shortened
                der_append(tbs, der_unsigned(r, 16));
            } else {
                if (t.serial_number.size() > 20 || (t.serial_number[0] & byte(0x80)) != byte(0)) {
                    throw std::invalid_argument("sgcl::crypto::x509: a serial number past 20 bytes or negative (RFC 5280 §4.1.2.2)");
                }
                der_append(tbs, der_unsigned(reinterpret_cast<const unsigned char*>(t.serial_number.data()), t.serial_number.size()));
            }
            // signature
            der_append(tbs, SignerAccess::algorithm(key));
            // issuer: the issuer's subject as its certificate has it
            DerBytes subject = der_name(t.common_name, t.organization);
            if (issuer) {
                auto raw = issuer->raw_subject();
                der_append(tbs, reinterpret_cast<const unsigned char*>(raw.data()), raw.size());
            } else {
                der_append(tbs, subject);
            }
            // validity
            const time::datetime from = t.not_before ? *t.not_before : time::now();
            const time::datetime to = t.not_after ? *t.not_after : from + 365 * 24 * hour;
            if (to.unix_seconds() < from.unix_seconds()) {
                throw std::invalid_argument("sgcl::crypto::x509: not_after before not_before");
            }
            {
                DerBytes v = der_time(from);
                der_append(v, der_time(to));
                der_append(tbs, der_tlv(der::sequence, v));
            }
            der_append(tbs, subject);
            der_append(tbs, reinterpret_cast<const unsigned char*>(subject_key.data()), subject_key.size());
            // extensions
            DerBytes list;
            const DerBytes ski = key_identifier(subject_key);
            if (!overridden(t.extensions, oid_ski, sizeof oid_ski)) {
                der_append(list, der_extension(der_oid(oid_ski), false, der_tlv(der::octet_string, ski)));
            }
            if (issuer && !issuer->subject_key_id().empty() && !overridden(t.extensions, oid_aki, sizeof oid_aki)) {
                const auto& id = issuer->subject_key_id();
                DerBytes aki = der_tlv(0x80, reinterpret_cast<const unsigned char*>(id.data()), id.size());
                der_append(list, der_extension(der_oid(oid_aki), false, der_tlv(der::sequence, aki)));
            }
            if (!overridden(t.extensions, oid_key_usage, sizeof oid_key_usage)) {
                uint16_t bits;
                if (t.key_usage) {
                    bits = uint16_t(*t.key_usage);
                } else if (t.is_ca) {
                    bits = uint16_t(key_usage::cert_sign | key_usage::crl_sign | key_usage::digital_signature);
                } else {
                    bits = uint16_t(key_usage::digital_signature);
                    DerReader in(reinterpret_cast<const unsigned char*>(subject_key.data()), subject_key.size()), seq, alg, o;
                    if (in.read(der::sequence, seq) && seq.read(der::sequence, alg) && alg.read_oid(o) && oid::is(o, oid::rsa_encryption)) {
                        bits |= uint16_t(key_usage::key_encipherment);
                    }
                }
                if (bits) {
                    der_append(list, der_extension(der_oid(oid_key_usage), true, der_key_usage(bits)));
                }
            }
            if (!t.ext_key_usages.empty() && !overridden(t.extensions, oid_ext_key_usage, sizeof oid_ext_key_usage)) {
                der_append(list, der_extension(der_oid(oid_ext_key_usage), t.critical_ext_key_usage, der_ext_key_usage(t.ext_key_usages)));
            }
            if (!overridden(t.extensions, oid_basic_constraints, sizeof oid_basic_constraints)) {
                DerBytes bc;
                if (t.is_ca) {
                    const unsigned char yes[] = {der::boolean, 1, 0xff};
                    der_append(bc, yes, 3);
                    if (t.max_path_length) {
                        if (*t.max_path_length < 0) {
                            throw std::invalid_argument("sgcl::crypto::x509: a negative max_path_length");
                        }
                        der_append(bc, der_small(uint64_t(*t.max_path_length)));
                    }
                }
                der_append(list, der_extension(der_oid(oid_basic_constraints), true, der_tlv(der::sequence, bc)));
            }
            const bool names = !t.dns_names.empty() || !t.ip_addresses.empty() || !t.email_addresses.empty() || !t.uris.empty();
            if (names && !overridden(t.extensions, oid_san, sizeof oid_san)) {
                // critical when the subject is empty (§4.2.1.6)
                const bool empty_subject = t.common_name.empty() && t.organization.empty();
                der_append(list, der_extension(der_oid(oid_san), empty_subject, der_san(t.dns_names, t.ip_addresses, t.email_addresses, t.uris)));
            }
            der_extra(list, t.extensions);
            der_append(tbs, der_tlv(der::context3, der_tlv(der::sequence, list)));
            auto der = der_signed(der_tlv(der::sequence, tbs), use);
            if (!der) {
                return unexpected(der.error());
            }
            auto c = certificate::parse(as_bytes(*der));
            if (!c) {
                throw std::invalid_argument("sgcl::crypto::x509: the template makes a certificate the parser refuses: " + std::string(c.error().message().as_string_view()));
            }
            return std::move(*c);
        }
    }

    namespace detail {
        // The issuer's form: its one use of the key opened before anything
        // reads it (DESIGN 1035 round 3)
        expected<certificate, error> make_certificate(const certificate_template& t, span<const byte> subject_key, const certificate* issuer,
                                                      const signing_key& key) {
            const SignerUse use(key);
            if (!use) {
                return unexpected(SignerUse::closed());
            }
            return certificate_under(t, subject_key, issuer, use);
        }
    }

    expected<certificate_request, error> create_certificate_request(const certificate_request_template& t, const signing_key& key) {
        using namespace detail;
        const SignerUse use(key);   // a pkcs12 file's key held open against its close(), before anything reads it (DESIGN 1035 round 3)
        if (!use) {
            return unexpected(SignerUse::closed());
        }
        DerBytes info = der_small(0);
        der_append(info, der_name(t.common_name, t.organization));
        auto spki = key.public_key_der();
        der_append(info, reinterpret_cast<const unsigned char*>(spki.data()), spki.size());
        DerBytes list;
        const bool names = !t.dns_names.empty() || !t.ip_addresses.empty() || !t.email_addresses.empty() || !t.uris.empty();
        if (names && !overridden(t.extensions, oid_san, sizeof oid_san)) {
            der_append(list, der_extension(der_oid(oid_san), false, der_san(t.dns_names, t.ip_addresses, t.email_addresses, t.uris)));
        }
        der_extra(list, t.extensions);
        DerBytes attributes;
        if (!list.empty()) {
            DerBytes attr = der_oid(oid_extension_request);
            der_append(attr, der_tlv(der::set, der_tlv(der::sequence, list)));
            attributes = der_tlv(der::sequence, attr);
        }
        der_append(info, der_tlv(der::context0, attributes));
        auto der = der_signed(der_tlv(der::sequence, info), use);
        if (!der) {
            return unexpected(der.error());
        }
        auto r = certificate_request::parse(as_bytes(*der));
        if (!r) {
            throw std::invalid_argument("sgcl::crypto::x509: the template makes a request the parser refuses: " + std::string(r.error().message().as_string_view()));
        }
        return std::move(*r);
    }
}

namespace sgcl::inline v1::crypto::x509::detail {
    DerBytes der_tlv(unsigned char tag, const unsigned char* p, size_t n) {
        DerBytes out;
        out.reserve(n + 6);
        der_header(out, tag, n);
        der_append(out, p, n);
        return out;
    }
}

namespace sgcl::inline v1::crypto::x509 {
    expected<certificate, error> create_certificate(const certificate_template& t, const signing_key& key) {
        const detail::SignerUse use(key);   // a pkcs12 file's key held open against its close(), before anything reads it (DESIGN 1035 round 3)
        if (!use) {
            return unexpected(detail::SignerUse::closed());
        }
        auto spki = key.public_key_der();
        return certificate_under(t, spki.as_slice(), nullptr, use);
    }
}
