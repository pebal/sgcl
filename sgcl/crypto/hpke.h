//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/crypto/chacha20_poly1305.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/gcm.h>
#include <sgcl/crypto/hkdf.h>
#include <sgcl/crypto/hmac.h>
#include <sgcl/crypto/family.h>
#include <sgcl/crypto/mixin/private_key.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/p384.h>
#include <sgcl/crypto/p521.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/crypto/sha512.h>
#include <sgcl/crypto/x25519.h>
#include <sgcl/crypto/x448.h>
#include <sgcl/core/vector.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <variant>

// HPKE, Hybrid Public Key Encryption (RFC 9180): a message, or a stream of
// them, sealed to a recipient's public key — a KEM gives the two sides a
// shared secret, a key schedule turns it into an AEAD's key and nonces and
// a secret to export from. What TLS's Encrypted Client Hello (net::tls), MLS,
// Oblivious HTTP and DNS seal with; Go's crypto/hpke. The KEMs are
// DHKEM(X25519), DHKEM(X448), DHKEM(P-256), DHKEM(P-384) and DHKEM(P-521)
// over the module's curves; the
// KDFs HKDF-SHA256/384/512; the AEADs AES-128-GCM, AES-256-GCM,
// ChaCha20-Poly1305 and export-only; the four modes, base, PSK, auth and
// auth-PSK. A context's key, nonce and exporter secret lie in the object,
// zeroed when it goes, never in managed memory. README: docs/sgcl/crypto/hpke.md
namespace sgcl::inline v1::crypto::hpke {
    // The KEM of a suite (RFC 9180 §7.1), by its id
    enum class kem : uint16_t {
        dhkem_p256 = 0x0010,      // DHKEM(P-256, HKDF-SHA256)
        dhkem_p384 = 0x0011,      // DHKEM(P-384, HKDF-SHA384)
        dhkem_p521 = 0x0012,      // DHKEM(P-521, HKDF-SHA512)
        dhkem_x25519 = 0x0020,    // DHKEM(X25519, HKDF-SHA256)
        dhkem_x448 = 0x0021       // DHKEM(X448, HKDF-SHA512), appended (c1-g3b)
    };

    // The KDF of a suite (§7.2)
    enum class kdf : uint16_t {
        hkdf_sha256 = 0x0001,
        hkdf_sha384 = 0x0002,
        hkdf_sha512 = 0x0003
    };

    // The AEAD of a suite (§7.3); export_only seals nothing and exports
    enum class aead : uint16_t {
        aes128_gcm = 0x0001,
        aes256_gcm = 0x0002,
        chacha20_poly1305 = 0x0003,
        export_only = 0xffff
    };

    // The KDF and the AEAD of a ciphersuite; the KEM is the key's. The
    // default is ECH's and MLS's: HKDF-SHA256, AES-128-GCM
    struct suite {
        hpke::kdf kdf = hpke::kdf::hkdf_sha256;
        hpke::aead aead = hpke::aead::aes128_gcm;

        friend bool operator==(const suite&, const suite&) noexcept = default;
    };

    class public_key;
    class private_key;
    class sender;
    class recipient;
}

namespace sgcl::inline v1::crypto::detail {
    using HpkeKemId = hpke::kem;
    using HpkeKdfId = hpke::kdf;
    using HpkeAeadId = hpke::aead;

    // The lengths of a KEM (§7.1): the shared secret, the encapsulation
    // (a public key's), the private key; and its KDF
    struct HpkeKemInfo {
        size_t secret;
        size_t enc;
        size_t sk;
        HpkeKdfId kdf;
    };

    // A KEM of no value of its enumeration is a broken contract
    SGCL_API HpkeKemInfo hpke_kem_info(HpkeKemId k);

    SGCL_API size_t hpke_nh(HpkeKdfId k);

    // Nk; 0 for export_only
    SGCL_API size_t hpke_nk(HpkeAeadId a);

