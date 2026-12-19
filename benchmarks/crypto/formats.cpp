//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The message formats of the crypto module over a content of `length`
// bytes (1024 by default): S/MIME, COSE_Sign1, age and a pool read from a
// PEM file, one case a run, the keys and the inputs made before the clock
// starts. Prints one line with ns/op. The A/B of the package that writes
// their messages in one pass (the memory survey's K1, K3, K4, K5): the
// time of each, besides the memory the tests count.
//
//   formats <case> sgcl [length]
//
//   smime_sign, smime_verify, smime_encrypt, smime_decrypt
//       an entity of the length (CRLF lines) to a P-256 certificate of its
//       own: multipart/signed, application/pkcs7-mime (AES-256-GCM)
//   cms_verify, cms_verify_span
//       CMS SignedData (attached) of a content of the length, P-256, read
//       from a vector where it lies, or from a span the verification copies
//       once first (DESIGN 826)
//   cose_sign1, cose_verify1
//       COSE_Sign1 of a payload of the length, ES256
//   age_decrypt
//       a file of the length to one X25519 recipient decrypted, its header
//       grown by `length / 6` grease stanzas the identity skips
//   pool_from_file
//       certificate_pool::from_file of a PEM bundle of `length / 600`
//       self-signed P-256 certificates (64 at least)
//   openpgp_encrypt, openpgp_decrypt
//       a message of the length to a v6 Curve25519 key of its own (binary,
//       AES-256 OCB), the length 1 MiB and 8 MiB as the A/B of DESIGN 1035
//       measured it; the reference gpg 2.4 and sq 1.4 on the same files,
//       outside the program (their process start counted)
//
// About two seconds a run after a quarter of a second thrown away.
#include <benchmarks/common.h>
#include <sgcl/crypto.h>
#include <sgcl/crypto/smime.h>
#include <sgcl/encoding/pem.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <unistd.h>

namespace {
    using namespace sgcl;
    namespace crypto = sgcl::crypto;
    namespace x509 = sgcl::crypto::x509;

    volatile uint64_t sink;

    template<class F>
    void measure(const char* what, size_t length, F&& f) {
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
        std::printf("formats %s length=%zu ns/op=%.1f wall=%.2fs\n", what, length, wall * 1e9 / double(calls), wall);
    }

    span<const byte> view(const std::string& s) {
        return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
    }

    x509::certificate leaf(const crypto::p256::private_key& key, const std::string& name) {
        x509::certificate_template t;
        t.common_name = string(name);
        t.ext_key_usages = {x509::ext_key_usage::email_protection};
        t.key_usage = x509::key_usage(uint16_t(x509::key_usage::digital_signature) | uint16_t(x509::key_usage::key_agreement));
        return x509::create_certificate(t, key).value();
    }

