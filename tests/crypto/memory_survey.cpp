//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The memory survey, part 2 (DESIGN 558): the crypto suspicions of part 1
// (.agent/handoff/audit/reports/memory-survey-part1.md, K1-K6, written
// C1-C6 in its appendix under group E), each a test that shows the cost on
// today's code and states, derived in its comment, the bound the fixed code
// must meet. Disabled until the fix; each prints its numbers on one line
// ("memory-survey <ID>: ..."). This program has an operator new of its own
// (secret_bytes.cpp), so memory_meter counts no unmanaged memory here: the
// unmanaged bytes are own_new_probe's (this thread's plain operator new,
// tests/common/own_new_probe.h; std::string and std::vector allocate
// through it), the managed ones memory_meter's (this thread's, Debug only).
// The keys and certificates are made here (P-256), no OpenSSL run.
#include <tests/expected_access.h>
#include <tests/common/memory_meter.h>
#include <tests/common/own_new_probe.h>
#include <tests/types.h>
#include <tests/common/temp_dir.h>

#include <sgcl/crypto.h>
#include <sgcl/crypto/smime.h>
#if !defined(_WIN32)
#include <src/crypto/detail/dbus.h>
#include <sgcl/encoding/pem.h>
#endif

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>

#if !defined(_WIN32)
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace {
    namespace crypto = sgcl::crypto;
    namespace cms = sgcl::crypto::cms;
    namespace smime = sgcl::crypto::smime;
    namespace x509 = sgcl::crypto::x509;
    namespace jose = sgcl::crypto::jose;
    namespace cose = sgcl::crypto::cose;
    namespace age = sgcl::crypto::age;
    using sgcl::byte;
    using sgcl::slice;
    using sgcl::string;
    using sgcl::vector;

    span<const byte> survey_bytes(const std::string& s) {
        return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
    }

    // n bytes of content
    std::string survey_content(size_t n) {
        return std::string(n, 'c');
    }

    // A MIME entity of about n bytes, its lines ended by CRLF (the
    // canonical form: nothing for smime's canonical() to change)
    std::string survey_entity(size_t n) {
        std::string e = "Content-Type: text/plain\r\n\r\n";
        e.reserve(n + 64);
        while (e.size() + 64 <= n) {
            e.append(62, 'e');
            e += "\r\n";
        }
        return e;
    }

    // A certificate of S/MIME for the key, self-signed: a signer and a
    // recipient of ECDH (as tests/crypto/cms.cpp makes its leaf)
    x509::certificate survey_leaf(const crypto::p256::private_key& key) {
        x509::certificate_template t;
        t.common_name = "survey";
        t.ext_key_usages = {x509::ext_key_usage::email_protection};
        t.key_usage = x509::key_usage(uint16_t(x509::key_usage::digital_signature) | uint16_t(x509::key_usage::key_agreement));
        return value_of(x509::create_certificate(t, key));
    }

    // What a call costs: the managed bytes it allocated on this thread
    // (Debug; 0 in Release), and this thread's operator new, the most held
    // at once and the bytes allocated in all
    struct SurveyCost {
        size_t managed = SIZE_MAX;
        size_t unmanaged_peak = SIZE_MAX;
        size_t unmanaged_allocated = SIZE_MAX;
    };

    SurveyCost survey_least(const SurveyCost& a, const SurveyCost& b) {
        return {std::min(a.managed, b.managed), std::min(a.unmanaged_peak, b.unmanaged_peak), std::min(a.unmanaged_allocated, b.unmanaged_allocated)};
    }

    // f on a fresh gen(n), measured; the result kept until both meters stopped
    template<class Gen, class F>
    SurveyCost survey_once(Gen& gen, F& f, size_t n) {
        auto input = gen(n);
        SurveyCost c;
        {
            memory_meter m;
            own_new_probe::meter u;
            auto r = f(input);
            memory_linearity::keep(&r);
            u.stop();
            m.stop();
            c.managed = m.managed().allocated_bytes;
            c.unmanaged_peak = u.peak_bytes();
            c.unmanaged_allocated = u.allocated_bytes();
        }
        memory_linearity::keep(&input);
        return c;
    }

    // As EXPECT_MEMORY_LINEAR measures (memory_meter.h): f at n and at 4n,
    // the least of three each after one call not counted, and what one
    // more unit costs, (B(4n) - B(n)) / 3n. The managed bytes are counted
    // whole in the peak (managed memory is freed only by a collection: what
    // a call allocated is its footprint)
    struct SurveyLinear {
        size_t n = 0;
        SurveyCost at_n, at_kn;
        double managed = 0, unmanaged_peak = 0, unmanaged_allocated = 0;

        double peak() const {
            return managed + unmanaged_peak;
        }

        double allocated() const {
            return managed + unmanaged_allocated;
        }
    };

    template<class Gen, class F>
    SurveyLinear survey_linear(Gen gen, F f, size_t n) {
        survey_once(gen, f, n);   // what a process makes once
        SurveyLinear r;
        r.n = n;
        for (int i = 0; i < 3; ++i) {
            r.at_n = survey_least(r.at_n, survey_once(gen, f, n));
            r.at_kn = survey_least(r.at_kn, survey_once(gen, f, 4 * n));
        }
        auto per = [&](size_t a, size_t b) {
            return b > a ? double(b - a) / double(3 * n) : 0.0;
        };
        r.managed = per(r.at_n.managed, r.at_kn.managed);
        r.unmanaged_peak = per(r.at_n.unmanaged_peak, r.at_kn.unmanaged_peak);
        r.unmanaged_allocated = per(r.at_n.unmanaged_allocated, r.at_kn.unmanaged_allocated);
        return r;
    }

    void survey_print(const char* id, const char* what, const SurveyLinear& r, double unit = 1) {
        std::printf("memory-survey %s: %s n=%zu managed=%zu unmanaged_peak=%zu unmanaged_allocated=%zu; at 4n: managed=%zu unmanaged_peak=%zu "
                    "unmanaged_allocated=%zu; per unit: managed=%.3f unmanaged_peak=%.3f unmanaged_allocated=%.3f peak=%.3f allocated=%.3f%s\n",
                    id, what, r.n, r.at_n.managed, r.at_n.unmanaged_peak, r.at_n.unmanaged_allocated, r.at_kn.managed, r.at_kn.unmanaged_peak,
                    r.at_kn.unmanaged_allocated, r.managed / unit, r.unmanaged_peak / unit, r.unmanaged_allocated / unit, r.peak() / unit,
                    r.allocated() / unit, memory_meter::managed_counted ? "" : " (managed not counted in Release)");
    }
}