    SGCL_INLINE_HOT span<const byte> hpke_bytes(std::string_view s) noexcept {
        return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
    }

    // The suite ids of the labels (§4.1, §5.1): "KEM" || kem, or "HPKE" ||
    // kem || kdf || aead
    struct HpkeSuiteId {
        unsigned char b[10];
        size_t n;

        SGCL_INLINE_HOT span<const byte> bytes() const noexcept {
            return span<const byte>(reinterpret_cast<const byte*>(b), n);
        }

        SGCL_API static HpkeSuiteId of_kem(HpkeKemId k) noexcept;

        SGCL_API static HpkeSuiteId of(HpkeKemId k, const hpke::suite& u) noexcept;
    };

    // LabeledExtract and LabeledExpand (§4) over one KDF: the extract an
    // HMAC keyed by the salt over the labeled input, read in pieces (the
    // input keying material, a secret, is never copied); the expand HKDF's
    // over the labeled info, which is public
    template<class H>
    struct HpkeKdfOf {
        static constexpr size_t nh = H::digest_size;

        static void extract(unsigned char* prk, span<const byte> salt, span<const byte> suite_id, std::string_view label,
                            span<const byte> ikm) noexcept {
            hmac<H> m(salt);
            m.update(hpke_bytes("HPKE-v1"));
            m.update(suite_id);
            m.update(hpke_bytes(label));
            m.update(ikm);
            // a one-shot: the salt is empty or public, so the inner digest
            // the outer block holds gives the PRK; the stack under the
            // compressions is cleared after the tag on the fallback roads
            // (hmac::_clear_stack, DESIGN 588)
            auto v = m.template _value<hmac<H>::_may_clear>();
            sgcl::detail::copy_bytes(prk, v.data(), nh);
            secure_zero(v.data(), v.size());
        }

        static void expand(unsigned char* out, size_t n, const unsigned char* prk, span<const byte> suite_id, std::string_view label,
                           span<const byte> info) {
            std::string full;
            full.reserve(2 + 7 + suite_id.size() + label.size() + info.size());
            full += char(n >> 8);
            full += char(n);
            full += "HPKE-v1";
            full.append(reinterpret_cast<const char*>(suite_id.data()), suite_id.size());
            full += label;
            full.append(reinterpret_cast<const char*>(info.data()), info.size());
            hkdf<H>::expand_to(span<byte>(reinterpret_cast<byte*>(out), n), span<const byte>(reinterpret_cast<const byte*>(prk), nh), hpke_bytes(full));
        }
    };

    // The same by a KDF named at run time
    template<class F>
    decltype(auto) hpke_visit_kdf(HpkeKdfId k, F&& f) {
        switch (k) {
            case HpkeKdfId::hkdf_sha256: return f(HpkeKdfOf<sha256>());
            case HpkeKdfId::hkdf_sha384: return f(HpkeKdfOf<sha384>());
            case HpkeKdfId::hkdf_sha512: return f(HpkeKdfOf<sha512>());
        }
        throw invalid_argument("sgcl::crypto::hpke: a KDF of no value of its enumeration");
    }

    SGCL_API void hpke_extract(HpkeKdfId k, unsigned char* prk, span<const byte> salt, span<const byte> suite_id, std::string_view label,
                             span<const byte> ikm);

    SGCL_API void hpke_expand(HpkeKdfId k, unsigned char* out, size_t n, const unsigned char* prk, span<const byte> suite_id, std::string_view label,
                            span<const byte> info);

    // A buffer of a secret on the stack, zeroed when it goes: a PRK, a key
    template<size_t N>
    struct HpkeSecret {
        unsigned char b[N];

        HpkeSecret() noexcept = default;
        HpkeSecret(const HpkeSecret&) = delete;
        HpkeSecret& operator=(const HpkeSecret&) = delete;

        ~HpkeSecret() {
            secure_zero(b, N);
        }

