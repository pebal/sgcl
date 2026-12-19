//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/cms.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/cbc.h>
#include <sgcl/crypto/cms.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/hash_id.h>
#include <sgcl/crypto/kw.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/p384.h>
#include <sgcl/crypto/p521.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/rsa.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/crypto/x509_signing_key.h>
#include <sgcl/time/datetime.h>
#include <src/crypto/x509_state.h>
#include <src/crypto/detail/cms.h>
#include <src/crypto/detail/secret_digest.h>
#include <src/crypto/detail/der_plan.h>
#include <src/crypto/detail/gcm_detached.h>
#include <src/crypto/detail/owned_bytes.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <stdexcept>
#include <string>
#include <utility>

namespace sgcl::inline v1::crypto::detail::cms {
    optional<hash_id> digest_of(const oid& o) noexcept {
        if (o == d_sha256) {
            return hash_id::sha256;
        }
        if (o == d_sha384) {
            return hash_id::sha384;
        }
        if (o == d_sha512) {
            return hash_id::sha512;
        }
        if (o == d_sha224) {
            return hash_id::sha224;
        }
        if (o == d_sha1) {
            return hash_id::sha1;
        }
        return nullopt;
    }

    oid oid_of(hash_id h) noexcept {
        switch (h) {
            case hash_id::sha384: return d_sha384;
            case hash_id::sha512: return d_sha512;
            case hash_id::sha224: return d_sha224;
            case hash_id::sha1: return d_sha1;
            default: return d_sha256;
        }
    }

    vector<byte> digest_of_bytes(hash_id h, span<const byte> data) {
        return visit_hash(h, [&](auto t) {
            auto d = decltype(t)::type::of(data);
            return vector<byte>(d.data(), d.data() + d.size());
        });
    }

    hash_id hash_of(x509::key_kind k) noexcept {
        switch (k) {
            case x509::key_kind::p384: return hash_id::sha384;
            case x509::key_kind::p521:
            case x509::key_kind::ed25519: return hash_id::sha512;
            default: return hash_id::sha256;
        }
    }

    span<const byte> stripped(span<const byte> b) noexcept {
        size_t i = 0;
        while (i + 1 < b.size() && b[i] == byte(0)) {
            ++i;
        }
        return b.subspan(i);
    }

    asn1 issuer_and_serial(const x509::certificate& c) {
        // the bytes x509 read, viewed as they are: in BER, which takes all
        // that x509's own lenient reader took (a parse in DER would refuse a
        // name x509 accepted, a long form of a length among them)
        auto issuer = asn1::parse(c.raw_issuer(), asn1::ber);
        const auto& serial = c.serial_number();
        vector<byte> content;
        if (serial.empty() || (uint8_t(serial[0]) & 0x80)) {
            content.push_back(byte(0));
        }
        for (auto b : serial) {
            content.push_back(b);
        }
        return asn1::sequence({*issuer, asn1::raw(asn1::tag_class::universal, 2, false, content)});
    }

    bool names(const asn1& id, const x509::certificate& c) noexcept {
        if (id.is(asn1::type::sequence) && id.size() == 2 && id[1].is(asn1::type::integer)) {
            const auto ser = stripped(id[1].content());
            vector<byte> mine = c.serial_number();
            return same(id[0].bytes(), c.raw_issuer()) && same(ser, stripped(span<const byte>(mine.data(), mine.size())));
        }
        if (id.is_context(0) && !id.constructed()) {
            const auto& ski = c.subject_key_id();
            return !ski.empty() && same(id.content(), span<const byte>(ski.data(), ski.size()));
        }
        return false;
    }

