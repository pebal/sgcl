//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The advanced signatures and what they stand on (cades.h, jades.h, xades.h,
// tsp.h, pkcs8.h): one case a run, the keys and certificates (a CA, a P-256
// signer, a TSA) made before the clock starts. Prints one line with ns/op.
// Go's standard library has none of them; the reference of CAdES and of the
// time-stamps is OpenSSL 3.6 (CMS_sign/CMS_verify with the same attributes,
// TS_RESP_create_response/TS_RESP_verify_token, PEM_read_bio_PrivateKey) in a
// program of its own outside the tree; XAdES and JAdES have no reference on
// the machine and are measured alone.
//
//   esig <case> sgcl
//
//   cades_sign, cades_verify          B-B over 1 MiB, attached
//   cades_sign_t                      B-T over 1 KB, the TSA in the program
//   jades_sign, jades_verify          B-B compact over 1 KB of JSON
//   jades_extend_t                    a B-T of that raised to B-T (its sigTst kept: parsed and written again)
//   jades_extend_lt                   a B-T of that raised to B-LT (anyValData of the CA and the TSA)
//   xades_sign, xades_verify          B-B enveloped over a 1 KB document
//   tsp_respond, tsp_verify           a response to a SHA-256 request; its token verified
//   pkcs8_encrypt, pkcs8_decrypt      a P-256 key sealed (PBKDF2-HMAC-SHA-256 of
//                                     2048 iterations, AES-256-CBC) and opened
//   cades_sign_t_p12                  cades_sign_t with the signer's key of a pkcs12
//                                     file (its signing_key: each use a use of the file's key)
//   x509_create_p12                   a leaf certificate issued by the CA's key of a
//                                     pkcs12 file (x509::create_certificate)
//
// About two seconds a run after a quarter of a second thrown away.
#include <benchmarks/common.h>
#include <sgcl/crypto/cades.h>
#include <sgcl/crypto/jades.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/pkcs12.h>
#include <sgcl/crypto/pkcs8.h>
#include <sgcl/crypto/tsp.h>
#include <sgcl/crypto/xades.h>

#include <cstdint>
#include <cstdio>
#include <string>

namespace {
    using namespace sgcl;
    namespace x509 = sgcl::crypto::x509;
    namespace esig = sgcl::crypto::esig;
    namespace tsp = sgcl::crypto::tsp;

    volatile uint64_t sink;

    template<class F>
    void measure(const char* what, F&& f) {
        auto run_for = [&](double seconds) {
            uint64_t calls = 0, acc = 0;
            auto t0 = bench::Clock::now();
            double wall = 0;
            do {
                acc += f();
                ++calls;
                wall = bench::seconds_since(t0);
            } while (wall < seconds);
            sink = acc;
            return std::pair<uint64_t, double>(calls, wall);
        };
        run_for(0.25);
        auto [calls, wall] = run_for(2.0);
        std::printf("esig %s ns/op=%.1f wall=%.2fs\n", what, wall * 1e9 / double(calls), wall);
    }

