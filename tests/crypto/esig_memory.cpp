//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The memory of a verification per byte of its input (DESIGN 554, 556):
// CAdES, JAdES and XAdES signatures of growing data, a time-stamp token of
// growing certificates. Unmanaged memory through own_new_probe (this program
// replaces operator new), in every build; managed memory through
// EXPECT_MEMORY_LINEAR in Debug, where the engine counts it. And the bounds
// on what an input may declare: more signatures, references or archive
// time-stamps than a verification takes are refused, never walked.
#include <sgcl/encoding/base64.h>
#include <tests/expected_access.h>
#include <tests/types.h>
#include <tests/common/memory_meter.h>
#include <tests/common/own_new_probe.h>
#include <tests/common/small_stack.h>

#include <sgcl/async/executor.h>
#include <sgcl/crypto.h>

#include <string>

using namespace sgcl;
namespace x509 = sgcl::crypto::x509;
namespace esig = sgcl::crypto::esig;
namespace tsp = sgcl::crypto::tsp;

namespace {
    span<const byte> bytes(const std::string& s) {
        return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
    }

    template<class R>
    crypto::errc code(const R& r) {
        return r ? crypto::errc{} : r.error().code();
    }

    template<class R>
    std::string message(const R& r) {
        return r ? std::string() : std::string(r.error().message().as_string_view());
    }

    struct Pki {
        crypto::p256::private_key ca_key = crypto::p256::private_key::generate();
        x509::certificate ca = value_of(x509::create_certificate({.common_name = "Test CA", .is_ca = true}, ca_key));
        crypto::p256::private_key key = crypto::p256::private_key::generate();
        x509::certificate signer = value_of(x509::create_certificate({.common_name = "Jan Kowalski"}, key.public_key().to_pkix_der(), ca, ca_key));
        crypto::p256::private_key tsa_key = crypto::p256::private_key::generate();
        x509::certificate tsa = value_of(x509::create_certificate(
            {.common_name = "Test TSA", .ext_key_usages = {x509::ext_key_usage::time_stamping}, .critical_ext_key_usage = true},
            tsa_key.public_key().to_pkix_der(), ca, ca_key));

        tsp::stamper stamper() const {
            return tsp::local_stamper(tsa, tsa_key, {.policy = "1.3.6.1.4.1.99999.1"});
        }

        esig::verify_options trust(esig::level require = esig::level::b_b) const {
            esig::verify_options o;
            o.chain.roots = x509::certificate_pool();
            o.chain.roots->add(ca);
            o.require = require;
            return o;
        }
    };

    const Pki& pki() {
        static const box<Pki> p(std::in_place);
        return *p;
    }

    // Unmanaged bytes a unit of input adds to a call's peak and to what it
    // allocates: the call on n and on 4n units, the first call not measured
    template<class Gen, class F>
    pair<double, double> unmanaged_per_unit(Gen gen, F f, size_t n) {
        auto measure = [&](size_t units) {
            const auto input = gen(units);
            f(input);
            own_new_probe::meter m;
            f(input);
            m.stop();
            return pair<double, double>(double(m.peak_bytes()), double(m.allocated_bytes()));
        };
        const auto a = measure(n), b = measure(4 * n);
        return {(b.first - a.first) / double(3 * n), (b.second - a.second) / double(3 * n)};
    }

    // A unit: a kilobyte of data
    std::string data_of(size_t units) {
        return std::string(units * 1024, 'd');
    }

    std::string document_of(size_t units) {
        std::string d = "<Faktura>";
        for (size_t i = 0; i < units; ++i) {
            d += "<Pozycja>" + std::string(1003, 'p') + "</Pozycja>";
        }
        return d + "</Faktura>";
    }
}