    expected<void, error> check_signature(const x509::certificate& c, const asn1& sig_alg, hash_id h, span<const byte> signed_bytes,
                                                 span<const byte> sig) {
        auto a = sig_alg.is(asn1::type::sequence) && sig_alg.size() >= 1 ? sig_alg[0].as_oid() : nullopt;
        if (!a) {
            return unexpected(bad("a signature algorithm that does not read"));
        }
        const auto& key = c.public_key();
        bool ok = false;
        bool matched = true;
        auto d = [&](hash_id id) {
            return digest_of_bytes(id, signed_bytes);
        };
        if (*a == rsa_encryption || *a == sha256_rsa || *a == sha384_rsa || *a == sha512_rsa) {
            const hash_id id = *a == sha384_rsa ? hash_id::sha384 : *a == sha512_rsa ? hash_id::sha512 : *a == sha256_rsa ? hash_id::sha256 : h;
            if ((matched = key.kind() == x509::key_kind::rsa)) {
                auto dg = d(id);
                ok = key.rsa().verify_digest(id, dg, sig);
            }
        } else if (*a == rsassa_pss) {
            // RSASSA-PSS-params: the hash, MGF1 of the same hash, the salt
            const asn1 p = sig_alg.size() == 2 ? sig_alg[1] : asn1();
            hash_id id = hash_id::sha1;
            int64_t salt = 20;
            if (p.is(asn1::type::sequence)) {
                for (const asn1 f : p) {
                    if (f.is_context(0) && f.size() == 1) {
                        auto o = f[0].is(asn1::type::sequence) ? f[0][0].as_oid() : nullopt;
                        auto hh = o ? digest_of(*o) : nullopt;
                        if (!hh) {
                            return unexpected(unsupported("a PSS hash the module does not have"));
                        }
                        id = *hh;
                    } else if (f.is_context(2) && f.size() == 1) {
                        salt = f[0].as_int().value_or(-1);
                    }
                }
            }
            if (id == hash_id::sha1 || salt < 0) {
                return unexpected(error(errc::verification, string("sgcl::crypto::cms: a PSS signature of SHA-1 or of a salt that does not read")));
            }
            if ((matched = key.kind() == x509::key_kind::rsa)) {
                auto dg = d(id);
                ok = key.rsa().verify_digest_pss(id, dg, sig, size_t(salt));
            }
        } else if (*a == ecdsa_sha256 || *a == ecdsa_sha384 || *a == ecdsa_sha512) {
            const hash_id id = *a == ecdsa_sha256 ? hash_id::sha256 : *a == ecdsa_sha384 ? hash_id::sha384 : hash_id::sha512;
            auto dg = d(id);
            if (key.kind() == x509::key_kind::p256) {
                ok = key.p256().verify_digest(dg, sig);
            } else if (key.kind() == x509::key_kind::p384) {
                ok = key.p384().verify_digest(dg, sig);
            } else if (key.kind() == x509::key_kind::p521) {
                ok = key.p521().verify_digest(dg, sig);
            } else {
                matched = false;
            }
        } else if (*a == ed25519_oid) {
            if ((matched = key.kind() == x509::key_kind::ed25519)) {
                ok = key.ed25519().verify(signed_bytes, sig);
            }
        } else {
            return unexpected(unsupported("a signature algorithm the module does not verify: " + std::string(a->to_string().as_string_view())));
        }
        if (!matched) {
            return unexpected(error(errc::verification, string("sgcl::crypto::cms: the signature is of another algorithm than the signer's key")));
        }
        if (!ok) {
            return unexpected(error(errc::verification, string("sgcl::crypto::cms: the signature does not verify")));
        }
        return {};
    }

    secret_bytes x963(hash_id h, span<const byte> z, span<const byte> info, size_t n) {
        return visit_hash(h, [&](auto t) {
            using H = typename decltype(t)::type;
            secret_bytes out(n);
            auto* o = reinterpret_cast<uint8_t*>(out.as_span().data());
            size_t done = 0;
            for (uint32_t counter = 1; done < n; ++counter) {
                H hh;
                hh.update(z);
                const uint8_t c[4] = {uint8_t(counter >> 24), uint8_t(counter >> 16), uint8_t(counter >> 8), uint8_t(counter)};
                hh.update(span<const byte>(reinterpret_cast<const byte*>(c), 4));
                hh.update(info);
                // z in the hasher's buffer: finished in place and zeroed
                // (DESIGN 1484)
                unsigned char d[H::digest_size];
                crypto::detail::finish_secret(hh, d);
                const size_t take = n - done < sizeof d ? n - done : sizeof d;
                sgcl::detail::copy_bytes(o + done, d, take);
                secure_zero(d, sizeof d);
                done += take;
            }
            return out;
        });
    }

    vector<byte> shared_info(const oid& wrap, size_t kek_bytes, span<const byte> ukm) {
        const uint32_t bits = uint32_t(kek_bytes * 8);
        const uint8_t len[4] = {uint8_t(bits >> 24), uint8_t(bits >> 16), uint8_t(bits >> 8), uint8_t(bits)};
        const asn1 s = asn1::sequence({algorithm(wrap), ukm.empty() ? asn1() : asn1::explicit_tag(0, asn1::octet_string(crypto::detail::owned_bytes(ukm))),
                                       asn1::explicit_tag(2, asn1::octet_string(crypto::detail::owned_bytes(span<const byte>(reinterpret_cast<const byte*>(len), 4))))});
        auto b = s.bytes();
        return vector<byte>(b.data(), b.data() + b.size());
    }

    optional<hash_id> kdf_hash(const oid& o) noexcept {
        if (o == kdf_sha256) {
            return hash_id::sha256;
        }
        if (o == kdf_sha384) {
            return hash_id::sha384;
        }
        if (o == kdf_sha512) {
            return hash_id::sha512;
        }
        if (o == kdf_sha224) {
            return hash_id::sha224;
        }
        if (o == kdf_sha1) {
            return hash_id::sha1;
        }
        return nullopt;
    }

    asn1 ktri(const x509::certificate& c, span<const byte> cek) {
        auto enc = c.public_key().rsa().encrypt_oaep(hash_id::sha256, cek);
        const asn1 sha256_alg = asn1::sequence({asn1::object_identifier(d_sha256)});
        const asn1 params = asn1::sequence({asn1::explicit_tag(0, sha256_alg), asn1::explicit_tag(1, asn1::sequence({asn1::object_identifier(mgf1), sha256_alg}))});
        return asn1::sequence({asn1::integer(0), issuer_and_serial(c), asn1::sequence({asn1::object_identifier(rsaes_oaep), params}), asn1::octet_string(enc)});
    }

