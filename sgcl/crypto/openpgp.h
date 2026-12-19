//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <sgcl/time/datetime.h>

#include <cstddef>
#include <cstdint>

// OpenPGP in the profile of RFC 9580 (DESIGN 537): what Proton, Sequoia,
// OpenPGP.js 6 and Thunderbird read and write today, nothing older written.
//
// Written: v6 keys (Ed25519 for certifying and signing, an X25519 subkey for
// encryption; Ed448 and X448 on request), v6 salted signatures, messages as
// PKESK v6 and SEIPD v2 (AES-256 in OCB by default, GCM on request; chunks
// of 64 KiB), password messages as SKESK v6 with Argon2, secret keys
// protected by Argon2 and AEAD, ASCII armor without a CRC and the
// cleartext signature framework. Nothing is written compressed.
//
// Read, besides: v4 certificates and secret keys (Ed25519 and EdDSALegacy,
// ECDSA on P-256, P-384 and P-521, RSA of 2048 to 8192 bits to verify;
// RSA, X25519 and ECDH to decrypt), v4 signatures, EAX messages (RFC 9580
// lets readers have it), compressed data (ZIP, ZLIB, BZip2, through sgcl
// compress: a program that includes sgcl/compress.h), and — reading only,
// never written (owner 2026-10-18) — messages of SEIPD v1 with its MDC: to
// v4 keys of RSA (PKCS #1 v1.5 read in constant time with implicit
// rejection), X25519 and ECDH on Curve25519Legacy and the NIST curves, and
// to passwords (SKESK v4). Refused with errc::unsupported: SED (no
// integrity), LibrePGP's OCB packet (type 20), v3 signatures and keys,
// ElGamal, DSA, SHA-1 and MD5 signatures.
//
// How it works. A packet reader over the RFC's framing (OpenPGP and legacy
// headers, partial lengths joined, the first at least 512 bytes as §4.2.1.4
// asks), every declared length trusted only as far as the data holds it;
// the nesting of packets (encrypted, compressed, signed) followed with an
// explicit list, at most 8 deep, never by recursion. Signatures hash the
// RFC's exact preimages (§5.2.4: the v6 salt first, the data, the hashed
// subpackets and the trailer), the data once per distinct hash and salt.
// SEIPD v2 is opened chunk by chunk (the key and the nonces of §5.13.2 by
// HKDF-SHA256), the final tag over the count of bytes, so that a cut
// message is refused. Costs: a certificate is read in one pass over its
// packets with one signature check per binding; a message is held whole by
// decrypt (its plaintext in plain memory, a secret_bytes), and one chunk at
// a time by decrypt_stream, compressed data decoded as it arrives through
// each layer's window (SEIPD v1 whole, see decrypt_stream).
//
// Limits (each an error of the data, before the work it would cause):
// packets no longer than the data; subpacket areas of 64 KiB; RSA keys of
// 8192 bits; Argon2 of a message or a key at most 1 GiB and 10 passes, and
// of all of a call's S2Ks together 10 GiB x passes and 1 GiB of iterated
// hashing (limits); a keyring of 10 000 certificates and 64 MiB; SEIPD v2
// chunks up to 4 MiB (the RFC's own cap); decompressed data of all layers
// together at most 64 times the message and 16 MiB more (errc::malformed: a
// zip bomb; decrypt_stream counts the plaintext received so far); signature checks hashing at most 16 times the input (a
// certificate) or the data (a message), 1024 signatures a call, and over a
// document 1024 public-key checks and one per signing key given (a
// signature naming no issuer is tried against every signing key; its
// byte-identical copies are checked once): beyond, "not checked".
namespace sgcl::inline v1::crypto::openpgp {
    namespace detail {
        struct OpenPgpAccess;   // src/crypto/openpgp/pgp.h
    }

    // The costs a message or a key from outside may ask, checked before
    // they are spent: per S2K, and per call over all its S2Ks (every
    // SKESK tried, every protected key packet)
    struct limits {
        uint64_t max_argon2_memory = uint64_t(256) << 20;   // bytes of an Argon2 S2K (the module's cap for a derivation from outside)
        uint32_t max_argon2_passes = 10;
        uint64_t max_argon2_total = uint64_t(1) << 30;      // bytes x passes of all of a call's Argon2 S2Ks
        uint64_t max_s2k_hashing = uint64_t(1) << 30;     // bytes all of a call's iterated-and-salted S2Ks hash
    };

    // A certificate (a transferable public key): the primary key, its
    // subkeys, user IDs and the signatures binding them, checked when read
    // (a binding that does not verify drops what it binds, and problems()
    // says so). A handle of one word, immutable; copies share it
    class certificate {
        struct State;   // src/crypto/openpgp/pgp.h

    public:
        certificate() = delete;