        SGCL_INLINE_HOT span<const byte> bytes(size_t n) const noexcept {
            return span<const byte>(reinterpret_cast<const byte*>(b), n);
        }
    };

    struct HpkeAccess;
    struct HpkeDerandomized;
}

namespace sgcl::inline v1::crypto::hpke {
    // A KEM public key (§7.1.1): a value, copied and compared freely; the
    // recipient's, or an authenticated sender's. Of family::public_key: its
    // raw form names its KEM (from_bytes(kem, bytes), bytes())
    class public_key {
    public:
        using families = sgcl::families<family::public_key>;

        // DeserializePublicKey: an X25519 key of 32 bytes, X448's of 56, a NIST point
        // uncompressed (65, 97 or 133 bytes), checked on its curve. errc::invalid_key
        // for anything else
        SGCL_API static expected<public_key, error> from_bytes(hpke::kem k, span<const byte> bytes) noexcept;

        hpke::kem kem() const noexcept {
            return _kem;
        }

        // SerializePublicKey: 32 bytes of X25519, 56 of X448, a point uncompressed
        SGCL_API vector<byte> bytes() const;

        friend bool operator==(const public_key& a, const public_key& b) noexcept {
            return a._kem == b._kem && a._key == b._key;
        }

    private:
        friend class private_key;
        friend struct sgcl::crypto::detail::HpkeAccess;
        hpke::kem _kem;
        std::variant<x25519::public_key, p256::public_key, p384::public_key, p521::public_key, x448::public_key> _key;

        template<class K>
        public_key(hpke::kem k, const K& key) noexcept
        : _kem(k), _key(key) {
        }
    };

    // A KEM private key (§7.1): the recipient's, or the sender's of the
    // auth modes. Held in the object itself, move-only, zeroed when it goes,
    // as the module's keys are. Of family::private_key (its line):
    // generate(kem) and public_key() are its own; it derives
    // mixin::private_key and gets none of its PEM forms (RFC 9180 has no
    // PKCS #8)
    class private_key
    : public mixin::private_key<private_key> {
    public:
        using families = sgcl::families<family::private_key>;

        // A new key of the KEM
        SGCL_API static private_key generate(hpke::kem k);

        // DeriveKeyPair (§7.1.3): the key of input keying material of at
        // least Nsk bytes of entropy, the same key every time
        SGCL_API static private_key derive(hpke::kem k, span<const byte> ikm);

        // DeserializePrivateKey: 32 bytes of X25519, 56 of X448 (clamped when used), a
        // scalar of the curve's size in [1, n - 1]; errc::invalid_key else
        SGCL_API static expected<private_key, error> from_bytes(hpke::kem k, span<const byte> bytes) noexcept;

        private_key(private_key&&) noexcept = default;
        private_key& operator=(private_key&&) noexcept = default;
        private_key(const private_key&) = delete;
        private_key& operator=(const private_key&) = delete;

        private_key clone() const {
            return std::visit([&](const auto& s) { return private_key(_kem, s.clone()); }, _key);
        }

        hpke::kem kem() const noexcept {
            return _kem;
        }

        // SerializePrivateKey: the scalar; X25519's and X448's clamped (§7.1.2)
        SGCL_API secret_bytes bytes() const;

        hpke::public_key public_key() const {
            return std::visit([&](const auto& s) { return hpke::public_key(_kem, s.public_key()); }, _key);
        }

    private:
        friend struct sgcl::crypto::detail::HpkeAccess;
        hpke::kem _kem;
        std::variant<x25519::private_key, p256::ecdh_key, p384::ecdh_key, p521::ecdh_key, x448::private_key> _key;

        template<class K>
        private_key(hpke::kem k, K&& key) noexcept
        : _kem(k), _key(std::forward<K>(key)) {
        }
    };

