//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The text secrets crypto returns and the end of a key's work (RULES 3.17,
// DESIGN 1001). A private key's PEM, a JWK's private JSON, an OpenPGP key
// armored without a passphrase and an age identity's text are returned as
// secret_text, read back through as_string_view() or as_span(); the forms
// sealed under a password stay a string. close() of a sealer, a jwk, a
// jwk_set and an OpenPGP secret key zeroes their keys at once (or the last
// use running beside it does), for every copy of the handle; after it each
// operation answers errc::closed (io::errc::closed for the streams) or,
// without an error channel, throws std::logic_error; close() twice does
// nothing. A close() racing uses on other threads leaves each use either
// done right or answered closed, never a wrong result.
#include <sgcl/crypto/age.h>
#include <sgcl/crypto/cms.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/crypto/ed448.h>
#include <sgcl/crypto/jose.h>
#include <sgcl/crypto/openpgp.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/pkcs12.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/sealer.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/smime.h>
#include <sgcl/crypto/x25519.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/encoding/json.h>
#include <sgcl/io/stream.h>
#include <sgcl/net/tls.h>
#include <sgcl/slog/detail/value.h>
#include <src/core/detail/collector_debug.h>   // sweep_first: the sweep's order in assertion builds, the library's own header
#include <src/crypto/detail/key_gate.h>
#include <src/crypto/jose_state.h>
#include <src/crypto/openpgp/pgp.h>
#include <src/crypto/pkcs12_state.h>
#include <tests/common/memory_meter.h>
#include <tests/crypto/freed_watch.h>
#include <tests/expected_access.h>
#include <tests/types.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <concepts>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

using namespace sgcl;
using namespace sgcl::crypto;

namespace {
    span<const byte> bytes_of(std::string_view s) {
        return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
    }

    // Whether the bytes of the pattern lie in the object's representation
    bool holds(const void* object, size_t n, span<const byte> pattern) {
        const auto* b = static_cast<const byte*>(object);
        return std::search(b, b + n, pattern.begin(), pattern.end()) != b + n;
    }

    template<class T>
    concept HasToString = requires(const T& t) { t.to_string(); };
}

// --- D3: the text secrets returned as secret_text ----------------------------

TEST(CryptoKeyForms_Tests, PrivateKeysPemIsASecretText) {
    static_assert(std::is_same_v<decltype(p256::private_key::generate().to_pem()), secret_text>);
    static_assert(std::is_same_v<decltype(ed25519::private_key::generate().to_pem()), secret_text>);
    static_assert(std::is_same_v<decltype(p256::private_key::generate().to_pem(span<const byte>())), string>);   // sealed: no secret
    const auto p = p256::private_key::generate();
    const secret_text pem = p.to_pem();
    EXPECT_TRUE(pem.as_string_view().starts_with("-----BEGIN PRIVATE KEY-----\n"));
    EXPECT_TRUE(pem.as_string_view().ends_with("-----END PRIVATE KEY-----\n"));
    EXPECT_EQ(value_of(p256::private_key::from_pem(pem.as_span())).to_pkcs8_der(), p.to_pkcs8_der());
    const auto e = ed25519::private_key::generate();
    EXPECT_EQ(value_of(ed25519::private_key::from_pem(e.to_pem().as_span())).to_pkcs8_der(), e.to_pkcs8_der());
    const auto e448 = ed448::private_key::generate();
    EXPECT_EQ(value_of(ed448::private_key::from_pem(e448.to_pem().as_span())).to_pkcs8_der(), e448.to_pkcs8_der());
    const auto x = x25519::private_key::generate();
    EXPECT_EQ(value_of(x25519::private_key::from_pem(x.to_pem().as_span())).to_pkcs8_der(), x.to_pkcs8_der());
    // a secret_text moved from is empty, its bytes zeroed (secret_text's page)
    secret_text from = p.to_pem();
    const size_t n = from.size();
    secret_text to = std::move(from);
    EXPECT_TRUE(from.empty());   // NOLINT(bugprone-use-after-move): the page defines it
    EXPECT_EQ(to.size(), n);
    // the password's form is text that may lie anywhere: a string the key reads back with the password
    const string sealed = p.to_pem(bytes_of("password"));
    EXPECT_EQ(value_of(p256::private_key::from_pem(sealed.as_span(), bytes_of("password"))).to_pkcs8_der(), p.to_pkcs8_der());
}

TEST(CryptoKeyForms_Tests, JwkPrivateTextsAreSecretTexts) {
    static_assert(std::is_same_v<decltype(std::declval<const jose::jwk&>().to_pem()), secret_text>);
    static_assert(std::is_same_v<decltype(std::declval<const jose::jwk&>().to_private_json()), secret_text>);
    static_assert(std::is_same_v<decltype(std::declval<const jose::jwk_set&>().to_private_json()), secret_text>);
    const auto key = jose::jwk::generate(jose::algorithm::es256);
    const secret_text json = key.to_private_json();
    EXPECT_EQ(value_of(jose::jwk::parse(json.as_string_view())), key);
    const secret_text pem = key.to_pem();
    EXPECT_EQ(value_of(jose::jwk::from_pem(pem.as_string_view())).thumbprint(), key.thumbprint());
    const jose::jwk_set set{key, jose::jwk::symmetric(bytes_of("0123456789abcdef"))};
    const secret_text all = set.to_private_json();
    const auto back = value_of(jose::jwk_set::parse(all.as_string_view()));
    ASSERT_EQ(back.size(), 2u);
    EXPECT_EQ(back[0], key);
    EXPECT_EQ(back[1], set[1]);
    EXPECT_THROW((void)jose::jwk::symmetric(bytes_of("0123456789abcdef")).to_pem(), std::logic_error);
}

TEST(CryptoKeyForms_Tests, OpenPgpArmorIsASecretText) {
    static_assert(std::is_same_v<decltype(std::declval<const openpgp::secret_key&>().to_armor()), secret_text>);
    static_assert(std::is_same_v<decltype(std::declval<const openpgp::secret_key&>().to_armor(span<const byte>())), string>);
    const auto key = openpgp::secret_key::generate({.user_ids = {string("Ada <ada@example.org>")}});
    const secret_text clear = key.to_armor();
    EXPECT_TRUE(clear.as_string_view().starts_with("-----BEGIN PGP PRIVATE KEY BLOCK-----"));
    const auto again = value_of(openpgp::secret_key::parse(clear.as_span()));
    EXPECT_EQ(again.public_certificate().fingerprint(), key.public_certificate().fingerprint());
    const string sealed = key.to_armor(bytes_of("passphrase"));
    EXPECT_EQ(value_of(openpgp::secret_key::parse(sealed.as_span(), bytes_of("passphrase"))).public_certificate().fingerprint(),
              key.public_certificate().fingerprint());
}

