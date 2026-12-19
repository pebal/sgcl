//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The text forms of a secret in constant time (src/crypto/detail/ct_text.h,
// DESIGN 1484): held equal, input by input, to encoding's codecs they
// replace on the secret paths — every text accepted and refused as
// base64::standard.lenient(), base64::standard (the strict form, an
// OpenSSH key file's) and base32::standard.without_padding().lenient()
// (of the text in upper case) accept and refuse it, the same
// bytes out, the same characters written — over generated texts and their
// damaged forms (a character changed to a line ending, the padding, one
// outside the alphabet; one dropped; padding added; the text cut), and
// bech32's characters against the alphabet of BIP 173 searched by
// std::strchr, the form it replaces. The forms net's credentials and keys
// take (DESIGN 1582) the same way: base64::url (padded, strict),
// base32::standard.without_padding() (strict, an NKEY seed's) and hex,
// each also with a character outside the alphabet at every place of short
// texts, the padding moved to every place and a short last group. Then the paths: a private key's PEM,
// an OpenPGP secret key's armor, an OTP secret and an age identity read
// back what they wrote. The paths' dudect series: secret_dudect.cpp.
#include <sgcl/core/expected.h>
#include <sgcl/crypto/age.h>
#include <sgcl/crypto/detail/key_pem.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/crypto/openpgp.h>
#include <sgcl/crypto/otp.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/rsa.h>
#include <sgcl/encoding/base32.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/encoding/hex.h>
#include <src/crypto/detail/ct_text.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>

using namespace sgcl;
namespace ct = sgcl::crypto::detail::ct_text;

namespace {
    using bytes_t = std::vector<unsigned char>;

    span<const byte> view(const void* p, size_t n) {
        return span<const byte>(static_cast<const byte*>(p), n);
    }

    span<const byte> view(const std::string& s) {
        return view(s.data(), s.size());
    }

    bytes_t random_bytes(std::mt19937_64& rng, size_t n) {
        bytes_t b(n);
        for (auto& x : b) {
            x = (unsigned char)rng();
        }
        return b;
    }

    // A text and its damaged forms: line endings put in, a character
    // changed to one of `swaps` or to any byte, one dropped, `tail` added,
    // the text cut
    std::vector<std::string> forms(std::mt19937_64& rng, const std::string& text, const std::string& swaps, const std::string& tail) {
        std::vector<std::string> out;
        std::string lined;
        for (char c : text) {
            if (rng() % 9 == 0) {
                lined += rng() % 2 ? "\n" : "\r\n";
            }
            lined += c;
        }
        if (rng() % 3 == 0) {
            lined += "\n";
        }
        out.push_back(text);
        out.push_back(lined);
        // a PEM's lines of 64, and the unbroken text with a character
        // changed: the runs of 64 the NEON road of base64 takes whole
        std::string pem;
        for (size_t at = 0; at < text.size(); at += 64) {
            pem += text.substr(at, 64);
            pem += '\n';
        }
        out.push_back(pem);
        if (!text.empty()) {
            std::string s = text;
            s[rng() % s.size()] = rng() % 4 == 0 ? char(rng()) : swaps[rng() % swaps.size()];
            out.push_back(s);
        }
        if (!lined.empty()) {
            for (int k = 0; k < 4; ++k) {
                std::string s = lined;
                const size_t at = rng() % s.size();
                s[at] = k == 3 ? char(rng()) : swaps[rng() % swaps.size()];
                out.push_back(s);
                std::string d = lined;
                d.erase(rng() % d.size(), 1);
                out.push_back(d);
            }
            out.push_back(lined.substr(0, rng() % lined.size()));
        }
        for (char c : tail) {
            out.push_back(lined + c);
            out.push_back(lined + "\n" + c);
        }
        return out;
    }

