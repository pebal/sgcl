//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/family.h>
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/detail/der.h>
#include <sgcl/crypto/detail/ec_field.h>
#include <sgcl/crypto/detail/keys.h>
#include <sgcl/crypto/detail/key_pem.h>
#include <sgcl/crypto/detail/rsa_keygen.h>
#include <sgcl/crypto/detail/rsa_math.h>
#include <sgcl/crypto/detail/rsa_padding.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/hash_id.h>
#include <sgcl/crypto/family.h>
#include <sgcl/crypto/mixin/private_key.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// RSA (RFC 8017), Go's crypto/rsa: signatures in PKCS #1 v1.5 and PSS,
// encryption in OAEP, keys of 2048 bits and more made here, keys of 1024
// bits and more read from PKCS #1, PKCS #8 and SubjectPublicKeyInfo.
//
//   auto key = crypto::rsa::private_key::generate(3072);
//   auto sig = key.sign_digest_pss(crypto::hash_id::sha256, crypto::sha256::of(message));
//   bool ok = key.public_key().verify_digest_pss(crypto::hash_id::sha256, crypto::sha256::of(message), sig);
//
// A private key is move-only and zeroes its words when it goes; a public
// key is a plain value. PKCS #1 v1.5 decryption is not here and will not
// be (Bleichenbacher's attack, CRYPTO 1998, and its descendants): OAEP is
// the one encryption.
//
// What is secret: d, p, q, dP, dQ, qInv, the blinding factor, what the
// private operation takes in and gives out while it is blinded, and in
// decryption the whole encoded message. They go only through the
// constant-time arithmetic of detail/rsa_math.h (Montgomery products of a
// width fixed by the modulus, exponentiation by windows read through
// masks) and are zeroed when their scope ends. The private operation is
// CRT over p and q on a blinded input (c r^e, unblinded by r^-1 after),
// and its result is checked with the public exponent before it leaves (a
// fault in one half of CRT would otherwise give the factors away: Boneh,
// DeMillo and Lipton, 1997). A public key, a signature, a digest, a
// ciphertext and the parse of any encoding are not secret. The
// implementation has not been through an independent cryptographic audit.
namespace sgcl::inline v1::crypto::detail {
    // rsaEncryption, 1.2.840.113549.1.1.1 (RFC 8017 §A.1), and
    // id-RSASSA-PSS, 1.2.840.113549.1.1.10 (a key only for PSS, which is
    // not read)
    inline constexpr unsigned char oid_rsa_encryption[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x01};
    inline constexpr unsigned char oid_rsassa_pss[] = {0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x01, 0x0a};

    struct Rsa {
        static constexpr size_t min_bits = 1024;           // read
        static constexpr size_t min_generate_bits = 2048;  // made
        static constexpr size_t max_bits = 16384;
        static constexpr uint64_t max_exponent = (uint64_t(1) << 31) - 1;
        static constexpr size_t der_capacity = 12288;      // a key of max_bits in PKCS #8

        static error key_error(errc code, const char* what) noexcept {
            return error(code, string(std::string("sgcl::crypto::rsa: ") + what));
        }

        static error der_error(errc code, size_t offset, const char* what) noexcept {
            return error(code, uint64_t(offset), string(std::string("sgcl::crypto::rsa: ") + what));
        }

        // The error of every failed decryption, whatever failed
        static error decryption_error() noexcept {
            return error(errc::authentication, string("sgcl::crypto::rsa: decryption error"));
        }

        template<class W>
        SGCL_INLINE_HOT static vector<byte> take(const W& w) noexcept {
            const byte* p = reinterpret_cast<const byte*>(w.data());
            return vector<byte>(p, p + w.size());
        }

        // An INTEGER of k words
        template<class W>
        SGCL_INLINE_HOT static void put_words(W& w, const uint64_t* a, size_t k, unsigned char* tmp) noexcept {
            bn::to_be(tmp, 8 * k, a, k);
            w.put_unsigned(tmp, 8 * k);
            secure_zero(tmp, 8 * k);
        }

        // The AlgorithmIdentifier { rsaEncryption, NULL }
        template<class W>
        static void put_algorithm(W& w) noexcept {
            size_t mark = w.size();
            w.put(0x00);
            w.put(der::null);
            size_t m = w.size();
            w.put(oid_rsa_encryption, sizeof oid_rsa_encryption);
            w.wrap(der::object_identifier, m);
            w.wrap(der::sequence, mark);
        }

        // The AlgorithmIdentifier of an RSA key: rsaEncryption with NULL
        // parameters, as Go reads it (an RSASSA-PSS key, or another
        // algorithm, is unsupported; parameters other than NULL malformed)
        SGCL_API static expected<void, error> read_algorithm(DerReader& in) noexcept;

        // Whether d (words little-endian words) is above 2^(bits/2), FIPS
        // 186-5 A.1.1's lower bound on a private exponent: a bit above
        // bits/2, or the bit at bits/2 and one below it. Every word read
        // and ORed, one answer: d is a secret, the answer a rejection of a
        // key never given out (about one key in 2^(bits/2))
        SGCL_API static bool d_above_half(const uint64_t* d, size_t words, size_t bits) noexcept;
    };

    template<class Release>
    class RsaPrivateKey;

    // An RSA public key: the modulus n and the exponent e, checked when it
    // is made (n odd, of 1024 to 16384 bits; e odd, 3 to 2^31 - 1). A plain
    // value: copied and compared freely. It verifies signatures and
    // encrypts
    class RsaPublicKey {
        template<class> friend class RsaPrivateKey;
        friend struct RsaAccess;
        using Word = bn::Word;

    public:
        using families = sgcl::families<family::public_key, family::verifier>;

        // A key from its modulus (big-endian bytes, leading zeros allowed)
        // and exponent, as a JWK or a program's own format gives them.
        // errc::invalid_key for an even modulus or an exponent that is
        // even or below 3; errc::unsupported for a modulus of fewer than
        // 1024 bits or more than 16384, an exponent above 2^31 - 1
        SGCL_API static expected<RsaPublicKey, error> from_modulus(span<const byte> n, uint64_t e) noexcept;

        // An RSAPublicKey of PKCS #1 (RFC 8017 §A.1.1, "RSA PUBLIC KEY" in
        // PEM): SEQUENCE { modulus, publicExponent }
        SGCL_INLINE_HOT static expected<RsaPublicKey, error> from_pkcs1_der(span<const byte> der) noexcept {
            DerReader in(detail::bytes(der.data()), der.size());
            auto k = _read_pkcs1(in);
            if (k && !in.empty()) {
                return unexpected<error>(Rsa::der_error(errc::malformed, in.offset(), "DER: data after the key"));
            }
            return k;
        }

        // A SubjectPublicKeyInfo (RFC 5280 §4.1.2.7, RFC 3279 §2.3.1,
        // "PUBLIC KEY" in PEM) of an rsaEncryption key
        SGCL_API static expected<RsaPublicKey, error> from_pkix_der(span<const byte> der) noexcept;

