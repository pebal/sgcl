//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The crypto module against OpenSSL: what a digest of a buffer costs, one
// algorithm, one side and one length a run. Prints one line: ns per call
// and MB/s.
//
//   crypto <case> <sgcl|openssl> [length=1024]
//
//   md5 sha1 sha256 sha512 sha3_256 one-shot digests: type::of(data) against
//                                   EVP_Digest with a fetched EVP_MD (md5's
//                                   Go side: benchmarks/go/crypto, md5.Sum)
//   sha256-portable sha512-portable
//   sha3_256-portable               the plain C++ compression over the same
//                                   bytes (sgcl only): the road a processor
//                                   without the instructions takes
//   blake2b_512 blake2s_256         BLAKE2 one-shot digests (RFC 7693):
//                                   type::of(data) against EVP_Digest
//   blake2b_mac blake2s_mac         keyed BLAKE2 with the 32-byte key:
//                                   blake2b_256 and blake2s_128 made with
//                                   it, against EVP_MAC BLAKE2BMAC/BLAKE2SMAC
//                                   of the same sizes (Go: New256(key),
//                                   New128(key), in a scratch module)
//   blake3                          BLAKE3's hash in one call: blake3::of
//                                   against the authors' C library (side
//                                   `reference`, when the build finds it:
//                                   SGCL_BENCH_BLAKE3); OpenSSL has none
//   text-hex-encode text-hex-decode the text of a secret (DESIGN 1582):
//   text-base64-encode              `length` bytes as lower-case hex or
//   text-base64-decode              padded base64 and back, into a buffer
//                                   made once, by crypto's constant-time
//                                   coder (side `sgcl`, ct_text.h) against
//                                   encoding's codec, whose tables the
//                                   characters index (side `reference`,
//                                   encode_to and decode_to)
//   text-base64url-encode           the same in base64url without the
//   text-base64url-decode           padding (jose's coder against
//   text-base32-decode              base64::raw_url) and base32 without it
//                                   (against base32::standard.
//                                   without_padding())
//   blake3-xof                      `length` bytes of BLAKE3's output over
//                                   "abc" (value_to against finalize)
//   argon2id                        Argon2id of a 28-byte password, t = 3,
//                                   p = 4, `length` KiB of memory (65536:
//                                   RFC 9106's second option), against
//                                   OpenSSL's ARGON2ID with four threads
//                                   (Go: argon2.IDKey, in a scratch module)
//   scrypt                          scrypt of a 28-byte password, r = 8,
//                                   p = 1, N = `length` (16384: 16 MiB),
//                                   against EVP_PBE_scrypt (Go: scrypt.Key,
//                                   in a scratch module)
//   hmac_sha256                     a tag with a fixed key: hmac_sha256::of
//                                   against HMAC() (sgcl makes the keyed
//                                   states in each call, as HMAC() does)
//   hmac_sha512                     the same with hmac_sha512 (sgcl only)
//   hkdf_sha256                     32 bytes of hkdf_sha256::derive_to, the
//                                   buffer the input key material, a salt
//                                   of 32 bytes and 5 bytes of info (sgcl
//                                   only): extract and expand, two keys set
//                                   up a call
//   pbkdf2_sha256                   32 bytes of pbkdf2<sha256>, a password
//                                   of 28 bytes, a salt of 16, `length`
//                                   iterations (sgcl only)
//   aes-portable-encrypt4           the bitsliced AES-128 (detail/
//   aes-portable-decrypt4           aes_portable.h) over the buffer in place,
//                                   four blocks a call of encrypt4/decrypt4,
//                                   the key set up once (sgcl only)
//   aes128gcm-seal aes256gcm-seal   an AEAD over the buffer with 13 bytes
//   (aes128ocb-, aes256ocb-: OCB of RFC 7253 the same way, against EVP's OCB)
//   chachapoly-seal                 of aad, as TLS has: seal_to into a
//   aes128gcm-open aes256gcm-open   buffer made once against EVP with one
//   chachapoly-open                 context keyed once and the nonce set
//                                   per message; open checks the tag
//   xchachapoly-seal                XChaCha20-Poly1305 the same way, a
//   xchachapoly-open                24-byte nonce (sgcl only: OpenSSL has
//                                   none; Go: chacha20poly1305.NewX, in a
//                                   scratch module)
//   chacha20                        `length` bytes of ChaCha20's keystream
//                                   XORed into a buffer made once, the
//                                   cipher keyed and its nonce set a call
//                                   (crypto::chacha20 against EVP_chacha20)
//   poly1305                        a Poly1305 tag of `length` bytes under
//                                   a fixed one-time key (the AEAD's
//                                   authenticator alone: its state of
//                                   detail/poly1305.h against EVP_MAC
//                                   POLY1305)
//   cshake128 cshake256             32 bytes of cSHAKE under the customization
//                                   "Email Signature" (Go: NewCSHAKE128/256;
//                                   OpenSSL has no cSHAKE of its own)
//   kmac128 kmac256                 a KMAC tag of 32 bytes, the key of 32
//                                   bytes set up each call, against EVP_MAC
//                                   KMAC128/KMAC256 likewise
//   shake128                        32 bytes of SHAKE128, what TurboSHAKE and
//   turboshake128 kt128 kt256       KT are measured beside (sgcl only: no
//                                   reference on this machine has them)
//   shake128-of                     the same through the one-shot
//                                   shake128::of, its frame and its sponge
//                                   zeroed (DESIGN 1484; Go:
//                                   sha3.SumSHAKE128; no OpenSSL side)
//   age-encrypt age-decrypt         an age file of `length` bytes to one X25519
//                                   recipient and back (sgcl only: no age on
//                                   this machine; its payload is
//                                   ChaCha20-Poly1305, which Go's x/crypto
//                                   measures in a scratch module)
//   age-stream-encrypt              the same through the streams: a writer
//   age-stream-decrypt              over io::discard, the plaintext written and
//   age-stream-decrypt-async        closed; a reader over an io::buffer of the
//                                   file read to the end in reads of 64 KiB
//                                   (-async: async_read(...).wait() on a
//                                   thread, a new block of 64 KiB per read)
//   age-stream-encrypt-pieces       age-stream-encrypt written in writes of
//                                   1000 bytes: each chunk gathered in the
//                                   writer's buffer before it is sealed
//   age-writer-make age-reader-make what making one costs: a writer made and
//                                   closed with nothing written (its header
//                                   sealed to one recipient), a reader made
//                                   over a buffer of the file (nothing read;
//                                   the state is a managed object, so the
//                                   process's CPU time shows the sweep's share)
//   xmldsig-sign xmldsig-verify     an enveloped ECDSA P-256 signature of a
//                                   document of `length` bytes and its
//                                   verification (sgcl only)
//   webauthn-login                  a login's answer verified: ES256, the
//                                   client data and the authenticator data
//                                   (sgcl only)
//   cose-verify                     a COSE_Sign1 of `length` bytes verified,
//                                   ES256 (sgcl only)
//   aes128ccm-seal aes128ccm-open   AES-128-CCM (12-byte nonce, 16-byte tag)
//   aes128gcmsiv-seal ...-open      and AES-GCM-SIV (RFC 8452) the same
//   aes256gcmsiv-seal ...-open      way, against EVP's CCM and GCM-SIV (Go
//                                   has neither)
//   aes128cmac                      a CMAC tag: one aes_cmac made once,
//                                   reset, update and value a call, against
//                                   EVP_MAC CMAC re-initialised with its key
//   aes128xts-encrypt ...-decrypt   XTS over the buffer as one data unit,
//   aes256xts-encrypt ...-decrypt   sector numbers counting up, against
//                                   EVP_aes_*_xts (Go: x/crypto/xts, in a
//                                   scratch module)
//   aes256cbc-decrypt               CBC decryption of the buffer (whole
//   aes256cbc-encrypt               blocks) in place, the chain carried from
//                                   call to call: aes_cbc's decrypt_blocks
//                                   (eight blocks at a time) and
//                                   encrypt_blocks (one chain), against
//                                   EVP_aes_256_cbc without padding (Go:
//                                   benchmarks/go/crypto, CryptBlocks)
//   aes256kw                        a key of `length` bytes (a multiple of
//                                   8) wrapped by aes_kw against
//                                   EVP_aes_256_wrap
//   aes256kwp                       a key of `length` bytes wrapped with
//                                   padding (RFC 5649) by aes_kw's
//                                   wrap_padded against EVP_aes_256_wrap_pad
//   aes256siv-seal aes256siv-open   AES-SIV (RFC 5297) with a 64-byte key
//                                   the way the AEADs above run, a 12-byte
//                                   nonce and 13 bytes of aad (sgcl only:
//                                   Go has none, EVP's SIV takes the nonce
//                                   as one more aad and is not measured here)
//   bcrypt                          bcrypt::verify of a hash of cost
//                                   `length` (no OpenSSL side; Go:
//                                   CompareHashAndPassword, scratch module)
//   key-pem-read key-pem-write      an RSA-2048 key's PKCS #8 PEM (1704
//                                   characters) read to its DER and written
//                                   from it: the base64 of a secret in
//                                   constant time (DESIGN 1484; Go:
//                                   pem.Decode and pem.EncodeToMemory,
//                                   benchmarks/go/crypto; no OpenSSL side)
//   totp                            a TOTP code, six digits, HMAC-SHA-1, one
//                                   time step after another (OpenSSL: HMAC()
//                                   and the truncation by hand; Go:
//                                   benchmarks/go/crypto)
//   aes256cbc-decrypt-single        the same one block at a time through
//                                   aes::decrypt_block (sgcl only): what
//                                   7zAES did before
//   random                          `length` random bytes a call into a
//                                   buffer made once: random::fill against
//                                   RAND_bytes (length 32: a key, a nonce)
//
// bench_crypto links libcrypto only when benchmarks/CMakeLists.txt finds
// OpenSSL (Homebrew's openssl@3); without it the openssl side is absent.
// bench_crypto_portable is this program over the library built with
// SGCL_CRYPTO_PORTABLE: every case on the plain C++ road (an AEAD's
// bitsliced AES and table-free GHASH, a digest's portable compression).
// The loop is the hash benchmark's: about two seconds (SGCL_BENCH_SECONDS
// in the environment for another time) after a quarter of a second thrown
// away, the pointer read through a volatile each call.
#include <tests/common/text_bytes.h>
#include <benchmarks/common.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/box.h>
#include <sgcl/crypto/crypto.h>
#include <sgcl/crypto/age.h>
#include <sgcl/crypto/detail/key_pem.h>
#include <sgcl/io/stream.h>
#include <sgcl/crypto/detail/aes_core.h>   // the bitsliced AES of the aes-portable cases