// identity::to_string() returned a secret_bytes under a name that promises a
// string (DESIGN 968 point 10): one name, to_secret_text(), a secret_text.
// Not to_text(), the text door of the mapper and of the logger (a public
// name has one meaning, MIXINS 2): the identity opens neither door, and a
// secret_text converts to no text either opens with
TEST(CryptoKeyForms_Tests, AgeIdentityIsWrittenAsASecretText) {
    static_assert(std::is_same_v<decltype(std::declval<const age::identity&>().to_secret_text()), secret_text>);
    static_assert(!HasToString<age::identity>);
    static_assert(!sgcl::detail::HasText<age::identity>);
    static_assert(!sgcl::slog::detail::HasToText<age::identity>);
    static_assert(!std::convertible_to<secret_text, std::string_view>);
    static_assert(!std::convertible_to<const secret_text&, string>);
    const auto id = age::identity::generate();
    const secret_text text = id.to_secret_text();
    EXPECT_EQ(text.size(), 74u);   // "AGE-SECRET-KEY-1", 52 groups of the key, 6 of the checksum
    EXPECT_TRUE(text.as_string_view().starts_with("AGE-SECRET-KEY-1"));
    EXPECT_EQ(value_of(age::identity::parse(text.as_span())).to_recipient(), id.to_recipient());
}

// The identity's text was built in std::vector and std::string buffers that
// grew by push_back and +=, each growth letting the old block go with the
// key's 5-bit groups or its characters in it; parse read the groups the same
// way. Now the text goes straight into the secret_text's storage and the
// decode reserves once: no block freed during either call holds them
TEST(CryptoKeyForms_Tests, AgeIdentityTextLeavesNoGroupsBehind) {
    const auto id = age::identity::generate();
    const secret_text text = id.to_secret_text();
    const std::string_view t = text.as_string_view();
    static constexpr std::string_view alphabet = "qpzry9x8gf2tvdw0s3jn54khce6mua7l";
    std::string lower(t.substr(16, 24));   // groups 0-23 of the key, as the encoder writes them before the upper case
    std::string groups(24, '\0');
    for (size_t i = 0; i < lower.size(); ++i) {
        lower[i] = char(lower[i] + (unsigned(lower[i] - 'A') < 26u) * 32);
        groups[i] = char(alphabet.find(lower[i]));
    }
    for (const std::string* pattern : {&lower, &groups}) {
        crypto_test::begin_freed_watch(pattern->data(), pattern->size());
        {
            const secret_text again = id.to_secret_text();
            EXPECT_EQ(again, text);
        }
        EXPECT_EQ(crypto_test::end_freed_watch(), 0u) << "to_secret_text, pattern of " << pattern->size();
        crypto_test::begin_freed_watch(pattern->data(), pattern->size());
        {
            auto back = age::identity::parse(text.as_span());
            EXPECT_TRUE(back.has_value());
        }
        EXPECT_EQ(crypto_test::end_freed_watch(), 0u) << "parse, pattern of " << pattern->size();
    }
}

// --- D9: close() --------------------------------------------------------------

namespace {
    const std::string KeyBytes("\x5a\x11\x93\x0c\xe4\x27\x6b\xb8\x01\xfd\x42\x9e\x33\xc7\x58\xa0"
                               "\x7d\x16\xe9\x2b\x84\x4f\xd1\x60\x0a\xbc\x95\x37\x6e\xf2\x18\xc3", 32);
}

TEST(CryptoKeyForms_Tests, SealerCloseZeroesItsKeys) {
    // the set made inside the watch: its block of keys is one the watch knows
    crypto_test::begin_freed_watch(KeyBytes.data(), KeyBytes.size());
    auto s = value_of(sealer::from_key(bytes_of(KeyBytes)));
    const size_t before = crypto_test::freed_watch_blocks();
    s.close();
    const size_t freed = crypto_test::freed_watch_blocks() - before;
    EXPECT_EQ(crypto_test::end_freed_watch(), 0u) << "a block freed with the key in it";
    EXPECT_GE(freed, 1u) << "close() let no block of the set go";
}

TEST(CryptoKeyForms_Tests, SealerAnswersClosedAfterClose) {
    auto s = value_of(sealer::from_key(bytes_of(KeyBytes)));
    const sealer copy = s;
    const auto sealed = s.seal(bytes_of("data"), "p");
    const string token = s.sign_token("payload", "p", minute);
    const string sealed_token = s.seal_token("payload", "p", minute);
    const string exported = s.export_keys(bytes_of(KeyBytes));
    io::buffer stream_out;
    {
        io::buffer in(bytes_of("stream data"));
        ASSERT_TRUE(s.seal_stream(in, stream_out, "p").has_value());
    }
    const auto header = stream_out.data().subspan(0, sealer::stream_header_size);
    s.close();
    s.close();   // a second call does nothing
    for (const sealer* h : std::initializer_list<const sealer*>{&s, &copy}) {   // every copy of the handle
        EXPECT_THROW((void)h->seal(bytes_of("data"), "p"), std::logic_error);
        EXPECT_THROW((void)h->sign_token("payload", "p", minute), std::logic_error);
        EXPECT_THROW((void)h->seal_token("payload", "p", minute), std::logic_error);
        EXPECT_THROW((void)h->export_keys(bytes_of(KeyBytes)), std::logic_error);
        EXPECT_THROW((void)h->keys(), std::logic_error);
        EXPECT_THROW((void)h->rotate(), std::logic_error);
        EXPECT_THROW((void)h->retire(1), std::logic_error);
        EXPECT_EQ(error_of(h->open(sealed, "p")).code(), errc::closed);
        EXPECT_EQ(error_of(h->open_secret(sealed, "p")).code(), errc::closed);
        EXPECT_EQ(error_of(h->verify_token(token, "p")).code(), errc::closed);
        EXPECT_EQ(error_of(h->open_token(sealed_token, "p")).code(), errc::closed);
        EXPECT_EQ(error_of(h->rewrap(header)).code(), errc::closed);
        EXPECT_EQ(error_of(h->to_keyring("sgcl-test-closed", "never-written")).code(), errc::closed);
        io::buffer in(bytes_of("x")), out;
        EXPECT_EQ(error_of(h->seal_stream(in, out, "p")).code(), io::errc::closed);
        io::buffer sealed_in(stream_out.data()), opened;
        EXPECT_EQ(error_of(h->open_stream(sealed_in, opened, "p")).code(), io::errc::closed);
        EXPECT_TRUE(*h == s);
    }
    // a malformed token is still malformed: the check of the text comes first
    EXPECT_EQ(error_of(s.verify_token("not base64url!", "p")).code(), errc::malformed);
    // the set's text read back is a new set, open
    auto again = value_of(sealer::import_keys(exported, bytes_of(KeyBytes)));
    EXPECT_EQ(value_of(again.open(sealed, "p")).size(), 4u);
    EXPECT_NE(error_of(s.open(sealed, "p")).message().as_string_view().find("the key set is closed"), std::string_view::npos);
}