// CMS and S/MIME (crypto/cms.h, crypto/smime.h): the content copied at
// every level of the DER built around it (octet_string, implicit_tag, the
// sequences, explicit_tag, bytes(), the final vector: the asn1 builders copy
// their children) and by every text step of S/MIME (canonical always
// copies, base64_body's clean and its copy, base64_lines' pieces, bytes_of,
// decrypt's whole message `m`). Today (estimate): cms::encrypt and sign 5-6
// B a content byte, smime::encrypt and decrypt 6-10. The fix (part 1): a
// length-first DER writer (the content written once into the final
// vector), canonical returning its input when no bare LF is there, the
// MIME text and its base64 written into one vector, decrypt reading the
// entity over its input. Then a content byte costs, besides what does not
// grow with it:
//   - cms::encrypt (AES-GCM): the sealed vector of seal() and the output: 2;
//   - value_of(cms::sign (attached)): the output (the digest streams): 1;
//   - smime::encrypt: cms::encrypt's 2 and the base64 text with its CRLF
//     every 64 characters (4/3 x 66/64 = 1.375): 3.375;
//   - smime::decrypt: the body cleaned of its line ends (1.333), the DER
//     decoded (1) and the plaintext (1, with K2's detached open): 3.333.
// The bounds with room for the headers' and the size classes' rounding:
// 2.25, 1.25, 3.5 and 3.5 B of peak (managed allocated and unmanaged peak
// summed) a content byte. Unsure: whether the fix keeps seal()'s vector
// apart from the output (counted here). Measured: Debug only (managed).
// memory survey K1: measured cms encrypt 8, sign 7, smime encrypt 15.3, decrypt 7.2 B per content byte (Debug, both kinds) on 675b0e0e2;
// after the fix (close-crypto, 2026-10-14): 1, 1, 2.33, 2.0. Seal()'s vector is gone: the content is sealed into its place
TEST(CryptoMemorySurvey, K1_CmsAndSmimeCopyTheContentAtEveryLevel) {
    constexpr size_t N = 64 * 1024;
    const auto key = crypto::p256::private_key::generate();
    const x509::certificate leaf = survey_leaf(key);
    x509::chain to;
    to.push_back(leaf);
    {
        const std::string e = survey_entity(4096);
        auto sealed = smime::encrypt(survey_bytes(e), to);
        auto back = smime::decrypt(sealed, leaf, key);
        ASSERT_TRUE(back) << std::string(back.error().message().as_string_view());
        ASSERT_EQ(back->size(), e.size());
    }
    const auto enc = survey_linear(survey_content, [&](const std::string& c) {
        return cms::encrypt(survey_bytes(c), to, {.cipher = cms::content_cipher::aes256_gcm});
    }, N);
    const auto sig = survey_linear(survey_content, [&](const std::string& c) {
        return value_of(cms::sign(survey_bytes(c), leaf, key));
    }, N);
    const auto senc = survey_linear(survey_entity, [&](const std::string& e) {
        return smime::encrypt(survey_bytes(e), to);
    }, N);
    const auto sdec = survey_linear([&](size_t n) {
        const std::string e = survey_entity(n);
        return smime::encrypt(survey_bytes(e), to);
    }, [&](const vector<byte>& message) {
        return smime::decrypt(message, leaf, key);
    }, N);
    survey_print("K1", "cms::encrypt", enc);
    survey_print("K1", "cms::sign", sig);
    survey_print("K1", "smime::encrypt", senc);
    survey_print("K1", "smime::decrypt", sdec);
    if (!memory_meter::managed_counted) {
        GTEST_SKIP() << "the copies are managed memory, counted in Debug builds only";
    }
    // the fixed code's own (the result alone for cms; the ContentInfo and
    // the message's 4/3 x 66/64 for smime::encrypt; the DER and the entity
    // for smime::decrypt), with room for the headers
    EXPECT_LE(enc.peak(), 1.25);
    EXPECT_LE(sig.peak(), 1.25);
    EXPECT_LE(senc.peak(), 2.6);
    EXPECT_LE(sdec.peak(), 2.25);
}