        // A copy holds the modulus and its constant of its own: an
        // allocation, nothing that fails otherwise
        RsaPublicKey(const RsaPublicKey&) noexcept = default;
        RsaPublicKey& operator=(const RsaPublicKey&) noexcept = default;
        RsaPublicKey(RsaPublicKey&&) noexcept = default;
        // Onto itself it stays the key it was (the default would hand the
        // vectors to themselves, which a std::vector may leave empty)
        SGCL_API RsaPublicKey& operator=(RsaPublicKey&& other) noexcept;

        // The modulus's bits: 2048 for a 2048-bit key
        SGCL_INLINE_HOT size_t bits() const {
            _check();
            return _bits;
        }

        // The modulus's bytes: the length of a signature and of a
        // ciphertext
        SGCL_INLINE_HOT size_t size() const {
            _check();
            return _size();
        }

        // n, big-endian, size() bytes
        SGCL_INLINE_HOT vector<byte> modulus() const {
            _check();
            vector<byte> out(_size());
            bn::to_be(detail::bytes(out.data()), _size(), _n.data(), _n.size());
            return out;
        }

        SGCL_INLINE_HOT uint64_t exponent() const {
            _check();
            return _e;
        }

        // The RSAPublicKey of PKCS #1, as Go's x509.MarshalPKCS1PublicKey
        // writes it
        SGCL_INLINE_HOT vector<byte> to_pkcs1_der() const {
            _check();
            auto w = std::make_unique<DerWriter<Rsa::der_capacity>>();
            _write_pkcs1(*w);
            return Rsa::take(*w);
        }

        // The SubjectPublicKeyInfo, as Go's x509.MarshalPKIXPublicKey
        // writes it
        SGCL_API vector<byte> to_pkix_der() const;

        // Whether signature is the PKCS #1 v1.5 signature (RFC 8017 §8.2)
        // of digest, made by the hash id names, under this key: the
        // signature is exactly size() bytes, below n, and the message it
        // opens to is, byte for byte, the one encoding of the digest
        // (the whole encoded message is compared, never parsed: no
        // parameters or trailing bytes a lax parser would let through).
        // A digest of another length than id's is false too: a
        // verification never throws, since in X.509 the hash comes with
        // the data (the signature's AlgorithmIdentifier), and an exception
        // there would be a certificate's way to stop a program.
        // [[nodiscard]]: a check whose result is dropped was never made
        [[nodiscard]] SGCL_API bool verify_digest(hash_id id, span<const byte> digest, span<const byte> signature) const;

        // Whether signature is a PSS signature (RFC 8017 §8.1) of digest
        // under this key, MGF1 over the same hash as the digest, the salt
        // of any length (as Go's PSSSaltLengthAuto: what sign_digest_pss
        // makes, a salt as long as the digest, and every other length
        // verify). A digest of another length than id's is false, as for
        // verify_digest
        [[nodiscard]] SGCL_INLINE_HOT bool verify_digest_pss(hash_id id, span<const byte> digest, span<const byte> signature) const {
            return _verify_pss(id, digest, signature, nullptr);
        }

        // The same with the salt's length fixed (RFC 8017 §9.1.2 as
        // written, Go's PSSSaltLengthEqualsHash when salt_length is the
        // digest's): a signature with a salt of any other length is false,
        // as is a length the key has no room for. What a certificate's
        // RSASSA-PSS-params ask
        [[nodiscard]] SGCL_INLINE_HOT bool verify_digest_pss(hash_id id, span<const byte> digest, span<const byte> signature, size_t salt_length) const {
            return _verify_pss(id, digest, signature, &salt_length);
        }

        // The same three of a message, hashed here by id: verify_digest
        // and verify_digest_pss of its digest (the digest on the stack).
        // An id that is none of hash_id's is std::invalid_argument, as
        // digest_size(id) is
        [[nodiscard]] SGCL_INLINE_HOT bool verify(hash_id id, span<const byte> message, span<const byte> signature) const {
            return visit_hash(id, [&](auto t) {
                auto d = decltype(t)::type::of(message);
                return verify_digest(id, span<const byte>(d.data(), d.size()), signature);
            });
        }

        // The form of family::verifier: verify(hash_id::sha256, message,
        // signature), the PKCS #1 v1.5 signature with SHA-256 that
        // sign(message) gives (RS256)
        [[nodiscard]] SGCL_INLINE_HOT bool verify(span<const byte> message, span<const byte> signature) const {
            const auto d = sha256::of(message);
            return verify_digest(hash_id::sha256, span<const byte>(d.data(), d.size()), signature);
        }

        [[nodiscard]] SGCL_INLINE_HOT bool verify_pss(hash_id id, span<const byte> message, span<const byte> signature) const {
            return visit_hash(id, [&](auto t) {
                auto d = decltype(t)::type::of(message);
                return _verify_pss(id, span<const byte>(d.data(), d.size()), signature, nullptr);
            });
        }

        [[nodiscard]] SGCL_INLINE_HOT bool verify_pss(hash_id id, span<const byte> message, span<const byte> signature, size_t salt_length) const {
            return visit_hash(id, [&](auto t) {
                auto d = decltype(t)::type::of(message);
                return _verify_pss(id, span<const byte>(d.data(), d.size()), signature, &salt_length);
            });
        }

        // message encrypted with RSAES-OAEP (RFC 8017 §7.1): the label's
        // hash and MGF1 both by id (Go's EncryptOAEP), an empty label.
        // size() bytes. The message is at most max_oaep_message_size(id)
        // bytes (size() - 2 hLen - 2: 190 for a 2048-bit key and SHA-256);
        // a longer one is std::invalid_argument. The message and the label
        // are bytes or text, which a slice of bytes takes both
        SGCL_API vector<byte> encrypt_oaep(hash_id id, span<const byte> message) const;

        // The same with a label, which the decryption must be given
        SGCL_API vector<byte> encrypt_oaep(hash_id id, span<const byte> message, span<const byte> label) const;

        // The same with MGF1 over another hash than the label's (Java's
        // "OAEPWithSHA-256AndMGF1Padding" is SHA-256 with MGF1 over SHA-1)
        SGCL_API vector<byte> encrypt_oaep(hash_id id, hash_id mgf1, span<const byte> message, span<const byte> label) const;

        // The longest message encrypt_oaep takes under id: size() - 2 hLen
        // - 2, or 0 when the key is too small for the hash at all
        SGCL_INLINE_HOT size_t max_oaep_message_size(hash_id id) const {
            _check();
            return _max_oaep(id);
        }

        // The same modulus and exponent; a key moved from is
        // std::logic_error, as everywhere
        SGCL_INLINE_HOT friend bool operator==(const RsaPublicKey& a, const RsaPublicKey& b) {
            a._check();
            b._check();
            return a._e == b._e && a._n == b._n;
        }

    private:
        std::vector<Word> _n;    // kn words
        std::vector<Word> _rr;   // R^2 mod n
        Word _m0inv = 0;
        uint64_t _e = 0;
        size_t _bits = 0;

        RsaPublicKey() = default;

        // A key moved from has no modulus (the vectors went with the move;
        // _bits and _e stay, so every public member checks first)
        SGCL_INLINE_HOT void _check() const {
            if (_n.empty()) {
                moved_from("sgcl::crypto::rsa::public_key");
            }
        }

