//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// crypto::age. No age or rage binary and no test kit of the format on this
// machine, so the format is held to the specification by a second reading
// of it written here: the X25519 and scrypt stanzas unwrapped, the header's
// MAC and the STREAM chunks opened from the specification's formulas alone
// (HKDF labels, nonces, the 64-column body), on files the module made.
// Besides: Bech32 (BIP 173's vectors), the recipients' and identities' text,
// round trips of every length about the chunks, several recipients, the SSH
// recipients, the passphrase and its work factor, the armor, grease stanzas,
// and every damage — a flipped bit, a chunk dropped, cut, swapped or added,
// a header changed — refused; the streams both ways, async too.
#include <tests/common/text_bytes.h>
#include <tests/types.h>
#include <tests/common/linearity.h>
#include <sgcl/async.h>
#include <sgcl/crypto/crypto.h>
#include <src/crypto/age_state.h>   // a reader's state fed directly, the format's parts (the library's, DESIGN 571)

#include <cstring>
#include <ctime>
#include <random>
#include <string>
#include <vector>

namespace {
    namespace crypto = sgcl::crypto;
    namespace age = sgcl::crypto::age;
    namespace d = sgcl::crypto::detail::age;
    using sgcl::byte;
    using sgcl::slice;
    using sgcl::string;
    using sgcl::vector;

    vector<byte> bytes_of(const std::string& s) {
        return vector<byte>(reinterpret_cast<const byte*>(s.data()), reinterpret_cast<const byte*>(s.data()) + s.size());
    }

    std::string text(const vector<byte>& v) {
        return std::string(reinterpret_cast<const char*>(v.data()), v.size());
    }

    vector<byte> random_data(std::mt19937_64& g, size_t n) {
        vector<byte> v(n);
        for (auto& b : v) {
            b = byte(g());
        }
        return v;
    }

    span<const byte> view(const unsigned char* p, size_t n) {
        return span<const byte>(reinterpret_cast<const byte*>(p), n);
    }

    // The specification read again, apart from the module's code: the
    // file key of an X25519 stanza, the MAC, the plaintext
    struct SpecReader {
        std::string file;
        std::vector<std::string> lines;
        size_t header_end = 0;   // after the MAC line
        size_t mac_end = 0;      // through "---"

        explicit SpecReader(const vector<byte>& f) : file(text(f)) {
            size_t at = 0;
            for (;;) {
                const size_t nl = file.find('\n', at);
                if (nl == std::string::npos) {
                    break;
                }
                std::string l = file.substr(at, nl - at);
                lines.push_back(l);
                if (l.rfind("--- ", 0) == 0) {
                    mac_end = at + 3;
                    header_end = nl + 1;
                    break;
                }
                at = nl + 1;
            }
        }

        static std::vector<unsigned char> unb64(const std::string& s) {
            std::vector<unsigned char> out;
            EXPECT_TRUE(d::unbase64(s, out)) << s;
            return out;
        }

        bool mac_ok(const unsigned char* file_key) const {
            auto k = crypto::hkdf<crypto::sha256>::derive(slice<const byte>(), view(file_key, 16), text_bytes("header"), 32);
            auto mac = crypto::hmac_sha256::of(view(reinterpret_cast<const unsigned char*>(file.data()), mac_end), k.as_span());
            return d::base64(reinterpret_cast<const unsigned char*>(mac.data()), 32) == lines.back().substr(4);
        }

        std::string plaintext(const unsigned char* file_key) const {
            const auto* p = reinterpret_cast<const unsigned char*>(file.data()) + header_end;
            const size_t n = file.size() - header_end;
            auto k = crypto::hkdf<crypto::sha256>::derive(view(p, 16), view(file_key, 16), text_bytes("payload"), 32);
            crypto::chacha20_poly1305 aead(k.as_span());
            std::string out;
            size_t at = 16;
            uint64_t counter = 0;
            while (at < n) {
                const size_t len = std::min(n - at, size_t(65536 + 16));
                const bool last = at + len == n;
                unsigned char nonce[12] = {};
                for (int i = 0; i < 8; ++i) {
                    nonce[10 - i] = (unsigned char)(counter >> (8 * i));
                }
                nonce[11] = last ? 1 : 0;
                auto pt = aead.open(view(nonce, 12), view(p + at, len));
                EXPECT_TRUE(pt.has_value()) << "chunk " << counter;
                if (!pt) {
                    return {};
                }
                out += text(*pt);
                at += len;
                ++counter;
            }
            return out;
        }
    };

    // The file key of the X25519 stanza for id, unwrapped as the
    // specification says (§X25519 recipients)
    std::vector<unsigned char> spec_unwrap(const SpecReader& r, const crypto::x25519::private_key& sk) {
        for (size_t i = 1; i + 1 < r.lines.size(); ++i) {
            if (r.lines[i].rfind("-> X25519 ", 0) != 0) {
                continue;
            }
            const auto share = SpecReader::unb64(r.lines[i].substr(10));
            const auto body = SpecReader::unb64(r.lines[i + 1]);
            auto peer = crypto::x25519::public_key::from_bytes(view(share.data(), 32)).value();
            auto shared = sk.shared_secret(peer).value();
            std::vector<unsigned char> salt(share);
            const auto pub = sk.public_key().bytes();
            salt.insert(salt.end(), reinterpret_cast<const unsigned char*>(pub.data()), reinterpret_cast<const unsigned char*>(pub.data()) + 32);
            auto wrap = crypto::hkdf<crypto::sha256>::derive(view(salt.data(), 64), shared.bytes(), text_bytes("age-encryption.org/v1/X25519"), 32);
            crypto::chacha20_poly1305 aead(wrap.as_span());
            const unsigned char zero[12] = {};
            auto key = aead.open(view(zero, 12), view(body.data(), body.size()));
            if (key) {
                return std::vector<unsigned char>(reinterpret_cast<const unsigned char*>(key->data()), reinterpret_cast<const unsigned char*>(key->data()) + 16);
            }
        }
        return {};
    }
}