// A CAdES signature verified: the content copied out once (verified::content)
// and its digest; nothing else grows with it
TEST(Crypto_EsigMemory, CadesVerifyIsLinear) {
    const auto& p = pki();
    auto gen = [&](size_t n) { return *crypto::cades::sign(bytes(data_of(n)), p.signer, p.key); };
    auto f = [&](const vector<byte>& s) {
        auto v = crypto::cades::verify(s, p.trust());
        memory_linearity::keep(&v);
        EXPECT_TRUE(v) << message(v);
    };
    const auto [peak, allocated] = unmanaged_per_unit(gen, f, 64);
    // Release: 0 and 0 (the content, its digest and the SignedData read are managed)
    EXPECT_LE(peak, 64.0) << "unmanaged peak bytes a kilobyte";
    EXPECT_LE(allocated, 64.0) << "unmanaged bytes allocated a kilobyte";
    // Debug, managed: 2048 a kilobyte (the content read out of the SignedData, verified::content)
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.n = 64, .peak_per_unit = 2.5 * 1024, .allocated_per_unit = 2.5 * 1024,
                                                           .which = memory_linearity::memory::managed});
}

// A JAdES signature verified: the serialization's strings (the payload's
// base64url read), the payload decoded
TEST(Crypto_EsigMemory, JadesVerifyIsLinear) {
    const auto& p = pki();
    auto gen = [&](size_t n) { return *crypto::jades::sign(bytes(data_of(n)), p.signer, p.key); };
    auto f = [&](const string& s) {
        auto v = crypto::jades::verify(s, p.trust());
        memory_linearity::keep(&v);
        EXPECT_TRUE(v) << message(v);
    };
    const auto [peak, allocated] = unmanaged_per_unit(gen, f, 64);
    // Release: 0 and 0 (the payload's base64url a view of the input, the
    // signing input hashed in parts; the JSON read and the payload decoded are
    // managed). 4096 and 4096 a kilobyte before G1 of the re-review 4 of
    // c1-g13: the payload's base64url copied, the signing input built
    EXPECT_LE(peak, 64.0) << "unmanaged peak bytes a kilobyte";
    EXPECT_LE(allocated, 64.0) << "unmanaged bytes allocated a kilobyte";
    // Debug, managed: 2389 a kilobyte (the JSON read, the payload decoded)
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.n = 64, .peak_per_unit = 3.0 * 1024, .allocated_per_unit = 3.0 * 1024,
                                                           .which = memory_linearity::memory::managed});
}

// A XAdES signature verified: the document's tree, its canonical form for
// the Reference's digest
TEST(Crypto_EsigMemory, XadesVerifyIsLinear) {
    const auto& p = pki();
    auto gen = [&](size_t n) { return *crypto::xades::sign_enveloped(string(document_of(n)), p.signer, p.key); };
    auto f = [&](const string& s) {
        auto v = crypto::xades::verify(s, p.trust());
        memory_linearity::keep(&v);
        EXPECT_TRUE(v) << message(v);
    };
    const auto [peak, allocated] = unmanaged_per_unit(gen, f, 32);
    // Release: 1536 and 3088 a kilobyte of document: the canonical form of
    // the document for the Reference's digest (its growth's copies freed)
    EXPECT_LE(peak, 1024 * 2.0) << "unmanaged peak bytes a kilobyte";
    EXPECT_LE(allocated, 1024 * 4.0) << "unmanaged bytes allocated a kilobyte";
    // Debug, managed: 4781 a kilobyte (the document's tree, its strings, the canonical form)
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.n = 32, .peak_per_unit = 6.0 * 1024, .allocated_per_unit = 6.0 * 1024,
                                                           .which = memory_linearity::memory::managed});
}