// AEAD open without a detached tag (crypto/cms.h, decrypt's
// AuthEnvelopedData; crypto/jose.h, jwe_open): the ciphertext copied whole
// into `sealed` to append the 16-byte tag (in CMS by push_back after an
// exact copy, which reallocates it to twice its size), then opened into
// the plaintext. Today (estimate): CMS 4 B a content byte (sealed, its
// reallocation, the plaintext; the parse holds views of the input), JWE 3
// (the ciphertext decoded from base64url, sealed, the plaintext). The fix
// (part 1): a detail detached open (gcm_open with the input, its length and
// the tag), writing into the output vector: CMS then allocates the
// plaintext (1), JWE the decoded ciphertext and the plaintext (2); the
// bounds 1.25 and 2.25 B of peak a content byte, room for the headers.
// Measured: Debug only (managed).
// memory survey K2: measured cms AuthEnvelopedData 2, JWE 3 B per ciphertext byte allocated on 675b0e0e2; after the fix
// (close-crypto, 2026-10-14): 1 and 2
TEST(CryptoMemorySurvey, K2_AeadOpenCopiesTheCiphertextForItsTag) {
    constexpr size_t N = 64 * 1024;
    const auto key = crypto::p256::private_key::generate();
    const x509::certificate leaf = survey_leaf(key);
    x509::chain to;
    to.push_back(leaf);
    const auto dir_key = jose::jwk::symmetric(crypto::random::secret(32), {.alg = jose::algorithm::dir});
    {
        const std::string c = survey_content(4096);
        ASSERT_TRUE(cms::decrypt(cms::encrypt(survey_bytes(c), to, {.cipher = cms::content_cipher::aes256_gcm}), leaf, key));
        ASSERT_TRUE(jose::jwe::decrypt(jose::jwe::encrypt(survey_bytes(c), dir_key), dir_key));
    }
    const auto cms_open = survey_linear([&](size_t n) {
        const std::string c = survey_content(n);
        return cms::encrypt(survey_bytes(c), to, {.cipher = cms::content_cipher::aes256_gcm});
    }, [&](const vector<byte>& env) {
        return cms::decrypt(env, leaf, key);
    }, N);
    const auto jwe_open = survey_linear([&](size_t n) {
        const std::string c = survey_content(n);
        return jose::jwe::encrypt(survey_bytes(c), dir_key);
    }, [&](const string& token) {
        return jose::jwe::decrypt(token, dir_key);
    }, N);
    survey_print("K2", "cms::decrypt (AuthEnvelopedData)", cms_open);
    survey_print("K2", "jwe::decrypt (A256GCM, dir)", jwe_open);
    if (!memory_meter::managed_counted) {
        GTEST_SKIP() << "the copies are managed memory, counted in Debug builds only";
    }
    EXPECT_LE(cms_open.peak(), 1.25);
    EXPECT_LE(jwe_open.peak(), 2.25);
}