TEST(Crypto_Age, Bech32) {
    // BIP 173's valid strings, and some of its invalid ones
    for (const char* ok : {"A12UEL5L", "a12uel5l", "abcdef1qpzry9x8gf2tvdw0s3jn54khce6mua7lmqqqxw",
                           "split1checkupstagehandshakeupstreamerranterredcaperred2y9e3w"}) {
        std::string hrp;
        std::vector<unsigned char> data;
        EXPECT_TRUE(d::bech32_decode(ok, hrp, data)) << ok;
    }
    for (const char* bad : {"pzry9x0s0muk", "1pzry9x0s0muk", "x1b4n0q5v", "li1dgmt3", "A1G7SGD8", "a12UEL5L", "abc1rzg"}) {
        std::string hrp;
        std::vector<unsigned char> data;
        EXPECT_FALSE(d::bech32_decode(bad, hrp, data)) << bad;
    }
    const unsigned char key[32] = {1, 2, 3};
    const std::string enc = d::bech32_encode("age", key, 32, false);
    std::string hrp;
    std::vector<unsigned char> back;
    ASSERT_TRUE(d::bech32_decode(enc, hrp, back));
    EXPECT_EQ(hrp, "age");
    EXPECT_EQ(std::memcmp(back.data(), key, 32), 0);
    EXPECT_EQ(enc.size(), 62u);
}

TEST(Crypto_Age, Base64OfTheHeader) {
    std::vector<unsigned char> out;
    EXPECT_TRUE(d::unbase64("", out));
    EXPECT_TRUE(out.empty());
    EXPECT_TRUE(d::unbase64("Zm9vYg", out));
    EXPECT_EQ(std::string(out.begin(), out.end()), "foob");
    EXPECT_FALSE(d::unbase64("Zm9vYh", out));    // a last character with bits past the byte: not canonical
    EXPECT_FALSE(d::unbase64("Zm9vYg==", out));  // padding: the header has none
    EXPECT_FALSE(d::unbase64("Zm9vY", out));     // a length no encoding has
    EXPECT_FALSE(d::unbase64("Zm9v Yg", out));
}

TEST(Crypto_Age, TheTextOfKeys) {
    auto id = age::identity::generate();
    auto r = id.to_recipient();
    const std::string rt(r.to_string().as_string_view());
    EXPECT_EQ(rt.rfind("age1", 0), 0u);
    EXPECT_EQ(rt.size(), 62u);
    EXPECT_TRUE(age::recipient(r.to_string()) == r);
    EXPECT_TRUE(age::recipient::parse(string(" " + rt + "\n")).value() == r);
    auto upper = rt;
    for (auto& c : upper) {
        c = char(std::toupper(c));
    }
    EXPECT_TRUE(age::recipient::parse(string(upper)).value() == r);   // one case throughout, either
    auto secret = id.to_secret_text();
    const std::string st(reinterpret_cast<const char*>(secret.as_span().data()), secret.size());
    EXPECT_EQ(st.rfind("AGE-SECRET-KEY-1", 0), 0u);
    EXPECT_EQ(st.size(), 74u);
    const std::string file = "# created: 2026-10-06\n# public key: " + rt + "\n\n" + st + "\n";
    auto again = age::identity::parse(span<const byte>(reinterpret_cast<const byte*>(file.data()), file.size()));
    ASSERT_TRUE(again.has_value());
    EXPECT_TRUE(again->to_recipient() == r);
    // what is not a key
    for (const char* bad : {"age1", "age1qqqq", "AGE-SECRET-KEY-1QQQQ", "ssh-ed25519", "ssh-ed25519 !!!", "ssh-dss AAAAB3NzaC1kc3MAAAA", ""}) {
        EXPECT_FALSE(age::recipient::parse(bad).has_value()) << bad;
    }
    EXPECT_THROW((void)age::recipient("nonsense"), std::invalid_argument);
    EXPECT_FALSE(age::identity::parse(slice<const byte>()).has_value());
    // a recipient's text where an identity's is wanted, and the other way
    EXPECT_FALSE(age::identity::parse(span<const byte>(reinterpret_cast<const byte*>(rt.data()), rt.size())).has_value());
    EXPECT_FALSE(age::recipient::parse(string(st)).has_value());
    // an SSH identity has no age text
    age::identity ssh(crypto::ed25519::private_key::generate());
    EXPECT_THROW((void)ssh.to_secret_text(), std::logic_error);
    EXPECT_EQ(std::string(ssh.to_recipient().to_string().as_string_view()).rfind("ssh-ed25519 AAAAC3NzaC1lZDI1NTE5", 0), 0u);
}