        SGCL_INLINE_HOT size_t _size() const noexcept {
            return (_bits + 7) / 8;
        }

        SGCL_INLINE_HOT size_t _max_oaep(hash_id id) const {
            size_t h = digest_size(id);
            return _size() >= 2 * h + 2 ? _size() - 2 * h - 2 : 0;
        }

        SGCL_INLINE_HOT bn::Modulus _mod() const noexcept {
            return bn::Modulus{_n.data(), _rr.data(), nullptr, _m0inv, _n.size()};
        }

        SGCL_INLINE_HOT void _check_digest(hash_id id, span<const byte> digest) const {
            _check();
            if (digest.size() != digest_size(id)) {
                throw invalid_argument("sgcl::crypto::rsa: the digest is not of the hash's length");
            }
        }

        SGCL_API static expected<RsaPublicKey, error> _make(const unsigned char* n, size_t len, uint64_t e, size_t offset) noexcept;

        // SEQUENCE { INTEGER n, INTEGER e } at the reader
        SGCL_API static expected<RsaPublicKey, error> _read_pkcs1(DerReader& in) noexcept;

        // INTEGER n, INTEGER e, as the writer takes them (last first)
        template<class W>
        void _write_numbers(W& w) const noexcept {
            unsigned char eb[8];
            for (int i = 0; i < 8; ++i) {
                eb[i] = static_cast<unsigned char>(_e >> (56 - 8 * i));
            }
            w.put_unsigned(eb, 8);
            std::vector<unsigned char> tmp(8 * _n.size());
            Rsa::put_words(w, _n.data(), _n.size(), tmp.data());
        }

        template<class W>
        SGCL_INLINE_HOT void _write_pkcs1(W& w) const noexcept {
            size_t mark = w.size();
            _write_numbers(w);
            w.wrap(der::sequence, mark);
        }

        // s^e mod n for s below n, into out (kn words). The words it works
        // in are zeroed when freed: under encrypt_oaep, s is the encoded
        // message, and m·R mod n would give it back from freed memory
        SGCL_API void _power(Word* out, const Word* s) const noexcept;

        // The signature (size() bytes, below n) raised to e, as size()
        // bytes into em; false for a signature of another length or not
        // below n (RFC 8017 §8.2.2 step 1, §5.2.2 step 1)
        SGCL_API bool _open(span<const byte> signature, unsigned char* em) const noexcept;

        // verify_digest_pss: the salt's length read from the signature
        // (salt_length null) or the one given
        SGCL_API bool _verify_pss(hash_id id, span<const byte> digest, span<const byte> signature, const size_t* salt_length) const;

        SGCL_INLINE_HOT vector<byte> _encrypt(hash_id id, hash_id mgf, span<const byte> message, span<const byte> label) const {
            unsigned char seed[64];
            random::fill(span<byte>(reinterpret_cast<byte*>(seed), digest_size(id)));
            vector<byte> out = _encrypt(id, mgf, message, label, seed);
            secure_zero(seed, sizeof seed);
            return out;
        }

        // with the seed given (hLen bytes): the tests' known answers
        SGCL_API vector<byte> _encrypt(hash_id id, hash_id mgf, span<const byte> message, span<const byte> label, const unsigned char* seed) const;
    };

