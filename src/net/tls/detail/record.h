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
#include <sgcl/crypto/secure_zero.h>
#include <src/net/tls/detail/schedule.h>
#include <src/net/tls/detail/types.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/crypto/chacha20_poly1305.h>
#include <sgcl/crypto/gcm.h>

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <atomic>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

// The record layer of TLS 1.3 (RFC 8446 §5): the protection of one
// direction (the plaintext records of the first flights, then
// TLSCiphertext under the keys of a traffic secret, §5.2; the per-record
// nonce, §5.3; padding, §5.4; the limits on the keys, §5.5, and their
// update, §7.2), the framing of a byte stream into whole records, and the
// assembly of handshake messages from the records' fragments (§5.1).
//
// Every buffer here is outside the managed heap: the classes live in the
// connection's unmanaged block of secrets, their buffers are their own
// heap blocks, zeroed when a record or a message is done with and when
// they die. What this file hands out is a span (RULES §4: bytes without
// an owner), which lives only in a frame, until the next call on the
// object that gave it.
namespace sgcl::inline v1::net::tls::detail {
    inline constexpr size_t MaxPlaintext = 16384;                  // 2^14 (§5.1)
    inline constexpr size_t MaxCiphertext = MaxPlaintext + 256;    // 2^14 + 256 (§5.2)
    inline constexpr size_t HeaderSize = 5;
    inline constexpr size_t TagSize = 16;                          // every AEAD of v1
    inline constexpr size_t MaxRecord = HeaderSize + MaxCiphertext;

    inline Alert record_alert(AlertDescription d, const char* what) noexcept {
        return Alert{d, 0, what};
    }

    // The tests' look at what a connection lets go of (tls_zeroing.cpp):
    // `installed` hears of every traffic secret a direction takes (install,
    // update), `released` of every block of the record layer as it goes
    // back — a record's block, a buffer, the connection's block of secrets
    // after its destructor, before its memory is freed — and of every
    // secret zeroed at the end of the connection's work while its holder
    // lives on (`wiped`: a direction's keys, the client's resumption
    // secret, a DTLS epoch's keys, after the zeroing) and of a handshake
    // machine's own state as it is let go (`handshake`: the handshake's
    // end, connected, failed or given up by its driver; after its
    // schedule and keys are zeroed, before its memory is freed), so that a
    // test can look for the secrets there. Unset (the default) they cost a relaxed
    // load where a block goes; nothing is kept here. Defined in the library
    // (record.cpp), not inline: one of each per process, the library's,
    // when it is shared (an inline one would be a copy per image, and a
    // test's store would reach only its own)
    struct ZeroingProbe {
        SGCL_API static std::atomic<void (*)(Cipher, const Secret&)> installed;
        enum Kind { record_block, buffer, connection_block, wiped, handshake };

        SGCL_API static std::atomic<void (*)(const void*, size_t, Kind)> released;

        SGCL_INLINE_HOT static void on_install(Cipher c, const Secret& s) noexcept {
            if (auto f = installed.load(std::memory_order_acquire)) {
                f(c, s);
            }
        }

        SGCL_INLINE_HOT static void on_release(const void* p, size_t n, Kind k) noexcept {
            if (auto f = released.load(std::memory_order_acquire)) {
                f(p, n, k);
            }
        }

        // `derived` hears of the secrets of resumption as they are made: a
        // resumption master secret, a ticket's PSK, a ticket key
        SGCL_API static std::atomic<void (*)(const void*, size_t)> derived;

        SGCL_INLINE_HOT static void on_secret(const void* p, size_t n) noexcept {
            if (auto f = derived.load(std::memory_order_acquire)) {
                f(p, n);
            }
        }

        SGCL_INLINE_HOT static void on_secret(const Secret& s) noexcept {
            on_secret(s.bytes, s.size);
        }
    };

    // The uses of a connection's secret against the end of the connection's
    // work (RULES 3.17: zeroed when the work ends, not when the collector
    // destroys the holder): each use enters before it touches the secret
    // and leaves after; the end is marked once (close, a failure); the
    // secret is zeroed by whoever finds the end marked and no use in
    // progress — end() itself when none runs, else the last use to leave —
    // and only once (the claim of Wiped). A use that enters after the claim
    // does not touch the secret (enter() false). One word: the uses counted
    // in its low bits, Ended and Wiped above; its operations are read-
    // modify-writes of the one word, so the claim, made by a compare-
    // exchange of exactly Ended (no use counted, not claimed yet), excludes
    // every use: the uses before it left (their stores released, the claim
    // acquires them), the uses after it see Wiped
    class WipeGate {
    public:
        WipeGate() noexcept = default;
        WipeGate(const WipeGate&) = delete;
        WipeGate& operator=(const WipeGate&) = delete;