// Uses on other threads beside a close(): each seal and open either does
// its work right or answers closed; after close() returns every call
// answers closed. Nothing is asserted of how many uses ran first
TEST(CryptoKeyForms_Tests, SealerCloseRacingUses) {
    for (int round = 0; round < 8; ++round) {
        auto s = value_of(sealer::from_key(bytes_of(KeyBytes)));
        const auto before = s.seal(bytes_of("x"), "p");
        std::atomic<bool> go{false};
        std::atomic<size_t> wrong{0}, done{0}, closed{0};
        std::vector<std::thread> threads;
        for (int t = 0; t < 4; ++t) {
            threads.emplace_back([&, t] {
                while (!go.load()) {
                    std::this_thread::yield();
                }
                const std::string data = "data of thread " + std::to_string(t);
                for (int i = 0; i < 400; ++i) {
                    vector<byte> sealed;
                    try {
                        sealed = s.seal(bytes_of(data), "p");
                    } catch (const std::logic_error&) {
                        ++closed;
                        continue;
                    }
                    auto o = s.open(sealed, "p");
                    if (o) {
                        const bool right = o->size() == data.size() && std::memcmp(o->data(), data.data(), data.size()) == 0;
                        (right ? done : wrong)++;
                    } else {
                        (o.error().code() == errc::closed ? closed : wrong)++;
                    }
                }
            });
        }
        go = true;
        while (done.load() < 40 && done.load() + closed.load() + wrong.load() < 4u * 400u) {   // the close lands among running uses
            std::this_thread::yield();
        }
        s.close();
        EXPECT_THROW((void)s.seal(bytes_of("x"), "p"), std::logic_error);
        EXPECT_EQ(error_of(s.open(before, "p")).code(), errc::closed);
        for (auto& th : threads) {
            th.join();
        }
        EXPECT_EQ(wrong.load(), 0u);
        EXPECT_EQ(done.load() + closed.load(), 4u * 400u);
    }
}

TEST(CryptoKeyForms_Tests, JwkCloseZeroesItsKey) {
    // an oct key's bytes lie in the key object itself (a secret_bytes of 32, inline)
    auto key = jose::jwk::symmetric(bytes_of(KeyBytes));
    const auto& state = crypto::detail::JwkAccess::state(key);
    ASSERT_TRUE(holds(state.key.get(), sizeof(crypto::detail::JoseKey), bytes_of(KeyBytes))) << "the key is not where the test looks";
    key.close();
    EXPECT_EQ(state.key->k.index(), 0u);
    EXPECT_FALSE(holds(state.key.get(), sizeof(crypto::detail::JoseKey), bytes_of(KeyBytes)));
    // a P-256 key's object destroyed (its destructor zeroes the scalar)
    auto ec = jose::jwk::generate(jose::algorithm::es256);
    ec.close();
    EXPECT_EQ(crypto::detail::JwkAccess::state(ec).key->k.index(), 0u);
    const auto oct = jose::jwk::symmetric(bytes_of(KeyBytes));
    const auto& os = crypto::detail::JwkAccess::state(oct);
    ASSERT_TRUE(holds(os.key.get(), sizeof(crypto::detail::JoseKey), bytes_of(KeyBytes)));
    jose::jwk_set set{oct};
    set.close();   // the set's key shares its state with oct
    EXPECT_FALSE(holds(os.key.get(), sizeof(crypto::detail::JoseKey), bytes_of(KeyBytes)));
}

TEST(CryptoKeyForms_Tests, JwkAnswersClosedAfterClose) {
    auto key = jose::jwk::generate(jose::algorithm::es256, {.kid = string("k1")});
    const jose::jwk copy = key;
    const auto oct = jose::jwk::symmetric(bytes_of(KeyBytes));
    const string token = jose::jwt::sign(value_of(encoding::json::parse(R"({"sub":"alice","exp":4102444800})")), key);
    const string signed_text = jose::jws::sign(bytes_of("payload"), key);
    const string encrypted = jose::jwe::encrypt(bytes_of("payload"), oct);
    const string crv = key.crv();
    const auto params = key.parameters();
    key.close();
    key.close();
    for (const jose::jwk* k : std::initializer_list<const jose::jwk*>{&key, &copy}) {
        EXPECT_EQ(error_of(jose::jwt::verify(token, *k)).code(), errc::closed);
        EXPECT_EQ(error_of(jose::jws::verify(signed_text, *k)).code(), errc::closed);
        EXPECT_THROW((void)jose::jwt::sign(encoding::json::object({}), *k), std::logic_error);
        EXPECT_THROW((void)jose::jws::sign(bytes_of("p"), *k), std::logic_error);
        EXPECT_THROW((void)jose::jws::sign_json(bytes_of("p"), *k), std::logic_error);
        EXPECT_THROW((void)k->to_pem(), std::logic_error);
        EXPECT_THROW((void)k->to_private_json(), std::logic_error);
        EXPECT_THROW((void)k->to_json(), std::logic_error);
        EXPECT_THROW((void)k->public_key(), std::logic_error);
        EXPECT_THROW((void)k->thumbprint(), std::logic_error);
        // the public facts stay: kid, alg, use, parameters; type from the kind kept in the state, crv from the public members
        EXPECT_EQ(k->type(), jose::key_type::ec);
        EXPECT_EQ(k->crv(), crv);
        EXPECT_FALSE(k->is_private());
        EXPECT_EQ(k->kid(), string("k1"));
        EXPECT_EQ(k->parameters(), params);
        EXPECT_TRUE(*k == key);   // the same state
        EXPECT_FALSE(*k == jose::jwk::generate(jose::algorithm::es256));
    }
    // a set with a closed key: a verification under it answers closed
    const jose::jwk_set set{key};
    EXPECT_EQ(error_of(jose::jwt::verify(token, set)).code(), errc::closed);
    EXPECT_EQ(error_of(jose::jws::verify(signed_text, set)).code(), errc::closed);
    EXPECT_THROW((void)set.to_private_json(), std::logic_error);
    // a JWE under a closed key
    auto oct2 = oct;
    oct2.close();
    EXPECT_EQ(error_of(jose::jwe::decrypt(encrypted, oct)).code(), errc::closed);
    EXPECT_THROW((void)jose::jwe::encrypt(bytes_of("payload"), oct), std::logic_error);
    EXPECT_EQ(oct.type(), jose::key_type::oct);
    EXPECT_EQ(oct.crv(), string());
    // the messages: the module's prefix once, then the form's own, as its
    // other messages read (DESIGN 1035; "JOSE: jws::verify: ..." before)
    EXPECT_EQ(error_of(jose::jws::verify(signed_text, copy)).message().as_string_view(), "sgcl::crypto::jose: JWS: the key is closed");
    EXPECT_EQ(error_of(jose::jws::verify(signed_text, set)).message().as_string_view(), "sgcl::crypto::jose: JWS: the key is closed");
    EXPECT_EQ(error_of(jose::jwe::decrypt(encrypted, oct)).message().as_string_view(), "sgcl::crypto::jose: JWE: the key is closed");
}