    expected<secret_bytes, error> unwrap(const asn1& infos, const x509::certificate& me, const x509::signing_key& key, size_t cek_size) {
        // a token's key is a pkcs11::private_key, not the module's key of its
        // kind: read as one below it was another type's bytes (module
        // review, the token key's type confusion); decryption on the token
        // is not offered
        if (x509::detail::SignerAccess::token(key)) {
            return unexpected(unsupported("decryption with a key on a PKCS #11 token"));
        }
        // a pkcs12 file's key held open against its close() while it is
        // read below (DESIGN 1035)
        const x509::detail::SignerUse use(key);
        if (!use) {
            return unexpected(error(errc::closed, string("sgcl::crypto::cms: the key of a closed pkcs12 file")));
        }
        const void* k = x509::detail::SignerAccess::key(use);
        bool named = false;
        for (const asn1 ri : infos) {
            if (ri.is(asn1::type::sequence)) {
                // KeyTransRecipientInfo
                if (ri.size() != 4 || !names(ri[1], me)) {
                    continue;
                }
                named = true;
                if (key.kind() != x509::key_kind::rsa) {
                    return unexpected(error(errc::invalid_key, string("sgcl::crypto::cms: a key transport to a key that is not RSA")));
                }
                const asn1 alg = ri[2];
                auto a = alg.is(asn1::type::sequence) && alg.size() >= 1 ? alg[0].as_oid() : nullopt;
                if (a == optional<oid>(rsa_encryption)) {
                    return unexpected(unsupported("RSA PKCS #1 v1.5 key transport (its padding oracle): only RSAES-OAEP"));
                }
                if (a != optional<oid>(rsaes_oaep)) {
                    return unexpected(unsupported("a key transport the module does not have"));
                }
                hash_id h = hash_id::sha1, m = hash_id::sha1;
                if (alg.size() == 2 && alg[1].is(asn1::type::sequence)) {
                    for (const asn1 f : alg[1]) {
                        auto o = f.size() == 1 && f[0].is(asn1::type::sequence) && f[0].size() >= 1 ? f[0][0].as_oid() : nullopt;
                        if (f.is_context(0) && o) {
                            auto hh = digest_of(*o);
                            if (!hh) {
                                return unexpected(unsupported("an OAEP hash the module does not have"));
                            }
                            h = *hh;
                        } else if (f.is_context(1) && o == optional<oid>(mgf1) && f[0].size() == 2) {
                            auto mo = f[0][1].is(asn1::type::sequence) ? f[0][1][0].as_oid() : nullopt;
                            auto mh = mo ? digest_of(*mo) : nullopt;
                            if (!mh) {
                                return unexpected(unsupported("an MGF1 hash the module does not have"));
                            }
                            m = *mh;
                        } else if (f.is_context(2)) {
                            return unexpected(unsupported("an OAEP label (pSource)"));
                        }
                    }
                }
                auto enc = ri[3].as_bytes();
                if (!enc) {
                    return unexpected(bad("a KeyTransRecipientInfo that does not read"));
                }
                const auto* rk = static_cast<const rsa::private_key*>(k);
                secret_bytes buf(rk->public_key().max_oaep_message_size(h));
                auto n = rk->decrypt_oaep_to(buf.as_span(), h, m, *enc, slice<const byte>());
                secret_bytes cek(cek_size);
                sgcl::detail::copy_bytes(cek.as_span().data(), buf.as_span().data(), buf.size() < cek_size ? buf.size() : cek_size);
                // a failure, or a key of another size: a random key, the same path
                secret_bytes rnd = random::secret(cek_size);
                const uint8_t good = uint8_t(0u - uint8_t(n.has_value() && *n == cek_size));
                auto* c = reinterpret_cast<uint8_t*>(cek.as_span().data());
                const auto* r = reinterpret_cast<const uint8_t*>(rnd.as_span().data());
                for (size_t i = 0; i < cek_size; ++i) {
                    c[i] = uint8_t((c[i] & good) | (r[i] & ~good));
                }
                return cek;
            }
            if (ri.is_context(1) && ri.constructed()) {
                // KeyAgreeRecipientInfo
                if (ri.size() < 4) {
                    return unexpected(bad("a KeyAgreeRecipientInfo that does not read"));
                }
                const asn1 rek = ri[ri.size() - 1];
                const asn1 kea = ri[ri.size() - 2];
                slice<const byte> wrapped;
                for (const asn1 e : rek) {
                    if (e.is(asn1::type::sequence) && e.size() == 2 && names(e[0], me)) {
                        auto w = e[1].as_bytes();
                        if (!w) {
                            return unexpected(bad("a RecipientEncryptedKey that does not read"));
                        }
                        wrapped = *w;
                        named = true;
                    }
                }
                if (!named) {
                    continue;
                }
                const asn1 orig = ri[1];
                if (!orig.is_context(0) || orig.size() != 1 || !orig[0].is_context(1) || orig[0].size() != 2) {
                    return unexpected(unsupported("an originator that is not an ephemeral key"));
                }
                auto bits = orig[0][1].as_bits();
                if (!bits || bits->length % 8) {
                    return unexpected(bad("the originator's key does not read"));
                }
                slice<const byte> ukm;
                if (ri.size() == 5 && ri[2].is_context(1) && ri[2].size() == 1) {
                    auto u = ri[2][0].as_bytes();
                    if (!u) {
                        return unexpected(bad("a UKM that does not read"));
                    }
                    ukm = *u;
                }
                auto kdf = kea.is(asn1::type::sequence) && kea.size() == 2 ? kea[0].as_oid() : nullopt;
                auto kh = kdf ? kdf_hash(*kdf) : nullopt;
                auto wrap = kea.size() == 2 && kea[1].is(asn1::type::sequence) ? kea[1][0].as_oid() : nullopt;
                const size_t ws = wrap ? wrap_size(*wrap) : 0;
                if (!kh || ws == 0) {
                    return unexpected(unsupported("a key agreement the module does not have (the X9.63 KDF and AES key wrap)"));
                }
                expected<secret_bytes, error> z = unexpected(error(errc::invalid_key, string("sgcl::crypto::cms: a key agreement to a key that is not P-256, P-384 or P-521")));
                switch (key.kind()) {
                    case x509::key_kind::p256: z = ecdh_z<p256::private_key, p256::public_key>(*static_cast<const p256::private_key*>(k), bits->bytes); break;
                    case x509::key_kind::p384: z = ecdh_z<p384::private_key, p384::public_key>(*static_cast<const p384::private_key*>(k), bits->bytes); break;
                    case x509::key_kind::p521: z = ecdh_z<p521::private_key, p521::public_key>(*static_cast<const p521::private_key*>(k), bits->bytes); break;
                    default: break;
                }
                if (!z) {
                    return unexpected(z.error());
                }
                auto info = shared_info(*wrap, ws, ukm);
                auto kek = x963(*kh, z->as_span(), span<const byte>(info.data(), info.size()), ws);
                auto cek = aes_kw(kek.as_span()).unwrap(wrapped);
                if (!cek || cek->size() != cek_size) {
                    return unexpected(error(errc::authentication, string("sgcl::crypto::cms: the content key does not unwrap")));
                }
                return std::move(*cek);
            }
        }
        (void)named;
        return unexpected(error(errc::invalid_key, string("sgcl::crypto::cms: no recipient of the certificate given")));
    }
}

