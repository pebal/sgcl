//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/function.h>
#include <sgcl/core/req.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/p521.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/io/writer.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/dns.h>
#include <sgcl/net/socket.h>
#include <sgcl/net/tls/error.h>   // IWYU pragma: export (API: the failures are io::errors of the tls category, alerts and certificate reasons)
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/crypto/family.h>
#include <sgcl/crypto/hpke.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/p384.h>
#include <sgcl/crypto/pkcs12.h>
#include <sgcl/crypto/rsa.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/crypto/x509_revocation.h>
#include <sgcl/crypto/detail/key_types.h>

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

// TLS 1.3 (RFC 8446) over the module's connections: a client that
// connects and completes the handshake before it gives the connection
// out, which is then a net::connection as any other (read, read_line,
// write, deadlines, close, http on top). Both sides speak TLS 1.2 too
// (RFC 5246 with RFC 7627's extended master secret, ECDHE and AEAD alone,
// no renegotiation: the restricted profile of NIST SP 800-52r2), for peers
// without 1.3, unless config::min_version says otherwise; a server answers
// 1.2 with RFC 8446's downgrade sentinel in its random. The groups
// X25519MLKEM768 (post-quantum hybrid, first by default), X25519, P-256,
// P-384, and P-521 and X448 when listed; the signature schemes of ECDSA,
// RSA-PSS, Ed25519 and Ed448 (a key of any of them in an identity); the cipher suites AES-128-GCM, ChaCha20-Poly1305, AES-256-GCM;
// the server's chain verified by crypto::x509 against the system's roots
// or the pool given, for the server's name or address; client
// certificates (mTLS: config::client_auth, the client's identities);
// session resumption by tickets (psk_dhe_ke: the server's ticket_keys,
// the client's session_cache, which resumes 1.2 sessions too, by their
// tickets or session ids), no 0-RTT. The failures are io::errors of
// the tls category (tls/error.h): an alert of this side, of the peer
// ("remote error: tls: …"), a chain that did not verify.
//
//   auto c = net::tls::connect("example.com:443");
//   c->write("GET / HTTP/1.1\r\nHost: example.com\r\n\r\n");
//
// The implementation has not been through an independent cryptographic
// audit.
namespace sgcl::inline v1::net::tls {
    enum class group : uint16_t {
        x25519_mlkem768 = 0x11EC,
        x25519 = 0x001D,
        secp256r1 = 0x0017,
        secp384r1 = 0x0018,
        secp521r1 = 0x0019,
        x448 = 0x001E,
    };

    enum class cipher : uint16_t {
        aes_128_gcm_sha256 = 0x1301,
        aes_256_gcm_sha384 = 0x1302,
        chacha20_poly1305_sha256 = 0x1303,
        // TLS 1.2, both sides (ECDHE and an AEAD alone)
        ecdhe_ecdsa_aes_128_gcm_sha256 = 0xC02B,
        ecdhe_ecdsa_aes_256_gcm_sha384 = 0xC02C,
        ecdhe_rsa_aes_128_gcm_sha256 = 0xC02F,
        ecdhe_rsa_aes_256_gcm_sha384 = 0xC030,
        ecdhe_rsa_chacha20_poly1305_sha256 = 0xCCA8,
        ecdhe_ecdsa_chacha20_poly1305_sha256 = 0xCCA9,
    };

    // The versions of TLS, by their numbers on the wire
    enum class version : uint16_t {
        tls12 = 0x0303,
        tls13 = 0x0304,
    };

    // Whether a server asks the client for a certificate (RFC 8446 §4.3.2)
    enum class client_auth : uint8_t {
        none,       // not asked for
        request,    // asked for: one sent is verified, none is taken
        require,    // asked for and required: none is certificate_required
    };

    // Whether and how the peer's chain is checked for revocation, after it
    // verified (config::revocation)
    enum class revocation_mode : uint8_t {
        off,            // not checked (Go's default): no status_request sent
        staple_only,    // the leaf's OCSP staple when the peer sends one, Must-Staple enforced, the config's CRLs; nothing online
        soft_fail,      // the staple, the config's CRLs, then OCSP and the CRLs online; a status that cannot be had is taken
        hard_fail,      // the same, and every certificate but the root must be known good
    };

    // Where the status of a connection's peer came from (state::revocation_source)
    enum class revocation_source : uint8_t {
        none,           // not checked, or checked by nothing
        staple,         // the OCSP response the peer stapled
        ocsp,           // an OCSP responder online (or the cache of its answer)
        crl,            // a CRL: the config's, or one of the distribution points (or the cache of it)
    };

    class identity;
    class ech_key;
    class session_cache;
    class ticket_keys;
    class revocation_cache;

    namespace detail {
        struct IdentityState;   // src/net/tls_state.h (the library's alone)
        struct IdentityKey;     // src/net/tls_state.h
        struct StapleHolder;            // src/net/tls/detail/handshake.h (the library's alone)
        struct SessionCacheState;       // src/net/tls/detail/session_state.h
        struct RevocationCacheState;    // src/net/tls/detail/revocation_state.h
        class TicketKeys;               // src/net/tls/detail/session.h

