//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The work of an advanced signature's verification per byte of its input
// (the review of c1-g13, C1), counted (linearity.h: instructions retired),
// and the time-stamps it refuses (M1):
// - XAdES: each unsigned property before an archive time-stamp, and each
//   ds:Object, was canonicalized by a walk of the whole document from its
//   root: n of them in a document of n nodes, quadratic (8000 of 4 bytes,
//   39 KB: 1.3 s). verify and extend (the raise to B-LTA).
// - CAdES, JAdES, XAdES: each time-stamp token built a pool of every
//   certificate of the signature, twice (the esig options and the token's
//   verification): n tokens beside n certificates, quadratic.
// - a time-stamp of a SHA-1 message imprint over the right input set the
//   proven time; it is refused in all three, as a SHA-1 SignerInfo is.
#include <tests/expected_access.h>
#include <tests/common/text_bytes.h>
#include <tests/types.h>
#include <tests/common/linearity.h>
#include <tests/common/sanitizer_slowdown.h>
#include <tests/crypto/fuzz/esig_fixed.h>

#include <sgcl/crypto.h>
#include <sgcl/encoding/asn1.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/encoding/xml.h>
#include <src/crypto/detail/signed_data.h>

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

using namespace sgcl;
namespace x509 = sgcl::crypto::x509;
namespace esig = sgcl::crypto::esig;
namespace tsp = sgcl::crypto::tsp;
namespace cades = sgcl::crypto::cades;
namespace jades = sgcl::crypto::jades;
namespace xades = sgcl::crypto::xades;
using sgcl::encoding::asn1;
using sgcl::encoding::xml;
using esig_fuzz::at;

namespace {
    span<const byte> bytes(const std::string& s) {
        return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
    }

    std::string text_of(span<const byte> b) {
        return std::string(reinterpret_cast<const char*>(b.data()), b.size());
    }

    std::string b64(const std::string& der) {
        return std::string(encoding::base64::standard.encode(bytes(der)).as_string_view());
    }

    std::string b64url(const std::string& s) {
        return std::string(encoding::base64::raw_url.encode(bytes(s)).as_string_view());
    }

    template<class R>
    int outcome(const R& r) {
        return r ? 100 + int(r->signatures[0].level) : int(r.error().code());
    }

    // The archive time-stamps a verification checked (the fixed PKI has no
    // revocation data: the level stays B-T, the archive time-stamps are
    // checked all the same)
    template<class R>
    size_t archives(const R& r) {
        size_t n = 0;
        if (r) {
            for (const auto& t : r->signatures[0].timestamps) {
                n += t.kind == esig::timestamp_kind::archive ? 1 : 0;
            }
        }
        return n;
    }

    template<class R>
    std::string message(const R& r) {
        return r ? std::string() : std::string(r.error().message().as_string_view());
    }

    // What a stamper was asked: plain data in a managed object the stamper
    // holds (it may run on a worker)
    struct Asked {
        crypto::hash_id hash = crypto::hash_id::sha256;
        std::string digest;
    };

    tsp::stamper recording(tsp::stamper inner, tracked_ptr<Asked> asked) {   // asked kept by the stamper: by value
        return [inner, asked](tsp::request r) {
            asked->hash = r.hash();
            asked->digest = text_of(span<const byte>(r.digest().data(), r.digest().size()));
            return inner(std::move(r));
        };
    }

    tsp::stamper fixed_stamper(const esig_fuzz::Fixed& f) {
        return tsp::local_stamper(f.tsa, f.tsa_key, {.policy = "1.3.6.1.4.1.99999.1", .time = at(1800000000)});
    }

    // Tokens of the TSA over the digest asked, each another (a random
    // serial), all of them valid for the signature that asked
    struct Tokens {
        const esig_fuzz::Fixed& f;
        Asked asked;
        std::vector<std::string> der;

        const std::vector<std::string>& at_least(size_t n) {
            auto stamper = fixed_stamper(f);
            while (der.size() < n) {
                const std::string& d = asked.digest;
                auto t = stamper(tsp::request::of_digest(asked.hash, bytes(d))).wait();
                der.push_back(text_of(t->raw()));
            }
            return der;
        }
    };

    // Certificates of one subject and key, each another serial: what a
    // signature may carry beside its own, of no use to it
    struct Junk {
        std::vector<std::string> der;

        // Plain bytes (no tracked word): elements are made from copies of
        // them (kept_bytes), so the store may grow under an element made
        // before
        const std::vector<std::string>& at_least(size_t n) {
            auto key = crypto::p256::private_key::from_bytes(text_bytes("a fixed scalar of 32 bytes, junk")).value();
            while (der.size() < n) {
                const size_t i = der.size();
                auto c = value_of(x509::create_certificate({.serial_number = vector<byte>{byte(9), byte(i >> 16), byte(i >> 8), byte(i)},
                                                   .common_name = "esig work junk", .not_before = at(1700000000), .not_after = at(4000000000), .is_ca = true},
                                                  key));
                der.push_back(text_of(c.raw()));
            }
            return der;
        }
    };

    // The junk certificates of every test of the file, one store for the
    // process: certificate i is the same whichever test asks first (the
    // fixed key and the serial i), so each is signed once, not once a test.
    // Signing them was most of a sweep's time under the thread sanitizer
    // (TokensWithoutCertificatesBesideCertificatesCostLinearTime signed
    // 32768, CadesVerifyOfSignerInfoCopiesBesideCertificatesCostsLinearTime
    // 16384, each a P-256 signature: DESIGN 1146), and nothing a test
    // measures
    Junk& shared_junk() {
        static Junk junk;
        return junk;
    }

    // The store lives as long as the suite: emptied when it ends, so that
    // nothing of it survives an iteration of --gtest_repeat (RULES §14, 17)
    class EsigWork : public ::testing::Test {
    protected:
        static void TearDownTestSuite() {
            std::vector<std::string>().swap(shared_junk().der);
        }
    };

    // The calls of each size (n and 4n) in a measurement of the two sweeps
    // whose call parses 256 certificates for each unit of n: five in a plain
    // build, five divided by the sanitizer's work factor under one, at least
    // one (DESIGN 944, 1146). The sizes stay; the least of the calls is
    // taken as before, and a measurement that fails is made again (the
    // attempts, three)
    constexpr int SweepRepeats = std::max(1, int(5 / sanitizer::work_factor));

    std::string inserted(std::string text, const std::string& after, const std::string& what) {
        const size_t p = text.find(after);
        if (p == std::string::npos) {
            ADD_FAILURE() << "no " << after;
            return text;
        }
        text.insert(p + after.size(), what);
        return text;
    }

