//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::ssh's keys on any bytes: the first byte picks a private key file
// (OpenSSH's format or PEM, with an empty passphrase or "pw"), a public key
// line, or a key blob and its certificate. What must hold:
//   - an OpenSSH file's base64 reads as the reader over encoding's codec
//     read it before DESIGN 1579 (the text between the armor lines, spaces
//     and line ends taken out, decoded by base64::standard): accepted with
//     the same bytes, or refused, input by input — the reader now decodes
//     through crypto's coder of constant time;
//   - a private key read has a public half whose blob parses, signs data
//     that verifies under it, and writes itself back in OpenSSH's format to
//     a file that reads again to the same key: its private fields and its
//     comment as written, byte for byte;
//   - a private key file refused under "pw" is refused under "px" with the
//     same code and message (an AES-CTR plaintext that does not read
//     answers as a wrong passphrase, RULES 14.32), but for an AES-GCM file
//     refused under "pw" as malformed: its tag verified under "pw" and not
//     under "px";
//   - a public key line read writes back as a line that reads to the same
//     key; its fingerprint is "SHA256:" and 43 characters;
//   - a blob read is a key; its certificate, when it has one that verifies,
//     certifies a plain key and names a plain signature key.
// The key file's KDF rounds are bounded by the reader itself (no more than
// 1024, MaxBcryptRounds, refused before a round is made; DESIGN 852), but a
// bcrypt round costs up to 6.75 ms in Release, so 1024 of them take about
// 6.9 s: the harness gives "pw" to a file of at most 16 rounds (the seeds'
// are 1) and to one of more than the bound, which the reader refuses under
// "pw" and "px" alike before the KDF runs, and reads one of 17 to 1024
// rounds under the empty passphrase, which refuses it before the KDF too.
#include <sgcl/crypto/error.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/net/ssh/keys.h>
#include <src/net/ssh/detail/keys.h>
#include <src/net/ssh/detail/wire.h>
#include <tests/common/text_bytes.h>

#include <cstdint>
#include <string>
#include <string_view>

namespace {
    using namespace sgcl;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    // The head of an OpenSSH key file, read as the library reads it
    // (PROTOCOL.key): the base64 between the armor's lines, spaces and line
    // ends dropped, "openssh-key-v1\0", the cipher's name, the KDF's name and
    // its options (the salt, the rounds), each string after its length in 4
    // bytes; for any other text, no cipher and 0 rounds
    struct OpensshHead {
        std::string cipher;
        uint32_t rounds = 0;
        bool armored = false;   // both armor lines found
        bool decoded = false;   // the base64 read by encoding's codec
        std::string bytes;      // what it read
    };

    // PROTOCOL.key's fields, read from the front of `rest`
    struct Fields {
        std::string_view rest;

        bool u32(uint32_t& x) {
            if (rest.size() < 4) {
                return false;
            }
            const auto* p = reinterpret_cast<const uint8_t*>(rest.data());
            x = uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | uint32_t(p[3]);
            rest.remove_prefix(4);
            return true;
        }

        bool string(std::string_view& s) {
            uint32_t n = 0;
            if (!u32(n) || n > rest.size()) {
                return false;
            }
            s = rest.substr(0, n);
            rest.remove_prefix(n);
            return true;
        }
    };

