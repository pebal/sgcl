//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/hpke.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/time/datetime.h>
#include <src/net/tls/detail/ech.h>
#include <src/net/tls/detail/handshake.h>
#include <sgcl/core/detail/bytes.h>
#include <src/net/tls/detail/key_share.h>
#include <src/net/tls/detail/messages.h>
#include <src/net/tls/detail/record.h>
#include <src/net/tls/detail/schedule.h>
#include <src/net/tls/detail/session.h>
#include <src/net/tls/detail/signature.h>
#include <src/net/tls/detail/types.h>

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string_view>
#include <utility>
#include <vector>

// The server's side of the TLS 1.3 handshake (RFC 8446 §2, §4) in the shape
// of the client's (handshake.h): no input or output of its own, feed() takes
// each whole handshake message the assembler gives and answers with a Step,
// the actions the connection carries out in their order.
//
// What it chooses, from the first ClientHello:
//   - the cipher suite: the first of the server's list the client offers;
//   - the group: the first of the server's list the client supports and has
//     sent a share of; else the first of the server's list the client
//     supports, asked for with a HelloRetryRequest (one at most, §4.1.4);
//     none in common is handshake_failure;
//   - the identity: the first whose certificate is for the server name the
//     client sent (SNI), else the first; of it, the first signature scheme
//     of its key the client offers (signature_algorithms); none is
//     handshake_failure;
//   - the protocol (RFC 7301): the first of the server's list the client
//     offers; the client offering some and none of them in common is
//     no_application_protocol; a server with no list answers none.
//   - a client certificate (§4.3.2, §4.4.2): asked for when the settings
//     say so (CertificateRequest with signature_algorithms and the
//     subjects of the client roots as certificate_authorities), its chain
//     verified against those roots for client authentication, its
//     CertificateVerify checked; none sent where one is required is
//     certificate_required;
//   - resumption (§2.2, §4.2.11, psk_dhe_ke only): the first identity of
//     the client's pre_shared_key that is a ticket of the server's keys,
//     opens, is of a suite of the hash chosen, within its lifetime, and
//     carries a client chain where one is required, is taken once its
//     binder verifies (a binder that does not is decrypt_error); anything
//     else is a full handshake. A resumed handshake sends no certificate
//     and asks for none. After the client's Finished, one NewSessionTicket
//     when tickets are on and the client's psk_key_exchange_modes lists
//     psk_dhe_ke (§4.6.1, §4.2.9: no ticket a client cannot use).
// No 0-RTT: early data refused, the client's skipped (skip_early_data;
// after a HelloRetryRequest, its application_data records until the second
// ClientHello). At a server with ECH keys, an encrypted_client_hello that
// does not read is decode_error, one of an unknown type illegal_parameter
// (RFC 9849 §7). A
// client that sent a session id is answered in compatibility mode: the id
// echoed, a change_cipher_spec after the ServerHello or the
// HelloRetryRequest, whichever goes first (§D.4).
//
// TLS 1.2 (RFC 5246, when the settings take it: `tls12`), the restricted
// profile of NIST SP 800-52r2 for a client without 1.3: a first ClientHello
// whose supported_versions lacks 1.3 and holds 1.2, or without
// supported_versions and of legacy_version 0x0303 or above. ECDHE alone
// (X25519, P-256, P-384, P-521; RFC 8422), the AEAD suites alone (AES-GCM,
// ChaCha20-Poly1305), the extended master secret required (RFC 7627 §5.2:
// handshake_failure without it), no renegotiation (RFC 5746: an empty
// renegotiation_info answered to its extension or its SCSV, a ClientHello
// after the handshake answered with no_renegotiation and the connection
// ended), signature_algorithms required (RFC 9155: no SHA-1 default),
// TLS_FALLBACK_SCSV checked (RFC 7507), the downgrade sentinel of RFC 8446
// §4.1.3 in the random of every ServerHello of 1.2 (the server takes 1.3).
// The suite and the identity are chosen together: the first suite of the
// server's list the client offers with an identity of its kind (RSA for
// ECDHE_RSA, ECDSA or Ed25519 for ECDHE_ECDSA, an ECDSA leaf's curve among
// the client's groups) and a scheme of that identity the client takes (an
// RSA key: PSS, then PKCS #1 v1.5), the identities for the client's SNI
// first; the curve the first of the server's groups the client supports.
// Full handshake: ServerHello, Certificate, [CertificateStatus],
// ServerKeyExchange, [CertificateRequest], ServerHelloDone; the client's
// [Certificate], ClientKeyExchange, [CertificateVerify over every message
// before it], change_cipher_spec (change_cipher_spec(): its keys installed
// for reading), Finished; then the server's [NewSessionTicket],
// change_cipher_spec and Finished, in the step that establishes.
// Resumption by the server's tickets alone (RFC 5077, no session cache): a
// ticket of the 1.2 content (TicketVersion12) with a session id beside it,
// of a suite offered, the same SNI and trust, within its lifetime, answered
// by the abbreviated handshake (§7.3: ServerHello echoing the session id,
// change_cipher_spec, Finished; then the client's), no new ticket.
//
// The secrets (the key schedule, the transcript, the random, the cookie,
// the 1.2 key exchange's private key, master secret and key block, the
// secrets the step carries) are in an unmanaged block of the machine's
// own, zeroed stage by stage and when it goes; the identities' private keys
// are not the machine's (it signs through each identity's signer). The
// settings and the result hold managed values (strings, certificates):
// the machine lives in a frame or in a managed object.
namespace sgcl::inline v1::net::tls::detail {
    // What the server offers and accepts: the lists are the codes on the
    // wire, the server's preference first (tls::config makes them, T6)
    // A key of ECH's (RFC 9849) as the server opens with it: the ECHConfig,
    // its id, KEM and suites, the HPKE private key (held by tls::ech_key's
    // state, which the connection keeps)
    struct EchKeyState;   // src/net/tls_state.h: a tls::ech_key's state

    struct EchServerKey {
        std::vector<byte> config;
        uint8_t id = 0;
        uint16_t kem = 0;
        std::vector<uint32_t> suites;     // kdf << 16 | aead
        const crypto::hpke::private_key* key = nullptr;
        // the tls::ech_key's state the key lies in (its gate), which the
        // listener keeps: every opening is a use of it (ech_setup); null
        // for a key of a test or a fuzzer, read directly
        const EchKeyState* owner = nullptr;
    };

    // The HPKE context of a hello sealed to the key, into out: under a use
    // of its owner's gate when it has one (tls.cpp); closed when the
    // ech_key's close() came first, failed when the context is not set up
    enum class EchSetup : uint8_t { made, failed, closed };

    SGCL_API EchSetup ech_setup(const EchServerKey& k, span<const byte> enc, const crypto::hpke::suite& suite, span<const byte> info,
                                optional<crypto::hpke::recipient>& out) noexcept;

    // What a listener's check says of a hello's cookie: taken (one it made
    // for that peer, recently, and the hello let in); invalid (not one it
    // made for that peer, or an old one: RFC 6347 §4.2.1 answers it as a
    // hello without a cookie, RFC 9147 §5.1 with an illegal_parameter
    // alert); refused (a valid cookie the listener will not serve now: past
    // its caps, or a copy of the cookie of the address's association or of
    // an older one; dropped, nothing sent, the client sends its hello again)
    enum class CookieCheck : uint8_t { taken, invalid, refused };

    // DTLS's stateless cookies (RFC 6347 §4.2.1, RFC 9147 §5.1), the
    // listener's: made over what the server needs back from a second hello
    // (`info`, at most 64 bytes) and the peer the context names; checked to
    // be one the listener made for that peer, recently
    struct DtlsCookies {
        size_t (*make)(void* context, const uint8_t* info, size_t n, uint8_t* out) = nullptr;   // at most 255 bytes; 0: none
        CookieCheck (*check)(void* context, const uint8_t* cookie, size_t n, uint8_t* info, size_t& info_size) = nullptr;
        void* context = nullptr;
    };

    struct ServerSettings {
        vector<ServerIdentity> identities;
        vector<uint16_t> ciphers = {0x1301, 0x1302, 0x1303};
        vector<uint16_t> groups = {0x11EC, 0x001D, 0x0017, 0x0018};
        vector<string> alpn;
        uint16_t record_size_limit = 0;                  // RFC 8449, answered when the client sent one; 0: not
        vector<uint16_t> advertised_groups;              // supported_groups in EncryptedExtensions (§4.2.7); empty: not sent
        std::vector<byte> retry_cookie;                  // a cookie in the HelloRetryRequest (§4.2.2), for the tests of RFC 8448 §5
        size_t early_data_limit = 1 << 18;               // the bytes of refused early data skipped at most (§4.2.10)
        uint8_t client_auth = 0;                         // a client certificate: 0 not asked for, 1 asked for, 2 required
        optional<crypto::x509::certificate_pool> client_roots;   // what a client's chain must lead to; nullopt: the system's
        TicketKeys* tickets = nullptr;                   // tickets issued and taken; null: neither
        uint8_t trust[TicketTrustSize] = {};             // what a client is trusted under (tls.h: client_roots, client_auth,
                                                         // revocation), in each ticket: one of another trust is not resumed
        uint32_t ticket_lifetime = 86400;                // seconds, at most 604800
        std::vector<EchServerKey> ech_keys;              // RFC 9849: what a ClientHelloOuter is opened with; empty: no ECH
        std::vector<byte> ech_retry_configs;             // the ECHConfigList sent when ECH is rejected; empty: none
        KeyLog key_log;                                  // the secrets in the NSS key log's lines; empty: none
        bool tls12 = false;                              // TLS 1.2 taken (its suites of `ciphers`), from a client without 1.3
        bool tls13 = true;                               // TLS 1.3 taken (DTLS: a listener of 1.2 alone has it off)
        bool dtls = false;                               // DTLS: the hello's cookie field and versions, the cookies, 1.2's
                                                         // transcript of the DTLS headers; the labels' prefix is the caller's
        vector<uint16_t> srtp_profiles;                  // use_srtp (RFC 5764): the profiles taken, the server's preference first
        DtlsCookies cookies;                             // DTLS: every first hello answered with a cookie (stateless); none: no cookie
    };