        struct IdentityAccess {
            static const IdentityState& state(const identity& id) noexcept;
            static tracked_ptr<const void> word(const identity& id) noexcept;
            SGCL_API static StapleHolder& staple(const identity& id) noexcept;
        };
    }

    // A certificate chain with its private key, a server's or a client's:
    // a handle of one word whose state is made in the constructor; the key
    // lives in unmanaged memory and is never copied (copies of the handle,
    // and of a config that holds it, share it); close() zeroes it for all
    class identity {
    public:
        // The chain (the leaf first) and the key, each in PEM; the key must
        // be the leaf's. errc::malformed (crypto) for anything else, as an
        // io::error of op "identity" (errc::authentication for an encrypted
        // key: the overload with its password reads it). The key's PEM is
        // bytes, read where they lie: a secret_bytes (crypto::read_secret of
        // a key file), a buffer of the caller's; its DER goes straight into
        // a secret_bytes, never into managed memory (a string's as_span()
        // serves too, but its bytes are managed: the caller's choice);
        // nothing of it is kept past the call (DESIGN 826).
        // The key's first block is taken (PRIVATE KEY, EC PRIVATE KEY, RSA
        // PRIVATE KEY; others passed over).
        SGCL_API static expected<identity, io::error> from_pem(string_view certificate_chain_pem, span<const byte> key_pem) noexcept;

        // The same, the key encrypted under the password (an ENCRYPTED
        // PRIVATE KEY, or OpenSSL's traditional DEK-Info form: nginx's
        // ssl_password_file); a key that is not encrypted read as above.
        // crypto::errc::authentication "the key does not decrypt (a wrong
        // password?)" for a wrong password, and for every refusal after the
        // decryption, which no MAC authenticates: the key's bytes that do
        // not read, a key of a kind TLS does not sign with, a key that is not
        // the leaf's — so that no answer tells a padding that read by chance
        // from one that did not (a padding oracle). The cost: a key of
        // another kind, or another certificate's key, under the right
        // password reads as a wrong password; the form without a password,
        // over the same key unencrypted, names it. Not hidden: the time; a
        // padding that does not read returns before the SEQUENCE's check, one
        // that reads runs it, the key's reader and, for a key that reads, the
        // match against the leaf (the reader and the match: about 50-70 us for Ed25519 and
        // P-256, 0.3-0.4 ms for P-384 and P-521, 1-6 ms for RSA; PBKDF2 at
        // OpenSSL's 2048 iterations about 150 us). Accepted while a query
        // costs the derivation and the work after the padding stays small
        // beside it; it stops holding where an outsider submits altered files
        // and times many answers, for a cheap derivation (the traditional
        // form, a low count) and, at 2048 iterations, for P-384, P-521 and RSA
        // keys. Evening it out would cost every success constant work; such a
        // program limits its attempts or pads the time
        SGCL_API static expected<identity, io::error> from_pem(string_view certificate_chain_pem, span<const byte> key_pem,
                                                              span<const byte> password) noexcept;

        // The key and the chain of a PKCS #12 file read (crypto::pkcs12): the
        // chain as the file holds it, the leaf first; the key must be the
        // leaf's. crypto::errc::malformed as an io::error of op "identity"
        // for a file without a key or a certificate, crypto::errc::closed for
        // a file closed (pkcs12::close()) before its key is read; an identity
        // made keeps a copy of the key, which a later close() leaves. A file
        // read without a MAC (pkcs12::options::allow_no_mac) in which
        // anything was decrypted (the key, or a certificate bag: the match
        // reads the leaf) holds plaintext nothing authenticated: a key of a
        // kind TLS 1.3 does not sign with and a key that is not the leaf's
        // both answer crypto::errc::authentication with parse's words for
        // every failure after a decryption ("the content does not decrypt (a
        // wrong password?)"), one answer, so that none tells a changed
        // ciphertext apart (RULES 14.32). The cost: such a key reads as a
        // wrong password; the file with its MAC (the default options, the
        // form below) names it, as does a file in which nothing was
        // decrypted (the specific error)
        SGCL_API static expected<identity, io::error> from_pkcs12(const crypto::pkcs12& file) noexcept;

        // A PKCS #12 file's bytes and its password in one line: the file
        // read (its errors as an io::error of op "identity"), then as above
        SGCL_API static expected<identity, io::error> from_pkcs12(const slice<const byte>& file, span<const byte> password) noexcept;