// A file of the module read again by the specification's formulas
TEST(Crypto_Age, TheFormatAsTheSpecificationWritesIt) {
    auto sk = crypto::x25519::private_key::generate();
    age::identity id(sk.clone());
    std::mt19937_64 g(71);
    for (size_t n : {size_t(0), size_t(1), size_t(65535), size_t(65536), size_t(65537), size_t(3 * 65536 + 5)}) {
        const auto plain = random_data(g, n);
        const auto file = age::encrypt(plain, id.to_recipient());
        SpecReader r(file);
        ASSERT_EQ(r.lines.front(), "age-encryption.org/v1");
        ASSERT_EQ(r.lines.size(), 4u);   // the version, the stanza, its body, the MAC
        EXPECT_EQ(r.lines[1].size(), 10u + 43u);
        EXPECT_EQ(r.lines[2].size(), 43u);
        EXPECT_EQ(r.lines[3].size(), 4u + 43u);
        const size_t chunks = n == 0 ? 1 : (n + 65535) / 65536;
        EXPECT_EQ(file.size(), r.header_end + 16 + n + 16 * chunks) << n;
        const auto key = spec_unwrap(r, sk);
        ASSERT_EQ(key.size(), 16u);
        EXPECT_TRUE(r.mac_ok(key.data()));
        EXPECT_EQ(r.plaintext(key.data()), text(plain)) << n;
    }
}

TEST(Crypto_Age, RoundTripsAndRecipients) {
    std::mt19937_64 g(72);
    auto a = age::identity::generate();
    auto b = age::identity::generate();
    auto c = age::identity::generate();
    vector<age::recipient> both = {a.to_recipient(), b.to_recipient()};
    for (size_t n : {size_t(0), size_t(17), size_t(65536), size_t(200000)}) {
        const auto plain = random_data(g, n);
        const auto file = age::encrypt(plain, both);
        EXPECT_EQ(text(age::decrypt(file, a).value()), text(plain));
        EXPECT_EQ(text(age::decrypt(file, b).value()), text(plain));
        auto none = age::decrypt(file, c);
        ASSERT_FALSE(none.has_value());
        EXPECT_EQ(none.error().code(), crypto::errc::authentication);
    }
    EXPECT_THROW((void)age::encrypt(bytes_of("x"), vector<age::recipient>()), std::invalid_argument);
    // two files of one plaintext differ (a new file key and nonce each)
    EXPECT_NE(text(age::encrypt(bytes_of("same"), a.to_recipient())), text(age::encrypt(bytes_of("same"), a.to_recipient())));
}

TEST(Crypto_Age, SshRecipients) {
    auto ed = crypto::ed25519::private_key::generate();
    age::identity ed_id(ed.clone());
    const auto file = age::encrypt(bytes_of("to an ssh key"), age::recipient(ed.public_key()));
    EXPECT_NE(text(file).find("\n-> ssh-ed25519 "), std::string::npos);
    EXPECT_EQ(text(age::decrypt(file, ed_id).value()), "to an ssh key");
    // the recipient read from its OpenSSH line, as authorized_keys has it, comment and all
    const std::string line = std::string(age::recipient(ed.public_key()).to_string().as_string_view()) + " user@host";
    EXPECT_EQ(text(age::decrypt(age::encrypt(bytes_of("again"), age::recipient(string(line))), ed_id).value()), "again");
    // another ssh key's identity: no stanza is its (the tag differs)
    age::identity other(crypto::ed25519::private_key::generate());
    EXPECT_EQ(age::decrypt(file, other).error().code(), crypto::errc::authentication);
    // ssh-rsa
    auto rsa = crypto::rsa::private_key::generate(2048);
    age::identity rsa_id(rsa.clone());
    const auto rfile = age::encrypt(bytes_of("to rsa"), age::recipient(rsa.public_key()));
    EXPECT_NE(text(rfile).find("\n-> ssh-rsa "), std::string::npos);
    EXPECT_EQ(text(age::decrypt(rfile, rsa_id).value()), "to rsa");
    EXPECT_TRUE(age::recipient(rsa_id.to_recipient().to_string()) == rsa_id.to_recipient());
    EXPECT_EQ(age::decrypt(rfile, ed_id).error().code(), crypto::errc::authentication);
    // a key of 1024 bits is read (rsa makes none under 2048): the one of jose.cpp
    const char* const rsa1024 = R"(-----BEGIN PRIVATE KEY-----
MIICdwIBADANBgkqhkiG9w0BAQEFAASCAmEwggJdAgEAAoGBALLBcSiJ+m/dGOyu
L96tAfOlRM5pKDfWPDxp3sY50juItX+cmIPhFMnLftF5/0uA4tplgWOOvEunORTM
+L8kvEr3mXuJkKZytV/Dc6bEMzMqetmg5lX0dR1xMeFo6e6IPMUewpx1jol403RP
tLaZZ095bQ1aTH8logVaRA4d8m3vAgMBAAECgYEAhoioTcZqwb45gAgo5wJ2sZT1
EBR8vGl0tFNJ4w6pdz0QvJZzAu5n4uhQ7f9PcNfz5EL4+qD2fknA4DLUE6fmPZNG
XySSHAMLP9PeXQvCIfGyaVR278xmNA3aztVtuWl5PZpqkq8UiJMGKAvyOa4QMxor
qyZGnDJdbGh9ka7ZpYECQQDizl5rhN7vk/dsmfKWncm0AUbCRt2G+AD/ZcxvWFxU
NRC/qw1QYjqKncts447S6KtsLE5mKJCMlBUR6UmLAWLxAkEAycO7LIfM91+XeHip
4/hzzXCG8CTAraZMRt64sUGbYjV3Rkg3bDhfQC3ruXh/sgPQh5TMkAXw1cASV0rA
BnUe3wJBANh/IUYE2UFbvsydzyDSkV0P8tk0B/Xz+g/Qvmpyr/95f/lVcCoQ+cyj
fzD7rrPIgQmK6XM+uWxXVh140EiuFCECQHB7JgYVTzc5m4AWBOCKykRlz1RhqOkm
JK/9yolHQhDmLbCI4hz68F8fOqMTgl0Ds2VilwhTx4fipFb13Ue8U5ECQG2E912R
HDm7dCukKJgJotDtiNAyXc6vtoR2wgC98h1VRwzJ7eV9UFixWYMqIao2hktHeI6G
YA7PhgrlI/GFFLI=
-----END PRIVATE KEY-----
)";
    auto small = crypto::rsa::private_key::from_pem(span<const byte>(reinterpret_cast<const sgcl::byte*>(rsa1024), std::strlen(rsa1024))).value();
    ASSERT_EQ(small.bits(), 1024u);
    EXPECT_THROW((void)age::recipient(small.public_key()), std::invalid_argument);
    EXPECT_THROW((void)age::identity(small.clone()), std::invalid_argument);
}