    // What settings hold in plain memory given back (DESIGN 1423): the
    // identities' chains, the ECH keys and retry configs, the retry cookie.
    // The rest (the lists, the roots) is managed. For a copy nothing reads
    // any more: a machine past its handshake, a handshake's setup once the
    // machine has its own
    inline void let_go_plain(ServerSettings& s) noexcept {
        s.identities.clear();
        std::vector<byte>().swap(s.retry_cookie);
        std::vector<EchServerKey>().swap(s.ech_keys);
        std::vector<byte>().swap(s.ech_retry_configs);
    }

    // The identities of a client's pre_shared_key tried at most (§4.2.11)
    inline constexpr size_t MaxPskIdentities = 5;

    // The schemes a CertificateRequest takes (§4.2.3): CertificateVerify's,
    // and PKCS #1 v1.5 for the certificates of the chain
    inline constexpr uint16_t RequestSchemes[] = {0x0403, 0x0804, 0x0503, 0x0805, 0x0603, 0x0806, 0x0807, 0x0808, 0x0401, 0x0501, 0x0601};

    // What the handshake settled
    struct ServerResult {
        Cipher cipher = Cipher::aes_128_gcm_sha256;
        Group group = Group::x25519;
        string alpn;                                     // empty: none
        string server_name;                              // the client's SNI, empty: none
        size_t identity = 0;                             // the index of the identity chosen
        uint16_t scheme = 0;                             // CertificateVerify's
        bool retried = false;                            // a HelloRetryRequest went
        bool early_data_refused = false;                 // the client offered 0-RTT
        bool resumed = false;                            // a session of a ticket taken
        crypto::x509::chain peer_certificates;           // the client's, the leaf first (mTLS; a resumed session's from its ticket)
        crypto::x509::chain verified_chain;              // the client's chain as verification built it, the leaf to a root
        bool staple_sent = false;                        // an OCSP response stapled to the leaf (the client asked, the identity had one)
        bool ech_accepted = false;                       // the ClientHelloInner was decrypted and answered (RFC 9849)
        uint16_t srtp_profile = 0;                       // use_srtp's profile chosen (RFC 5764); 0: none
        uint16_t version = Tls13;                        // the version negotiated: Tls12 for a client of 1.2 (the group then the
                                                         // curve of the key exchange, a resumed session's of its full handshake)
    };

    class ServerHandshake {
    public:
        SGCL_INLINE_HOT ServerHandshake(const ServerSettings& settings, const Entropy& entropy = Entropy(), const Clock& clock = Clock()) noexcept
        : _settings(settings), _entropy(entropy), _clock(clock), _s(std::make_unique<Secrets>()) {
        }

        ServerHandshake(const ServerHandshake&) = delete;
        ServerHandshake& operator=(const ServerHandshake&) = delete;

        // A whole handshake message from the client (header included); not
        // noexcept: a client's chain verified against the system's roots
        // (client_roots nullopt) reads them through io::read_file. An RSA
        // signature that does not verify under its own public key ends the
        // handshake with internal_error (sign, signature.h; DESIGN 1151)
        SGCL_INLINE_HOT const Step& feed(const Bytes& message) {
            _step.clear();
            if (_state == State::failed) {
                return _step;
            }
            auto r = _feed(message);
            if (!r) {
                return _fail(r.error());
            }
            return _step;
        }

        // The identities of this connection, chosen once its first
        // ClientHello was seen (tls::config::identity_for), before that
        // hello is fed
        SGCL_INLINE_HOT void set_identities(vector<ServerIdentity> identities) noexcept {
            _settings.identities = std::move(identities);
        }

        // The ClientHello the handshake answers, of the first one received:
        // its ClientHelloInner when it carries ECH's outer extension and one
        // of the keys opens it (RFC 9849 §7.1), else the hello itself; for
        // the choice of the identity (tls::config::identity_for) before the
        // hello is fed. The decryption is made once
        Bytes hello_answered(const Bytes& message) noexcept {
            if (_state != State::wait_client_hello) {
                return message;
            }
            if (!_ech_tried) {
                _ech_tried = true;
                auto r = _ech_open_first(message);
                if (!r) {
                    _ech_error = r.error();
                }
            }
            return _ech == 1 ? bytes_of(_s->inner_hello.data(), _s->inner_hello.size()) : message;
        }

        // A change_cipher_spec record from the client: TLS 1.2's after its
        // ClientKeyExchange (and CertificateVerify), or after the server's
        // Finished in an abbreviated handshake, the client's keys installed
        // for reading (install_read, `tls12`); in TLS 1.3 compatibility
        // mode's, nothing; anywhere else in 1.2, unexpected_message
        SGCL_API const Step& change_cipher_spec() noexcept;

        // An alert record from the client: the handshake is over
        SGCL_INLINE_HOT void on_record_alert(const Alert& a) noexcept {
            _peer_alert = a;
            _state = State::failed;
            _wipe();
        }

        SGCL_INLINE_HOT bool established() const noexcept {
            return _state == State::connected;
        }

        SGCL_INLINE_HOT bool failed() const noexcept {
            return _state == State::failed;
        }

        SGCL_INLINE_HOT const ServerResult& result() const noexcept {
            return _result;
        }

        // Keying material of the connection (RFC 8446 §7.5; RFC 5705 for
        // 1.2): unavailable before the keys are (export_keying)
        SGCL_API ExportAnswer export_keying_material(string_view label, span<const byte> context, span<byte> out) const noexcept;

        // The end of the connection's work (closed, a failure either way):
        // the exporter's secret zeroed; export_keying_material is false
        // from then on
        void wipe_exporter() noexcept {
            _exporter.wipe();
            _exportable = false;
        }

        // A handshake given up by its driver (the transport failed or timed
        // out, its connection dropped): the handshake's secrets zeroed now,
        // as the machine's own end does (_wipe); nothing after the
        // handshake's end, where they are gone already
        void abandon() noexcept {
            _wipe();
        }

        // The DER of the certificate this server sent, its leaf; null before it chose one
        SGCL_API const std::vector<byte>* local_leaf() const noexcept;

        SGCL_INLINE_HOT const optional<Alert>& peer_alert() const noexcept {
            return _peer_alert;
        }

        // Why the client's chain did not verify, when that ended the
        // handshake (reason::none otherwise)
        SGCL_INLINE_HOT crypto::x509::reason verify_reason() const noexcept {
            return _verify_reason;
        }

        // DTLS: the message_seq of the message fed next (DTLS 1.2's
        // transcript holds it); the server's own begin at its ClientHello's
        SGCL_INLINE_HOT void set_dtls_seq(uint16_t seq) noexcept {
            _dtls_in_seq = seq;
        }

        // The step's buffers given back, once the caller is done with it
        // (after the handshake: the last step of it, each one after it)
        SGCL_INLINE_HOT void release_step() noexcept {
            _step.release();
        }

        // The plain memory the machine keeps past its handshake given back,
        // once nothing of it but its result and the verification's reason
        // is read (DESIGN 1423): the identities' chains and the ECH keys its
        // settings copied, the retry cookie. DTLS's engine at the end of an
        // association's work and of a hello it answered statelessly
        // (wipe(), after abandon() and release_step()), and a TLS handshake
        // that gave its choice up at identity_for_timeout outside a listener
        // (TlsImpl::_co_choose); a TLS machine is otherwise destroyed as the
        // handshake returns
        void let_go_settings() noexcept {
            let_go_plain(_settings);
        }

        // DTLS: the last step answered a hello without its cookie with a
        // HelloVerifyRequest or a HelloRetryRequest made statelessly — sent,
        // and the machine dropped: nothing of the peer is kept (§4.2.1)
        SGCL_INLINE_HOT bool stateless() const noexcept {
            return _stateless;
        }

        // DTLS 1.3: the failure of a first hello is answered with its alert
        // in the clear, statelessly (RFC 9147 §5.1: an invalid cookie, the
        // illegal_parameter alert); every other failure of a first hello is
        // dropped, nothing sent (its peer has not proved its address)
        SGCL_INLINE_HOT bool alert_answered() const noexcept {
            return _alert_answered;
        }

        // Whether a change_cipher_spec is the next thing taken (TLS 1.2)
        SGCL_INLINE_HOT bool expects_ccs() const noexcept {
            return _state == State::wait12_ccs || _state == State::wait12_resumed_ccs;
        }

    private:
        enum class State : uint8_t {
            wait_client_hello,
            wait_second_hello,
            wait_certificate,
            wait_certificate_verify,
            wait_finished,
            connected,
            failed,
            // TLS 1.2
            wait12_certificate,              // the client's Certificate (a CertificateRequest sent)
            wait12_key_exchange,             // its ClientKeyExchange
            wait12_certificate_verify,       // its CertificateVerify (a chain sent)
            wait12_ccs,                      // its change_cipher_spec
            wait12_finished,                 // its Finished
            wait12_resumed_ccs,              // the abbreviated handshake: the client's change_cipher_spec
            wait12_resumed_finished,         // and its Finished
        };