#if defined(SGCL_BENCH_OPENSSL)
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/kdf.h>
#include <openssl/params.h>
#include <openssl/rand.h>
#include <openssl/thread.h>
#endif

#if defined(SGCL_BENCH_BLAKE3)
#include <blake3.h>
#endif

#include <sgcl/encoding/base64.h>
#include <sgcl/encoding/hex.h>
#include <sgcl/crypto/detail/jose_text.h>
#include <sgcl/encoding/base32.h>
#include <src/crypto/detail/ct_text.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <type_traits>
#include <vector>

namespace {
    // A managed value the measured lambdas share: in a box, so that it
    // may live in the std::shared_ptr a lambda captures (a managed object
    // of its own there)
    template<class T>
    std::shared_ptr<sgcl::box<T>> kept(T v) {
        return std::make_shared<sgcl::box<T>>(std::move(v));
    }
}

namespace {
    volatile uint64_t sink;

    // calls between two looks at the clock: by the length, or 1 for the
    // password hashes, whose one call takes tens of milliseconds
    size_t batch_calls = 0;

    const unsigned char hmac_key[32] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16,
                                        17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32};

    std::vector<unsigned char> random_bytes(size_t n) {
        std::vector<unsigned char> b(n + 8);
        uint64_t s = 1;
        for (size_t i = 0; i < n; i += 8) {
            s += 0x9e3779b97f4a7c15ull;
            uint64_t z = s;
            z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
            z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
            z ^= z >> 31;
            for (int k = 0; k < 8; ++k) {
                b[i + k] = (unsigned char)(z >> (8 * k));
            }
        }
        return b;
    }

    template<class F>
    std::pair<uint64_t, double> run_for(F&& f, const unsigned char* data, size_t n, double seconds) {
        uint64_t calls = 0;
        uint64_t acc = 0;
        size_t batch = batch_calls != 0 ? batch_calls : n >= 16384 ? 64 : 1024;
        const unsigned char* volatile source = data;
        auto t0 = bench::Clock::now();
        double wall = 0;
        do {
            for (size_t i = 0; i < batch; ++i) {
                acc += f(source, n);
            }
            calls += batch;
            wall = bench::seconds_since(t0);
        } while (wall < seconds);
        sink = acc;
        return {calls, wall};
    }

    sgcl::span<const sgcl::byte> as_span(const unsigned char* p, size_t n) {
        return sgcl::span<const sgcl::byte>(reinterpret_cast<const sgcl::byte*>(p), n);
    }

    template<class H>
    auto sgcl_digest() {
        return [](const unsigned char* p, size_t n) {
            auto d = H::of(as_span(p, n));
            return uint64_t(d[0]) ^ uint64_t(d[H::digest_size - 1]) << 8;
        };
    }

    // The compression function alone over whole blocks, plus a final
    // block, from the initial values: the portable road of each digest
    template<size_t Block, class Word, size_t Words, class F>
    auto portable(const Word (&iv)[Words], F compress) {
        return [&iv, compress](const unsigned char* p, size_t n) {
            Word h[Words];
            std::memcpy(h, iv, sizeof h);
            compress(h, p, n / Block);
            unsigned char last[Block] = {};
            std::memcpy(last, p + n / Block * Block, n % Block);
            compress(h, last, 1);
            return uint64_t(h[0]);
        };
    }

    auto sha3_portable() {
        return [](const unsigned char* p, size_t n) {
            uint64_t a[25] = {};
            sgcl::crypto::detail::keccak_absorb_portable(a, p, n / 136, 136);
            sgcl::crypto::detail::keccak_permute_portable(a);
            return a[0];
        };
    }

#if defined(SGCL_BENCH_OPENSSL)
    auto openssl_digest(const char* name) {
        EVP_MD* md = EVP_MD_fetch(nullptr, name, nullptr);
        return [md](const unsigned char* p, size_t n) {
            unsigned char out[EVP_MAX_MD_SIZE];
            unsigned int len = 0;
            EVP_Digest(p, n, out, &len, md, nullptr);
            return uint64_t(out[0]) ^ uint64_t(out[len - 1]) << 8;
        };
    }