        // The chain (the leaf first) and a key the program holds, of a kind
        // TLS signs with: Ed25519, Ed448, ECDSA on P-256, P-384 or P-521,
        // RSA, or a key on a PKCS #11 token (a key of another kind does not
        // compile). The module's key is cloned into the identity's own
        // unmanaged block, never into managed memory; the program's key
        // stays the program's. A token's key stays on the token: the
        // identity holds the handle (a copy, the same key), and the token
        // signs each handshake's CertificateVerify or ServerKeyExchange
        // there, on the thread that runs the handshake (a task's holds its
        // worker while the token signs: about 1 ms on an HSM, 100 to 500 on
        // a card). The token's session signs one at a time: concurrent
        // handshakes queue on its lock, each holding its worker, so peers
        // connecting at the token's rate (2 to 10 a second for a card) can
        // hold every worker and stall the runtime — a server facing the
        // internet signs with an HSM or a key of the module; an asynchronous
        // signing step on the blocking pool would lift it (a later package).
        // An error of the token ends that handshake with internal_error. The key must be the leaf's (a token's: its public
        // half is the leaf's public key): errc::malformed (crypto) as an
        // io::error of op "identity" for an empty chain or the key of
        // another certificate; a key moved from is std::logic_error, as
        // everywhere
        static expected<identity, io::error> from_key(const crypto::x509::chain& certificates, const req::declares<crypto::family::signer> auto& key)
        requires sgcl::detail::OneOf<decltype(key), crypto::ed25519::private_key, crypto::ed448::private_key, crypto::p256::private_key,
                                     crypto::p384::private_key, crypto::p521::private_key, crypto::rsa::private_key, crypto::pkcs11::private_key> {
            return _from_key(certificates, key);
        }

        // The same, a broken one thrown (std::invalid_argument)
        SGCL_INLINE_HOT explicit identity(const crypto::pkcs12& file) {
            auto r = from_pkcs12(file);
            if (!r) {
                throw std::invalid_argument(std::string(r.error().message().as_string_view()));
            }
            _s = r->_s;
        }

        // The same, a broken one thrown (std::invalid_argument)
        SGCL_INLINE_HOT identity(string_view certificate_chain_pem, span<const byte> key_pem) {
            auto r = from_pem(certificate_chain_pem, key_pem);
            if (!r) {
                throw std::invalid_argument(std::string(r.error().message().as_string_view()));
            }
            _s = r->_s;
        }

        // The same, the key under its password; a broken one thrown (std::invalid_argument)
        SGCL_INLINE_HOT identity(string_view certificate_chain_pem, span<const byte> key_pem, span<const byte> password) {
            auto r = from_pem(certificate_chain_pem, key_pem, password);
            if (!r) {
                throw std::invalid_argument(std::string(r.error().message().as_string_view()));
            }
            _s = r->_s;
        }

        SGCL_API const crypto::x509::chain& certificates() const noexcept;

        // The OCSP response a server staples for the leaf (RFC 6066, RFC
        // 8446 §4.4.2.1), Go's Certificate.OCSPStaple: checked against the
        // leaf (successful, a status of it, verified under its issuer when
        // the chain has one; crypto::errc::verification or malformed as an
        // io::error of op "identity" otherwise); empty bytes clear it.
        // Copies of the identity share it; a server with
        // config::ocsp_stapling replaces it as it refreshes
        SGCL_API expected<void, io::error> set_ocsp_staple(span<const byte> ocsp_response) const noexcept;

        // The response stapled now: empty when there is none, or the one
        // there is past its nextUpdate
        SGCL_API vector<byte> ocsp_staple() const noexcept;

        // The end of the identity's work (RULES 3.17): its private key
        // zeroed and freed at once, or by the last signature running on
        // another thread when it ends, for this handle and every copy (the
        // configs that hold it); a second call does nothing. Then a
        // handshake that needs its signature — a server's for a client that
        // chose it, a client's CertificateVerify — ends with io::errc::closed
        // (internal_error to the peer), as do a SAML request it signs and
        // an ACME revocation by its key; the other identities of the config
        // serve as before, and a connection already made goes on with its
        // own keys. certificates() and the staple answer as before. A
        // token's key stays on the token: the identity stops signing with it
        SGCL_API void close() noexcept;

    private:
        friend struct detail::IdentityAccess;
        friend struct sgcl::detail::HandleWord;

        SGCL_API static expected<identity, io::error> _from_pem(string_view certificate_chain_pem, span<const byte> key_pem,
                                                               const span<const byte>* password) noexcept;

        // from_key of each kind: the key cloned into the state's block
        SGCL_API static expected<identity, io::error> _from_key(const crypto::x509::chain& certificates, const crypto::ed25519::private_key& key);
        SGCL_API static expected<identity, io::error> _from_key(const crypto::x509::chain& certificates, const crypto::ed448::private_key& key);
        SGCL_API static expected<identity, io::error> _from_key(const crypto::x509::chain& certificates, const crypto::p256::private_key& key);
        SGCL_API static expected<identity, io::error> _from_key(const crypto::x509::chain& certificates, const crypto::p384::private_key& key);
        SGCL_API static expected<identity, io::error> _from_key(const crypto::x509::chain& certificates, const crypto::p521::private_key& key);
        SGCL_API static expected<identity, io::error> _from_key(const crypto::x509::chain& certificates, const crypto::rsa::private_key& key);
        SGCL_API static expected<identity, io::error> _from_key(const crypto::x509::chain& certificates, const crypto::pkcs11::private_key& key);