TEST(CryptoKeyForms_Tests, JwkCloseRacingVerify) {
    for (int round = 0; round < 8; ++round) {
        auto key = jose::jwk::symmetric(bytes_of(KeyBytes));
        const string token = jose::jwt::sign(value_of(encoding::json::parse(R"({"sub":"alice","exp":4102444800})")), key);
        std::atomic<bool> go{false};
        std::atomic<size_t> wrong{0}, done{0}, closed{0};
        std::mutex lock;
        std::string first_wrong;   // plain text, the first wrong answer's message
        std::vector<std::thread> threads;
        for (int t = 0; t < 4; ++t) {
            threads.emplace_back([&] {
                while (!go.load()) {
                    std::this_thread::yield();
                }
                for (int i = 0; i < 300; ++i) {
                    auto v = jose::jwt::verify(token, key);
                    if (v) {
                        (v->subject() == string("alice") ? done : wrong)++;
                    } else if (v.error().code() == errc::closed) {
                        ++closed;
                    } else {
                        ++wrong;
                        const std::lock_guard<std::mutex> hold(lock);
                        if (first_wrong.empty()) {
                            first_wrong = std::string(v.error().message().as_string_view());
                        }
                    }
                }
            });
        }
        go = true;
        while (done.load() < 40 && done.load() + closed.load() + wrong.load() < 4u * 300u) {   // the close lands among running uses
            std::this_thread::yield();
        }
        key.close();
        EXPECT_EQ(error_of(jose::jwt::verify(token, key)).code(), errc::closed);
        for (auto& th : threads) {
            th.join();
        }
        EXPECT_EQ(wrong.load(), 0u) << first_wrong;
        EXPECT_EQ(done.load() + closed.load(), 4u * 300u);
    }
}

// A public key's state has the gate as every jwk's: its close() destroys
// the public key object too, once no use reads it, and every operation
// after it answers closed; uses beside the close() each right or closed
TEST(CryptoKeyForms_Tests, JwkPublicKeyAnswersClosedAfterClose) {
    const auto priv = jose::jwk::generate(jose::algorithm::es256);
    const string token = jose::jwt::sign(value_of(encoding::json::parse(R"({"sub":"alice","exp":4102444800})")), priv);
    for (int round = 0; round < 4; ++round) {
        auto pub = priv.public_key();
        EXPECT_TRUE(jose::jwt::verify(token, pub).has_value());
        std::atomic<bool> go{false};
        std::atomic<size_t> wrong{0}, done{0}, closed{0};
        std::vector<std::thread> threads;
        for (int t = 0; t < 4; ++t) {
            threads.emplace_back([&] {
                while (!go.load()) {
                    std::this_thread::yield();
                }
                for (int i = 0; i < 100; ++i) {
                    auto v = jose::jwt::verify(token, pub);
                    if (v) {
                        (v->subject() == string("alice") ? done : wrong)++;
                    } else {
                        (v.error().code() == errc::closed ? closed : wrong)++;
                    }
                }
            });
        }
        go = true;
        while (done.load() < 10 && done.load() + closed.load() + wrong.load() < 4u * 100u) {
            std::this_thread::yield();
        }
        pub.close();
        pub.close();
        for (auto& th : threads) {
            th.join();
        }
        EXPECT_EQ(wrong.load(), 0u);
        EXPECT_EQ(done.load() + closed.load(), 4u * 100u);
        EXPECT_EQ(error_of(jose::jwt::verify(token, pub)).code(), errc::closed);
        EXPECT_THROW((void)pub.to_json(), std::logic_error);
        EXPECT_THROW((void)pub.thumbprint(), std::logic_error);
        EXPECT_EQ(pub.type(), jose::key_type::ec);
        EXPECT_FALSE(pub.is_private());
        EXPECT_TRUE(jose::jwt::verify(token, priv).has_value());   // the private key it came from is open
    }
}

// What a key costs in managed memory: its gate is one word of its state
// (the uses are published in the threads' blocks, detail::ThreadGate), so a
// key with a secret costs what a public one does, with no line of gate.
// Sets of n keys held, and keys made and dropped in a loop (the let-go
// loop: what each key allocates). The bounds are the items of a key, each
// measured here on its own (DESIGN 1035): the state's block (the class of
// sizeof(JwkState), the gate a word of it), the parameters' JSON document
// the key makes ({"kty":"oct",...}; a public key made from a private one
// shares its document), and in a set the handle's slot of the set's
// vector, n against 4n handles pushed as the set pushes them (the
// doubling's buffers counted, none given back before a collection).
// Debug (where managed memory is counted; Release skips, memory_meter.h)
// printed: state 64 B, an oct key's JSON 60 B, a public key's 0 B, a slot
// 32 B. The meter counts what the heap gives (pitfall 21): the state's slot.
// Under the address sanitizer an object's slot is the object rounded to the
// sanitizer's 8-byte granule and a redzone past it of 16 bytes or the
// type's alignment, whichever is more (page_info.h: SlotSize; the state's
// alignment is less), so the same 64-byte state takes 80. The agent-asan
// build (Homebrew clang, Debug, address and undefined) printed state 80 B,
// an oct key's JSON 96 B, a slot 21.2 B, the figures of the stage close's
// address sanitizer run too (Apple clang, Debug, address: SlotSize does not
// depend on the compiler; DESIGN 1112); the sets' bounds come from these
// figures, and the meter checks no bound per unit under a sanitizer
TEST(CryptoKeyForms_Tests, JwkMemoryPerKey) {
#if defined(SGCL_ASAN)
    constexpr size_t Redzone = 16;
#else
    constexpr size_t Redzone = 0;
#endif
    const auto pub_of = jose::jwk::generate(jose::algorithm::es256);
    auto n_of = [](size_t n) { return n; };
    auto managed_of = [](auto&& f) {
        memory_meter m;
        f();
        m.stop();
        return m.managed().allocated_bytes;
    };
    const size_t state = managed_of([] {
        auto s = make_tracked<crypto::detail::JwkState>();
        memory_linearity::keep(&s);
    });
    const size_t oct_key = managed_of([] {
        auto k = jose::jwk::symmetric(bytes_of(KeyBytes));
        memory_linearity::keep(&k);
    });
    const size_t pub_key = managed_of([&] {
        auto k = pub_of.public_key();
        memory_linearity::keep(&k);
    });
    auto slots = [&](size_t n) {
        return managed_of([&] {
            vector<jose::jwk> v;
            for (size_t i = 0; i < n; ++i) {
                v.push_back(pub_of);
            }
            memory_linearity::keep(&v);
        });
    };
    const double Slot = double(slots(256) - slots(64)) / 192;
    std::printf("a key's items: state %zu B, an oct key's JSON %zu B, a public key's %zu B, a slot %.1f B\n", state, oct_key - state, pub_key - state,
                Slot);
    if (state > 0) {   // Debug: managed memory counted
        EXPECT_LE(state, 64u + Redzone) << "the state: one block of 64 B (the gate a word of it), and under the address sanitizer its redzone";
    }
    // a set of oct keys
    auto oct_set = [](const size_t& n) {
        jose::jwk_set set;
        for (size_t i = 0; i < n; ++i) {
            set.push_back(jose::jwk::symmetric(bytes_of(KeyBytes)));
        }
        memory_linearity::keep(&set);
    };
    EXPECT_MEMORY_LINEAR(n_of, oct_set, memory_linearity::Options{.n = 64, .peak_per_unit = double(oct_key) + Slot, .allocated_per_unit = double(oct_key) + Slot,
                                                                  .which = memory_linearity::memory::managed});
    // a set of public keys
    auto pub_set = [&](const size_t& n) {
        jose::jwk_set set;
        for (size_t i = 0; i < n; ++i) {
            set.push_back(pub_of.public_key());
        }
        memory_linearity::keep(&set);
    };
    EXPECT_MEMORY_LINEAR(n_of, pub_set, memory_linearity::Options{.n = 64, .peak_per_unit = double(pub_key) + Slot, .allocated_per_unit = double(pub_key) + Slot,
                                                                  .which = memory_linearity::memory::managed});
    // the let-go loop: secret keys made and dropped, a key's items each (the
    // striped gate in the state was 2176 B more, DESIGN 1001)
    auto churn = [](const size_t& n) {
        for (size_t i = 0; i < n; ++i) {
            auto k = jose::jwk::symmetric(bytes_of(KeyBytes));
            memory_linearity::keep(&k);
        }
    };
    EXPECT_MEMORY_LINEAR(n_of, churn, memory_linearity::Options{.n = 64, .peak_per_unit = double(oct_key), .allocated_per_unit = double(oct_key),
                                                                .which = memory_linearity::memory::managed});
}