    // A time-stamp token of the TSA whose message imprint is the hash h of
    // input (h SHA-1 too, which tsp::respond refuses): a TSTInfo as RFC 3161
    // §2.4.2 defines it, signed as respond() signs (detail/signed_data.h)
    std::string token_over(const esig_fuzz::Fixed& f, crypto::hash_id h, const std::string& input) {
        namespace cms = sgcl::crypto::detail::cms;
        const char* oid = h == crypto::hash_id::sha1 ? "1.3.14.3.2.26" : "2.16.840.1.101.3.4.2.1";
        const auto digest = cms::digest_of_bytes(h, bytes(input));
        const asn1 imprint = asn1::sequence({asn1::sequence({asn1::object_identifier(asn1::oid(oid)), asn1::null()}), asn1::octet_string(digest)});
        const asn1 tst = asn1::sequence({asn1::integer(1), asn1::object_identifier(asn1::oid("1.3.6.1.4.1.99999.1")), imprint, asn1::integer(77),
                                         asn1::generalized_time(at(1800000000))});
        const auto content = tst.bytes();
        const x509::signing_key key(f.tsa_key);
        const x509::detail::SignerUse use(key);
        cms::SignerInput in;
        in.signer = &f.tsa;
        in.use = &use;
        in.hash = crypto::hash_id::sha256;
        in.content_type = cms::ct_tst_info;
        in.content_digest = cms::digest_of_bytes(in.hash, content);
        in.more.push_back(cms::signing_certificate_v2(f.tsa, crypto::hash_id::sha256));
        auto signer = *cms::make_signer_info(in);
        auto der = cms::make_signed_data(cms::ct_tst_info, &content, {in.hash}, {*asn1::parse(f.tsa.raw(), asn1::ber)}, {}, {signer.signer_info});
        return text_of(span<const byte>(der.data(), der.size()));
    }

    async::task<expected<tsp::token, crypto::error>> ready(std::string der) {
        co_return tsp::token::parse(bytes(der));
    }

    // A stamper that gives the token whatever it is asked
    tsp::stamper giving(std::string der) {
        return [der](tsp::request) {
            return ready(der);
        };
    }

    // The certificates beside each token in the tests of n tokens: enough
    // that a pool of them per token outweighs the token's own verification
    // (two signatures) at sizes a test can make
    constexpr size_t Certs = 16;

    esig::verify_options bt(const esig_fuzz::Fixed& f) {
        auto o = f.trust();
        o.require = esig::level::b_t;
        return o;
    }

    esig::sign_options lta_options(const esig_fuzz::Fixed& f, esig::level l) {
        return esig::sign_options{.level = l, .timestamps = fixed_stamper(f), .certificates = {f.ca}, .signing_time = at(1800000000)};
    }
}

// XAdES: n unsigned properties before the archive time-stamp. The archive
// input canonicalizes each from its own node (xmldsig canonical_at), so the
// verification is linear; it walked the document from its root for each
// before: 4n cost 16 times n. The junk changes the archive input, so the
// signature verifies at B-T, its archive time-stamp not
TEST_F(EsigWork, XadesUnsignedPropertiesCostLinearTime) {
    esig_fuzz::Fixed f;
    auto s = xades::sign_enveloped(string("<doc><x>hello</x></doc>"), f.signer, f.key, lta_options(f, esig::level::b_lta));
    ASSERT_TRUE(s) << message(s);
    const std::string base(s->as_string_view());
    ASSERT_EQ(archives(xades::verify(*s, f.trust())), 1u);
    // renewed twice: the second carries on from the first one's hash (the same
    // canonicalization and hash), the third of SHA-384 starts again
    auto twice = xades::extend(*s, lta_options(f, esig::level::b_lta));
    ASSERT_TRUE(twice) << message(twice);
    auto o384 = lta_options(f, esig::level::b_lta);
    o384.hash = crypto::hash_id::sha384;
    auto thrice = xades::extend(*twice, o384);
    ASSERT_TRUE(thrice) << message(thrice);
    EXPECT_EQ(archives(xades::verify(*twice, f.trust())), 2u);
    EXPECT_EQ(archives(xades::verify(*thrice, f.trust())), 3u);
    auto gen = [&](size_t n) {
        std::string junk;
        for (size_t i = 0; i < n; ++i) {
            junk += "<a/>";
        }
        std::string t = base;
        t.insert(t.find("<xades141:ArchiveTimeStamp"), junk);
        return string(t);
    };
    auto junk = xades::verify(gen(100), f.trust());
    EXPECT_EQ(outcome(junk), 100 + int(esig::level::b_t));
    EXPECT_EQ(archives(junk), 0u);
    EXPECT_LINEAR(gen, [&](const string& doc) { return outcome(xades::verify(doc, f.trust())); },
                  linearity::Options{.n = 500, .max_n = size_t(1) << 16});
}

// The same of n ds:Objects of the Signature, part of every archive input
TEST_F(EsigWork, XadesObjectsCostLinearTime) {
    esig_fuzz::Fixed f;
    auto s = xades::sign_enveloped(string("<doc><x>hello</x></doc>"), f.signer, f.key, lta_options(f, esig::level::b_lta));
    ASSERT_TRUE(s) << message(s);
    const std::string base(s->as_string_view());
    auto gen = [&](size_t n) {
        std::string junk;
        for (size_t i = 0; i < n; ++i) {
            junk += "<ds:Object/>";
        }
        std::string t = base;
        t.insert(t.find("</ds:Signature>"), junk);
        return string(t);
    };
    EXPECT_EQ(outcome(xades::verify(gen(100), f.trust())), 100 + int(esig::level::b_t));
    EXPECT_LINEAR(gen, [&](const string& doc) { return outcome(xades::verify(doc, f.trust())); },
                  linearity::Options{.n = 500, .max_n = size_t(1) << 16});
}

// extend: the raise to B-LTA canonicalizes the same parts once for its one
// archive time-stamp, n unsigned properties before it
TEST_F(EsigWork, XadesExtendCostsLinearTime) {
    esig_fuzz::Fixed f;
    auto s = xades::sign_enveloped(string("<doc><x>hello</x></doc>"), f.signer, f.key, lta_options(f, esig::level::b_t));
    ASSERT_TRUE(s) << message(s);
    const std::string base(s->as_string_view());
    auto gen = [&](size_t n) {
        std::string junk;
        for (size_t i = 0; i < n; ++i) {
            junk += "<a/>";
        }
        return string(inserted(base, "<xades:UnsignedSignatureProperties>", junk));
    };
    const auto o = lta_options(f, esig::level::b_lta);
    auto raised = xades::extend(gen(100), o);
    ASSERT_TRUE(raised) << message(raised);
    EXPECT_EQ(archives(xades::verify(*raised, f.trust())), 1u);   // the input as verify makes it
    EXPECT_LINEAR(gen, [&](const string& doc) { return xades::extend(doc, o).has_value(); },
                  linearity::Options{.n = 500, .max_n = size_t(1) << 16});
}

// n signature time-stamp tokens, each a valid one of its own (another
// serial), beside 16·n certificates the signature carries: one pool of the
// certificates for every token, and a token's verification costs it alone.
// Each token built a pool of all of them before (twice): 4n cost 16 times n.
TEST_F(EsigWork, XadesTokensBesideCertificatesCostLinearTime) {
    esig_fuzz::Fixed f;
    tracked_ptr asked = make_tracked<Asked>();
    auto o = lta_options(f, esig::level::b_t);
    o.timestamps = recording(fixed_stamper(f), asked);
    auto s = xades::sign_enveloped(string("<doc><x>hello</x></doc>"), f.signer, f.key, o);
    ASSERT_TRUE(s) << message(s);
    const std::string base(s->as_string_view());
    Tokens tokens{f, *asked, {}};
    Junk& junk = shared_junk();
    auto gen = [&](size_t n) {
        tokens.at_least(n);
        std::string toks, certs;
        for (size_t i = 0; i < n; ++i) {
            toks += "<xades:EncapsulatedTimeStamp>" + b64(tokens.der[i]) + "</xades:EncapsulatedTimeStamp>";
        }
        for (size_t i = 0; i < Certs * n; ++i) {
            certs += "<ds:X509Certificate>" + b64(junk.at_least(Certs * n)[i]) + "</ds:X509Certificate>";
        }
        return string(inserted(inserted(base, "</xades:EncapsulatedTimeStamp>", toks), "<ds:X509Data>", certs));
    };
    auto v = xades::verify(gen(8), f.trust());
    ASSERT_EQ(outcome(v), 100 + int(esig::level::b_t)) << message(v);
    EXPECT_EQ(v->signatures[0].timestamps.size(), 9u);   // each token another one
    EXPECT_LINEAR(gen, [&](const string& doc) { return outcome(xades::verify(doc, f.trust())); },
                  linearity::Options{.n = 32, .max_n = 512});
}