// COSE_Sign1 (crypto/cose.h, detail::sign1): the payload copied into a
// cbor value and encoded in the Sig_structure (to_be_signed: 2 copies),
// then again into a cbor value and the message's encoding (2 more). Today
// (estimate): 4 B a payload byte. The fix (part 1): the CBOR heads written
// and the payload appended once into the Sig_structure's buffer and once
// into the output: 2; the bound 2.25 B of peak a payload byte. Measured:
// Debug only (managed).
// memory survey K3: measured 7 B peak, 8 B allocated per payload byte on 675b0e0e2; after the fix (close-crypto, 2026-10-14):
// 1 (the Sig_structure hashed where the payload lies, ES256)
TEST(CryptoMemorySurvey, K3_CoseSign1CopiesThePayloadFourTimes) {
    constexpr size_t N = 64 * 1024;
    const auto key = crypto::p256::private_key::generate();
    const auto sign = survey_linear(survey_content, [&](const std::string& payload) {
        return cose::sign1(survey_bytes(payload), key);
    }, N);
    survey_print("K3", "cose::sign1", sign);
    if (!memory_meter::managed_counted) {
        GTEST_SKIP() << "the copies are managed memory, counted in Debug builds only";
    }
    EXPECT_LE(sign.peak(), 1.25);   // the fixed code's: the message alone (ES256 hashes the Sig_structure in place)
}

namespace {
    // An age file whose header is about `bytes` long: stanzas of 6 bytes
    // ("-> a" and an empty body line, a type no identity knows), the MAC
    // line, the payload's nonce and a few bytes of payload (never reached:
    // no stanza unwraps)
    std::string survey_age_file(size_t bytes) {
        std::string f = "age-encryption.org/v1\n";
        const size_t stanzas = bytes / 6;
        f.reserve(f.size() + 6 * stanzas + 128);
        for (size_t i = 0; i < stanzas; ++i) {
            f += "-> a\n\n";
        }
        f += "--- " + std::string(43, 'A') + "\n";
        f += std::string(16, 'n');
        f += std::string(32, 'p');
        return f;
    }
}

