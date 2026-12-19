//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The roads of net that code a secret as text through crypto's constant-time
// coder (DESIGN 1582) leave it in no plain block freed during the call
// (RULES 3.17, section 13 point 3; the freed-block watch, freed_watch.h):
// SCRAM's stored verifier read and written, a webhook's secret read for
// signing and verifying and a new one made, Basic's credentials written by
// a client and read by a server, an NKEY seed read for signing, an ACME
// external account's MAC key, and Digest's HA1. Where the result holds the
// secret by the API's design (a scram_credentials, a verifier's options)
// managed memory is not searched; elsewhere it is (tests/managed_scan.h).
// The TSIG key's text, the SSE-C key and the mail clients' lines have their
// watches in net_secrets_freed.cpp and mail_secrets_freed.cpp.
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/md5.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/encoding/base32.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/encoding/hex.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/http/webhook.h>
#include <sgcl/net/sasl.h>
#include <sgcl/time/datetime.h>
#include <src/net/acme/detail/jws_verify.h>
#include <src/net/http/detail/auth.h>
#include <src/net/nats/detail/protocol.h>
#include <tests/crypto/freed_watch.h>
#include <tests/managed_scan.h>
#include <tests/types.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

using namespace sgcl;

namespace {
    // 32 bytes of a fixed pattern: past any text kept inline once coded
    std::vector<uint8_t> pattern(size_t n, unsigned seed) {
        std::vector<uint8_t> b(n);
        uint32_t x = (0x9E3779B9u * (seed + 1)) ^ 0x54455854u;   // "TEXT": bytes no other test makes (package 1618)
        for (auto& c : b) {
            x ^= x << 13;
            x ^= x >> 17;
            x ^= x << 5;
            c = uint8_t(x);
        }
        return b;
    }

    span<const byte> view(const std::vector<uint8_t>& b) {
        return span<const byte>(reinterpret_cast<const byte*>(b.data()), b.size());
    }

    span<const byte> view(std::string_view s) {
        return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
    }

    // The oracle's base64 (encoding's codec, on the test's own data),
    // written into plain memory (encode_to): a managed string of the test's
    // own would stay on the heap and be found by the scan
    std::string b64(span<const byte> b) {
        std::string text(encoding::base64::standard.encoded_size(b.size()), '\0');
        text.resize(encoding::base64::standard.encode_to(span<char>(text.data(), text.size()), b));
        return text;
    }

    // The same with another of base64's codecs (url, raw_url), into plain
    // memory as well
    template<class Codec>
    std::string b64(const Codec& codec, span<const byte> b) {
        std::string text(codec.encoded_size(b.size()), '\0');
        text.resize(codec.encode_to(span<char>(text.data(), text.size()), b));
        return text;
    }

    // The blocks freed on this thread holding a piece of `piece` bytes of
    // the text while f runs
    template<class F>
    size_t freed_with(const std::string& text, size_t piece, F&& f) {
        crypto_test::begin_freed_watch(text.data(), text.size(), piece);
        f();
        return crypto_test::end_freed_watch();
    }

    // CRC-16/XMODEM (polynomial 0x1021, initial 0), bit by bit from its
    // definition: the check of an NKEY seed, little endian after its 34 bytes
    uint16_t crc16(const uint8_t* p, size_t n) {
        uint16_t crc = 0;
        for (size_t i = 0; i < n; ++i) {
            crc ^= uint16_t(p[i] << 8);
            for (int k = 0; k < 8; ++k) {
                crc = (crc & 0x8000) != 0 ? uint16_t((crc << 1) ^ 0x1021) : uint16_t(crc << 1);
            }
        }
        return crc;
    }
}

// scram_credentials::parse decodes the stored and server keys into wiping
// storage, to_string writes their base64 straight into its secret_text
TEST(NetTextSecretsFreed_Tests, ScramCredentialsLeaveNoKeyBehind) {
    const auto made = net::sasl::scram_credentials::derive("pencil of the test", net::sasl::scram_hash::sha256, vector<byte>(16, byte(7)), 4096);
    const crypto::secret_text text = made.to_string();
    const std::string stored = b64(made.stored_key.as_span());
    ASSERT_NE(text.as_string_view().find(stored), std::string_view::npos);
    bool parsed = false, same = false;
    const size_t freed = freed_with(stored, 16, [&] {
        auto back = net::sasl::scram_credentials::parse(text.as_string_view());
        parsed = back.has_value();
        if (parsed) {
            crypto::secret_text again = back->to_string();
            same = again.as_string_view() == text.as_string_view();
        }
    });
    EXPECT_TRUE(parsed);
    EXPECT_TRUE(same);
    EXPECT_EQ(freed, 0u);
}

