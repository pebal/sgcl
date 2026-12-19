//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/crypto/hkdf.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/crypto/hmac.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/crypto/sha512.h>
#include <src/crypto/detail/ct_text.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/function.h>

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>

// The key schedule of TLS 1.3 (RFC 8446 §7.1): HKDF-Expand-Label,
// Derive-Secret, the transcript hash, the chain of secrets from the
// early secret through the handshake secret to the master secret, the
// traffic secrets of both directions and the keys and IVs made from them,
// the Finished keys and their verify_data (§4.4.4), and the next traffic
// secret of a KeyUpdate (§7.2). The hash is the cipher suite's: SHA-256
// for TLS_AES_128_GCM_SHA256 and TLS_CHACHA20_POLY1305_SHA256, SHA-384
// for TLS_AES_256_GCM_SHA384.
//
// Every secret here lives in memory that is not managed: a Secret is a
// fixed array in the object that holds it (the schedule, itself inside
// the connection's unmanaged block of secrets), zeroed when it dies and
// when it is moved from; a secret the schedule no longer needs (the early
// and handshake secrets once the master secret is made, a traffic secret
// replaced by its update) is zeroed at once. Nothing here allocates.
namespace sgcl::inline v1::net::tls::detail {
    enum class Hash : uint8_t { sha256, sha384 };

    inline constexpr size_t MaxHashSize = 48;

    SGCL_INLINE_HOT constexpr size_t hash_size(Hash h) noexcept {
        return h == Hash::sha256 ? 32 : 48;
    }

    SGCL_INLINE_HOT span<const byte> bytes_of(const void* p, size_t n) noexcept {
        return span<const byte>(reinterpret_cast<const byte*>(p), n);
    }

    SGCL_INLINE_HOT span<byte> room_of(void* p, size_t n) noexcept {
        return span<byte>(reinterpret_cast<byte*>(p), n);
    }

    // A secret of the schedule: up to 48 bytes and their count, in the
    // object that holds it, zeroed when it dies and when moved from
    struct Secret {
        uint8_t bytes[MaxHashSize] = {};
        uint8_t size = 0;

        Secret() noexcept = default;
        Secret(const Secret&) = delete;
        Secret& operator=(const Secret&) = delete;

        SGCL_INLINE_HOT Secret(Secret&& other) noexcept {
            *this = std::move(other);
        }

        SGCL_INLINE_HOT Secret& operator=(Secret&& other) noexcept {
            if (this != &other) {
                std::memcpy(bytes, other.bytes, sizeof bytes);
                size = other.size;
                other.wipe();
            }
            return *this;
        }

        SGCL_INLINE_HOT ~Secret() {
            wipe();
        }

        SGCL_INLINE_HOT void wipe() noexcept {
            crypto::detail::secure_zero(bytes, sizeof bytes);
            size = 0;
        }

        SGCL_INLINE_HOT span<const byte> view() const noexcept {
            return bytes_of(bytes, size);
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return size == 0;
        }
    };

    // The NSS key log (SSLKEYLOGFILE; draft-ietf-tls-keylogfile): the sink
    // tls::config::key_log becomes, handed one line at a time as a view of
    // the buffer log_key zeroes when the sink returns (the line carries a
    // secret: no copy of it in managed memory, RULES 3.17; package 1349).
    // Empty: no log, and nothing is formatted
    using KeyLog = function<void(span<const byte> line)>;