// The age header (crypto/detail/age_format.h, read_header): a Stanza (a
// std::vector<std::string> of arguments and a body vector, 48 B) in a
// vector that doubles, and a heap block for each stanza's arguments (the
// one std::string of the type: 24 B, a 32-byte block): for "-> a\n\n", 6
// bytes, at the last growth of the stanzas' vector 48 x 1.5 + 32 = 104 B of
// peak. Today (estimate): about 17 B of unmanaged peak and 21 allocated a
// header byte. The fix (part 1): the arguments as offsets and lengths into
// the header (held to the MAC check anyway), the body decoded when the
// stanza is tried: a stanza then costs an entry of (first argument, count,
// body offset, body length), 16 B, and an argument's (offset, length), 8
// B, 24 B in vectors that double: at the last growth 1.5 x 24 = 36 B of
// peak and 2 x 24 = 48 allocated a stanza, 6 and 8 a header byte; the
// bounds 8 and 10. Measured: this thread's operator new (Debug and
// Release), headers of about 96 KiB and 384 KiB (the header's limit is 1
// MiB), age::decrypt failing (no identity matches).
// memory survey K4: measured 14.7 B peak, 21.3 B allocated per header byte on 675b0e0e2; after the fix (close-crypto,
// 2026-10-14): 4.0 and 5.33 (a stanza an entry of 16 bytes, not 24: the arguments split when tried)
TEST(CryptoMemorySurvey, K4_AgeHeaderAllocatesPerStanzaArgument) {
    constexpr size_t N = 96 * 1024;
    const auto id = age::identity::generate();
    {
        const std::string f = survey_age_file(1024);
        auto r = age::decrypt(survey_bytes(f), id);
        ASSERT_FALSE(r);
        ASSERT_EQ(r.error().code(), crypto::errc::authentication) << std::string(r.error().message().as_string_view());   // the header read: no identity matched
    }
    const auto header = survey_linear(survey_age_file, [&](const std::string& f) {
        return age::decrypt(survey_bytes(f), id);
    }, N);
    survey_print("K4", "age::decrypt header", header);
    // the fixed code's: an entry of 16 bytes a stanza of 6, 2.67 a byte, x 1.5
    // at the last growth (4) and x 2 allocated (5.33)
    EXPECT_LE(header.unmanaged_peak, 4.5);
    EXPECT_LE(header.unmanaged_allocated, 6.0);
}