// A time-stamp token read: its certificates (a unit: one more of them)
TEST(Crypto_EsigMemory, TspTokenParseIsLinear) {
    const auto& p = pki();
    auto gen = [&](size_t n) {
        x509::chain certs;
        for (size_t i = 0; i < n; ++i) {
            auto k = crypto::p256::private_key::generate();
            certs.push_back(value_of(x509::create_certificate({.common_name = "intermediate"}, k.public_key().to_pkix_der(), p.ca, p.ca_key)));
        }
        tsp::request req(bytes("data"), {.certificate = true});
        auto r = tsp::response::parse(value_of(tsp::respond(req.to_der(), p.tsa, p.tsa_key, {.policy = "1.3.6.1.4.1.99999.1", .certificates = certs})));
        auto raw = r->token()->raw();
        return vector<byte>(raw.data(), raw.data() + raw.size());
    };
    auto f = [&](const vector<byte>& der) {
        auto t = tsp::token::parse(der);
        memory_linearity::keep(&t);
        EXPECT_TRUE(t) << message(t);
    };
    const auto [peak, allocated] = unmanaged_per_unit(gen, f, 16);
    // Release: 0 and 0 (the token and its certificates are managed)
    EXPECT_LE(peak, 64.0) << "unmanaged peak bytes a certificate";
    EXPECT_LE(allocated, 64.0) << "unmanaged bytes allocated a certificate";
    // Debug, managed: 3548 a certificate of about 400 bytes (an x509::certificate read: its names,
    // extensions and key as fields)
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.n = 16, .peak_per_unit = 4096, .allocated_per_unit = 4096,
                                                           .which = memory_linearity::memory::managed});
}

// G1 of the re-review 4 of c1-g13: a general serialization (RFC 7515 §7.2.1)
// of n copies of one signature over one payload of 256 KiB (a unit: one more
// signature). The payload is kept once and the signing input hashed in parts,
// so a signature costs its own bytes, whatever the payload: each held its own
// copy of the payload's base64url before, and copied it again to check it
// (8 MiB, 64 signatures: 811 MB). extend refuses several signatures before it
// reads them (it copied the payload for each first)
TEST(Crypto_EsigMemory, JadesSignaturesShareThePayload) {
    const auto& p = pki();
    auto s = crypto::jades::sign(bytes(data_of(256)), p.signer, p.key);
    ASSERT_TRUE(s) << message(s);
    const std::string t(s->as_string_view());   // compact: protected.payload.signature
    const size_t a = t.find('.'), b = t.rfind('.');
    const std::string one = "{\"protected\":\"" + t.substr(0, a) + "\",\"signature\":\"" + t.substr(b + 1) + "\"}";
    const std::string payload = t.substr(a + 1, b - a - 1);
    auto gen = [&](size_t n) {
        std::string sigs;
        for (size_t i = 0; i < n; ++i) {
            sigs += (i ? "," : "") + one;
        }
        return string("{\"payload\":\"" + payload + "\",\"signatures\":[" + sigs + "]}");
    };
    auto verify = [&](const string& g) {
        auto v = crypto::jades::verify(g, p.trust());
        memory_linearity::keep(&v);
        EXPECT_TRUE(v) << message(v);
    };
    auto extend = [&](const string& g) {
        auto r = crypto::jades::extend(g, {.level = esig::level::b_t, .timestamps = p.stamper()});
        memory_linearity::keep(&r);
        EXPECT_EQ(code(r), crypto::errc::unsupported) << message(r);
    };
    const auto [peak, allocated] = unmanaged_per_unit(gen, verify, 4);
    // Release: 1311 and 2333 a signature (its protected header and value, as
    // strings; 361760 and 1084576 before, a payload of 341 KiB of base64url)
    EXPECT_LE(peak, 4096.0) << "unmanaged peak bytes a signature";
    EXPECT_LE(allocated, 4096.0) << "unmanaged bytes allocated a signature";
    const auto [extend_peak, extend_allocated] = unmanaged_per_unit(gen, extend, 4);
    // Release: 0 and 0 a signature (361440 and 362176 before)
    EXPECT_LE(extend_peak, 64.0) << "unmanaged peak bytes a signature (extend)";
    EXPECT_LE(extend_allocated, 64.0) << "unmanaged bytes allocated a signature (extend)";
    // Debug, managed: 10369 a signature (its header read, its x5c's
    // certificates, its chain and its report)
    EXPECT_MEMORY_LINEAR(gen, verify, memory_linearity::Options{.n = 4, .peak_per_unit = 16 * 1024, .allocated_per_unit = 16 * 1024,
                                                                .which = memory_linearity::memory::managed});
}