        // The chain checked and taken, the key (in s) checked against the leaf
        SGCL_API static expected<identity, io::error> _with_key(const crypto::x509::chain& certificates, const tracked_ptr<detail::IdentityState>& s);

        SGCL_INLINE_HOT explicit identity(tracked_ptr<detail::IdentityState> s) noexcept
        : _s(std::move(s)) {
        }

        SGCL_INLINE_HOT identity(sgcl::detail::FromWord, const tracked_ptr<detail::IdentityState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::IdentityState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::IdentityState>& _handle_word() const noexcept {
            return _s;
        }

        static io::error _error(const char* what) noexcept {
            return io::error(crypto::errc::malformed, "identity", string(what));
        }

        tracked_ptr<detail::IdentityState> _s;
    };

    namespace detail {
        SGCL_INLINE_HOT const IdentityState& IdentityAccess::state(const identity& id) noexcept {
            return *id._s;
        }

        SGCL_INLINE_HOT tracked_ptr<const void> IdentityAccess::word(const identity& id) noexcept {
            return id._s;
        }



        // The state of an ech_key: the ECHConfig, read once, and the HPKE
        // private key in unmanaged memory, zeroed by close() or when the
        // state is collected
        struct EchKeyState;   // src/net/tls_state.h (the library's alone)

        struct EchKeyAccess {
            static const EchKeyState& state(const ech_key& k) noexcept;
            static tracked_ptr<const void> word(const ech_key& k) noexcept;
        };

        struct SessionCacheAccess {
            static const tracked_ptr<SessionCacheState>& state(const session_cache& c) noexcept;
        };

        struct RevocationCacheAccess {
            static const tracked_ptr<RevocationCacheState>& state(const revocation_cache& c) noexcept;
        };

        // The ticket keys inside a handle: unmanaged, zeroed by close() or
        // when the handle's state is collected
        struct TicketKeyState;   // src/net/tls_state.h (the library's alone)

        struct TicketKeysAccess {
            SGCL_API static TicketKeys& keys(const ticket_keys& k) noexcept;
            static tracked_ptr<const void> word(const ticket_keys& k) noexcept;
        };
    }

    // A server's key of Encrypted Client Hello (RFC 9849): an ECHConfig —
    // its id, its KEM's public key, the HPKE suites it takes, the public
    // name the outer hello names — and the HPKE private key that opens the
    // hellos sealed to it. A handle of one word whose state is made in the
    // constructor; the private key lives in unmanaged memory, never copied,
    // zeroed by close() for every copy. What a server publishes is
    // ech_config_list of its keys (DNS's HTTPS record, RFC 9848)
    class ech_key {
    public:
        // What a new key is made of
        struct options {
            optional<uint8_t> config_id;                              // nullopt: random
            crypto::hpke::kem kem = crypto::hpke::kem::dhkem_x25519;
            vector<crypto::hpke::suite> suites;                       // empty: HKDF-SHA256 with AES-128-GCM, AES-256-GCM and ChaCha20-Poly1305
            uint8_t max_name_length = 0;                              // the longest server name of the hellos (RFC 9849 §6.1.3); 0: none named
            bool retry = true;                                        // sent in retry_configs when ECH is rejected
        };

        // A new key of the public name: a fresh HPKE key and its ECHConfig.
        // A public name that is no DNS name (an address, a label of other
        // characters than letters, digits and '-') is std::invalid_argument
        static ech_key generate(string_view public_name) {
            return generate(public_name, options());
        }

        SGCL_API static ech_key generate(string_view public_name, const options& o);

        // A key of an ECHConfig (version 0xfe0d) and its private key, as
        // Go's EncryptedClientHelloKey has them: crypto::errc::malformed for
        // a config that does not read, crypto::errc::invalid_key for a key
        // that is not the config's, as an io::error of op "ech key"
        SGCL_API static expected<ech_key, io::error> from_bytes(span<const byte> config, span<const byte> private_key, bool retry = true) noexcept;

        // The ECHConfig
        SGCL_API vector<byte> config() const;

        // The HPKE private key (SerializePrivateKey), in plain memory;
        // std::logic_error after close()
        SGCL_API crypto::secret_bytes private_key() const;

        SGCL_API uint8_t config_id() const noexcept;

        SGCL_API string public_name() const;

        // Whether the key's config is sent in retry_configs
        SGCL_API bool retry() const noexcept;

        // The end of the key's work (RULES 3.17): its HPKE private key zeroed
        // and freed at once, or by the last hello being opened on another
        // thread when it ends, for this handle and every copy (the configs
        // that hold it); a second call does nothing. Then a server's
        // handshake whose hello is sealed to it ends with io::errc::closed
        // (internal_error to the peer), and private_key() throws
        // std::logic_error; config(), config_id(), public_name() and
        // retry() answer as before, and ech_config_list still lists it
        SGCL_API void close() noexcept;

    private:
        friend struct detail::EchKeyAccess;
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT explicit ech_key(tracked_ptr<detail::EchKeyState> s) noexcept
        : _s(std::move(s)) {
        }