        // A use begins; false: the secret is gone (or going), not to be
        // touched. leave() follows either way
        [[nodiscard]] SGCL_INLINE_HOT bool enter() noexcept {
            return (_word.fetch_add(1, std::memory_order_acquire) & Wiped) == 0;
        }

        // A use ends; true: the caller zeroes the secret now (the end
        // marked, no use left, the claim made here)
        [[nodiscard]] SGCL_INLINE_HOT bool leave() noexcept {
            const uint32_t v = _word.fetch_sub(1, std::memory_order_acq_rel) - 1;
            return v == Ended && _claim();
        }

        // The end marked; true: the caller zeroes the secret now (no use in
        // progress, the claim made here). Again later: false
        [[nodiscard]] bool end() noexcept {
            const uint32_t v = _word.fetch_or(Ended, std::memory_order_acq_rel);
            return v == 0 && _claim();
        }

        // Whether the secret is gone: read by a use in progress (between
        // enter and leave the answer cannot change from false to true)
        SGCL_INLINE_HOT bool wiped() const noexcept {
            return (_word.load(std::memory_order_acquire) & Wiped) != 0;
        }

        bool ended() const noexcept {
            return (_word.load(std::memory_order_acquire) & Ended) != 0;
        }

    private:
        static constexpr uint32_t Ended = uint32_t(1) << 30;
        static constexpr uint32_t Wiped = uint32_t(1) << 31;

        bool _claim() noexcept {
            uint32_t e = Ended;
            return _word.compare_exchange_strong(e, Ended | Wiped, std::memory_order_acq_rel, std::memory_order_relaxed);
        }

        std::atomic<uint32_t> _word{0};
    };

    // An unmanaged byte buffer that zeroes what it lets go of: the old
    // block when it grows, the whole block when it dies
    class SecureBuffer {
    public:
        SGCL_INLINE_HOT explicit SecureBuffer(size_t capacity) noexcept
        : _data(new uint8_t[capacity]()), _capacity(capacity) {
        }

        SecureBuffer(const SecureBuffer&) = delete;
        SecureBuffer& operator=(const SecureBuffer&) = delete;

        SGCL_INLINE_HOT ~SecureBuffer() {
            crypto::detail::secure_zero(_data.get(), _capacity);
            ZeroingProbe::on_release(_data.get(), _capacity, ZeroingProbe::buffer);
        }

        SGCL_INLINE_HOT uint8_t* data() noexcept {
            return _data.get();
        }

        SGCL_INLINE_HOT const uint8_t* data() const noexcept {
            return _data.get();
        }

        SGCL_INLINE_HOT size_t capacity() const noexcept {
            return _capacity;
        }

        // At least n bytes of room, the first `used` kept
        void reserve(size_t n, size_t used) noexcept {
            if (n <= _capacity) {
                return;
            }
            size_t c = _capacity * 2 > n ? _capacity * 2 : n;
            std::unique_ptr<uint8_t[]> d(new uint8_t[c]());
            sgcl::detail::copy_bytes(d.get(), _data.get(), used);
            crypto::detail::secure_zero(_data.get(), _capacity);
            ZeroingProbe::on_release(_data.get(), _capacity, ZeroingProbe::buffer);
            _data = std::move(d);
            _capacity = c;
        }

    private:
        std::unique_ptr<uint8_t[]> _data;
        size_t _capacity;
    };

    // A record opened: its content type and its fragment, the plaintext
    // without the inner type and the padding. ContentType::invalid with an
    // empty fragment is a record dropped: an early data record skipped after
    // 0-RTT was refused (§4.2.10); ContentType::change_cipher_spec with an
    // empty fragment a change_cipher_spec taken, which TLS 1.3 drops
    // (compatibility mode, §D.4) and TLS 1.2 acts on (RFC 5246 §7.1).
    // `clear`: an alert taken in the clear after the keys were installed
    // (accept_clear_alert), which no key authenticates.
    struct Opened {
        ContentType type = ContentType::invalid;
        span<const byte> fragment;
        bool clear = false;
    };

    // The protection of one direction of a connection. Until install() its
    // records are TLSPlaintext; after it, TLSCiphertext under the keys of
    // the traffic secret given, the sequence number starting at zero with
    // every install and update. install12() is the client's TLS 1.2 (RFC
    // 5246 §6.2.3.3): the record's own content type, no inner type and no
    // padding, the additional data the sequence number, the type, the
    // version and the plaintext's length; AES-GCM's nonce its 4-byte salt
    // and 8 bytes the record carries (the sequence number, as RFC 5288
    // suggests), ChaCha20-Poly1305's the IV XOR the sequence number (RFC
    // 7905), as TLS 1.3's.
    class RecordProtection {
    public:
        RecordProtection() noexcept = default;
        RecordProtection(const RecordProtection&) = delete;
        RecordProtection& operator=(const RecordProtection&) = delete;