    // Short texts altered at every place: a character outside the alphabet
    // (each of `outside`) put there, the text's last character (its
    // padding, where it has one) moved there, and the text cut there (a
    // short last group)
    std::vector<std::string> every_place(const std::string& text, const std::string& outside) {
        std::vector<std::string> out;
        out.push_back(std::string());
        for (size_t at = 0; at < text.size(); ++at) {
            for (char c : outside) {
                std::string s = text;
                s[at] = c;
                out.push_back(s);
            }
            std::string moved = text.substr(0, text.size() - 1);
            moved.insert(at, 1, text.back());
            out.push_back(moved);
            out.push_back(text.substr(0, at));
        }
        return out;
    }

    std::string upper(std::string s) {
        for (char& c : s) {
            if (c >= 'a' && c <= 'z') {
                c = char(c - 'a' + 'A');
            }
        }
        return s;
    }
}

// Every form decodes as base64::standard.lenient() decodes it: the same
// answer, the same bytes
TEST(Crypto_CtText, Base64DecodesAsTheLenientCodec) {
    std::mt19937_64 rng(1484);
    const auto& codec = encoding::base64::standard.lenient();
    size_t accepted = 0, refused = 0;
    for (size_t round = 0; round < 3000; ++round) {
        const size_t n = round < 100 ? round : rng() % 400;
        const bytes_t data = random_bytes(rng, n);
        const std::string text(codec.encode(view(data.data(), data.size())).as_string_view());
        for (const auto& f : forms(rng, text, "=\n\r -_+/A\x80", "=A\n/")) {
            std::vector<byte> want(codec.max_decoded_size(f.size()) + 1), got(want.size());
            auto r = codec.decode_to(span<byte>(want.data(), want.size()), f);
            size_t written = 0;
            const bool ok = ct::base64_decode_lenient(f.data(), f.size(), reinterpret_cast<unsigned char*>(got.data()), &written);
            ASSERT_EQ(ok, r.has_value()) << '"' << f << '"';
            if (ok) {
                ASSERT_EQ(written, *r) << '"' << f << '"';
                ASSERT_TRUE(std::equal(got.begin(), got.begin() + ptrdiff_t(written), want.begin())) << '"' << f << '"';
                ++accepted;
            } else {
                ++refused;
            }
        }
    }
    // the cases of the codec's page, by name
    for (const char* f : {"", "Zg==", "Zm8=", "Zm9v", "Zg", "Q=", "QQ=x", "QQ==x", "QR==", "QQ", "QQ=", "QQ=\n=", "\n\r", "=", "====", "Zg==\n\n"}) {
        std::vector<byte> want(8), got(8);
        auto r = codec.decode_to(span<byte>(want.data(), want.size()), std::string_view(f));
        size_t written = 0;
        EXPECT_EQ(ct::base64_decode_lenient(f, std::strlen(f), reinterpret_cast<unsigned char*>(got.data()), &written), r.has_value()) << '"' << f << '"';
    }
    EXPECT_GT(accepted, 5000u);
    EXPECT_GT(refused, 5000u);
}

// A block of 64 characters, the NEON road's step, with every byte value at
// a place of each of its four registers and at its ends: refused, read or
// sent to the character loop (a line ending, the padding) as the codec
// answers
TEST(Crypto_CtText, Base64BlocksOfEveryByte) {
    const auto& codec = encoding::base64::standard.lenient();
    for (uint32_t c = 0; c < 256; ++c) {
        for (size_t at : {size_t(0), size_t(1), size_t(2), size_t(3), size_t(30), size_t(63)}) {
            for (size_t tail : {size_t(0), size_t(64), size_t(70)}) {
                std::string f(64 + tail, 'Q');
                f[at] = char(c);
                std::vector<byte> want(codec.max_decoded_size(f.size()) + 1), got(want.size());
                auto r = codec.decode_to(span<byte>(want.data(), want.size()), f);
                size_t written = 0;
                const bool ok = ct::base64_decode_lenient(f.data(), f.size(), reinterpret_cast<unsigned char*>(got.data()), &written);
                ASSERT_EQ(ok, r.has_value()) << c << ' ' << at << ' ' << tail;
                if (ok) {
                    ASSERT_EQ(written, *r);
                    ASSERT_TRUE(std::equal(got.begin(), got.begin() + ptrdiff_t(written), want.begin())) << c << ' ' << at;
                }
            }
        }
    }
}