    // "LABEL <client random> <secret>\n" in lowercase hex, the line
    // Wireshark, curl and Go's KeyLogWriter write. The line is one block of
    // its exact size (never grown, so no freed block holds a piece of it),
    // its hex written by crypto's constant-time coder (no table read at an
    // index the secret chooses; DESIGN 1582), zeroed on every way out, the
    // sink's throw included
    inline void log_key(const KeyLog& log, const char* label, const uint8_t* client_random, const uint8_t* secret, size_t size) {
        if (!log) {
            return;
        }
        const size_t label_size = std::strlen(label);
        std::string line(label_size + 1 + 64 + 1 + 2 * size + 1, '\0');
        struct Zero {
            std::string& s;
            ~Zero() {
                crypto::detail::secure_zero(s.data(), s.size());
            }
        } zero{line};
        char* p = line.data();
        sgcl::detail::copy_bytes(p, label, label_size);
        p += label_size;
        *p++ = ' ';
        crypto::detail::ct_text::hex_encode(client_random, 32, p);
        p += 64;
        *p++ = ' ';
        crypto::detail::ct_text::hex_encode(secret, size, p);
        p += 2 * size;
        *p = '\n';
        log(span<const byte>(reinterpret_cast<const byte*>(line.data()), line.size()));
    }

    SGCL_INLINE_HOT void log_key(const KeyLog& log, const char* label, const uint8_t* client_random, const Secret& s) {
        log_key(log, label, client_random, s.bytes, s.size);
    }

    // The labels' prefix: "tls13 ", or DTLS 1.3's "dtls13" (RFC 9147 §5.9),
    // of the same six bytes. The thread's, set by the DTLS layer around its
    // calls into the machines and its own derivations (DtlsLabels), which
    // are synchronous: no other handshake runs on the thread meanwhile
    SGCL_API const char*& label_prefix() noexcept;

    // DTLS 1.3's prefix for the scope (the previous one put back after)
    class DtlsLabels {
    public:
        SGCL_INLINE_HOT explicit DtlsLabels(bool on = true) noexcept
        : _old(label_prefix()) {
            if (on) {
                label_prefix() = "dtls13";
            }
        }

        DtlsLabels(const DtlsLabels&) = delete;
        DtlsLabels& operator=(const DtlsLabels&) = delete;

        SGCL_INLINE_HOT ~DtlsLabels() {
            label_prefix() = _old;
        }

    private:
        const char* _old;
    };

    // The longest label HkdfLabel carries after the six bytes of the
    // prefix (label<7..255>, §7.1), and so the longest an export takes
    inline constexpr size_t MaxLabel = 255 - 6;

    // HKDF-Expand-Label(secret, label, context, out.size()) (§7.1):
    // HKDF-Expand with the info HkdfLabel = uint16 length, the label
    // "tls13 " + label as a vector of one-byte length, the context as one.
    // false, `out` untouched: a label, context or length HkdfLabel cannot
    // carry (label<7..255> with its prefix, context<0..255>) or HKDF-Expand
    // cannot give (255 blocks of the hash, RFC 5869 §2.3). The library's
    // own calls pass constants within them, and the exporter's checks
    // (export_arguments) refuse anything else before a derivation starts:
    // the check is the net under them, never a write past `info`
    template<class H>
    inline bool expand_label_with(span<byte> out, span<const byte> secret, const char* label, span<const byte> context) noexcept {
        const size_t label_size = std::strlen(label);
        if (out.size() > crypto::hkdf<H>::max_size || label_size > MaxLabel || context.size() > 255) [[unlikely]] {
            return false;
        }
        uint8_t info[2 + 1 + 255 + 1 + 255];
        size_t n = 0;
        info[n++] = uint8_t(out.size() >> 8);
        info[n++] = uint8_t(out.size());
        info[n++] = uint8_t(6 + label_size);
        std::memcpy(info + n, label_prefix(), 6);
        n += 6;
        sgcl::detail::copy_bytes(info + n, label, label_size);
        n += label_size;
        info[n++] = uint8_t(context.size());
        if (!context.empty()) {
            sgcl::detail::copy_bytes(info + n, context.data(), context.size());
        }
        n += context.size();
        crypto::hkdf<H>::expand_to(out, secret, bytes_of(info, n));
        return true;
    }

    SGCL_INLINE_HOT bool expand_label(Hash h, span<byte> out, span<const byte> secret, const char* label, span<const byte> context) noexcept {
        if (h == Hash::sha256) {
            return expand_label_with<crypto::sha256>(out, secret, label, context);
        }
        return expand_label_with<crypto::sha384>(out, secret, label, context);
    }