// certificate_pool::from_file (crypto/x509.h): the file read (a managed
// vector), copied into a std::string and that into a string (from_pem),
// each PEM block copied into a std::string and a string before its parse,
// and every certificate indexed by std::string copies of its SHA-256 (32
// bytes: a 48-byte block) and of its subject's DER, in nodes of an
// unordered_set and an unordered_map of vectors. Today (estimate): the
// unmanaged peak is the file's copy (1 B a PEM byte) and some 230 B of
// keys and nodes a certificate (of about 600 B of PEM: 0.4): about 1.4 B a
// PEM byte. The fix (part 1): the PEM walked over a view of the file, the
// keys as views into the certificate's raw bytes and the digests as
// std::array<uint8_t, 32> in a sorted vector: what stays unmanaged is the
// subject map's node (about 48 B) and its vector of one index (a 16-byte
// block), the digest (32 B in a vector that doubles: 64) and the buckets
// (8-16 B): some 140 B a certificate, 0.25 B a PEM byte; the bound 0.35 B
// of unmanaged peak a PEM byte (unsure: the node sizes of the standard
// library; what decides is the file's copy). The managed bytes (the file's
// two copies past the read, Debug) printed. Measured at 32 and 128
// self-signed P-256 certificates, distinct subjects.
// memory survey K5: measured 12.9 B peak per PEM byte (11.3 managed) on 675b0e0e2; after the fix (close-crypto, 2026-10-14):
// 0.288 unmanaged (9.5 with the managed, Debug: the parse of each certificate and a block's text and DER); after
// close-crypto2 (2026-10-14): 0.288 unmanaged, about 7.7 with the managed (no block text or pem DER; bound 8.6)
TEST(CryptoMemorySurvey, K5_PoolFromFileCopiesTheFileAndKeysEachCertificate) {
    constexpr size_t Small = 32, Large = 4 * Small;
    const auto key = crypto::p256::private_key::generate();
    auto bundle = [&](size_t certs) {
        std::string pem;
        for (size_t i = 0; i < certs; ++i) {
            x509::certificate_template t;
            t.common_name = string("survey-" + std::to_string(i));
            const x509::certificate c = value_of(x509::create_certificate(t, key));
            const slice<const byte> raw = c.raw();
            const string block = sgcl::encoding::pem(string("CERTIFICATE"), vector<byte>(raw.begin(), raw.end())).to_string();
            pem += std::string(block.as_string_view());
        }
        return pem;
    };
    const std::string base = (sgcl_test::temp_root() / ("sgcl-memsurvey-k5-" + std::to_string(::getpid()))).string();
    const std::string small_path = base + "-small.pem", large_path = base + "-large.pem";
    const std::string small_text = bundle(Small), large_text = bundle(Large);
    std::ofstream(small_path, std::ios::binary) << small_text;
    std::ofstream(large_path, std::ios::binary) << large_text;
    const bool read = bool(x509::certificate_pool::from_file(string(large_path)));
    SurveyLinear pool;
    if (read) {
        pool = survey_linear([&](size_t n) {
            return string(n == Small ? small_path : large_path);
        }, [](const string& path) {
            return x509::certificate_pool::from_file(path);
        }, Small);
    }
    std::error_code ec;
    std::filesystem::remove(small_path, ec);
    std::filesystem::remove(large_path, ec);
    ASSERT_TRUE(read) << large_path;
    const double pem_per_cert = double(large_text.size() - small_text.size()) / double(Large - Small);
    survey_print("K5", "certificate_pool::from_file, per PEM byte", pool, pem_per_cert);
    EXPECT_LE(pool.unmanaged_peak / pem_per_cert, 0.35);
    if (memory_meter::managed_counted) {
        // close-crypto2: the blocks read over the file's view and decoded
        // into one scratch buffer (src/encoding/detail/pem_block.h): no
        // managed copy of a block's text (1 B a PEM byte) or of its DER in
        // a pem (0.68) is left; 9.5 before. What stays is proportional per
        // certificate (coordinator 2026-10-14: not amplification): the
        // file's bytes read once (1), the certificate's DER (0.68), its
        // CertData (sizeof 1240 B, 2.2 a PEM byte of the ~560-B blocks
        // here) and the fields it parses (serial, signature, names, key,
        // extensions), and the pool's index: about 7.7 a PEM byte, the
        // bound with room for the size classes' rounding
        EXPECT_LE(pool.peak() / pem_per_cert, 8.6);
    }
}

#if !defined(_WIN32)
namespace {
    namespace dbus = sgcl::crypto::detail::dbus;

    void survey_le32(std::string& b, uint32_t v) {
        b += char(v);
        b += char(v >> 8);
        b += char(v >> 16);
        b += char(v >> 24);
    }

    // The bus's answer to Hello (serial 1, the connection's first call): a
    // method return (2) of no body, one header field, REPLY_SERIAL (5) of
    // signature "u" (the D-Bus Specification, Message Format): 24 bytes
    std::string survey_hello_reply() {
        std::string b = {'l', char(2), char(0), char(1)};
        survey_le32(b, 0);   // the body's length
        survey_le32(b, 1);   // the serial
        survey_le32(b, 8);   // the fields' array: one field of 8 bytes
        b += char(5);        // REPLY_SERIAL
        b += char(1);        // its signature "u"
        b += 'u';
        b += char(0);
        survey_le32(b, 1);   // the serial replied to
        return b;
    }

    // A signal (4) of no header fields and `body` bytes of body: a message
    // of 16 + body bytes
    std::string survey_signal(size_t body) {
        std::string b = {'l', char(4), char(0), char(1)};
        survey_le32(b, uint32_t(body));
        survey_le32(b, 2);   // the serial
        survey_le32(b, 0);   // no fields
        b.append(body, 's');
        return b;
    }