// A thread's uses beside many keys: a thread verifies under a set of 40
// keys (each key in use one at a time), others close keys of the set
// meanwhile; every verification is right or closed, and each closed key's
// secret goes once no use holds it
TEST(CryptoKeyForms_Tests, JwkSetVerifyBesideCloses) {
    jose::jwk_set set;
    for (int i = 0; i < 40; ++i) {   // 40 keys, no kid: every one tried, the last one verifies
        std::string kb = KeyBytes;
        kb[0] = char(i);
        set.push_back(jose::jwk::symmetric(bytes_of(kb)));
    }
    const auto signer = set.keys()[39];
    const string token = jose::jwt::sign(value_of(encoding::json::parse(R"({"sub":"alice","exp":4102444800})")), signer);
    std::atomic<bool> go{false};
    std::atomic<size_t> wrong{0}, done{0}, closed{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([&] {
            while (!go.load()) {
                std::this_thread::yield();
            }
            for (int i = 0; i < 200; ++i) {
                auto v = jose::jwt::verify(token, set);
                if (v) {
                    (v->subject() == string("alice") ? done : wrong)++;
                } else {
                    (v.error().code() == errc::closed ? closed : wrong)++;
                }
            }
        });
    }
    go = true;
    while (done.load() < 20 && done.load() + closed.load() + wrong.load() < 4u * 200u) {
        std::this_thread::yield();
    }
    for (size_t k = 0; k < set.size(); ++k) {
        auto key = set.keys()[k];
        key.close();
    }
    for (auto& th : threads) {
        th.join();
    }
    EXPECT_EQ(wrong.load(), 0u);
    EXPECT_EQ(done.load() + closed.load(), 4u * 200u);
    const auto& s = crypto::detail::JwkAccess::state(signer);
    EXPECT_EQ(s.key->k.index(), 0u);   // zeroed: no use holds it after the threads ended
}

TEST(CryptoKeyForms_Tests, OpenPgpSecretKeyCloseZeroesItsSecrets) {
    auto key = openpgp::secret_key::generate({.user_ids = {string("Ada <ada@example.org>")}});
    // the primary key's secret material, as the state holds it
    const auto& primary = openpgp::detail::OpenPgpAccess::state(key).primary.material;
    ASSERT_GE(primary.size(), 16u);
    const std::string pattern(reinterpret_cast<const char*>(primary.as_span().data()), 16);
    // a copy of the key made inside the watch: its blocks are the watch's
    crypto_test::begin_freed_watch(pattern.data(), pattern.size());
    auto copy = key.clone();
    const size_t before = crypto_test::freed_watch_blocks();
    copy.close();
    const size_t freed = crypto_test::freed_watch_blocks() - before;
    EXPECT_EQ(crypto_test::end_freed_watch(), 0u) << "a block freed with the secret in it";
    EXPECT_GE(freed, 1u) << "close() let no block of the secrets go";
    EXPECT_FALSE(openpgp::detail::OpenPgpAccess::state(copy).primary.present);
    EXPECT_TRUE(openpgp::detail::OpenPgpAccess::state(copy).subkeys.empty());
}

TEST(CryptoKeyForms_Tests, OpenPgpSecretKeyAnswersClosedAfterClose) {
    auto key = openpgp::secret_key::generate({.user_ids = {string("Ada <ada@example.org>")}});
    const auto cert = key.public_certificate();
    const auto message = value_of(openpgp::encrypt(bytes_of("data"), {cert}));
    vector<openpgp::secret_key> keys;
    keys.push_back(key.clone());
    EXPECT_EQ(value_of(openpgp::decrypt(message, keys)).data.size(), 4u);
    keys.front().close();
    keys.front().close();
    EXPECT_EQ(error_of(openpgp::decrypt(message, keys)).code(), errc::closed);
    io::buffer in(span<const byte>(message.data(), message.size())), out;
    EXPECT_EQ(error_of(openpgp::decrypt_stream(in, out, keys)).code(), io::errc::closed);
    const auto& closed = keys.front();
    EXPECT_THROW((void)openpgp::sign(bytes_of("data"), closed), std::logic_error);
    EXPECT_EQ(error_of(openpgp::encrypt(bytes_of("data"), {cert}, closed)).code(), errc::closed);
    EXPECT_THROW((void)closed.to_armor(), std::logic_error);
    EXPECT_THROW((void)closed.to_armor(bytes_of("passphrase")), std::logic_error);
    EXPECT_THROW((void)closed.public_certificate(), std::logic_error);
    EXPECT_THROW((void)closed.clone(), std::logic_error);
    // the original is another state (clone): open
    EXPECT_FALSE(openpgp::sign(bytes_of("data"), key).empty());
    EXPECT_EQ(cert.fingerprint(), key.public_certificate().fingerprint());
}

// Two different oct keys compared while another thread closes one of them:
// == holds both keys in use and reads the two states directly, so it
// answers false every time, closed or not, and nothing leaves the noexcept
// operator (it went back through is_private(), type() and
// to_private_json(), each a use of its own: a close() between them made two
// different keys equal, or threw out of ==, std::terminate)
TEST(CryptoKeyForms_Tests, JwkEqualBesideClose) {
    std::atomic<const jose::jwk*> target{nullptr};
    std::atomic<long> go{0}, done{0};
    std::atomic<bool> stop{false};
    std::atomic<unsigned> delay{0};
    std::thread closer([&] {
        long seen = 0;
        while (!stop.load()) {
            const long g = go.load(std::memory_order_acquire);
            if (g == seen) {
                std::this_thread::yield();
                continue;
            }
            seen = g;
            for (volatile unsigned i = 0, n = delay.load(); i < n; ++i) {
            }
            const_cast<jose::jwk*>(target.load())->close();
            done.store(g, std::memory_order_release);
        }
    });
    size_t equal = 0;
    unsigned rnd = 12345;
    std::string ka = KeyBytes, kb = KeyBytes;
    kb[0] = char(kb[0] ^ 1);
    for (long t = 1; t <= 3000; ++t) {
        auto a = jose::jwk::symmetric(bytes_of(ka));
        auto b = jose::jwk::symmetric(bytes_of(kb));
        rnd = rnd * 1103515245u + 12345u;
        delay.store((rnd >> 16) % 400);
        target.store(&a);
        go.store(t, std::memory_order_release);
        equal += a == b ? 1 : 0;   // two different keys: never equal
        while (done.load(std::memory_order_acquire) != t) {
            std::this_thread::yield();
        }
        EXPECT_FALSE(a == b);
        EXPECT_TRUE(a == a);   // the same state: itself, closed or not
    }
    stop = true;
    closer.join();
    EXPECT_EQ(equal, 0u);
}