        struct Secrets {
            optional<Transcript> transcript;
            optional<KeySchedule> schedule;
            uint8_t random[32] = {};
            Secret psk;                  // a ticket's, once taken, until the schedule has it
            // ECH (RFC 9849): the context the inner hellos open under, the
            // inner hello decoded, its random
            optional<crypto::hpke::recipient> ech;
            std::vector<byte> inner_hello;
            uint8_t inner_random[32] = {};
            uint8_t client_random[32] = {};   // the random of the hello answered (the inner one under ECH), for the key log
            // TLS 1.2: the key exchange's private key (from the
            // ServerKeyExchange to the ClientKeyExchange), the master
            // secret, each direction's AEAD key and IV until installed, the
            // messages a client's CertificateVerify signs (kept only when a
            // certificate is asked for)
            ClientShares shares;
            Secret master;
            Secret client_keys, server_keys;
            std::vector<byte> messages;

            SGCL_INLINE_HOT ~Secrets() {
                crypto::detail::secure_zero(random, sizeof random);
                crypto::detail::secure_zero(inner_random, sizeof inner_random);
                crypto::detail::secure_zero(client_random, sizeof client_random);
            }
        };

        ServerSettings _settings;   // plain: the listener's settings, the program's configuration (DESIGN 886)
        Secret _exporter;            // exporter_master once the application keys are, zeroed when the
                                     // connection's work ends (wipe_exporter)
        bool _exportable = false;
        Entropy _entropy;
        Clock _clock;
        // the handshake's own state, from the constructor to the handshake's
        // end (connected or failed), then released: the messages after it
        // need only the step (a connection kept 33 KB of it to its end, 48 KB
        // of the malloc heap with the rounding)
        std::unique_ptr<Secrets> _s;   // plain: the handshake's secrets and transcript, released at the handshake's end (secrets their holder zeroes, RULES 3.17) (DESIGN 886)
        // plain: the actions of the last call, a handful (DESIGN 886)
        Step _step;                  // the actions of the last call
        State _state = State::wait_client_hello;
        Hash _hash = Hash::sha256;
        uint8_t _session_id[32] = {};
        size_t _session_id_size = 0;
        bool _ccs_sent = false;
        bool _status_requested = false;     // the client's status_request (RFC 6066) asked for an OCSP staple
        bool _client_dhe = false;           // the client's psk_key_exchange_modes has psk_dhe_ke: a ticket it can use
        ServerResult _result;
        optional<Alert> _peer_alert;
        uint16_t _psk_identity = 0;
        crypto::x509::reason _verify_reason = crypto::x509::reason::none;
        uint8_t _ech = 0;                   // ECH: 0 none, 1 accepted, 2 offered and rejected (retry_configs sent)
        bool _ech_tried = false;            // the first hello's decryption made
        optional<Alert> _ech_error;         // an encrypted_client_hello that does not read, or an inner hello that decrypted and does not decode
        uint8_t _ech_config = 0;            // the accepted hello's config id and suite, which the second must keep
        uint16_t _ech_kdf = 0;
        uint16_t _ech_aead = 0;
        // TLS 1.2
        bool _tls12 = false;                // the version chosen is 1.2
        bool _reneg12 = false;              // the client signalled secure renegotiation (RFC 5746): renegotiation_info answered
        bool _points12 = false;             // the client sent ec_point_formats: answered
        bool _ticket12 = false;             // a NewSessionTicket follows the client's Finished (its SessionTicket, tickets on)
        bool _keep12 = false;               // the messages kept for the client's CertificateVerify
        bool _client_chain12 = false;       // the client sent a chain: its CertificateVerify follows
        bool _exporter12 = false;           // the exporter is RFC 5705's over _exporter (the master secret) and the randoms
        uint16_t _dtls_in_seq = 0;          // DTLS: the message_seq of the message being fed, and of the next written
        uint16_t _dtls_out_seq = 0;
        bool _stateless = false;            // DTLS: a cookie's request sent, the machine to drop
        bool _alert_answered = false;       // DTLS 1.3: a first hello's invalid cookie, answered with the alert (alert_answered)
        uint8_t _randoms[64] = {};          // client_random ‖ server_random, for the exporter

        static Alert _alert(AlertDescription d, const char* what) noexcept {
            return Alert{d, 0, what};
        }

        expected<void, Alert> _feed(const Bytes& message) {
            auto h = read_handshake(message);
            if (!h) {
                return unexpected(h.error());
            }
            const HandshakeType type = HandshakeType(h->type);
            switch (_state) {
            case State::wait_client_hello: {
                if (type != HandshakeType::client_hello) {
                    break;
                }
                const Bytes answered = hello_answered(message);
                if (_ech_error) {
                    return unexpected(*_ech_error);
                }
                if (_ech == 1) {
                    auto inner = read_handshake(answered);
                    return _client_hello(answered, inner->body, false);
                }
                return _client_hello(message, h->body, false);
            }
            case State::wait_second_hello:
                if (type != HandshakeType::client_hello) {
                    break;
                }
                if (_ech == 1) {
                    // RFC 9849 §7.1.1: the second outer hello opened under the
                    // first's context, enc empty, the same config and suite
                    auto inner = _ech_open_second(message);
                    if (!inner) {
                        return unexpected(inner.error());
                    }
                    auto ih = read_handshake(bytes_of(_s->inner_hello.data(), _s->inner_hello.size()));
                    return _client_hello(bytes_of(_s->inner_hello.data(), _s->inner_hello.size()), ih->body, true);
                }
                return _client_hello(message, h->body, true);
            case State::wait_certificate:
                if (type != HandshakeType::certificate) {
                    break;
                }
                return _client_certificate(message, h->body);
            case State::wait_certificate_verify:
                if (type != HandshakeType::certificate_verify) {
                    break;
                }
                return _client_certificate_verify(message, h->body);
            case State::wait_finished:
                if (type != HandshakeType::finished) {
                    break;   // a Certificate where none was asked for, or a resumed handshake
                }
                return _finished(message, h->body);
            case State::connected:
                return _tls12 ? _after12(type) : _after(type, h->body);
            case State::failed:
                break;
            default:
                return _feed12(type, message, h->body);   // the states of 1.2
            }
            return unexpected(_alert(AlertDescription::unexpected_message, "a handshake message out of order"));
        }

        template<class R>
        static bool _has(const R& list, uint16_t v) noexcept {
            for (uint16_t x : list) {
                if (x == v) {
                    return true;
                }
            }
            return false;
        }

        // --- ECH (RFC 9849 §7) ------------------------------------------------------

        // The outer extension of a hello and where its payload lies in the
        // message; nullopt for a hello without one (or with one of type inner)
        struct EchFound {
            EchOuter outer;
            size_t payload_at = 0;      // in the message
        };

        static expected<optional<EchFound>, Alert> _ech_find(const Bytes& message, const ClientHello& ch) noexcept {
            auto e = ch.extensions.find(EchExtension);
            if (!e) {
                return optional<EchFound>();
            }
            // RFC 9849 §7: an extension that does not read is decode_error,
            // an ECHClientHello.type of neither outer (0) nor inner (1)
            // illegal_parameter; an inner one at this client-facing server
            // (no split mode) is no outer hello, the hello taken as it is
            auto type = ech_type(*e);
            if (!type) {
                return unexpected(Alert{AlertDescription::decode_error, 0, "an empty encrypted_client_hello"});
            }
            if (*type > 1) {
                return unexpected(Alert{AlertDescription::illegal_parameter, 0, "an encrypted_client_hello of an unknown type"});
            }
            if (*type == 1 && e->size() != 1) {
                return unexpected(Alert{AlertDescription::decode_error, 0, "an inner encrypted_client_hello with a body"});   // §5: ECHClientHello of type inner is empty
            }
            if (*type != 0) {
                return optional<EchFound>();
            }
            auto outer = read_ech_outer(*e);
            if (!outer) {
                return unexpected(outer.error());
            }
            EchFound f;
            f.outer = *outer;
            f.payload_at = size_t(e->data() - message.data()) + outer->payload_at;
            return optional<EchFound>(f);
        }

        // The payload opened over the hello's body with the payload zeroed
        // (ClientHelloOuterAAD, §5.2) and decoded into the inner hello
        expected<bool, Alert> _ech_decode(const Bytes& message, const ClientHello& ch, const EchFound& f) {
            std::vector<byte> aad(message.data() + 4, message.data() + message.size());
            crypto::detail::secure_zero(aad.data() + (f.payload_at - 4), f.outer.payload.size());
            auto plain = _s->ech->open(f.outer.payload, bytes_of(aad.data(), aad.size()));
            if (!plain) {
                return false;
            }
            auto inner = decode_inner(plain->as_slice(), ch);
            if (!inner) {
                return unexpected(inner.error());
            }
            _s->inner_hello = std::move(*inner);
            std::memcpy(_s->inner_random, _s->inner_hello.data() + 6, 32);
            return true;
        }