        // One certificate, armored or binary (a secret key reads as its
        // certificate)
        SGCL_API static expected<certificate, error> parse(span<const byte> data);

        // Every certificate of a keyring: at most 10 000 and 64 MiB
        SGCL_API static expected<vector<certificate>, error> parse_all(span<const byte> data);

        // 6 or 4
        SGCL_API int version() const noexcept;

        // The primary key's fingerprint in upper-case hex: 64 digits (v6), 40 (v4)
        SGCL_API string fingerprint() const;

        SGCL_API vector<string> user_ids() const;

        SGCL_API time::datetime created() const;

        // When the primary key expires; nullopt: never
        SGCL_API optional<time::datetime> expires() const;

        SGCL_API bool revoked() const noexcept;

        // Whether a message can be encrypted to it at that time: a v6
        // certificate, not revoked or expired, with a valid encryption subkey
        SGCL_API bool usable_for_encryption(const time::datetime& at) const;

        // Whether its signatures made at that time can be valid
        SGCL_API bool usable_for_signing(const time::datetime& at) const;

        // What was dropped while reading and why
        SGCL_API vector<string> problems() const;

        SGCL_API string to_armor() const;

        SGCL_API vector<byte> to_bytes() const;

        SGCL_INLINE_HOT friend bool operator==(const certificate& a, const certificate& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend struct detail::OpenPgpAccess;
        tracked_ptr<State> _s;

        SGCL_API explicit certificate(tracked_ptr<State> s) noexcept;
    };

    struct key_options {
        vector<string> user_ids;                  // "Ada <ada@example.org>"
        enum class suite : uint8_t { curve25519, curve448 } algorithms = suite::curve25519;
        optional<duration> expires_in;            // none: never
    };

    // A secret key (a transferable secret key), v6 when made here; v4 keys
    // are read to decrypt existing messages. The secret parts are
    // crypto::secret_bytes in the key's state: up to 64 bytes of a part
    // (the native keys' 32 to 57, an ECDH scalar) lie inline in the state,
    // which is managed memory, a longer part (an RSA key) in plain memory
    // of its own; each zeroed by close() (the end of the key's work, for
    // every handle of the state) or when the collector takes the state.
    // Move-only: clone() for another
    class secret_key {
        struct State;   // src/crypto/openpgp/pgp.h

    public:
        secret_key() = delete;
        secret_key(const secret_key&) = delete;
        secret_key& operator=(const secret_key&) = delete;
        secret_key(secret_key&&) noexcept = default;
        secret_key& operator=(secret_key&&) noexcept = default;

        SGCL_API static secret_key generate(const key_options& o);

        // A secret key, armored or binary; one protected by a passphrase
        // opens with it (errc::authentication for a wrong one)
        SGCL_API static expected<secret_key, error> parse(span<const byte> data, span<const byte> passphrase = {},
                                                          const limits& l = {});

        SGCL_API certificate public_certificate() const;

        // Armored, the secrets as they are: a secret_text (plain memory,
        // zeroed when it goes, read through as_string_view()), never in
        // managed memory
        SGCL_API secret_text to_armor() const;

        // Armored, every secret protected by Argon2 and AES-256-OCB under
        // passphrase (RFC 9580 §5.5.3, S2K usage 253): text that may lie
        // anywhere, a string (an encrypted text is no secret). An empty
        // passphrase is std::invalid_argument (to_armor() is the unprotected
        // form)
        // rules-lint: ok no secret: every secret part sealed by Argon2 and AES-256-OCB (S2K usage 253) in a secret_bytes
        // (transferable), the armor of that ciphertext alone; the unprotected form is to_armor(), a secret_text
        SGCL_API string to_armor(span<const byte> passphrase) const;

        SGCL_API secret_key clone() const;

        // The end of the key's work: its secrets zeroed and freed at once, or
        // by the last use running on another thread when it ends; a second
        // call does nothing (RULES 3.17). Then the methods and sign() throw
        // std::logic_error, encrypt() with it as signer and decrypt() with it
        // among the keys answer errc::closed, decrypt_stream()
        // io::errc::closed
        SGCL_API void close() noexcept;

    private:
        friend struct detail::OpenPgpAccess;
        tracked_ptr<State> _s;

        SGCL_API explicit secret_key(tracked_ptr<State> s) noexcept;
    };

    struct encrypt_options {
        bool armor = true;
        enum class aead : uint8_t { ocb, gcm } mode = aead::ocb;
        string file_name;                         // the literal data packet's name ("": none leaked)
    };

    // data encrypted to every certificate (its encryption subkeys): a
    // certificate that cannot take it (v4, revoked, expired, without an
    // encryption subkey) is errc::invalid_key
    SGCL_API expected<vector<byte>, error> encrypt(span<const byte> data, const vector<certificate>& to, const encrypt_options& o = {});