    // The inputs of the modes beyond base (§5.1): a pre-shared key and its
    // id (mode_psk), the sender's private key (mode_auth, the sender's side)
    // or its public key (the recipient's side); a PSK and a sender's key
    // together are mode_auth_psk. The PSK and its id are secrets of the
    // options' own, set by name (.psk = key.clone(), secret_bytes(s) of a
    // secret<N>) and zeroed when the options go; move-only, as the secrets
    // are (DESIGN 838). A PSK is at least 32 bytes: RFC 9180 §5.1.2 asks 32
    // bytes of entropy, and a shorter one could be guessed offline from one
    // sealed message
    struct options {
        secret_bytes psk;                              // empty: no pre-shared key; else at least 32 bytes
        secret_bytes psk_id;                           // its id, given with it
    };
}

namespace sgcl::inline v1::crypto::detail {
    // The keyed AEAD of a context, or none (export_only)
    using HpkeAead = std::variant<std::monostate, aes_gcm, chacha20_poly1305>;

    // What the key schedule gives a context (§5.1): the AEAD keyed, the base
    // nonce, the exporter secret, the sequence number. The bytes lie in the
    // object and are zeroed when it goes
    struct HpkeContext {
        hpke::kem kem = hpke::kem::dhkem_x25519;
        hpke::suite suite;
        HpkeAead aead;
        unsigned char base_nonce[12] = {};
        unsigned char exporter[64] = {};
        size_t nh = 0;
        uint64_t seq = 0;

        HpkeContext() noexcept = default;
        HpkeContext(const HpkeContext&) = delete;
        HpkeContext& operator=(const HpkeContext&) = delete;

        SGCL_API HpkeContext(HpkeContext&& o) noexcept;

        SGCL_API HpkeContext& operator=(HpkeContext&& o) noexcept;

        SGCL_API ~HpkeContext();

        // base_nonce XOR the sequence number, big-endian in its last bytes
        SGCL_API void nonce(unsigned char* out) const noexcept;

        SGCL_API void _wipe() noexcept;
    };

    // KeySchedule (§5.1): the mode, the KEM's shared secret, the info and
    // the PSK into a context
    SGCL_API HpkeContext hpke_schedule(HpkeKemId k, const hpke::suite& s, uint8_t mode, span<const byte> shared, span<const byte> info,
                                     span<const byte> psk, span<const byte> psk_id);

    struct HpkeAccess {
        // The DH of a private key with a public key of the same KEM, into
        // out (Nsecret bytes... the curve's size); errc::invalid_key for the
        // all-zero output of X25519 (a point of small order)
        SGCL_API static expected<size_t, error> dh(const hpke::private_key& sk, const hpke::public_key& pk, unsigned char* out) noexcept;
    };

    // ExtractAndExpand of the DH KEMs (§4.1): the shared secret of the DH
    // output and the KEM context
    SGCL_API secret_bytes hpke_kem_secret(HpkeKemId k, span<const byte> dh, span<const byte> kem_context);

    // Encap and AuthEncap (§4.1) with an ephemeral key: the shared secret
    // and enc
    SGCL_API expected<pair<secret_bytes, vector<byte>>, error> hpke_encap(const hpke::public_key& to, const hpke::private_key& eph, const hpke::private_key* sender);

    // Decap and AuthDecap
    SGCL_API expected<secret_bytes, error> hpke_decap(span<const byte> enc, const hpke::private_key& key, const hpke::public_key* sender) noexcept;

    // The mode (§5): base 0, psk 1, auth 2, auth_psk 3
    SGCL_INLINE_HOT uint8_t hpke_mode(const hpke::options& o, bool auth) noexcept {
        return uint8_t((o.psk.size() != 0 ? 1 : 0) | (auth ? 2 : 0));
    }

    // Export (§5.3)
    SGCL_API secret_bytes hpke_export(const HpkeContext& c, span<const byte> context, size_t length);
}