        // The first hello: a key of its config id, a suite it has, the
        // context set up and the payload opened. A hello that does not open
        // is answered as the outer hello, with retry_configs (§7.1); one that
        // opens and does not decode is illegal_parameter
        expected<void, Alert> _ech_open_first(const Bytes& message) {
            if (_settings.ech_keys.empty()) {
                return {};
            }
            auto h = read_handshake(message);
            if (!h) {
                return {};
            }
            auto ch = read_client_hello(h->body);
            if (!ch) {
                return {};
            }
            auto found = _ech_find(message, *ch);
            if (!found) {
                return unexpected(found.error());
            }
            if (!*found) {
                return {};
            }
            const EchFound& f = **found;
            _ech = 2;
            const uint32_t suite = uint32_t(f.outer.kdf) << 16 | f.outer.aead;
            for (const auto& k : _settings.ech_keys) {
                bool has = false;
                for (uint32_t x : k.suites) {
                    has |= x == suite;
                }
                if (k.id != f.outer.config_id || !has || !ech_suite_known(suite)) {
                    continue;
                }
                const auto info = ech_info(k.config);
                const EchSetup set = ech_setup(k, f.outer.enc, crypto::hpke::suite{crypto::hpke::kdf(f.outer.kdf), crypto::hpke::aead(f.outer.aead)},
                                               bytes_of(info.data(), info.size()), _s->ech);
                if (set == EchSetup::closed) {
                    return unexpected(Alert{AlertDescription::internal_error, 0, ClosedEchKeyWhat});
                }
                if (set != EchSetup::made) {
                    continue;
                }
                auto d = _ech_decode(message, *ch, f);
                if (!d) {
                    return unexpected(d.error());
                }
                if (*d) {
                    _ech = 1;
                    _ech_config = f.outer.config_id;
                    _ech_kdf = f.outer.kdf;
                    _ech_aead = f.outer.aead;
                    _result.ech_accepted = true;
                    return {};
                }
                _s->ech.reset();
            }
            return {};
        }

        expected<bool, Alert> _ech_open_second(const Bytes& message) {
            auto fail = [](const char* what) {
                return unexpected(Alert{AlertDescription::decrypt_error, 0, what});
            };
            auto h = read_handshake(message);
            if (!h) {
                return unexpected(h.error());
            }
            auto ch = read_client_hello(h->body);
            if (!ch) {
                return unexpected(ch.error());
            }
            auto found = _ech_find(message, *ch);
            if (!found) {
                return unexpected(found.error());
            }
            if (!*found) {
                return unexpected(Alert{AlertDescription::missing_extension, 0, "a second ClientHello without encrypted_client_hello after ECH was accepted"});
            }
            const EchFound& f = **found;
            if (!f.outer.enc.empty() || f.outer.config_id != _ech_config || f.outer.kdf != _ech_kdf || f.outer.aead != _ech_aead) {
                return unexpected(Alert{AlertDescription::illegal_parameter, 0, "a second ClientHelloOuter with enc, or another config or suite"});
            }
            auto d = _ech_decode(message, *ch, f);
            if (!d) {
                return unexpected(d.error());
            }
            if (!*d) {
                return fail("a second ClientHelloInner that does not open");
            }
            return true;
        }

        // The 8 bytes of a confirmation written into the message at `at`
        // (zeros there now), over the transcript so far (§7.2)
        void _ech_confirm(size_t message_at, size_t at, const char* label, const Transcript& t) noexcept {
            auto& out = _step.out;
            uint8_t confirmation[8];
            ech_confirmation(_hash, confirmation, _s->inner_random, t, bytes_of(out.data() + message_at, out.size() - message_at), label);
            std::memcpy(out.data() + at, confirmation, 8);
        }

        // --- the ClientHello -------------------------------------------------------

        expected<void, Alert> _client_hello(const Bytes& message, const Bytes& body, bool second) {
            auto ch = read_client_hello(body, _settings.dtls);
            if (!ch) {
                return unexpected(ch.error());
            }
            if (!second) {
                _dtls_out_seq = _dtls_in_seq;   // DTLS: the server's messages numbered from its hello's (RFC 6347 §4.2.2)
            }
            const Extensions& x = ch->extensions;
            std::memcpy(_s->client_random, ch->random.data(), 32);   // the last hello read is the one answered
            if (auto v = validate_extensions(HandshakeType::client_hello, false, x, 0); !v) {
                return unexpected(v.error());
            }
            // The version (§4.2.1): 1.3 when supported_versions holds it;
            // else, of a first hello and when the settings take it, 1.2
            // when supported_versions holds 0x0303 or, without the
            // extension, legacy_version is 0x0303 or above (RFC 5246 §E.1);
            // anything else protocol_version. An ECH ClientHelloInner
            // offers 1.3 or is illegal_parameter (RFC 9849 §7.1). Before
            // all of it, of TLS whatever supported_versions says: a
            // legacy_version of 0x0300 (SSL 3.0) or less is protocol_version
            // (RFC 8446 Appendix D.5: "MUST abort the handshake with a
            // protocol_version alert"; below 0x0300 no TLS ever sent)
            if (!_settings.dtls && ch->legacy_version <= 0x0300) {
                return unexpected(Alert{AlertDescription::protocol_version, 4, "ClientHello.legacy_version is 0x0300 or less (RFC 8446 Appendix D.5)"});
            }
            optional<U16List> versions;
            if (auto versions_body = x.find(ExtensionType::supported_versions)) {
                auto v = read_versions_offered(*versions_body);
                if (!v) {
                    return unexpected(v.error());
                }
                versions = *v;
            }
            const uint16_t v13 = _settings.dtls ? Dtls13 : Tls13;
            const uint16_t v12 = _settings.dtls ? Dtls12 : Tls12;
            if (!versions || !versions->contains(v13) || !_settings.tls13) {
                if (_ech == 1) {
                    return unexpected(_alert(AlertDescription::illegal_parameter, "an ECH ClientHelloInner without TLS 1.3 (RFC 9849 §7.1)"));
                }
                // DTLS's versions count down: 1.2 is 0xFEFD, 1.0 0xFEFF
                const bool offers12 = versions ? versions->contains(v12) : _settings.dtls ? ch->legacy_version == Dtls12 : ch->legacy_version >= Tls12;
                if (!second && offers12 && _settings.tls12) {
                    return _client_hello12(message, *ch);
                }
                if (_settings.tls12 && !second) {
                    return unexpected(_alert(AlertDescription::protocol_version, "a client of neither TLS 1.3 nor TLS 1.2"));
                }
                return unexpected(_alert(AlertDescription::protocol_version, versions ? "a client without TLS 1.3" : "a ClientHello of a version before TLS 1.3"));
            }
            // TLS 1.3 (§4.1.2): legacy_version 0x0303 (DTLS 1.3: 0xFEFD, RFC 9147 §5.3), the null compression alone
            if (ch->legacy_version != v12) {
                return unexpected(Alert{AlertDescription::illegal_parameter, 4, "ClientHello.legacy_version is not 0x0303 (DTLS: 0xFEFD)"});
            }
            if (!ch->null_compression_alone()) {
                return unexpected(Alert{AlertDescription::illegal_parameter, ch->compression_at, "compression methods other than null alone"});
            }
            auto groups_body = x.find(ExtensionType::supported_groups);
            auto shares_body = x.find(ExtensionType::key_share);
            auto schemes_body = x.find(ExtensionType::signature_algorithms);
            if (!groups_body || !shares_body) {
                return unexpected(_alert(AlertDescription::missing_extension, "a ClientHello without supported_groups or key_share (psk_dhe_ke alone is taken)"));
            }
            if (x.has(ExtensionType::pre_shared_key) && !x.has(ExtensionType::psk_key_exchange_modes)) {
                return unexpected(_alert(AlertDescription::missing_extension, "pre_shared_key without psk_key_exchange_modes (§4.2.9)"));
            }
            // §4.2.9: no NewSessionTicket the client's modes cannot use (the
            // server resumes psk_dhe_ke alone), as Go: a ticket to a client
            // that listed no psk_dhe_ke sealed and sent for nothing
            _client_dhe = false;
            if (auto m = x.find(ExtensionType::psk_key_exchange_modes)) {
                auto modes = read_psk_modes(*m);
                if (!modes) {
                    return unexpected(modes.error());
                }
                for (auto mode : *modes) {
                    _client_dhe |= uint8_t(mode) == 1;
                }
            }
            if (!schemes_body) {
                return unexpected(_alert(AlertDescription::missing_extension, "a ClientHello without signature_algorithms"));
            }
            auto groups = read_groups(*groups_body);
            if (!groups) {
                return unexpected(groups.error());
            }
            auto shares = read_key_shares(*shares_body);
            if (!shares) {
                return unexpected(shares.error());
            }
            auto schemes = read_signature_schemes(*schemes_body);
            if (!schemes) {
                return unexpected(schemes.error());
            }
            for (auto s : *shares) {   // §4.2.8: a share of a group not in supported_groups
                if (!groups->contains(s.group)) {
                    return unexpected(_alert(AlertDescription::illegal_parameter, "a key share of a group not in supported_groups"));
                }
            }
            if (second) {
                return _second_hello(message, *ch, *shares);
            }
            if (auto st = x.find(ExtensionType::status_request)) {
                auto ocsp = read_status_request(*st);
                if (!ocsp) {
                    return unexpected(ocsp.error());
                }
                _status_requested = *ocsp;
            }
            if (ch->session_id.size()) {
                sgcl::detail::copy_bytes(_session_id, ch->session_id.data(), ch->session_id.size());
                _session_id_size = ch->session_id.size();
            }
            // the cipher suite
            optional<uint16_t> cipher;
            for (uint16_t c : _settings.ciphers) {
                if (known(Cipher(c)) && ch->cipher_suites.contains(c)) {
                    cipher = c;
                    break;
                }
            }
            if (!cipher) {
                return unexpected(_alert(AlertDescription::handshake_failure, "no cipher suite in common"));
            }
            _result.cipher = Cipher(*cipher);
            _hash = hash_of(_result.cipher);
            // the group: one with a share first, else one to ask for
            optional<uint16_t> group;
            bool shared = false;
            for (uint16_t g : _settings.groups) {
                if (supported(Group(g)) && groups->contains(g) && shares->find(g)) {
                    group = g;
                    shared = true;
                    break;
                }
            }
            if (!group) {
                for (uint16_t g : _settings.groups) {
                    if (supported(Group(g)) && groups->contains(g)) {
                        group = g;
                        break;
                    }
                }
            }
            if (!group) {
                return unexpected(_alert(AlertDescription::handshake_failure, "no group in common"));
            }
            _result.group = Group(*group);
            // DTLS's stateless cookie (RFC 9147 §5.1): a first hello without
            // one answered by a HelloRetryRequest that carries it (the hash of
            // this hello, the suite and the group asked for inside, under
            // the listener's MAC), nothing kept; one with it taken as the
            // second hello of that request, whose transcript the cookie gives
            bool restored = false;
            if (_settings.dtls && _settings.cookies.make && !second) {
                auto c = x.find(ExtensionType::cookie);
                if (!c) {
                    return _stateless_retry(message, shared ? 0 : *group);
                }
                auto r = _restore_retry(*ch, *c, *shares, cipher, group, shared);
                if (!r) {
                    return r;
                }
                restored = true;
            }
            // the identity and its scheme
            string sni;
            if (auto sn = x.find(ExtensionType::server_name)) {
                auto host = read_server_name(*sn);
                if (!host) {
                    return unexpected(host.error());
                }
                sni = string(std::string_view(reinterpret_cast<const char*>(host->data()), host->size()));
            }
            _result.server_name = sni;
            if (auto chosen = _choose_identity(sni, *schemes); !chosen) {
                return unexpected(chosen.error());
            }
            // the protocol
            if (auto p = _choose_alpn(x); !p) {
                return p;
            }
            _client_record_size_limit = 0;
            if (auto l = x.find(ExtensionType::record_size_limit)) {
                auto v = read_record_size_limit(*l);
                if (!v) {
                    return unexpected(v.error());
                }
                _client_record_size_limit = *v;
            }
            // 0-RTT refused: the client's early data skipped (§4.2.10)
            if (x.has(ExtensionType::early_data)) {
                if (auto e = read_empty(*x.find(ExtensionType::early_data)); !e) {
                    return unexpected(e.error());
                }
                _result.early_data_refused = true;
                Action a{Action::Kind::skip_early_data};
                a.size = _settings.early_data_limit;
                _step.actions.push_back(std::move(a));
            }
            if (auto u = x.find(ExtensionType::use_srtp); u && !_settings.srtp_profiles.empty()) {
                if (auto t = _choose_srtp(*u); !t) {
                    return t;
                }
            }
            if (shared) {   // a session for this hello's ServerHello (after a HelloRetryRequest, the second's)
                if (auto p = _try_psk(message, x, restored ? &*_s->transcript : nullptr); !p) {
                    return p;
                }
            }
            if (!restored) {
                _s->transcript.emplace(_hash);
            }
            _t_in(message);
            if (!shared) {
                return _retry();
            }
            return _server_flight(*shares->find(*group));
        }