// What an etsiU element costs jades::extend: its own bytes. A B-T
// signature of n elements more ({"x":0}, a name the module does not read)
// raised to B-T is written again with each element once; the array was
// made again for each element before (json::push_back: the whole array
// copied, quadratic garbage; review F2 of fix-jose-sigs)
TEST(Crypto_EsigMemory, JadesExtendElementsCostTheirBytes) {
    const auto& p = pki();
    const esig::sign_options o{.level = esig::level::b_t, .timestamps = p.stamper()};
    auto s = crypto::jades::sign(bytes("x"), p.signer, p.key, o);
    ASSERT_TRUE(s) << message(s);
    const std::string base(s->as_string_view()), at = "\"etsiU\":[";
    const size_t where = base.find(at);
    ASSERT_NE(where, std::string::npos) << base;
    const std::string x = "\"" + std::string(encoding::base64::raw_url.encode(bytes("{\"x\":0}")).as_string_view()) + "\",";
    auto gen = [&](size_t n) {
        std::string t = base.substr(0, where + at.size());
        for (size_t i = 0; i < n; ++i) {
            t += x;
        }
        return string(t + base.substr(where + at.size()));
    };
    // on this thread (an executor it runs): the meter counts the thread it
    // was made on, and jades::extend runs its task on a worker
    async::executor here;
    auto f = [&](const string& g) {
        auto r = here.run(crypto::jades::async_extend(g, o));
        memory_linearity::keep(&r);
        EXPECT_TRUE(r) << message(r);
    };
    const auto [peak, allocated] = unmanaged_per_unit(gen, f, 1000);
    // Release: 0 and 32 an element (the elements' base64url kept as std::string
    // while the signature is raised)
    EXPECT_LE(peak, 128.0) << "unmanaged peak bytes an element";
    EXPECT_LE(allocated, 128.0) << "unmanaged bytes allocated an element";
    // Debug, managed: 335.5 and 335.5 an element (the JSON read, the
    // element's string kept and its place in the array written, the
    // output); 86375 and 86375 before at 500 vs 2000 elements, growth x18.3
    // (the array made again for each element)
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.n = 500, .peak_per_unit = 512, .allocated_per_unit = 512,
                                                           .which = memory_linearity::memory::managed});
}