        SGCL_INLINE_HOT ~RecordProtection() {
            _drop_keys();
        }

        // The keys of a traffic secret (§7.3) for the cipher suite; the
        // secret is kept for update()
        SGCL_INLINE_HOT void install(Cipher cipher, const Secret& traffic_secret) noexcept {
            _cipher = cipher;
            _hash = hash_of(cipher);
            std::memcpy(_secret.bytes, traffic_secret.bytes, sizeof _secret.bytes);
            _secret.size = traffic_secret.size;
            _derive();
        }

        // TLS 1.2's keys (the client's): the AEAD's key, then its fixed IV
        // (key_block12, prf.h)
        SGCL_INLINE_HOT void install12(Cipher cipher, const Secret& key_iv) noexcept {
            _drop_keys();
            _cipher = cipher;
            _tls12 = true;
            const size_t k = key_size(cipher);
            sgcl::detail::copy_bytes(_iv, key_iv.bytes + k, iv_size12(cipher));
            if (chacha(cipher)) {
                _chacha.emplace(bytes_of(key_iv.bytes, k));
            } else {
                _gcm.emplace(bytes_of(key_iv.bytes, k));
            }
            _installed = true;
            _clear_alert = false;
            _sequence = 0;
            ZeroingProbe::on_secret(key_iv);
        }

        SGCL_INLINE_HOT bool installed() const noexcept {
            return _installed;
        }

        // The end of the direction's work (the connection closed, a
        // failure, the peer's close_notify read): the keys and the traffic
        // secret zeroed now, not when the connection's block goes. Nothing
        // is sealed, opened or updated after it — never a record in the
        // clear: seal() and update() throw std::logic_error, open() fails
        // with internal_error (the connection's gates keep every use off
        // a wiped direction, so these are a net, never reached)
        void wipe() noexcept {
            _drop_keys();
            _secret.wipe();
            _wiped = true;
            ZeroingProbe::on_release(this, sizeof *this, ZeroingProbe::wiped);
        }

        SGCL_INLINE_HOT Cipher cipher() const noexcept {
            return _cipher;
        }

        SGCL_INLINE_HOT uint64_t sequence() const noexcept {
            return _sequence;
        }

        // The next traffic secret and its keys (§7.2), after a KeyUpdate
        // sent or received
        SGCL_INLINE_HOT void update() {
            if (!_installed || _wiped) {
                throw std::logic_error("sgcl::net::tls: a key update with no keys installed");
            }
            update_traffic_secret(_hash, _secret);
            _derive();
        }

        // Whether the keys are near their limit (§5.5) and the side that
        // writes should send a KeyUpdate: 2^24 records under AES-GCM (the
        // RFC's bound is 2^24.5 full-size records), 2^48 under
        // ChaCha20-Poly1305 (whose bound is past the sequence number)
        SGCL_INLINE_HOT bool needs_update() const noexcept {
            if (!_installed || _tls12) {
                return false;   // TLS 1.2 has no KeyUpdate
            }
            const uint64_t limit = chacha(_cipher) ? uint64_t(1) << 48 : uint64_t(1) << 24;
            return _sequence >= limit;
        }

        // The bytes a record of the type with n bytes of content and the
        // padding takes
        SGCL_INLINE_HOT size_t sealed_size(ContentType type, size_t n, size_t padding = 0) const noexcept {
            if (!_installed || type == ContentType::change_cipher_spec) {
                return HeaderSize + n;
            }
            return _tls12 ? HeaderSize + explicit_nonce12(_cipher) + n + TagSize : HeaderSize + n + 1 + padding + TagSize;
        }