    // HKDF-Extract(salt, ikm) into a secret of the hash's size
    inline void extract(Hash h, Secret& out, span<const byte> salt, span<const byte> ikm) noexcept {
        if (h == Hash::sha256) {
            auto prk = crypto::hkdf<crypto::sha256>::extract(salt, ikm);
            std::memcpy(out.bytes, prk.bytes().data(), 32);
            out.size = 32;
        } else {
            auto prk = crypto::hkdf<crypto::sha384>::extract(salt, ikm);
            std::memcpy(out.bytes, prk.bytes().data(), 48);
            out.size = 48;
        }
    }

    // The transcript hash (§4.4.1): the hash of the handshake messages so
    // far, read at any point without ending it
    class Transcript {
    public:
        SGCL_INLINE_HOT explicit Transcript(Hash h) noexcept
        : _hash(h) {
        }

        SGCL_INLINE_HOT Hash hash() const noexcept {
            return _hash;
        }

        SGCL_INLINE_HOT size_t size() const noexcept {
            return hash_size(_hash);
        }

        SGCL_INLINE_HOT void update(span<const byte> message) noexcept {
            if (_hash == Hash::sha256) {
                _sha256.update(message);
            } else {
                _sha384.update(message);
            }
        }

        // The hash of what came so far, into out (size() bytes)
        SGCL_INLINE_HOT void value_to(uint8_t* out) const noexcept {
            if (_hash == Hash::sha256) {
                auto v = _sha256.value();
                std::memcpy(out, v.data(), 32);
            } else {
                auto v = _sha384.value();
                std::memcpy(out, v.data(), 48);
            }
        }

    private:
        Hash _hash;
        crypto::sha256 _sha256;
        crypto::sha384 _sha384;
    };

    // Derive-Secret(secret, label, messages) = HKDF-Expand-Label(secret,
    // label, Transcript-Hash(messages), Hash.length), the transcript hash
    // given
    SGCL_INLINE_HOT void derive_secret(Hash h, Secret& out, const Secret& secret, const char* label, span<const byte> transcript_hash) noexcept {
        out.size = uint8_t(hash_size(h));
        expand_label(h, room_of(out.bytes, out.size), secret.view(), label, transcript_hash);
    }

    // The hash of nothing, the context of Derive-Secret(., "derived", "")
    SGCL_INLINE_HOT void empty_hash(Hash h, uint8_t* out) noexcept {
        Transcript t(h);
        t.value_to(out);
    }

    // TLS 1.3's exporter (RFC 8446 §7.5): HKDF-Expand-Label(Derive-Secret(
    // exporter_master, label, ""), "exporter", Hash(context), length);
    // false for what expand_label refuses, `out` untouched
    SGCL_API bool export13(Hash h, const Secret& exporter_master, const char* label, span<const byte> context, span<byte> out) noexcept;

    // The arguments of an export, one rule for TLS and DTLS of both
    // versions (RFC 5705 §4, RFC 8446 §7.5), checked before any
    // derivation and on lengths and the label's characters alone, never a
    // byte of a key: a label of at most MaxLabel (249) bytes, holding no
    // NUL (an ASCII string with no terminating NULL, RFC 5705 §4; the
    // engines read it as C text, so a NUL inside would export the shorter
    // label's material); a length of 1 to 255 times the hash's length
    // (HKDF-Expand's limit: 8160 for SHA-256, 12240 for SHA-384; 1.2's PRF
    // has none, the rule stays one, and it keeps 1.2 within its uint16);
    // a context of at most 0xFFFF bytes (RFC 5705's uint16 length). The
    // public entries ask it with the largest hash before they allocate the
    // result, the engines with the negotiated suite's before they derive
    SGCL_API bool export_arguments(string_view label, size_t context_size, size_t length, size_t hash_length) noexcept;