TEST_F(EsigWork, CadesTokensBesideCertificatesCostLinearTime) {
    esig_fuzz::Fixed f;
    tracked_ptr asked = make_tracked<Asked>();
    auto o = lta_options(f, esig::level::b_t);
    o.timestamps = recording(fixed_stamper(f), asked);
    auto s = cades::sign(bytes("the content"), f.signer, f.key, o);
    ASSERT_TRUE(s) << message(s);
    const asn1 ci = *asn1::parse(slice<const byte>(*s), asn1::ber);
    Tokens tokens{f, *asked, {}};
    Junk& junk = shared_junk();
    // the SignedData again with n junk certificates and an attribute of n tokens
    auto gen = [&](size_t n) {
        const asn1 sd = ci[1][0];
        vector<asn1> fields;
        for (const asn1 e : sd) {
            fields.push_back(e);
        }
        vector<asn1> certs;
        for (const asn1 c : fields[3]) {
            certs.push_back(c);
        }
        for (size_t i = 0; i < Certs * n; ++i) {
            certs.push_back(*asn1::parse(kept_bytes(bytes(junk.at_least(Certs * n)[i])), asn1::ber));
        }
        fields[3] = asn1::implicit_tag(0, asn1::set(certs));
        const asn1 si = fields.back()[0];
        vector<asn1> si_fields, attrs;
        for (const asn1 e : si) {
            if (e.is_context(1)) {
                for (const asn1 a : e) {
                    attrs.push_back(a);
                }
            } else {
                si_fields.push_back(e);
            }
        }
        vector<asn1> values;
        tokens.at_least(n);
        for (size_t i = 0; i < n; ++i) {
            values.push_back(*asn1::parse(kept_bytes(bytes(tokens.der[i])), asn1::ber));
        }
        attrs.push_back(asn1::sequence({asn1::object_identifier(asn1::oid("1.2.840.113549.1.9.16.2.14")), asn1::set(values)}));
        si_fields.push_back(asn1::implicit_tag(1, asn1::set(attrs)));
        fields.back() = asn1::set({asn1::sequence(si_fields)});
        const auto der = asn1::sequence({ci[0], asn1::explicit_tag(0, asn1::sequence(fields))}).bytes();
        return vector<byte>(der.data(), der.data() + der.size());
    };
    ASSERT_TRUE(ci[1][0][3].is_context(0));   // the certificates
    auto v = cades::verify(gen(8), f.trust());
    ASSERT_EQ(outcome(v), 100 + int(esig::level::b_t)) << message(v);
    EXPECT_EQ(v->signatures[0].timestamps.size(), 9u);
    EXPECT_LINEAR(gen, [&](const vector<byte>& sd) { return outcome(cades::verify(sd, f.trust())); },
                  linearity::Options{.n = 32, .max_n = 512});
}

TEST_F(EsigWork, JadesTokensBesideCertificatesCostLinearTime) {
    esig_fuzz::Fixed f;
    tracked_ptr asked = make_tracked<Asked>();
    auto o = lta_options(f, esig::level::b_t);
    o.timestamps = recording(fixed_stamper(f), asked);
    auto s = jades::sign(bytes("the payload"), f.signer, f.key, o);
    ASSERT_TRUE(s) << message(s);
    const std::string base(s->as_string_view());
    ASSERT_NE(base.find("\"etsiU\":["), std::string::npos) << base;
    Tokens tokens{f, *asked, {}};
    Junk& junk = shared_junk();
    // two etsiU elements more: a sigTst of n tokens, an xVals of n certificates
    auto gen = [&](size_t n) {
        tokens.at_least(n);
        std::string toks, certs;
        for (size_t i = 0; i < n; ++i) {
            toks += std::string(i ? "," : "") + "{\"val\":\"" + b64(tokens.der[i]) + "\"}";
        }
        for (size_t i = 0; i < Certs * n; ++i) {
            certs += std::string(i ? "," : "") + "{\"x509Cert\":{\"val\":\"" + b64(junk.at_least(Certs * n)[i]) + "\"}}";
        }
        const std::string e1 = b64url("{\"sigTst\":{\"tstTokens\":[" + toks + "]}}");
        const std::string e2 = b64url("{\"xVals\":[" + certs + "]}");
        return string(inserted(base, "\"etsiU\":[", "\"" + e1 + "\",\"" + e2 + "\","));
    };
    auto v = jades::verify(gen(8), f.trust());
    ASSERT_EQ(outcome(v), 100 + int(esig::level::b_t)) << message(v);
    EXPECT_EQ(v->signatures[0].timestamps.size(), 9u);
    EXPECT_LINEAR(gen, [&](const string& sig) { return outcome(jades::verify(sig, f.trust())); },
                  linearity::Options{.n = 32, .max_n = 512});
}

namespace {
    // A CRL of the fixed CA's name (RFC 5280 §5.1: version 2, no entries,
    // ecdsa-with-SHA256), current from this_update to 2096: signed by the
    // CA's key, or (junk) by another key, so that its signature fails
    std::string crl_of(const esig_fuzz::Fixed& f, int64_t this_update, bool genuine) {
        const asn1 alg = asn1::sequence({asn1::object_identifier(asn1::oid("1.2.840.10045.4.3.2"))});
        const asn1 tbs = asn1::sequence({asn1::integer(1), alg, *asn1::parse(f.ca.raw_subject(), asn1::ber), asn1::utc_time(at(this_update)),
                                         asn1::generalized_time(at(4000000000))});
        const auto tb = tbs.bytes();
        const auto other = crypto::p256::private_key::from_bytes(text_bytes("a fixed scalar of 32 bytes, crls")).value();
        const auto sig = (genuine ? f.ca_key : other).sign_digest(crypto::sha256::of(tb));
        const auto der = asn1::sequence({tbs, alg, asn1::bit_string(kept_bytes(span<const byte>(sig.data(), sig.size())))}).bytes();
        return text_of(der);
    }
}