    // An RSA private key: the public key and d, p, q, dP, dQ, qInv, with
    // the Montgomery constants of p and q, in one block of words zeroed
    // when the key goes. Move-only: clone() copies by name, a move leaves
    // the source empty (a call on it is std::logic_error). Release is how
    // the zeroed words go back (a test's probe; the key of the API is
    // RsaPrivateKey<bn::OperatorDelete>)
    template<class Release>
    class RsaPrivateKey
    : public mixin::private_key<RsaPrivateKey<Release>> {
        using Word = bn::Word;
        using Words = bn::SecretWords<Release>;
        friend struct KeyPemForms<RsaPrivateKey>;

    public:
        using families = sgcl::families<family::private_key, family::signer>;

        // The PEM and the encrypted forms are mixin::private_key's, over
        // to_pkcs8_der and from_pkcs8_der, with "RSA PRIVATE KEY" (PKCS #1,
        // from_pkcs1_der) beside PRIVATE KEY
        using mixin::private_key<RsaPrivateKey>::from_pkcs8_der;
        using mixin::private_key<RsaPrivateKey>::to_pkcs8_der;

        // A new key of bits bits (2048 to 16384; another number is
        // std::invalid_argument), e = 65537, from crypto::random. Two
        // primes of half the bits each; d = e^-1 mod (p - 1)(q - 1)
        static RsaPrivateKey generate(size_t bits) {
            if (bits < Rsa::min_generate_bits || bits > Rsa::max_bits) {
                throw invalid_argument("sgcl::crypto::rsa: a key of " + std::to_string(bits) + " bits (2048 to 16384 are made)");
            }
            for (;;) {
                auto k = _generate(bits);
                if (k) {
                    return std::move(*k);
                }
            }
        }

        // An RSAPrivateKey of PKCS #1 (RFC 8017 §A.1.2, "RSA PRIVATE KEY"
        // in PEM), two primes (version 0; a multi-prime key is
        // unsupported). The key is checked whole: n = p q, qInv q = 1 mod
        // p, dP = d mod (p - 1) and e dP = 1 mod (p - 1), and the same for
        // q; a key that fails is errc::invalid_key
        SGCL_INLINE_HOT static expected<RsaPrivateKey, error> from_pkcs1_der(span<const byte> der) noexcept {
            DerReader in(detail::bytes(der.data()), der.size());
            auto k = _read_pkcs1(in);
            if (k && !in.empty()) {
                return unexpected<error>(Rsa::der_error(errc::malformed, in.offset(), "DER: data after the key"));
            }
            return k;
        }

        // A PKCS #8 PrivateKeyInfo ("PRIVATE KEY" in PEM) of an
        // rsaEncryption key, or its version 2 (RFC 5958) with the public
        // key after it, which is skipped (the private key holds n and e
        // and is checked whole). A public key in a version 1 (v1, 0)
        // structure is malformed (RFC 5958 §2: v2 alone has it)
        static expected<RsaPrivateKey, error> from_pkcs8_der(span<const byte> der) noexcept {
            DerReader in(detail::bytes(der.data()), der.size());
            DerReader seq;
            if (!in.read(der::sequence, seq) || !in.empty()) {
                return unexpected<error>(Rsa::der_error(errc::malformed, in.offset(), "DER: a PKCS#8 key is one SEQUENCE"));
            }
            static constexpr unsigned char v0[] = {0x00};
            static constexpr unsigned char v1[] = {0x01};
            bool version2 = false;
            if (seq.read_exact(der::integer, v1, 1)) {
                version2 = true;
            } else if (!seq.read_exact(der::integer, v0, 1)) {
                return unexpected<error>(Rsa::der_error(errc::malformed, seq.offset(), "DER: a PKCS#8 version is 0 or 1"));
            }
            if (auto a = Rsa::read_algorithm(seq); !a) {
                return unexpected<error>(a.error());
            }
            DerReader inner;
            size_t at = seq.offset();
            if (!seq.read(der::octet_string, inner)) {
                return unexpected<error>(Rsa::der_error(errc::malformed, at, "DER: a PKCS#8 privateKey is an OCTET STRING"));
            }
            auto k = _read_pkcs1(inner);
            if (!k) {
                return k;
            }
            if (!inner.empty()) {
                return unexpected<error>(Rsa::der_error(errc::malformed, inner.offset(), "DER: data after the RSAPrivateKey"));
            }
            DerReader skip;
            if (seq.peek(der::context0)) {
                size_t element = seq.offset();
                if (!seq.read(der::context0, skip)) {
                    return unexpected<error>(Rsa::der_error(errc::malformed, element, "DER: a PKCS#8 key's attributes cannot be read"));
                }
            }
            if (seq.peek(der::implicit1)) {
                size_t element = seq.offset();
                if (!version2) {
                    return unexpected<error>(Rsa::der_error(errc::malformed, element, "DER: a PKCS#8 key of version 0 has no publicKey"));
                }
                if (!seq.read(der::implicit1, skip)) {
                    return unexpected<error>(Rsa::der_error(errc::malformed, element, "DER: a PKCS#8 key's publicKey cannot be read"));
                }
            }
            if (!seq.empty()) {
                return unexpected<error>(Rsa::der_error(errc::malformed, seq.offset(), "DER: data after a PKCS#8 key's fields"));
            }
            return k;
        }

        RsaPrivateKey(RsaPrivateKey&&) noexcept = default;
        RsaPrivateKey& operator=(RsaPrivateKey&&) noexcept = default;
        RsaPrivateKey(const RsaPrivateKey&) = delete;
        RsaPrivateKey& operator=(const RsaPrivateKey&) = delete;
        ~RsaPrivateKey() = default;

        SGCL_INLINE_HOT RsaPrivateKey clone() const {
            _check();
            Words s(_s.size());
            bn::copy(s.data(), _s.data(), _s.size());
            return RsaPrivateKey(RsaPublicKey(_pub), std::move(s), _k);
        }

        SGCL_INLINE_HOT RsaPublicKey public_key() const {
            _check();
            return _pub;
        }

        SGCL_INLINE_HOT size_t bits() const {
            _check();
            return _pub._bits;
        }

        SGCL_INLINE_HOT size_t size() const {
            _check();
            return _pub._size();
        }

        // The PKCS #1 v1.5 signature (RFC 8017 §8.2.1) of a digest the
        // program made by the hash id names (sha256::of(message) with
        // hash_id::sha256: RS256), size() bytes; deterministic, as the
        // scheme is. A digest of another length than id's is
        // std::invalid_argument, and so is a key too small for the hash's
        // encoding (never at 1024 bits and more)
        vector<byte> sign_digest(hash_id id, span<const byte> digest) const {
            _check();
            _pub._check_digest(id, digest);
            size_t k = _pub._size();
            std::vector<unsigned char> em(k);
            if (!rsa_pad::pkcs1_encode(id, detail::bytes(digest.data()), digest.size(), em.data(), k)) {
                throw invalid_argument("sgcl::crypto::rsa: the key is too small for the hash");
            }
            return _sign(em.data(), k);
        }

        // The PSS signature (RFC 8017 §8.1.1) of the digest: MGF1 over the
        // same hash, a random salt as long as the digest (Go's
        // PSSSaltLengthEqualsHash; FIPS 186-5 asks for no more), so a
        // new signature every time. A digest of another length than id's
        // is std::invalid_argument, and so is a key too small for the
        // hash and the salt (a 1024-bit key with SHA-512)
        vector<byte> sign_digest_pss(hash_id id, span<const byte> digest) const {
            _check();
            _pub._check_digest(id, digest);
            size_t h = digest.size();
            unsigned char salt[64];
            random::fill(span<byte>(reinterpret_cast<byte*>(salt), h));
            vector<byte> sig = _sign_pss(id, digest, salt, h);
            return sig;
        }

        // The two of a message, hashed here by id: sign_digest and
        // sign_digest_pss of its digest (the digest on the stack), what
        // Go's SignPKCS1v15 and SignPSS take hashed. sign(hash_id::sha256,
        // m) is JWT's RS256, sign_pss(hash_id::sha256, m) its PS256. An id
        // that is none of hash_id's is std::invalid_argument, and so is a
        // key too small for the hash, as for the digest's forms
        SGCL_INLINE_HOT vector<byte> sign(hash_id id, span<const byte> message) const {
            return visit_hash(id, [&](auto t) {
                auto d = decltype(t)::type::of(message);
                return sign_digest(id, span<const byte>(d.data(), d.size()));
            });
        }

        SGCL_INLINE_HOT vector<byte> sign_pss(hash_id id, span<const byte> message) const {
            return visit_hash(id, [&](auto t) {
                auto d = decltype(t)::type::of(message);
                return sign_digest_pss(id, span<const byte>(d.data(), d.size()));
            });
        }

        // The form of family::signer: sign(hash_id::sha256, message), PKCS #1
        // v1.5 with SHA-256 (RS256), what public_key().verify(message,
        // signature) checks. The one-argument form is the two-argument one
        // with its default: deterministic as Ed25519's, the scheme of
        // X.509's sha256WithRSAEncryption, JWT's RS256, DKIM's rsa-sha256 and
        // ACME's RS256; PSS (sign_pss) is the form for
        // TLS 1.3 and a new protocol that asks for it
        SGCL_INLINE_HOT vector<byte> sign(span<const byte> message) const {
            const auto d = sha256::of(message);
            return sign_digest(hash_id::sha256, span<const byte>(d.data(), d.size()));
        }

        // The message of an OAEP ciphertext (RFC 8017 §7.1.2), the label's
        // hash and MGF1 both by id, an empty label. Every failure — a
        // ciphertext of another length than size() or not below n, an
        // encoding that is not one, another label — is the one
        // errc::authentication "decryption error", in the same time: which
        // check failed is what an attacker who can ask for decryptions
        // needs (Manger, CRYPTO 2001). The message is the user's data, a
        // vector<byte> (decrypt_oaep_to, into the caller's buffer, for a key
        // unwrapped)
        [[nodiscard]] SGCL_INLINE_HOT expected<vector<byte>, error> decrypt_oaep(hash_id id, span<const byte> ciphertext) const {
            return _decrypt(id, id, ciphertext, span<const byte>());
        }

        // The same with the label (bytes or text) the encryption was given
        [[nodiscard]] SGCL_INLINE_HOT expected<vector<byte>, error> decrypt_oaep(hash_id id, span<const byte> ciphertext, span<const byte> label) const {
            return _decrypt(id, id, ciphertext, label);
        }

        // The same with MGF1 over another hash than the label's
        [[nodiscard]] SGCL_INLINE_HOT expected<vector<byte>, error> decrypt_oaep(hash_id id, hash_id mgf1, span<const byte> ciphertext, span<const byte> label) const {
            return _decrypt(id, mgf1, ciphertext, label);
        }

        // The message into out, the program's own buffer, which it clears
        // with secure_zero when done (a key unwrapped, a password: data
        // that must not stay in managed memory, as an AEAD's open_to):
        // the number of bytes written, or the one errc::authentication, in
        // which case out is not touched. out holds at least
        // max_oaep_message_size(id) bytes, else std::length_error, decided
        // before the decryption from the key and the hash alone
        [[nodiscard]] SGCL_INLINE_HOT expected<size_t, error> decrypt_oaep_to(span<byte> out, hash_id id, span<const byte> ciphertext) const {
            return _decrypt_to(out, id, id, ciphertext, span<const byte>());
        }

        [[nodiscard]] SGCL_INLINE_HOT expected<size_t, error> decrypt_oaep_to(span<byte> out, hash_id id, span<const byte> ciphertext, span<const byte> label) const {
            return _decrypt_to(out, id, id, ciphertext, label);
        }

        [[nodiscard]] SGCL_INLINE_HOT expected<size_t, error> decrypt_oaep_to(span<byte> out, hash_id id, hash_id mgf1, span<const byte> ciphertext, span<const byte> label) const {
            return _decrypt_to(out, id, mgf1, ciphertext, label);
        }

        // The RSAPrivateKey of PKCS #1, as Go's x509.MarshalPKCS1PrivateKey
        // and OpenSSL write it; the bytes hold the secret: a secret_bytes,
        // never managed memory
        SGCL_INLINE_HOT secret_bytes to_pkcs1_der() const {
            _check();
            auto w = std::make_unique<DerWriter<Rsa::der_capacity>>();
            _write_pkcs1(*w);
            return detail::take_secret(*w);
        }

        // PKCS #8 PrivateKeyInfo, as Go's x509.MarshalPKCS8PrivateKey and
        // OpenSSL write it; the bytes hold the secret: a secret_bytes
        secret_bytes to_pkcs8_der() const {
            _check();
            auto w = std::make_unique<DerWriter<Rsa::der_capacity>>();
            _write_pkcs1(*w);
            w->wrap(der::octet_string, 0);
            Rsa::put_algorithm(*w);
            static constexpr unsigned char version[] = {der::integer, 0x01, 0x00};
            w->put(version, sizeof version);
            w->wrap(der::sequence, 0);
            return detail::take_secret(*w);
        }


    private:
        friend struct RsaAccess;

        RsaPublicKey _pub;
        Words _s;        // d (kn), p, q, dP, dQ, qInv, p's R^2, R^3, q's R^2, R^3 (k each), p's and q's m0inv
        size_t _k = 0;   // words of p and of q: the larger's

        // What mixin::private_key's bodies (KeyPemForms) ask: the prefix of
        // the messages, the second PEM label and its reader
        static constexpr std::string_view _legacy_pem_label = "RSA PRIVATE KEY";

        SGCL_INLINE_HOT static std::string_view _key_prefix() noexcept {
            return "sgcl::crypto::rsa: ";
        }

        SGCL_INLINE_HOT static expected<RsaPrivateKey, error> _from_legacy_der(span<const byte> der) noexcept {
            return from_pkcs1_der(der);
        }

        SGCL_INLINE_HOT RsaPrivateKey(RsaPublicKey&& pub, Words&& s, size_t k) noexcept
        : _pub(std::move(pub)), _s(std::move(s)), _k(k) {
        }

        SGCL_INLINE_HOT static size_t _layout(size_t kn, size_t k) noexcept {
            return kn + 9 * k + 2;
        }

        // the parts of the block
        SGCL_INLINE_HOT Word* _d() const noexcept { return const_cast<Word*>(_s.data()); }
        SGCL_INLINE_HOT Word* _p() const noexcept { return _d() + _pub._n.size(); }
        SGCL_INLINE_HOT Word* _q() const noexcept { return _p() + _k; }
        SGCL_INLINE_HOT Word* _dp() const noexcept { return _p() + 2 * _k; }
        SGCL_INLINE_HOT Word* _dq() const noexcept { return _p() + 3 * _k; }
        SGCL_INLINE_HOT Word* _qinv() const noexcept { return _p() + 4 * _k; }
        SGCL_INLINE_HOT Word* _p_rr() const noexcept { return _p() + 5 * _k; }
        SGCL_INLINE_HOT Word* _p_rrr() const noexcept { return _p() + 6 * _k; }
        SGCL_INLINE_HOT Word* _q_rr() const noexcept { return _p() + 7 * _k; }
        SGCL_INLINE_HOT Word* _q_rrr() const noexcept { return _p() + 8 * _k; }
        SGCL_INLINE_HOT Word* _m0() const noexcept { return _p() + 9 * _k; }

        SGCL_INLINE_HOT bn::Modulus _pmod() const noexcept {
            return bn::Modulus{_p(), _p_rr(), _p_rrr(), _m0()[0], _k};
        }

        SGCL_INLINE_HOT bn::Modulus _qmod() const noexcept {
            return bn::Modulus{_q(), _q_rr(), _q_rrr(), _m0()[1], _k};
        }

        SGCL_INLINE_HOT void _check() const {
            if (!_s) {
                moved_from("sgcl::crypto::rsa::private_key");
            }
        }

        // The Montgomery constants of p and q (both odd, above 1)
        void _constants() noexcept {
            size_t k = _k;
            Words scratch(bn::mul_scratch(k) + k);
            _m0()[0] = bn::mont_m0inv(_p()[0]);
            _m0()[1] = bn::mont_m0inv(_q()[0]);
            bn::mont_constants(_p_rr(), _p_rrr(), _p(), k, _m0()[0], scratch.data());
            bn::mont_constants(_q_rr(), _q_rrr(), _q(), k, _m0()[1], scratch.data());
        }

        // Whether the key's parts agree (see from_pkcs1_der), every check
        // folded into one mask before the answer, which is public. p and q
        // are odd and above 1 already
        bool _consistent() const noexcept {
            size_t k = _k;
            size_t kn = _pub._n.size();
            Words s(8 * k + 2 + kn + bn::reduce_scratch(k));
            Word* pq = s.data();         // 2k
            Word* r = pq + 2 * k;        // k
            Word* m = r + k;             // k
            Word* t = m + k;             // k + 1
            Word* u = t + k + 1;         // k + 1
            Word* extra = u + k + 1;     // kn + reduce_scratch
            uint64_t ok = ~uint64_t(0);
            // n = p q
            bn::mul(pq, _p(), k, _q(), k);
            ok &= bn::equal_mask(pq, _pub._n.data(), kn);
            if (2 * k > kn) {
                ok &= bn::zero_mask(pq + kn, 2 * k - kn);
            }
            // qInv < p, qInv q = 1 mod p
            ok &= bn::less_mask(_qinv(), _p(), k);
            bn::Modulus pm = _pmod();
            bn::reduce_to_mont(r, _q(), k, pm, extra);
            bn::mont_mul(r, r, _qinv(), pm, extra);
            ok &= bn::one_mask(r, k);
            // dP = d mod (p - 1), e dP = 1 mod (p - 1); the same for q
            for (int i = 0; i < 2; ++i) {
                const Word* prime = i == 0 ? _p() : _q();
                const Word* dx = i == 0 ? _dp() : _dq();
                bn::copy(m, prime, k);
                m[0] ^= 1;
                bn::reduce(r, _d(), kn, m, k, u);
                ok &= bn::equal_mask(r, dx, k);
                bn::mul_word(t, dx, k, _pub._e);
                bn::reduce(r, t, k + 1, m, k, u);
                ok &= bn::one_mask(r, k);
            }
            return ct_barrier(ok) != 0;
        }

        // A key from the parts' big-endian bytes, checked whole
        struct Parts {
            const unsigned char* p[8];   // n, e, d, p, q, dP, dQ, qInv
            size_t n[8];
            size_t at[8];
        };

        static expected<RsaPrivateKey, error> _from_parts(const Parts& parts) noexcept {
            uint64_t ev = 0;
            if (parts.n[1] > 8) {
                return unexpected<error>(Rsa::der_error(errc::unsupported, parts.at[1], "a public exponent above 2^31 - 1"));
            }
            for (size_t i = 0; i < parts.n[1]; ++i) {
                ev = ev << 8 | parts.p[1][i];
            }
            auto pub = RsaPublicKey::_make(parts.p[0], parts.n[0], ev, parts.at[0]);
            if (!pub) {
                return unexpected<error>(pub.error());
            }
            size_t kn = pub->_n.size();
            size_t k = bn::words_for_bytes(parts.n[3] > parts.n[4] ? parts.n[3] : parts.n[4]);
            // the lengths are public (the encoding shows them)
            auto too_long = [&](int i, size_t words) {
                return parts.n[i] > 8 * words;
            };
            if (k == 0 || k > kn || 2 * k < kn || too_long(2, kn) || too_long(5, k) || too_long(6, k) || too_long(7, k)) {
                return unexpected<error>(Rsa::der_error(errc::invalid_key, parts.at[0], "the key's numbers do not fit together"));
            }
            Words s(_layout(kn, k));
            RsaPrivateKey key(std::move(*pub), std::move(s), k);
            bn::from_be(key._d(), kn, parts.p[2], parts.n[2]);
            bn::from_be(key._p(), k, parts.p[3], parts.n[3]);
            bn::from_be(key._q(), k, parts.p[4], parts.n[4]);
            bn::from_be(key._dp(), k, parts.p[5], parts.n[5]);
            bn::from_be(key._dq(), k, parts.p[6], parts.n[6]);
            bn::from_be(key._qinv(), k, parts.p[7], parts.n[7]);
            // p and q odd and above 1 before any Montgomery constant; the
            // answer is public
            auto odd_above_one = [&](const Word* x) {
                Word high = x[0] >> 1;
                for (size_t i = 1; i < k; ++i) {
                    high |= x[i];
                }
                return (x[0] & 1) != 0 && high != 0;
            };
            if (!odd_above_one(key._p()) || !odd_above_one(key._q())) {
                return unexpected<error>(Rsa::der_error(errc::invalid_key, parts.at[3], "a prime is even or 1"));
            }
            key._constants();
            if (!key._consistent()) {
                return unexpected<error>(Rsa::der_error(errc::invalid_key, parts.at[0], "the key's numbers do not agree (n = p q, d, dP, dQ, qInv)"));
            }
            return key;
        }

        static expected<RsaPrivateKey, error> _read_pkcs1(DerReader& in) noexcept {
            DerReader seq;
            size_t at = in.offset();
            if (!in.read(der::sequence, seq)) {
                return unexpected<error>(Rsa::der_error(errc::malformed, at, "DER: an RSAPrivateKey is a SEQUENCE"));
            }
            static constexpr unsigned char v0[] = {0x00};
            static constexpr unsigned char v1[] = {0x01};
            size_t vat = seq.offset();
            if (!seq.read_exact(der::integer, v0, 1)) {
                if (seq.read_exact(der::integer, v1, 1)) {
                    return unexpected<error>(Rsa::der_error(errc::unsupported, vat, "a multi-prime key"));
                }
                return unexpected<error>(Rsa::der_error(errc::malformed, vat, "DER: an RSAPrivateKey's version is 0"));
            }
            static constexpr const char* names[8] = {
                "DER: the modulus is a non-negative INTEGER",
                "DER: the public exponent is a non-negative INTEGER",
                "DER: the private exponent is a non-negative INTEGER",
                "DER: prime1 is a non-negative INTEGER",
                "DER: prime2 is a non-negative INTEGER",
                "DER: exponent1 is a non-negative INTEGER",
                "DER: exponent2 is a non-negative INTEGER",
                "DER: coefficient is a non-negative INTEGER"};
            Parts parts{};
            for (int i = 0; i < 8; ++i) {
                parts.at[i] = seq.offset();
                if (!seq.read_unsigned_bytes(parts.p[i], parts.n[i])) {
                    return unexpected<error>(Rsa::der_error(errc::malformed, parts.at[i], names[i]));
                }
            }
            if (!seq.empty()) {
                return unexpected<error>(Rsa::der_error(errc::malformed, seq.offset(), "DER: data after an RSAPrivateKey's fields"));
            }
            return _from_parts(parts);
        }

        template<class W>
        void _write_pkcs1(W& w) const noexcept {
            size_t k = _k;
            size_t kn = _pub._n.size();
            Words tmp(kn > k ? kn : k);
            unsigned char* b = reinterpret_cast<unsigned char*>(tmp.data());
            size_t mark = w.size();
            Rsa::put_words(w, _qinv(), k, b);
            Rsa::put_words(w, _dq(), k, b);
            Rsa::put_words(w, _dp(), k, b);
            Rsa::put_words(w, _q(), k, b);
            Rsa::put_words(w, _p(), k, b);
            Rsa::put_words(w, _d(), kn, b);
            _pub._write_numbers(w);
            static constexpr unsigned char version[] = {der::integer, 0x01, 0x00};
            w.put(version, sizeof version);
            w.wrap(der::sequence, mark);
        }

        // --- the private operation ------------------------------------------

        // out = c^d mod n for c below n (kn words each): blinded, CRT,
        // checked with e. False when the check fails (a fault)
        bool _private(Word* out, const Word* c) const noexcept {
            const size_t k = _k;
            const size_t kn = _pub._n.size();
            const Word* n = _pub._n.data();
            bn::Modulus nm = _pub._mod();
            bn::Modulus pm = _pmod();
            bn::Modulus qm = _qmod();
            // kn <= 2k: n = p q
            size_t scratch = std::max({bn::pow_scratch(k), bn::reduce_scratch(k), bn::inverse_scratch(kn), bn::mul_scratch(kn) + kn});
            Words s(10 * kn + 6 * k + scratch);
            Word* r = s.data();
            Word* b = r + kn;
            Word* a = b + kn;
            Word* ainv = a + kn;
            Word* rinv = ainv + kn;       // r^-1 R mod n
            Word* re = rinv + kn;         // r^e R mod n
            Word* cb = re + kn;           // c r^e mod n
            Word* mb = cb + kn;           // (c r^e)^d = m r mod n
            Word* v = mb + kn;
            Word* bm = v + kn;
            Word* cp = bm + kn;           // k: c mod p, then m1
            Word* cq = cp + k;            // k: c mod q, then m2
            Word* m2 = cq + k;            // k
            Word* h = m2 + k;             // k
            Word* hq = h + k;             // 2k
            Word* t = hq + 2 * k;
            // the blinding factor r and its inverse, through the product
            // with a second random b: only r b is inverted in variable time
            for (;;) {
                _random_below_n(r);
                _random_below_n(b);
                bn::to_mont(bm, b, nm, t);
                bn::mont_mul(a, r, bm, nm, t);          // r b
                if (bn::zero_mask(a, kn) != 0) {
                    continue;
                }
                if (bn::inverse_vartime(ainv, a, n, kn, t)) {
                    break;
                }
            }
            bn::mont_mul(v, bm, nm.rr, nm, t);          // b R^2
            bn::mont_mul(rinv, ainv, v, nm, t);        // (r b)^-1 b R = r^-1 R
            bn::to_mont(re, r, nm, t);
            bn::mont_pow_public(re, re, _pub._e, nm, t);   // r^e R
            bn::mont_mul(cb, c, re, nm, t);            // c r^e
            // CRT: m1 = cb^dP mod p, m2 = cb^dQ mod q
            bn::reduce_to_mont(cp, cb, kn, pm, t);
            bn::mont_pow(cp, cp, _dp(), 64 * k, pm, t);
            bn::reduce_to_mont(cq, cb, kn, qm, t);
            bn::mont_pow(cq, cq, _dq(), 64 * k, qm, t);
            bn::from_mont(m2, cq, qm, t);
            // h = qInv (m1 - m2) mod p, in p's form: m2 reduced mod p
            bn::reduce_to_mont(h, m2, k, pm, t);
            bn::mod_sub(h, cp, h, _p(), k);
            bn::mont_mul(h, h, _qinv(), pm, t);         // plain
            // mb = m2 + h q
            bn::mul(hq, h, k, _q(), k);
            Word carry = bn::add(hq, hq, m2, k);
            for (size_t i = k; i < 2 * k; ++i) {
                bn::WideWord x = bn::WideWord(hq[i]) + carry;
                hq[i] = Word(x);
                carry = Word(x >> 64);
            }
            bn::copy(mb, hq, kn);
            // unblind: m = mb r^-1
            bn::mont_mul(out, mb, rinv, nm, t);
            // the check: out^e = c
            bn::to_mont(v, out, nm, t);
            bn::mont_pow_public(v, v, _pub._e, nm, t);
            bn::from_mont(v, v, nm, t);
            return ct_barrier(bn::equal_mask(v, c, kn)) != 0;
        }

        // A random number in [0, n) into r (kn words); 0 is refused by the
        // caller through the product
        void _random_below_n(Word* r) const noexcept {
            size_t kn = _pub._n.size();
            size_t bits = _pub._bits;
            for (;;) {
                random::fill(span<byte>(reinterpret_cast<byte*>(r), kn * sizeof(Word)));
                if (bits % 64 != 0) {
                    r[kn - 1] &= (Word(1) << (bits % 64)) - 1;
                }
                if (bn::less_mask(r, _pub._n.data(), kn) != 0) {
                    return;
                }
            }
        }

        // The signature of the encoded message em (k bytes, below n)
        vector<byte> _sign(const unsigned char* em, size_t len) const {
            size_t kn = _pub._n.size();
            size_t k = _pub._size();
            Words w(2 * kn);
            bn::from_be(w.data(), kn, em, len);
            if (!_private(w.data() + kn, w.data())) {
                throw runtime_error("sgcl::crypto::rsa: the signature did not verify with the public key (a fault in the computation)");
            }
            vector<byte> out(k);
            bn::to_be(detail::bytes(out.data()), k, w.data() + kn, kn);
            return out;
        }

        SGCL_INLINE_HOT vector<byte> _sign_pss(hash_id id, span<const byte> digest, const unsigned char* salt, size_t slen) const {
            size_t em_bits = _pub._bits - 1;
            size_t em_len = (em_bits + 7) / 8;
            std::vector<unsigned char> em(em_len);
            if (!rsa_pad::pss_encode(id, detail::bytes(digest.data()), digest.size(), salt, slen, em.data(), em_bits)) {
                throw invalid_argument("sgcl::crypto::rsa: the key is too small for the hash and its salt");
            }
            return _sign(em.data(), em_len);
        }

        expected<vector<byte>, error> _decrypt(hash_id id, hash_id mgf, span<const byte> ciphertext, span<const byte> label) const {
            Words w;
            auto offset = _decode(w, id, mgf, ciphertext, label);
            if (!offset) {
                return unexpected<error>(offset.error());
            }
            const byte* p = reinterpret_cast<const byte*>(w.data() + 2 * _pub._n.size());
            vector<byte> out(_pub._size() - *offset);
            sgcl::detail::copy_bytes(out.data(), p + *offset, out.size());
            return out;
        }

        expected<size_t, error> _decrypt_to(span<byte> out, hash_id id, hash_id mgf, span<const byte> ciphertext, span<const byte> label) const {
            _check();
            if (out.size() < _pub._max_oaep(id)) {
                throw length_error("sgcl::crypto::rsa::decrypt_oaep_to: the output holds fewer bytes than max_oaep_message_size");
            }
            Words w;
            auto offset = _decode(w, id, mgf, ciphertext, label);
            if (!offset) {
                return unexpected<error>(offset.error());
            }
            const unsigned char* em = reinterpret_cast<const unsigned char*>(w.data() + 2 * _pub._n.size());
            size_t n = _pub._size() - *offset;
            sgcl::detail::copy_bytes(out.data(), em + *offset, n);
            return n;
        }

        // The decryption and the OAEP decoding into w (c, m, then the
        // encoded message): the offset of the message in the encoded
        // message, or the one decryption error
        expected<size_t, error> _decode(Words& w, hash_id id, hash_id mgf, span<const byte> ciphertext, span<const byte> label) const {
            _check();
            size_t k = _pub._size();
            size_t h = digest_size(id);
            (void)digest_size(mgf);
            size_t kn = _pub._n.size();
            if (ciphertext.size() != k || k < 2 * h + 2) {
                return unexpected<error>(Rsa::decryption_error());
            }
            w = Words(2 * kn + bn::words_for_bytes(k));
            Word* c = w.data();
            Word* m = c + kn;
            unsigned char* em = reinterpret_cast<unsigned char*>(m + kn);
            bn::from_be(c, kn, detail::bytes(ciphertext.data()), k);
            if (bn::less_mask(c, _pub._n.data(), kn) == 0) {
                return unexpected<error>(Rsa::decryption_error());
            }
            bool ok = _private(m, c);
            bn::to_be(em, k, m, kn);
            size_t offset = 0;
            uint64_t good = rsa_pad::oaep_decode(id, mgf, em, k, detail::bytes(label.data()), label.size(), &offset);
            if (!ok || good == 0) {
                return unexpected<error>(Rsa::decryption_error());
            }
            return offset;
        }

        // --- generation ------------------------------------------------------

        static optional<RsaPrivateKey> _generate(size_t bits) noexcept {
            using namespace bn;
            const uint64_t e = 65537;
            size_t pbits = (bits + 1) / 2;
            size_t qbits = bits / 2;
            size_t k = (pbits + 63) / 64;
            size_t kn = (bits + 63) / 64;
            rsa_keygen::Sieve sieve(k, e);
            Words s(6 * k + 2);
            Word* p = s.data();
            Word* q = p + k;
            Word* scratch = q + k;
            uint64_t pe = 0, qe = 0;
            rsa_keygen::random_prime<Release>(p, pbits, sieve, &pe);
            rsa_keygen::random_prime<Release>(q, qbits, sieve, &qe);
            // |p - q| above 2^(bits/2 - 100), as FIPS 186-5 asks; an
            // answer that is public: a new pair
            {
                Words d(2 * k);
                Word borrow = sub(d.data(), p, q, k);
                sub(d.data() + k, q, p, k);
                select(d.data(), ct_bit_mask(borrow), d.data() + k, d.data(), k);
                size_t floor_bit = qbits - 100;
                Word high = 0;
                for (size_t i = 0; i < k; ++i) {
                    Word mask = 64 * i >= floor_bit ? ~Word(0) : 64 * (i + 1) <= floor_bit ? 0 : ~Word(0) << (floor_bit - 64 * i);
                    high |= d.data()[i] & mask;
                }
                if (ct_zero_mask(high) != 0) {
                    return nullopt;
                }
            }
            // n = p q, of exactly bits bits (the top two bits of each)
            std::vector<Word> n(2 * k);
            mul(n.data(), p, k, q, k);
            RsaPublicKey pub;
            {
                std::vector<unsigned char> nb(8 * kn);
                to_be(nb.data(), nb.size(), n.data(), kn);
                auto made = RsaPublicKey::_make(nb.data(), nb.size(), e, 0);
                if (!made || made->_bits != bits) {
                    return nullopt;
                }
                pub = std::move(*made);
            }
            Words ks(_layout(kn, k));
            RsaPrivateKey key(std::move(pub), std::move(ks), k);
            copy(key._p(), p, k);
            copy(key._q(), q, k);
            key._constants();
            const rsa_keygen::SmallModulus& em = sieve.e();
            uint64_t rp = pe - 1;   // (p - 1) mod e, not 0
            uint64_t rq = qe - 1;
            // dP, dQ
            Word* m = scratch;          // 2k: p - 1, q - 1, then (p - 1)(q - 1)
            Word* m2 = m + k;
            Word* t = m2 + k;           // 2k + 2
            copy(m, p, k);
            m[0] ^= 1;
            rsa_keygen::inverse_of_e(key._dp(), m, k, rp, em, t);
            copy(m2, q, k);
            m2[0] ^= 1;
            rsa_keygen::inverse_of_e(key._dq(), m2, k, rq, em, t);
            // d = e^-1 mod λ(n) = lcm(p - 1, q - 1), the smallest d, as
            // FIPS 186-5 (B.3.1) and SP 800-56B ask: (p - 1)(q - 1) over
            // gcd(p - 1, q - 1), both in constant time (the gcd and the
            // quotient are of secrets); e divides neither p - 1 nor q - 1,
            // so it does not divide λ either
            {
                Words phi(2 * k), g(k), lambda(2 * k), tt(2 * k + 2), d(2 * k);
                mul(phi.data(), m, k, m2, k);
                rsa_keygen::gcd_consttime(g.data(), m, m2, k, tt.data());
                rsa_keygen::div_consttime(lambda.data(), phi.data(), 2 * k, g.data(), k, tt.data());
                uint64_t rl = rsa_keygen::mod_small(lambda.data(), 2 * k, em);
                rsa_keygen::inverse_of_e(d.data(), lambda.data(), 2 * k, rl, em, tt.data());
                // FIPS 186-5 A.1.1: 2^(bits/2) < d, or new primes
                if (!Rsa::d_above_half(d.data(), 2 * k, bits)) {
                    return nullopt;
                }
                copy(key._d(), d.data(), kn);
            }
            // qInv = q^(p - 2) mod p
            {
                bn::Modulus pm = key._pmod();
                Words x(k), ex(k), sc(bn::pow_scratch(k) + bn::reduce_scratch(k));
                reduce_to_mont(x.data(), q, k, pm, sc.data());
                copy(ex.data(), p, k);
                Words two(k);
                two.data()[0] = 2;
                sub(ex.data(), ex.data(), two.data(), k);   // p - 2
                mont_pow(x.data(), x.data(), ex.data(), 64 * k, pm, sc.data());
                from_mont(key._qinv(), x.data(), pm, sc.data());
            }
            if (!key._consistent()) {
                return nullopt;   // never, but a key is never given out unchecked
            }
            return optional<RsaPrivateKey>(std::move(key));
        }
    };