    // The same, signed by signer inside the encryption
    SGCL_API expected<vector<byte>, error> encrypt(span<const byte> data, const vector<certificate>& to, const secret_key& signer,
                                                   const encrypt_options& o = {});

    SGCL_API expected<vector<byte>, error> encrypt_with_password(span<const byte> data, span<const byte> password,
                                                                 const encrypt_options& o = {});

    struct verification {
        bool valid = false;
        string signer;                            // the fingerprint of the key that made it ("" when no key given matched)
        time::datetime created;
        string reason;                            // why not valid: "no key", "expired key", "bad signature", ...
    };

    struct decrypted {
        secret_bytes data;                        // the plaintext: up to 64 bytes inline in this value (where the program keeps it), longer in plain memory of its own
        vector<verification> signatures;          // of a signed message, each checked against verify_with
        string file_name;
    };

    SGCL_API expected<decrypted, error> decrypt(span<const byte> message, const vector<secret_key>& keys,
                                                const vector<certificate>& verify_with = {});

    SGCL_API expected<decrypted, error> decrypt_with_password(span<const byte> message, span<const byte> password,
                                                              const vector<certificate>& verify_with = {}, const limits& l = {});

    struct sign_options {
        enum class form : uint8_t { detached, inline_, cleartext } as = form::detached;
        bool armor = true;                        // the cleartext form is always armored
    };

    SGCL_API vector<byte> sign(span<const byte> data, const secret_key& key, const sign_options& o = {});

    // The detached signatures (one or more, armored or binary) over data:
    // one verification per signature found (an empty signature: one, not
    // valid, "no signature")
    [[nodiscard]] SGCL_API vector<verification> verify(span<const byte> data, span<const byte> signature, const vector<certificate>& keys);

    // A signed message read: what its signatures cover, exactly those
    // bytes (an inline message's literal data; a cleartext message's text
    // with the dash-escapes undone, white space at line ends dropped and
    // its lines joined by CRLF, as it is signed), and one verification per
    // signature found
    struct verified {
        vector<byte> data;
        vector<verification> signatures;
        string file_name;                         // an inline message's literal data packet's name
    };

    // An inline-signed or a cleartext-signed message (armored or binary)
    // and its signatures checked against keys; errc::malformed for one that
    // does not read
    [[nodiscard]] SGCL_API expected<verified, error> verify_message(span<const byte> message, const vector<certificate>& keys);

    // The stream forms for data of any size: what is written is SEIPD v2 in
    // partial-length chunks, the memory of one chunk. decrypt_stream writes
    // out a SEIPD v2 message chunk by chunk as each authenticates: what out
    // has is authentic as far as it goes, and whole only when the call
    // succeeds. Compressed data inside is decoded as it arrives, never
    // gathered: each layer holds its decoder's window (DEFLATE's 64 KiB,
    // a BZip2 block of up to 3.6 MB), zeroed when it goes. A SEIPD v1
    // message (read only) has one check, its MDC, at its end: it is held
    // whole (at most 64 MiB, more is errc::unsupported: decrypt reads it)
    // and nothing is written before the check
    SGCL_API expected<void, io::error> encrypt_stream(const io::reader& in, const io::writer& out, const vector<certificate>& to,
                                                      const encrypt_options& o = {});

    SGCL_API expected<void, io::error> decrypt_stream(const io::reader& in, const io::writer& out, const vector<secret_key>& keys);
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::crypto::openpgp::limits) == 32);
    static_assert(alignof(sgcl::crypto::openpgp::limits) == 8);
    static_assert(sizeof(sgcl::crypto::openpgp::certificate) == 8);
    static_assert(alignof(sgcl::crypto::openpgp::certificate) == 8);
    static_assert(sizeof(sgcl::crypto::openpgp::key_options) == 48);
    static_assert(alignof(sgcl::crypto::openpgp::key_options) == 8);
    static_assert(sizeof(sgcl::crypto::openpgp::secret_key) == 8);
    static_assert(alignof(sgcl::crypto::openpgp::secret_key) == 8);
    static_assert(sizeof(sgcl::crypto::openpgp::encrypt_options) == 16);
    static_assert(alignof(sgcl::crypto::openpgp::encrypt_options) == 8);
    static_assert(sizeof(sgcl::crypto::openpgp::verification) == 40);
    static_assert(alignof(sgcl::crypto::openpgp::verification) == 8);
    static_assert(sizeof(sgcl::crypto::openpgp::decrypted) == 120);
    static_assert(alignof(sgcl::crypto::openpgp::decrypted) == 8);
    static_assert(sizeof(sgcl::crypto::openpgp::verified) == 56);
    static_assert(alignof(sgcl::crypto::openpgp::verified) == 8);
    static_assert(sizeof(sgcl::crypto::openpgp::sign_options) == 2);
    static_assert(alignof(sgcl::crypto::openpgp::sign_options) == 1);
}
#endif
// ABI layout end