// The strict form (an OpenSSH key file's, DESIGN 1579) decodes as
// base64::standard itself: a line ending refused as a character outside the
// alphabet, bits past the data in the last character refused. The forms
// above, and every value of the last character before one and two padding
// characters, at a group's start and after a block of 64
TEST(Crypto_CtText, Base64StrictDecodesAsTheStrictCodec) {
    std::mt19937_64 rng(1579);
    const auto& codec = encoding::base64::standard;
    size_t accepted = 0, refused = 0;
    auto same = [&](const std::string& f) {
        std::vector<byte> want(codec.max_decoded_size(f.size()) + 1), got(want.size());
        auto r = codec.decode_to(span<byte>(want.data(), want.size()), f);
        size_t written = 0;
        const bool ok = ct::base64_decode_strict(f.data(), f.size(), reinterpret_cast<unsigned char*>(got.data()), &written);
        ASSERT_EQ(ok, r.has_value()) << '"' << f << '"';
        if (ok) {
            ASSERT_EQ(written, *r) << '"' << f << '"';
            ASSERT_TRUE(std::equal(got.begin(), got.begin() + ptrdiff_t(written), want.begin())) << '"' << f << '"';
            ++accepted;
        } else {
            ++refused;
        }
    };
    for (size_t round = 0; round < 3000; ++round) {
        const size_t n = round < 100 ? round : rng() % 400;
        const bytes_t data = random_bytes(rng, n);
        const std::string text(codec.encode(view(data.data(), data.size())).as_string_view());
        for (const auto& f : forms(rng, text, "=\n\r -_+/A\x80", "=A\n/")) {
            same(f);
        }
    }
    static constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    for (const std::string lead : {std::string(), std::string(64, 'Q'), std::string(68, 'w')}) {
        for (int v = 0; v < 64; ++v) {
            same(lead + "Q" + alphabet[v] + "==");
            same(lead + "QQ" + alphabet[v] + "=");
        }
    }
    for (const char* f : {"", "Zg==", "Zm8=", "Zm9v", "Zg", "Q=", "QQ=x", "QQ==x", "QR==", "QQ", "QQ=", "QQ=\n=", "\n\r", "=", "====", "Zg==\n\n", "Zm9v\n", "Zh==", "Zm9=", " Zm9v"}) {
        same(f);
    }
    EXPECT_GT(accepted, 3000u);
    EXPECT_GT(refused, 5000u);
}

TEST(Crypto_CtText, Base64EncodesAsTheCodec) {
    std::mt19937_64 rng(2);
    for (size_t n = 0; n < 300; ++n) {
        const bytes_t data = random_bytes(rng, n);
        const std::string want(encoding::base64::standard.encode(view(data.data(), n)).as_string_view());
        std::string got(want.size() + 4, '\0');
        ASSERT_EQ(ct::base64_encode(data.data(), n, got.data()), want.size()) << n;
        got.resize(want.size());
        ASSERT_EQ(got, want) << n;
    }
    // every value's character
    static constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    for (uint32_t v = 0; v < 64; ++v) {
        EXPECT_EQ(ct::base64_char(v), alphabet[v]) << v;
        uint32_t bad = 0;
        EXPECT_EQ(ct::base64_value(uint8_t(alphabet[v]), bad), v);
        EXPECT_EQ(bad, 0u);
    }
    for (uint32_t c = 0; c < 256; ++c) {
        uint32_t bad = 0;
        (void)ct::base64_value(c, bad);
        EXPECT_EQ(bad != 0, c == 0 || std::strchr(alphabet, int(c)) == nullptr) << c;
    }
}