    std::string entity(size_t n) {
        std::string e = "Content-Type: text/plain\r\n\r\n";
        while (e.size() + 64 <= n) {
            e.append(62, 'e');
            e += "\r\n";
        }
        return e;
    }
}

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: formats <case> sgcl [length]\n");
        return 2;
    }
    const std::string what = argv[1];
    const size_t length = argc > 3 ? size_t(std::strtoull(argv[3], nullptr, 10)) : 1024;
    const auto key = crypto::p256::private_key::generate();
    if (what.rfind("smime_", 0) == 0) {
        const x509::certificate cert = leaf(key, "bench");
        x509::chain to;
        to.push_back(cert);
        x509::certificate_pool roots;
        roots.add(cert);
        crypto::cms::verify_options vo;
        vo.chain.roots = roots;
        const std::string e = entity(length);
        if (what == "smime_sign") {
            measure(what.c_str(), length, [&] { return crypto::smime::sign(view(e), cert, key).value().size(); });
        } else if (what == "smime_verify") {
            const auto m = crypto::smime::sign(view(e), cert, key).value();
            measure(what.c_str(), length, [&] { return crypto::smime::verify(m, vo)->content.size(); });
        } else if (what == "smime_encrypt") {
            measure(what.c_str(), length, [&] { return crypto::smime::encrypt(view(e), to).size(); });
        } else if (what == "smime_decrypt") {
            const auto m = crypto::smime::encrypt(view(e), to);
            measure(what.c_str(), length, [&] { return crypto::smime::decrypt(m, cert, key)->size(); });
        } else {
            std::fprintf(stderr, "formats: unknown case %s\n", what.c_str());
            return 2;
        }
        return 0;
    }
    if (what == "cms_verify" || what == "cms_verify_span") {
        const x509::certificate cert = leaf(key, "bench");
        x509::certificate_pool roots;
        roots.add(cert);
        crypto::cms::verify_options vo;
        vo.chain.roots = roots;
        const std::string content(length, 'c');
        const sgcl::vector<sgcl::byte> der = crypto::cms::sign(view(content), cert, key).value();
        if (!crypto::cms::verify(der, vo)) {
            std::fprintf(stderr, "formats: the SignedData does not verify\n");
            return 1;
        }
        if (what == "cms_verify") {
            measure(what.c_str(), length, [&] { return crypto::cms::verify(der, vo)->content.size(); });
        } else {
            const sgcl::span<const sgcl::byte> bytes(der.data(), der.size());
            measure(what.c_str(), length, [&] { return crypto::cms::verify(bytes, vo)->content.size(); });
        }
        return 0;
    }
    if (what == "cose_sign1" || what == "cose_verify1") {
        const std::string payload(length, 'p');
        if (what == "cose_sign1") {
            measure(what.c_str(), length, [&] { return crypto::cose::sign1(view(payload), key).size(); });
        } else {
            const crypto::cose::key k(key.public_key());
            const auto m = crypto::cose::sign1(view(payload), key);
            measure(what.c_str(), length, [&] { return crypto::cose::verify_sign1(m, k)->size(); });
        }
        return 0;
    }
    if (what == "age_decrypt") {
        const auto id = crypto::age::identity::generate();
        const std::string plain(length, 'a');
        const auto file = crypto::age::encrypt(view(plain), id.to_recipient());
        // the header's stanzas: grease of 6 bytes each ("-> g\n\n") before the recipient's
        const std::string f(reinterpret_cast<const char*>(file.data()), file.size());
        const size_t first = f.find('\n') + 1;
        std::string grown = f.substr(0, first);
        for (size_t i = 0; i < length / 6; ++i) {
            grown += "-> g\n\n";
        }
        grown += f.substr(first);
        // the MAC covers the header: the grown file fails at the MAC, after every stanza was read and tried
        measure(what.c_str(), length, [&] { return uint64_t(crypto::age::decrypt(view(grown), id).has_value()); });
        return 0;
    }
    if (what == "openpgp_encrypt" || what == "openpgp_decrypt") {
        auto k = crypto::openpgp::secret_key::generate({.user_ids = {string("Bench <bench@example.org>")}});
        vector<crypto::openpgp::certificate> to;
        to.push_back(k.public_certificate());
        vector<crypto::openpgp::secret_key> keys;
        keys.push_back(k.clone());
        const std::string plain(length, 'p');
        if (what == "openpgp_encrypt") {
            measure(what.c_str(), length, [&] { return crypto::openpgp::encrypt(view(plain), to, {.armor = false})->size(); });
        } else {
            const auto m = *crypto::openpgp::encrypt(view(plain), to, {.armor = false});
            measure(what.c_str(), length, [&] { return crypto::openpgp::decrypt(m, keys)->data.size(); });
        }
        return 0;
    }
    if (what == "pool_from_file") {
        const size_t certs = length / 600 < 64 ? 64 : length / 600;
        std::string pem;
        for (size_t i = 0; i < certs; ++i) {
            const x509::certificate c = leaf(key, "bench-" + std::to_string(i));
            const slice<const byte> raw = c.raw();
            pem += std::string(encoding::pem(string("CERTIFICATE"), vector<byte>(raw.begin(), raw.end())).to_string().as_string_view());
        }
        const std::string path = (std::filesystem::temp_directory_path() / ("sgcl-bench-pool-" + std::to_string(::getpid()) + ".pem")).string();
        std::ofstream(path, std::ios::binary) << pem;
        const string p(path);
        measure(what.c_str(), pem.size(), [&] { return crypto::x509::certificate_pool::from_file(p)->size(); });
        std::error_code ec;
        std::filesystem::remove(path, ec);
        return 0;
    }
    std::fprintf(stderr, "formats: unknown case %s\n", what.c_str());
    return 2;
}