namespace {
    // The use blocks of the process (the per-thread form of jwk's gate):
    // how many there are, and how many a thread holds
    struct BlockCount {
        size_t all = 0;
        size_t owned = 0;
    };

    BlockCount use_blocks() {
        BlockCount c;
        for (const auto* b = crypto::detail::key_use_blocks(); b; b = b->next) {
            ++c.all;
            c.owned += b->owned.load() ? 1 : 0;
        }
        return c;
    }

    // A use of a jwk from a thread_local's destructor, after the thread's
    // block was let go (the thread_local made before the thread's first use
    // of a jwk is destroyed after it)
    struct LateUse {
        const jose::jwk* key = nullptr;

        ~LateUse() {
            if (key) {
                (void)key->is_private();   // a use: enters and leaves the gate
            }
        }
    };
}

// The blocks never outnumber the threads that use jwks at once: a thread
// that ends gives its block to the next; a use from a thread_local's
// destructor after the thread's release borrows a block for that use alone
// and gives it back (before, such a use took a block for good and left it
// marked as held)
TEST(CryptoKeyForms_Tests, JwkUseBlocksStayBounded) {
    const auto key = jose::jwk::generate(jose::algorithm::es256);
    (void)key.is_private();   // this thread's block
    const BlockCount start = use_blocks();
    for (int i = 0; i < 100; ++i) {   // threads in turn
        std::thread t([&] { (void)key.is_private(); });
        t.join();
    }
    BlockCount now = use_blocks();
    EXPECT_LE(now.all, start.all + 1);
    EXPECT_EQ(now.owned, start.owned);
    for (int round = 0; round < 5; ++round) {   // 16 threads at once
        std::atomic<int> in{0};
        std::atomic<bool> leave{false};
        std::vector<std::thread> ts;
        for (int t = 0; t < 16; ++t) {
            ts.emplace_back([&] {
                (void)key.is_private();
                ++in;
                while (!leave.load()) {
                    std::this_thread::yield();
                }
            });
        }
        while (in.load() < 16) {
            std::this_thread::yield();
        }
        EXPECT_GE(use_blocks().owned, start.owned + 16);
        leave = true;
        for (auto& t : ts) {
            t.join();
        }
    }
    now = use_blocks();
    EXPECT_LE(now.all, start.all + 16);
    EXPECT_EQ(now.owned, start.owned);
    const size_t after_at_once = now.all;
    for (int i = 0; i < 100; ++i) {   // a use after the release, as each thread ends
        std::thread t([&] {
            thread_local LateUse late;
            late.key = &key;
            (void)key.is_private();
        });
        t.join();
    }
    for (int i = 0; i < 100; ++i) {   // a thread whose only use is the late one
        std::thread t([&] {
            thread_local LateUse late;
            late.key = &key;
        });
        t.join();
    }
    now = use_blocks();
    EXPECT_EQ(now.all, after_at_once);
    EXPECT_EQ(now.owned, start.owned);
}

// A moved-from secret_key shares the state of the one it moved into (a
// handle: a move copies the word), so a close() of either closes both
TEST(CryptoKeyForms_Tests, OpenPgpMovedFromSecretKeyCloses) {
    auto key = openpgp::secret_key::generate({.user_ids = {string("Ada <ada@example.org>")}});
    auto moved = std::move(key);
    key.close();   // NOLINT(bugprone-use-after-move): the moved-from handle is the same handle
    EXPECT_THROW((void)moved.clone(), std::logic_error);
    EXPECT_THROW((void)openpgp::sign(bytes_of("data"), moved), std::logic_error);
    EXPECT_FALSE(openpgp::detail::OpenPgpAccess::state(moved).primary.present);
}

namespace {
    // A program's writer that closes a key on its first write: a close()
    // from inside a use of that key on the same thread
    struct ClosingSink {
        using families = sgcl::families<io::family::writer>;
        openpgp::secret_key key;
        vector<byte> got;
        bool closed_seen = false;

        bool zeroed_at_close = false;

        explicit ClosingSink(openpgp::secret_key k)
        : key(std::move(k)) {
        }

        expected<size_t, io::error> write(span<const byte> b) {
            if (!closed_seen) {
                closed_seen = true;
                key.close();
                zeroed_at_close = !openpgp::detail::OpenPgpAccess::state(key).primary.present;
            }
            got.insert(got.end(), b.begin(), b.end());
            return b.size();
        }
    };
}

// decrypt_stream holds its keys in use only while the session key packets
// are tried (DESIGN 1035): a close() by its own writer, on the same thread
// while the data is written, zeroes the key at once, and the stream ends
// right under its session key
TEST(CryptoKeyForms_Tests, OpenPgpCloseFromInsideAUse) {
    auto key = openpgp::secret_key::generate({.user_ids = {string("Ada <ada@example.org>")}});
    const auto message = value_of(openpgp::encrypt(bytes_of("the data"), {key.public_certificate()}));
    vector<openpgp::secret_key> keys;
    keys.push_back(std::move(key));   // the moved-from handle is the same handle (the state shared)
    tracked_ptr<ClosingSink> sink = make_tracked<ClosingSink>(std::move(key));
    io::buffer in(span<const byte>(message.data(), message.size()));
    ASSERT_TRUE(openpgp::decrypt_stream(in, io::writer(sink), keys).has_value());
    EXPECT_TRUE(sink->closed_seen);
    EXPECT_TRUE(sink->zeroed_at_close) << "no use held while the data is written: the close zeroes at once";
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(sink->got.data()), sink->got.size()), "the data");
    EXPECT_FALSE(openpgp::detail::OpenPgpAccess::state(keys.front()).primary.present);
    EXPECT_EQ(error_of(openpgp::decrypt(message, keys)).code(), errc::closed);
}

namespace {
    // A program's reader that serves a message and, before its last bytes,
    // waits until the test lets it go on (a stream whose data has not
    // arrived yet)
    struct WaitingSource {
        using families = sgcl::families<io::family::reader>;
        vector<byte> data;
        size_t at = 0;
        size_t hold_at = 0;        // the byte before which the reader waits
        std::atomic<bool>* waiting = nullptr;
        std::atomic<bool>* go_on = nullptr;

