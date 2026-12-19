//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// An OpenSSH private key file's base64 through crypto's coder of constant
// time (DESIGN 1579; src/crypto/detail/ct_text.h): the reader answers, input
// by input, as the reader over encoding's codec answered before it — the
// file's text between its armor lines, spaces and line ends taken out,
// decoded by base64::standard (strict: its padding wanted, bits past the
// data refused) — over every key file of the test data, the fuzz harness's
// seeds and altered texts (the padding moved, a character outside the
// alphabet at each place, a short last group, bits past the data, a text
// of whitespace alone); and the file written is base64::standard's
// encoding of its bytes, byte for byte, in lines of 70.
#include <sgcl/crypto/error.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/net/ssh.h>
#include <src/net/ssh/detail/keys.h>
#include <src/net/ssh/detail/wire.h>
#include <tests/source_root.h>

#include <gtest/gtest.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace sgcl;
namespace d = sgcl::net::ssh::detail;

namespace {
    std::string read_file(const std::filesystem::path& p) {
        std::ifstream f(p, std::ios::binary);
        std::stringstream s;
        s << f.rdbuf();
        return s.str();
    }

    // The reader before DESIGN 1579 (src/net/ssh/detail/keys.cpp's
    // openssh_body at 68c707d2a): the text between the armor lines, '\n',
    // '\r', ' ' and '\t' taken out, decoded by base64::standard
    struct Answer {
        bool ok = false;
        bool found = false;
        std::vector<unsigned char> bytes;

        bool operator==(const Answer&) const = default;
    };

    Answer by_codec(std::string_view v) {
        Answer a;
        const size_t b = v.find(d::OpensshBegin);
        if (b == std::string_view::npos) {
            return a;
        }
        a.found = true;
        const size_t from = b + d::OpensshBegin.size();
        const size_t e = v.find(d::OpensshEnd, from);
        if (e == std::string_view::npos) {
            return a;
        }
        std::string clean;
        for (char c : v.substr(from, e - from)) {
            if (c != '\n' && c != '\r' && c != ' ' && c != '\t') {
                clean.push_back(c);
            }
        }
        const auto& codec = encoding::base64::standard;
        std::vector<byte> out(codec.max_decoded_size(clean.size()));
        auto n = codec.decode_to(span<byte>(out.data(), out.size()), std::string_view(clean));
        if (n) {
            a.ok = true;
            a.bytes.assign(reinterpret_cast<unsigned char*>(out.data()), reinterpret_cast<unsigned char*>(out.data()) + *n);
        }
        return a;
    }

    Answer by_reader(std::string_view v) {
        Answer a;
        d::SecretBuffer out;
        a.ok = d::openssh_body(v, out, a.found);
        if (a.ok) {
            a.bytes.assign(out.b.begin(), out.b.end());
        }
        return a;
    }

    struct Counts {
        size_t accepted = 0, refused = 0;
    };

    // The two answers equal, counted
    void same(const std::string& text, Counts& c, const std::string& what) {
        const Answer want = by_codec(text), got = by_reader(text);
        ASSERT_EQ(got.found, want.found) << what;
        ASSERT_EQ(got.ok, want.ok) << what << "\n" << text;
        ASSERT_EQ(got.bytes, want.bytes) << what;
        if (want.ok) {
            ++c.accepted;
        } else {
            ++c.refused;
        }
    }

    // The file's body (between the armor lines) and what stands around it
    struct Parts {
        std::string head, body, tail;
    };

    Parts parts_of(const std::string& text) {
        Parts p;
        const size_t b = text.find(d::OpensshBegin) + d::OpensshBegin.size();
        const size_t e = text.find(d::OpensshEnd, b);
        p.head = text.substr(0, b);
        p.body = text.substr(b, e - b);
        p.tail = text.substr(e);
        return p;
    }

    // Every altered form of one file: a character outside the alphabet (or
    // a padding character) at each place of the base64, a character changed
    // to a space or a tab (taken out, so the text reads the same), the
    // padding moved one and two places on, added and taken away, the last
    // group cut short by one, two and three characters, every value of the
    // last character before the padding (bits past the data), a body of
    // whitespace alone, an empty one, no end line
    void altered(const std::string& text, Counts& c, const std::string& name) {
        const Parts p = parts_of(text);
        static constexpr char outside[] = "!-_.=*\x80\xff\x01~";
        size_t k = 0;
        for (size_t i = 0; i < p.body.size(); ++i) {
            const char ch = p.body[i];
            if (ch == '\n' || ch == '\r') {
                continue;
            }
            std::string b = p.body;
            b[i] = outside[k++ % (sizeof outside - 1)];
            same(p.head + b + p.tail, c, name + " outside at " + std::to_string(i));
            if (i % 37 == 0) {
                b[i] = (i / 37) % 2 ? ' ' : '\t';
                same(p.head + b + p.tail, c, name + " whitespace at " + std::to_string(i));
            }
        }
        // the base64 alone
        std::string chars;
        for (char ch : p.body) {
            if (ch != '\n' && ch != '\r' && ch != ' ' && ch != '\t') {
                chars.push_back(ch);
            }
        }
        size_t pads = 0;
        while (pads < chars.size() && chars[chars.size() - 1 - pads] == '=') {
            ++pads;
        }
        const size_t data = chars.size() - pads;
        auto lined = [&](const std::string& s) {
            std::string out = "\n";
            for (size_t i = 0; i < s.size(); i += 70) {
                out += s.substr(i, 70);
                out += '\n';
            }
            return p.head + out + p.tail;
        };
        static constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        for (int v = 0; v < 64; ++v) {   // the last data character: bits past the data where padding follows
            std::string s = chars;
            s[data - 1] = alphabet[v];
            same(lined(s), c, name + " last character " + std::to_string(v));
        }
        for (size_t move : {size_t(1), size_t(2), size_t(5)}) {   // the padding moved earlier
            if (data > move) {
                std::string s = chars.substr(0, data - move) + std::string(pads ? pads : 1, '=') + chars.substr(data - move, move);
                same(lined(s), c, name + " padding moved " + std::to_string(move));
            }
        }
        same(lined(chars + "="), c, name + " padding added");
        same(lined(chars + "=="), c, name + " two padding added");
        same(lined(chars.substr(0, data)), c, name + " padding taken away");
        for (size_t cut = 1; cut <= 3 && cut < chars.size(); ++cut) {   // a short last group
            same(lined(chars.substr(0, chars.size() - cut)), c, name + " cut " + std::to_string(cut));
            same(lined(chars.substr(0, data - cut)), c, name + " data cut " + std::to_string(cut));
        }
        same(lined(chars + "AAAA"), c, name + " a group after the padding");
        same(p.head + "\n \t\r\n\t  \n" + p.tail, c, name + " whitespace alone");
        same(p.head + p.tail, c, name + " empty");
        same(p.head + p.body, c, name + " no end line");
        same(p.head + p.body + p.body + p.tail, c, name + " the body twice");
    }
}