    bool survey_send(int fd, const std::string& b) {
        size_t at = 0;
        while (at < b.size()) {
#if defined(MSG_NOSIGNAL)
            const ssize_t k = ::send(fd, b.data() + at, b.size() - at, MSG_NOSIGNAL);
#else
            const ssize_t k = ::send(fd, b.data() + at, b.size() - at, 0);
#endif
            if (k < 0 && errno == EINTR) {
                continue;
            }
            if (k <= 0) {
                return false;
            }
            at += size_t(k);
        }
        return true;
    }

    // Reads into `got` until it holds `marker`, 10 s at most a read
    bool survey_read_until(int fd, std::string& got, std::string_view marker) {
        char buf[4096];
        while (got.find(marker) == std::string::npos) {
            pollfd p{fd, POLLIN, 0};
            if (::poll(&p, 1, 10000) <= 0) {
                return false;
            }
            const ssize_t k = ::recv(fd, buf, sizeof buf, 0);
            if (k <= 0) {
                return false;
            }
            got.append(buf, size_t(k));
        }
        return true;
    }

    // A bus of one connection, on its own thread: the SASL exchange, the
    // reply to Hello, then one signal of `body` bytes; what the client
    // sends after is read and dropped until it closes. `served` is plain
    // data, read after the join
    void survey_bus(int listener, size_t body, bool* served, size_t then = 0) {
        pollfd p{listener, POLLIN, 0};
        if (::poll(&p, 1, 10000) <= 0) {
            return;
        }
        const int fd = ::accept(listener, nullptr, nullptr);
        if (fd < 0) {
            return;
        }
#if defined(SO_NOSIGPIPE)
        int one = 1;
        (void)::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif
        std::string got;
        *served = survey_read_until(fd, got, "\r\n")   // "\0AUTH EXTERNAL <uid>\r\n"
               && survey_send(fd, "OK 0123456789abcdef0123456789abcdef\r\n")
               && survey_read_until(fd, got, "BEGIN\r\n")
               && survey_send(fd, survey_hello_reply())
               && survey_send(fd, then ? survey_signal(body) + survey_signal(then) : survey_signal(body));
        char buf[4096];
        for (;;) {
            pollfd q{fd, POLLIN, 0};
            if (::poll(&q, 1, 10000) <= 0 || ::recv(fd, buf, sizeof buf, 0) <= 0) {
                break;
            }
        }
        ::close(fd);
    }
}

// The D-Bus connection's receive (crypto/detail/dbus.h, Connection::
// _receive): the message gathered in _buffer (a std::vector grown by
// insert, 4 KiB a read: its capacity C doubles to at least the message's
// size), then copied out (m.bytes.assign) and erased from the buffer's
// front, which keeps C. A connection that received a message of T bytes
// holds C >= T after the message is gone, and the receive allocated the
// copy (T) besides the growth. Today (estimate): T = 8 MiB, 8-16 MiB held
// by the connection after the message is dropped; peak C + T. The fix
// (part 1): the buffer swapped into the message when it holds exactly the
// one message (here it does: the bus sends nothing after it): no copy, and
// the block leaves with the message, so the connection holds what it held
// before (an empty vector). The bound: 64 KiB held after the message is
// dropped (room for a block a read may leave). The peak and the bytes
// allocated printed (the copy is T of them). Measured: this thread's
// operator new (the receive runs on the test thread; the bus's thread is
// not counted), Debug and Release. A bus of its own on a unix socket in
// the temporary directory.
// memory survey K6: measured 8.4 MB held after an 8 MiB message was dropped on 675b0e0e2; fixed by close-net
TEST(CryptoMemorySurvey, K6_DbusConnectionKeepsItsLargestMessage) {
    constexpr size_t Total = size_t(8) << 20;   // the message: 16 bytes of header and the body
    const std::string path = (sgcl_test::temp_root() / ("sgcl-memsurvey-k6-" + std::to_string(::getpid()) + ".sock")).string();
    sockaddr_un sa{};
    ASSERT_LT(path.size(), sizeof sa.sun_path) << path;
    std::error_code ec;
    std::filesystem::remove(path, ec);
    const int listener = ::socket(AF_UNIX, SOCK_STREAM, 0);
    ASSERT_GE(listener, 0);
    sa.sun_family = AF_UNIX;
    std::memcpy(sa.sun_path, path.data(), path.size());
    if (::bind(listener, reinterpret_cast<const sockaddr*>(&sa), sizeof sa) != 0 || ::listen(listener, 1) != 0) {
        ::close(listener);
        std::filesystem::remove(path, ec);
        FAIL() << "no unix socket at " << path;
    }
    bool served = false;
    std::thread bus(survey_bus, listener, Total - 16, &served, size_t(0));
    bool opened = false, received = false;
    std::string why;
    size_t peak = 0, allocated = 0, held_with_message = 0, held_after = 0, message = 0;
    {
        dbus::Connection c;
        opened = c.open("unix:path=" + path, why);
        if (opened) {
            own_new_probe::meter after;
            {
                dbus::Message m;
                own_new_probe::meter u;
                received = c.receive(m, why);
                u.stop();
                peak = u.peak_bytes();
                allocated = u.allocated_bytes();
                held_with_message = u.held_bytes();
                message = m.bytes.size();
            }
            after.stop();
            held_after = after.held_bytes();
        }
    }   // the connection closed: the bus's thread sees the end
    bus.join();
    ::close(listener);
    std::filesystem::remove(path, ec);
    ASSERT_TRUE(opened) << why;
    ASSERT_TRUE(served);
    ASSERT_TRUE(received) << why;
    ASSERT_EQ(message, Total);
    std::printf("memory-survey K6: message=%zu peak=%zu allocated=%zu held_with_message=%zu held_after_drop=%zu bound=%zu\n", message, peak, allocated,
                held_with_message, held_after, size_t(64 * 1024));
    EXPECT_LE(held_after, size_t(64 * 1024));
}