        // One record of the fragment into out: sealed_size(type,
        // fragment.size(), padding) bytes, the count returned. The fragment
        // may already sit at out + HeaderSize. Before install() a TLSPlaintext (padding must be
        // 0); after it a TLSCiphertext with the inner type and `padding`
        // zeros (§5.4). A change_cipher_spec is always the plaintext record
        // of compatibility mode, the single byte 1 (§D.4). A fragment over
        // 2^14 bytes, or content and padding over 2^14 + 1, is a broken
        // contract (std::length_error).
        size_t seal(ContentType type, span<const byte> fragment, uint8_t* out, size_t padding = 0) {
            const size_t n = fragment.size();
            const uint8_t* in = reinterpret_cast<const uint8_t*>(fragment.data());
            if (_wiped) [[unlikely]] {
                throw std::logic_error("sgcl::net::tls: a record sealed after the keys were wiped");
            }
            if (n > MaxPlaintext || (_installed && n + 1 + padding > MaxPlaintext + 1)) {
                throw std::length_error("sgcl::net::tls: a record's content over 2^14 bytes");
            }
            if (!_installed || type == ContentType::change_cipher_spec) {
                if (padding != 0) {
                    throw std::logic_error("sgcl::net::tls: padding on a plaintext record");
                }
                uint16_t version = Tls12;
                if (type == ContentType::handshake) {
                    // The records of the initial ClientHello may carry 0x0301
                    // (§5.1), as Go and OpenSSL send them
                    if (!_plain_written && n >= 4 && in[0] == uint8_t(HandshakeType::client_hello)) {
                        _hello_left = 4 + (size_t(in[1]) << 16 | size_t(in[2]) << 8 | in[3]);
                    }
                    if (_hello_left > 0) {
                        version = 0x0301;
                        _hello_left -= n < _hello_left ? n : _hello_left;
                    }
                    _plain_written = true;
                }
                if (n > 0 && in != out + HeaderSize) {
                    // move, not copy: the fragment may sit inside out (a
                    // record sealed in place, its content shifted)
                    sgcl::detail::move_bytes(out + HeaderSize, in, n);
                }
                _header(out, type, version, n);
                return HeaderSize + n;
            }
            if (_sequence == ~uint64_t(0)) {
                throw std::logic_error("sgcl::net::tls: the sequence number is exhausted (no key update)");
            }
            if (_tls12) {
                if (padding != 0) {
                    throw std::logic_error("sgcl::net::tls: padding on a TLS 1.2 record");
                }
                return _seal12(type, in, n, out);
            }
            const size_t inner = n + 1 + padding;
            uint8_t* body = out + HeaderSize;
            if (n > 0 && in != body) {
                // the fragment may overlap the body (sealed in place)
                sgcl::detail::move_bytes(body, in, n);
            }
            body[n] = uint8_t(type);
            if (padding > 0) {
                sgcl::detail::fill_bytes(body + n + 1, 0, padding);
            }
            _header(out, ContentType::application_data, Tls12, inner + TagSize);
            uint8_t nonce[12];
            _nonce(nonce);
            const auto room = room_of(body, inner + TagSize);
            const auto plain = bytes_of(body, inner);
            const auto aad = bytes_of(out, HeaderSize);
            if (chacha(_cipher)) {
                _chacha->seal_to(room, bytes_of(nonce, 12), plain, aad);
            } else {
                _gcm->seal_to(room, bytes_of(nonce, 12), plain, aad);
            }
            ++_sequence;
            return HeaderSize + inner + TagSize;
        }