    // The keys of one direction: the AEAD's key and the IV the record
    // numbers are XORed into (§7.3)
    struct TrafficKeys {
        uint8_t key[32] = {};
        uint8_t iv[12] = {};
        uint8_t key_size = 0;

        TrafficKeys() noexcept = default;
        TrafficKeys(const TrafficKeys&) = delete;
        TrafficKeys& operator=(const TrafficKeys&) = delete;

        SGCL_INLINE_HOT ~TrafficKeys() {
            crypto::detail::secure_zero(key, sizeof key);
            crypto::detail::secure_zero(iv, sizeof iv);
        }
    };

    // key = HKDF-Expand-Label(secret, "key", "", key_size), iv =
    // HKDF-Expand-Label(secret, "iv", "", 12)
    SGCL_INLINE_HOT void traffic_keys(Hash h, TrafficKeys& out, const Secret& secret, size_t key_size) noexcept {
        assert(key_size <= sizeof out.key);
        out.key_size = uint8_t(key_size);
        expand_label(h, room_of(out.key, key_size), secret.view(), "key", span<const byte>());
        expand_label(h, room_of(out.iv, 12), secret.view(), "iv", span<const byte>());
    }

    // application_traffic_secret_N+1 = HKDF-Expand-Label(secret_N, "traffic
    // upd", "", Hash.length), in place (§7.2): the old secret gone
    SGCL_INLINE_HOT void update_traffic_secret(Hash h, Secret& secret) noexcept {
        Secret next;
        next.size = uint8_t(hash_size(h));
        expand_label(h, room_of(next.bytes, next.size), secret.view(), "traffic upd", span<const byte>());
        secret = std::move(next);
    }

    // finished_key = HKDF-Expand-Label(base, "finished", "", Hash.length);
    // verify_data = HMAC(finished_key, transcript hash) (§4.4.4), into out
    // (Hash.length bytes)
    inline void verify_data(Hash h, uint8_t* out, const Secret& base, span<const byte> transcript_hash) noexcept {
        Secret finished_key;
        finished_key.size = uint8_t(hash_size(h));
        expand_label(h, room_of(finished_key.bytes, finished_key.size), base.view(), "finished", span<const byte>());
        if (h == Hash::sha256) {
            auto tag = crypto::hmac<crypto::sha256>::of(transcript_hash, finished_key.view());
            std::memcpy(out, tag.data(), 32);
            crypto::detail::secure_zero(tag.data(), tag.size());
        } else {
            auto tag = crypto::hmac<crypto::sha384>::of(transcript_hash, finished_key.view());
            std::memcpy(out, tag.data(), 48);
            crypto::detail::secure_zero(tag.data(), tag.size());
        }
    }

    // resumption_master_secret's PSK of a ticket (§4.6.1): HKDF-Expand-Label(
    // resumption_master_secret, "resumption", ticket_nonce, Hash.length)
    SGCL_INLINE_HOT void resumption_psk(Hash h, Secret& out, const Secret& resumption_master, span<const byte> nonce) noexcept {
        out.size = uint8_t(hash_size(h));
        expand_label(h, room_of(out.bytes, out.size), resumption_master.view(), "resumption", nonce);
    }

    // The chain of §7.1: early secret = HKDF-Extract(0, PSK), the PSK all
    // zeros without one; handshake secret = HKDF-Extract(Derive-Secret(
    // early, "derived", ""), (EC)DHE); master secret = HKDF-Extract(
    // Derive-Secret(handshake, "derived", ""), 0); and what each gives. The
    // steps in their order, each zeroing what the next no longer needs
    class KeySchedule {
    public:
        SGCL_INLINE_HOT explicit KeySchedule(Hash h) noexcept
        : _hash(h) {
            uint8_t zeros[MaxHashSize] = {};
            extract(_hash, _early, span<const byte>(), bytes_of(zeros, hash_size(_hash)));
        }