#endif

    // CBC in place, the chain carried on (the data turns to noise and
    // stays noise: the cost is the same); single: decryption a block at a
    // time through aes::decrypt_block, what 7zAES did before
    auto sgcl_cbc(bool encrypt, bool single) {
        auto cbc = std::make_shared<sgcl::crypto::aes_cbc>(as_span(hmac_key, 32), as_span(hmac_key, 16));
        auto a = std::make_shared<sgcl::crypto::aes>(as_span(hmac_key, 32));
        auto iv = std::make_shared<std::vector<unsigned char>>(16, 7);
        return [=](const unsigned char* p, size_t m) {
            unsigned char* q = const_cast<unsigned char*>(p);
            sgcl::span<sgcl::byte> b(reinterpret_cast<sgcl::byte*>(q), m / 16 * 16);
            if (encrypt) {
                cbc->encrypt_blocks(b, b);
                return uint64_t(q[0]);
            }
            if (!single) {
                cbc->decrypt_blocks(b, b);
                return uint64_t(q[0]);
            }
            sgcl::array<sgcl::byte, 16> in;
            for (size_t i = 0; i + 16 <= m; i += 16) {
                std::memcpy(in.data(), q + i, 16);
                auto out = a->decrypt_block(in);
                for (int j = 0; j < 16; ++j) {
                    q[i + j] = (unsigned char)(uint8_t(out[j]) ^ (*iv)[j]);
                }
                std::memcpy(iv->data(), in.data(), 16);
            }
            return uint64_t(q[0]);
        };
    }

    const unsigned char aead_nonce[24] = {0, 3, 6, 9, 12, 15, 18, 21, 24, 27, 30, 33};
    const unsigned char aead_aad[13] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};

    bool is_aead(const std::string& what) {
        return what.starts_with("aes128gcm-") || what.starts_with("aes256gcm-") || what.starts_with("chachapoly-") || what.starts_with("xchachapoly-")
            || what.starts_with("aes128ocb-") || what.starts_with("aes256ocb-")
            || what.starts_with("aes128ccm-") || what.starts_with("aes128gcmsiv-") || what.starts_with("aes256gcmsiv-");
    }

    // seal_to, or open_to of what was sealed once, over the n bytes of
    // data; the key is hmac_key's first key_size bytes, the nonce
    // aead_nonce's first nonce_size (12, or XChaCha's 24)
    template<class Aead>
    auto sgcl_aead(bool seal, const unsigned char* data, size_t n, size_t key_size) {
        constexpr size_t nonce_size = std::is_same_v<Aead, sgcl::crypto::xchacha20_poly1305> ? 24 : 12;
        auto aead = std::make_shared<Aead>(as_span(hmac_key, key_size));
        auto sealed = std::make_shared<std::vector<unsigned char>>(n + 16);
        auto out = std::make_shared<std::vector<unsigned char>>(n + 16);
        auto w = [](std::vector<unsigned char>& v) {
            return sgcl::span<sgcl::byte>(reinterpret_cast<sgcl::byte*>(v.data()), v.size());
        };
        aead->seal_to(w(*sealed), as_span(aead_nonce, nonce_size), as_span(data, n), as_span(aead_aad, 13));
        return [=](const unsigned char* p, size_t m) {
            if (seal) {
                return uint64_t(aead->seal_to(w(*out), as_span(aead_nonce, nonce_size), as_span(p, m), as_span(aead_aad, 13)));
            }
            auto r = aead->open_to(w(*out), as_span(aead_nonce, nonce_size), as_span(sealed->data(), m + 16), as_span(aead_aad, 13));
            if (!r) {
                std::fprintf(stderr, "sgcl: the tag does not verify\n");
                std::exit(1);
            }
            return uint64_t(*r);
        };
    }

#if defined(SGCL_BENCH_OPENSSL)
    // EVP as TLS stacks use it: one context keyed once, the nonce set per
    // message
    // CCM wants the tag's length before the key and the plaintext's length
    // before the AAD; the same context keyed once, the nonce set per message
    auto openssl_ccm(bool seal, const unsigned char* data, size_t n) {
        auto ctx = std::shared_ptr<EVP_CIPHER_CTX>(EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free);
        auto sealed = std::make_shared<std::vector<unsigned char>>(n + 16);
        auto out = std::make_shared<std::vector<unsigned char>>(n + 16);
        auto init = [](EVP_CIPHER_CTX* c, int enc) {
            EVP_CipherInit_ex(c, EVP_aes_128_ccm(), nullptr, nullptr, nullptr, enc);
            EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_AEAD_SET_IVLEN, 12, nullptr);
            EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_AEAD_SET_TAG, 16, nullptr);
            EVP_CipherInit_ex(c, nullptr, nullptr, hmac_key, nullptr, enc);
        };
        auto evp_seal = [](EVP_CIPHER_CTX* c, unsigned char* dst, const unsigned char* src, size_t m) {
            int k = 0, f = 0;
            EVP_CipherInit_ex(c, nullptr, nullptr, nullptr, aead_nonce, 1);
            EVP_CipherUpdate(c, nullptr, &k, nullptr, int(m));
            EVP_CipherUpdate(c, nullptr, &k, aead_aad, 13);
            EVP_CipherUpdate(c, dst, &k, src, int(m));
            EVP_CipherFinal_ex(c, dst + k, &f);
            EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_AEAD_GET_TAG, 16, dst + m);
            return uint64_t(k + f);
        };
        init(ctx.get(), seal ? 1 : 0);
        if (!seal) {
            EVP_CIPHER_CTX* enc = EVP_CIPHER_CTX_new();
            init(enc, 1);
            evp_seal(enc, sealed->data(), data, n);
            EVP_CIPHER_CTX_free(enc);
        }
        return [=](const unsigned char* p, size_t m) {
            if (seal) {
                return evp_seal(ctx.get(), out->data(), p, m);
            }
            int k = 0;
            EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_AEAD_SET_TAG, 16, sealed->data() + m);
            EVP_CipherInit_ex(ctx.get(), nullptr, nullptr, nullptr, aead_nonce, 0);
            EVP_CipherUpdate(ctx.get(), nullptr, &k, nullptr, int(m));
            EVP_CipherUpdate(ctx.get(), nullptr, &k, aead_aad, 13);
            if (EVP_CipherUpdate(ctx.get(), out->data(), &k, sealed->data(), int(m)) <= 0) {
                std::fprintf(stderr, "openssl: the tag does not verify\n");
                std::exit(1);
            }
            return uint64_t(k);
        };
    }

    auto openssl_aead(const std::string& what, bool seal, const unsigned char* data, size_t n) {
        const EVP_CIPHER* cipher = what.starts_with("aes128gcmsiv") ? EVP_CIPHER_fetch(nullptr, "AES-128-GCM-SIV", nullptr)
                                 : what.starts_with("aes256gcmsiv") ? EVP_CIPHER_fetch(nullptr, "AES-256-GCM-SIV", nullptr)
                                 : what.starts_with("aes128ocb") ? EVP_aes_128_ocb()
                                 : what.starts_with("aes256ocb") ? EVP_aes_256_ocb()
                                 : what.starts_with("aes128gcm") ? EVP_aes_128_gcm()
                                 : what.starts_with("aes256gcm") ? EVP_aes_256_gcm()
                                 : EVP_chacha20_poly1305();
        auto ctx = std::shared_ptr<EVP_CIPHER_CTX>(EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free);
        auto sealed = std::make_shared<std::vector<unsigned char>>(n + 16);
        auto out = std::make_shared<std::vector<unsigned char>>(n + 16);
        auto evp_seal = [cipher](EVP_CIPHER_CTX* c, unsigned char* dst, const unsigned char* src, size_t m) {
            int k = 0, f = 0;
            EVP_CipherInit_ex(c, nullptr, nullptr, nullptr, aead_nonce, 1);
            EVP_CipherUpdate(c, nullptr, &k, aead_aad, 13);
            EVP_CipherUpdate(c, dst, &k, src, int(m));
            EVP_CipherFinal_ex(c, dst + k, &f);
            EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_AEAD_GET_TAG, 16, dst + m);
            return uint64_t(k + f);
        };
        EVP_CipherInit_ex(ctx.get(), cipher, nullptr, hmac_key, nullptr, seal ? 1 : 0);
        if (!seal) {
            EVP_CIPHER_CTX* enc = EVP_CIPHER_CTX_new();
            EVP_CipherInit_ex(enc, cipher, nullptr, hmac_key, nullptr, 1);
            evp_seal(enc, sealed->data(), data, n);
            EVP_CIPHER_CTX_free(enc);
        }
        return [=](const unsigned char* p, size_t m) {
            if (seal) {
                return evp_seal(ctx.get(), out->data(), p, m);
            }
            int k = 0, f = 0;
            EVP_CipherInit_ex(ctx.get(), nullptr, nullptr, nullptr, aead_nonce, 0);
            EVP_CIPHER_CTX_ctrl(ctx.get(), EVP_CTRL_AEAD_SET_TAG, 16, sealed->data() + m);   // GCM-SIV's counter starts from it
            EVP_CipherUpdate(ctx.get(), nullptr, &k, aead_aad, 13);
            EVP_CipherUpdate(ctx.get(), out->data(), &k, sealed->data(), int(m));
            if (EVP_CipherFinal_ex(ctx.get(), out->data() + k, &f) <= 0) {
                std::fprintf(stderr, "openssl: the tag does not verify\n");
                std::exit(1);
            }
            return uint64_t(k + f);
        };
    }