namespace sgcl::inline v1::crypto::cms {
    expected<vector<byte>, error> sign(span<const byte> content, const x509::certificate& signer, const x509::signing_key& key, const sign_options& o) {
        using namespace crypto::detail::cms;
        // a pkcs12 file's key held open against its close() for the whole
        // signature, before anything reads it (DESIGN 1035 round 3)
        const x509::detail::SignerUse use(key);
        if (!use) {
            return unexpected(x509::detail::SignerUse::closed());
        }
        auto spki = key.public_key_der();
        if (!same(span<const byte>(spki.data(), spki.size()), signer.raw_subject_public_key_info())) {
            throw std::invalid_argument("sgcl::crypto::cms::sign: the certificate is not the key's");
        }
        if (key.kind() == x509::key_kind::ed448) {
            // RFC 8419 §3: Ed448's digests are SHAKE256 of 512 bits, which the module does not write
            throw std::invalid_argument("sgcl::crypto::cms::sign: an Ed448 key does not sign CMS");
        }
        const hash_id h = hash_of(key.kind());
        auto md = digest_of_bytes(h, content);
        const time::datetime when = o.signing_time ? *o.signing_time : time::now();
        const int year = when.year();
        const asn1 t = year >= 1950 && year < 2050 ? asn1::utc_time(when) : asn1::generalized_time(when);
        const asn1 attrs = asn1::set_of({asn1::sequence({asn1::object_identifier(attr_content_type), asn1::set_of({asn1::object_identifier(data)})}),
                                      asn1::sequence({asn1::object_identifier(attr_signing_time), asn1::set_of({t})}),
                                      asn1::sequence({asn1::object_identifier(attr_message_digest), asn1::set_of({asn1::octet_string(md)})})});
        auto signed_ = x509::detail::SignerAccess::sign(use, attrs.bytes());
        if (!signed_) {
            return unexpected(signed_.error());   // the token's error, or closed (DESIGN 1035)
        }
        auto& sig = *signed_;
        auto alg_der = x509::detail::SignerAccess::algorithm(key);
        auto sig_alg = asn1::parse(crypto::detail::owned_bytes(span<const byte>(reinterpret_cast<const byte*>(alg_der.data()), alg_der.size())));
        const asn1 digest_alg = algorithm(oid_of(h));
        const asn1 signer_info = asn1::sequence({asn1::integer(1), issuer_and_serial(signer), digest_alg, asn1::implicit_tag(0, attrs), *sig_alg, asn1::octet_string(sig)});
        vector<asn1> certs;
        if (o.include_certificates) {
            certs.push_back(*asn1::parse(signer.raw(), asn1::ber));   // as issuer_and_serial: as x509 read them
            for (const auto& c : o.certificates) {
                certs.push_back(*asn1::parse(c.raw(), asn1::ber));
            }
        }
        // ContentInfo { signedData, [0] SignedData { 1, the digest
        // algorithms, EncapsulatedContentInfo { data, [0] OCTET STRING the
        // content (attached) }, [0] the certificates, the SignerInfos } }:
        // the content written once, where it lies in the output
        const asn1 type = asn1::object_identifier(signed_data);
        const asn1 version = asn1::integer(1);
        const asn1 digest_algs = asn1::set_of({digest_alg});
        const asn1 content_type = asn1::object_identifier(data);
        const asn1 cert_set = certs.empty() ? asn1() : asn1::implicit_tag(0, asn1::set_of(certs));
        const asn1 signers = asn1::set_of({signer_info});
        crypto::detail::DerPlan d;
        d.open(0x30);
        d.element(type.bytes());
        d.open(0xa0);
        d.open(0x30);
        d.element(version.bytes());
        d.element(digest_algs.bytes());
        d.open(0x30);
        d.element(content_type.bytes());
        if (!o.detached) {
            d.open(0xa0);
            d.primitive(0x04, content);
            d.close();
        }
        d.close();
        d.element(cert_set.bytes());
        d.element(signers.bytes());
        d.close();
        d.close();
        d.close();
        return d.write();
    }