    OpensshHead openssh_head(span<const byte> text) {
        OpensshHead h;
        const std::string_view v(reinterpret_cast<const char*>(text.data()), text.size());
        const std::string_view begin = "-----BEGIN OPENSSH PRIVATE KEY-----", end = "-----END OPENSSH PRIVATE KEY-----";
        const size_t b = v.find(begin);
        if (b == std::string_view::npos) {
            return h;
        }
        const size_t e = v.find(end, b + begin.size());
        if (e == std::string_view::npos) {
            return h;
        }
        std::string clean;
        for (char c : v.substr(b + begin.size(), e - b - begin.size())) {
            if (c != '\n' && c != '\r' && c != ' ' && c != '\t') {
                clean.push_back(c);
            }
        }
        h.armored = true;
        auto raw = encoding::base64::standard.decode(string(clean));
        if (raw) {
            h.decoded = true;
            h.bytes.assign(reinterpret_cast<const char*>(raw->data()), raw->size());
        }
        const size_t magic = 15;   // "openssh-key-v1" and its NUL
        if (!raw || raw->size() < magic
            || std::string_view(reinterpret_cast<const char*>(raw->data()), magic) != std::string_view("openssh-key-v1", magic)) {
            return h;
        }
        Fields r{std::string_view(reinterpret_cast<const char*>(raw->data()), raw->size()).substr(magic)};
        std::string_view cipher, kdf, options, salt;
        if (!r.string(cipher)) {
            return h;
        }
        h.cipher = std::string(cipher);
        if (r.string(kdf) && r.string(options)) {
            Fields o{options};
            if (o.string(salt)) {
                o.u32(h.rounds);
            }
        }
        return h;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1) {
        return 0;
    }
    const uint8_t mode = data[0];
    const span<const byte> rest(reinterpret_cast<const byte*>(data + 1), size - 1);
    switch (mode % 3) {
        case 0: {
            const OpensshHead head = openssh_head(rest);
            if (head.armored) {
                // the reader's base64 is the codec's, accepted or refused
                net::ssh::detail::SecretBuffer body;
                bool found = false;
                const bool ok = net::ssh::detail::openssh_body(std::string_view(reinterpret_cast<const char*>(rest.data()), rest.size()), body, found);
                check(found && ok == head.decoded);
                check(!ok || std::string_view(reinterpret_cast<const char*>(body.b.data()), body.b.size()) == head.bytes);
            }
            const bool pw = (mode & 4) && (head.rounds <= 16 || head.rounds > net::ssh::detail::MaxBcryptRounds);
            auto k = net::ssh::private_key::parse(rest, pw ? std::string_view("pw") : std::string_view());
            if (!k) {
                // a refusal's answer does not depend on the passphrase (RULES
                // 14.32, DESIGN 849): what is refused before the decryption is
                // the file's, what is refused after an AES-CTR decryption, which
                // no tag authenticates, is a wrong passphrase's. The exception:
                // an AES-GCM file whose tag verified under "pw" and whose key
                // then does not read, or whose public key outside the sealed
                // part (the tag does not cover it) differs, is malformed under
                // "pw", while under "px" the tag fails (a wrong passphrase); a
                // malformed AES-GCM file refused before the decryption is
                // skipped with it, its answer the same under both
                const bool gcm = head.cipher == "aes256-gcm@openssh.com" || head.cipher == "aes128-gcm@openssh.com";
                if (pw && !(k.error().code() == crypto::errc::malformed && gcm)) {
                    auto other = net::ssh::private_key::parse(rest, std::string_view("px"));
                    check(!other && other.error().code() == k.error().code()
                          && other.error().message().as_string_view() == k.error().message().as_string_view());
                }
                return 0;
            }
            auto pub = k->public_key();
            check((bool)pub && !pub.is_certificate());
            auto sig = k->sign(text_bytes("fuzz"));
            check(pub.verify(text_bytes("fuzz"), sig.as_slice()));
            auto again = net::ssh::private_key::parse(k->to_openssh().as_span());
            check(again && again->public_key() == pub);
            // the key itself: its private fields and comment as the file and
            // the agent's protocol write them
            const auto fields = [](const net::ssh::private_key& key, net::ssh::detail::SecretBuffer& b) {
                net::ssh::detail::Writer w(b.b, net::ssh::detail::wiping);
                const auto& pair = net::ssh::detail::PrivateKeyAccess::key(key);
                net::ssh::detail::write_key_fields(w, pair);
                w.string(pair.comment);
            };
            net::ssh::detail::SecretBuffer one, two;
            fields(*k, one);
            fields(*again, two);
            check(one.b == two.b);
            return 0;
        }
        case 1: {
            auto k = net::ssh::public_key::parse(std::string_view(reinterpret_cast<const char*>(data + 1), size - 1));   // the input's bytes where they lie
            if (!k) {
                return 0;
            }
            auto back = net::ssh::public_key::parse(k->to_string());
            check(back && *back == *k);
            auto fp = k->fingerprint();
            check(fp.size() == 50 && fp.as_string_view().substr(0, 7) == "SHA256:");
            return 0;
        }
        default: {
            auto k = net::ssh::public_key::from_bytes(rest);
            if (!k) {
                return 0;
            }
            check(k->bytes().size() == rest.size());
            if (auto c = k->certificate()) {
                check(k->is_certificate());
                check(!c->key.is_certificate() && !c->signature_key.is_certificate());
                check(c->type == net::ssh::certificate_type::user || c->type == net::ssh::certificate_type::host);
            }
            return 0;
        }
    }
}