// Every key file of the test data and every seed of the fuzz harness
// (its first byte the harness's mode), and every altered form of the
// OpenSSH files among them: the reader's answer is the codec's
TEST(SshKeyText, TheReaderAnswersAsTheStrictCodec) {
    Counts c;
    std::vector<std::pair<std::string, std::string>> files;
    for (const auto& e : std::filesystem::directory_iterator(source_root() / "tests/net/ssh/testdata")) {
        files.emplace_back(e.path().filename().string(), read_file(e.path()));
    }
    for (const auto& e : std::filesystem::directory_iterator(source_root() / "tests/net/ssh/fuzz/seeds/ssh_keys")) {
        std::string s = read_file(e.path());
        if (!s.empty()) {
            files.emplace_back("seed " + e.path().filename().string(), s.substr(1));
        }
    }
    size_t openssh = 0;
    for (const auto& [name, text] : files) {
        same(text, c, name);
        if (text.find(d::OpensshBegin) != std::string::npos && text.find(d::OpensshEnd) != std::string::npos) {
            ++openssh;
            altered(text, c, name);
        }
    }
    std::printf("files %zu, OpenSSH %zu: accepted %zu, refused %zu\n", files.size(), openssh, c.accepted, c.refused);
    EXPECT_GE(openssh, 15u);
    EXPECT_GT(c.accepted, 400u);
    EXPECT_GT(c.refused, 10000u);
}

// A refusal's code is the file's as before: a file whose base64 does not
// read is malformed under any passphrase
TEST(SshKeyText, ABase64ThatDoesNotReadIsMalformed) {
    const auto key = net::ssh::private_key::generate();
    const auto text = key.to_openssh();
    std::string s(text.as_string_view());
    const size_t end = s.find(d::OpensshEnd);
    size_t last = end - 2;   // the base64's last data character, before the padding and the line's end
    while (s[last] == '=') {
        --last;
    }
    // bits past the data (refused by the base64) or a last byte changed
    // (refused by the section's padding): malformed either way
    s[last] = s[last] == 'A' ? 'B' : 'A';
    auto r = net::ssh::private_key::parse(span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size()));
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), crypto::errc::malformed);
    s[last] = '!';
    r = net::ssh::private_key::parse(span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size()), "pw");
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), crypto::errc::malformed);
}

// The file written: its base64 is base64::standard's of the bytes it holds,
// in lines of 70 between the armor lines, byte for byte; read back, it is
// the key. Each kind, without a passphrase and under one
TEST(SshKeyText, TheWrittenFileIsTheCodecsBase64) {
    sgcl::vector<net::ssh::private_key> keys = {
        net::ssh::private_key::generate(),
        net::ssh::private_key::generate(net::ssh::key_type::ecdsa_p256),
        net::ssh::private_key::generate(net::ssh::key_type::ecdsa_p384),
        net::ssh::private_key::generate(net::ssh::key_type::ecdsa_p521),
        net::ssh::private_key::generate(net::ssh::key_type::rsa, 2048),
    };
    for (size_t i = 0; i < keys.size(); ++i) {
        for (const char* pw : {"", "the file's passphrase"}) {
            if (*pw && i != 0) {
                continue;   // one key under bcrypt: its 16 rounds are the call
            }
            const auto text = keys[i].to_openssh(pw);
            const std::string s(text.as_string_view());
            const Answer a = by_codec(s);
            ASSERT_TRUE(a.ok) << i;
            const std::string b64(encoding::base64::standard.encode(span<const byte>(reinterpret_cast<const byte*>(a.bytes.data()), a.bytes.size())).as_string_view());
            std::string want = std::string(d::OpensshBegin) + "\n";
            for (size_t at = 0; at < b64.size(); at += 70) {
                want += b64.substr(at, 70);
                want += '\n';
            }
            want += std::string(d::OpensshEnd) + "\n";
            EXPECT_EQ(s, want) << i;
            auto back = net::ssh::private_key::parse(text.as_span(), pw);
            ASSERT_TRUE(back) << i;
            EXPECT_EQ(back->public_key(), keys[i].public_key()) << i;
        }
    }
}