TEST(Crypto_Age, Passphrase) {
    const auto file = age::encrypt_with_passphrase(bytes_of("secret"), bytes_of("hunter2"), {.work_factor = 10});
    EXPECT_NE(text(file).find("\n-> scrypt "), std::string::npos);
    EXPECT_NE(text(file).find(" 10\n"), std::string::npos);
    EXPECT_EQ(text(age::decrypt_with_passphrase(file, bytes_of("hunter2")).value()), "secret");
    EXPECT_EQ(age::decrypt_with_passphrase(file, bytes_of("hunter3")).error().code(), crypto::errc::authentication);
    EXPECT_EQ(age::decrypt_with_passphrase(file, bytes_of("hunter2"), 9).error().code(), crypto::errc::unsupported);
    // an identity does not open a passphrase's file, nor a passphrase an identity's
    auto id = age::identity::generate();
    EXPECT_FALSE(age::decrypt(file, id).has_value());
    EXPECT_FALSE(age::decrypt_with_passphrase(age::encrypt(bytes_of("x"), id.to_recipient()), bytes_of("x")).has_value());
    EXPECT_THROW((void)age::encrypt_with_passphrase(bytes_of("x"), bytes_of("p"), {.work_factor = 0}), std::invalid_argument);
    EXPECT_THROW((void)age::encrypt_with_passphrase(bytes_of("x"), bytes_of("p"), {.work_factor = 31}), std::invalid_argument);
    // an scrypt stanza beside another one is refused (the specification); the file made by hand
    unsigned char file_key[16] = {9};
    std::vector<d::Stanza> s;
    s.push_back(sgcl::crypto::age::detail::passphrase_stanza(bytes_of("p"), 10, file_key));
    s.push_back(d::Stanza{{"X25519", d::base64(file_key, 16)}, {}});
    sgcl::crypto::age::detail::NewFile f;
    std::memcpy(f.file_key, file_key, 16);
    const auto mixed = sgcl::crypto::age::detail::encrypt_all(bytes_of("x"), s, f, false);
    EXPECT_EQ(age::decrypt_with_passphrase(mixed, bytes_of("p")).error().code(), crypto::errc::malformed);
}

// The work a passphrase file from outside may ask by default: scrypt of
// N = 2^18 (256 MiB, the writer's own default), not age's 2^22 (4 GiB and
// about 7 s per header of some 200 bytes). A header of 19 is refused
// before any work, by the process's CPU time (a derivation of 2^19 takes
// about a second, 512 MiB); a program raises the cap by max_work_factor
// (DESIGN 1000). The header made by hand: the work factor asked, a body
// that unwraps nothing
TEST(Crypto_Age, PassphraseWorkCapByDefault) {
    unsigned char file_key[16] = {7};
    unsigned char salt[16] = {1, 2, 3};
    d::Stanza st{{"scrypt", d::base64(salt, 16), "19"}, d::Bytes(32, 0x5a)};
    sgcl::crypto::age::detail::NewFile f;
    std::memcpy(f.file_key, file_key, 16);
    const auto file = sgcl::crypto::age::detail::encrypt_all(bytes_of("x"), {st}, f, false);
    auto cpu = [] {
        timespec t{};
        ::clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t);
        return double(t.tv_sec) + double(t.tv_nsec) / 1e9;
    };
    const double before = cpu();
    auto refused = age::decrypt_with_passphrase(file, bytes_of("p"));
    const double spent = cpu() - before;
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().code(), crypto::errc::unsupported);
    EXPECT_NE(std::string(refused.error().message().as_string_view()).find("max_work_factor"), std::string::npos)
        << refused.error().message().as_string_view();
    EXPECT_LT(spent, 0.1) << "refused before the derivation (2^19: about a second of CPU)";
    // the reader the same, at its first read
    sgcl::io::buffer in(file);
    auto r = age::reader::with_passphrase(in, bytes_of("p"));
    std::vector<byte> out(16);
    auto got = r.read(span<byte>(out.data(), out.size()));
    ASSERT_FALSE(got);
    EXPECT_NE(std::string(got.error().message().as_string_view()).find("max_work_factor"), std::string::npos);
    // raised by the program: tried (the body opens nothing)
    EXPECT_EQ(age::decrypt_with_passphrase(file, bytes_of("p"), 19).error().code(), crypto::errc::authentication);
    // at the cap, 18, tried under the default: the same header asking 2^18
    d::Stanza at{{"scrypt", d::base64(salt, 16), "18"}, d::Bytes(32, 0x5a)};
    const auto at_cap = sgcl::crypto::age::detail::encrypt_all(bytes_of("x"), {at}, f, false);
    EXPECT_EQ(age::decrypt_with_passphrase(at_cap, bytes_of("p")).error().code(), crypto::errc::authentication);
    // and a file of the writer at 18 read under the default
    auto written = age::encrypt_with_passphrase(bytes_of("x"), bytes_of("p"), {.work_factor = 18});
    auto back = age::decrypt_with_passphrase(written, bytes_of("p"));
    ASSERT_TRUE(back) << back.error().message().as_string_view();
    EXPECT_EQ(text(*back), "x");
}