// K6's other path: a large message read together with the start of the
// next (one send of both): the first copied out of the buffer, the next
// read from what is left, and once both are dropped the connection holds
// at most 64 KiB (the rest of a large buffer kept in a room of its size)
TEST(CryptoMemorySurvey, K6_DbusMessagesReadTogetherAreEach) {
    constexpr size_t Body = size_t(1) << 20;
    const std::string path = (sgcl_test::temp_root() / ("sgcl-memsurvey-k6b-" + std::to_string(::getpid()) + ".sock")).string();
    sockaddr_un sa{};
    ASSERT_LT(path.size(), sizeof sa.sun_path) << path;
    std::error_code ec;
    std::filesystem::remove(path, ec);
    const int listener = ::socket(AF_UNIX, SOCK_STREAM, 0);
    ASSERT_GE(listener, 0);
    sa.sun_family = AF_UNIX;
    std::memcpy(sa.sun_path, path.data(), path.size());
    if (::bind(listener, reinterpret_cast<const sockaddr*>(&sa), sizeof sa) != 0 || ::listen(listener, 1) != 0) {
        ::close(listener);
        std::filesystem::remove(path, ec);
        FAIL() << "no unix socket at " << path;
    }
    bool served = false;
    std::thread bus(survey_bus, listener, Body, &served, size_t(10));
    bool opened = false, first = false, second = false;
    std::string why;
    size_t first_size = 0, second_size = 0, held_after = 0;
    {
        dbus::Connection c;
        opened = c.open("unix:path=" + path, why);
        if (opened) {
            own_new_probe::meter after;
            {
                dbus::Message m;
                first = c.receive(m, why);
                first_size = m.bytes.size();
                second = first && c.receive(m, why);
                second_size = m.bytes.size();
            }
            after.stop();
            held_after = after.held_bytes();
        }
    }
    bus.join();
    ::close(listener);
    std::filesystem::remove(path, ec);
    ASSERT_TRUE(opened) << why;
    ASSERT_TRUE(served);
    ASSERT_TRUE(first && second) << why;
    EXPECT_EQ(first_size, 16 + Body);
    EXPECT_EQ(second_size, 16u + 10u);
    EXPECT_LE(held_after, size_t(64 * 1024));
}
#endif