    expected<vector<byte>, error> sign(span<const byte> content, const x509::certificate& signer, const x509::signing_key& key) {
        return sign(content, signer, key, sign_options());
    }

    namespace detail {
        expected<verified, error> verify(const slice<const byte>& der, const span<const byte>* detached, const verify_options& o) {
            using namespace crypto::detail::cms;
            auto ci = asn1::parse(der, asn1::ber);
            if (!ci || !ci->is(asn1::type::sequence) || ci->size() != 2 || (*ci)[0].as_oid() != optional<oid>(signed_data) || !(*ci)[1].is_context(0) ||
                (*ci)[1].size() != 1) {
                return unexpected(bad("not a ContentInfo of SignedData"));
            }
            const asn1 sd = (*ci)[1][0];
            if (!sd.is(asn1::type::sequence) || sd.size() < 4 || !sd[1].is(asn1::type::set) || !sd[2].is(asn1::type::sequence) || sd[2].size() < 1) {
                return unexpected(bad("a SignedData that does not read"));
            }
            const asn1 encap = sd[2];
            verified out;
            span<const byte> content;
            if (encap.size() == 2) {
                if (!encap[1].is_context(0) || encap[1].size() != 1) {
                    return unexpected(bad("the encapsulated content does not read"));
                }
                auto c = encap[1][0].as_bytes();
                if (!c) {
                    return unexpected(bad("the encapsulated content is not an OCTET STRING"));
                }
                if (detached) {
                    return unexpected(bad("a detached content given for a SignedData that carries its own"));
                }
                content = *c;
            } else if (detached) {
                content = *detached;
            } else {
                return unexpected(bad("a detached signature without its content"));
            }
            auto ctype = encap[0].as_oid();
            if (!ctype) {
                return unexpected(bad("the encapsulated content type does not read"));
            }
            // the certificates carried, and the caller's
            x509::chain certs;
            size_t at = 3;
            if (at < sd.size() && sd[at].is_context(0)) {
                for (const asn1 c : sd[at]) {
                    if (c.is(asn1::type::sequence)) {
                        if (auto x = x509::certificate::parse(c.bytes())) {
                            certs.push_back(std::move(*x));
                        }
                    }
                }
                ++at;
            }
            if (at < sd.size() && sd[at].is_context(1)) {
                ++at;   // CRLs: not read
            }
            if (at + 1 != sd.size() || !sd[at].is(asn1::type::set) || sd[at].empty()) {
                return unexpected(bad("a SignedData without signers"));
            }
            for (const auto& c : o.certificates) {
                certs.push_back(c);
            }
            // each signer hashes the content and builds a chain: their
            // number bounded before any work
            if (sd[at].size() > o.max_signers) {
                return unexpected(unsupported("more SignerInfos than verify_options::max_signers"));
            }
            // the intermediates of every signer's chain: the SignedData's
            // certificates and the options', one pool for all of them
            auto pool = x509::certificate_pool();
            for (const auto& c : certs) {
                pool.add(c);
            }
            for (const auto& c : x509::detail::PoolAccess::data(o.chain.intermediates).certs) {
                pool.add(c);
            }
            bool first = true;
            for (const asn1 si : sd[at]) {
                if (!si.is(asn1::type::sequence) || si.size() < 5) {
                    return unexpected(bad("a SignerInfo that does not read"));
                }
                const x509::certificate* signer = nullptr;
                for (const auto& c : certs) {
                    if (names(si[1], c)) {
                        signer = &c;
                        break;
                    }
                }
                if (!signer) {
                    return unexpected(error(errc::verification, string("sgcl::crypto::cms: the signer's certificate is neither in the SignedData nor given")));
                }
                // the signer's key for signatures: a keyUsage, where the
                // certificate has one, with digitalSignature or
                // nonRepudiation (RFC 8550 §4.4.2); refused before any work
                if (signer->has_key_usage() && !signer->allows(x509::key_usage::digital_signature) && !signer->allows(x509::key_usage::content_commitment)) {
                    return unexpected(error(x509::reason::incompatible_usage,
                                            string("sgcl::crypto::cms: the key usage of the signer's certificate has neither digitalSignature nor nonRepudiation")));
                }
                auto dalg = si[2].is(asn1::type::sequence) && si[2].size() >= 1 ? si[2][0].as_oid() : nullopt;
                auto h = dalg ? digest_of(*dalg) : nullopt;
                if (!h) {
                    return unexpected(unsupported("a digest algorithm the module does not have"));
                }
                if (*h == hash_id::sha1) {
                    return unexpected(error(errc::verification, string("sgcl::crypto::cms: a signature over SHA-1, refused as insecure")));
                }
                size_t i = 3;
                optional<asn1> attrs;
                if (si[i].is_context(0)) {
                    attrs = si[i];
                    ++i;
                }
                if (i + 2 > si.size()) {
                    return unexpected(bad("a SignerInfo that does not read"));
                }
                const asn1 sig_alg = si[i];
                auto sig = si[i + 1].as_bytes();
                if (!sig) {
                    return unexpected(bad("a SignerInfo's signature does not read"));
                }
                optional<time::datetime> when;
                if (attrs) {
                    // the content type and the message digest must be there
                    // and agree; each of them and the signing time once
                    // (RFC 5652 §11.1-11.3), never one kept of several
                    // (refused at the second: the content hashed once for
                    // the one message digest, never once for each of
                    // thousands given)
                    bool has_type = false, has_digest = false;
                    bool seen_type = false, seen_digest = false, seen_time = false;
                    auto twice = [&]() {
                        return unexpected(bad("a content type, message digest or signing time attribute given twice"));
                    };
                    for (const asn1 a : *attrs) {
                        if (!a.is(asn1::type::sequence) || a.size() != 2 || !a[1].is(asn1::type::set) || a[1].size() != 1) {
                            return unexpected(bad("a signed attribute that does not read"));
                        }
                        auto t = a[0].as_oid();
                        if (t == optional<oid>(attr_content_type)) {
                            if (std::exchange(seen_type, true)) {
                                return twice();
                            }
                            has_type = a[1][0].as_oid() == ctype;
                        } else if (t == optional<oid>(attr_message_digest)) {
                            if (std::exchange(seen_digest, true)) {
                                return twice();
                            }
                            auto md = a[1][0].as_bytes();
                            auto mine = digest_of_bytes(*h, content);
                            has_digest = md && constant_time::equal(*md, mine);
                        } else if (t == optional<oid>(attr_signing_time)) {
                            if (std::exchange(seen_time, true)) {
                                return twice();
                            }
                            when = a[1][0].as_time();
                        }
                    }
                    if (!has_type || !has_digest) {
                        return unexpected(error(errc::verification, string("sgcl::crypto::cms: the content type or the message digest does not match the content")));
                    }
                    // signed as a SET OF: the [0] IMPLICIT tag turned back into 0x31
                    vector<byte> der_attrs(attrs->bytes().data(), attrs->bytes().data() + attrs->bytes().size());
                    der_attrs[0] = byte(0x31);
                    if (auto r = check_signature(*signer, sig_alg, *h, der_attrs, *sig); !r) {
                        return unexpected(r.error());
                    }
                } else {
                    if (ctype != optional<oid>(data)) {
                        return unexpected(bad("a content of another type than data without signed attributes"));
                    }
                    if (auto r = check_signature(*signer, sig_alg, *h, content, *sig); !r) {
                        return unexpected(r.error());
                    }
                }
                // the signer's chain
                x509::verify_options vo = o.chain;
                if (vo.key_usages.empty()) {
                    vo.key_usages.push_back(x509::ext_key_usage::email_protection);
                }
                vo.intermediates = pool;   // the time: o.chain's, else now (as OpenSSL), never the signer's own claim
                auto chain = signer->verify(vo);
                if (!chain) {
                    return unexpected(chain.error());
                }
                if (first) {
                    out.signer = *chain;
                    out.signing_time = when;
                    first = false;
                }
            }
            out.content = vector<byte>(content.data(), content.data() + content.size());
            return out;
        }
    }

