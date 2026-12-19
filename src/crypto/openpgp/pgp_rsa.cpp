//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// RSA's part of OpenPGP (pgp.h), read only: a v4 (or v6) RSA secret key
// made into the module's key (§5.5.5.1), and the session key of an RSA
// PKESK (§5.1.3) decrypted and decoded in constant time with implicit
// rejection (§12.1.2, §13.5). The private operation is the module's own
// (sgcl/crypto/rsa.h: CRT, blinded, checked with e); what this file adds is
// the decoding: EME-PKCS1-v1_5's checks and the message's (the cipher, the
// key's length, its checksum) folded into one mask, the message moved to
// the front of its buffer by shifts of every power of two the offset may
// have, and, for a mask of zero, a message of the same form drawn from a
// key of the secret key and the ciphertext, chosen by the mask, so that a
// ciphertext an attacker made fails as the data that does not open, whatever
// failed and at what point.
#include <src/crypto/openpgp/pgp.h>
#include <src/crypto/detail/secret_digest.h>

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/crypto/detail/ec_field.h>
#include <sgcl/crypto/detail/rsa_math.h>
#include <sgcl/crypto/hmac.h>
#include <sgcl/crypto/rsa.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/crypto/sha256.h>

#include <cstdint>
#include <cstring>
#include <memory>
#include <utility>

namespace sgcl::inline v1::crypto::openpgp::detail {
    namespace {
        using crypto::detail::ct_barrier;
        using crypto::detail::ct_eq_mask;
        using crypto::detail::ct_zero_mask;
        namespace bn = crypto::detail::bn;

        // the bytes of a big-endian number after its zero bytes in front
        void strip(const U8*& p, size_t& n) noexcept {
            while (n && *p == 0) {
                ++p;
                --n;
            }
        }

        // All ones when a < b (both below 2^63)
        uint64_t lt_mask(uint64_t a, uint64_t b) noexcept {
            return ct_barrier(0 - ((a - b) >> 63));
        }

        // The key size of an AES cipher id (7, 8, 9), 0 for another, in
        // constant time
        uint64_t key_size_ct(uint64_t c) noexcept {
            return (ct_eq_mask(c, cipher::aes128) & 16) | (ct_eq_mask(c, cipher::aes192) & 24) | (ct_eq_mask(c, cipher::aes256) & 32);
        }

        constexpr size_t max_message = 1 + 32 + 2;   // a v3 PKESK's: the cipher, an AES-256 key, its checksum
    }

    std::unique_ptr<const crypto::rsa::private_key> rsa_key_of(const PublicKey& k, const U8* d, size_t dn, const U8* p, size_t pn, const U8* q,
                                                               size_t qn, const U8* u, size_t un, secret_bytes& rejection) {
        strip(d, dn);
        strip(p, pn);
        strip(q, qn);
        strip(u, un);
        const U8* e = k.e().data();
        size_t en = k.e().size();
        strip(e, en);
        if (k.n().empty() || pn == 0 || qn == 0 || dn > k.n().size() || pn > k.n().size() || qn > k.n().size()) {
            return nullptr;
        }
        // PKCS #1's order: its p is OpenPGP's q, so that its qInv (q^-1
        // mod p) is OpenPGP's u (p^-1 mod q); dP = d mod (q - 1) and
        // dQ = d mod (p - 1), each reduced in constant time
        const size_t kw = bn::words_for_bytes(pn > qn ? pn : qn);
        const size_t kd = bn::words_for_bytes(dn);
        bn::SecretWords<> w(kd + 4 * kw);
        bn::Word* dw = w.data();
        bn::Word* m = dw + kd;
        bn::Word* r = m + kw;
        bn::Word* t = r + kw;
        bn::Word* x = t + kw;
        bn::from_be(dw, kd, d, dn);
        secret_bytes dp(8 * kw), dq(8 * kw);
        for (int i = 0; i < 2; ++i) {
            bn::from_be(x, kw, i == 0 ? q : p, i == 0 ? qn : pn);
            bn::copy(m, x, kw);
            m[0] ^= 1;   // an odd prime less one (an even one fails the key's check below)
            bn::reduce(r, dw, kd, m, kw, t);
            bn::to_be(i == 0 ? ptr(dp) : ptr(dq), 8 * kw, r, kw);
        }
        const unsigned char* parts[8] = {k.n().data(), e, d, q, p, ptr(dp), ptr(dq), u};
        const size_t sizes[8] = {k.n().size(), en, dn, qn, pn, dp.size(), dq.size(), un};
        auto key = crypto::detail::RsaAccess::from_parts<crypto::detail::bn::OperatorDelete>(parts, sizes);
        if (!key) {
            return nullptr;
        }
        // the key of the implicit rejection: SHA-256 over a label and d
        sha256 h;
        static constexpr char label[] = "sgcl OpenPGP RSA implicit rejection";
        h.update(span<const byte>(reinterpret_cast<const byte*>(label), sizeof label - 1));
        h.update(span<const byte>(reinterpret_cast<const byte*>(d), dn));
        // d's last bytes in the hasher's buffer, the key in its words: the
        // hasher finished into the secret and zeroed (DESIGN 1484)
        rejection = secret_bytes(32);
        crypto::detail::finish_secret(h, ptr(rejection));
        return std::make_unique<const crypto::rsa::private_key>(std::move(*key));
    }