// n signature time-stamps of one TSA beside 4·n CRLs of the CA's name whose
// signatures fail, before the CA's own (B-LT): the revocation of each chain
// (the signer's, each token's TSA's) looks for a CRL of its certificate's
// issuer. Each response and CRL is verified once for a certificate and its
// issuer (RevocationCheck), and the n checks of the TSA's chain read what
// that left; each check verified every one again before (n·4n signatures)
TEST_F(EsigWork, RevocationDataBesideTokensCostsLinearTime) {
    esig_fuzz::Fixed f;
    tracked_ptr asked = make_tracked<Asked>();
    auto o = lta_options(f, esig::level::b_t);
    o.timestamps = recording(fixed_stamper(f), asked);
    auto s = xades::sign_enveloped(string("<doc><x>hello</x></doc>"), f.signer, f.key, o);
    ASSERT_TRUE(s) << message(s);
    const std::string base(s->as_string_view());
    Tokens tokens{f, *asked, {}};
    std::vector<std::string> crls;
    auto gen = [&](size_t n) {
        tokens.at_least(n);
        while (crls.size() < 4 * n) {
            crls.push_back(crl_of(f, 1700000000 + int64_t(crls.size()), false));
        }
        std::string toks, values = "<xades:RevocationValues xmlns:xades=\"http://uri.etsi.org/01903/v1.3.2#\"><xades:CRLValues>";
        for (size_t i = 0; i < n; ++i) {
            toks += "<xades:EncapsulatedTimeStamp>" + b64(tokens.der[i]) + "</xades:EncapsulatedTimeStamp>";
        }
        for (size_t i = 0; i < 4 * n; ++i) {
            values += "<xades:EncapsulatedCRLValue>" + b64(crls[i]) + "</xades:EncapsulatedCRLValue>";
        }
        values += "<xades:EncapsulatedCRLValue>" + b64(crl_of(f, 1800000000, true)) + "</xades:EncapsulatedCRLValue></xades:CRLValues></xades:RevocationValues>";
        return string(inserted(inserted(base, "</xades:EncapsulatedTimeStamp>", toks), "<xades:UnsignedSignatureProperties>", values));
    };
    auto v = xades::verify(gen(8), f.trust());
    ASSERT_EQ(outcome(v), 100 + int(esig::level::b_lt)) << message(v);
    EXPECT_EQ(v->signatures[0].timestamps.size(), 9u);
    EXPECT_LINEAR(gen, [&](const string& doc) { return outcome(xades::verify(doc, f.trust())); },
                  linearity::Options{.n = 16, .max_n = 256});
}

namespace {
    // A CAdES signature of the content, its SignerInfo's last unsigned
    // attribute copied to `archives` of them, the SignerInfo copied to
    // `signers`, `crls` CRLs and `certs` certificates put in the SignedData (the re-review of
    // c1-g13's R1 and R2: the parts an input may copy)
    vector<byte> copied(const vector<byte>& signature, size_t archives, size_t signers, const vector<asn1>& crls = {}, const vector<asn1>& certs = {}) {
        const asn1 ci = *asn1::parse(slice<const byte>(signature), asn1::ber);
        const asn1 sd = ci[1][0];
        vector<asn1> fields;
        for (const asn1 e : sd) {
            fields.push_back(e);
        }
        const asn1 si = fields.back()[0];
        vector<asn1> si_fields, attrs;
        for (const asn1 e : si) {
            if (e.is_context(1)) {
                for (const asn1 a : e) {
                    attrs.push_back(a);
                }
            } else {
                si_fields.push_back(e);
            }
        }
        const asn1 last = attrs.back();
        for (size_t i = 1; i < archives; ++i) {
            attrs.push_back(last);
        }
        si_fields.push_back(asn1::implicit_tag(1, asn1::set(attrs)));
        const asn1 one = asn1::sequence(si_fields);
        vector<asn1> sis;
        for (size_t i = 0; i < signers; ++i) {
            sis.push_back(one);
        }
        fields.back() = asn1::set(sis);
        if (!crls.empty()) {
            fields.insert(fields.end() - 1, asn1::implicit_tag(1, asn1::set(crls)));
        }
        if (!certs.empty() && fields[3].is_context(0)) {
            vector<asn1> all;
            for (const asn1 c : fields[3]) {
                all.push_back(c);
            }
            for (const auto& c : certs) {
                all.push_back(c);
            }
            fields[3] = asn1::implicit_tag(0, asn1::set(all));
        }
        const auto der = asn1::sequence({ci[0], asn1::explicit_tag(0, asn1::sequence(fields))}).bytes();
        return vector<byte>(der.data(), der.data() + der.size());
    }

    // Signatures (B-LTA unless asked otherwise) of n·64 KiB of content,
    // made once a size
    struct LtaOfSize {
        const esig_fuzz::Fixed& f;
        vector<pair<size_t, vector<byte>>> made;   // managed: the signatures are managed vectors
        esig::level level = esig::level::b_lta;

        const vector<byte>& of(size_t n) {
            for (const auto& m : made) {
                if (m.first == n) {
                    return m.second;
                }
            }
            const std::string content(n * 65536, 'c');
            auto s = cades::sign(bytes(content), f.signer, f.key, lta_options(f, level));
            EXPECT_TRUE(s) << message(s);
            made.push_back(pair<size_t, vector<byte>>(n, s ? *s : vector<byte>()));
            return made.back().second;
        }
    };

    template<class R>
    size_t all_archives(const R& r) {
        size_t n = 0;
        if (r) {
            for (const auto& s : r->signatures) {
                for (const auto& t : s.timestamps) {
                    n += t.kind == esig::timestamp_kind::archive ? 1 : 0;
                }
            }
        }
        return n;
    }
}

// R1 of the re-review: n·64 KiB of content, its genuine archive time-stamp
// copied to n attributes of the SignerInfo (an archive token's imprint
// covers its own index, which lists only parts still there: every copy
// verifies). The content's digest and the sorted hashes of the
// certificates and CRLs are made once a verification, the input's front
// once a SignerInfo, a token verified over the same input at the same time
// once; each copy re-hashed the content and every part before (n copies of
// n·64 KiB: quadratic)
TEST_F(EsigWork, CadesArchiveCopiesCostLinearTime) {
    esig_fuzz::Fixed f;
    LtaOfSize sigs{f, {}};
    auto gen = [&](size_t n) {
        return copied(sigs.of(n), n, 1);
    };
    auto v = cades::verify(gen(8), f.trust());
    ASSERT_EQ(outcome(v), 100 + int(esig::level::b_t)) << message(v);
    EXPECT_EQ(archives(v), 8u);
    EXPECT_LINEAR(gen, [&](const vector<byte>& sd) { return outcome(cades::verify(sd, f.trust())); },
                  linearity::Options{.n = 16, .max_n = 64});
}

// The same through n copies of the SignerInfo (the SET of SignerInfos is
// covered by no signature), each with its archive time-stamp, over n·64 KiB:
// the content digested once a hash for every SignerInfo (check_signer and
// the archive input), the archive token of a copy verified once
TEST_F(EsigWork, CadesSignerInfoCopiesCostLinearTime) {
    esig_fuzz::Fixed f;
    LtaOfSize sigs{f, {}};
    auto gen = [&](size_t n) {
        return copied(sigs.of(n), 1, n);
    };
    auto v = cades::verify(gen(8), f.trust());
    ASSERT_EQ(outcome(v), 100 + int(esig::level::b_t)) << message(v);
    EXPECT_EQ(v->signatures.size(), 8u);
    EXPECT_EQ(all_archives(v), 8u);
    EXPECT_LINEAR(gen, [&](const vector<byte>& sd) { return outcome(cades::verify(sd, f.trust())); },
                  linearity::Options{.n = 16, .max_n = 64});
}