        // A whole record of `size` bytes (the header's length matching, as
        // RecordFramer gives it) opened into out, which may be record +
        // HeaderSize (in place) or a buffer of at least size - HeaderSize
        // bytes that overlaps no byte of the record. Errors: bad_record_mac,
        // record_overflow, unexpected_message, decode_error.
        [[nodiscard]] expected<Opened, Alert> open(uint8_t* record, size_t size, uint8_t* out) noexcept {
            if (_wiped) [[unlikely]] {
                return unexpected(record_alert(AlertDescription::internal_error, "a record opened after the keys were wiped"));
            }
            if (size < HeaderSize || size - HeaderSize != (size_t(record[3]) << 8 | record[4])) {
                return unexpected(record_alert(AlertDescription::decode_error, "a record's length does not match its header"));
            }
            const ContentType type = ContentType(record[0]);
            const size_t length = size - HeaderSize;
            if (type == ContentType::change_cipher_spec) {
                // §5: the single byte 1, unprotected, between the first
                // ClientHello and the peer's Finished, dropped
                if (!_ccs_accepted) {
                    return unexpected(record_alert(AlertDescription::unexpected_message, "a change_cipher_spec record outside compatibility mode"));
                }
                if (length != 1 || record[HeaderSize] != 1) {
                    return unexpected(record_alert(AlertDescription::unexpected_message, "a change_cipher_spec record other than the byte 1"));
                }
                return Opened{ContentType::change_cipher_spec, span<const byte>()};
            }
            if (!_installed) {
                if (type == ContentType::application_data && _skipping) {
                    // the early data of a client that sent 0-RTT with its
                    // first ClientHello, answered by a HelloRetryRequest:
                    // skipped, within the budget, while the second
                    // ClientHello is awaited (RFC 8446 §4.2.10), whose
                    // records are in the clear
                    if (length <= _skip_left) {
                        _skip_left -= length;
                        return Opened{};
                    }
                    _skipping = false;
                    return unexpected(record_alert(AlertDescription::unexpected_message, "early data over the limit of what is skipped"));
                }
                if (type != ContentType::handshake && type != ContentType::alert) {
                    return unexpected(record_alert(AlertDescription::unexpected_message, "a plaintext record of a type other than handshake or alert"));
                }
                if (length > MaxPlaintext) {
                    return unexpected(record_alert(AlertDescription::record_overflow, "a plaintext record over 2^14 bytes"));
                }
                if (length == 0) {
                    return unexpected(record_alert(AlertDescription::unexpected_message, "an empty handshake or alert record"));
                }
                // a record in the clear (the second ClientHello) ends the
                // skipping of early data: none comes after it
                _skipping = false;
                if (out != record + HeaderSize) {
                    sgcl::detail::copy_bytes(out, record + HeaderSize, length);   // out overlaps no byte of the record (open's contract)
                }
                return Opened{type, bytes_of(out, length)};
            }
            if (_tls12) {
                return _open12(record, size, out);
            }
            if (type != ContentType::application_data) {
                if (_clear_alert && type == ContentType::alert && length == 2) {
                    // the one alert of accept_clear_alert's window
                    _clear_alert = false;
                    if (out != record + HeaderSize) {
                        std::memcpy(out, record + HeaderSize, 2);
                    }
                    return Opened{ContentType::alert, bytes_of(out, 2), true};
                }
                return unexpected(record_alert(AlertDescription::unexpected_message, "a plaintext record after the keys"));
            }
            if (length > MaxCiphertext) {
                return unexpected(record_alert(AlertDescription::record_overflow, "a protected record over 2^14 + 256 bytes"));
            }
            if (length < TagSize + 1) {
                return _failed(length);
            }
            if (_sequence == ~uint64_t(0)) {
                return unexpected(record_alert(AlertDescription::internal_error, "the sequence number is exhausted (no key update)"));
            }
            uint8_t nonce[12];
            _nonce(nonce);
            const auto room = room_of(out, length - TagSize);
            const auto sealed = bytes_of(record + HeaderSize, length);
            const auto aad = bytes_of(record, HeaderSize);
            const bool ok = chacha(_cipher)
                ? _chacha->open_to(room, bytes_of(nonce, 12), sealed, aad).has_value()
                : _gcm->open_to(room, bytes_of(nonce, 12), sealed, aad).has_value();
            if (!ok) {
                return _failed(length);
            }
            _skipping = false;
            _clear_alert = false;
            ++_sequence;
            if (length - TagSize > MaxPlaintext + 1) {
                return unexpected(record_alert(AlertDescription::record_overflow, "a protected record's content over 2^14 + 1 bytes"));
            }
            // The inner type is the last byte that is not zero (§5.4)
            size_t n = length - TagSize;
            while (n > 0 && out[n - 1] == 0) {
                --n;
            }
            if (n == 0) {
                return unexpected(record_alert(AlertDescription::unexpected_message, "a protected record with no content type"));
            }
            const ContentType inner = ContentType(out[n - 1]);
            --n;
            if (inner != ContentType::handshake && inner != ContentType::alert && inner != ContentType::application_data) {
                return unexpected(record_alert(AlertDescription::unexpected_message, "a protected record of an unknown or forbidden inner type"));
            }
            if (n == 0 && inner != ContentType::application_data) {
                return unexpected(record_alert(AlertDescription::unexpected_message, "an empty handshake or alert record"));
            }
            return Opened{inner, bytes_of(out, n)};
        }

        [[nodiscard]] SGCL_INLINE_HOT expected<Opened, Alert> open(uint8_t* record, size_t size) noexcept {
            return open(record, size, record + HeaderSize);
        }

        // Compatibility mode (§D.4): a change_cipher_spec record is dropped
        // while this is on (after the first ClientHello is sent or
        // received, until the peer's Finished), refused otherwise
        SGCL_INLINE_HOT void accept_ccs(bool on) noexcept {
            _ccs_accepted = on;
        }

        // The server's, once it installs the keys of the client's handshake
        // (TLS 1.3): one record of type alert of exactly two bytes in the
        // clear is opened (Opened::clear) until the first record that opens
        // under the keys, the client may send such an alert there (RFC 8446
        // Appendix A.1: "clients may send alerts that derive from
        // post-ServerHello messages in the clear"). Every other plaintext
        // record stays unexpected_message; any install or update ends it, so
        // the application's keys never take one.
        void accept_clear_alert() noexcept {
            _clear_alert = true;
        }

        // 0-RTT refused (§4.2.10): a protected record that does not open is
        // dropped, up to `limit` bytes of such records in all, and before
        // the keys are installed (a HelloRetryRequest sent) so is a record
        // of type application_data; the first record that opens, or one in
        // the clear, ends it
        SGCL_INLINE_HOT void skip_undecryptable(size_t limit) noexcept {
            _skipping = true;
            _skip_left = limit;
        }

    private:
        Cipher _cipher = Cipher::aes_128_gcm_sha256;
        Hash _hash = Hash::sha256;
        bool _installed = false;
        bool _tls12 = false;
        bool _plain_written = false;
        bool _ccs_accepted = false;
        bool _skipping = false;
        bool _clear_alert = false;
        bool _wiped = false;
        size_t _hello_left = 0;
        size_t _skip_left = 0;
        uint64_t _sequence = 0;
        Secret _secret;
        uint8_t _iv[12] = {};
        optional<crypto::aes_gcm> _gcm;
        optional<crypto::chacha20_poly1305> _chacha;