    void rsa_session(const SecretPart& sp, const U8* c, size_t cn, size_t key_size, U8* out, size_t& n) {
        const crypto::rsa::private_key& key = *sp.rsa;
        const size_t k = key.size();
        // the message of a failure: HMAC-SHA256 of the ciphertext under the
        // rejection key, two blocks, in the form a success has
        U8 fake[max_message];
        size_t fake_n;
        {
            U8 stream[64];
            for (U8 block = 0; block < 2; ++block) {
                hmac<sha256> mac(span<const byte>(reinterpret_cast<const byte*>(ptr(sp.rejection)), sp.rejection.size()));
                mac.update(span<const byte>(reinterpret_cast<const byte*>(&block), 1));
                mac.update(span<const byte>(reinterpret_cast<const byte*>(c), cn));
                const auto v = mac.value();
                std::memcpy(stream + 32 * block, v.data(), 32);
            }
            size_t at = 0, ks = key_size;
            if (key_size == 0) {   // v3: a cipher of the three AES's
                fake[0] = U8(cipher::aes128 + stream[0] % 3);
                ks = key_size_of(fake[0]);
                at = 1;
            }
            uint32_t sum = 0;
            for (size_t i = 0; i < ks; ++i) {
                fake[at + i] = stream[1 + i];
                sum += stream[1 + i];
            }
            fake[at + ks] = U8(sum >> 8);
            fake[at + ks + 1] = U8(sum);
            fake_n = at + ks + 2;
            crypto::detail::secure_zero(stream, sizeof stream);
        }
        // the ciphertext: k bytes at most, below n (public, as n is)
        strip(c, cn);
        secret_bytes em(k), cp(k);
        uint64_t good = 0;
        if (cn <= k && (key_size == 0 || key_size + 2 + 11 <= k)) {
            if (cn) {
                sgcl::detail::copy_bytes(ptr(cp) + k - cn, c, cn);
            }
            const auto nb = key.public_key().modulus();
            if (std::memcmp(ptr(cp), nb.data(), k) < 0) {
                good = crypto::detail::RsaAccess::private_op(key, ptr(em), ptr(cp)) ? ~uint64_t(0) : 0;
                good = ct_barrier(good);
            }
        }
        // EM = 00 || 02 || PS (8 or more non-zero bytes) || 00 || M (§12.1.2)
        const U8* e = ptr(em);
        good &= ct_zero_mask(e[0]) & ct_eq_mask(e[1], 2);
        uint64_t looking = ~uint64_t(0), sep = 0;
        for (size_t i = 2; i < k; ++i) {
            const uint64_t zero = ct_zero_mask(e[i]) & looking;
            sep |= zero & i;
            looking &= ~zero;
        }
        good &= ~looking & ~lt_mask(sep, 10);
        // M moved to the front: a shift by sep + 1, one power of two at a time
        secret_bytes m(k);
        sgcl::detail::copy_bytes(ptr(m), e, k);
        const uint64_t shift = (sep + 1) & ~looking;
        for (size_t s = 1; s < k; s <<= 1) {
            const uint8_t take = uint8_t(ct_zero_mask(shift & s) ^ ~uint64_t(0));
            for (size_t i = 0; i < k; ++i) {
                const U8 from = i + s < k ? ptr(m)[i + s] : 0;
                ptr(m)[i] = U8((from & take) | (ptr(m)[i] & ~take));
            }
        }
        const uint64_t mlen = uint64_t(k) - shift;
        // the message: v3 the cipher, the key and its checksum; v6 the key
        // of key_size bytes and its checksum (§5.1.3)
        const U8* mm = ptr(m);
        const uint64_t at = key_size == 0 ? 1 : 0;
        const uint64_t ks = key_size == 0 ? key_size_ct(mm[0]) : key_size;
        good &= ~ct_zero_mask(ks) & ct_eq_mask(mlen, at + ks + 2);
        uint64_t sum = 0, chk = 0;
        const size_t span = k < max_message ? k : max_message;
        for (size_t i = 0; i < span; ++i) {
            const uint64_t in_key = ~lt_mask(i, at) & lt_mask(i, at + ks);
            sum += mm[i] & in_key;
            chk |= (uint64_t(mm[i]) << 8) & ct_eq_mask(i, at + ks);
            chk |= uint64_t(mm[i]) & ct_eq_mask(i, at + ks + 1);
        }
        good &= ct_eq_mask(sum & 0xffff, chk);
        // the message or the fake, chosen by the mask
        const U8 pick = U8(good);
        for (size_t i = 0; i < max_message; ++i) {
            const U8 real = i < span ? mm[i] : 0;
            out[i] = U8((real & pick) | (fake[i < fake_n ? i : 0] & ~pick & (i < fake_n ? 0xff : 0)));
        }
        n = size_t((mlen & good) | (uint64_t(fake_n) & ~good));
        crypto::detail::secure_zero(fake, sizeof fake);
    }
}