// Every form decodes as base32::standard.without_padding().lenient()
// decodes it in upper case, the OTP secret's reading before
TEST(Crypto_CtText, Base32DecodesAsTheLenientCodecInUpperCase) {
    std::mt19937_64 rng(3);
    const auto codec = encoding::base32::standard.without_padding().lenient();
    size_t accepted = 0, refused = 0;
    for (size_t round = 0; round < 3000; ++round) {
        const size_t n = round < 100 ? round : rng() % 200;
        const bytes_t data = random_bytes(rng, n);
        std::string text(codec.encode(view(data.data(), data.size())).as_string_view());
        if (round % 2) {
            for (char& c : text) {
                if (rng() % 2 && c >= 'A' && c <= 'Z') {
                    c = char(c - 'A' + 'a');
                }
            }
        }
        for (const auto& f : forms(rng, text, "=\n\r 1890aZ\x80", "A2=\n7")) {
            const std::string u = upper(f);
            std::vector<byte> want(codec.max_decoded_size(f.size()) + 1), got(want.size());
            auto r = codec.decode_to(span<byte>(want.data(), want.size()), u);
            size_t written = 0;
            const bool ok = ct::base32_decode_lenient(f.data(), f.size(), reinterpret_cast<unsigned char*>(got.data()), &written);
            ASSERT_EQ(ok, r.has_value()) << '"' << f << '"';
            if (ok) {
                ASSERT_EQ(written, *r) << '"' << f << '"';
                ASSERT_TRUE(std::equal(got.begin(), got.begin() + ptrdiff_t(written), want.begin())) << '"' << f << '"';
                ++accepted;
            } else {
                ++refused;
            }
        }
    }
    EXPECT_GT(accepted, 5000u);
    EXPECT_GT(refused, 5000u);
}

TEST(Crypto_CtText, Base32EncodesAsTheCodec) {
    std::mt19937_64 rng(4);
    const auto codec = encoding::base32::standard.without_padding();
    for (size_t n = 0; n < 200; ++n) {
        const bytes_t data = random_bytes(rng, n);
        const std::string want(codec.encode(view(data.data(), n)).as_string_view());
        std::string got(want.size() + 8, '\0');
        ASSERT_EQ(ct::base32_encode(data.data(), n, got.data()), want.size()) << n;
        got.resize(want.size());
        ASSERT_EQ(got, want) << n;
    }
}

// bech32's 32 characters (BIP 173) both ways, and every other byte refused,
// against the alphabet searched by std::strchr
TEST(Crypto_CtText, Bech32CharactersAsTheAlphabet) {
    static constexpr char alphabet[] = "qpzry9x8gf2tvdw0s3jn54khce6mua7l";
    for (uint32_t v = 0; v < 32; ++v) {
        EXPECT_EQ(ct::bech32_char(v), alphabet[v]) << v;
    }
    for (uint32_t c = 0; c < 256; ++c) {
        uint32_t bad = 0;
        const uint32_t v = ct::bech32_value(c, bad);
        const char* at = c ? std::strchr(alphabet, int(c)) : nullptr;
        ASSERT_EQ(bad == 0, at != nullptr) << c;
        if (at) {
            EXPECT_EQ(v, uint32_t(at - alphabet)) << c;
        }
    }
}