    expected<verified, error> detail::verify_caught(const slice<const byte>& der, const span<const byte>* detached, const verify_options& o) noexcept {
        try {
            return verify(der, detached, o);
        } catch (const std::bad_alloc&) {
            throw;
        } catch (...) {
            return unexpected(crypto::detail::cms::bad("bytes that do not read"));
        }
    }

    expected<verified, error> verify(span<const byte> der, const verify_options& o) noexcept {
        return detail::verify_caught(crypto::detail::owned_bytes(der), nullptr, o);
    }

    expected<verified, error> verify(span<const byte> der) noexcept {
        return verify(der, verify_options());
    }

    expected<verified, error> verify_detached(span<const byte> der, span<const byte> content, const verify_options& o) noexcept {
        return detail::verify_caught(crypto::detail::owned_bytes(der), &content, o);
    }

    vector<byte> encrypt(span<const byte> content, const x509::chain& recipients, const encrypt_options& o) {
        using namespace crypto::detail::cms;
        if (recipients.empty()) {
            throw std::invalid_argument("sgcl::crypto::cms::encrypt: no recipient");
        }
        auto cek = random::secret(32);
        vector<asn1> infos;
        for (const auto& c : recipients) {
            const auto& k = c.public_key();
            switch (k.kind()) {
                // rules-lint: ok no secret: infos takes RecipientInfos, the CEK wrapped by ktri/kari (RSA-OAEP, AES key wrap: ciphertext);
                // the CEK itself stays in cek (secret_bytes), read through as_span() by the wrapping and the content's cipher
                case x509::key_kind::rsa: infos.push_back(ktri(c, cek.as_span())); break;
                case x509::key_kind::p256: infos.push_back(kari<p256::private_key>(c, k.p256(), hash_id::sha256, kdf_sha256, cek.as_span())); break;
                case x509::key_kind::p384: infos.push_back(kari<p384::private_key>(c, k.p384(), hash_id::sha384, kdf_sha384, cek.as_span())); break;
                case x509::key_kind::p521: infos.push_back(kari<p521::private_key>(c, k.p521(), hash_id::sha512, kdf_sha512, cek.as_span())); break;
                default: throw std::invalid_argument("sgcl::crypto::cms::encrypt: a recipient whose key encrypts nothing (Ed25519, an unknown kind)");
            }
        }
        bool any_kari = false;
        for (const auto& c : recipients) {
            any_kari |= c.public_key().kind() != x509::key_kind::rsa;
        }
        // ContentInfo { authEnvelopedData, [0] AuthEnvelopedData { 0, the
        // RecipientInfos, EncryptedContentInfo { data, aes256-GCM { the
        // nonce, 16 }, [0] the ciphertext }, OCTET STRING the tag } }, or
        // ContentInfo { envelopedData, [0] EnvelopedData { 0 or 2, the
        // RecipientInfos, EncryptedContentInfo { data, aes256-CBC the IV,
        // [0] the ciphertext } } }: the content encrypted into its place
        // in the output, nothing of it copied before or after
        const bool gcm = o.cipher == content_cipher::aes256_gcm;
        const auto iv = random::bytes(gcm ? 12 : 16);
        const asn1 type = asn1::object_identifier(gcm ? auth_enveloped_data : enveloped_data);
        const asn1 version = asn1::integer(gcm || !any_kari ? 0 : 2);
        const asn1 recipient_infos = asn1::set_of(infos);
        const asn1 content_type = asn1::object_identifier(data);
        const asn1 alg = gcm ? asn1::sequence({asn1::object_identifier(aes256_gcm), asn1::sequence({asn1::octet_string(iv.as_slice()), asn1::integer(16)})})
                             : asn1::sequence({asn1::object_identifier(aes256_cbc), asn1::octet_string(iv.as_slice())});
        const size_t whole_blocks = content.size() / 16 * 16;   // CBC: the last block padded by PKCS #7
        crypto::detail::DerPlan d;
        d.open(0x30);
        d.element(type.bytes());
        d.open(0xa0);
        d.open(0x30);
        d.element(version.bytes());
        d.element(recipient_infos.bytes());
        // rules-lint: ok no secret: the plan holds the structure's tags and lengths, the content type, the recipient infos (wrapped
        // keys) and the IV; the CEK stays in cek (secret_bytes), used by gcm_seal_apart or aes_cbc writing ciphertext into out
        d.open(0x30);
        d.element(content_type.bytes());
        d.element(alg.bytes());
        const size_t ct = d.room(0x80, gcm ? content.size() : whole_blocks + 16);
        d.close();
        const size_t mac = gcm ? d.room(0x04, 16) : 0;
        d.close();
        d.close();
        d.close();
        vector<byte> out = d.write();
        unsigned char* const o_ct = reinterpret_cast<unsigned char*>(out.data()) + d.content_at(ct);
        if (gcm) {
            crypto::detail::gcm_seal_apart(cek.as_span(), iv.as_span(), content, slice<const byte>(), o_ct,
                                           reinterpret_cast<unsigned char*>(out.data()) + d.content_at(mac));
        } else {
            aes_cbc c(cek.as_span(), iv.as_span());
            c.encrypt_blocks(span<byte>(reinterpret_cast<byte*>(o_ct), whole_blocks), content.first(whole_blocks));
            byte last[16];
            const size_t rest = content.size() - whole_blocks;
            sgcl::detail::copy_bytes(last, content.data() + whole_blocks, rest);
            sgcl::detail::fill_bytes(last + rest, static_cast<unsigned char>(16 - rest), 16 - rest);
            c.encrypt_blocks(span<byte>(reinterpret_cast<byte*>(o_ct + whole_blocks), 16), span<const byte>(last, 16));
            crypto::detail::secure_zero(last, sizeof last);
        }
        return out;
    }