        SGCL_INLINE_HOT ech_key(sgcl::detail::FromWord, const tracked_ptr<detail::EchKeyState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::EchKeyState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::EchKeyState>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<detail::EchKeyState> _s;
    };

    namespace detail {
        SGCL_INLINE_HOT const EchKeyState& EchKeyAccess::state(const ech_key& k) noexcept {
            return *k._s;
        }

        SGCL_INLINE_HOT tracked_ptr<const void> EchKeyAccess::word(const ech_key& k) noexcept {
            return k._s;
        }
    }

    // The ECHConfigList of the keys (RFC 9849 §4): what a server publishes
    // in its DNS HTTPS record's "ech" (RFC 9848) and what a client's
    // config::ech_config_list takes; empty for no keys
    SGCL_API vector<byte> ech_config_list(const vector<ech_key>& keys);

    namespace detail {
        // The marker of a rejecting server's retry_configs in an
        // ech_required error's text: RFC 9460's presentation form of the
        // same bytes in a DNS HTTPS record
        inline constexpr std::string_view EchRetryMarker = " ech=";
    }

    // The retry_configs of a server that rejected a client's Encrypted
    // Client Hello (Go's ECHRejectionError.RetryConfigList): an ECHConfigList
    // for config::ech_config_list, of an alert::ech_required error of
    // client() or connect(); empty for any other error and for a server that
    // sent none
    SGCL_API vector<byte> ech_retry_configs(const io::error& e) noexcept;

    // The sessions a client may resume (RFC 8446 §2.2; TLS 1.2's, RFC 5246
    // §7.3 and RFC 5077, too): what the NewSessionTickets of its servers
    // gave it (a 1.2 server's ticket or session id), by the server's name,
    // port and ALPN protocols and the trust the config checked the server
    // under (insecure_skip_verify, the roots, the client's identities, the
    // revocation mode: a
    // copy of a config with other ones resumes none of its sessions, and a
    // config that verifies resumes only a session whose chain was
    // verified); a handle of one word, its copies the same
    // cache, safe from many threads. A session is offered once (a 1.2
    // session the server resumed is kept again); a server holds at most
    // four, the cache at most `capacity`, the oldest dropped first.
    // Their secrets live in unmanaged memory, zeroed when a session is
    // taken, dropped or cleared
    class session_cache {
    public:
        // A cache of at most `capacity` sessions (0: none kept)
        SGCL_API explicit session_cache(size_t capacity = 64) noexcept;

        // The sessions held now
        SGCL_API size_t size() const noexcept;

        SGCL_API size_t capacity() const noexcept;

        // Every session dropped, its secret zeroed
        SGCL_API void clear() const noexcept;

    private:
        friend struct detail::SessionCacheAccess;
        friend struct sgcl::detail::HandleWord;

        SGCL_API session_cache(sgcl::detail::FromWord, const tracked_ptr<detail::SessionCacheState>& w) noexcept;

        SGCL_INLINE_HOT tracked_ptr<detail::SessionCacheState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::SessionCacheState>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<detail::SessionCacheState> _s;
    };

    // The keys a server seals its session tickets under (AES-256-GCM): a
    // handle of one word, its copies (and the copies of a config that holds
    // it) the same keys, safe from many threads. Two are kept, the current
    // one that seals and the previous one that still opens; the current one
    // becomes the previous once it is older than the tickets' lifetime, so
    // a ticket resumes for its lifetime and no longer. The keys live in
    // unmanaged memory, zeroed when replaced and by close()
    class ticket_keys {
    public:
        // A key made at random
        SGCL_API ticket_keys() noexcept;

        // A new current key: the current one becomes the previous, and the
        // tickets sealed under the previous one no longer resume; nothing
        // after close()
        SGCL_API void rotate() const noexcept;

        // The end of the keys' work (RULES 3.17): both keys zeroed at once
        // (under the lock a ticket's seal or open holds, so after the one
        // running ends), for this handle and every copy (the configs that
        // hold it); a second call does nothing. Then the servers configured
        // with them seal no ticket (TLS 1.3 sends no NewSessionTicket, 1.2
        // an empty one) and resume none: every handshake is a full one, as
        // with session_tickets off; rotate() makes no key again
        SGCL_API void close() noexcept;

    private:
        friend struct detail::TicketKeysAccess;
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT ticket_keys(sgcl::detail::FromWord, const tracked_ptr<detail::TicketKeyState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::TicketKeyState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::TicketKeyState>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<detail::TicketKeyState> _s;
    };

    // What the online revocation checks fetched (config::revocation
    // soft_fail and hard_fail): OCSP answers by certificate and CRLs by
    // URL, each kept until its nextUpdate; a handle of one word, its copies
    // the same cache, safe from many threads. A config without one shares
    // the process's
    class revocation_cache {
    public:
        // A cache of at most `capacity` answers and lists (0: none kept)
        SGCL_API explicit revocation_cache(size_t capacity = 256) noexcept;

        // What is held now
        SGCL_API size_t size() const noexcept;

        SGCL_API size_t capacity() const noexcept;

        // Everything dropped: the next checks fetch again
        SGCL_API void clear() const noexcept;