        expected<size_t, io::error> read(span<byte> b) {
            if (at == hold_at && !go_on->load()) {
                waiting->store(true);
                while (!go_on->load()) {
                    std::this_thread::yield();
                }
            }
            const size_t end = at < hold_at ? hold_at : data.size();
            const size_t n = std::min(b.size(), end - at);
            std::memcpy(b.data(), data.data() + at, n);
            at += n;
            return n;
        }
    };
}

// decrypt_stream uses its keys only while the session key packets are tried
// (review 1001 O2, DESIGN 1035): a close() on another thread while the
// stream waits on its reader for the data zeroes the key then, not when the
// stream ends, and the stream still ends right under its session key. On
// the code before, the use held to the end of the message: the key stayed
// until decrypt_stream returned
TEST(CryptoKeyForms_Tests, OpenPgpDecryptStreamLetsTheKeyGoAtTheSessionKey) {
    auto key = openpgp::secret_key::generate({.user_ids = {string("Ada <ada@example.org>")}});
    std::string text(200000, '\0');
    for (size_t i = 0; i < text.size(); ++i) {
        text[i] = char('a' + (i * 7 + i / 13) % 26);
    }
    const auto message = value_of(openpgp::encrypt(bytes_of(text), {key.public_certificate()}, {.armor = false}));
    vector<openpgp::secret_key> keys;
    keys.push_back(key.clone());
    const auto& state = openpgp::detail::OpenPgpAccess::state(keys.front());
    std::atomic<bool> waiting{false}, go_on{false};
    tracked_ptr<WaitingSource> src = make_tracked<WaitingSource>();
    src->data.assign(message.begin(), message.end());
    src->hold_at = message.size() - 100;   // inside the last chunk: the session key found long before
    src->waiting = &waiting;
    src->go_on = &go_on;
    io::buffer out;
    expected<void, io::error> r;
    std::thread reader_side([&] {
        r = openpgp::decrypt_stream(io::reader(src), out, keys);
    });
    while (!waiting.load()) {
        std::this_thread::yield();
    }
    ASSERT_TRUE(state.primary.present) << "the key is there before the close";
    keys.front().close();
    const bool zeroed_while_waiting = !state.primary.present && state.subkeys.empty();
    go_on = true;
    reader_side.join();
    EXPECT_TRUE(zeroed_while_waiting) << "the close zeroed nothing while the stream waited for its data";
    ASSERT_TRUE(r.has_value()) << r.error().message().as_string_view();
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(out.data().data()), out.data().size()), text);
}

// --- the dying-state test (RULES 3.8; review 1001 O3, DESIGN 1035) -------------

namespace {
    std::atomic<int> dying_uses{0};   // a use run on a state dying in the same sweep
    std::atomic<int> dying_wrong{0};  // and answered otherwise than closed

    template<class H>
    const void* first_word(const H& h) noexcept {
        const void* p;
        std::memcpy(&p, reinterpret_cast<const unsigned char*>(&h), sizeof p);
        return p;
    }

    // A managed object whose destructor uses a key holder whose state is at
    // `state`; the answer counted when the state is dying then (on a state
    // a stale word kept one sweep longer the use is an ordinary one)
    std::atomic<int> holders{0};   // the holders not yet destroyed

    template<class X>
    struct UsesInItsDestructor {
        UsesInItsDestructor(X&& x, const void* state, bool (*use)(const X&)) noexcept
        : x(std::move(x))
        , state(state)
        , use(use) {
            ++holders;
        }

        ~UsesInItsDestructor() {
            if (sgcl::detail::dies_in_sweep(state)) {
                ++dying_uses;
                if (!use(x)) {
                    ++dying_wrong;
                }
            }
            --holders;
        }

        X x;
        const void* state;
        bool (*use)(const X&);
    };

    // The holder made, its key made in this frame alone (a handle's move
    // copies its word: the caller's frame keeps none), and the state named
    // to the sweep first
    template<class X>
    SGCL_NOINLINE void drop_beside(X (*make)(), const void* (*state)(const X&), bool (*use)(const X&)) {
        X x = make();
        const void* s = state(x);
        tracked_ptr<UsesInItsDestructor<X>> holder = make_tracked<UsesInItsDestructor<X>>(std::move(x), s, use);   // tracked: a unique_ptr would destroy it here
#if !defined(NDEBUG)
        sgcl::detail::sweep_first(s);   // the state destroyed before the holder's destructor runs
#endif
    }

    bool named_taken() noexcept {
#if !defined(NDEBUG)
        return sgcl::detail::swept_first();
#else
        return true;
#endif
    }

    template<class P>
    SGCL_ALWAYS_INLINE bool collect_until(P pred) {
        for (int i = 0; i < 30 && !pred(); ++i) {
            collector::clear_stack(SIZE_MAX);
            collector::force_collect(true);
        }
        return pred();
    }

    template<class X>
    void dying_rounds(X (*make)(), const void* (*state)(const X&), bool (*use)(const X&), const char* what) {
        dying_uses = 0;
        dying_wrong = 0;
        for (int round = 0; round < 4; ++round) {
            settle_heap();
            const int before = holders.load();
            drop_beside<X>(make, state, use);
            // the request taken as well: a state kept one sweep longer than
            // its holder (a stale word) dies in a later sweep, alone
            ASSERT_TRUE(collect_until([&] { return holders.load() == before && named_taken(); })) << what << ", round " << round;
        }
        EXPECT_EQ(dying_wrong.load(), 0) << what << ": a use on a dying state answered otherwise than closed";
#if !defined(NDEBUG)
        EXPECT_GE(dying_uses.load(), 1) << what << ": the use never ran on a dying state";
#endif
    }

    struct SealerAndSealed {
        sealer s;
        vector<byte> sealed;
    };

    SealerAndSealed dying_sealer() {
        auto s = value_of(sealer::from_key(bytes_of(KeyBytes)));
        auto sealed = s.seal(bytes_of("data"), "p");
        return SealerAndSealed{s, sealed};
    }

    const void* sealer_state(const SealerAndSealed& x) {
        return first_word(x.s);
    }

    bool sealer_use(const SealerAndSealed& x) {
        auto r = x.s.open(x.sealed, "p");
        return !r && r.error().code() == errc::closed;
    }

    jose::jwk dying_jwk() {
        return jose::jwk::symmetric(bytes_of(KeyBytes));
    }

    const void* jwk_state(const jose::jwk& k) {
        return first_word(k);
    }

    // a pkcs12 file's signing_key, the file's handle gone: the holder keeps
    // the key alone, which holds the file's state, and the key's
    // certificate (cms::sign, smime::sign)
    struct FileKey {
        x509::signing_key key;
        x509::certificate leaf;
        std::vector<byte> spki;   // the key's public half, plain: no handle that dies with the holder
        const void* state;
    };

    FileKey dying_file_key() {
        auto k = p256::private_key::generate();
        x509::chain chain;
        chain.push_back(value_of(x509::create_certificate({.common_name = "leaf"}, k)));
        auto file = pkcs12::encode(k, chain, secret_text("pw").as_span(), {.iterations = 1});
        auto p = value_of(pkcs12::parse(file, secret_text("pw").as_span()));
        const auto der = k.public_key().to_pkix_der();
        return FileKey{p.signing_key(), chain[0], std::vector<byte>(der.begin(), der.end()), crypto::detail::Pkcs12Access::state(p).get()};
    }