    namespace detail {
        expected<vector<byte>, error> decrypt(const slice<const byte>& der, const x509::certificate& me, const x509::signing_key& key) {
            using namespace crypto::detail::cms;
            auto ci = asn1::parse(der, asn1::ber);
            if (!ci || !ci->is(asn1::type::sequence) || ci->size() != 2 || !(*ci)[1].is_context(0) || (*ci)[1].size() != 1) {
                return unexpected(bad("not a ContentInfo"));
            }
            auto type = (*ci)[0].as_oid();
            const bool auth = type == optional<oid>(auth_enveloped_data);
            if (!auth && type != optional<oid>(enveloped_data)) {
                return unexpected(bad("not a ContentInfo of EnvelopedData or AuthEnvelopedData"));
            }
            const asn1 ed = (*ci)[1][0];
            if (!ed.is(asn1::type::sequence) || ed.size() < 3) {
                return unexpected(bad("an EnvelopedData that does not read"));
            }
            size_t at = 1;
            if (ed[at].is_context(0)) {
                ++at;   // OriginatorInfo: not read
            }
            if (at + 1 >= ed.size() || !ed[at].is(asn1::type::set)) {
                return unexpected(bad("an EnvelopedData without recipients"));
            }
            const asn1 infos = ed[at];
            const asn1 eci = ed[at + 1];
            if (!eci.is(asn1::type::sequence) || eci.size() != 3 || !eci[1].is(asn1::type::sequence) || eci[1].size() != 2) {
                return unexpected(bad("the encrypted content does not read"));
            }
            auto calg = eci[1][0].as_oid();
            auto ct = eci[2].is_context(0) ? eci[2].as_bytes() : nullopt;
            if (!calg || !ct) {
                return unexpected(bad("the encrypted content does not read"));
            }
            if (auth) {
                const size_t ks = *calg == aes128_gcm ? 16 : *calg == aes192_gcm ? 24 : *calg == aes256_gcm ? 32 : 0;
                if (ks == 0) {
                    return unexpected(unsupported("a content encryption the module does not have (AES-GCM)"));
                }
                const asn1 p = eci[1][1];
                auto nonce = p.is(asn1::type::sequence) && p.size() >= 1 ? p[0].as_bytes() : nullopt;
                const int64_t icv = p.size() == 2 ? p[1].as_int().value_or(0) : 12;
                if (!nonce || nonce->size() != 12 || icv != 16) {
                    return unexpected(unsupported("a GCM nonce of other than 12 bytes or a tag of other than 16"));
                }
                // authAttrs [1] (the AAD), then the MAC
                size_t m = at + 2;
                vector<byte> aad;
                if (m < ed.size() && ed[m].is_context(1)) {
                    auto b = ed[m].bytes();
                    aad.assign(b.data(), b.data() + b.size());
                    aad[0] = byte(0x31);
                    ++m;
                }
                auto tag = m < ed.size() ? ed[m].as_bytes() : nullopt;
                if (!tag || tag->size() != 16) {
                    return unexpected(bad("the AuthEnvelopedData's MAC does not read"));
                }
                auto cek = unwrap(infos, me, key, ks);
                if (!cek) {
                    return unexpected(cek.error());
                }
                // opened from where it lies, its tag apart (no joined copy)
                vector<byte> pt;
                sgcl::detail::VectorOverwrite::resize(pt, ct->size());
                if (!crypto::detail::gcm_open_apart(cek->as_span(), *nonce, *ct, crypto::detail::bytes(tag->data()), aad,
                                                    reinterpret_cast<unsigned char*>(pt.data()))) {
                    return unexpected(error(errc::authentication, string("sgcl::crypto::cms: the content does not authenticate")));
                }
                return pt;
            }
            const size_t ks = *calg == aes128_cbc ? 16 : *calg == aes192_cbc ? 24 : *calg == aes256_cbc ? 32 : 0;
            if (ks == 0) {
                return unexpected(unsupported("a content encryption the module does not have (AES-CBC, AES-GCM): " + std::string(calg->to_string().as_string_view())));
            }
            auto iv = eci[1][1].as_bytes();
            if (!iv || iv->size() != 16 || ct->empty() || ct->size() % 16) {
                return unexpected(bad("the CBC IV or ciphertext does not read"));
            }
            auto cek = unwrap(infos, me, key, ks);
            if (!cek) {
                return unexpected(cek.error());
            }
            auto pt = aes_cbc(cek->as_span(), *iv).decrypt(*ct);
            if (!pt) {
                return unexpected(error(errc::authentication, string("sgcl::crypto::cms: the content does not decrypt")));
            }
            return std::move(*pt);
        }
    }

    expected<vector<byte>, error> detail::decrypt_caught(const slice<const byte>& der, const x509::certificate& me, const x509::signing_key& key) noexcept {
        try {
            return decrypt(der, me, key);
        } catch (const std::bad_alloc&) {
            throw;
        } catch (...) {
            return unexpected(crypto::detail::cms::bad("bytes that do not read"));
        }
    }

    expected<vector<byte>, error> decrypt(span<const byte> der, const x509::certificate& recipient, const x509::signing_key& key) noexcept {
        return detail::decrypt_caught(crypto::detail::owned_bytes(der), recipient, key);
    }
}

namespace sgcl::inline v1::crypto::cms {
    expected<verified, error> verify_detached(span<const byte> der, span<const byte> content) noexcept {
        return verify_detached(der, content, verify_options());
    }

    vector<byte> encrypt(span<const byte> content, const x509::chain& recipients) {
        return encrypt(content, recipients, encrypt_options());
    }
}