#endif

}

int main(int argc, char** argv) {
    std::string side = argc > 2 ? argv[2] : "";
    if (argc < 3 || (side != "sgcl" && side != "openssl" && side != "reference")) {
        std::fprintf(stderr, "usage: crypto <md5|sha1|sha256|sha512|sha3_256|sha256-portable|sha512-portable|sha3_256-portable|hmac_sha256|random|<aes128gcm|aes256gcm|chachapoly>-<seal|open>> <sgcl|openssl> [length]\n");
        return 2;
    }
    namespace crypto = sgcl::crypto;
    std::string what = argv[1];
    size_t n = argc > 3 ? size_t(std::atoll(argv[3])) : 1024;
    auto data = random_bytes(n);
    if (what.starts_with("argon2") || what.starts_with("scrypt") || what.starts_with("bcrypt") || what.starts_with("pbkdf2")) {
        batch_calls = 1;
    }
    const char* seconds_text = std::getenv("SGCL_BENCH_SECONDS");
    const double seconds = seconds_text != nullptr && std::atof(seconds_text) > 0 ? std::atof(seconds_text) : 2.0;
    auto measure = [&](auto f) {
        run_for(f, data.data(), n, 0.25);   // thrown away
        auto [calls, wall] = run_for(f, data.data(), n, seconds);
        double ns = wall * 1e9 / double(calls);
        double mbs = double(n) * double(calls) / wall / 1e6;
        std::printf("crypto %s %s length=%zu ns/op=%.1f MB/s=%.0f wall=%.2fs\n", what.c_str(), side.c_str(), n, ns, mbs, wall);
    };
    if (what.starts_with("text-")) {
        namespace ct = crypto::detail::ct_text;
        const bool ref = side == "reference";
        const bool hex = what.starts_with("text-hex-");
        const auto* bytes = reinterpret_cast<const sgcl::byte*>(data.data());
        if (what.starts_with("text-base64url-") || what == "text-base32-decode") {
            const bool b32 = what == "text-base32-decode";
            const auto b32codec = sgcl::encoding::base32::standard.without_padding();
            const sgcl::span<const sgcl::byte> b(bytes, n);
            const auto in = std::make_shared<std::string>(std::string(b32 ? b32codec.encode(b).as_string_view() : sgcl::encoding::base64::raw_url.encode(b).as_string_view()));
            auto chars = std::make_shared<std::string>(in->size(), '\0');
            auto out = std::make_shared<std::vector<unsigned char>>(n + 8);
            if (what == "text-base64url-encode") {
                measure([=](const unsigned char* p, size_t m) {
                    if (ref) {
                        return uint64_t(sgcl::encoding::base64::raw_url.encode_to(sgcl::span<char>(chars->data(), chars->size()), sgcl::span<const sgcl::byte>(reinterpret_cast<const sgcl::byte*>(p), m)));
                    }
                    crypto::detail::b64url_encode(chars->data(), p, m);
                    return uint64_t((*chars)[0]);
                });
            } else {
                measure([=](const unsigned char*, size_t) {
                    const sgcl::span<sgcl::byte> o(reinterpret_cast<sgcl::byte*>(out->data()), out->size());
                    if (ref) {
                        auto r = b32 ? b32codec.decode_to(o, *in) : sgcl::encoding::base64::raw_url.decode_to(o, *in);
                        return uint64_t(r ? *r : 0);
                    }
                    size_t w = 0;
                    const bool ok = b32 ? ct::base32_decode_strict(in->data(), in->size(), out->data(), &w) : crypto::detail::b64url_decode(out->data(), in->data(), in->size());
                    return uint64_t(ok ? w + 1 : 0);
                });
            }
            return 0;
        }
        std::string text(hex ? 2 * n : (n + 2) / 3 * 4, '\0');
        if (hex) {
            sgcl::encoding::hex::encode_to(sgcl::span<char>(text.data(), text.size()), sgcl::span<const sgcl::byte>(bytes, n));
        } else {
            sgcl::encoding::base64::standard.encode_to(sgcl::span<char>(text.data(), text.size()), sgcl::span<const sgcl::byte>(bytes, n));
        }
        auto chars = std::make_shared<std::string>(text.size(), '\0');
        auto out = std::make_shared<std::vector<unsigned char>>(n + 3);
        const auto in = std::make_shared<std::string>(text);
        if (what == "text-hex-encode" || what == "text-base64-encode") {
            measure([=](const unsigned char* p, size_t m) {
                if (ref) {
                    const sgcl::span<const sgcl::byte> b(reinterpret_cast<const sgcl::byte*>(p), m);
                    return uint64_t(hex ? sgcl::encoding::hex::encode_to(sgcl::span<char>(chars->data(), chars->size()), b)
                                        : sgcl::encoding::base64::standard.encode_to(sgcl::span<char>(chars->data(), chars->size()), b));
                }
                if (hex) {
                    ct::hex_encode(p, m, chars->data());
                    return uint64_t((*chars)[0]);
                }
                return uint64_t(ct::base64_encode(p, m, chars->data()));
            });
        } else if (what == "text-hex-decode" || what == "text-base64-decode") {
            measure([=](const unsigned char*, size_t) {
                if (ref) {
                    const sgcl::span<sgcl::byte> o(reinterpret_cast<sgcl::byte*>(out->data()), out->size());
                    auto r = hex ? sgcl::encoding::hex::decode_to(o, *in) : sgcl::encoding::base64::standard.decode_to(o, *in);
                    return uint64_t(r ? *r : 0);
                }
                size_t w = 0;
                const bool ok = hex ? ct::hex_decode(in->data(), in->size(), out->data(), &w) : ct::base64_decode_strict(in->data(), in->size(), out->data(), &w);
                return uint64_t(ok ? w : 0);
            });
        } else {
            std::fprintf(stderr, "unknown case %s\n", what.c_str());
            return 2;
        }
        return 0;
    }
    bool seal = what.ends_with("-seal");
    if (is_aead(what) && side == "sgcl") {
        if (what.starts_with("aes128ccm")) {
            measure(sgcl_aead<crypto::aes_ccm>(seal, data.data(), n, 16));
        } else if (what.starts_with("aes128gcmsiv")) {
            measure(sgcl_aead<crypto::aes_gcm_siv>(seal, data.data(), n, 16));
        } else if (what.starts_with("aes256gcmsiv")) {
            measure(sgcl_aead<crypto::aes_gcm_siv>(seal, data.data(), n, 32));
        } else if (what.starts_with("aes128ocb")) {
            measure(sgcl_aead<crypto::aes_ocb>(seal, data.data(), n, 16));
        } else if (what.starts_with("aes256ocb")) {
            measure(sgcl_aead<crypto::aes_ocb>(seal, data.data(), n, 32));
        } else if (what.starts_with("aes128gcm")) {
            measure(sgcl_aead<crypto::aes_gcm>(seal, data.data(), n, 16));
        } else if (what.starts_with("aes256gcm")) {
            measure(sgcl_aead<crypto::aes_gcm>(seal, data.data(), n, 32));
        } else if (what.starts_with("xchachapoly")) {
            measure(sgcl_aead<crypto::xchacha20_poly1305>(seal, data.data(), n, 32));
        } else {
            measure(sgcl_aead<crypto::chacha20_poly1305>(seal, data.data(), n, 32));
        }
        return 0;
    }
    if (side == "sgcl") {
        if (what == "md5") {
            measure(sgcl_digest<crypto::md5>());
        } else if (what == "sha1") {
            measure(sgcl_digest<crypto::sha1>());
        } else if (what == "sha256") {
            measure(sgcl_digest<crypto::sha256>());
        } else if (what == "sha512") {
            measure(sgcl_digest<crypto::sha512>());
        } else if (what == "sha3_256") {
            measure(sgcl_digest<crypto::sha3_256>());
        } else if (what == "sha256-portable") {
            measure(portable<64>(crypto::detail::sha256_iv, crypto::detail::sha256_compress_portable));
        } else if (what == "sha512-portable") {
            measure(portable<128>(crypto::detail::sha512_iv, crypto::detail::sha512_compress_portable));
        } else if (what == "sha3_256-portable") {
            measure(sha3_portable());
        } else if (what == "aes256cbc-decrypt" || what == "aes256cbc-decrypt-single" || what == "aes256cbc-encrypt") {
            measure(sgcl_cbc(what == "aes256cbc-encrypt", what.ends_with("-single")));
        } else if (what == "age-encrypt" || what == "age-decrypt") {
            auto id = kept(crypto::age::identity::generate());
            auto file = kept(crypto::age::encrypt(as_span(data.data(), n), (*id)->to_recipient()));
            const bool enc = what == "age-encrypt";
            measure([id, file, enc](const unsigned char* p, size_t m) {
                if (enc) {
                    return uint64_t(crypto::age::encrypt(as_span(p, m), (*id)->to_recipient()).size());
                }
                return uint64_t(crypto::age::decrypt(**file, **id).value().size());
            });
        } else if (what == "age-stream-encrypt" || what == "age-stream-decrypt" || what == "age-stream-decrypt-async" || what == "age-writer-make" || what == "age-reader-make" ||
                   what == "age-stream-encrypt-pieces") {
            auto id = kept(crypto::age::identity::generate());
            auto file = kept(crypto::age::encrypt(as_span(data.data(), n), (*id)->to_recipient()));
            auto out = std::make_shared<std::vector<sgcl::byte>>(64 * 1024);
            const int op = what == "age-stream-encrypt" ? 0 : what == "age-stream-decrypt" ? 1 : what == "age-stream-decrypt-async" ? 2 : what == "age-writer-make" ? 3 : what == "age-reader-make" ? 4 : 5;
            measure([id, file, out, op](const unsigned char* p, size_t m) {
                if (op == 0 || op == 3 || op == 5) {
                    // the stream form: a writer over a sink, the plaintext in, closed
                    // (age-writer-make: made and closed, nothing written)
                    crypto::age::writer w(sgcl::io::writer(sgcl::io::discard), (*id)->to_recipient());
                    if (op == 0) {
                        (void)w.write(as_span(p, m));
                    }
                    for (size_t at = 0; op == 5 && at < m; at += 1000) {
                        (void)w.write(as_span(p + at, std::min<size_t>(1000, m - at)));
                    }
                    (void)w.close();
                    return uint64_t(m);
                }
                crypto::age::reader r(sgcl::io::reader(sgcl::io::buffer(sgcl::span<const sgcl::byte>(**file))), **id);
                if (op == 4) {
                    return uint64_t(sizeof(r));   // made only: the header is read by the first read
                }
                uint64_t got = 0;
                for (;;) {
                    auto k = op == 2 ? r.async_read(sgcl::slice<sgcl::byte>(sgcl::vector<sgcl::byte>(out->size()))).wait() : r.read(sgcl::span<sgcl::byte>(*out));
                    if (!k || *k == 0) {
                        break;
                    }
                    got += *k;
                }
                return got;
            });
        } else if (what == "xmldsig-sign" || what == "xmldsig-verify") {
            auto key = std::make_shared<crypto::p256::private_key>(crypto::p256::private_key::generate());
            std::string doc = "<Invoice ID=\"i\">";
            while (doc.size() < n) {
                doc += "<Line amount=\"10.00\">Bolts and nuts</Line>";
            }
            doc += "</Invoice>";
            auto text = kept(sgcl::string(doc));
            auto signed_doc = kept(crypto::xmldsig::sign_enveloped(**text, *key).value());
            const bool sign = what == "xmldsig-sign";
            measure([key, text, signed_doc, sign](const unsigned char*, size_t) {
                if (sign) {
                    return uint64_t(crypto::xmldsig::sign_enveloped(**text, *key).value().size());
                }
                return uint64_t(crypto::xmldsig::verify(**signed_doc, key->public_key()).value().references.size());
            });
        } else if (what == "cose-verify") {
            auto key = std::make_shared<crypto::p256::private_key>(crypto::p256::private_key::generate());
            auto msg = kept(crypto::cose::sign1(as_span(data.data(), n), *key));
            auto pub = kept(crypto::cose::key(key->public_key()));
            measure([msg, pub](const unsigned char*, size_t) {
                return uint64_t(crypto::cose::verify_sign1(**msg, **pub).value().size());
            });
        } else if (what == "webauthn-login") {
            // an assertion made here as an authenticator makes one: authData, the client data, ES256 in DER
            auto key = std::make_shared<crypto::p256::private_key>(crypto::p256::private_key::generate());
            const std::vector<unsigned char> challenge(32, 7);
            auto b64 = [](const unsigned char* p, size_t m) {
                return std::string(sgcl::encoding::base64::raw_url.encode(as_span(p, m)).as_string_view());
            };
            const std::string cd = "{\"type\":\"webauthn.get\",\"challenge\":\"" + b64(challenge.data(), 32) + "\",\"origin\":\"https://example.com\"}";
            auto rp_hash = crypto::sha256::of("example.com");
            std::vector<unsigned char> auth(reinterpret_cast<const unsigned char*>(rp_hash.data()), reinterpret_cast<const unsigned char*>(rp_hash.data()) + 32);
            auth.insert(auth.end(), {0x05, 0, 0, 0, 9});
            std::vector<unsigned char> signed_data = auth;
            auto cdh = crypto::sha256::of(as_span(reinterpret_cast<const unsigned char*>(cd.data()), cd.size()));
            signed_data.insert(signed_data.end(), reinterpret_cast<const unsigned char*>(cdh.data()), reinterpret_cast<const unsigned char*>(cdh.data()) + 32);
            auto sig = key->sign_digest(crypto::sha256::of(as_span(signed_data.data(), signed_data.size())));
            const std::vector<unsigned char> id = {1, 2, 3, 4};
            const std::string json = "{\"id\":\"AQIDBA\",\"rawId\":\"AQIDBA\",\"type\":\"public-key\",\"response\":{\"clientDataJSON\":\"" +
                                     b64(reinterpret_cast<const unsigned char*>(cd.data()), cd.size()) + "\",\"authenticatorData\":\"" + b64(auth.data(), auth.size()) +
                                     "\",\"signature\":\"" + b64(reinterpret_cast<const unsigned char*>(sig.data()), sig.size()) + "\"}}";
            auto answer = kept(sgcl::string(json));
            auto stored = kept(crypto::webauthn::credential{sgcl::vector<sgcl::byte>(as_span(id.data(), 4).begin(), as_span(id.data(), 4).end()), crypto::cose::key(key->public_key())});
            auto rp = kept(crypto::webauthn::relying_party{"example.com", "Example", sgcl::vector<sgcl::string>{"https://example.com"}});
            auto ch = std::make_shared<std::vector<unsigned char>>(challenge);
            measure([answer, stored, rp, ch](const unsigned char*, size_t) {
                return uint64_t(crypto::webauthn::verify_authentication(**rp, **answer, as_span(ch->data(), 32), **stored).value().sign_count);
            });
        } else if (what == "cshake128" || what == "cshake256") {
            const bool b128 = what == "cshake128";
            measure([b128](const unsigned char* p, size_t n) {
                unsigned char out[32];
                sgcl::span<sgcl::byte> o(reinterpret_cast<sgcl::byte*>(out), 32);
                if (b128) {
                    crypto::cshake128 x(text_bytes("Email Signature"));
                    x.update(as_span(p, n));
                    x.read_to(o);
                } else {
                    crypto::cshake256 x(text_bytes("Email Signature"));
                    x.update(as_span(p, n));
                    x.read_to(o);
                }
                return uint64_t(out[0]);
            });
        } else if (what == "shake128-of") {
            measure([](const unsigned char* p, size_t n) {
                auto out = crypto::shake128::of(as_span(p, n), 32);
                return uint64_t(out.as_span()[0]);
            });
        } else if (what == "kmac128" || what == "kmac256") {
            const bool b128 = what == "kmac128";
            measure([b128](const unsigned char* p, size_t n) {
                if (b128) {
                    crypto::kmac128 m(as_span(hmac_key, 32), 32);
                    m.update(as_span(p, n));
                    return uint64_t(m.value()[0]);
                }
                crypto::kmac256 m(as_span(hmac_key, 32), 32);
                m.update(as_span(p, n));
                return uint64_t(m.value()[0]);
            });
        } else if (what == "shake128" || what == "turboshake128" || what == "kt128" || what == "kt256") {
            const int which = what == "shake128" ? 0 : what == "turboshake128" ? 1 : what == "kt128" ? 2 : 3;
            measure([which](const unsigned char* p, size_t n) {
                unsigned char out[32];
                sgcl::span<sgcl::byte> o(reinterpret_cast<sgcl::byte*>(out), 32);
                if (which == 0) {
                    crypto::shake128 x;
                    x.update(as_span(p, n));
                    x.read_to(o);
                } else if (which == 1) {
                    crypto::turboshake128 x;
                    x.update(as_span(p, n));
                    x.read_to(o);
                } else if (which == 2) {
                    crypto::kt128 x;
                    x.update(as_span(p, n));
                    x.read_to(o);
                } else {
                    crypto::kt256 x;
                    x.update(as_span(p, n));
                    x.read_to(o);
                }
                return uint64_t(out[0]);
            });
        } else if (what == "aes128cmac") {
            auto mac = std::make_shared<crypto::aes_cmac>(as_span(hmac_key, 16));
            measure([mac](const unsigned char* p, size_t n) {
                mac->reset();
                mac->update(as_span(p, n));
                return uint64_t(mac->value()[0]);
            });
        } else if (what.starts_with("aes128xts-") || what.starts_with("aes256xts-")) {
            unsigned char k[64];
            for (int i = 0; i < 64; ++i) {
                k[i] = (unsigned char)(i * 3 + 1);
            }
            auto xts = std::make_shared<crypto::aes_xts>(as_span(k, what.starts_with("aes128") ? 32 : 64));
            auto sector = std::make_shared<uint64_t>(0);
            const bool enc = what.ends_with("-encrypt");
            measure([xts, sector, enc](const unsigned char* p, size_t n) {
                unsigned char* q = const_cast<unsigned char*>(p);
                sgcl::span<sgcl::byte> b(reinterpret_cast<sgcl::byte*>(q), n);
                if (enc) {
                    xts->encrypt_to(b, b, (*sector)++);
                } else {
                    xts->decrypt_to(b, b, (*sector)++);
                }
                return uint64_t(q[0]);
            });
        } else if (what == "aes256kw") {
            auto kek = std::make_shared<crypto::aes_kw>(as_span(hmac_key, 32));
            measure([kek](const unsigned char* p, size_t n) {
                auto w = kek->wrap(as_span(p, n / 8 * 8));
                return uint64_t(w[0]);
            });
        } else if (what == "aes256kwp") {
            auto kek = std::make_shared<crypto::aes_kw>(as_span(hmac_key, 32));
            measure([kek](const unsigned char* p, size_t n) {
                auto w = kek->wrap_padded(as_span(p, n));
                return uint64_t(w[0]);
            });
        } else if (what == "aes256siv-seal" || what == "aes256siv-open") {
            measure(sgcl_aead<crypto::aes_siv>(seal, data.data(), n, 64));
        } else if (what == "bcrypt") {
            sgcl::string h = crypto::bcrypt::generate(crypto::secret_text("correct horse battery staple").as_span(), int(n)).value();
            measure([h](const unsigned char*, size_t) {
                return uint64_t(crypto::bcrypt::verify(crypto::secret_text("correct horse battery staple").as_span(), h).has_value());
            });
        } else if (what == "key-pem-read" || what == "key-pem-write") {
            auto pem = std::make_shared<std::string>(crypto::rsa::private_key::generate(2048).to_pem().as_string_view());
            auto der = std::make_shared<std::vector<unsigned char>>();
            {
                auto k = crypto::detail::read_key_pem(as_span(reinterpret_cast<const unsigned char*>(pem->data()), pem->size()));
                der->assign(reinterpret_cast<const unsigned char*>(k->der.as_span().data()),
                            reinterpret_cast<const unsigned char*>(k->der.as_span().data()) + k->der.size());
            }
            std::fprintf(stderr, "key-pem: %zu characters, %zu bytes of DER\n", pem->size(), der->size());
            if (what == "key-pem-read") {
                measure([pem](const unsigned char*, size_t) {
                    auto k = crypto::detail::read_key_pem(as_span(reinterpret_cast<const unsigned char*>(pem->data()), pem->size()));
                    return uint64_t(k->der.size());
                });
            } else {
                measure([der](const unsigned char*, size_t) {
                    auto t = crypto::detail::write_key_pem("PRIVATE KEY", as_span(der->data(), der->size()));
                    return uint64_t(t.size());
                });
            }
        } else if (what == "totp") {
            auto step = std::make_shared<uint64_t>(1);
            measure([step](const unsigned char*, size_t) {
                sgcl::string code = crypto::hotp::generate(text_bytes("12345678901234567890"), (*step)++);
                return uint64_t(code[0]);
            });
        } else if (what == "blake2b_512") {
            measure(sgcl_digest<crypto::blake2b_512>());
        } else if (what == "blake2s_256") {
            measure(sgcl_digest<crypto::blake2s_256>());
        } else if (what == "blake2b_mac") {
            // the options hold the key, a secret of their own (DESIGN 838), made
            // once; in a box, as their salt and personalization are slices (853)
            crypto::blake2_options k;
            k.key = crypto::secret_bytes(32);
            std::memcpy(k.key.as_span().data(), hmac_key, 32);
            auto o = kept(std::move(k));
            measure([o](const unsigned char* p, size_t n) {
                auto t = crypto::blake2b_256::of(as_span(p, n), **o);
                return uint64_t(t[0]);
            });
        } else if (what == "blake2s_mac") {
            // the options hold the key, a secret of their own (DESIGN 838), made
            // once; in a box, as their salt and personalization are slices (853)
            crypto::blake2_options k;
            k.key = crypto::secret_bytes(32);
            std::memcpy(k.key.as_span().data(), hmac_key, 32);
            auto o = kept(std::move(k));
            measure([o](const unsigned char* p, size_t n) {
                auto t = crypto::blake2s_128::of(as_span(p, n), **o);
                return uint64_t(t[0]);
            });
        } else if (what == "blake3") {
            measure(sgcl_digest<crypto::blake3>());
        } else if (what == "blake3-xof") {
            measure([](const unsigned char* p, size_t n) {
                crypto::blake3 h;
                h.update("abc");
                unsigned char* q = const_cast<unsigned char*>(p);
                h.value_to(sgcl::span<sgcl::byte>(reinterpret_cast<sgcl::byte*>(q), n));
                return uint64_t(q[0]);
            });
        } else if (what == "argon2id") {
            measure([](const unsigned char*, size_t n) {
                auto k = crypto::argon2::derive(crypto::secret_text("correct horse battery staple").as_span(), text_bytes("0123456789abcdef"), 32,
                                                {.iterations = 3, .memory = uint32_t(n), .parallelism = 4});
                return uint64_t(k.size());
            });
        } else if (what == "scrypt") {
            measure([](const unsigned char*, size_t n) {
                auto k = crypto::scrypt::derive(crypto::secret_text("correct horse battery staple").as_span(), text_bytes("0123456789abcdef"), 32,
                                                {.cost = uint32_t(n), .block_size = 8, .parallelism = 1});
                return uint64_t(k.size());
            });
        } else if (what == "hmac_sha256") {
            measure([](const unsigned char* p, size_t n) {
                auto t = crypto::hmac_sha256::of(as_span(p, n), as_span(hmac_key, 32));
                return uint64_t(t[0]);
            });
        } else if (what == "hmac_sha512") {
            measure([](const unsigned char* p, size_t n) {
                auto t = crypto::hmac_sha512::of(as_span(p, n), as_span(hmac_key, 32));
                return uint64_t(t[0]);
            });
        } else if (what == "hkdf_sha256") {
            measure([](const unsigned char* p, size_t n) {
                unsigned char out[32];
                crypto::hkdf_sha256::derive_to(sgcl::span<sgcl::byte>(reinterpret_cast<sgcl::byte*>(out), 32), as_span(hmac_key, 32),
                                               as_span(p, n), as_span(reinterpret_cast<const unsigned char*>("bench"), 5));
                return uint64_t(out[0]);
            });
        } else if (what == "pbkdf2_sha256") {
            measure([](const unsigned char*, size_t n) {
                unsigned char out[32];
                crypto::pbkdf2<crypto::sha256>::derive_to(sgcl::span<sgcl::byte>(reinterpret_cast<sgcl::byte*>(out), 32),
                                                          as_span(reinterpret_cast<const unsigned char*>("correct horse battery staple"), 28),
                                                          as_span(reinterpret_cast<const unsigned char*>("0123456789abcdef"), 16), uint32_t(n));
                return uint64_t(out[0]);
            });
        } else if (what == "aes-portable-encrypt4" || what == "aes-portable-decrypt4") {
            auto key = std::make_shared<crypto::detail::AesPortableKey>();
            crypto::detail::aes_setup_portable(*key, hmac_key, 16);
            auto buffer = std::make_shared<std::vector<unsigned char>>(data.begin(), data.end());
            const bool enc = what == "aes-portable-encrypt4";
            measure([key, buffer, enc](const unsigned char*, size_t n) {
                unsigned char* b = buffer->data();
                for (size_t i = 0; i + 64 <= n; i += 64) {
                    if (enc) {
                        crypto::detail::aes_portable_encrypt4(*key, b + i, b + i);
                    } else {
                        crypto::detail::aes_portable_decrypt4(*key, b + i, b + i);
                    }
                }
                return uint64_t(b[0]);
            });
        } else if (what == "random") {
            measure([](const unsigned char* p, size_t n) {
                unsigned char* q = const_cast<unsigned char*>(p);
                crypto::random::fill(sgcl::span<sgcl::byte>(reinterpret_cast<sgcl::byte*>(q), n));
                return uint64_t(q[0]);
            });
        } else if (what == "chacha20") {
            auto out = std::make_shared<std::vector<unsigned char>>(n);
            measure([out](const unsigned char* p, size_t m) {
                crypto::chacha20 c(as_span(hmac_key, 32), as_span(aead_nonce, 12));
                c.xor_key_stream(sgcl::span<sgcl::byte>(reinterpret_cast<sgcl::byte*>(out->data()), m), as_span(p, m));
                return uint64_t((*out)[0]);
            });
        } else if (what == "poly1305") {
            measure([](const unsigned char* p, size_t m) {
                crypto::detail::Poly1305 mac;
                mac.init(hmac_key);
                mac.update(p, m);
                unsigned char tag[16];
                mac.finish(tag);
                return uint64_t(tag[0]);
            });
        } else {
            std::fprintf(stderr, "unknown case %s\n", what.c_str());
            return 2;
        }
        return 0;
    }
    if (side == "reference") {
#if defined(SGCL_BENCH_BLAKE3)
        if (what == "blake3") {
            measure([](const unsigned char* p, size_t n) {
                blake3_hasher h;
                blake3_hasher_init(&h);
                blake3_hasher_update(&h, p, n);
                unsigned char out[32];
                blake3_hasher_finalize(&h, out, 32);
                return uint64_t(out[0]);
            });
            return 0;
        }
        if (what == "blake3-xof") {
            measure([](const unsigned char* p, size_t n) {
                blake3_hasher h;
                blake3_hasher_init(&h);
                blake3_hasher_update(&h, "abc", 3);
                unsigned char* q = const_cast<unsigned char*>(p);
                blake3_hasher_finalize(&h, q, n);
                return uint64_t(q[0]);
            });
            return 0;
        }
#endif
        std::fprintf(stderr, "no reference side for %s\n", what.c_str());
        return 2;
    }
#if defined(SGCL_BENCH_OPENSSL)
    if (what.starts_with("xchachapoly-")) {
        std::fprintf(stderr, "no openssl side for %s\n", what.c_str());
        return 2;
    }
    if (what.starts_with("aes128ccm-")) {
        measure(openssl_ccm(seal, data.data(), n));
    } else if (what == "chacha20") {
        // the IV is the block counter (4 bytes, little-endian, 0) and the nonce
        auto ctx = std::shared_ptr<EVP_CIPHER_CTX>(EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free);
        auto out = std::make_shared<std::vector<unsigned char>>(n);
        EVP_CipherInit_ex(ctx.get(), EVP_chacha20(), nullptr, hmac_key, nullptr, 1);
        measure([ctx, out](const unsigned char* p, size_t m) {
            unsigned char iv[16] = {};
            std::memcpy(iv + 4, aead_nonce, 12);
            int k = 0;
            EVP_CipherInit_ex(ctx.get(), nullptr, nullptr, nullptr, iv, 1);
            EVP_CipherUpdate(ctx.get(), out->data(), &k, p, int(m));
            return uint64_t((*out)[0]);
        });
    } else if (what == "poly1305") {
        EVP_MAC* mac = EVP_MAC_fetch(nullptr, "POLY1305", nullptr);
        EVP_MAC_CTX* ctx = EVP_MAC_CTX_new(mac);
        measure([ctx](const unsigned char* p, size_t m) {
            unsigned char out[16];
            size_t len = 0;
            EVP_MAC_init(ctx, hmac_key, 32, nullptr);
            EVP_MAC_update(ctx, p, m);
            EVP_MAC_final(ctx, out, &len, 16);
            return uint64_t(out[0]);
        });
    } else if (is_aead(what)) {
        measure(openssl_aead(what, seal, data.data(), n));
    } else if (what == "kmac128" || what == "kmac256") {
        EVP_MAC* mac = EVP_MAC_fetch(nullptr, what == "kmac128" ? "KMAC128" : "KMAC256", nullptr);
        EVP_MAC_CTX* ctx = EVP_MAC_CTX_new(mac);
        measure([ctx](const unsigned char* p, size_t n) {
            size_t size = 32;
            OSSL_PARAM params[] = {OSSL_PARAM_construct_size_t("size", &size), OSSL_PARAM_construct_end()};
            unsigned char out[32];
            size_t len = 0;
            EVP_MAC_init(ctx, hmac_key, 32, params);
            EVP_MAC_update(ctx, p, n);
            EVP_MAC_final(ctx, out, &len, 32);
            return uint64_t(out[0]);
        });
    } else if (what == "shake128") {
        EVP_MD* md = EVP_MD_fetch(nullptr, "SHAKE128", nullptr);
        measure([md](const unsigned char* p, size_t n) {
            unsigned char out[32];
            EVP_MD_CTX* c = EVP_MD_CTX_new();
            EVP_DigestInit_ex(c, md, nullptr);
            EVP_DigestUpdate(c, p, n);
            EVP_DigestFinalXOF(c, out, 32);
            EVP_MD_CTX_free(c);
            return uint64_t(out[0]);
        });
    } else if (what == "aes128cmac") {
        EVP_MAC* mac = EVP_MAC_fetch(nullptr, "CMAC", nullptr);
        EVP_MAC_CTX* ctx = EVP_MAC_CTX_new(mac);
        OSSL_PARAM params[] = {OSSL_PARAM_construct_utf8_string("cipher", const_cast<char*>("AES-128-CBC"), 0), OSSL_PARAM_construct_end()};
        EVP_MAC_init(ctx, hmac_key, 16, params);
        measure([ctx](const unsigned char* p, size_t n) {
            unsigned char out[16];
            size_t len = 0;
            EVP_MAC_init(ctx, nullptr, 0, nullptr);
            EVP_MAC_update(ctx, p, n);
            EVP_MAC_final(ctx, out, &len, 16);
            return uint64_t(out[0]);
        });
    } else if (what.starts_with("aes128xts-") || what.starts_with("aes256xts-")) {
        unsigned char k[64];
        for (int i = 0; i < 64; ++i) {
            k[i] = (unsigned char)(i * 3 + 1);
        }
        const bool enc = what.ends_with("-encrypt");
        EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
        EVP_CipherInit_ex(ctx, what.starts_with("aes128") ? EVP_aes_128_xts() : EVP_aes_256_xts(), nullptr, k, nullptr, enc ? 1 : 0);
        auto sector = std::make_shared<uint64_t>(0);
        measure([ctx, sector](const unsigned char* p, size_t n) {
            unsigned char iv[16] = {};
            uint64_t s = (*sector)++;
            std::memcpy(iv, &s, 8);
            unsigned char* q = const_cast<unsigned char*>(p);
            int len = 0;
            EVP_CipherInit_ex(ctx, nullptr, nullptr, nullptr, iv, -1);
            EVP_CipherUpdate(ctx, q, &len, q, int(n));
            return uint64_t(q[0]);
        });
    } else if (what == "md5") {
        measure(openssl_digest("MD5"));
    } else if (what == "sha1") {
        measure(openssl_digest("SHA1"));
    } else if (what == "sha256") {
        measure(openssl_digest("SHA256"));
    } else if (what == "sha512") {
        measure(openssl_digest("SHA512"));
    } else if (what == "sha3_256") {
        measure(openssl_digest("SHA3-256"));
    } else if (what == "blake2b_512") {
        measure(openssl_digest("BLAKE2B-512"));
    } else if (what == "blake2s_256") {
        measure(openssl_digest("BLAKE2S-256"));
    } else if (what == "scrypt") {
        measure([](const unsigned char*, size_t n) {
            unsigned char out[32];
            EVP_PBE_scrypt("correct horse battery staple", 28, reinterpret_cast<const unsigned char*>("0123456789abcdef"), 16,
                           uint64_t(n), 8, 1, 0, out, 32);
            return uint64_t(out[0]);
        });
    } else if (what == "argon2id") {
        OSSL_set_max_threads(nullptr, 4);
        EVP_KDF* kdf = EVP_KDF_fetch(nullptr, "ARGON2ID", nullptr);
        measure([kdf](const unsigned char*, size_t n) {
            EVP_KDF_CTX* c = EVP_KDF_CTX_new(kdf);
            uint32_t t = 3, p = 4, threads = 4, m = uint32_t(n);
            OSSL_PARAM params[] = {
                OSSL_PARAM_construct_octet_string("pass", const_cast<char*>("correct horse battery staple"), 28),
                OSSL_PARAM_construct_octet_string("salt", const_cast<char*>("0123456789abcdef"), 16),
                OSSL_PARAM_construct_uint32("iter", &t),
                OSSL_PARAM_construct_uint32("threads", &threads),
                OSSL_PARAM_construct_uint32("lanes", &p),
                OSSL_PARAM_construct_uint32("memcost", &m),
                OSSL_PARAM_construct_end(),
            };
            unsigned char out[32];
            EVP_KDF_derive(c, out, 32, params);
            EVP_KDF_CTX_free(c);
            return uint64_t(out[0]);
        });
    } else if (what == "blake2b_mac" || what == "blake2s_mac") {
        bool b = what == "blake2b_mac";
        EVP_MAC* mac = EVP_MAC_fetch(nullptr, b ? "BLAKE2BMAC" : "BLAKE2SMAC", nullptr);
        auto ctx = std::shared_ptr<EVP_MAC_CTX>(EVP_MAC_CTX_new(mac), EVP_MAC_CTX_free);
        size_t size = b ? 32 : 16;
        OSSL_PARAM params[] = {OSSL_PARAM_construct_size_t("size", &size), OSSL_PARAM_construct_end()};
        EVP_MAC_init(ctx.get(), hmac_key, 32, params);
        measure([ctx, size](const unsigned char* p, size_t n) {
            unsigned char out[32];
            size_t len = 0;
            EVP_MAC_init(ctx.get(), nullptr, 0, nullptr);
            EVP_MAC_update(ctx.get(), p, n);
            EVP_MAC_final(ctx.get(), out, &len, size);
            return uint64_t(out[0]);
        });
    } else if (what == "aes256cbc-decrypt" || what == "aes256cbc-encrypt") {
        bool enc = what == "aes256cbc-encrypt";
        auto ctx = std::shared_ptr<EVP_CIPHER_CTX>(EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free);
        unsigned char iv[16] = {7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7};
        EVP_CipherInit_ex(ctx.get(), EVP_aes_256_cbc(), nullptr, hmac_key, iv, enc ? 1 : 0);
        EVP_CIPHER_CTX_set_padding(ctx.get(), 0);
        measure([ctx](const unsigned char* p, size_t m) {
            unsigned char* q = const_cast<unsigned char*>(p);
            int k = 0;
            EVP_CipherUpdate(ctx.get(), q, &k, q, int(m / 16 * 16));
            return uint64_t(q[0]) + uint64_t(k);
        });
    } else if (what == "aes256kw" || what == "aes256kwp") {
        auto ctx = std::shared_ptr<EVP_CIPHER_CTX>(EVP_CIPHER_CTX_new(), EVP_CIPHER_CTX_free);
        auto out = std::make_shared<std::vector<unsigned char>>(n + 16);
        const bool pad = what == "aes256kwp";
        measure([ctx, out, pad](const unsigned char* p, size_t m) {
            int k = 0, f = 0;
            EVP_CipherInit_ex(ctx.get(), pad ? EVP_aes_256_wrap_pad() : EVP_aes_256_wrap(), nullptr, hmac_key, nullptr, 1);
            EVP_CipherUpdate(ctx.get(), out->data(), &k, p, int(pad ? m : m / 8 * 8));
            EVP_CipherFinal_ex(ctx.get(), out->data() + k, &f);
            return uint64_t((*out)[0]) + uint64_t(k);
        });
    } else if (what == "totp") {
        auto step = std::make_shared<uint64_t>(1);
        const EVP_MD* md = EVP_sha1();
        measure([step, md](const unsigned char*, size_t) {
            unsigned char msg[8], out[20];
            uint64_t c = (*step)++;
            for (int i = 0; i < 8; ++i) {
                msg[i] = (unsigned char)(c >> (56 - 8 * i));
            }
            unsigned int len = 0;
            HMAC(md, "12345678901234567890", 20, msg, 8, out, &len);
            unsigned off = out[19] & 15;
            uint32_t bin = (uint32_t(out[off] & 0x7f) << 24 | uint32_t(out[off + 1]) << 16 | uint32_t(out[off + 2]) << 8 | out[off + 3]) % 1000000;
            char code[7];
            std::snprintf(code, sizeof code, "%06u", bin);
            return uint64_t(code[0]);
        });
    } else if (what == "hmac_sha256") {
        const EVP_MD* md = EVP_sha256();
        measure([md](const unsigned char* p, size_t n) {
            unsigned char out[32];
            unsigned int len = 0;
            HMAC(md, hmac_key, 32, p, n, out, &len);
            return uint64_t(out[0]);
        });
    } else if (what == "random") {
        measure([](const unsigned char* p, size_t n) {
            unsigned char* q = const_cast<unsigned char*>(p);
            RAND_bytes(q, int(n));
            return uint64_t(q[0]);
        });
    } else {
        std::fprintf(stderr, "no openssl side for %s\n", what.c_str());
        return 2;
    }
    return 0;
#else
    std::fprintf(stderr, "built without OpenSSL\n");
    return 2;
#endif
}