// The paths read back what they write: a private key's PEM of each kind,
// an OpenPGP secret key's armor, an OTP key's URI, an age identity
TEST(Crypto_CtText, SecretPathsRoundTrip) {
    for (int i = 0; i < 4; ++i) {
        auto rsa = crypto::rsa::private_key::generate(2048);
        auto pem = rsa.to_pem();
        auto back = crypto::rsa::private_key::from_pem(view(pem.as_string_view().data(), pem.as_string_view().size()));
        ASSERT_TRUE(back) << back.error().message().as_string_view();
        EXPECT_TRUE(back->public_key() == rsa.public_key());
        auto p = crypto::p256::private_key::generate();
        auto ppem = p.to_pem();
        auto pback = crypto::p256::private_key::from_pem(view(ppem.as_string_view().data(), ppem.as_string_view().size()));
        ASSERT_TRUE(pback);
        EXPECT_TRUE(pback->public_key() == p.public_key());
        auto e = crypto::ed25519::private_key::generate();
        auto epem = e.to_pem();
        auto eback = crypto::ed25519::private_key::from_pem(view(epem.as_string_view().data(), epem.as_string_view().size()));
        ASSERT_TRUE(eback);
        EXPECT_TRUE(*eback == e);
    }
    crypto::openpgp::key_options o;
    o.user_ids.push_back(string("ct <ct@example.org>"));
    auto key = crypto::openpgp::secret_key::generate(o);
    auto armor = key.to_armor();
    auto kback = crypto::openpgp::secret_key::parse(view(armor.as_string_view().data(), armor.as_string_view().size()));
    ASSERT_TRUE(kback) << kback.error().message().as_string_view();
    EXPECT_EQ(kback->to_armor().as_string_view(), armor.as_string_view());
    for (size_t n : {size_t(10), size_t(20), size_t(32), size_t(64)}) {
        crypto::otp_key k;
        k.secret = crypto::random::secret(n);
        k.account = string("ct");
        auto uri = k.to_uri();
        auto parsed = crypto::otp_key::parse(uri.as_string_view());
        ASSERT_TRUE(parsed) << n;
        EXPECT_TRUE(parsed->secret.as_span().size() == n &&
                    std::memcmp(parsed->secret.as_span().data(), k.secret.as_span().data(), n) == 0) << n;
    }
    auto id = crypto::age::identity::generate();
    auto text = id.to_secret_text();
    auto idback = crypto::age::identity::parse(view(text.as_string_view().data(), text.as_string_view().size()));
    ASSERT_TRUE(idback);
    EXPECT_EQ(idback->to_recipient().to_string(), id.to_recipient().to_string());
}

namespace {
    // One form against its codec: the same answer and the same bytes; the
    // counts of what was accepted and refused
    struct Differential {
        const char* name;
        size_t accepted = 0, refused = 0;

        template<class Codec, class Decode>
        void same(const Codec& codec, const std::string& f, Decode decode) {
            std::vector<byte> want(codec.max_decoded_size(f.size()) + 1), got(want.size());
            auto r = codec.decode_to(span<byte>(want.data(), want.size()), f);
            size_t written = 0;
            const bool ok = decode(f.data(), f.size(), reinterpret_cast<unsigned char*>(got.data()), &written);
            ASSERT_EQ(ok, r.has_value()) << name << " \"" << f << '"';
            if (ok) {
                ASSERT_EQ(written, *r) << name << " \"" << f << '"';
                ASSERT_TRUE(std::equal(got.begin(), got.begin() + ptrdiff_t(written), want.begin())) << name << " \"" << f << '"';
                ++accepted;
            } else {
                ++refused;
            }
        }

        ~Differential() {
            std::printf("differential %s: accepted %zu refused %zu\n", name, accepted, refused);
        }
    };
}

// base64url with the padding (RFC 4648 §5) decodes as base64::url, strictly
// (an ACME external account's MAC key as some CAs print it, DESIGN 1582):
// the generated texts and their damaged forms, every place of short texts,
// every value of the last character before the padding, and a block of 64
// with every byte at the NEON road's places
TEST(Crypto_CtText, Base64UrlStrictDecodesAsTheUrlCodec) {
    std::mt19937_64 rng(1582);
    const auto& codec = encoding::base64::url;
    Differential d{"base64url strict"};
    auto decode = [](const char* t, size_t n, unsigned char* o, size_t* w) { return ct::base64url_decode_strict(t, n, o, w); };
    for (size_t round = 0; round < 3000; ++round) {
        const size_t n = round < 100 ? round : rng() % 400;
        const bytes_t data = random_bytes(rng, n);
        const std::string text(codec.encode(view(data.data(), data.size())).as_string_view());
        for (const auto& f : forms(rng, text, "=\n\r -_+/A\x80", "=A\n_")) {
            d.same(codec, f, decode);
        }
        if (round < 40 && !text.empty()) {
            for (const auto& f : every_place(text, "=+/\n!\x80")) {
                d.same(codec, f, decode);
            }
        }
    }
    static constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    for (const std::string lead : {std::string(), std::string(64, 'Q'), std::string(68, 'w')}) {
        for (int v = 0; v < 64; ++v) {
            d.same(codec, lead + "Q" + alphabet[v] + "==", decode);
            d.same(codec, lead + "QQ" + alphabet[v] + "=", decode);
        }
    }
    for (uint32_t c = 0; c < 256; ++c) {
        for (size_t at : {size_t(0), size_t(1), size_t(2), size_t(3), size_t(30), size_t(63)}) {
            for (size_t tail : {size_t(0), size_t(64), size_t(70)}) {
                std::string f(64 + tail, 'Q');
                f[at] = char(c);
                d.same(codec, f, decode);
            }
        }
    }
    EXPECT_GT(d.accepted, 3000u);
    EXPECT_GT(d.refused, 5000u);
}