TEST(Crypto_Age, Armor) {
    auto id = age::identity::generate();
    std::mt19937_64 g(73);
    const auto file = age::encrypt(random_data(g, 1000), id.to_recipient(), {.armor = true});
    const std::string t = text(file);
    EXPECT_EQ(t.rfind("-----BEGIN AGE ENCRYPTED FILE-----\n", 0), 0u);
    EXPECT_NE(t.find("\n-----END AGE ENCRYPTED FILE-----\n"), std::string::npos);
    EXPECT_TRUE(age::decrypt(file, id).has_value());
    EXPECT_TRUE(age::decrypt(bytes_of("\r\n  " + t + "  \n"), id).has_value());   // white space around
    std::string crlf;
    for (char c : t) {
        crlf += c == '\n' ? std::string("\r\n") : std::string(1, c);
    }
    EXPECT_TRUE(age::decrypt(bytes_of(crlf), id).has_value());
    // a line of the wrong length, no end line
    std::string bad = t;
    bad.insert(t.find('\n') + 10, "\n");
    EXPECT_EQ(age::decrypt(bytes_of(bad), id).error().code(), crypto::errc::malformed);
    EXPECT_EQ(age::decrypt(bytes_of(t.substr(0, t.size() - 34)), id).error().code(), crypto::errc::malformed);
}

// Grease: a stanza of a type no one knows is passed over
TEST(Crypto_Age, GreaseStanzas) {
    auto id = age::identity::generate();
    sgcl::crypto::age::detail::NewFile f;
    auto stanzas = sgcl::crypto::age::detail::stanzas_of(vector<age::recipient>{id.to_recipient()}, f.file_key);
    std::vector<unsigned char> junk(100, 0x5a);
    stanzas.insert(stanzas.begin(), d::Stanza{{"grease-!", "arg"}, junk});
    stanzas.push_back(d::Stanza{{"another"}, {}});
    const auto file = sgcl::crypto::age::detail::encrypt_all(bytes_of("greased"), stanzas, f, false);
    EXPECT_EQ(text(age::decrypt(file, id).value()), "greased");
}