    const void* file_key_state(const FileKey& f) {
        return f.state;
    }

    template<class R>
    bool closed_error(const R& r) {
        return !r && r.error().code() == errc::closed;
    }

    template<class F>
    bool throws_closed(F f) {
        try {
            f();
            return false;
        } catch (const std::logic_error& e) {
            return std::string_view(e.what()).find("closed") != std::string_view::npos;
        }
    }

    // the library's own entry (SignerAccess::sign under its SignerUse)
    bool file_key_use(const FileKey& f) {
        const x509::detail::SignerUse use(f.key);
        return closed_error(x509::detail::SignerAccess::sign(use, bytes_of("data")));
    }

    // the public signing functions taking the key by reference: on the code
    // before each read the file's key (its public half) before the gate
    // (review D1 of round 2)
    bool file_key_self_signed(const FileKey& f) {
        return closed_error(x509::create_certificate({.common_name = "x"}, f.key));
    }

    bool file_key_issued(const FileKey& f) {
        return closed_error(x509::create_certificate({.common_name = "x"}, span<const byte>(f.spki.data(), f.spki.size()), f.leaf, f.key));
    }

    bool file_key_request(const FileKey& f) {
        return closed_error(x509::create_certificate_request({.common_name = "x"}, f.key));
    }

    bool file_key_cms(const FileKey& f) {
        return closed_error(cms::sign(bytes_of("data"), f.leaf, f.key));
    }

    bool file_key_smime(const FileKey& f) {
        return closed_error(smime::sign(bytes_of("Content-Type: text/plain\r\n\r\nx\r\n"), f.leaf, f.key));
    }

    bool file_key_encode(const FileKey& f) {
        return throws_closed([&] { (void)pkcs12::encode(f.key, x509::chain(), secret_text("pw").as_span()); });
    }

    bool file_key_public_half(const FileKey& f) {
        return throws_closed([&] { (void)f.key.public_key_der(); });
    }

    // a pkcs12 file's handle, the holder its only holder: a key and its
    // chain, or a secret bag (encode_secrets)
    struct File {
        pkcs12 file;
        const void* state;
    };

    File dying_key_file() {
        auto k = p256::private_key::generate();
        x509::chain chain;
        chain.push_back(value_of(x509::create_certificate({.common_name = "leaf"}, k)));
        auto bytes = pkcs12::encode(k, chain, secret_text("pw").as_span(), {.iterations = 1});
        auto p = value_of(pkcs12::parse(bytes, secret_text("pw").as_span()));
        return File{p, crypto::detail::Pkcs12Access::state(p).get()};
    }

    File dying_secret_file() {
        pkcs12::secret_entry entries[] = {{.name = "s", .algorithm = "2.16.840.1.101.3.4.1", .value = random::secret(32)}};
        auto bytes = pkcs12::encode_secrets(entries, secret_text("pw").as_span(), {.iterations = 1});
        auto p = value_of(pkcs12::parse(bytes, secret_text("pw").as_span()));
        return File{p, crypto::detail::Pkcs12Access::state(p).get()};
    }

    const void* file_state(const File& f) {
        return f.state;
    }

    bool file_signing_key(const File& f) {
        return throws_closed([&] { (void)f.file.signing_key(); });
    }

    bool file_key_pkcs8(const File& f) {
        return throws_closed([&] { (void)f.file.key_pkcs8(); });
    }

    bool file_identity(const File& f) {
        auto id = net::tls::identity::from_pkcs12(f.file);
        return !id && id.error().code() == errc::closed;
    }

    bool file_secret_at(const File& f) {
        return throws_closed([&] { (void)f.file.secret(size_t(0)); });
    }

    bool file_secret_named(const File& f) {
        return throws_closed([&] { (void)f.file.secret("s"); });
    }

    bool jwk_use(const jose::jwk& k) {
        try {
            (void)k.to_private_json();
            return false;
        } catch (const std::logic_error&) {
            return true;   // closed: no error channel
        }
    }
}

// A destructor the collector runs that uses a sealer, a jwk or a pkcs12
// file's signing_key whose state
// dies in the same sweep (destroyed first by sweep_first in assertion
// builds) answers closed and reads nothing of the state: the gate's
// dying-state test. On the code before, the sealer's use read the vector its
// destructor had emptied (review 1001 O3); the public signing functions read
// the file's key (its public half) before the gate: a null key, an abort in
// a build with assertions, SIGSEGV without (on c78a60836; DESIGN 1035 round 3)
TEST(CryptoKeyForms_Tests, AUseFromADyingDestructorAnswersClosed) {
    dying_rounds<SealerAndSealed>(&dying_sealer, &sealer_state, &sealer_use, "sealer::open");
    dying_rounds<jose::jwk>(&dying_jwk, &jwk_state, &jwk_use, "jwk::to_private_json");
    dying_rounds<FileKey>(&dying_file_key, &file_key_state, &file_key_use, "a pkcs12 file's signing_key");
    dying_rounds<FileKey>(&dying_file_key, &file_key_state, &file_key_self_signed, "x509::create_certificate (self-signed)");
    dying_rounds<FileKey>(&dying_file_key, &file_key_state, &file_key_issued, "x509::create_certificate (issued)");
    dying_rounds<FileKey>(&dying_file_key, &file_key_state, &file_key_request, "x509::create_certificate_request");
    dying_rounds<FileKey>(&dying_file_key, &file_key_state, &file_key_cms, "cms::sign");
    dying_rounds<FileKey>(&dying_file_key, &file_key_state, &file_key_smime, "smime::sign");
    dying_rounds<FileKey>(&dying_file_key, &file_key_state, &file_key_encode, "pkcs12::encode");
    dying_rounds<FileKey>(&dying_file_key, &file_key_state, &file_key_public_half, "signing_key::public_key_der");
}

// A destructor the collector runs that uses a pkcs12 file whose state dies
// in the same sweep (sweep_first in assertion builds) answers closed through
// every entry that reads the key or the secrets: the gate entered before the
// state is read. On c78a60836 signing_key(), key_pkcs8() (and so
// net::tls::identity::from_pkcs12) and secret(size_t) read the state before
// the gate: an abort in a build with assertions, without them "the file
// holds no private key" (errc::malformed through from_pkcs12) or a read of
// a destroyed vector (DESIGN 1035 round 3)
TEST(CryptoKeyForms_Tests, AFileFromADyingDestructorAnswersClosed) {
    dying_rounds<File>(&dying_key_file, &file_state, &file_signing_key, "pkcs12::signing_key");
    dying_rounds<File>(&dying_key_file, &file_state, &file_key_pkcs8, "pkcs12::key_pkcs8");
    dying_rounds<File>(&dying_key_file, &file_state, &file_identity, "net::tls::identity::from_pkcs12");
    dying_rounds<File>(&dying_secret_file, &file_state, &file_secret_at, "pkcs12::secret(size_t)");
    dying_rounds<File>(&dying_secret_file, &file_state, &file_secret_named, "pkcs12::secret(string_view)");
}