TEST(Crypto_CtText, Base64UrlEncodesAsTheCodec) {
    std::mt19937_64 rng(5);
    for (size_t n = 0; n < 300; ++n) {
        const bytes_t data = random_bytes(rng, n);
        const std::string want(encoding::base64::url.encode(view(data.data(), n)).as_string_view());
        std::string got(want.size() + 4, '\0');
        ASSERT_EQ(ct::base64_encode<true>(data.data(), n, got.data()), want.size()) << n;
        got.resize(want.size());
        ASSERT_EQ(got, want) << n;
    }
    static constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    for (uint32_t v = 0; v < 64; ++v) {
        EXPECT_EQ(ct::base64_char<true>(v), alphabet[v]) << v;
    }
    for (uint32_t c = 0; c < 256; ++c) {
        uint32_t bad = 0;
        const uint32_t v = ct::base64_value<true>(c, bad);
        const char* at = c ? std::strchr(alphabet, int(c)) : nullptr;
        ASSERT_EQ(bad == 0, at != nullptr) << c;
        if (at) {
            EXPECT_EQ(v, uint32_t(at - alphabet)) << c;
        }
    }
}

// The strict standard form (net's credentials and keys) at every place of
// short texts too, beside the generated forms of the test above
TEST(Crypto_CtText, Base64StrictAtEveryPlace) {
    std::mt19937_64 rng(15821);
    const auto& codec = encoding::base64::standard;
    Differential d{"base64 strict, every place"};
    auto decode = [](const char* t, size_t n, unsigned char* o, size_t* w) { return ct::base64_decode_strict(t, n, o, w); };
    for (size_t n = 1; n < 40; ++n) {
        const bytes_t data = random_bytes(rng, n);
        const std::string text(codec.encode(view(data.data(), data.size())).as_string_view());
        for (const auto& f : every_place(text, "=-_\n\r !\x80")) {
            d.same(codec, f, decode);
        }
    }
    EXPECT_GT(d.accepted, 30u);
    EXPECT_GT(d.refused, 3000u);
}