        // With a resumption PSK (§2.2, psk_dhe_ke): its hash's length
        SGCL_INLINE_HOT KeySchedule(Hash h, const Secret& psk) noexcept
        : _hash(h) {
            assert(psk.size == hash_size(h));
            extract(_hash, _early, span<const byte>(), psk.view());
        }

        // A PSK binder (§4.2.11.2): binder_key = Derive-Secret(early, "res
        // binder", ""); the binder is a Finished made with it over the
        // transcript hash through the truncated ClientHello (out:
        // Hash.length bytes). Before handshake()
        void binder(uint8_t* out, span<const byte> truncated_hash) const noexcept {
            uint8_t empty[MaxHashSize];
            empty_hash(_hash, empty);
            Secret key;
            derive_secret(_hash, key, _early, "res binder", bytes_of(empty, hash_size(_hash)));
            verify_data(_hash, out, key, truncated_hash);
        }

        SGCL_INLINE_HOT Hash hash() const noexcept {
            return _hash;
        }

        SGCL_INLINE_HOT size_t hash_length() const noexcept {
            return hash_size(_hash);
        }

        // With the shared secret of the key exchange and the transcript
        // hash of ClientHello..ServerHello: the handshake secret and the
        // two handshake traffic secrets. The early secret is zeroed
        void handshake(span<const byte> shared_secret, span<const byte> hello_hash) noexcept {
            Secret derived;
            _derived(derived, _early);
            extract(_hash, _handshake, derived.view(), shared_secret);
            derive_secret(_hash, client_handshake_traffic, _handshake, "c hs traffic", hello_hash);
            derive_secret(_hash, server_handshake_traffic, _handshake, "s hs traffic", hello_hash);
            _early.wipe();
        }

        // With the transcript hash of ClientHello..server Finished: the
        // master secret, the application traffic secrets of both
        // directions and the exporter master secret. The handshake secret
        // is zeroed (its traffic secrets stay until the caller is done
        // with the handshake's records: finish_handshake())
        void application(span<const byte> server_finished_hash) noexcept {
            Secret derived;
            _derived(derived, _handshake);
            uint8_t zeros[MaxHashSize] = {};
            extract(_hash, _master, derived.view(), bytes_of(zeros, hash_size(_hash)));
            derive_secret(_hash, client_application_traffic, _master, "c ap traffic", server_finished_hash);
            derive_secret(_hash, server_application_traffic, _master, "s ap traffic", server_finished_hash);
            derive_secret(_hash, exporter_master, _master, "exp master", server_finished_hash);
            _handshake.wipe();
        }

        // resumption_master_secret = Derive-Secret(master, "res master",
        // ClientHello..client Finished) (§7.1), into out; before
        // finish_handshake()
        SGCL_INLINE_HOT void resumption(Secret& out, span<const byte> client_finished_hash) const noexcept {
            derive_secret(_hash, out, _master, "res master", client_finished_hash);
        }

        // The handshake's traffic secrets and the master secret gone, once
        // both Finished are through (the resumption master secret, when one
        // is wanted, made before: resumption())
        SGCL_INLINE_HOT void finish_handshake() noexcept {
            client_handshake_traffic.wipe();
            server_handshake_traffic.wipe();
            _master.wipe();
        }

        Secret client_handshake_traffic, server_handshake_traffic;
        Secret client_application_traffic, server_application_traffic;
        Secret exporter_master;

        // For the tests: the chain's own secrets while they live
        SGCL_INLINE_HOT const Secret& early_secret() const noexcept {
            return _early;
        }

        SGCL_INLINE_HOT const Secret& handshake_secret() const noexcept {
            return _handshake;
        }

        SGCL_INLINE_HOT const Secret& master_secret() const noexcept {
            return _master;
        }

    private:
        SGCL_INLINE_HOT void _derived(Secret& out, const Secret& from) noexcept {
            uint8_t empty[MaxHashSize];
            empty_hash(_hash, empty);
            derive_secret(_hash, out, from, "derived", bytes_of(empty, hash_size(_hash)));
        }

        Hash _hash;
        Secret _early, _handshake, _master;
    };
}