    // The tests' way in: the known answers of PSS and OAEP (a salt and a
    // seed given, not drawn), the private operation alone, and a key's
    // words changed after its checks (a fault); and OpenPGP's (a key from
    // its numbers, the private operation of a PKESK)
    struct RsaAccess {
        template<class R>
        SGCL_INLINE_HOT static vector<byte> sign_pss(const RsaPrivateKey<R>& key, hash_id id, span<const byte> digest, span<const byte> salt) {
            key._check();
            return key._sign_pss(id, digest, detail::bytes(salt.data()), salt.size());
        }

        SGCL_INLINE_HOT static vector<byte> encrypt_oaep(const RsaPublicKey& key, hash_id id, hash_id mgf, span<const byte> message, span<const byte> label, span<const byte> seed) {
            return key._encrypt(id, mgf, message, label, detail::bytes(seed.data()));
        }

        // out = c^d mod n, both size() bytes big-endian, c below n; false
        // on a fault. The words zeroed when they go (out is the caller's)
        template<class R>
        static bool private_op(const RsaPrivateKey<R>& key, unsigned char* out, const unsigned char* c) noexcept {
            size_t kn = key._pub._n.size();
            size_t k = key._pub._size();
            bn::SecretWords<R> w(2 * kn);
            bn::from_be(w.data(), kn, c, k);
            bool ok = key._private(w.data() + kn, w.data());
            bn::to_be(out, k, w.data() + kn, kn);
            return ok;
        }

        // A key from its numbers' big-endian bytes in PKCS #1's order (n,
        // e, d, p, q, dP, dQ, qInv), checked whole as from_pkcs1_der checks
        // one: OpenPGP's secret keys (src/crypto/openpgp/pgp_rsa.cpp)
        template<class R>
        static expected<RsaPrivateKey<R>, error> from_parts(const unsigned char* const (&p)[8], const size_t (&n)[8]) noexcept {
            typename RsaPrivateKey<R>::Parts parts{};
            for (int i = 0; i < 8; ++i) {
                parts.p[i] = p[i];
                parts.n[i] = n[i];
            }
            return RsaPrivateKey<R>::_from_parts(parts);
        }

        // The bit of dP flipped
        template<class R>
        SGCL_INLINE_HOT static void break_dp(RsaPrivateKey<R>& key, unsigned bit) noexcept {
            key._dp()[bit / 64] ^= uint64_t(1) << (bit % 64);
        }
    };
}

namespace sgcl::inline v1::crypto::rsa {
    using public_key = detail::RsaPublicKey;
    using private_key = detail::RsaPrivateKey<detail::bn::OperatorDelete>;
}