        // A session of the client's pre_shared_key (§4.2.11): the first
        // identity that is a ticket of the server's keys and holds; its
        // binder checked over `prior` (the transcript before this hello,
        // none for the first) and the hello truncated. Nothing taken is no
        // error: a full handshake
        expected<void, Alert> _try_psk(const Bytes& message, const Extensions& x, const Transcript* prior) {
            auto body = x.find(ExtensionType::pre_shared_key);
            if (!body) {
                return {};
            }
            auto modes = read_psk_modes(*x.find(ExtensionType::psk_key_exchange_modes));
            if (!modes) {
                return unexpected(modes.error());
            }
            auto keys = read_pre_shared_keys(*body);
            if (!keys) {
                return unexpected(keys.error());
            }
            bool dhe = false;
            for (auto m : *modes) {
                dhe |= uint8_t(m) == 1;   // psk_dhe_ke: psk_ke alone is not taken
            }
            if (!_settings.tickets || !dhe) {
                return {};
            }
            const size_t n = hash_size(_hash);
            const time::datetime now = _clock();
            const int64_t now_ms = now.unix_milli();
            std::vector<byte> plain;   // the content opened: unmanaged, zeroed
            auto zero = [&]() noexcept {
                crypto::detail::secure_zero(plain.data(), plain.size());
            };
            // the identities and their binders side by side, the first
            // MaxPskIdentities of them (as Go: the work of a hello bounded)
            Reader identities(keys->identities), binders(keys->binders);
            for (size_t i = 0; i < keys->count && i < MaxPskIdentities; ++i) {
                PskIdentity id;
                Bytes theirs;
                (void)identities.vec16(id.identity, 1, 0xFFFF);   // read once already: cannot fail
                (void)identities.u32(id.obfuscated_age);
                (void)binders.vec8(theirs, 32, 255);
                if (id.identity.size() < TicketKeys::Overhead || id.identity.size() > MaxTicket) {
                    continue;
                }
                zero();
                plain.resize(id.identity.size() - TicketKeys::Overhead);
                auto opened = _settings.tickets->open(id.identity, reinterpret_cast<uint8_t*>(plain.data()));
                if (!opened) {
                    continue;
                }
                auto t = read_ticket_content(bytes_of(plain.data(), *opened));
                if (!t || !known(Cipher(t->cipher)) || hash_of(Cipher(t->cipher)) != _hash || t->psk.size() != n) {
                    continue;   // of a suite of another hash: a full handshake (§4.2.11)
                }
                if (std::memcmp(t->trust.data(), _settings.trust, TicketTrustSize) != 0) {
                    continue;   // made under another trust (a copy of the config with other client_roots, client_auth or revocation)
                }
                if (now_ms < t->issued_ms || now_ms - t->issued_ms > int64_t(t->lifetime) * 1000) {
                    continue;   // past its lifetime
                }
                crypto::x509::chain certificates;
                bool chain_ok = true;
                Reader list(t->certificates);
                while (!list.empty()) {
                    Bytes der;
                    (void)list.vec24(der, 1, 0xFFFFFF);
                    auto c = crypto::x509::certificate::parse(der);
                    if (!c) {
                        chain_ok = false;
                        break;
                    }
                    certificates.push_back(std::move(*c));
                }
                if (!chain_ok || (_settings.client_auth == 2 && certificates.empty())) {
                    continue;   // a session without the client certificate now required
                }
                if (!certificates.empty() && (now < certificates[0].not_before() || now > certificates[0].not_after())) {
                    continue;   // the client's certificate out of its time
                }
                // the binder: one that does not verify ends the handshake (§4.2.11.2)
                Secret psk;
                sgcl::detail::copy_bytes(psk.bytes, t->psk.data(), n);
                psk.size = uint8_t(n);
                zero();
                Transcript tr = prior ? *prior : Transcript(_hash);
                tr.update(bytes_of(message.data(), keys->truncated_size(message)));
                uint8_t h[MaxHashSize], mine[MaxHashSize];
                tr.value_to(h);
                KeySchedule(_hash, psk).binder(mine, bytes_of(h, n));
                const bool ok = theirs.size() == n && crypto::constant_time::equal(bytes_of(mine, n), theirs);
                crypto::detail::secure_zero(mine, sizeof mine);
                if (!ok) {
                    return unexpected(_alert(AlertDescription::decrypt_error, "a PSK binder that does not verify"));
                }
                _s->psk = std::move(psk);
                _psk_identity = uint16_t(i);
                _result.resumed = true;
                _result.peer_certificates = certificates;
                return {};
            }
            zero();
            return {};
        }

        // The protocol (RFC 7301): the first of the server's list the client
        // offers; the client offering some and none of them in common is
        // no_application_protocol; a server with no list answers none
        expected<void, Alert> _choose_alpn(const Extensions& x) noexcept {
            auto p = x.find(ExtensionType::application_layer_protocol_negotiation);
            if (!p) {
                return {};
            }
            auto offered = read_protocols(*p);
            if (!offered) {
                return unexpected(offered.error());
            }
            if (_settings.alpn.empty()) {
                return {};
            }
            for (const string& mine : _settings.alpn) {
                auto v = mine.as_string_view();
                for (auto theirs : *offered) {
                    if (theirs.size() == v.size() && std::memcmp(theirs.data(), v.data(), v.size()) == 0) {
                        _result.alpn = mine;
                        return {};
                    }
                }
            }
            return unexpected(_alert(AlertDescription::no_application_protocol, "no protocol in common (RFC 7301)"));
        }

        expected<void, Alert> _choose_identity(const string& sni, const U16List& offered) noexcept {
            if (_settings.identities.empty()) {
                return unexpected(_alert(AlertDescription::internal_error, "a server without an identity"));
            }
            auto scheme_of = [&](const ServerIdentity& id) noexcept -> uint16_t {
                for (uint16_t s : id.schemes) {
                    if (offered.contains(s)) {
                        return s;
                    }
                }
                return 0;
            };
            // the first identity for the name, of a scheme the client takes; then any of such a scheme
            for (int pass = 0; pass < 2; ++pass) {
                for (size_t i = 0; i < _settings.identities.size(); ++i) {
                    const ServerIdentity& id = _settings.identities[i];
                    if (pass == 0 && (sni.empty() || !id.leaf || !id.leaf->verify_hostname(sni))) {
                        continue;
                    }
                    if (uint16_t s = scheme_of(id)) {
                        _result.identity = i;
                        _result.scheme = s;
                        return {};
                    }
                }
            }
            return unexpected(_alert(AlertDescription::handshake_failure, "no certificate of a signature scheme the client takes"));
        }