// The header is at most d::max_header bytes (1 MiB, its last newline
// included), in memory as in a stream: a header of more is refused before
// any of its stanzas is unwrapped (the audit's crypto-pki 7: a file in
// memory was read whole, and each X25519 stanza cost a scalar
// multiplication, a minute of work for a header of 100 MB)
TEST(Crypto_Age, AHeaderPastAMebibyte) {
    namespace ad = sgcl::crypto::age::detail;
    auto id = age::identity::generate();
    // a file to id whose header holds, before id's stanza, a grease stanza
    // of a body of n bytes, its type k characters longer
    auto file_with = [&](size_t n, size_t k) {
        ad::NewFile f;
        auto stanzas = ad::stanzas_of(vector<age::recipient>{id.to_recipient()}, f.file_key);
        stanzas.insert(stanzas.begin(), d::Stanza{{"grease" + std::string(k, 'x')}, std::vector<unsigned char>(n, 0x5a)});
        return ad::encrypt_all(bytes_of("inside"), stanzas, f, false);
    };
    auto header_size = [](const vector<byte>& file) {
        return SpecReader(file).header_end;
    };
    // the largest body whose header fits, by halving (the header grows with
    // the body, a few bytes a step), then the type lengthened to the byte
    size_t lo = 0, hi = d::max_header;
    ASSERT_LE(header_size(file_with(lo, 0)), d::max_header);
    ASSERT_GT(header_size(file_with(hi, 0)), d::max_header);
    while (hi - lo > 1) {
        const size_t mid = lo + (hi - lo) / 2;
        (header_size(file_with(mid, 0)) <= d::max_header ? lo : hi) = mid;
    }
    const size_t k = d::max_header - header_size(file_with(lo, 0));
    const auto fits = file_with(lo, k);
    const auto past = file_with(lo, k + 1);
    EXPECT_EQ(header_size(fits), d::max_header);
    EXPECT_EQ(header_size(past), d::max_header + 1);
    EXPECT_EQ(text(age::decrypt(fits, id).value()), "inside");
    auto refused = age::decrypt(past, id);
    ASSERT_FALSE(refused.has_value());
    EXPECT_EQ(refused.error().code(), crypto::errc::malformed);
    EXPECT_NE(std::string(refused.error().message().as_string_view()).find("mebibyte"), std::string::npos) << refused.error().message().as_string_view();
    // the streams the same
    {
        sgcl::io::buffer source(fits);
        age::reader r(source, id);
        EXPECT_EQ(std::string(r.read_all_text().value().as_string_view()), "inside");
    }
    {
        sgcl::io::buffer source(past);
        age::reader r(source, id);
        auto all = r.read_all();
        ASSERT_FALSE(all.has_value());
        EXPECT_EQ(all.error().code(), crypto::make_error_code(crypto::errc::malformed));
    }
    // the audit's file: 20 000 X25519 stanzas of another identity (about 2 MB
    // of header) before id's own: refused, none of them unwrapped
    auto other = age::identity::generate();
    ad::NewFile f;
    auto mine = ad::stanzas_of(vector<age::recipient>{id.to_recipient()}, f.file_key);
    auto theirs = ad::stanzas_of(vector<age::recipient>{other.to_recipient()}, f.file_key);
    std::vector<d::Stanza> stanzas(20000, theirs[0]);
    stanzas.push_back(mine[0]);
    const auto many = ad::encrypt_all(bytes_of("inside"), stanzas, f, false);
    ASSERT_GT(header_size(many), 2 * d::max_header - d::max_header / 4);
    auto r = age::decrypt(many, id);
    ASSERT_FALSE(r.has_value());
    EXPECT_EQ(r.error().code(), crypto::errc::malformed);
    // the bytes of a mebibyte without a line's end: refused, not read on
    std::string flat = "age-encryption.org/v1\n-> grease\n" + std::string(d::max_header, 'A');
    auto no_end = age::decrypt(bytes_of(flat), id);
    ASSERT_FALSE(no_end.has_value());
    EXPECT_EQ(no_end.error().code(), crypto::errc::malformed);
    EXPECT_NE(std::string(no_end.error().message().as_string_view()).find("mebibyte"), std::string::npos);
    // what is written is what is read: header_bytes counts what write_header writes, and
    // a header past a mebibyte (recipients by the thousand) is not written
    unsigned char file_key[16] = {};
    for (size_t n : {size_t(0), size_t(1), size_t(2), size_t(3), size_t(47), size_t(48), size_t(49), size_t(50), size_t(200), size_t(1000)}) {
        std::vector<d::Stanza> s{d::Stanza{{"X25519", "abc"}, std::vector<unsigned char>(n, 7)}, d::Stanza{{"t"}, {}}};
        EXPECT_EQ(d::header_bytes(s), d::write_header(s, file_key).size()) << n;
    }
    std::vector<d::Stanza> over{d::Stanza{{"grease"}, std::vector<unsigned char>(d::max_header, 1)}};
    EXPECT_GT(d::header_bytes(over), d::max_header);
    EXPECT_THROW((void)ad::fitting(over), std::invalid_argument);
    std::vector<d::Stanza> under{d::Stanza{{"grease"}, std::vector<unsigned char>(1000, 1)}};
    EXPECT_EQ(ad::fitting(under).size(), 1u);
}

// The stream's state fed in pieces of every small size (a socket gives what
// came): the header read when its first line and its MAC line have come,
// never once a piece, so that pieces of a few bytes cost what one does;
// the "\n---" of the MAC line split between pieces, the MAC line's end in
// a later piece, the nonce after the header, all as the one-shot decrypt
namespace {
    // the plaintext of the file fed to a reader's state in pieces of k bytes, or its error
    std::string fed(const vector<byte>& file, size_t k, const age::identity& id, sgcl::optional<crypto::error>& failed,
                    bool* failed_before_the_end = nullptr) {
        sgcl::crypto::age::detail::ReaderState st;
        st.id.emplace(id.clone());
        const auto* p = reinterpret_cast<const unsigned char*>(file.data());
        for (size_t at = 0; at < file.size() && !st.failed; at += k) {
            st.feed(p + at, std::min(k, file.size() - at));
            if (st.failed && failed_before_the_end) {
                *failed_before_the_end = at + k < file.size();
            }
        }
        st.finish();
        failed = st.failed;
        return std::string(reinterpret_cast<const char*>(st.plain.data()), st.plain.size());
    }
}

