//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A CMS SignedData made and read in parts (signed_data.h)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/hash_id.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/crypto/x509_signing_key.h>
#include <src/crypto/detail/cms.h>
#include <src/crypto/detail/signed_data.h>
#include <src/crypto/detail/der_plan.h>
#include <src/crypto/detail/owned_bytes.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::crypto::detail::cms {
    error fail(errc code, std::string_view who, std::string_view what) {
        std::string m(who);
        m += what;
        return error(code, string(m));
    }

    namespace {
        asn1 issuer_serial(const x509::certificate& c) {
            const asn1 is = issuer_and_serial(c);   // { issuer Name, serial INTEGER }
            return asn1::sequence({asn1::sequence({asn1::explicit_tag(4, is[0])}), is[1]});
        }

        bool same_bytes(span<const byte> a, span<const byte> b) noexcept {
            return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size()) == 0);
        }
    }

    asn1 ess_cert_id_v2(const x509::certificate& c, hash_id h) {
        auto d = digest_of_bytes(h, c.raw());
        if (h == hash_id::sha256) {
            return asn1::sequence({asn1::octet_string(d), issuer_serial(c)});
        }
        return asn1::sequence({algorithm(oid_of(h)), asn1::octet_string(d), issuer_serial(c)});
    }

    asn1 signing_certificate_v2(const x509::certificate& c, hash_id h) {
        return asn1::sequence(
            {asn1::object_identifier(attr_signing_certificate_v2), asn1::set_of({asn1::sequence({asn1::sequence({ess_cert_id_v2(c, h)})})})});
    }

    expected<void, error> check_signing_certificate(const asn1& value, bool v2, const x509::certificate& c, std::string_view who) {
        if (!value.is(asn1::type::sequence) || value.size() < 1 || !value[0].is(asn1::type::sequence) || value[0].size() < 1) {
            return unexpected(fail(errc::malformed, who, "a signing-certificate attribute that does not read"));
        }
        const asn1 id = value[0][0];
        if (!id.is(asn1::type::sequence) || id.size() < 1) {
            return unexpected(fail(errc::malformed, who, "an ESSCertID that does not read"));
        }
        size_t at = 0;
        hash_id h = v2 ? hash_id::sha256 : hash_id::sha1;
        if (v2 && id[0].is(asn1::type::sequence)) {
            auto o = id[0].size() >= 1 ? id[0][0].as_oid() : nullopt;
            auto hh = o ? digest_of(*o) : nullopt;
            if (!hh) {
                return unexpected(fail(errc::unsupported, who, "an ESSCertIDv2 of a hash the module does not have"));
            }
            h = *hh;
            ++at;
        }
        auto given = id[at].as_bytes();
        if (!given || !id[at].is(asn1::type::octet_string)) {
            return unexpected(fail(errc::malformed, who, "an ESSCertID without its hash"));
        }
        auto mine = digest_of_bytes(h, c.raw());
        if (!same_bytes(*given, mine)) {
            return unexpected(fail(errc::verification, who, "the signing certificate attribute names another certificate than the signer's"));
        }
        if (at + 1 < id.size()) {
            // IssuerSerial: a directoryName of the issuer, the serial number
            const asn1 is = id[at + 1];
            const bool reads = is.is(asn1::type::sequence) && is.size() == 2 && is[0].is(asn1::type::sequence) && is[0].size() >= 1;
            if (!reads) {
                return unexpected(fail(errc::malformed, who, "an IssuerSerial that does not read"));
            }
            bool issuer_ok = false;
            for (const asn1 gn : is[0]) {
                if (gn.is_context(4) && gn.size() == 1 && same_bytes(gn[0].bytes(), c.raw_issuer())) {
                    issuer_ok = true;
                }
            }
            const auto& serial = c.serial_number();
            if (!issuer_ok || !same_bytes(stripped(is[1].content()), stripped(span<const byte>(serial.data(), serial.size())))) {
                return unexpected(fail(errc::verification, who, "the signing certificate attribute's issuer and serial number are not the signer's"));
            }
        }
        return {};
    }

    expected<Signer, error> make_signer_info(const SignerInput& in) {
        vector<asn1> attrs;
        attrs.push_back(asn1::sequence({asn1::object_identifier(attr_content_type), asn1::set_of({asn1::object_identifier(in.content_type)})}));
        attrs.push_back(asn1::sequence({asn1::object_identifier(attr_message_digest), asn1::set_of({asn1::octet_string(in.content_digest)})}));
        for (const auto& a : in.more) {
            attrs.push_back(a);
        }
        const asn1 set = asn1::set_of(attrs);
        auto signed_ = x509::detail::SignerAccess::sign(*in.use, set.bytes());
        if (!signed_) {
            return unexpected(signed_.error());   // a token's failure, a closed pkcs12 file's key: the signing function's error
        }
        auto& sig = *signed_;
        auto alg_der = x509::detail::SignerAccess::algorithm(in.use->key());
        auto sig_alg = asn1::parse(crypto::detail::owned_bytes(span<const byte>(reinterpret_cast<const byte*>(alg_der.data()), alg_der.size())));
        const asn1 unsigned_set = in.unsigned_attributes.empty() ? asn1() : asn1::implicit_tag(1, asn1::set_of(in.unsigned_attributes));
        Signer out;
        out.signer_info = asn1::sequence({asn1::integer(1), issuer_and_serial(*in.signer), algorithm(oid_of(in.hash)), asn1::implicit_tag(0, set), *sig_alg,
                                          asn1::octet_string(sig), unsigned_set});
        out.signature = std::move(sig);
        return out;
    }

    asn1 with_unsigned(const asn1& si, const vector<asn1>& unsigned_attributes) {
        vector<asn1> parts;
        for (const asn1 f : si) {
            if (!f.is_context(1)) {
                parts.push_back(f);
            }
        }
        if (!unsigned_attributes.empty()) {
            parts.push_back(asn1::implicit_tag(1, asn1::set_of(unsigned_attributes)));
        }
        return asn1::sequence(parts);
    }

    vector<byte> make_signed_data(const oid& content_type, const slice<const byte>* content, const vector<hash_id>& digests, const vector<asn1>& certificates,
                                  const vector<asn1>& crls, const vector<asn1>& signer_infos) {
        bool other = false;
        for (const auto& r : crls) {
            other = other || r.is_context(1);
        }
        const int version = other ? 5 : content_type != data ? 3 : 1;
        vector<asn1> algs;
        for (auto h : digests) {
            bool seen = false;
            for (const auto& a : algs) {
                seen = seen || a == algorithm(oid_of(h));
            }
            if (!seen) {
                algs.push_back(algorithm(oid_of(h)));
            }
        }
        const asn1 type = asn1::object_identifier(signed_data);
        const asn1 ver = asn1::integer(version);
        const asn1 digest_set = asn1::set_of(algs);
        const asn1 ctype = asn1::object_identifier(content_type);
        const asn1 cert_set = certificates.empty() ? asn1() : asn1::implicit_tag(0, asn1::set_of(certificates));
        const asn1 crl_set = crls.empty() ? asn1() : asn1::implicit_tag(1, asn1::set_of(crls));
        const asn1 signers = asn1::set_of(signer_infos);
        crypto::detail::DerPlan d;
        d.open(0x30);
        d.element(type.bytes());
        d.open(0xa0);
        d.open(0x30);
        d.element(ver.bytes());
        d.element(digest_set.bytes());
        d.open(0x30);
        d.element(ctype.bytes());
        if (content) {
            d.open(0xa0);
            d.primitive(0x04, *content);
            d.close();
        }
        d.close();
        if (!certificates.empty()) {
            d.element(cert_set.bytes());
        }
        if (!crls.empty()) {
            d.element(crl_set.bytes());
        }
        d.element(signers.bytes());
        d.close();
        d.close();
        d.close();
        return d.write();
    }

    expected<Parsed, error> parse_signed_data(const slice<const byte>& der, std::string_view who) {
        auto ci = asn1::parse(der, asn1::ber);
        if (!ci || !ci->is(asn1::type::sequence) || ci->size() != 2 || (*ci)[0].as_oid() != optional<oid>(signed_data) || !(*ci)[1].is_context(0) ||
            (*ci)[1].size() != 1) {
            return unexpected(fail(errc::malformed, who, "not a ContentInfo of SignedData"));
        }
        Parsed p;
        p.sd = (*ci)[1][0];
        const asn1& sd = p.sd;
        if (!sd.is(asn1::type::sequence) || sd.size() < 4 || !sd[0].is(asn1::type::integer) || !sd[1].is(asn1::type::set) || !sd[2].is(asn1::type::sequence) ||
            sd[2].size() < 1 || sd[2].size() > 2) {
            return unexpected(fail(errc::malformed, who, "a SignedData that does not read"));
        }
        p.digest_algorithms = sd[1];
        const asn1 encap = sd[2];
        auto ctype = encap[0].as_oid();
        if (!ctype) {
            return unexpected(fail(errc::malformed, who, "the encapsulated content type does not read"));
        }
        p.content_type = *ctype;
        if (encap.size() == 2) {
            if (!encap[1].is_context(0) || encap[1].size() != 1 || !encap[1][0].is(asn1::type::octet_string)) {
                return unexpected(fail(errc::malformed, who, "the encapsulated content does not read"));
            }
            p.attached = true;
            p.content = *encap[1][0].as_bytes();
        }
        size_t at = 3;
        if (at < sd.size() && sd[at].is_context(0)) {
            for (const asn1 c : sd[at]) {
                p.certificate_elements.push_back(c);
                if (c.is(asn1::type::sequence)) {
                    if (auto x = x509::certificate::parse(c.bytes())) {
                        p.certificates.push_back(std::move(*x));
                    }
                }
            }
            ++at;
        }
        if (at < sd.size() && sd[at].is_context(1)) {
            for (const asn1 r : sd[at]) {
                p.crls.push_back(r);
            }
            ++at;
        }
        if (at + 1 != sd.size() || !sd[at].is(asn1::type::set) || sd[at].empty()) {
            return unexpected(fail(errc::malformed, who, "a SignedData without signers"));
        }
        p.signer_infos = sd[at];
        return p;
    }

    vector<asn1> attribute_values(const asn1& attributes, const oid& type) {
        vector<asn1> out;
        for (const asn1 a : attributes) {
            if (a.is(asn1::type::sequence) && a.size() == 2 && a[0].as_oid() == optional<oid>(type) && a[1].is(asn1::type::set)) {
                out.push_back(a[1]);
            }
        }
        return out;
    }

    vector<byte> signed_bytes(const asn1& attributes) {
        auto b = attributes.bytes();
        vector<byte> out(b.data(), b.data() + b.size());
        if (!out.empty()) {
            out[0] = byte(0x31);
        }
        return out;
    }

    span<const byte> ContentDigests::of(hash_id h) {
        const size_t k = size_t(h) % _size.size();
        if (_size[k] == 0) {
            const auto d = digest_of_bytes(h, _content);
            copy_bytes(_digest[k].data(), d.data(), d.size());
            _size[k] = uint8_t(d.size());
        }
        return span<const byte>(_digest[k].data(), _size[k]);
    }

    namespace {
        // The index key of an issuer and a serial, and of a key identifier
        std::string issuer_serial_key(span<const byte> issuer, span<const byte> serial) {
            std::string k = "I" + std::to_string(issuer.size()) + ":";
            k.append(reinterpret_cast<const char*>(issuer.data()), issuer.size());
            const auto s = stripped(serial);
            k.append(reinterpret_cast<const char*>(s.data()), s.size());
            return k;
        }

        std::string key_id_key(span<const byte> id) {
            std::string k = "K";
            k.append(reinterpret_cast<const char*>(id.data()), id.size());
            return k;
        }
    }

    void SignerIndex::add(const x509::certificate& c) {
        _certs.push_back(c);
    }

    optional<x509::certificate> SignerIndex::find(const asn1& id) const {
        for (; _indexed < _certs.size(); ++_indexed) {
            const auto& c = _certs[_indexed];
            const vector<byte> serial = c.serial_number();
            _first.try_emplace(issuer_serial_key(c.raw_issuer(), span<const byte>(serial.data(), serial.size())), _indexed);
            const auto& ski = c.subject_key_id();
            if (!ski.empty()) {
                _first.try_emplace(key_id_key(span<const byte>(ski.data(), ski.size())), _indexed);
            }
        }
        std::string k;
        if (id.is(asn1::type::sequence) && id.size() == 2 && id[1].is(asn1::type::integer)) {
            k = issuer_serial_key(id[0].bytes(), id[1].content());
        } else if (id.is_context(0) && !id.constructed()) {
            k = key_id_key(id.content());
        } else {
            return nullopt;
        }
        auto f = _first.find(k);
        if (f == _first.end()) {
            return nullopt;
        }
        return _certs[f->second];
    }

    namespace {
        // A SignedData of one signer (a time-stamp token): its certificates,
        // then extra, scanned up to the first the sid names (an index of
        // them all, built for each token, would cost every certificate of
        // a signature for each of its tokens)
        expected<Checked, error> checked_by(const asn1& si, const Parsed& p, ContentDigests& digests, const optional<x509::certificate>& signer,
                                            std::string_view who);
    }

    expected<Checked, error> check_signer(const asn1& si, const Parsed& p, span<const byte> content, const x509::chain& extra, std::string_view who) {
        ContentDigests digests(content);
        optional<x509::certificate> signer;
        if (si.is(asn1::type::sequence) && si.size() >= 5) {
            for (const auto& c : p.certificates) {
                if (names(si[1], c)) {
                    signer = c;
                    break;
                }
            }
            if (!signer) {
                for (const auto& c : extra) {
                    if (names(si[1], c)) {
                        signer = c;
                        break;
                    }
                }
            }
        }
        return checked_by(si, p, digests, signer, who);
    }

    expected<Checked, error> check_signer(const asn1& si, const Parsed& p, span<const byte> content, const SignerIndex& extra, std::string_view who) {
        ContentDigests digests(content);
        optional<x509::certificate> signer;
        if (si.is(asn1::type::sequence) && si.size() >= 5) {
            for (const auto& c : p.certificates) {
                if (names(si[1], c)) {
                    signer = c;
                    break;
                }
            }
            if (!signer) {
                signer = extra.find(si[1]);
            }
        }
        return checked_by(si, p, digests, signer, who);
    }

    expected<Checked, error> check_signer(const asn1& si, const Parsed& p, ContentDigests& digests, const SignerIndex& signers, std::string_view who) {
        return checked_by(si, p, digests, si.is(asn1::type::sequence) && si.size() >= 5 ? signers.find(si[1]) : nullopt, who);
    }

    namespace {
    expected<Checked, error> checked_by(const asn1& si, const Parsed& p, ContentDigests& digests, const optional<x509::certificate>& signer, std::string_view who) {
        if (!si.is(asn1::type::sequence) || si.size() < 5) {
            return unexpected(fail(errc::malformed, who, "a SignerInfo that does not read"));
        }
        if (!signer) {
            return unexpected(fail(errc::verification, who, "the signer's certificate is neither in the SignedData nor given"));
        }
        if (signer->has_key_usage() && !signer->allows(x509::key_usage::digital_signature) && !signer->allows(x509::key_usage::content_commitment)) {
            return unexpected(error(x509::reason::incompatible_usage,
                                    string(std::string(who) + "the key usage of the signer's certificate has neither digitalSignature nor nonRepudiation")));
        }
        auto dalg = si[2].is(asn1::type::sequence) && si[2].size() >= 1 ? si[2][0].as_oid() : nullopt;
        auto h = dalg ? digest_of(*dalg) : nullopt;
        if (!h) {
            return unexpected(fail(errc::unsupported, who, "a digest algorithm the module does not have"));
        }
        if (*h == hash_id::sha1) {
            return unexpected(fail(errc::verification, who, "a signature over SHA-1, refused as insecure"));
        }
        if (!si[3].is_context(0)) {
            return unexpected(fail(errc::verification, who, "a SignerInfo without signed attributes"));
        }
        Checked out{*signer};
        out.hash = *h;
        out.signed_attributes = si[3];
        if (si.size() < 6) {
            return unexpected(fail(errc::malformed, who, "a SignerInfo that does not read"));
        }
        const asn1 sig_alg = si[4];
        auto sig = si[5].as_bytes();
        if (!sig || !si[5].is(asn1::type::octet_string)) {
            return unexpected(fail(errc::malformed, who, "a SignerInfo's signature does not read"));
        }
        out.signature = *sig;
        if (si.size() == 7) {
            if (!si[6].is_context(1)) {
                return unexpected(fail(errc::malformed, who, "a SignerInfo that does not read"));
            }
            out.unsigned_attributes = si[6];
        } else if (si.size() > 7) {
            return unexpected(fail(errc::malformed, who, "a SignerInfo that does not read"));
        }
        bool has_type = false, has_digest = false, seen_type = false, seen_digest = false, seen_time = false;
        for (const asn1 a : out.signed_attributes) {
            if (!a.is(asn1::type::sequence) || a.size() != 2 || !a[1].is(asn1::type::set) || a[1].size() < 1) {
                return unexpected(fail(errc::malformed, who, "a signed attribute that does not read"));
            }
            auto t = a[0].as_oid();
            if (t == optional<oid>(attr_content_type)) {
                if (std::exchange(seen_type, true) || a[1].size() != 1) {
                    return unexpected(fail(errc::malformed, who, "a content type attribute given twice"));
                }
                has_type = a[1][0].as_oid() == optional<oid>(p.content_type);
            } else if (t == optional<oid>(attr_message_digest)) {
                if (std::exchange(seen_digest, true) || a[1].size() != 1) {
                    return unexpected(fail(errc::malformed, who, "a message digest attribute given twice"));
                }
                auto md = a[1][0].as_bytes();
                auto mine = digests.of(*h);
                has_digest = md && constant_time::equal(*md, mine);
            } else if (t == optional<oid>(attr_signing_time)) {
                if (std::exchange(seen_time, true) || a[1].size() != 1) {
                    return unexpected(fail(errc::malformed, who, "a signing time attribute given twice"));
                }
                out.signing_time = a[1][0].as_time();
            }
        }
        if (!has_type || !has_digest) {
            return unexpected(fail(errc::verification, who, "the content type or the message digest does not match the content"));
        }
        auto der_attrs = signed_bytes(out.signed_attributes);
        if (auto r = check_signature(*signer, sig_alg, *h, der_attrs, *sig); !r) {
            std::string m(r.error().message().as_string_view());
            const std::string pre = "sgcl::crypto::cms: ";
            if (m.rfind(pre, 0) == 0) {
                m = m.substr(pre.size());
            }
            return unexpected(fail(r.error().code(), who, m));
        }
        return out;
    }
    }
}