        // A HelloRetryRequest for the group chosen (§4.1.4): the first
        // ClientHello becomes message_hash of it in the transcript (§4.4.1)
        expected<void, Alert> _retry() noexcept {
            uint8_t ch1[MaxHashSize];
            _s->transcript->value_to(ch1);
            Transcript fresh(_hash);
            std::vector<byte> m;
            Builder mh(m);
            write_message_hash(mh, bytes_of(ch1, hash_size(_hash)));
            fresh.update(bytes_of(m.data(), m.size()));
            *_s->transcript = std::move(fresh);
            auto& out = _step.out;
            size_t at = out.size();
            Builder w(out);
            write_server_hello(w, bytes_of(HelloRetryRandom, 32), bytes_of(_session_id, _session_id_size), uint16_t(_result.cipher), [&](Builder& w) noexcept {
                {
                    auto e = w.extension(ExtensionType::key_share);
                    write_key_share_retry(w, uint16_t(_result.group));
                }
                if (!_settings.retry_cookie.empty()) {
                    auto e = w.extension(ExtensionType::cookie);
                    write_cookie(w, bytes_of(_settings.retry_cookie.data(), _settings.retry_cookie.size()));
                }
                {
                    auto e = w.extension(ExtensionType::supported_versions);
                    write_version_selected(w, _settings.dtls ? Dtls13 : Tls13);
                }
                if (_ech == 1) {
                    // the HelloRetryRequest's acceptance (§7.2.1), last, zeros for now
                    auto e = w.extension(EchExtension);
                    for (int i = 0; i < 8; ++i) {
                        w.u8(0);
                    }
                }
            }, _settings.dtls ? Dtls12 : Tls12);
            if (_ech == 1) {
                _ech_confirm(at, out.size() - 8, EchHrrAccept, *_s->transcript);
            }
            _t_out(bytes_of(out.data() + at, out.size() - at));
            _push_send(Epoch::initial, at, out.size() - at);
            if (_session_id_size && !_settings.dtls) {
                _push_ccs();
            }
            _result.retried = true;
            _state = State::wait_second_hello;
            return {};
        }

        // The second ClientHello: the share asked for, the suite still
        // offered, the cookie echoed, no early data (§4.1.2)
        expected<void, Alert> _second_hello(const Bytes& message, const ClientHello& ch, const KeyShareList& shares) {
            if (!ch.cipher_suites.contains(uint16_t(_result.cipher))) {
                return unexpected(_alert(AlertDescription::illegal_parameter, "a second ClientHello without the suite chosen"));
            }
            if (ch.session_id.size() != _session_id_size || std::memcmp(ch.session_id.data(), _session_id, _session_id_size) != 0) {
                return unexpected(_alert(AlertDescription::illegal_parameter, "a second ClientHello of another session id"));
            }
            if (ch.extensions.has(ExtensionType::early_data)) {
                return unexpected(_alert(AlertDescription::illegal_parameter, "early data in a second ClientHello"));
            }
            auto share = shares.find(uint16_t(_result.group));
            size_t count = 0;
            for (auto s : shares) {
                (void)s;
                ++count;
            }
            if (!share || count != 1) {
                return unexpected(_alert(AlertDescription::illegal_parameter, "a second ClientHello without the one share asked for"));
            }
            if (!_settings.retry_cookie.empty()) {
                auto c = ch.extensions.find(ExtensionType::cookie);
                auto cookie = c ? read_cookie(*c) : expected<Bytes, Alert>(unexpected(_alert(AlertDescription::illegal_parameter, "no cookie")));
                if (!cookie || cookie->size() != _settings.retry_cookie.size() || std::memcmp(cookie->data(), _settings.retry_cookie.data(), cookie->size()) != 0) {
                    return unexpected(_alert(AlertDescription::illegal_parameter, "a second ClientHello without the cookie sent"));
                }
            }
            if (auto p = _try_psk(message, ch.extensions, &*_s->transcript); !p) {
                return p;
            }
            _t_in(message);
            return _server_flight(*share);
        }

        // The transcript's messages: the client's (DTLS: the message_seq
        // given) and the server's (its own count). DTLS 1.2 hashes them with
        // the DTLS header (_add12); 1.3 as TLS 1.3 does (RFC 9147 §5.2)
        SGCL_INLINE_HOT void _t_in(const Bytes& m) noexcept {
            _s->transcript->update(m);
        }

        SGCL_INLINE_HOT void _t_out(const Bytes& m) noexcept {
            ++_dtls_out_seq;
            _s->transcript->update(m);
        }

        // use_srtp (RFC 5764 §4.1.1): the first of the server's profiles the
        // client offers; none in common is no use_srtp (the handshake goes on
        // without it)
        expected<void, Alert> _choose_srtp(const Bytes& body) noexcept {
            auto u = read_use_srtp(body);
            if (!u) {
                return unexpected(u.error());
            }
            for (uint16_t mine : _settings.srtp_profiles) {
                if (u->profiles.contains(mine)) {
                    _result.srtp_profile = mine;
                    break;
                }
            }
            return {};
        }

        // The HelloRetryRequest of a DTLS 1.3 cookie: the suite chosen, the
        // group asked for (0: none, the client's share taken), the cookie;
        // written alike when it is sent and when a second hello's cookie
        // gives it back for the transcript
        void _write_cookie_retry(std::vector<byte>& out, uint16_t group, const Bytes& cookie, const Bytes& session_id) noexcept {
            Builder w(out);
            write_server_hello(w, bytes_of(HelloRetryRandom, 32), session_id, uint16_t(_result.cipher), [&](Builder& w) noexcept {
                if (group) {
                    auto e = w.extension(ExtensionType::key_share);
                    write_key_share_retry(w, group);
                }
                {
                    auto e = w.extension(ExtensionType::cookie);
                    write_cookie(w, cookie);
                }
                {
                    auto e = w.extension(ExtensionType::supported_versions);
                    write_version_selected(w, Dtls13);
                }
            }, Dtls12);
        }

        // A first hello without a cookie (DTLS 1.3): the HelloRetryRequest
        // with one, the machine to drop
        expected<void, Alert> _stateless_retry(const Bytes& message, uint16_t group) noexcept {
            const size_t n = hash_size(_hash);
            uint8_t info[5 + MaxHashSize];
            info[0] = 13;
            info[1] = uint8_t(uint16_t(_result.cipher) >> 8);
            info[2] = uint8_t(uint16_t(_result.cipher));
            info[3] = uint8_t(group >> 8);
            info[4] = uint8_t(group);
            Transcript t(_hash);
            t.update(message);
            t.value_to(info + 5);
            uint8_t cookie[255];
            const size_t c = _settings.cookies.make(_settings.cookies.context, info, 5 + n, cookie);
            if (c == 0) {
                return unexpected(_alert(AlertDescription::internal_error, "no cookie made"));
            }
            auto& out = _step.out;
            const size_t at = out.size();
            _write_cookie_retry(out, group, bytes_of(cookie, c), bytes_of(_session_id, _session_id_size));
            _push_send(Epoch::initial, at, out.size() - at);
            _stateless = true;
            return {};
        }

        // A hello with a cookie (DTLS 1.3): the cookie the listener's, of a
        // HelloRetryRequest of this suite; the group it asked for shared now;
        // the transcript message_hash(first hello) ‖ HelloRetryRequest
        // (§4.4.1), ready for this hello
        expected<void, Alert> _restore_retry(const ClientHello& ch, const Bytes& cookie_extension, const KeyShareList& shares, const optional<uint16_t>& cipher,
                                             optional<uint16_t>& group, bool& shared) noexcept {
            auto cookie = read_cookie(cookie_extension);
            if (!cookie) {
                return unexpected(cookie.error());
            }
            uint8_t info[64];
            size_t info_size = 0;
            const CookieCheck k = _settings.cookies.check(_settings.cookies.context, reinterpret_cast<const uint8_t*>(cookie->data()), cookie->size(), info, info_size);
            if (k == CookieCheck::refused) {
                return unexpected(_alert(AlertDescription::handshake_failure, "a cookie refused: past the listener's caps, or a copy of an old one"));   // dropped
            }
            // an invalid cookie ends the handshake with illegal_parameter,
            // sent (RFC 9147 §5.1), so that the client starts again without one
            if (k != CookieCheck::taken) {
                _alert_answered = true;
                return unexpected(_alert(AlertDescription::illegal_parameter, "a cookie this listener did not make for this peer, or an old one"));
            }
            const uint16_t c = uint16_t(info[1] << 8 | info[2]);
            const uint16_t g = uint16_t(info[3] << 8 | info[4]);
            if (info_size < 5 || info[0] != 13 || !cipher || c != *cipher || info_size != 5 + hash_size(hash_of(Cipher(c)))) {
                _alert_answered = true;
                return unexpected(_alert(AlertDescription::illegal_parameter, "a cookie of another version or suite"));
            }
            if (g) {
                if (!shares.find(g)) {
                    return unexpected(_alert(AlertDescription::illegal_parameter, "a second ClientHello without the share asked for"));
                }
                group = g;
                _result.group = Group(g);
                shared = true;
            } else if (!shared) {
                return unexpected(_alert(AlertDescription::illegal_parameter, "a second ClientHello without the share of the first"));
            }
            if (ch.extensions.has(ExtensionType::early_data)) {
                return unexpected(_alert(AlertDescription::illegal_parameter, "early data in a second ClientHello"));
            }
            std::vector<byte> m;
            Builder mh(m);
            write_message_hash(mh, bytes_of(info + 5, info_size - 5));
            _s->transcript.emplace(_hash);
            _s->transcript->update(bytes_of(m.data(), m.size()));
            std::vector<byte> hrr;
            _write_cookie_retry(hrr, g, *cookie, ch.session_id);
            _s->transcript->update(bytes_of(hrr.data(), hrr.size()));
            _result.retried = true;
            return {};
        }

        // --- the server's flight ----------------------------------------------------