    private:
        friend struct detail::RevocationCacheAccess;
        friend struct sgcl::detail::HandleWord;

        SGCL_API revocation_cache(sgcl::detail::FromWord, const tracked_ptr<detail::RevocationCacheState>& w) noexcept;

        SGCL_INLINE_HOT tracked_ptr<detail::RevocationCacheState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::RevocationCacheState>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<detail::RevocationCacheState> _s;
    };

    namespace detail {
        SGCL_INLINE_HOT const tracked_ptr<RevocationCacheState>& RevocationCacheAccess::state(const revocation_cache& c) noexcept {
            return c._s;
        }

        SGCL_INLINE_HOT const tracked_ptr<SessionCacheState>& SessionCacheAccess::state(const session_cache& c) noexcept {
            return c._s;
        }



        SGCL_INLINE_HOT tracked_ptr<const void> TicketKeysAccess::word(const ticket_keys& k) noexcept {
            return k._s;
        }
    }

    // What a client's hello asks a server for: the name it connects to
    // (SNI) and the protocols it offers (ALPN), as Go's ClientHelloInfo
    // gives them to GetCertificate
    struct client_hello {
        string server_name;                                     // empty: the client sent none
        vector<string> alpn;                                    // in the client's order; empty: none offered
    };

    // A server's identity for a hello, chosen per connection (Go's
    // GetCertificate): an identity, or an error that ends the handshake
    using identity_function = function<async::task<expected<tls::identity, io::error>>(const client_hello&)>;

    // The settings of a connection: a value, copied freely (the copies
    // share the identities, the cache and the ticket keys)
    struct config {
        string server_name;                                     // SNI (without a trailing dot) and the name checked, at most 253 bytes; empty: the address's host
        optional<crypto::x509::certificate_pool> roots;         // none: the system's
        vector<tls::identity> identities;                       // a server's; a client's, sent when the server asks
        vector<tls::group> groups = {group::x25519_mlkem768, group::x25519, group::secp256r1, group::secp384r1};
        vector<tls::cipher> ciphers = {cipher::aes_128_gcm_sha256, cipher::chacha20_poly1305_sha256, cipher::aes_256_gcm_sha384,
                                       cipher::ecdhe_ecdsa_aes_128_gcm_sha256, cipher::ecdhe_rsa_aes_128_gcm_sha256,
                                       cipher::ecdhe_ecdsa_chacha20_poly1305_sha256, cipher::ecdhe_rsa_chacha20_poly1305_sha256,
                                       cipher::ecdhe_ecdsa_aes_256_gcm_sha384, cipher::ecdhe_rsa_aes_256_gcm_sha384};
        tls::version min_version = version::tls12;              // the oldest a client offers and a server takes (tls13: a server of 1.3 alone)
        tls::version max_version = version::tls13;              // the newest (a server's must be tls13)
        vector<string> alpn;                                    // offered, in order of preference
        bool insecure_skip_verify = false;                      // the server's chain taken unchecked (tests only)
        duration handshake_timeout = 10 * second;               // the connect and the handshake together
        tls::client_auth client_auth = client_auth::none;       // a server's: whether it asks for a client certificate
        optional<crypto::x509::certificate_pool> client_roots;  // a server's: what a client's chain must lead to; none: the system's
        optional<tls::session_cache> session_cache;             // a client's: the sessions it resumes; none: no resumption
        bool session_tickets = true;                            // a server's: tickets issued and resumed; a client's: TLS 1.2's asked for
        duration ticket_lifetime = 24 * hour;                   // a server's: how long a ticket resumes, at most 7 days
        tls::ticket_keys ticket_keys;                           // a server's: what its tickets are sealed under
        tls::revocation_mode revocation = revocation_mode::off; // the peer's chain checked for revocation, and how
        duration revocation_timeout = 5 * second;               // the online checks of one handshake, together
        vector<crypto::x509::revocation_list> crls;             // CRLs of the program's, checked first
        bool fetch_crls = true;                                 // soft_fail, hard_fail: the CRLs of the distribution points fetched
        optional<tls::revocation_cache> revocation_cache;       // what the online checks fetched; none: the process's
        bool ocsp_stapling = false;                             // a server's: its identities' OCSP responses fetched, stapled, refreshed
        identity_function identity_for;                         // a server's: its identity for each hello, in place of `identities`, waited for within identity_for_timeout; empty: none
        vector<byte> ech_config_list;                           // a client's: the server's ECHConfigList (RFC 9849, DNS's HTTPS "ech"); empty: no ECH
        vector<tls::ech_key> ech_keys;                          // a server's: the keys of Encrypted Client Hello; empty: no ECH
        bool ech_from_dns = false;                              // a client's: with ech_config_list empty, the list of the server name's DNS HTTPS record; none: no ECH
        net::dns::options ech_dns;                              // a client's: how that record is looked up; empty: /etc/resolv.conf's servers
        // The connection's secrets written in the NSS key log format
        // (SSLKEYLOGFILE, Go's KeyLogWriter), for Wireshark: a line per
        // secret, "LABEL <client random> <secret>", both sides; none by default.
        // Anyone with the log reads the traffic: for debugging only
        optional<io::writer> key_log;
        // A client's: the server's TLSA records (dns::lookup_tlsa); the chain
        // must match one (RFC 7671): DANE-EE the leaf whatever its name and
        // dates, DANE-TA a certificate of the chain sent (or a full "2 0 0"
        // record) as the only anchor, the name checked; PKIX-TA and PKIX-EE
        // beside the roots' check. insecure_skip_verify skips none of it;
        // empty: no DANE
        vector<net::dns::tlsa> dane;
        // A listener's (tls::listen, dtls::listen): handshakes in progress at
        // once, OpenSSH's MaxStartups as a hard limit. tls: a connection past
        // them closed at once, nothing read or sent, a place held until the
        // connection is in accept's queue; dtls: a hello whose cookie checked
        // dropped unanswered, a place held to the handshake's end; zero: none
        uint32_t max_handshakes = 1000;
        // A listener's: the same of one peer address (without its port, an
        // IPv4-mapped address as its IPv4 one; a connection without an IP
        // address counts in none), checked after max_handshakes; clients
        // behind one NAT or balancer share an address. Not caught: a peer
        // with many addresses (an IPv6 /64) gets a share per address, and
        // only max_handshakes bounds them all; zero: none
        uint32_t max_handshakes_per_address = 100;
        // A server's: identity_for's exception, the handshake then ended as
        // for no identity (an internal_error alert), and an identity_for
        // still running at identity_for_timeout, the handshake then ended
        // with ETIMEDOUT (the choice's task runs on to its end, unserved); a line
        // on stderr by default
        function<void(const string&)> on_error;
        // A server's: how long identity_for's choice may take, from its
        // start; handshake_timeout does not run meanwhile, so it bounds the
        // peer's own part alone. Past it the handshake ends with ETIMEDOUT
        // while the choice runs on, holding under a listener its place
        // against max_handshakes and the address's share until it ends;
        // server() and async_server() return when it has ended; none:
        // handshake_timeout
        optional<duration> identity_for_timeout;
    };