// A webhook's secret: made, read for a signature and for a verification
TEST(NetTextSecretsFreed_Tests, WebhookSecretLeavesNoKeyBehind) {
    const std::vector<uint8_t> raw = pattern(32, 1);
    const std::string body64 = b64(view(raw));
    const crypto::secret_text secret(std::string_view("whsec_" + body64));
    const auto at = time::datetime::from_unix_milli(1700000000000, time::zone::utc());
    const std::string body = "{\"type\":\"test\"}";
    bool verified = false;
    const size_t freed = freed_with(body64, 16, [&] {
        const net::http::headers h = net::http::webhook::sign(secret, string("msg_1"), at, view(body));
        net::http::webhook::verify_options o;
        o.secrets.push_back(secret.clone());
        o.at = at;
        verified = net::http::webhook::verify(h, view(body), o).has_value();
    });
    EXPECT_TRUE(verified);
    EXPECT_EQ(freed, 0u);
    // a new secret: the text of its 32 random bytes, read back to them
    const crypto::secret_text made = net::http::webhook::make_secret();
    ASSERT_EQ(made.size(), 6u + 44u);
    EXPECT_TRUE(made.as_string_view().starts_with("whsec_"));
    auto decoded = encoding::base64::standard.decode(made.as_string_view().substr(6));
    ASSERT_TRUE(decoded);
    EXPECT_EQ(decoded->size(), 32u);
}

// Basic's credentials: the client's "Basic <base64>", the server's reading
// of it; neither the password nor its base64 in a freed block or managed
// memory
TEST(NetTextSecretsFreed_Tests, BasicCredentialsLeaveNoPasswordBehind) {
    const std::string password = "a password of the Basic watch, past inline";
    const std::string value64 = b64(view("alice:" + password));
    std::vector<managed_scan::bytes_t> patterns = {managed_scan::bytes_t(password.begin(), password.end()), managed_scan::bytes_t(value64.begin(), value64.end())};
    ASSERT_EQ(managed_scan::patterns_found(patterns), 0u);
    bool written = false, read = false;
    size_t freed = 0;
    const size_t managed = managed_scan::found_after(patterns, [&] {
        freed = freed_with(password, 12, [&] {
            const crypto::secret_text v = net::http::detail::basic_credentials("alice", password);
            written = v.as_string_view() == "Basic " + value64;
            auto c = net::http::detail::read_basic(v.as_string_view());
            read = c && c->user == "alice" && c->password.as_string_view() == password;
        });
    });
    EXPECT_TRUE(written);
    EXPECT_TRUE(read);
    EXPECT_EQ(freed, 0u);
    EXPECT_EQ(managed, 0u);
}

// An NKEY seed's text read into a secret<32> and a nonce signed with it
TEST(NetTextSecretsFreed_Tests, NkeySeedLeavesNoSeedBehind) {
    const std::vector<uint8_t> seed = pattern(32, 2);
    const uint8_t kind = 20 << 3;   // 'U', a user
    std::vector<uint8_t> raw(36);
    raw[0] = uint8_t(net::nats::detail::NkeySeedPrefix | kind >> 5);
    raw[1] = uint8_t((kind & 31) << 3);
    std::copy(seed.begin(), seed.end(), raw.begin() + 2);
    const uint16_t crc = crc16(raw.data(), 34);
    raw[34] = uint8_t(crc);
    raw[35] = uint8_t(crc >> 8);
    const auto nkey32 = encoding::base32::standard.without_padding();
    std::string text(nkey32.encoded_size(raw.size()), '\0');
    text.resize(nkey32.encode_to(span<char>(text.data(), text.size()), view(raw)));
    ASSERT_EQ(text.size(), 58u);
    ASSERT_EQ(text[0], 'S');
    std::vector<managed_scan::bytes_t> patterns = {managed_scan::bytes_t(text.begin(), text.end()), managed_scan::bytes_t(seed.begin(), seed.end())};
    bool read = false, signed_ok = false;
    size_t freed = 0;
    const size_t managed = managed_scan::found_after(patterns, [&] {
        freed = freed_with(text, 16, [&] {
            uint8_t k = 0;
            auto s = net::nats::detail::nats_seed(text, k);
            read = s && k == kind && std::equal(seed.begin(), seed.end(), reinterpret_cast<const uint8_t*>(s->bytes().data()));
            string pub, sig;
            signed_ok = net::nats::detail::nats_sign_nonce(text, "nonce-of-the-test", pub, sig) && pub.as_string_view().starts_with("U");
        });
    });
    EXPECT_TRUE(read);
    EXPECT_TRUE(signed_ok);
    EXPECT_EQ(freed, 0u);
    EXPECT_EQ(managed, 0u);
    // the seed's text in lower case, with its padding, or one character
    // changed is refused, as base32::standard.without_padding() refuses it
    uint8_t k = 0;
    std::string lower = text;
    const size_t letter = lower.find_first_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ", 1);
    ASSERT_NE(letter, std::string::npos);
    lower[letter] = char(lower[letter] | 0x20);
    EXPECT_FALSE(net::nats::detail::nats_seed(lower, k).has_value());
    EXPECT_FALSE(net::nats::detail::nats_seed(text + "==", k).has_value());
    std::string changed = text;
    changed[20] = changed[20] == 'A' ? 'B' : 'A';
    EXPECT_FALSE(net::nats::detail::nats_seed(changed, k).has_value());   // its check no longer matches
}