// R2 of the re-review: a B-T signature's SignerInfo copied n times beside
// n CRLs of the CA's name whose signatures fail. One revocation check for
// the verification, each list's signature checked once for the issuer
// (RevocationAccess); before, each SignerInfo made its own check and each
// pair of certificate and issuer re-checked every list (n·n signatures)
TEST_F(EsigWork, CadesRevocationBesideSignerInfoCopiesCostsLinearTime) {
    esig_fuzz::Fixed f;
    auto s = cades::sign(bytes("the content"), f.signer, f.key, lta_options(f, esig::level::b_t));
    ASSERT_TRUE(s) << message(s);
    std::vector<std::string> ders;   // the CRLs' bytes, which the parsed elements view (pitfall 1)
    ders.reserve(64);
    auto gen = [&](size_t n) {
        while (ders.size() < n) {
            ders.push_back(crl_of(f, 1700000000 + int64_t(ders.size()), false));
        }
        vector<asn1> crls;
        for (size_t i = 0; i < n; ++i) {
            crls.push_back(*asn1::parse(kept_bytes(bytes(ders[i])), asn1::ber));
        }
        return copied(*s, 1, n, crls);
    };
    auto v = cades::verify(gen(8), f.trust());
    ASSERT_EQ(outcome(v), 100 + int(esig::level::b_t)) << message(v);
    EXPECT_EQ(v->signatures.size(), 8u);
    EXPECT_LINEAR(gen, [&](const vector<byte>& sd) { return outcome(cades::verify(sd, f.trust())); },
                  linearity::Options{.n = 16, .max_n = 64});
}

// E2 of the review of the extend facts: CAdES extend to B-LTA of n copies of
// a B-T SignerInfo over n·64 KiB of content. The content's digest and the
// certificates' and CRLs' hashes are made once for all SignerInfos, and at
// most 64 SignerInfos are taken (as verify); each SignerInfo hashed them
// again before (n·n·64 KiB)
TEST_F(EsigWork, CadesExtendOfSignerInfoCopiesCostsLinearTime) {
    esig_fuzz::Fixed f;
    LtaOfSize sigs{f, {}, esig::level::b_t};
    auto gen = [&](size_t n) {
        return copied(sigs.of(n), 1, n);
    };
    auto lta = lta_options(f, esig::level::b_lta);
    auto x = cades::extend(gen(8), lta);
    ASSERT_TRUE(x) << message(x);
    auto v = cades::verify(*x, f.trust());
    ASSERT_EQ(outcome(v), 100 + int(esig::level::b_t)) << message(v);
    EXPECT_EQ(v->signatures.size(), 8u);
    EXPECT_EQ(all_archives(v), 8u);
    // 65 SignerInfos: refused, as verify refuses them
    auto many = cades::extend(copied(sigs.of(1), 1, 65), lta);
    EXPECT_EQ(many ? 0 : int(many.error().code()), int(crypto::errc::unsupported));
    EXPECT_LINEAR(gen, [&](const vector<byte>& sd) { return cades::extend(sd, lta).has_value(); },
                  linearity::Options{.n = 16, .max_n = 64});
}

namespace {
    // per·n junk certificates as elements (their bytes kept by `junk`)
    vector<asn1> junk_elements(Junk& junk, size_t n, size_t per = Certs) {
        vector<asn1> out;
        const auto& der = junk.at_least(per * n);
        for (size_t i = 0; i < per * n; ++i) {
            out.push_back(*asn1::parse(kept_bytes(bytes(der[i])), asn1::ber));
        }
        return out;
    }
}

// F1 of the re-review 3: CAdES extend from B-T to B-LT of n copies of a
// SignerInfo beside 16·n certificates. The SignedData's certificates are
// parsed, indexed and put in sets once for all SignerInfos (Held); each
// SignerInfo parsed every certificate and built the sets again before
TEST_F(EsigWork, CadesExtendToBltOfSignerInfoCopiesCostsLinearTime) {
    esig_fuzz::Fixed f;
    auto s = cades::sign(bytes("the content"), f.signer, f.key, lta_options(f, esig::level::b_t));
    ASSERT_TRUE(s) << message(s);
    Junk& junk = shared_junk();
    auto gen = [&](size_t n) {
        return copied(*s, 1, n, {}, junk_elements(junk, n));
    };
    auto lt = lta_options(f, esig::level::b_lt);
    auto x = cades::extend(gen(8), lt);
    ASSERT_TRUE(x) << message(x);
    auto v = cades::verify(*x, f.trust());
    ASSERT_EQ(outcome(v), 100 + int(esig::level::b_t)) << message(v);
    EXPECT_EQ(v->signatures.size(), 8u);
    EXPECT_LINEAR(gen, [&](const vector<byte>& sd) { return cades::extend(sd, lt).has_value(); },
                  linearity::Options{.n = 16, .max_n = 64});
}

// The sweep of the re-review 3, CAdES verify: n copies of a B-T SignerInfo
// beside 256·n certificates. The signers are found through one index of the
// certificates, their chains built from one pool, a signature time-stamp
// over the same value at the same time verified once; each SignerInfo
// scanned every certificate and made a pool of them before
TEST_F(EsigWork, CadesVerifyOfSignerInfoCopiesBesideCertificatesCostsLinearTime) {
    esig_fuzz::Fixed f;
    auto s = cades::sign(bytes("the content"), f.signer, f.key, lta_options(f, esig::level::b_t));
    ASSERT_TRUE(s) << message(s);
    Junk& junk = shared_junk();
    auto gen = [&](size_t n) {
        return copied(*s, 1, n, {}, junk_elements(junk, n, 256));
    };
    auto v = cades::verify(gen(8), f.trust());
    ASSERT_EQ(outcome(v), 100 + int(esig::level::b_t)) << message(v);
    EXPECT_EQ(v->signatures.size(), 8u);
    for (const auto& sig : v->signatures) {
        EXPECT_EQ(sig.timestamps.size(), 1u);
    }
    EXPECT_LINEAR(gen, [&](const vector<byte>& sd) { return outcome(cades::verify(sd, f.trust())); },
                  linearity::Options{.n = 16, .max_n = 64, .repeats = SweepRepeats});
}

namespace {
    // A token of the TSA over input (SHA-256) of the given serial that
    // carries no certificate (RFC 3161 §2.4.1: certReq false): its signer is
    // named by the sid alone, the certificate is the signature's
    std::string bare_token(const esig_fuzz::Fixed& f, span<const byte> input, int64_t serial) {
        namespace cms = sgcl::crypto::detail::cms;
        const auto digest = cms::digest_of_bytes(crypto::hash_id::sha256, input);
        const asn1 imprint = asn1::sequence({asn1::sequence({asn1::object_identifier(asn1::oid("2.16.840.1.101.3.4.2.1")), asn1::null()}), asn1::octet_string(digest)});
        const asn1 tst = asn1::sequence({asn1::integer(1), asn1::object_identifier(asn1::oid("1.3.6.1.4.1.99999.1")), imprint, asn1::integer(serial),
                                         asn1::generalized_time(at(1800000000))});
        const auto content = tst.bytes();
        const x509::signing_key key(f.tsa_key);
        const x509::detail::SignerUse use(key);
        cms::SignerInput in;
        in.signer = &f.tsa;
        in.use = &use;
        in.hash = crypto::hash_id::sha256;
        in.content_type = cms::ct_tst_info;
        in.content_digest = cms::digest_of_bytes(in.hash, content);
        in.more.push_back(cms::signing_certificate_v2(f.tsa, crypto::hash_id::sha256));
        auto signer = *cms::make_signer_info(in);
        auto der = cms::make_signed_data(cms::ct_tst_info, &content, {in.hash}, {}, {}, {signer.signer_info});
        return text_of(span<const byte>(der.data(), der.size()));
    }
}

