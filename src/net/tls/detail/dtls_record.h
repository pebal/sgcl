//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/crypto/chacha20_poly1305.h>
#include <sgcl/crypto/gcm.h>
#include <src/net/tls/detail/record.h>
#include <src/net/tls/detail/schedule.h>
#include <sgcl/crypto/detail/aes_core.h>
#include <src/net/tls/detail/types.h>

#include <cstddef>
#include <cstdint>

// The record layer of DTLS (RFC 6347 §4.1, RFC 9147 §4): each record whole
// in one datagram, its epoch and sequence number explicit.
//
// DTLS 1.2: a header of 13 bytes (type, version 0xFEFD, epoch, 48-bit
// sequence number, length); under keys, AES-GCM's explicit nonce the epoch
// and sequence number (RFC 5288 §3 as RFC 6347 §4.1.2.1 uses it),
// ChaCha20-Poly1305's nonce the IV XOR them (RFC 7905 §2), the additional
// data epoch ‖ sequence ‖ type ‖ version ‖ plaintext length.
//
// DTLS 1.3: the first flights (epoch 0) in the plaintext header of 1.2;
// from the handshake keys on (epoch 2), the unified header 001CSLEE
// (§4): a 16-bit sequence number and the length always sent, the
// connection id when there is one; the AEAD's nonce the IV XOR the 64-bit
// sequence number (the epoch apart), its additional data the header as
// sent before the sequence number is encrypted, the plaintext the content,
// its type and padding (TLS 1.3's inner plaintext); the sequence number
// then encrypted by a mask of the ciphertext's first 16 bytes (§4.2.3:
// AES-ECB, or the ChaCha20 block of counter ciphertext[0..3] and nonce
// ciphertext[4..15]) under the epoch's sn key.
//
// Replays: a window of 64 per epoch (RFC 6347 §4.1.2.6), a record marked
// only once it opens. Everything here is unmanaged and zeroed when it goes.
namespace sgcl::inline v1::net::tls::detail {
    inline constexpr size_t DtlsHeader12 = 13;                  // type, version, epoch, sequence, length
    inline constexpr uint8_t DtlsAckType = 26;                   // RFC 9147 §7
    inline constexpr uint8_t DtlsCidType = 25;                   // tls12_cid (RFC 9146 §4)
    inline constexpr uint64_t DtlsMaxSequence = (uint64_t(1) << 48) - 1;
    inline constexpr size_t DtlsMaxCid = 20;                     // the connection ids this side takes at most (RFC 9146 allows 255)

    // The replay window of one epoch: the highest sequence number opened and
    // the 63 before it
    class ReplayWindow {
    public:
        SGCL_INLINE_HOT bool fresh(uint64_t seq) const noexcept {
            if (!_any || seq > _top) {
                return true;
            }
            const uint64_t d = _top - seq;
            return d < 64 && !((_bits >> d) & 1);
        }

        SGCL_INLINE_HOT void mark(uint64_t seq) noexcept {
            if (!_any) {
                _any = true;
                _top = seq;
                _bits = 1;
                return;
            }
            if (seq > _top) {
                const uint64_t d = seq - _top;
                _bits = d >= 64 ? 1 : (_bits << d) | 1;
                _top = seq;
            } else if (_top - seq < 64) {
                _bits |= uint64_t(1) << (_top - seq);
            }
        }

        SGCL_INLINE_HOT bool any() const noexcept {
            return _any;
        }

        SGCL_INLINE_HOT uint64_t top() const noexcept {
            return _top;
        }

    private:
        uint64_t _top = 0;
        uint64_t _bits = 0;
        bool _any = false;
    };

    // A DTLS 1.3 sequence number of `bits` bits on the wire made whole: the
    // value closest to expected (one past the highest opened) with those low
    // bits (§4.2.2)
    SGCL_INLINE_HOT uint64_t dtls_sequence_of(uint64_t low, unsigned bits, uint64_t expected) noexcept {
        const uint64_t span = uint64_t(1) << bits;
        const uint64_t mask = span - 1;
        uint64_t candidate = (expected & ~mask) | low;
        if (candidate + span / 2 < expected && candidate + span <= DtlsMaxSequence) {
            candidate += span;
        } else if (candidate > expected + span / 2 && candidate >= span) {
            candidate -= span;
        }
        return candidate;
    }

    // The keys of one epoch of one direction
    class DtlsKeys {
    public:
        DtlsKeys() noexcept = default;
        DtlsKeys(const DtlsKeys&) = delete;
        DtlsKeys& operator=(const DtlsKeys&) = delete;

        SGCL_INLINE_HOT ~DtlsKeys() {
            _drop();
        }

        // DTLS 1.2's: the AEAD's key and its fixed IV (key_block12)
        SGCL_API void install12(Cipher cipher, const Secret& key_iv) noexcept;

        // DTLS 1.3's: the key, IV and sn key of a traffic secret ("dtls13"
        // labels: the caller's DtlsLabels), the secret kept for update13()
        SGCL_API void install13(Cipher cipher, const Secret& traffic_secret) noexcept;

        // The next traffic secret's keys (§8: a KeyUpdate), into `next`
        SGCL_API void next13(DtlsKeys& next) const noexcept;