namespace sgcl::inline v1::crypto::hpke {
    // A sending context (§5.2): made to a recipient's public key, it gives
    // enc() for the recipient and seals messages in order, each under the
    // next nonce. Move-only; its key, base nonce and exporter secret lie in
    // the object and are zeroed when it goes
    class sender {
    public:
        // SetupBaseS, with options SetupPSKS, with the sender's key
        // SetupAuthS, with both SetupAuthPSKS. errc::invalid_key for a
        // recipient's X25519 key of small order. A sender's key or a PSK
        // that does not fit (another KEM, a psk without its id or the
        // reverse, a psk shorter than 32 bytes, a KDF or an AEAD of no
        // value of its enumeration) is std::invalid_argument
        static expected<sender, error> setup(const public_key& to, const suite& s) {
            return setup(to, s, span<const byte>(), options());
        }

        static expected<sender, error> setup(const public_key& to, const suite& s, span<const byte> info) {
            return setup(to, s, info, options());
        }

        static expected<sender, error> setup(const public_key& to, const suite& s, span<const byte> info, const options& o) {
            return _setup(to, s, info, o, nullptr, private_key::generate(to.kem()));
        }

        static expected<sender, error> setup(const public_key& to, const suite& s, span<const byte> info, const private_key& sender_key) {
            return setup(to, s, info, options(), sender_key);
        }

        SGCL_API static expected<sender, error> setup(const public_key& to, const suite& s, span<const byte> info, const options& o,
                                             const private_key& sender_key);

        sender(sender&&) noexcept = default;
        sender& operator=(sender&&) noexcept = default;
        sender(const sender&) = delete;
        sender& operator=(const sender&) = delete;

        // The encapsulated key: what the recipient's setup takes first. A
        // view of the bytes the context holds, valid while it lives
        span<const byte> enc() const noexcept {
            return span<const byte>(reinterpret_cast<const byte*>(_enc), _enc_size);
        }

        hpke::suite suite() const noexcept {
            return _c.suite;
        }

        // The next message sealed (§5.2): its ciphertext and tag.
        // std::logic_error for an export_only suite and a context moved
        // from; std::length_error past 2^64 - 1 messages
        SGCL_API vector<byte> seal(span<const byte> plaintext);

        SGCL_API vector<byte> seal(span<const byte> plaintext, span<const byte> aad);

        // A secret of length bytes for the context's label (§5.3), in plain
        // memory; std::invalid_argument past 255 Nh bytes
        secret_bytes export_secret(span<const byte> context, size_t length) const {
            return detail::hpke_export(_c, context, length);
        }

    private:
        friend struct detail::HpkeAccess;
        friend struct detail::HpkeDerandomized;
        detail::HpkeContext _c;
        unsigned char _enc[133] = {};   // the longest enc: P-521's
        size_t _enc_size = 0;

        sender() noexcept = default;

        SGCL_API static expected<sender, error> _setup(const public_key& to, const hpke::suite& s, span<const byte> info, const options& o,
                                              const private_key* sender_key, const private_key& eph);
    };

    // The setup with the ephemeral key given (the derandomized encapsulation
    // of RFC 9180's vectors, which give ikmE)


    // A receiving context (§5.2): made of enc and the recipient's private
    // key, it opens the sender's messages in the order they were sealed.
    // Move-only, its secrets in the object, zeroed when it goes
    class recipient {
    public:
        // SetupBaseR, with options SetupPSKR, with the sender's public key
        // SetupAuthR, with both SetupAuthPSKR. errc::invalid_key for an enc
        // that is not a public key of the KEM or gives the zero secret, a
        // sender's key of another KEM; errc::malformed for a PSK without its
        // id or the reverse
        static expected<recipient, error> setup(span<const byte> enc, const private_key& key, const suite& s) noexcept {
            return _setup(enc, key, s, span<const byte>(), options(), nullptr);
        }

        static expected<recipient, error> setup(span<const byte> enc, const private_key& key, const suite& s, span<const byte> info) noexcept {
            return _setup(enc, key, s, info, options(), nullptr);
        }