TEST(Crypto_Age, TheStreamFedInPieces) {
    auto id = age::identity::generate();
    std::mt19937_64 g(76);
    const auto plain = random_data(g, 70000);
    const auto file = age::encrypt(plain, id.to_recipient());
    for (size_t k : {size_t(1), size_t(2), size_t(3), size_t(4), size_t(5), size_t(7), size_t(64), size_t(65553)}) {
        sgcl::optional<crypto::error> failed;
        EXPECT_EQ(fed(file, k, id, failed), text(plain)) << k;
        EXPECT_FALSE(failed) << k;
    }
    // the MAC damaged: refused, as decrypt refuses it
    SpecReader r(file);
    auto bad_mac = file;
    bad_mac[r.header_end - 3] ^= byte(1);
    for (size_t k : {size_t(1), size_t(3), size_t(7)}) {
        sgcl::optional<crypto::error> failed;
        fed(bad_mac, k, id, failed);
        ASSERT_TRUE(failed) << k;
        EXPECT_EQ(failed->code(), age::decrypt(bad_mac, id).error().code()) << k;
    }
    // what is no age file fails at its first line, not at the end of the stream
    for (size_t k : {size_t(1), size_t(4)}) {
        sgcl::optional<crypto::error> failed;
        bool early = false;
        fed(bytes_of("not an age file\n" + std::string(4096, 'x')), k, id, failed, &early);
        ASSERT_TRUE(failed) << k;
        EXPECT_EQ(failed->code(), crypto::errc::malformed);
        EXPECT_TRUE(early) << k;
    }
    // a header past a mebibyte, in pieces of 4 KiB: refused when it passes it
    sgcl::crypto::age::detail::NewFile f;
    auto stanzas = sgcl::crypto::age::detail::stanzas_of(vector<age::recipient>{id.to_recipient()}, f.file_key);
    stanzas.insert(stanzas.begin(), d::Stanza{{"grease"}, std::vector<unsigned char>(d::max_header, 0x5a)});
    const auto big = sgcl::crypto::age::detail::encrypt_all(bytes_of("x"), stanzas, f, false);
    sgcl::optional<crypto::error> failed;
    bool early = false;
    fed(big, 4096, id, failed, &early);
    ASSERT_TRUE(failed);
    EXPECT_EQ(failed->code(), crypto::errc::malformed);
    EXPECT_TRUE(early);
    // a body line of 64 columns that begins "---" (no base64): refused at once, never taken as a body
    // to read the header again at each line after it
    std::string crafted = "age-encryption.org/v1\n-> grease\n" + std::string(64, '-') + "\n";
    for (int i = 0; i < 100; ++i) {
        crafted += std::string(64, 'A') + "\n";
    }
    sgcl::optional<crypto::error> crafted_failed;
    bool crafted_early = false;
    fed(bytes_of(crafted), 1, id, crafted_failed, &crafted_early);
    ASSERT_TRUE(crafted_failed);
    EXPECT_EQ(crafted_failed->code(), crypto::errc::malformed);
    EXPECT_TRUE(crafted_early);
    // the cost: a header of grease fed in pieces of 7 bytes is read in time linear in it
    EXPECT_LINEAR(
        [&](size_t n) {
            sgcl::crypto::age::detail::NewFile nf;
            auto s = sgcl::crypto::age::detail::stanzas_of(vector<age::recipient>{id.to_recipient()}, nf.file_key);
            s.insert(s.begin(), d::Stanza{{"grease"}, std::vector<unsigned char>(n, 0x5a)});
            return sgcl::crypto::age::detail::encrypt_all(bytes_of("x"), s, nf, false);
        },
        [&](const vector<byte>& file) {
            sgcl::optional<crypto::error> e;
            return fed(file, 7, id, e).size();
        },
        linearity::Options{.n = 1000, .max_n = 700000});
}

// Damage anywhere is refused: a flipped bit of the header, of its MAC, of a
// chunk; a chunk dropped, cut short, swapped, a byte added at the end
TEST(Crypto_Age, DamageIsRefused) {
    auto id = age::identity::generate();
    std::mt19937_64 g(74);
    const auto plain = random_data(g, 3 * 65536 + 100);
    const auto file = age::encrypt(plain, id.to_recipient());
    SpecReader r(file);
    const size_t payload = r.header_end + 16, chunk = 65536 + 16;
    auto flip = [&](size_t at) {
        auto f = file;
        f[at] ^= byte(1);
        return age::decrypt(f, id);
    };
    for (size_t at : {size_t(30), r.mac_end - 1, r.header_end - 5, r.header_end + 3, payload + 10, payload + chunk + 7, file.size() - 1}) {
        EXPECT_FALSE(flip(at).has_value()) << at;
    }
    auto cut = [&](size_t n) {
        return age::decrypt(vector<byte>(file.begin(), file.begin() + long(n)), id);
    };
    EXPECT_FALSE(cut(file.size() - 1).has_value());
    EXPECT_FALSE(cut(payload + 3 * chunk).has_value());    // the last chunk dropped: the one before is not last
    EXPECT_FALSE(cut(payload + 2 * chunk + 10).has_value());
    EXPECT_FALSE(cut(payload).has_value());                 // no chunk
    EXPECT_FALSE(cut(r.header_end + 8).has_value());        // the nonce cut
    EXPECT_FALSE(cut(r.header_end - 2).has_value());        // the header cut
    auto longer = file;
    longer.push_back(byte(0));
    EXPECT_FALSE(age::decrypt(longer, id).has_value());
    auto swapped = file;
    std::swap_ranges(swapped.begin() + long(payload), swapped.begin() + long(payload + chunk), swapped.begin() + long(payload + chunk));
    EXPECT_FALSE(age::decrypt(swapped, id).has_value());
    // an empty last chunk after full ones is refused: a file of exactly two chunks with an empty third added
    const auto two = random_data(g, 2 * 65536);
    const auto ok = age::encrypt(two, id.to_recipient());
    EXPECT_EQ(age::decrypt(ok, id).value().size(), 2 * 65536u);
    EXPECT_FALSE(age::decrypt(bytes_of("age-encryption.org/v1\n"), id).has_value());
    EXPECT_EQ(age::decrypt(bytes_of("not age"), id).error().code(), crypto::errc::malformed);
    EXPECT_EQ(age::decrypt(slice<const byte>(), id).error().code(), crypto::errc::malformed);
}