// What an input declares beyond the bounds is refused, not walked: a
// general JAdES serialization of 65 signatures (errc::unsupported), a SignedInfo of 17
// References; 65 arcTst or xades141:ArchiveTimeStamp are not checked one by
// one (B-LTA not reached, no archive time-stamp in the report)
TEST(Crypto_EsigMemory, DeclaredCountsBounded) {
    const auto& p = pki();
    // JAdES: 65 signatures
    {
        auto s = crypto::jades::sign(bytes("x"), p.signer, p.key);
        const std::string t(s->as_string_view());
        const size_t a = t.find('.'), b = t.rfind('.');
        std::string sigs;
        for (int i = 0; i < 65; ++i) {
            sigs += std::string(i ? "," : "") + "{\"protected\":\"" + t.substr(0, a) + "\",\"signature\":\"" + t.substr(b + 1) + "\"}";
        }
        const std::string general = "{\"payload\":\"" + t.substr(a + 1, b - a - 1) + "\",\"signatures\":[" + sigs + "]}";
        // more than the module reads: errc::unsupported, as jose::jws::parse
        // has it (errc::malformed before fix-jose-sigs), for verify and extend
        EXPECT_EQ(code(crypto::jades::verify(string(general), p.trust())), crypto::errc::unsupported);
        EXPECT_EQ(code(crypto::jades::extend(string(general), {.level = esig::level::b_t, .timestamps = p.stamper()})), crypto::errc::unsupported);
    }
    // JAdES: 65 arcTst — the archive time-stamps not checked, B-LTA not reached
    {
        auto s = crypto::jades::sign(bytes("x"), p.signer, p.key, {.level = esig::level::b_t, .timestamps = p.stamper()});
        auto root = encoding::json::parse(*s);
        auto etsiu = (*root)["header"]["etsiU"];
        const auto tst = encoding::base64::raw_url.decode(etsiu[0].as_string());
        const std::string arc = std::string(reinterpret_cast<const char*>(tst->data()), tst->size());
        const std::string arc_element(encoding::base64::raw_url.encode(bytes("{\"arcTst\"" + arc.substr(arc.find(':')))).as_string_view());
        for (int i = 0; i < 65; ++i) {
            etsiu = etsiu.push_back(encoding::json(string(arc_element)));
        }
        const auto more = root->set("header", encoding::json::object({{"etsiU", etsiu}}));
        auto v = crypto::jades::verify(more.to_string(), p.trust());
        ASSERT_TRUE(v) << message(v);
        EXPECT_EQ(v->signatures[0].level, esig::level::b_t);
        EXPECT_EQ(v->signatures[0].timestamps.size(), 1u) << "the signature time-stamp alone: no archive one checked";
    }
    // XAdES: 17 References
    {
        auto s = crypto::xades::sign_enveloped(string(document_of(1)), p.signer, p.key);
        std::string t(s->as_string_view());
        const size_t a = t.find("<ds:Reference "), b = t.find("</ds:Reference>") + 15;
        const std::string ref = t.substr(a, b - a);
        std::string many;
        for (int i = 0; i < 16; ++i) {
            many += ref;
        }
        t.insert(a, many);
        auto v = crypto::xades::verify(string(t), p.trust());
        EXPECT_EQ(code(v), crypto::errc::unsupported);
        EXPECT_NE(message(v).find("more than 16 References"), std::string::npos) << message(v);
    }
    // XAdES: 65 ArchiveTimeStamps
    {
        auto s = crypto::xades::sign_enveloped(string(document_of(1)), p.signer, p.key, {.level = esig::level::b_t, .timestamps = p.stamper()});
        std::string t(s->as_string_view());
        const size_t a = t.find("<xades:SignatureTimeStamp"), b = t.find("</xades:SignatureTimeStamp>") + 27;
        std::string arc = t.substr(a, b - a);
        arc.replace(0, 25, "<xades141:ArchiveTimeStamp xmlns:xades141=\"http://uri.etsi.org/01903/v1.4.1#\"");
        arc.replace(arc.size() - 27, 27, "</xades141:ArchiveTimeStamp>");
        std::string many;
        for (int i = 0; i < 65; ++i) {
            many += arc;
        }
        t.insert(b, many);
        auto v = crypto::xades::verify(string(t), p.trust());
        ASSERT_TRUE(v) << message(v);
        EXPECT_EQ(v->signatures[0].level, esig::level::b_t);
        EXPECT_EQ(v->signatures[0].timestamps.size(), 1u) << "the signature time-stamp alone: no archive one checked";
    }
}

// Deep input on a thread of 128 KB of stack (DESIGN 545): a document of
// elements 500 deep signed, verified and raised (XAdES); a JSON of arrays
// 500 deep and DER of 5000 nested SEQUENCEs refused (JAdES, CAdES). No
// recursion on the input: each ends with a result or an error
TEST(Crypto_EsigMemory, DeepInputOnASmallStack) {
    const auto& p = pki();
    std::string deep;
    for (int i = 0; i < 500; ++i) {
        deep += "<a>";
    }
    deep += "x";
    for (int i = 0; i < 500; ++i) {
        deep += "</a>";
    }
    std::string json_deep(500, '[');
    json_deep += std::string(500, ']');
    std::vector<byte> der;
    for (int i = 0; i < 5000; ++i) {
        der.push_back(byte{0x30});
        der.push_back(byte{0x80});
    }
    for (int i = 0; i < 5000; ++i) {
        der.push_back(byte{0});
        der.push_back(byte{0});
    }
    const auto stamper = p.stamper();
    small_stack::on_stack([&] {
        auto s = crypto::xades::sign_enveloped(string(deep), p.signer, p.key);
        ASSERT_TRUE(s) << message(s);
        auto v = crypto::xades::verify(*s, p.trust());
        EXPECT_TRUE(v) << message(v);
        auto t = crypto::xades::extend(*s, {.level = esig::level::b_t, .timestamps = stamper});
        EXPECT_TRUE(t) << message(t);
        EXPECT_FALSE(crypto::jades::verify(string(json_deep), p.trust()));
        EXPECT_FALSE(crypto::cades::verify(span<const byte>(der.data(), der.size()), p.trust()));
    }, 128 * 1024 * small_stack::SanitizerFactor);
}