// An ACME external account's MAC key, unpadded and padded base64url
TEST(NetTextSecretsFreed_Tests, AcmeAccountMacKeyLeavesNoKeyBehind) {
    const std::vector<uint8_t> key = pattern(32, 3);
    // in plain memory: a managed text of the key, left on the heap, would be
    // found by a watch of the same process (package 1618)
    const std::string padded = b64(encoding::base64::url, view(key));
    const std::string raw = b64(encoding::base64::raw_url, view(key));
    ASSERT_NE(padded, raw);
    for (const std::string* text : {&raw, &padded}) {
        bool same = false;
        const size_t freed = freed_with(*text, 16, [&] {
            auto k = net::acme::detail::b64_decode_secret(*text);
            same = k && k->size() == 32 && std::equal(key.begin(), key.end(), reinterpret_cast<const uint8_t*>(k->as_span().data()));
        });
        EXPECT_TRUE(same) << *text;
        EXPECT_EQ(freed, 0u) << *text;
    }
    EXPECT_FALSE(net::acme::detail::b64_decode_secret("").has_value());
    EXPECT_EQ(raw + "=", padded);   // 32 bytes: one padding character
    EXPECT_FALSE(net::acme::detail::b64_decode_secret(raw + "==").has_value());
    EXPECT_FALSE(net::acme::detail::b64_decode_secret(padded.substr(0, 42) + "B=").has_value());   // bits past the data
}

// Digest's HA1, H(user:realm:password) in hex, password-equivalent for its
// realm (RFC 7616 section 5.2): neither the password nor HA1's digits in a
// freed block. HA1 by the test's own MD5 and hex (the oracle)
TEST(NetTextSecretsFreed_Tests, DigestHa1LeavesNoPasswordBehind) {
    const std::string password = "Circle Of Life, the watch's password";
    const auto d = crypto::md5::of(view("Mufasa:testrealm@host.com:" + password));
    const std::string ha1(encoding::hex::encode(span<const byte>(d.data(), d.size())).as_string_view());
    net::http::detail::DigestInput in{};
    in.algorithm = *net::http::detail::digest_algorithm("MD5");
    in.user = "Mufasa";
    in.realm = "testrealm@host.com";
    in.password = password;
    in.method = "GET";
    in.uri = "/dir/index.html";
    in.nonce = "dcd98b7102dd2f0e8b11d0f600bfb0c093";
    in.cnonce = "0a4f113b";
    in.nc = "00000001";
    in.qop = "auth";
    bool same = false;
    std::string response;
    const size_t freed = freed_with(ha1, 16, [&] {
        const crypto::secret_bytes h = net::http::detail::digest_ha1(in);
        same = std::string_view(reinterpret_cast<const char*>(h.as_span().data()), h.size()) == ha1;
        response = net::http::detail::digest_response(in);
    });
    EXPECT_TRUE(same);
    EXPECT_EQ(freed, 0u);
    // RFC 2617 section 3.5's example with this password differs; its own
    // password "Circle Of Life" gives the RFC's response
    in.password = "Circle Of Life";
    EXPECT_EQ(net::http::detail::digest_response(in), "6629fae49393a05397450978507c4ef1");
}
