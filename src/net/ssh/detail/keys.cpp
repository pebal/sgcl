//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/ssh/detail/keys.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/crypto/ctr.h>
#include <sgcl/crypto/detail/der.h>
#include <sgcl/crypto/detail/key_pem.h>
#include <sgcl/crypto/detail/rsa_math.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/gcm.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/p384.h>
#include <sgcl/crypto/p521.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/rsa.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/secure_zero.h>
#include <src/crypto/detail/bcrypt_pbkdf.h>
#include <src/crypto/detail/ct_text.h>
#include <src/net/ssh/detail/keys.h>
#include <src/net/ssh/detail/wire.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::net::ssh::detail {
    void write_plain(Writer& w, const KeyMaterial& m) {
        w.string(key_name(m.kind));
        switch (m.kind) {
            case KeyKind::ed25519:
                w.string(m.ed);
                break;
            case KeyKind::ecdsa_p256:
            case KeyKind::ecdsa_p384:
            case KeyKind::ecdsa_p521:
                w.string(curve_name(m.kind));
                w.string(m.point);
                break;
            case KeyKind::rsa:
                w.mpint(m.e.p, m.e.n);
                w.mpint(m.n.p, m.n.n);
                break;
        }
    }

    bool cert_signature_ok(const uint8_t* blob, const ParsedKey& pk) noexcept {
        if (!pk.cert) {
            return false;
        }
        ParsedKey ca;
        if (!parse_key(pk.c.signature_key.p, pk.c.signature_key.n, ca) || ca.cert) {
            return false;
        }
        Reader sr(pk.c.signature);
        Span alg = sr.string();
        if (!sr.ok()) {
            return false;
        }
        return verify(ca.key, alg.view(), blob, pk.c.signed_size, pk.c.signature.p, pk.c.signature.n);
    }

    std::vector<std::string_view> strings_of(const Span& s) noexcept {
        std::vector<std::string_view> out;
        Reader r(s);
        while (r.ok() && r.left()) {
            Span x = r.string();
            if (r.ok()) {
                out.push_back(x.view());
            }
        }
        return out;
    }

    bool options_of(const Span& s, std::vector<std::pair<std::string_view, std::string_view>>& out) noexcept {
        Reader r(s);
        while (r.ok() && r.left()) {
            Span name = r.string();
            Span data = r.string();
            if (!r.ok()) {
                return false;
            }
            std::string_view value;
            if (data.n) {
                Reader vr(data);
                Span v = vr.string();
                value = vr.done() ? v.view() : data.view();
            }
            out.emplace_back(name.view(), value);
        }
        return r.ok();
    }

    void KeyPair::make_public() {
        public_blob.clear();
        Writer w(public_blob);
        w.string(key_name(kind));
        switch (kind) {
            case KeyKind::ed25519: {
                auto b = ed25519->public_key().bytes();
                w.string(b.data(), b.size());
                break;
            }
            case KeyKind::ecdsa_p256: {
                auto b = p256->public_key().bytes();
                w.string(curve_name(kind));
                w.string(b.data(), b.size());
                break;
            }
            case KeyKind::ecdsa_p384: {
                auto b = p384->public_key().bytes();
                w.string(curve_name(kind));
                w.string(b.data(), b.size());
                break;
            }
            case KeyKind::ecdsa_p521: {
                auto b = p521->public_key().bytes();
                w.string(curve_name(kind));
                w.string(b.data(), b.size());
                break;
            }
            case KeyKind::rsa: {
                auto pub = rsa->public_key();
                uint64_t e = pub.exponent();
                uint8_t eb[8];
                store64(eb, e);
                w.mpint(eb, 8);
                auto m = pub.modulus();
                w.mpint(reinterpret_cast<const uint8_t*>(m.data()), m.size());
                break;
            }
        }
    }

    auto KeyPair::default_alg() const noexcept -> std::string_view {
        switch (kind) {
            case KeyKind::ed25519: return "ssh-ed25519";
            case KeyKind::ecdsa_p256: return "ecdsa-sha2-nistp256";
            case KeyKind::ecdsa_p384: return "ecdsa-sha2-nistp384";
            case KeyKind::ecdsa_p521: return "ecdsa-sha2-nistp521";
            case KeyKind::rsa: return "rsa-sha2-512";
        }
        return "";
    }

    bool KeyPair::can_sign(std::string_view alg) const noexcept {
        if (kind == KeyKind::rsa) {
            return alg == "rsa-sha2-256" || alg == "rsa-sha2-512";
        }
        return alg == default_alg();
    }

    void der_length(Bytes& out, size_t n) {
        if (n < 0x80) {
            out.push_back(uint8_t(n));
            return;
        }
        uint8_t tmp[8];
        int k = 0;
        while (n) {
            tmp[k++] = uint8_t(n);
            n >>= 8;
        }
        out.push_back(uint8_t(0x80 | k));
        while (k) {
            out.push_back(tmp[--k]);
        }
    }

    void der_integer(Bytes& out, const uint8_t* p, size_t n) {
        while (n > 1 && *p == 0) {
            ++p;
            --n;
        }
        out.push_back(0x02);
        const bool pad = n == 0 || (p[0] & 0x80);
        der_length(out, n + (pad ? 1 : 0));
        if (pad) {
            out.push_back(0);
        }
        out.insert(out.end(), p, p + n);
    }

    void crt_exponent(const Span& d, const Span& prime, SecretBuffer& out) {
        using namespace crypto::detail::bn;
        const size_t kd = words_for_bytes(d.n), k = words_for_bytes(prime.n);
        crypto::detail::bn::SecretWords<OperatorDelete> s(kd + 4 * k);
        Word* dw = s.data();
        Word* m = dw + kd;
        Word* r = m + k;
        Word* t = r + k;
        from_be(dw, kd, d.p, d.n);
        from_be(m, k, prime.p, prime.n);
        m[0] ^= 1;   // prime - 1: the prime is odd
        reduce(r, dw, kd, m, k, t);
        out.b.assign(prime.n, 0);
        to_be(out.b.data(), prime.n, r, k);
    }

    optional<crypto::rsa::private_key> rsa_from_parts(const Span& n, const Span& e, const Span& d, const Span& iqmp, const Span& p, const Span& q) {
        if (n.n == 0 || e.n == 0 || d.n == 0 || p.n == 0 || q.n == 0 || iqmp.n == 0 || !(p.p[p.n - 1] & 1) || !(q.p[q.n - 1] & 1)) {
            return nullopt;
        }
        SecretBuffer dp, dq, body, der;
        crt_exponent(d, p, dp);
        crt_exponent(d, q, dq);
        // both buffers reserved once to what they take, so that no growth
        // frees a block holding d, p, q or their exponents unzeroed (DESIGN
        // 1579; RULES 3.17): nine INTEGERs, each its bytes and at most six
        // more (the tag, a length of up to five bytes' form, a zero ahead of
        // a high bit), and the SEQUENCE's own six
        const size_t body_bound = 1 + n.n + e.n + d.n + p.n + q.n + dp.b.size() + dq.b.size() + iqmp.n + 9 * 7;
        body.b.reserve(body_bound);
        der.b.reserve(body_bound + 6);
        uint8_t zero = 0;
        der_integer(body.b, &zero, 1);
        der_integer(body.b, n.p, n.n);
        der_integer(body.b, e.p, e.n);
        der_integer(body.b, d.p, d.n);
        der_integer(body.b, p.p, p.n);
        der_integer(body.b, q.p, q.n);
        der_integer(body.b, dp.b.data(), dp.b.size());
        der_integer(body.b, dq.b.data(), dq.b.size());
        der_integer(body.b, iqmp.p, iqmp.n);
        der.b.push_back(0x30);
        der_length(der.b, body.b.size());
        der.b.insert(der.b.end(), body.b.begin(), body.b.end());
        auto k = crypto::rsa::private_key::from_pkcs1_der(bytes_of(der.b.data(), der.b.size()));
        if (!k) {
            return nullopt;
        }
        return std::move(*k);
    }

    bool rsa_parts(const crypto::rsa::private_key& k, Writer& w) {
        auto der = k.to_pkcs1_der();
        auto s = der.as_span();
        crypto::detail::DerReader in(reinterpret_cast<const unsigned char*>(s.data()), s.size());
        crypto::detail::DerReader seq;
        if (!in.read(crypto::detail::der::sequence, seq)) {
            return false;
        }
        const unsigned char* p[9];
        size_t n[9];
        for (int i = 0; i < 9; ++i) {
            if (!seq.read_unsigned_bytes(p[i], n[i])) {
                return false;
            }
        }
        // version, n, e, d, p, q, dP, dQ, qInv
        w.mpint(p[1], n[1]);
        w.mpint(p[2], n[2]);
        w.mpint(p[3], n[3]);
        w.mpint(p[8], n[8]);
        w.mpint(p[4], n[4]);
        w.mpint(p[5], n[5]);
        return true;
    }

    bool read_private(Reader& r, KeyPair& k) {
        Span type = r.string();
        KeyKind kind;
        bool cert;
        if (!r.ok() || !kind_of_name(type.view(), kind, cert) || cert) {
            return false;
        }
        k.kind = kind;
        switch (kind) {
            case KeyKind::ed25519: {
                Span pk = r.string();
                Span sk = r.string();
                if (!r.ok() || pk.n != 32 || sk.n != 64) {
                    return false;
                }
                auto key = crypto::ed25519::private_key::from_seed(bytes_of(sk.p, 32));
                if (!key || std::memcmp(key->public_key().bytes().data(), pk.p, 32) != 0 || std::memcmp(sk.p + 32, pk.p, 32) != 0) {
                    return false;
                }
                k.ed25519.emplace(std::move(*key));
                break;
            }
            case KeyKind::ecdsa_p256:
            case KeyKind::ecdsa_p384:
            case KeyKind::ecdsa_p521: {
                Span curve = r.string();
                Span q = r.string();
                Span d = r.mpint();
                const size_t w = ecdsa_width(kind);
                if (!r.ok() || curve.view() != curve_name(kind) || d.n > w) {
                    return false;
                }
                uint8_t scalar[66];
                left_pad(scalar, w, d);
                bool ok = false;
                if (kind == KeyKind::ecdsa_p256) {
                    auto key = crypto::p256::private_key::from_bytes(bytes_of(scalar, w));
                    if (key && q.n == 65 && std::memcmp(key->public_key().bytes().data(), q.p, 65) == 0) {
                        k.p256.emplace(std::move(*key));
                        ok = true;
                    }
                } else if (kind == KeyKind::ecdsa_p384) {
                    auto key = crypto::p384::private_key::from_bytes(bytes_of(scalar, w));
                    if (key && q.n == 97 && std::memcmp(key->public_key().bytes().data(), q.p, 97) == 0) {
                        k.p384.emplace(std::move(*key));
                        ok = true;
                    }
                } else {
                    auto key = crypto::p521::private_key::from_bytes(bytes_of(scalar, w));
                    if (key && q.n == 133 && std::memcmp(key->public_key().bytes().data(), q.p, 133) == 0) {
                        k.p521.emplace(std::move(*key));
                        ok = true;
                    }
                }
                crypto::detail::secure_zero(scalar, sizeof scalar);
                if (!ok) {
                    return false;
                }
                break;
            }
            case KeyKind::rsa: {
                Span n = r.mpint(), e = r.mpint(), d = r.mpint(), iqmp = r.mpint(), p = r.mpint(), q = r.mpint();
                if (!r.ok()) {
                    return false;
                }
                auto key = rsa_from_parts(n, e, d, iqmp, p, q);
                if (!key) {
                    return false;
                }
                k.rsa.emplace(std::move(*key));
                break;
            }
        }
        Span comment = r.string();
        if (!r.ok()) {
            return false;
        }
        k.comment.assign(comment.view());
        k.make_public();
        return true;
    }

    bool openssh_body(std::string_view v, SecretBuffer& out, bool& found) {
        found = false;
        size_t b = v.find(OpensshBegin);
        if (b == std::string_view::npos) {
            return false;
        }
        found = true;
        size_t from = b + OpensshBegin.size();
        size_t e = v.find(OpensshEnd, from);
        if (e == std::string_view::npos) {
            return false;
        }
        std::string_view body = v.substr(from, e - from);
        // The spaces and line ends between the base64's lines taken out (the
        // text's structure: a branch on them tells nothing of a key's
        // character) into a buffer zeroed whole when it goes, on every way
        // out; then decoded by crypto's coder of constant time (DESIGN 1579,
        // the class of DESIGN 1484's C2): no table indexed by a character, a
        // character outside the alphabet gathered into one flag decided at
        // the end. Its strict form is base64::standard's own decoding, which
        // read the file before: padding wanted, bits past the data in the
        // last character refused (tests/net/ssh/key_text.cpp holds the two
        // equal, input by input). out is the secret buffer the caller zeroes
        SecretBuffer clean;
        clean.b.resize(body.size());
        size_t m = 0;
        for (char c : body) {
            if (c != '\n' && c != '\r' && c != ' ' && c != '\t') {
                clean.b[m++] = uint8_t(c);
            }
        }
        out.b.assign((m + 3) / 4 * 3, 0);
        size_t n = 0;
        if (!crypto::detail::ct_text::base64_decode_strict(reinterpret_cast<const char*>(clean.b.data()), m, out.b.data(), &n)) {
            return false;
        }
        out.b.resize(n);
        return true;
    }

    KeyFileError read_openssh(std::string_view text, std::string_view passphrase, KeyPair& k, uint32_t& refused_rounds) {
        refused_rounds = 0;
        SecretBuffer raw;
        bool found;
        if (!openssh_body(text, raw, found)) {
            return KeyFileError::malformed;
        }
        const Bytes& b = raw.b;
        if (b.size() < sizeof OpensshMagic || std::memcmp(b.data(), OpensshMagic, sizeof OpensshMagic) != 0) {
            return KeyFileError::malformed;
        }
        Reader r(b.data() + sizeof OpensshMagic, b.size() - sizeof OpensshMagic);
        Span cipher = r.string();
        Span kdf = r.string();
        Span kdf_options = r.string();
        uint32_t count = r.u32();
        if (!r.ok()) {
            return KeyFileError::malformed;
        }
        if (count != 1) {
            return KeyFileError::unsupported;
        }
        Span pub = r.string();
        Span sealed = r.string();
        if (!r.ok()) {
            return KeyFileError::malformed;
        }
        SecretBuffer clear;
        // a plaintext that AES-CTR gave under the passphrase: no tag
        // authenticated it (AES-GCM's does), so every refusal after the
        // decryption answers as a wrong passphrase, one code for all: a
        // structure that does not read must not tell an altered ciphertext
        // from a wrong passphrase (RULES 14.32; a damaged file under the
        // right passphrase reads so too)
        bool unauthenticated = false;
        if (cipher.view() == "none") {
            if (kdf.view() != "none" || !r.done()) {
                return KeyFileError::malformed;
            }
            clear.b.assign(sealed.p, sealed.p + sealed.n);
        } else {
            const FileCipher* fc = nullptr;
            for (const auto& c : file_ciphers) {
                if (c.name == cipher.view()) {
                    fc = &c;
                }
            }
            if (!fc || kdf.view() != "bcrypt") {
                return KeyFileError::unsupported;
            }
            Reader kr(kdf_options);
            Span salt = kr.string();
            uint32_t rounds = kr.u32();
            if (!kr.done() || salt.n == 0 || rounds == 0) {
                return KeyFileError::malformed;
            }
            Span tag;
            if (fc->gcm) {
                tag = r.raw(16);
            }
            if (!r.done() || (sealed.n % 16) != 0) {
                return KeyFileError::malformed;
            }
            if (passphrase.empty()) {
                return KeyFileError::passphrase;
            }
            if (rounds > MaxBcryptRounds) {   // the file's own rounds, refused before a round is made (DESIGN 852)
                refused_rounds = rounds;
                return KeyFileError::unsupported;
            }
            // the key and the IV bcrypt_pbkdf derives: a secret_bytes (48 bytes, in the object), zeroed on every
            // way out of this block, a refusal included
            crypto::secret_bytes kiv(48);
            uint8_t* kp = reinterpret_cast<uint8_t*>(kiv.as_span().data());
            if (!crypto::detail::bcrypt_pbkdf(reinterpret_cast<const uint8_t*>(passphrase.data()), passphrase.size(), salt.p, salt.n, rounds, kp,
                                              fc->key_size + fc->iv_size)) {
                return KeyFileError::malformed;
            }
            clear.b.assign(sealed.n, 0);
            bool ok = true;
            if (fc->gcm) {
                crypto::aes_gcm g(bytes_of(kp, fc->key_size));
                Bytes joined(sealed.p, sealed.p + sealed.n);
                joined.insert(joined.end(), tag.p, tag.p + 16);
                auto o = g.open_to(mutable_bytes_of(clear.b.data(), clear.b.size()), bytes_of(kp + fc->key_size, 12), bytes_of(joined.data(), joined.size()));
                ok = o.has_value();
            } else {
                crypto::aes_ctr c(bytes_of(kp, fc->key_size), bytes_of(kp + fc->key_size, 16));
                c.xor_key_stream(mutable_bytes_of(clear.b.data(), clear.b.size()), bytes_of(sealed.p, sealed.n));
                unauthenticated = true;
            }
            if (!ok) {
                return KeyFileError::passphrase;
            }
        }
        const KeyFileError refused = unauthenticated ? KeyFileError::passphrase : KeyFileError::malformed;
        Reader pr(clear.b.data(), clear.b.size());
        uint32_t check1 = pr.u32();
        uint32_t check2 = pr.u32();
        if (!pr.ok()) {
            return refused;
        }
        if (check1 != check2) {
            return cipher.view() == "none" ? KeyFileError::malformed : KeyFileError::passphrase;
        }
        if (!read_private(pr, k)) {
            return refused;
        }
        // the padding: 1, 2, 3 … to the block's end
        size_t pad = pr.left();
        Span tail = pr.raw(pad);
        for (size_t i = 0; i < pad; ++i) {
            if (tail.p[i] != uint8_t(i + 1)) {
                return refused;
            }
        }
        if (pub.n != k.public_blob.size() || std::memcmp(pub.p, k.public_blob.data(), pub.n) != 0) {
            return refused;
        }
        return KeyFileError::none;
    }

    void write_key_fields(Writer& w, const KeyPair& k) {
        w.string(key_name(k.kind));
        switch (k.kind) {
            case KeyKind::ed25519: {
                auto pk = k.ed25519->public_key().bytes();
                auto seed = k.ed25519->seed();
                w.string(pk.data(), pk.size());
                size_t at = w.begin_string();
                w.raw(seed.bytes().data(), 32);
                w.raw(pk.data(), 32);
                w.end_string(at);
                break;
            }
            case KeyKind::ecdsa_p256: {
                auto q = k.p256->public_key().bytes();
                auto d = k.p256->bytes();
                w.string(curve_name(k.kind));
                w.string(q.data(), q.size());
                w.mpint(reinterpret_cast<const uint8_t*>(d.bytes().data()), d.bytes().size());
                break;
            }
            case KeyKind::ecdsa_p384: {
                auto q = k.p384->public_key().bytes();
                auto d = k.p384->bytes();
                w.string(curve_name(k.kind));
                w.string(q.data(), q.size());
                w.mpint(reinterpret_cast<const uint8_t*>(d.bytes().data()), d.bytes().size());
                break;
            }
            case KeyKind::ecdsa_p521: {
                auto q = k.p521->public_key().bytes();
                auto d = k.p521->bytes();
                w.string(curve_name(k.kind));
                w.string(q.data(), q.size());
                w.mpint(reinterpret_cast<const uint8_t*>(d.bytes().data()), d.bytes().size());
                break;
            }
            case KeyKind::rsa:
                rsa_parts(*k.rsa, w);
                break;
        }
    }

    void write_private(Writer& w, const KeyPair& k, uint32_t check) {
        w.u32(check);
        w.u32(check);
        write_key_fields(w, k);
        w.string(k.comment);
    }

    void write_openssh(const KeyPair& k, std::string_view passphrase, SecretBuffer& text, uint32_t rounds) {
        if (rounds == 0 || rounds > MaxBcryptRounds) {
            static_assert(MaxBcryptRounds == 1024, "the message names the bound");
            throw std::invalid_argument("ssh key: bcrypt_pbkdf rounds 1 to 1024 are written");
        }
        // both buffers sized once from the fields' lengths, so the section
        // in the clear is written without a growth; their writers wiping,
        // so a growth past the bound would still free no key (module
        // review C2)
        SecretBuffer priv, blob;
        const size_t priv_bound = 8 + key_fields_bound(k) + 4 + k.comment.size() + 16;
        priv.b.reserve(priv_bound);
        blob.b.reserve(sizeof OpensshMagic + 4 + 10 + 4 + 6 + 4 + 24 + 4 + 4 + k.public_blob.size() + 4 + priv_bound);
        uint32_t check;
        crypto::random::fill(mutable_bytes_of(&check, 4));
        {
            Writer w(priv.b, wiping);
            write_private(w, k, check);
            const size_t block = passphrase.empty() ? 8 : 16;
            for (uint8_t i = 1; priv.b.size() % block != 0; ++i) {
                w.u8(i);
            }
        }
        Writer w(blob.b, wiping);
        w.raw(OpensshMagic, sizeof OpensshMagic);
        if (passphrase.empty()) {
            w.string("none");
            w.string("none");
            w.string("");
        } else {
            uint8_t salt[16];
            crypto::random::fill(mutable_bytes_of(salt, 16));
            w.string("aes256-ctr");
            w.string("bcrypt");
            size_t at = w.begin_string();
            w.string(salt, 16);
            w.u32(rounds);
            w.end_string(at);
            crypto::secret_bytes kiv(48);   // the key and the IV derived, zeroed when the block ends
            uint8_t* kp = reinterpret_cast<uint8_t*>(kiv.as_span().data());
            crypto::detail::bcrypt_pbkdf(reinterpret_cast<const uint8_t*>(passphrase.data()), passphrase.size(), salt, 16, rounds, kp, 48);
            crypto::aes_ctr c(bytes_of(kp, 32), bytes_of(kp + 32, 16));
            c.xor_key_stream(mutable_bytes_of(priv.b.data(), priv.b.size()), bytes_of(priv.b.data(), priv.b.size()));
        }
        w.u32(1);
        w.string(k.public_blob);
        w.string(priv.b);
        // the base64 by crypto's coder of constant time (DESIGN 1579): each
        // value's character a sum of masks, never a table the key's bytes
        // index; the characters base64::standard writes, into a buffer zeroed
        // when it goes
        const size_t chars = (blob.b.size() + 2) / 3 * 4;
        SecretBuffer b64;
        b64.b.resize(chars);
        (void)crypto::detail::ct_text::base64_encode(blob.b.data(), blob.b.size(), reinterpret_cast<char*>(b64.b.data()));
        text.b.clear();
        text.b.reserve(chars + chars / 70 + 80);
        text.b.insert(text.b.end(), OpensshBegin.begin(), OpensshBegin.end());
        text.b.push_back('\n');
        for (size_t i = 0; i < chars; i += 70) {
            size_t n = chars - i < 70 ? chars - i : 70;
            text.b.insert(text.b.end(), b64.b.begin() + ptrdiff_t(i), b64.b.begin() + ptrdiff_t(i + n));
            text.b.push_back('\n');
        }
        text.b.insert(text.b.end(), OpensshEnd.begin(), OpensshEnd.end());
        text.b.push_back('\n');
    }

    KeyFileError read_pem(span<const byte> text, KeyPair& k) {
        auto block = crypto::detail::read_key_pem(text);
        if (!block) {
            return block.error().code() == crypto::errc::unsupported ? KeyFileError::unsupported : KeyFileError::malformed;
        }
        const auto der = block->der.as_span();
        if (block->label == "PRIVATE KEY") {
            if (auto e = crypto::ed25519::private_key::from_pkcs8_der(der)) {
                k.kind = KeyKind::ed25519;
                k.ed25519.emplace(std::move(*e));
            } else if (auto p = crypto::p256::private_key::from_pkcs8_der(der)) {
                k.kind = KeyKind::ecdsa_p256;
                k.p256.emplace(std::move(*p));
            } else if (auto p3 = crypto::p384::private_key::from_pkcs8_der(der)) {
                k.kind = KeyKind::ecdsa_p384;
                k.p384.emplace(std::move(*p3));
            } else if (auto p5 = crypto::p521::private_key::from_pkcs8_der(der)) {
                k.kind = KeyKind::ecdsa_p521;
                k.p521.emplace(std::move(*p5));
            } else if (auto r = crypto::rsa::private_key::from_pkcs8_der(der)) {
                k.kind = KeyKind::rsa;
                k.rsa.emplace(std::move(*r));
            } else {
                return KeyFileError::unsupported;
            }
        } else if (block->label == "EC PRIVATE KEY") {
            if (auto p = crypto::p256::private_key::from_sec1_der(der)) {
                k.kind = KeyKind::ecdsa_p256;
                k.p256.emplace(std::move(*p));
            } else if (auto p3 = crypto::p384::private_key::from_sec1_der(der)) {
                k.kind = KeyKind::ecdsa_p384;
                k.p384.emplace(std::move(*p3));
            } else if (auto p5 = crypto::p521::private_key::from_sec1_der(der)) {
                k.kind = KeyKind::ecdsa_p521;
                k.p521.emplace(std::move(*p5));
            } else {
                return KeyFileError::unsupported;
            }
        } else {
            auto r = crypto::rsa::private_key::from_pkcs1_der(der);
            if (!r) {
                return KeyFileError::malformed;
            }
            k.kind = KeyKind::rsa;
            k.rsa.emplace(std::move(*r));
        }
        k.make_public();
        return KeyFileError::none;
    }

    KeyFileError read_key_file(span<const byte> text, std::string_view passphrase, KeyPair& k, uint32_t& rounds) {
        rounds = 0;
        std::string_view v(reinterpret_cast<const char*>(text.data()), text.size());
        if (v.find(OpensshBegin) != std::string_view::npos) {
            return read_openssh(v, passphrase, k, rounds);
        }
        return read_pem(text, k);
    }
}