    // What the handshake settled
    struct state {
        tls::version version = version::tls13;
        tls::cipher cipher = cipher::aes_128_gcm_sha256;
        tls::group group = group::x25519;
        string server_name;
        string alpn;                                            // empty: none
        crypto::x509::chain peer_certificates;                  // the leaf first, as sent (a client's: empty without mTLS)
        bool resumed = false;                                   // a session resumed, no certificate exchanged
        optional<crypto::x509::revocation_status> revocation;   // the peer's chain's as checked; none: not checked
        tls::revocation_source revocation_source = revocation_source::none;   // where the leaf's came from
        bool ech_accepted = false;                              // the hello answered was the encrypted ClientHelloInner (RFC 9849)
        optional<net::dns::tlsa> dane;                          // the TLSA record the chain matched; none: DANE not used
    };

    namespace detail {
        SGCL_API expected<net::connection, io::error> block_client(const net::connection& transport, const config& given, time_point deadline);

        SGCL_API async::task<expected<net::connection, io::error>> co_client(net::connection transport, config c, time_point deadline) noexcept;

        SGCL_API async::task<expected<net::connection, io::error>> co_connect(string address, config c) noexcept;
    }

    // A new TCP connection to "host:port" and the handshake over it, both
    // within config::handshake_timeout
    // `connect(...)` on this thread, `co_await async_connect(...)` in a task
    SGCL_API expected<net::connection, io::error> connect(const string& address, const config& c = {});

    SGCL_API async::task<expected<net::connection, io::error>> async_connect(string address, config c = {}) noexcept;

    // The client's handshake over a connection there is (the transport's
    // deadlines are replaced by the handshake's and then removed); the
    // transport is closed when it fails. An empty transport throws the
    // connection's std::logic_error at the call (DESIGN 782)
    // `client(...)` on this thread, `co_await async_client(...)` in a task
    SGCL_API expected<net::connection, io::error> client(const net::connection& transport, const config& c);

    SGCL_INLINE_HOT async::task<expected<net::connection, io::error>> async_client(net::connection transport, config c) {
        io::detail::check_empty(transport);   // before the task
        const time_point deadline = sgcl::clock::now() + c.handshake_timeout;
        return detail::co_client(std::move(transport), std::move(c), deadline);
    }

    // --- the server ----------------------------------------------------------

    namespace detail {
        SGCL_API optional<io::error> check_server(const config& c) noexcept;

        SGCL_API expected<net::listener, io::error> make_listener(const net::listener& inner, const config& c);
    }

    // A TCP listener whose accept() gives connections whose handshake is
    // done: each handshake runs in a task of its own, bounded by
    // config::handshake_timeout (identity_for's choice by
    // identity_for_timeout), and one that fails is dropped
    // `listen(...)` on this thread, `co_await async_listen(...)` in a task
    SGCL_INLINE_HOT expected<net::listener, io::error> listen(string_view address, const config& c) {
        if (auto e = detail::check_server(c)) {
            return unexpected(*e);
        }
        auto l = net::tcp::listen(address);
        if (!l) {
            return unexpected(l.error());
        }
        return detail::make_listener(*l, c);
    }