// The strict base32 of an NKEY seed decodes as
// base32::standard.without_padding() itself: upper case alone, '=' and a
// line ending outside the alphabet, a last group of 1, 3 or 6 refused, bits
// past the data in the last character refused
TEST(Crypto_CtText, Base32StrictDecodesAsTheStrictCodec) {
    std::mt19937_64 rng(1583);
    const auto codec = encoding::base32::standard.without_padding();
    Differential d{"base32 strict"};
    auto decode = [](const char* t, size_t n, unsigned char* o, size_t* w) { return ct::base32_decode_strict(t, n, o, w); };
    for (size_t round = 0; round < 3000; ++round) {
        const size_t n = round < 100 ? round : rng() % 200;
        const bytes_t data = random_bytes(rng, n);
        std::string text(codec.encode(view(data.data(), data.size())).as_string_view());
        if (round % 5 == 1 && !text.empty()) {
            text[rng() % text.size()] |= 0x20;   // a letter in lower case (a digit stays)
        }
        for (const auto& f : forms(rng, text, "=\n\r 1890aZ\x80", "A2=\n7")) {
            d.same(codec, f, decode);
        }
        if (round < 40 && !text.empty()) {
            for (const auto& f : every_place(text, "=a18\n!\x80")) {
                d.same(codec, f, decode);
            }
        }
    }
    static constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";
    for (size_t len : {size_t(2), size_t(4), size_t(5), size_t(7), size_t(10), size_t(58)}) {
        for (int v = 0; v < 32; ++v) {
            std::string f(len - 1, 'B');
            f += alphabet[v];
            d.same(codec, f, decode);
        }
    }
    for (uint32_t c = 0; c < 256; ++c) {
        for (size_t at : {size_t(0), size_t(7), size_t(57)}) {
            std::string f(58, 'A');
            f[at] = char(c);
            d.same(codec, f, decode);
        }
    }
    EXPECT_GT(d.accepted, 3000u);
    EXPECT_GT(d.refused, 5000u);
}

// hex both ways as encoding::hex: lower-case digits written, either case
// read, an odd length or a character that is not a digit refused
TEST(Crypto_CtText, HexAsTheCodec) {
    std::mt19937_64 rng(1584);
    for (size_t n = 0; n < 200; ++n) {
        const bytes_t data = random_bytes(rng, n);
        const std::string want(encoding::hex::encode(view(data.data(), n)).as_string_view());
        std::string got(2 * n, '\0');
        ct::hex_encode(data.data(), n, got.data());
        ASSERT_EQ(got, want) << n;
    }
    static constexpr char digits[] = "0123456789abcdef";
    for (uint32_t v = 0; v < 16; ++v) {
        EXPECT_EQ(ct::hex_char(v), digits[v]) << v;
    }
    for (uint32_t c = 0; c < 256; ++c) {
        uint32_t bad = 0;
        const uint32_t v = ct::hex_value(c, bad);
        const char lower = char(c >= 'A' && c <= 'Z' ? c + 32 : c);
        const char* at = c ? std::strchr(digits, lower) : nullptr;
        ASSERT_EQ(bad == 0, at != nullptr) << c;
        if (at) {
            EXPECT_EQ(v, uint32_t(at - digits)) << c;
        }
    }
    // hex::decode itself, with decode_to's shape
    struct HexCodec {
        size_t max_decoded_size(size_t n) const noexcept {
            return n / 2;
        }
        expected<size_t, encoding::error> decode_to(span<byte> out, std::string_view text) const {
            auto r = encoding::hex::decode(text);
            if (!r) {
                return unexpected(r.error());
            }
            std::copy(r->begin(), r->end(), out.begin());
            return r->size();
        }
    } codec;
    Differential d{"hex"};
    auto decode = [](const char* t, size_t n, unsigned char* o, size_t* w) { return ct::hex_decode(t, n, o, w); };
    for (size_t round = 0; round < 3000; ++round) {
        const size_t n = round < 100 ? round : rng() % 200;
        const bytes_t data = random_bytes(rng, n);
        std::string text(encoding::hex::encode(view(data.data(), n)).as_string_view());
        if (round % 2) {
            for (char& c : text) {
                if (rng() % 2 && c >= 'a' && c <= 'f') {
                    c = char(c - 32);
                }
            }
        }
        for (const auto& f : forms(rng, text, "gG \n:/@`F0", "0a\nG")) {
            d.same(codec, f, decode);
        }
        if (round < 40 && !text.empty()) {
            for (const auto& f : every_place(text, "gG:/@`\n\x80")) {
                d.same(codec, f, decode);
            }
        }
    }
    for (uint32_t c = 0; c < 256; ++c) {
        for (size_t at : {size_t(0), size_t(1), size_t(63)}) {
            std::string f(64, 'a');
            f[at] = char(c);
            d.same(codec, f, decode);
        }
    }
    EXPECT_GT(d.accepted, 3000u);
    EXPECT_GT(d.refused, 5000u);
}