    span<const byte> bytes(const std::string& s) {
        return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
    }
}

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: esig <case> sgcl\n");
        return 2;
    }
    const std::string what = argv[1];
    auto ca_key = crypto::p256::private_key::generate();
    auto ca = x509::create_certificate({.common_name = "bench CA", .is_ca = true}, ca_key).value();
    auto key = crypto::p256::private_key::generate();
    auto signer = x509::create_certificate({.common_name = "bench signer"}, key.public_key().to_pkix_der(), ca, ca_key).value();
    auto tsa_key = crypto::p256::private_key::generate();
    auto tsa = x509::create_certificate(
        {.common_name = "bench TSA", .ext_key_usages = {x509::ext_key_usage::time_stamping}, .critical_ext_key_usage = true},
        tsa_key.public_key().to_pkix_der(), ca, ca_key).value();
    esig::verify_options vo;
    vo.chain.roots = x509::certificate_pool();
    vo.chain.roots->add(ca);
    const std::string mib(1 << 20, 'd'), kb(1024, 'd');
    std::string json = "{\"data\":\"" + std::string(1000, 'd') + "\"}";
    std::string doc = "<Faktura><Dane>" + std::string(1000, 'd') + "</Dane></Faktura>";
    if (what == "cades_sign") {
        measure("cades_sign", [&] { return crypto::cades::sign(bytes(mib), signer, key)->size(); });
    } else if (what == "cades_verify") {
        auto s = crypto::cades::sign(bytes(mib), signer, key);
        measure("cades_verify", [&] { return crypto::cades::verify(*s, vo)->content.size(); });
    } else if (what == "cades_sign_t") {
        esig::sign_options o{.level = esig::level::b_t, .timestamps = tsp::local_stamper(tsa, tsa_key, {.policy = "1.3.6.1.4.1.99999.1"})};
        measure("cades_sign_t", [&] { return crypto::cades::sign(bytes(kb), signer, key, o)->size(); });
    } else if (what == "jades_sign") {
        measure("jades_sign", [&] { return crypto::jades::sign(bytes(json), signer, key)->size(); });
    } else if (what == "jades_verify") {
        auto s = crypto::jades::sign(bytes(json), signer, key);
        measure("jades_verify", [&] { return crypto::jades::verify(*s, vo)->payload.size(); });
    } else if (what == "jades_extend_t" || what == "jades_extend_lt") {
        esig::sign_options o{.level = esig::level::b_t, .timestamps = tsp::local_stamper(tsa, tsa_key, {.policy = "1.3.6.1.4.1.99999.1"}),
                             .certificates = {ca}};
        auto s = crypto::jades::sign(bytes(json), signer, key, o);
        if (what == "jades_extend_lt") {
            o.level = esig::level::b_lt;
        }
        measure(what.c_str(), [&] { return crypto::jades::extend(*s, o)->size(); });
    } else if (what == "xades_sign") {
        measure("xades_sign", [&] { return crypto::xades::sign_enveloped(string(doc), signer, key)->size(); });
    } else if (what == "xades_verify") {
        auto s = crypto::xades::sign_enveloped(string(doc), signer, key);
        measure("xades_verify", [&] { return crypto::xades::verify(*s, vo)->references.size(); });
    } else if (what == "tsp_respond") {
        auto req = tsp::request(bytes(kb)).to_der();
        measure("tsp_respond", [&] { return tsp::respond(req, tsa, tsa_key, {.policy = "1.3.6.1.4.1.99999.1"}).value().size(); });
    } else if (what == "tsp_verify") {
        tsp::request req(bytes(kb));
        auto token = tsp::response::parse(tsp::respond(req.to_der(), tsa, tsa_key, {.policy = "1.3.6.1.4.1.99999.1"}).value())->token();
        tsp::verify_options to;
        to.chain.roots = vo.chain.roots;
        measure("tsp_verify", [&] { return size_t(token->verify(bytes(kb), to).has_value()); });
    } else if (what == "cades_sign_t_p12" || what == "x509_create_p12") {
        const bool cades = what == "cades_sign_t_p12";
        x509::chain chain;
        chain.push_back(cades ? signer : ca);
        const std::string password = "pw";
        const auto file = crypto::pkcs12::encode(cades ? x509::signing_key(key) : x509::signing_key(ca_key), chain, bytes(password));
        const auto p12 = *crypto::pkcs12::parse(file, bytes(password));
        const x509::signing_key from_file = p12.signing_key();
        if (cades) {
            esig::sign_options o{.level = esig::level::b_t, .timestamps = tsp::local_stamper(tsa, tsa_key, {.policy = "1.3.6.1.4.1.99999.1"})};
            measure("cades_sign_t_p12", [&] { return crypto::cades::sign(bytes(kb), signer, from_file, o)->size(); });
        } else {
            const auto leaf_key = crypto::p256::private_key::generate().public_key().to_pkix_der();
            measure("x509_create_p12", [&] { return x509::create_certificate({.common_name = "bench leaf"}, leaf_key, ca, from_file).value().raw().size(); });
        }
    } else if (what == "pkcs8_encrypt" || what == "pkcs8_decrypt") {
        const auto pki = key.to_pkcs8_der();
        const std::string password = "correct horse battery staple";
        crypto::pkcs8::options o{.iterations = 2048};
        if (what == "pkcs8_encrypt") {
            measure("pkcs8_encrypt", [&] { return crypto::pkcs8::encrypt(pki, bytes(password), o).size(); });
        } else {
            auto sealed = crypto::pkcs8::encrypt(pki, bytes(password), o);
            measure("pkcs8_decrypt", [&] { return crypto::pkcs8::decrypt(sealed, bytes(password), o)->size(); });
        }
    } else {
        std::fprintf(stderr, "esig: unknown case %s\n", what.c_str());
        return 2;
    }
    return 0;
}