        SGCL_INLINE_HOT bool installed() const noexcept {
            return _installed;
        }

        // The keys zeroed and let go (the end of the association's work), as
        // the destructor does; installed() false after it
        void wipe() noexcept {
            _drop();
            ZeroingProbe::on_release(this, sizeof *this, ZeroingProbe::wiped);
        }

        SGCL_INLINE_HOT bool tls12() const noexcept {
            return _tls12;
        }

        SGCL_INLINE_HOT Cipher cipher() const noexcept {
            return _cipher;
        }

        // The bytes a 1.2 record adds to its plaintext under these keys
        SGCL_INLINE_HOT size_t overhead12() const noexcept {
            return explicit_nonce12(_cipher) + TagSize;
        }

        // A 1.2 record into out (DtlsHeader12 + overhead12() + n bytes): the
        // header, the explicit nonce, the ciphertext and tag; the count
        SGCL_API size_t seal12(uint8_t type, uint16_t epoch, uint64_t seq, const uint8_t* in, size_t n, uint8_t* out) const noexcept;

        // A 1.2 record's fragment (after the header) opened into out (at
        // least its size): the plaintext's size, or nullopt when it does not
        // open
        SGCL_API optional<size_t> open12(uint8_t type, uint16_t epoch, uint64_t seq, const uint8_t* fragment, size_t n, uint8_t* out) const noexcept;

        // A 1.3 record (§4): the unified header with the connection id given
        // and a 16-bit sequence number and length, the inner plaintext (in,
        // the inner type, `padding` zeros), sealed, the sequence number
        // encrypted; out holds 5 + cid + n + 1 + padding + 16 bytes; the count
        SGCL_API size_t seal13(uint8_t inner_type, uint64_t epoch, uint64_t seq, const uint8_t* in, size_t n, const uint8_t* cid, size_t cid_size, size_t padding,
                               uint8_t* out) const noexcept;

        // The mask of a 1.3 record's sequence number: the first bytes of
        // the encryption of its ciphertext's first 16 bytes (§4.2.3)
        SGCL_API void sn_mask(const uint8_t* ciphertext16, uint8_t mask[16]) const noexcept;

        // A 1.3 record opened: `header` the unified header as sent with the
        // sequence number decrypted (the AEAD's additional data), `seq` the
        // whole number; the plaintext into out (the inner type and padding
        // taken off, the type in `type`): its size, or nullopt when it does
        // not open or has no type
        SGCL_API optional<size_t> open13(const uint8_t* header, size_t header_size, uint64_t seq, const uint8_t* ciphertext, size_t n, uint8_t* out,
                                         uint8_t& type) const noexcept;

    private:
        void _drop() noexcept;
        void _derive13() noexcept;
        void _nonce(uint64_t seq, uint8_t nonce[12]) const noexcept;

        Cipher _cipher = Cipher::aes_128_gcm_sha256;
        bool _installed = false;
        bool _tls12 = false;
        uint8_t _iv[12] = {};
        Secret _secret;                                  // 1.3: the traffic secret (KeyUpdate)
        optional<crypto::aes_gcm> _gcm;
        optional<crypto::chacha20_poly1305> _chacha;
        crypto::detail::AesEncryptKey _sn_aes;           // 1.3: the sn key, AES's
        uint8_t _sn_chacha[32] = {};                     // or ChaCha20's
    };

    // The parts of a DTLS record in a datagram
    struct DtlsRecord {
        enum class Form : uint8_t { plain, protected12, cid12, unified };
        Form form = Form::plain;
        uint8_t type = 0;               // the outer type (plain, 1.2); unified: 0, the inner one known once opened
        uint16_t epoch = 0;             // plain and 1.2: the whole epoch; unified: the low two bits
        uint64_t seq = 0;               // plain and 1.2: the whole number; unified: as sent (8 or 16 bits, still encrypted)
        unsigned seq_bits = 48;
        const uint8_t* header = nullptr;
        size_t header_size = 0;
        const uint8_t* body = nullptr;  // the fragment / encrypted record
        size_t body_size = 0;
        const uint8_t* cid = nullptr;   // unified: the connection id; cid12: the same
        size_t cid_size = 0;
    };

    // The next record of a datagram at `at`: false when the rest does not
    // frame (the rest is dropped). `cid_size`: the size of the connection id
    // this side's records carry when one was negotiated (0: none)
    SGCL_API bool dtls_next_record(const uint8_t* p, size_t n, size_t& at, size_t cid_size, DtlsRecord& out) noexcept;

    // A DTLS 1.2 (and 1.3 epoch 0) plaintext record's header
    SGCL_INLINE_HOT void dtls_header12(uint8_t* out, uint8_t type, uint16_t version, uint16_t epoch, uint64_t seq, size_t length) noexcept {
        out[0] = type;
        out[1] = uint8_t(version >> 8);
        out[2] = uint8_t(version);
        out[3] = uint8_t(epoch >> 8);
        out[4] = uint8_t(epoch);
        for (int i = 0; i < 6; ++i) {
            out[5 + i] = uint8_t(seq >> (40 - 8 * i));
        }
        out[11] = uint8_t(length >> 8);
        out[12] = uint8_t(length);
    }
}