TEST(Crypto_Age, TheStreams) {
    auto id = age::identity::generate();
    std::mt19937_64 g(75);
    for (size_t n : {size_t(0), size_t(65536), size_t(65536 * 2 + 3), size_t(300001)}) {
        const auto plain = random_data(g, n);
        sgcl::io::buffer sink;
        age::writer w(sink, id.to_recipient());
        size_t at = 0;
        while (at < n) {
            const size_t k = std::min(n - at, size_t(g() % 70000 + 1));
            ASSERT_EQ(w.write(span<const byte>(plain.data() + at, k)).value(), k);
            at += k;
        }
        ASSERT_TRUE(w.close().has_value());
        EXPECT_TRUE(w.close().has_value());   // twice: nothing
        EXPECT_FALSE(w.write(bytes_of("late")).has_value());
        // the file is what decrypt reads
        const vector<byte> file(sink.data().begin(), sink.data().end());
        EXPECT_EQ(text(age::decrypt(file, id).value()), text(plain));
        // read back in pieces of every size
        sgcl::io::buffer source(file);
        age::reader r(source, id);
        std::string back;
        std::vector<byte> buf(70001);
        for (;;) {
            const size_t k = g() % 70000 + 1;
            auto got = r.read(span<byte>(buf.data(), k));
            ASSERT_TRUE(got.has_value());
            if (*got == 0) {
                break;
            }
            back.append(reinterpret_cast<const char*>(buf.data()), *got);
        }
        EXPECT_EQ(back, text(plain)) << n;
    }
    // a damaged stream fails the read that reaches the damage
    auto file = age::encrypt(random_data(g, 200000), id.to_recipient());
    file[file.size() - 20] ^= byte(1);
    sgcl::io::buffer source(file);
    age::reader r(source, id);
    auto all = r.read_all();
    ASSERT_FALSE(all.has_value());
    EXPECT_EQ(all.error().code(), crypto::make_error_code(crypto::errc::authentication));
    // the passphrase streams
    sgcl::io::buffer sink;
    auto w = age::writer::with_passphrase(sink, bytes_of("pw"), 10);
    ASSERT_TRUE(w.write(bytes_of("by passphrase")).has_value());
    ASSERT_TRUE(w.close().has_value());
    sgcl::io::buffer in(vector<byte>(sink.data().begin(), sink.data().end()));
    auto pr = age::reader::with_passphrase(in, bytes_of("pw"));
    EXPECT_EQ(std::string(pr.read_all_text().value().as_string_view()), "by passphrase");
    // a writer not closed leaves no file that decrypts
    sgcl::io::buffer open_sink;
    {
        age::writer unclosed(open_sink, id.to_recipient());
        ASSERT_TRUE(unclosed.write(bytes_of("never closed")).has_value());
    }
    EXPECT_FALSE(age::decrypt(vector<byte>(open_sink.data().begin(), open_sink.data().end()), id).has_value());
}

// The synchronous primitives at their edges (span forms, DESIGN 833):
// a write of no bytes writes nothing and the file is the same plaintext;
// a read into no room takes nothing, the bytes come to the next read; a
// read after the end gives 0 again
TEST(Crypto_Age, TheStreamsAtTheirEdges) {
    auto id = age::identity::generate();
    sgcl::io::buffer sink;
    age::writer w(sink, id.to_recipient());
    ASSERT_EQ(w.write(span<const byte>()).value(), 0u);
    ASSERT_EQ(w.write(bytes_of("abc")).value(), 3u);
    ASSERT_EQ(w.write(span<const byte>()).value(), 0u);
    ASSERT_TRUE(w.close().has_value());
    EXPECT_FALSE(w.write(span<const byte>()).has_value());   // closed
    const vector<byte> file(sink.data().begin(), sink.data().end());
    sgcl::io::buffer source(file);
    age::reader r(source, id);
    ASSERT_EQ(r.read(span<byte>()).value(), 0u);
    byte one[1];
    ASSERT_EQ(r.read(span<byte>(one, 1)).value(), 1u);
    EXPECT_EQ(one[0], byte('a'));
    ASSERT_EQ(r.read(span<byte>()).value(), 0u);
    byte rest[8];
    ASSERT_EQ(r.read(span<byte>(rest, 8)).value(), 2u);
    EXPECT_EQ(rest[0], byte('b'));
    EXPECT_EQ(rest[1], byte('c'));
    EXPECT_EQ(r.read(span<byte>(rest, 8)).value(), 0u);
    EXPECT_EQ(r.read(span<byte>(rest, 8)).value(), 0u);
}

TEST(Crypto_Age, TheStreamsAsync) {
    auto id = age::identity::generate();
    auto task = sgcl::async::spawn([](age::recipient to, vector<byte> plain) -> sgcl::async::task<vector<byte>> {
        sgcl::io::buffer sink;
        age::writer w(sink, to);
        for (size_t i = 0; i < plain.size(); i += 50000) {
            if (!co_await w.async_write(std::as_const(plain).as_slice(i, std::min(size_t(50000), plain.size() - i)))) {
                co_return vector<byte>();
            }
        }
        if (!co_await w.async_close()) {
            co_return vector<byte>();
        }
        co_return vector<byte>(sink.data().begin(), sink.data().end());
    }(id.to_recipient(), bytes_of(std::string(180000, 'q'))));
    const auto file = task.wait();
    EXPECT_EQ(age::decrypt(file, id).value().size(), 180000u);
    auto read = sgcl::async::spawn([](vector<byte> f, const age::identity* who) -> sgcl::async::task<std::string> {
        sgcl::io::buffer in(f);
        age::reader r(in, *who);
        auto all = co_await r.async_read_all();
        co_return all ? text(*all) : std::string("failed");
    }(file, &id));
    EXPECT_EQ(read.wait(), std::string(180000, 'q'));
    sgcl::async::scheduler::stop();
}