    // The same over a listener of the program's (one that reads the PROXY
    // protocol's header first, proxy_protocol.h, or a unix one): the
    // handshakes run over its connections; closing it closes the one
    // inside. An empty one throws std::logic_error at the call
    SGCL_INLINE_HOT expected<net::listener, io::error> listen(const net::listener& inner, const config& c) {
        io::detail::held(inner, "net::listener");   // an empty listener: its logic_error at the call, before the config's checks (DESIGN 1100)
        if (auto e = detail::check_server(c)) {
            return unexpected(*e);
        }
        return detail::make_listener(inner, c);
    }

    SGCL_API async::task<expected<net::listener, io::error>> async_listen(string address, config c) noexcept;



    // The server's handshake over a connection there is (one accepted);
    // the transport is closed when it fails. An empty transport throws the
    // connection's std::logic_error at the call (DESIGN 782)
    // `server(...)` on this thread, `co_await async_server(...)` in a task
    SGCL_API expected<net::connection, io::error> server(const net::connection& transport, const config& c);

    SGCL_API async::task<expected<net::connection, io::error>> async_server(net::connection transport, config c);

    // Keying material of a TLS connection (RFC 8446 §7.5; RFC 5705 for
    // TLS 1.2, the context's length before it, an empty context none, as
    // Go's nil), Go's
    // ConnectionState.ExportKeyingMaterial: `length` bytes for the label
    // and the context, the same at both ends. EINVAL for a connection
    // without TLS and for an argument outside the exporters' one rule, TLS
    // and DTLS, either version: a label of more than 249 bytes or holding a
    // NUL (refused, never cut at it), a length of 0 or past 255 times the
    // negotiated suite's hash length (8160 under SHA-256, 12240 under
    // SHA-384), a context past 65535 bytes; the connection stays as it was;
    // io::errc::closed once the connection's work has ended (closed, failed
    // either way), when the exporter's secret is zeroed. The material is a
    // secret (a key of the protocol above, RULES 3.17): a secret_bytes,
    // zeroed when it goes
    SGCL_API expected<crypto::secret_bytes, io::error> export_keying_material(const net::connection& c, string_view label, span<const byte> context, size_t length);

    namespace detail {
        // The DER of the certificate the server of the connection sent: the
        // peer's on a client, its own on a server; empty without one
        SGCL_API vector<byte> server_leaf_der(const net::connection& c);
    }

    // What the handshake of a TLS connection settled; nullopt for a
    // connection without TLS
    SGCL_API optional<state> state_of(const net::connection& c) noexcept;
}

// DNS over TLS for net::dns, the resolver's transport of a "tls://" server
// (src/net/detail/dns_tls.cpp): installed into the resolver's hooks as
// this header is included, so that dns.h itself needs no TLS. The pointer
// below, kept in every object that includes this header, links that source
// in; there the transport is a constant of the link, in place before any
// static initializer of the program runs, with no initializer of its own.
// (As an inline variable with an initializer, every object of the library
// that includes the header ran one at start, each on a page of code of its
// own: bench_net 54 initializers, +0.44 MB resident; regress-modules 3)
namespace sgcl::inline v1::net::detail {
    SGCL_API bool install_dns_tls() noexcept;

#if defined(SGCL_WEAK_OVERRIDE)
    SGCL_API extern const bool dns_tls_installed;

    [[gnu::used]] inline const bool* const dns_tls_link = &dns_tls_installed;
#else
    inline const bool dns_tls_installed = install_dns_tls();
#endif
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::tls::identity) == 8);
    static_assert(alignof(sgcl::net::tls::identity) == 8);
    static_assert(sizeof(sgcl::net::tls::ech_key) == 8);
    static_assert(alignof(sgcl::net::tls::ech_key) == 8);
    static_assert(sizeof(sgcl::net::tls::ech_key::options) == 40);
    static_assert(alignof(sgcl::net::tls::ech_key::options) == 8);
    static_assert(sizeof(sgcl::net::tls::session_cache) == 8);
    static_assert(alignof(sgcl::net::tls::session_cache) == 8);
    static_assert(sizeof(sgcl::net::tls::ticket_keys) == 8);
    static_assert(alignof(sgcl::net::tls::ticket_keys) == 8);
    static_assert(sizeof(sgcl::net::tls::revocation_cache) == 8);
    static_assert(alignof(sgcl::net::tls::revocation_cache) == 8);
    static_assert(sizeof(sgcl::net::tls::client_hello) == 32);
    static_assert(alignof(sgcl::net::tls::client_hello) == 8);
    static_assert(sizeof(sgcl::net::tls::config) == 552);
    static_assert(alignof(sgcl::net::tls::config) == 8);
    static_assert(sizeof(sgcl::net::tls::state) == 96);
    static_assert(alignof(sgcl::net::tls::state) == 8);
}
#endif
// ABI layout end