        expected<void, Alert> _server_flight(const Bytes& client_share) {
            _entropy(_s->random, 32);
            auto share = server_share(_result.group, client_share, _entropy);
            if (!share) {
                return unexpected(share.error());
            }
            const size_t n = hash_size(_hash);
            auto& out = _step.out;
            // ServerHello
            size_t at = out.size();
            Builder w(out);
            write_server_hello(w, bytes_of(_s->random, 32), bytes_of(_session_id, _session_id_size), uint16_t(_result.cipher), [&](Builder& w) noexcept {
                {
                    auto e = w.extension(ExtensionType::key_share);
                    write_key_share_selected(w, KeyShare{uint16_t(_result.group), bytes_of(share->public_share.data(), share->public_share.size())});
                }
                {
                    auto e = w.extension(ExtensionType::supported_versions);
                    write_version_selected(w, _settings.dtls ? Dtls13 : Tls13);
                }
                if (_result.resumed) {
                    auto e = w.extension(ExtensionType::pre_shared_key);
                    write_pre_shared_key_selected(w, _psk_identity);
                }
            }, _settings.dtls ? Dtls12 : Tls12);
            if (_ech == 1) {
                // the acceptance in the last 8 bytes of the random (§7.2)
                crypto::detail::secure_zero(out.data() + at + 4 + 2 + 24, 8);
                _ech_confirm(at, at + 4 + 2 + 24, EchAccept, *_s->transcript);
            }
            _t_out(bytes_of(out.data() + at, out.size() - at));
            _push_send(Epoch::initial, at, out.size() - at);
            if (_session_id_size && !_ccs_sent && !_settings.dtls) {
                _push_ccs();
            }
            uint8_t h[MaxHashSize];
            _s->transcript->value_to(h);
            if (_result.resumed) {
                _s->schedule.emplace(_hash, _s->psk);
                _s->psk.wipe();
            } else {
                _s->schedule.emplace(_hash);
            }
            KeySchedule& k = *_s->schedule;
            k.handshake(share->secret.view(), bytes_of(h, n));
            log_key(_settings.key_log, "CLIENT_HANDSHAKE_TRAFFIC_SECRET", _logged_random(), k.client_handshake_traffic);
            log_key(_settings.key_log, "SERVER_HANDSHAKE_TRAFFIC_SECRET", _logged_random(), k.server_handshake_traffic);
            _push_install(Action::Kind::install_write, Epoch::handshake, k.server_handshake_traffic);
            _push_install(Action::Kind::install_read, Epoch::handshake, k.client_handshake_traffic);
            // EncryptedExtensions, Certificate, CertificateVerify, Finished
            at = out.size();
            write_encrypted_extensions(w, [&](Builder& w) noexcept {
                if (!_settings.advertised_groups.empty()) {
                    auto e = w.extension(ExtensionType::supported_groups);
                    write_groups(w, _settings.advertised_groups);
                }
                if (_client_record_size_limit && _settings.record_size_limit) {
                    auto e = w.extension(ExtensionType::record_size_limit);
                    w.u16(_settings.record_size_limit);
                }
                if (!_result.server_name.empty()) {
                    auto e = w.extension(ExtensionType::server_name);   // empty: the name was used (RFC 6066 §3)
                }
                if (!_result.alpn.empty()) {
                    auto e = w.extension(ExtensionType::application_layer_protocol_negotiation);
                    auto list = w.block16();
                    auto v = _result.alpn.as_string_view();
                    auto one = w.block8();
                    w.bytes(v.data(), v.size());
                }
                if (_ech == 2 && !_settings.ech_retry_configs.empty()) {
                    // retry_configs (RFC 9849 §7.1): the ECHConfigList to try next
                    auto e = w.extension(EchExtension);
                    w.bytes(bytes_of(_settings.ech_retry_configs.data(), _settings.ech_retry_configs.size()));
                }
                if (_result.srtp_profile) {
                    auto e = w.extension(ExtensionType::use_srtp);
                    const uint16_t one[1] = {_result.srtp_profile};
                    write_use_srtp(w, one);
                }
            });
            _t_out(bytes_of(out.data() + at, out.size() - at));
            // a resumed handshake authenticates by the PSK: no certificate
            // either way (§4.3.2)
            if (!_result.resumed) {
                if (_settings.client_auth) {
                    at = out.size();
                    _write_certificate_request(w);
                    _t_out(bytes_of(out.data() + at, out.size() - at));
                }
                const ServerIdentity& id = _settings.identities[_result.identity];
                at = out.size();
                {
                    std::vector<byte> staple;
                    if (_status_requested && id.staple) {
                        staple = id.staple->current(_clock().unix_seconds());
                    }
                    write_certificate(w, Bytes(), id.chain, bytes_of(staple.data(), staple.size()));
                    _result.staple_sent = !staple.empty();
                }
                _t_out(bytes_of(out.data() + at, out.size() - at));
                _s->transcript->value_to(h);
                at = out.size();
                IdentitySign signed_by = IdentitySign::failed;
                {
                    auto content = certificate_verify_content(true, bytes_of(h, n));
                    auto m = w.message(HandshakeType::certificate_verify);
                    w.u16(_result.scheme);
                    auto sig = w.block16();
                    signed_by = identity_sign(id, _result.scheme, content.view(), w);
                }
                if (signed_by != IdentitySign::made) {
                    return unexpected(not_signed(signed_by));
                }
                _t_out(bytes_of(out.data() + at, out.size() - at));
            }
            _s->transcript->value_to(h);
            uint8_t mine[MaxHashSize];
            verify_data(_hash, mine, k.server_handshake_traffic, bytes_of(h, n));
            at = out.size();
            write_finished(w, bytes_of(mine, n));
            crypto::detail::secure_zero(mine, sizeof mine);
            _t_out(bytes_of(out.data() + at, out.size() - at));
            // everything after the ServerHello under the handshake keys, one send
            size_t flight = _step.actions.back().kind == Action::Kind::send ? 0 : 0;
            (void)flight;
            _push_send(Epoch::handshake, _flight_start(), out.size() - _flight_start());
            // the application secrets, from the transcript through the server's Finished
            _s->transcript->value_to(h);
            k.application(bytes_of(h, n));
            log_key(_settings.key_log, "CLIENT_TRAFFIC_SECRET_0", _logged_random(), k.client_application_traffic);
            log_key(_settings.key_log, "SERVER_TRAFFIC_SECRET_0", _logged_random(), k.server_application_traffic);
            log_key(_settings.key_log, "EXPORTER_SECRET", _logged_random(), k.exporter_master);
            std::memcpy(_exporter.bytes, k.exporter_master.bytes, sizeof _exporter.bytes);
            _exporter.size = k.exporter_master.size;
            _exportable = true;
            _push_install(Action::Kind::install_write, Epoch::application, k.server_application_traffic);
            _state = _settings.client_auth && !_result.resumed ? State::wait_certificate : State::wait_finished;
            return {};
        }

        // CertificateRequest (§4.3.2): an empty context, the schemes taken,
        // the subjects of the client roots as certificate_authorities (as
        // many as the extension holds) when the roots are given
        void _write_certificate_request(Builder& w) noexcept {
            write_certificate_request(w, Bytes(), [&](Builder& w) noexcept {
                {
                    auto e = w.extension(ExtensionType::signature_algorithms);
                    write_signature_schemes(w, RequestSchemes);
                }
                if (_settings.client_roots && !_settings.client_roots->empty()) {
                    auto e = w.extension(ExtensionType::certificate_authorities);
                    auto list = w.block16();
                    size_t used = 0;
                    for (const auto& c : _settings.client_roots->certificates()) {
                        auto subject = c.raw_subject();
                        if (subject.empty() || subject.size() > 0xFFFF || used + 2 + subject.size() > 0xFFFF) {
                            continue;
                        }
                        used += 2 + subject.size();
                        auto one = w.block16();
                        w.bytes(subject);
                    }
                }
            });
        }

        // --- the client's certificate ------------------------------------------------

        expected<void, Alert> _client_certificate(const Bytes& message, const Bytes& body) {
            auto c = read_certificate(body);
            if (!c) {
                return unexpected(c.error());
            }
            if (!c->context.empty()) {
                return unexpected(_alert(AlertDescription::illegal_parameter, "the client's Certificate with a context"));
            }
            if (c->count == 0) {
                if (_settings.client_auth == 2) {
                    return unexpected(_alert(AlertDescription::certificate_required, "no client certificate where one is required"));
                }
                _t_in(message);
                _state = State::wait_finished;
                return {};
            }
            crypto::x509::chain chain;
            for (auto entry : *c) {
                if (auto v = validate_extensions(HandshakeType::certificate, false, entry.extensions, 0); !v) {
                    return unexpected(v.error());
                }
                auto cert = crypto::x509::certificate::parse(entry.der);
                if (!cert) {
                    return unexpected(_alert(AlertDescription::bad_certificate, "a client certificate that does not parse"));
                }
                chain.push_back(std::move(*cert));
            }
            if (auto v = _verify_client_chain(chain); !v) {
                return v;
            }
            _t_in(message);
            _state = State::wait_certificate_verify;
            return {};
        }

        // The client's chain (the leaf first, not empty) verified against
        // the client roots for client authentication (either version)
        expected<void, Alert> _verify_client_chain(const crypto::x509::chain& chain) {
            crypto::x509::verify_options o;
            if (_settings.client_roots) {
                o.roots = *_settings.client_roots;
            }
            for (size_t i = 1; i < chain.size(); ++i) {
                o.intermediates.add(chain[i]);
            }
            o.key_usages = {crypto::x509::ext_key_usage::client_auth};
            o.time = _clock();
            auto v = chain[0].verify(o);
            if (!v) {
                _verify_reason = v.error().reason();
                return unexpected(verification_alert(v.error(), false));
            }
            _result.verified_chain = std::move(*v);
            _result.peer_certificates = chain;
            return {};
        }