        SGCL_API static expected<recipient, error> setup(span<const byte> enc, const private_key& key, const suite& s, span<const byte> info,
                                                const options& o) noexcept;

        SGCL_API static expected<recipient, error> setup(span<const byte> enc, const private_key& key, const suite& s, span<const byte> info,
                                                const public_key& sender_public) noexcept;

        SGCL_API static expected<recipient, error> setup(span<const byte> enc, const private_key& key, const suite& s, span<const byte> info,
                                                const options& o, const public_key& sender_public) noexcept;

        recipient(recipient&&) noexcept = default;
        recipient& operator=(recipient&&) noexcept = default;
        recipient(const recipient&) = delete;
        recipient& operator=(const recipient&) = delete;

        hpke::suite suite() const noexcept {
            return _c.suite;
        }

        // The next message opened: errc::authentication when it does not
        // open, and the sequence stays where it was. std::logic_error for an
        // export_only suite and a context moved from
        [[nodiscard]] SGCL_API expected<vector<byte>, error> open(span<const byte> ciphertext);

        [[nodiscard]] SGCL_API expected<vector<byte>, error> open(span<const byte> ciphertext, span<const byte> aad);

        secret_bytes export_secret(span<const byte> context, size_t length) const {
            return detail::hpke_export(_c, context, length);
        }

    private:
        detail::HpkeContext _c;

        recipient() noexcept = default;

        SGCL_API static expected<recipient, error> _setup(span<const byte> enc, const private_key& key, const hpke::suite& s, span<const byte> info,
                                                 const options& o, const public_key* sender_public) noexcept;

        SGCL_API static bool _known(const hpke::suite& s) noexcept;
    };

    // Single-shot (§6.1): one message sealed to the key, enc || ciphertext,
    // as Go's hpke.Seal
    SGCL_API expected<vector<byte>, error> seal(const public_key& to, span<const byte> plaintext, const suite& s = {}, span<const byte> info = {},
                                              span<const byte> aad = {});

    // The message of a single-shot seal
    [[nodiscard]] SGCL_API expected<vector<byte>, error> open(const private_key& key, span<const byte> sealed, const suite& s = {}, span<const byte> info = {},
                                                            span<const byte> aad = {});
}

namespace sgcl::inline v1::crypto::detail {
    // The setup with the ephemeral key given: the derandomized encapsulation
    // of RFC 9180's vectors (which give ikmE), for the tests
    struct HpkeDerandomized {
        SGCL_API static expected<hpke::sender, error> setup(const hpke::public_key& to, const hpke::suite& s, span<const byte> info, const hpke::options& o,
                                                   const hpke::private_key* sender_key, const hpke::private_key& eph);
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::crypto::hpke::suite) == 4);
    static_assert(alignof(sgcl::crypto::hpke::suite) == 2);
#if defined(_LIBCPP_VERSION)   // holds a std type: libc++'s numbers
    static_assert(sizeof(sgcl::crypto::hpke::public_key) == 144);
    static_assert(alignof(sgcl::crypto::hpke::public_key) == 4);
#endif
    static_assert(sizeof(sgcl::crypto::hpke::private_key) == 224);
    static_assert(alignof(sgcl::crypto::hpke::private_key) == 8);
    static_assert(sizeof(sgcl::crypto::hpke::options) == 176);
    static_assert(alignof(sgcl::crypto::hpke::options) == 8);
    static_assert(sizeof(sgcl::crypto::hpke::sender) == SGCL_ABI_LINE(1552, 1424));
    static_assert(alignof(sgcl::crypto::hpke::sender) == 16);
    static_assert(sizeof(sgcl::crypto::hpke::recipient) == SGCL_ABI_LINE(1408, 1280));
    static_assert(alignof(sgcl::crypto::hpke::recipient) == 16);
}
#endif
// ABI layout end