// The sweep of the re-review 3, the TSAs' check (all three formats share
// it; CAdES here): n distinct signature time-stamps that carry no
// certificate, beside 256·n certificates of the signature before the TSA's.
// The token's signer is looked up in one index of the signature's
// certificates (TsaCheck); each token scanned them all before
TEST_F(EsigWork, TokensWithoutCertificatesBesideCertificatesCostLinearTime) {
    esig_fuzz::Fixed f;
    auto s = cades::sign(bytes("the content"), f.signer, f.key, lta_options(f, esig::level::b_b));
    ASSERT_TRUE(s) << message(s);
    const asn1 ci = *asn1::parse(slice<const byte>(*s), asn1::ber);
    const asn1 si0 = ci[1][0][ci[1][0].size() - 1][0];
    slice<const byte> value;
    for (const asn1 e : si0) {
        if (e.is(asn1::type::octet_string)) {
            value = *e.as_bytes();   // the signature value: what a signature time-stamp stamps
        }
    }
    ASSERT_GT(value.size(), 0u);
    Junk& junk = shared_junk();
    std::vector<std::string> toks;
    toks.reserve(128);
    auto gen = [&](size_t n) {
        while (toks.size() < n) {
            toks.push_back(bare_token(f, value, 1000 + int64_t(toks.size())));
        }
        const asn1 sd = ci[1][0];
        vector<asn1> fields;
        for (const asn1 e : sd) {
            fields.push_back(e);
        }
        vector<asn1> certs;
        for (const asn1 c : fields[3]) {
            certs.push_back(c);
        }
        for (const auto& c : junk_elements(junk, n, 256)) {
            certs.push_back(c);
        }
        certs.push_back(*asn1::parse(f.tsa.raw(), asn1::ber));
        fields[3] = asn1::implicit_tag(0, asn1::set(certs));
        vector<asn1> si_fields, values;
        for (const asn1 e : si0) {
            si_fields.push_back(e);
        }
        for (size_t i = 0; i < n; ++i) {
            values.push_back(*asn1::parse(kept_bytes(bytes(toks[i])), asn1::ber));
        }
        si_fields.push_back(asn1::implicit_tag(1, asn1::set({asn1::sequence({asn1::object_identifier(asn1::oid("1.2.840.113549.1.9.16.2.14")), asn1::set(values)})})));
        fields.back() = asn1::set({asn1::sequence(si_fields)});
        const auto der = asn1::sequence({ci[0], asn1::explicit_tag(0, asn1::sequence(fields))}).bytes();
        return vector<byte>(der.data(), der.data() + der.size());
    };
    ASSERT_TRUE(ci[1][0][3].is_context(0));
    auto v = cades::verify(gen(8), f.trust());
    ASSERT_EQ(outcome(v), 100 + int(esig::level::b_t)) << message(v);
    EXPECT_EQ(v->signatures[0].timestamps.size(), 8u);
    EXPECT_LINEAR(gen, [&](const vector<byte>& sd) { return outcome(cades::verify(sd, f.trust())); },
                  linearity::Options{.n = 32, .max_n = 128, .repeats = SweepRepeats});
}

namespace {
    // The value of a JSON member "name":"…" of a flattened JWS
    std::string member(const std::string& jws, const std::string& name) {
        const std::string key = "\"" + name + "\":\"";
        const size_t p = jws.find(key);
        if (p == std::string::npos) {
            ADD_FAILURE() << "no " << name;
            return std::string();
        }
        const size_t from = p + key.size();
        return jws.substr(from, jws.find('"', from) - from);
    }
}

// The sweep of the re-review 3, JAdES verify: n archive time-stamps (arcTst),
// each a genuine token over its input (TS 119 182-1 §5.3.6.2.3: payload "."
// protected "." signature "." and the etsiU elements before it), over n·64 KiB
// of payload. The input is hashed once along the tokens; each token hashed
// the whole signature before (n·n·64 KiB)
TEST_F(EsigWork, JadesArchiveTokensCostLinearTime) {
    esig_fuzz::Fixed f;
    std::vector<std::pair<size_t, std::string>> made;   // plain strings
    auto gen = [&](size_t n) {
        for (const auto& m : made) {
            if (m.first == n) {
                return string(m.second);
            }
        }
        const std::string payload(n * 65536, 'p');
        auto s = jades::sign(bytes(payload), f.signer, f.key, lta_options(f, esig::level::b_t));
        EXPECT_TRUE(s) << message(s);
        const std::string base = s ? std::string(s->as_string_view()) : std::string();
        const size_t at0 = base.find("\"etsiU\":[\"");   // the sigTst element, the first
        if (at0 == std::string::npos) {
            ADD_FAILURE() << "no etsiU";
            return string();
        }
        const size_t from0 = at0 + 10;
        const std::string e0 = base.substr(from0, base.find('"', from0) - from0);
        std::string input = member(base, "payload") + "." + member(base, "protected") + "." + member(base, "signature") + "." + e0;
        std::string added;
        for (size_t k = 0; k < n; ++k) {
            const std::string token = token_over(f, crypto::hash_id::sha256, input);
            const std::string e = b64url("{\"arcTst\":{\"tstTokens\":[{\"val\":\"" + b64(token) + "\"}]}}");
            added += ",\"" + e + "\"";
            input += e;
        }
        made.emplace_back(n, inserted(base, "\"etsiU\":[\"" + e0 + "\"", added));
        return string(made.back().second);
    };
    auto v = jades::verify(gen(8), f.trust());
    ASSERT_EQ(outcome(v), 100 + int(esig::level::b_t)) << message(v);
    EXPECT_EQ(archives(v), 8u);
    EXPECT_LINEAR(gen, [&](const string& sig) { return outcome(jades::verify(sig, f.trust())); },
                  linearity::Options{.n = 16, .max_n = 64});
}

// G1 of the re-review 4 of c1-g13: a general serialization (RFC 7515 §7.2.1)
// of n copies of one B-B signature over n·64 KiB of payload. The payload is
// kept once and one (protected, signature) checked once a verification: the
// copies cost their own bytes. Each copy copied the payload's base64url and
// hashed it again before (n·n·64 KiB; 64 copies of 8 MiB: 389 ms)
TEST_F(EsigWork, JadesSignatureCopiesCostLinearTime) {
    esig_fuzz::Fixed f;
    std::vector<std::pair<size_t, std::string>> made;   // plain strings
    auto gen = [&](size_t n) {
        for (const auto& m : made) {
            if (m.first == n) {
                return string(m.second);
            }
        }
        const std::string payload(n * 65536, 'p');
        auto s = jades::sign(bytes(payload), f.signer, f.key, lta_options(f, esig::level::b_b));
        EXPECT_TRUE(s) << message(s);
        const std::string t = s ? std::string(s->as_string_view()) : std::string("..");   // compact: protected.payload.signature
        const size_t a = t.find('.'), b = t.rfind('.');
        const std::string one = "{\"protected\":\"" + t.substr(0, a) + "\",\"signature\":\"" + t.substr(b + 1) + "\"}";
        std::string sigs;
        for (size_t i = 0; i < n; ++i) {
            sigs += (i ? "," : "") + one;
        }
        made.emplace_back(n, "{\"payload\":\"" + t.substr(a + 1, b - a - 1) + "\",\"signatures\":[" + sigs + "]}");
        return string(made.back().second);
    };
    auto v = jades::verify(gen(8), f.trust());
    ASSERT_EQ(outcome(v), 100 + int(esig::level::b_b)) << message(v);
    EXPECT_EQ(v->signatures.size(), 8u);
    // a copy is skipped only when its protected header and its value are the
    // checked one's: the same header beside another value is checked, and fails
    std::string other = made.back().second;
    const size_t last = other.rfind("\"signature\":\"") + 13 + 10;
    other[last] = other[last] == 'A' ? 'B' : 'A';
    EXPECT_EQ(outcome(jades::verify(string(other), f.trust())), int(crypto::errc::verification));
    EXPECT_LINEAR(gen, [&](const string& sig) { return outcome(jades::verify(sig, f.trust())); },
                  linearity::Options{.n = 16, .max_n = 64});
}