        expected<void, Alert> _client_certificate_verify(const Bytes& message, const Bytes& body) noexcept {
            auto cv = read_certificate_verify(body);
            if (!cv) {
                return unexpected(cv.error());
            }
            if (!_has(RequestSchemes, cv->scheme)) {
                return unexpected(_alert(AlertDescription::illegal_parameter, "the client's CertificateVerify with a scheme not asked for"));
            }
            const size_t n = hash_size(_hash);
            uint8_t h[MaxHashSize];
            _s->transcript->value_to(h);
            auto content = certificate_verify_content(false, bytes_of(h, n));
            if (auto v = verify(cv->scheme, _result.peer_certificates[0].public_key(), content.view(), cv->signature); !v) {
                return unexpected(v.error());
            }
            _t_in(message);
            _state = State::wait_finished;
            return {};
        }

        // Where the encrypted part of the flight begins in the step's
        // buffer: right after the last send (the ServerHello)
        size_t _flight_start() const noexcept {
            size_t end = 0;
            for (auto& a : _step.actions) {
                if (a.kind == Action::Kind::send) {
                    end = a.offset + a.size;
                }
            }
            return end;
        }

        // --- the client's Finished ------------------------------------------------------

        expected<void, Alert> _finished(const Bytes& message, const Bytes& body) noexcept {
            const size_t n = hash_size(_hash);
            auto f = read_finished(body, n);
            if (!f) {
                return unexpected(f.error());
            }
            uint8_t h[MaxHashSize], expected_data[MaxHashSize];
            _s->transcript->value_to(h);
            verify_data(_hash, expected_data, _s->schedule->client_handshake_traffic, bytes_of(h, n));
            const bool ok = crypto::constant_time::equal(bytes_of(expected_data, n), *f);
            crypto::detail::secure_zero(expected_data, sizeof expected_data);
            if (!ok) {
                return unexpected(_alert(AlertDescription::decrypt_error, "the client's Finished does not verify"));
            }
            _t_in(message);
            _push_install(Action::Kind::install_read, Epoch::application, _s->schedule->client_application_traffic);
            _step.actions.push_back(Action{Action::Kind::established});
            if (_settings.tickets && _client_dhe) {
                _issue_ticket();
            }
            _wipe();
            _state = State::connected;
            return {};
        }

        // One NewSessionTicket (§4.6.1), under the application keys: the
        // PSK of the resumption master secret and the nonce 0, sealed with
        // what the session needs into the ticket; none when the client's
        // chain makes it larger than MaxTicket
        void _issue_ticket() noexcept {
            const size_t n = hash_size(_hash);
            uint8_t h[MaxHashSize];
            _s->transcript->value_to(h);
            Secret master, psk;
            _s->schedule->resumption(master, bytes_of(h, n));
            ZeroingProbe::on_secret(master);
            const uint8_t nonce[1] = {0};
            resumption_psk(_hash, psk, master, bytes_of(nonce, 1));
            master.wipe();
            ZeroingProbe::on_secret(psk);
            uint8_t add[4];
            _entropy(add, 4);
            const uint32_t age_add = uint32_t(add[0]) << 24 | uint32_t(add[1]) << 16 | uint32_t(add[2]) << 8 | add[3];
            const int64_t now_ms = _clock().unix_milli();
            // the PSK's buffer reserved at its exact size, so that it never
            // grows and leaves a piece of the PSK in a freed block
            const size_t size = ticket_content_size(psk.size, _result.peer_certificates);
            if (size + TicketKeys::Overhead > MaxTicket) {
                psk.wipe();
                return;
            }
            std::vector<byte> content;
            content.reserve(size);
            {
                Builder c(content);
                write_ticket_content(c, uint16_t(_result.cipher), now_ms, _settings.ticket_lifetime, age_add, psk, _result.peer_certificates, _settings.trust);
            }
            psk.wipe();
            assert(content.size() == size && content.capacity() >= size);
            std::vector<byte> ticket;
            const bool sealed = _settings.tickets->seal(ticket, bytes_of(content.data(), content.size()), now_ms, int64_t(_settings.ticket_lifetime) * 1000, _entropy);
            crypto::detail::secure_zero(content.data(), content.size());
            if (!sealed) {
                return;   // the ticket keys closed: no ticket (§4.6.1: a server may send none)
            }
            auto& out = _step.out;
            const size_t at = out.size();
            Builder w(out);
            {
                auto m = w.message(HandshakeType::new_session_ticket);
                w.u32(_settings.ticket_lifetime);
                w.u32(age_add);
                {
                    auto b = w.block8();
                    w.bytes(nonce, 1);
                }
                {
                    auto t = w.block16();
                    w.bytes(ticket.data(), ticket.size());
                }
                auto x = w.block16(0xFFFE);
            }
            _push_send(Epoch::application, at, out.size() - at);
        }

        // After the handshake: KeyUpdate answered (§4.6.3); nothing else a
        // client sends then is taken in v1
        expected<void, Alert> _after(HandshakeType type, const Bytes& body) noexcept {
            if (type != HandshakeType::key_update) {
                return unexpected(_alert(AlertDescription::unexpected_message, "a handshake message after the handshake that v1 does not take"));
            }
            auto requested = read_key_update(body);
            if (!requested) {
                return unexpected(requested.error());
            }
            _step.actions.push_back(Action{Action::Kind::update_read, Epoch::application});
            if (*requested) {
                auto& out = _step.out;
                size_t at = out.size();
                Builder w(out);
                write_key_update(w, false);
                _push_send(Epoch::application, at, out.size() - at);
                _step.actions.push_back(Action{Action::Kind::update_write, Epoch::application});
            }
            return {};
        }

        // --- helpers ----------------------------------------------------------------

        uint16_t _client_record_size_limit = 0;

        SGCL_INLINE_HOT void _push_send(Epoch e, size_t offset, size_t size) noexcept {
            Action a{Action::Kind::send, e};
            a.offset = offset;
            a.size = size;
            _step.actions.push_back(std::move(a));
        }

        SGCL_INLINE_HOT void _push_ccs() noexcept {
            _step.actions.push_back(Action{Action::Kind::change_cipher_spec, Epoch::initial});
            _ccs_sent = true;
        }

        // The random of the hello whose transcript the keys are of: the
        // inner one when ECH was accepted
        SGCL_INLINE_HOT const uint8_t* _logged_random() const noexcept {
            return _result.ech_accepted ? _s->inner_random : _s->client_random;
        }

        SGCL_INLINE_HOT void _push_install(Action::Kind kind, Epoch e, const Secret& s) noexcept {
            Action a{kind, e, _result.cipher};
            std::memcpy(a.secret.bytes, s.bytes, sizeof s.bytes);
            a.secret.size = s.size;
            _step.actions.push_back(std::move(a));
        }

        const Step& _fail(const Alert& a) noexcept {
            _step.clear();
            Action x{Action::Kind::alert};
            x.alert = a.description;
            x.what = a.what;
            _step.actions.push_back(std::move(x));
            _state = State::failed;
            _wipe();
            return _step;
        }

        // The handshake's end (connected or failed): the secrets wiped,
        // then the whole of its state let go (the traffic secrets the step
        // carries stay until the next call)
        SGCL_INLINE_HOT void _wipe() noexcept {
            if (!_s) {
                return;   // released already: the handshake ended before
            }
            _s->psk.wipe();
            if (_s->schedule) {
                _s->schedule->finish_handshake();
                _s->schedule.reset();
            }
            _s->transcript.reset();
            if (_tls12) {
                _wipe12();
            }
            ZeroingProbe::on_release(_s.get(), sizeof(Secrets), ZeroingProbe::handshake);
            _s.reset();   // the rest of the handshake's state (each part zeroes its secrets as it goes)
        }

        // --- TLS 1.2 (server_handshake.cpp) -------------------------------------------

        // The first ClientHello of a client of 1.2: the checks of the
        // profile, the choices, a ticket resumed or the full flight
        SGCL_API expected<void, Alert> _client_hello12(const Bytes& message, const ClientHello& ch);

        // A message in a state of 1.2's handshake
        SGCL_API expected<void, Alert> _feed12(HandshakeType type, const Bytes& message, const Bytes& body);

        // After the handshake: a ClientHello is a renegotiation, refused
        // (no_renegotiation, the connection ended), anything else
        // unexpected_message
        SGCL_API expected<void, Alert> _after12(HandshakeType type) noexcept;

        SGCL_API void _wipe12() noexcept;

        bool _takes13() const noexcept;
        expected<bool, Alert> _try_ticket12(const ClientHello& ch, const string& sni);
        expected<void, Alert> _choose12(const ClientHello& ch, const string& sni, const U16List& schemes, const U16List& groups) noexcept;
        uint16_t _scheme12(const ServerIdentity& id, const U16List& offered) const noexcept;
        expected<void, Alert> _server_flight12();
        void _resumed_flight12();
        void _write_certificate_request12(Builder& w) noexcept;
        void _add12(size_t at) noexcept;
        void _add12(const Bytes& message) noexcept;
        void _add12_seq(const Bytes& message, uint16_t seq) noexcept;
        expected<void, Alert> _client_certificate12(const Bytes& message, const Bytes& body);
        expected<void, Alert> _client_key_exchange12(const Bytes& message, const Bytes& body);
        expected<void, Alert> _certificate_verify12(const Bytes& message, const Bytes& body) noexcept;
        expected<void, Alert> _finished12(const Bytes& message, const Bytes& body) noexcept;
        void _issue_ticket12() noexcept;
        void _keys12();
        void _push_install12(Action::Kind kind, Secret& s) noexcept;
    };
}