        void _derive() noexcept {
            _drop_keys();
            TrafficKeys keys;
            traffic_keys(_hash, keys, _secret, key_size(_cipher));
            std::memcpy(_iv, keys.iv, 12);
            _tls12 = false;
            if (chacha(_cipher)) {
                _chacha.emplace(bytes_of(keys.key, keys.key_size));
            } else {
                _gcm.emplace(bytes_of(keys.key, keys.key_size));
            }
            _installed = true;
            _clear_alert = false;
            _sequence = 0;
            ZeroingProbe::on_install(_cipher, _secret);
        }

        SGCL_INLINE_HOT void _drop_keys() noexcept {
            _gcm.reset();
            _chacha.reset();
            crypto::detail::secure_zero(_iv, sizeof _iv);
        }

        // TLS 1.2's additional data (RFC 5246 §6.2.3.3): seq_num, type,
        // version, the plaintext's length
        SGCL_INLINE_HOT void _aad12(uint8_t* aad, ContentType type, size_t length) const noexcept {
            for (int i = 0; i < 8; ++i) {
                aad[i] = uint8_t(_sequence >> (8 * (7 - i)));
            }
            aad[8] = uint8_t(type);
            aad[9] = uint8_t(Tls12 >> 8);
            aad[10] = uint8_t(Tls12);
            aad[11] = uint8_t(length >> 8);
            aad[12] = uint8_t(length);
        }

        // TLS 1.2's nonce: AES-GCM's salt and the explicit part, or
        // ChaCha20-Poly1305's IV XOR the sequence number
        SGCL_INLINE_HOT void _nonce12(uint8_t* nonce, const uint8_t* explicit_part) const noexcept {
            if (chacha(_cipher)) {
                _nonce(nonce);
                return;
            }
            std::memcpy(nonce, _iv, 4);
            std::memcpy(nonce + 4, explicit_part, 8);
        }

        size_t _seal12(ContentType type, const uint8_t* in, size_t n, uint8_t* out) {
            const size_t e = explicit_nonce12(_cipher);
            uint8_t* body = out + HeaderSize + e;
            if (n > 0 && in != body) {
                // the fragment may overlap the body: a record sealed in
                // place, written explicit-nonce bytes after where it sits
                sgcl::detail::move_bytes(body, in, n);
            }
            uint8_t* explicit_part = out + HeaderSize;
            for (size_t i = 0; i < e; ++i) {
                explicit_part[i] = uint8_t(_sequence >> (8 * (e - 1 - i)));
            }
            _header(out, type, Tls12, e + n + TagSize);
            uint8_t nonce[12], aad[13];
            _nonce12(nonce, explicit_part);
            _aad12(aad, type, n);
            const auto room = room_of(body, n + TagSize);
            if (chacha(_cipher)) {
                _chacha->seal_to(room, bytes_of(nonce, 12), bytes_of(body, n), bytes_of(aad, 13));
            } else {
                _gcm->seal_to(room, bytes_of(nonce, 12), bytes_of(body, n), bytes_of(aad, 13));
            }
            ++_sequence;
            return HeaderSize + e + n + TagSize;
        }

        // A TLS 1.2 record opened: into out, or (out the record's body) in
        // place after the explicit nonce
        expected<Opened, Alert> _open12(uint8_t* record, size_t size, uint8_t* out) noexcept {
            const ContentType type = ContentType(record[0]);
            const size_t length = size - HeaderSize;
            if (type != ContentType::handshake && type != ContentType::alert && type != ContentType::application_data) {
                return unexpected(record_alert(AlertDescription::unexpected_message, "a protected record of an unknown or forbidden type"));
            }
            if (length > MaxCiphertext) {
                return unexpected(record_alert(AlertDescription::record_overflow, "a protected record over 2^14 + 256 bytes"));
            }
            const size_t e = explicit_nonce12(_cipher);
            if (length < e + TagSize) {
                return _failed(length);
            }
            if (_sequence == ~uint64_t(0)) {
                return unexpected(record_alert(AlertDescription::internal_error, "the sequence number is exhausted"));
            }
            const size_t n = length - e - TagSize;
            uint8_t* sealed = record + HeaderSize + e;
            uint8_t* to = out == record + HeaderSize ? sealed : out;
            uint8_t nonce[12], aad[13];
            _nonce12(nonce, record + HeaderSize);
            _aad12(aad, type, n);
            const auto room = room_of(to, n);
            const auto in = bytes_of(sealed, n + TagSize);
            const bool ok = chacha(_cipher) ? _chacha->open_to(room, bytes_of(nonce, 12), in, bytes_of(aad, 13)).has_value()
                                            : _gcm->open_to(room, bytes_of(nonce, 12), in, bytes_of(aad, 13)).has_value();
            if (!ok) {
                return _failed(length);
            }
            ++_sequence;
            if (n > MaxPlaintext) {
                return unexpected(record_alert(AlertDescription::record_overflow, "a protected record's content over 2^14 bytes"));
            }
            if (n == 0 && type != ContentType::application_data) {
                return unexpected(record_alert(AlertDescription::unexpected_message, "an empty handshake or alert record"));
            }
            return Opened{type, bytes_of(to, n)};
        }