namespace {
    // What an extension gave: 0 a signature, the error's code, -1 an
    // exception (extend returns its errors)
    template<class F>
    int extended(F&& f) {
        try {
            auto r = f();
            return r ? 0 : int(r.error().code());
        } catch (const std::invalid_argument&) {
            return -1;
        }
    }
}

// E1 of the review of the extend facts: a time-stamp of a hash tsp::request
// does not take (it throws std::invalid_argument for one) is an error of the
// extension, errc::unsupported: o.hash SHA-224 at B-T (JAdES, XAdES) and B-LTA
// (the three formats), and a CAdES SignerInfo whose digest algorithm, read from the
// input, is SHA-1. The same extensions over SHA-256 succeed
TEST_F(EsigWork, ExtendRefusesHashesOfNoTimeStamp) {
    esig_fuzz::Fixed f;
    const int unsupported = int(crypto::errc::unsupported);
    auto with = [&](esig::level l, crypto::hash_id h) {
        auto o = lta_options(f, l);
        o.hash = h;
        return o;
    };
    auto cb = cades::sign(bytes("the content"), f.signer, f.key, lta_options(f, esig::level::b_b));
    ASSERT_TRUE(cb) << message(cb);
    auto jb = jades::sign(bytes("{\"a\":1}"), f.signer, f.key, lta_options(f, esig::level::b_b));
    ASSERT_TRUE(jb) << message(jb);
    auto xb = xades::sign_enveloped(string("<doc><x>hello</x></doc>"), f.signer, f.key, lta_options(f, esig::level::b_b));
    ASSERT_TRUE(xb) << message(xb);
    for (auto l : {esig::level::b_t, esig::level::b_lta}) {
        const int at = int(l);
        // CAdES's B-T is over the SignerInfo's own digest (SHA-256 here), its
        // B-LTA over o.hash
        EXPECT_EQ(extended([&] { return cades::extend(*cb, with(l, crypto::hash_id::sha224)); }), l == esig::level::b_t ? 0 : unsupported) << "CAdES " << at;
        EXPECT_EQ(extended([&] { return jades::extend(*jb, with(l, crypto::hash_id::sha224)); }), unsupported) << "JAdES " << at;
        EXPECT_EQ(extended([&] { return xades::extend(*xb, with(l, crypto::hash_id::sha224)); }), unsupported) << "XAdES " << at;
        EXPECT_EQ(extended([&] { return cades::extend(*cb, with(l, crypto::hash_id::sha256)); }), 0) << "CAdES " << at;
        EXPECT_EQ(extended([&] { return jades::extend(*jb, with(l, crypto::hash_id::sha256)); }), 0) << "JAdES " << at;
        EXPECT_EQ(extended([&] { return xades::extend(*xb, with(l, crypto::hash_id::sha256)); }), 0) << "XAdES " << at;
    }
    // the SignerInfo's digestAlgorithm (RFC 5652 §5.3, its third field)
    // made SHA-1 (1.3.14.3.2.26): the signature time-stamp B-T adds is over
    // that hash
    const asn1 ci = *asn1::parse(slice<const byte>(*cb), asn1::ber);
    vector<asn1> fields;
    for (const asn1 e : ci[1][0]) {
        fields.push_back(e);
    }
    vector<asn1> si_fields;
    for (const asn1 e : fields.back()[0]) {
        si_fields.push_back(e);
    }
    ASSERT_TRUE(si_fields[2].is(asn1::type::sequence));
    si_fields[2] = asn1::sequence({asn1::object_identifier(asn1::oid("1.3.14.3.2.26"))});
    fields.back() = asn1::set({asn1::sequence(si_fields)});
    const auto der = asn1::sequence({ci[0], asn1::explicit_tag(0, asn1::sequence(fields))}).bytes();
    const vector<byte> sha1_signer(der.data(), der.data() + der.size());
    EXPECT_EQ(extended([&] { return cades::extend(sha1_signer, lta_options(f, esig::level::b_t)); }), unsupported);
}

// M1: a signature time-stamp of a SHA-1 message imprint over the right input
// (a token the TSA signed, whose imprint is SHA-1 of the signature value) is
// no time-stamp: errc::verification, named. The same token of a SHA-256
// imprint verifies at B-T, so that the input and the token are right
TEST_F(EsigWork, Sha1ImprintsAreRefused) {
    esig_fuzz::Fixed f;
    auto o = lta_options(f, esig::level::b_t);
    auto expect = [&](const char* what, const auto& sha256_result, const auto& sha1_result) {
        EXPECT_EQ(outcome(sha256_result), 100 + int(esig::level::b_t)) << what << ": " << message(sha256_result);
        EXPECT_EQ(outcome(sha1_result), int(crypto::errc::verification)) << what;
        EXPECT_NE(message(sha1_result).find("SHA-1"), std::string::npos) << what << ": " << message(sha1_result);
    };
    {
        // XAdES: the SignatureValue, canonicalized as the raise does (exclusive)
        auto bb = xades::sign_enveloped(string("<doc><x>hello</x></doc>"), f.signer, f.key, lta_options(f, esig::level::b_b));
        ASSERT_TRUE(bb);
        auto doc = xml::parse(*bb, {.keep_whitespace = true});
        ASSERT_TRUE(doc);
        xml value;
        for (const auto& c : doc->children()) {
            if (c.is_element() && c.local_name().as_string_view() == "Signature") {
                for (const auto& p : c.children()) {
                    if (p.is_element() && p.local_name().as_string_view() == "SignatureValue") {
                        value = p;
                    }
                }
            }
        }
        ASSERT_TRUE(value.exists());
        auto c = *xml::canonical_algorithm(string("http://www.w3.org/2001/10/xml-exc-c14n#"));
        c.subtree = value;
        const std::string input(doc->canonical(c).as_string_view());
        o.timestamps = giving(token_over(f, crypto::hash_id::sha256, input));
        auto good = xades::extend(*bb, o);
        o.timestamps = giving(token_over(f, crypto::hash_id::sha1, input));
        auto bad = xades::extend(*bb, o);
        ASSERT_TRUE(good && bad);
        expect("xades", xades::verify(*good, bt(f)), xades::verify(*bad, bt(f)));
    }
    {
        // CAdES: the SignerInfo's signature octets
        auto bb = cades::sign(bytes("the content"), f.signer, f.key, lta_options(f, esig::level::b_b));
        ASSERT_TRUE(bb);
        const asn1 ci = *asn1::parse(slice<const byte>(*bb), asn1::ber);
        const asn1 sd = ci[1][0];
        const asn1 si = sd[sd.size() - 1][0];
        const std::string input = text_of(*si[5].as_bytes());
        o.timestamps = giving(token_over(f, crypto::hash_id::sha256, input));
        auto good = cades::extend(*bb, o);
        o.timestamps = giving(token_over(f, crypto::hash_id::sha1, input));
        auto bad = cades::extend(*bb, o);
        ASSERT_TRUE(good && bad);
        expect("cades", cades::verify(*good, bt(f)), cades::verify(*bad, bt(f)));
    }
    {
        // JAdES: the base64url signature (TS 119 182-1 §5.3.4)
        auto bb = jades::sign(bytes("the payload"), f.signer, f.key, lta_options(f, esig::level::b_b));
        ASSERT_TRUE(bb);
        const std::string t(bb->as_string_view());
        std::string input;
        if (const size_t p = t.find("\"signature\":\""); p != std::string::npos) {
            input = t.substr(p + 13, t.find('"', p + 13) - (p + 13));
        } else {
            input = t.substr(t.rfind('.') + 1);
        }
        o.timestamps = giving(token_over(f, crypto::hash_id::sha256, input));
        auto good = jades::extend(*bb, o);
        o.timestamps = giving(token_over(f, crypto::hash_id::sha1, input));
        auto bad = jades::extend(*bb, o);
        ASSERT_TRUE(good && bad);
        expect("jades", jades::verify(*good, bt(f)), jades::verify(*bad, bt(f)));
    }
}