        // §5.3: the IV XOR the sequence number, big-endian, left-padded
        void _nonce(uint8_t* nonce) const noexcept {
            std::memcpy(nonce, _iv, 12);
            for (int i = 0; i < 8; ++i) {
                nonce[11 - i] ^= uint8_t(_sequence >> (8 * i));
            }
        }

        SGCL_INLINE_HOT static void _header(uint8_t* out, ContentType type, uint16_t version, size_t length) noexcept {
            out[0] = uint8_t(type);
            out[1] = uint8_t(version >> 8);
            out[2] = uint8_t(version);
            out[3] = uint8_t(length >> 8);
            out[4] = uint8_t(length);
        }

        SGCL_INLINE_HOT expected<Opened, Alert> _failed(size_t length) noexcept {
            if (_skipping && length <= _skip_left) {
                _skip_left -= length;
                return Opened{};
            }
            _skipping = false;
            return unexpected(record_alert(AlertDescription::bad_record_mac, "a record that does not authenticate"));
        }
    };

    // The unmanaged blocks the record layer reads records into, lent for as
    // long as a record needs one and taken back zeroed: a free list per
    // thread (a worker's), of two sizes — a small block for the records of
    // a request or a response, a large one for two whole records of the
    // largest size. A block is not zeroed when first made, so its pages are
    // touched only as far as records reach; a list keeps at most 64
    // blocks, the rest go back to the system.
    class RecordBlocks {
    public:
        static constexpr size_t Small = 4096;
        static constexpr size_t Large = 2 * MaxRecord;
        static constexpr size_t Kept = 64;

        SGCL_INLINE_HOT static uint8_t* take(size_t size) noexcept {
            auto& list = _list(size);
            if (!list.empty()) {
                uint8_t* p = list.back();
                list.pop_back();
                return p;
            }
            return new uint8_t[size];
        }

        // The first `used` bytes zeroed (what was ever written), then kept
        SGCL_INLINE_HOT static void give(uint8_t* p, size_t size, size_t used) noexcept {
            crypto::detail::secure_zero(p, used);
            ZeroingProbe::on_release(p, size, ZeroingProbe::record_block);
            auto& list = _list(size);
            if (list.size() < Kept) {
                list.push_back(p);   // capacity reserved: no allocation here
            } else {
                delete[] p;
            }
        }

    private:
        struct Lists {
            std::vector<uint8_t*> small, large;

            Lists() noexcept {
                small.reserve(Kept);
                large.reserve(Kept);
            }

            SGCL_API ~Lists();
        };

        static std::vector<uint8_t*>& _list(size_t size) noexcept {
            thread_local Lists lists;
            return size == Small ? lists.small : lists.large;
        }
    };

    // Whole records out of a byte stream: room() to read into, commit(n)
    // for the bytes read, next() for the record at the front once all of
    // it is here (its header checked: a known content type, §5; a length
    // of at most 2^14 + 256, §5.2), consume() when done with it, which
    // zeroes its bytes (it may hold plaintext opened in place). The buffer
    // is a block of RecordBlocks, taken by room() and given back zeroed as
    // soon as nothing is held (consume() of the last record, release()): a
    // small one first, a large one when a record's header says it is
    // longer than the small one holds.
    class RecordFramer {
    public:
        static constexpr size_t Capacity = RecordBlocks::Large;

        RecordFramer() noexcept = default;
        RecordFramer(const RecordFramer&) = delete;
        RecordFramer& operator=(const RecordFramer&) = delete;

        SGCL_INLINE_HOT ~RecordFramer() {
            _give();
        }

        // The free room at the end, after moving the bytes still to be
        // framed to the front; never empty while no whole record waits
        SGCL_API span<byte> room() noexcept;

        SGCL_INLINE_HOT void commit(size_t n) noexcept {
            assert(_data && n <= _cap - _end);
            _end += n;
            _written = _end > _written ? _end : _written;
        }

        // The record at the front, header included, or an empty span when
        // more bytes are needed
        [[nodiscard]] SGCL_API expected<span<byte>, Alert> next() noexcept;