// --- jades::extend: the etsiU array made once (review F2 of fix-jose-sigs) ----------

namespace {
    // A time-stamp token of the TSA (as token_over) that carries the
    // certificates given beside the TSA's own: what an input's sigTst may
    // hold, read by extend without a verification
    std::string token_carrying(const esig_fuzz::Fixed& f, const std::vector<std::string>& certs) {
        namespace cms = sgcl::crypto::detail::cms;
        const auto digest = cms::digest_of_bytes(crypto::hash_id::sha256, bytes("any"));
        const asn1 imprint = asn1::sequence({asn1::sequence({asn1::object_identifier(asn1::oid("2.16.840.1.101.3.4.2.1")), asn1::null()}), asn1::octet_string(digest)});
        const asn1 tst = asn1::sequence({asn1::integer(1), asn1::object_identifier(asn1::oid("1.3.6.1.4.1.99999.1")), imprint, asn1::integer(77),
                                         asn1::generalized_time(at(1800000000))});
        const auto content = tst.bytes();
        const x509::signing_key key(f.tsa_key);
        const x509::detail::SignerUse use(key);
        cms::SignerInput in;
        in.signer = &f.tsa;
        in.use = &use;
        in.hash = crypto::hash_id::sha256;
        in.content_type = cms::ct_tst_info;
        in.content_digest = cms::digest_of_bytes(in.hash, content);
        in.more.push_back(cms::signing_certificate_v2(f.tsa, crypto::hash_id::sha256));
        auto signer = *cms::make_signer_info(in);
        vector<asn1> all{*asn1::parse(f.tsa.raw(), asn1::ber)};
        for (const auto& c : certs) {
            all.push_back(*asn1::parse(kept_bytes(bytes(c)), asn1::ber));
        }
        auto der = cms::make_signed_data(cms::ct_tst_info, &content, {in.hash}, all, {}, {signer.signer_info});
        return text_of(span<const byte>(der.data(), der.size()));
    }
}

// A B-T signature whose etsiU holds n elements more (each {"x":0}, a name
// the module does not read), raised to B-T: it has its sigTst, no time-stamp
// authority is asked, and the signature is written again with its elements.
// The array is made once; json::push_back copied the whole array for each
// element before: quadratic, 16000 elements (98 KB) took 0.6 s
TEST_F(EsigWork, JadesExtendOfManyElementsCostsLinearTime) {
    esig_fuzz::Fixed f;
    auto o = lta_options(f, esig::level::b_t);
    auto s = jades::sign(bytes("the payload"), f.signer, f.key, o);
    ASSERT_TRUE(s) << message(s);
    const std::string base(s->as_string_view());
    const std::string x = "\"" + b64url("{\"x\":0}") + "\",";
    auto gen = [&](size_t n) {
        std::string more;
        more.reserve(n * x.size());
        for (size_t i = 0; i < n; ++i) {
            more += x;
        }
        return string(inserted(base, "\"etsiU\":[", more));
    };
    auto r = jades::extend(gen(8), o);
    ASSERT_TRUE(r) << message(r);
    const std::string t(r->as_string_view());
    size_t elements = 0;
    for (size_t p = t.find(x); p != std::string::npos; p = t.find(x, p + 1)) {
        ++elements;
    }
    EXPECT_EQ(elements, 8u) << "the elements kept, in order, before the sigTst";
    auto v = jades::verify(*r, bt(f));
    EXPECT_EQ(outcome(v), 100 + int(esig::level::b_t)) << message(v);
    EXPECT_LINEAR(gen, [&](const string& sig) { auto e = jades::extend(sig, o); return e ? int(e->size() & 0xffff) : -1; },
                  linearity::Options{.n = 2000, .max_n = 64000});
}

// A B-T signature whose sigTst token carries n certificates of no use beside
// the TSA's, raised to B-LT: each goes into the xVals of anyValData once. The
// xVals array is made once; json::push_back copied it whole for each
// certificate before (quadratic in the input's certificates)
TEST_F(EsigWork, JadesExtendOfManyTokenCertificatesCostsLinearTime) {
    esig_fuzz::Fixed f;
    auto s = jades::sign(bytes("the payload"), f.signer, f.key, lta_options(f, esig::level::b_t));
    ASSERT_TRUE(s) << message(s);
    const std::string base(s->as_string_view());
    Junk& junk = shared_junk();
    std::vector<std::pair<size_t, std::string>> made;   // plain strings
    auto gen = [&](size_t n) {
        for (const auto& m : made) {
            if (m.first == n) {
                return string(m.second);
            }
        }
        const auto& all = junk.at_least(n);
        const std::vector<std::string> certs(all.begin(), all.begin() + std::ptrdiff_t(n));
        const std::string e = b64url("{\"sigTst\":{\"tstTokens\":[{\"val\":\"" + b64(token_carrying(f, certs)) + "\"}]}}");
        made.emplace_back(n, inserted(base, "\"etsiU\":[", "\"" + e + "\","));
        return string(made.back().second);
    };
    const auto lt = lta_options(f, esig::level::b_lt);
    auto r = jades::extend(gen(8), lt);
    ASSERT_TRUE(r) << message(r);
    // the anyValData element, the last of etsiU: its xVals counted
    auto out = sgcl::encoding::json::parse(*r);
    ASSERT_TRUE(out);
    const auto& etsiu = (*out)["header"]["etsiU"];
    ASSERT_EQ(etsiu.size(), 3u) << "the sigTst carrying the certificates, the sigTst signed with, anyValData";
    auto raw = encoding::base64::raw_url.decode(etsiu[2].as_string());
    ASSERT_TRUE(raw);
    auto any = sgcl::encoding::json::parse(string(text_of(span<const byte>(raw->data(), raw->size()))));
    ASSERT_TRUE(any);
    const size_t certs = (*any)["anyValData"]["xVals"].size();
    EXPECT_EQ(certs, 9u) << "the TSA's certificate and the 8 the token carried";
    EXPECT_LINEAR(gen, [&](const string& sig) { auto e = jades::extend(sig, lt); return e ? int(e->size() & 0xffff) : -1; },
                  linearity::Options{.n = 1000, .max_n = 16000});
}