        // Done with the record next() gave; the block goes back when nothing
        // else is held
        SGCL_INLINE_HOT void consume() noexcept {
            _drop();
            release();
        }

        // The block given back when it holds nothing (after a read that
        // brought nothing, say)
        void release() noexcept {
            if (_data && _start == _end && _taken == 0) {
                _give();
            }
        }

        // The block given back whatever it holds, the bytes not yet read
        // dropped with it: the transport ended and nothing more is read (a
        // handshake that closed its transport at identity_for_timeout,
        // DESIGN 1423)
        void let_go() noexcept {
            _give();
        }

        SGCL_INLINE_HOT size_t buffered() const noexcept {
            return _end - _start - _taken;
        }

        // Whether next() would answer without a byte more: a whole record
        // at the front, or a header it refuses (an unknown content type, a
        // length past 2^14 + 256): a read must not wait for the transport
        // then (TlsImpl::take_short_read, DESIGN 1436)
        bool answers() const noexcept {
            const size_t have = buffered();
            if (have < HeaderSize) {
                return false;
            }
            const uint8_t* h = _data + _start + _taken;
            const size_t length = size_t(h[3]) << 8 | h[4];
            return h[0] < uint8_t(ContentType::change_cipher_spec) || h[0] > uint8_t(ContentType::application_data) || length > MaxCiphertext ||
                   have >= HeaderSize + length;
        }

    private:
        uint8_t* _data = nullptr;
        size_t _cap = 0;
        size_t _start = 0;
        size_t _end = 0;
        size_t _taken = 0;
        size_t _written = 0;   // the bytes of the block ever written: what is zeroed when it goes back

        SGCL_INLINE_HOT void _drop() noexcept {
            if (_taken > 0) {
                crypto::detail::secure_zero(_data + _start, _taken);
                _start += _taken;
                _taken = 0;
            }
        }

        SGCL_API void _grow() noexcept;

        SGCL_INLINE_HOT void _give() noexcept {
            if (_data) {
                RecordBlocks::give(_data, _cap, _written);
                _data = nullptr;
                _cap = _start = _end = _taken = _written = 0;
            }
        }
    };

    // Handshake messages out of the fragments of handshake records (§5.1):
    // a message may span records and a record may hold several, but no
    // message spans a change of keys. push() the fragment of each record
    // with the epoch it was read under; next() gives each whole message,
    // its header included, valid until the next push() or next(). The
    // length in a message's header is checked as soon as the header is
    // here, before its body is buffered: at most 64 KiB, 256 KiB for a
    // Certificate (Go's limits), illegal_parameter beyond them (as
    // OpenSSL and BoringSSL). Bytes done with are zeroed.
    class HandshakeAssembler {
    public:
        static constexpr size_t MaxMessage = 65536;
        static constexpr size_t MaxCertificate = 262144;

        HandshakeAssembler() noexcept = default;

        HandshakeAssembler(const HandshakeAssembler&) = delete;
        HandshakeAssembler& operator=(const HandshakeAssembler&) = delete;

        [[nodiscard]] SGCL_API expected<void, Alert> push(span<const byte> fragment, Epoch epoch) noexcept;

        // The next whole message, header included, or nullopt
        SGCL_API optional<span<const byte>> next() noexcept;

        // The keys of the direction change (§5.1): nothing may be left of a
        // message read under the old ones, whole or in part
        [[nodiscard]] SGCL_INLINE_HOT expected<void, Alert> on_key_change() noexcept {
            _drop();
            if (_end > _start) {
                return unexpected(record_alert(AlertDescription::unexpected_message, "a handshake message not aligned with a change of keys"));
            }
            return {};
        }

        // Whether a message, whole or in part, waits
        SGCL_INLINE_HOT bool empty() const noexcept {
            return _end - _start == _taken;
        }

        // The end of the handshake's reading (a failed handshake, a choice
        // of identities past its bound): what is held, a message taken and
        // not yet dropped (a first ClientHello held for the choice) or one
        // in part, zeroed and given back now rather than with the
        // connection's object (DESIGN 1413); nothing is pushed after it
        void release() noexcept {
            _buffer.reset();
            _start = _end = _taken = 0;
        }

    private:
        std::unique_ptr<SecureBuffer> _buffer;   // while a message is held; zeroed when it goes, given back by _drop as the message is done with or by release() at a failed handshake's end
        size_t _start = 0;
        size_t _end = 0;
        size_t _taken = 0;
        Epoch _epoch = Epoch::initial;

        SGCL_INLINE_HOT void _drop() noexcept {
            if (_taken > 0) {
                crypto::detail::secure_zero(_buffer->data() + _start, _taken);
                _start += _taken;
                _taken = 0;
                if (_start == _end) {
                    _start = _end = 0;
                    _buffer.reset();
                }
            }
        }
    };
}
