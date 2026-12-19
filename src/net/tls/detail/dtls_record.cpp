//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/tls/detail/dtls_record.h: DTLS 1.2's and 1.3's
// record protection (RFC 6347 §4.1.2.1, RFC 7905, RFC 9147 §4)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/crypto/detail/aes_core.h>
#include <src/net/tls/detail/dtls_record.h>
#include <sgcl/crypto/chacha20.h>
#include <sgcl/crypto/secure_zero.h>
#include <src/net/tls/detail/record.h>
#include <src/net/tls/detail/schedule.h>
#include <src/net/tls/detail/types.h>

#include <cstdint>
#include <cstring>

namespace sgcl::inline v1::net::tls::detail {
    void DtlsKeys::_drop() noexcept {
        _gcm.reset();
        _chacha.reset();
        crypto::detail::secure_zero(_iv, sizeof _iv);
        crypto::detail::secure_zero(_sn_chacha, sizeof _sn_chacha);
        crypto::detail::secure_zero_object(_sn_aes);
        _secret.wipe();
        _installed = false;
    }

    void DtlsKeys::install12(Cipher cipher, const Secret& key_iv) noexcept {
        _drop();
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
        ZeroingProbe::on_secret(key_iv);
    }

    void DtlsKeys::install13(Cipher cipher, const Secret& traffic_secret) noexcept {
        _drop();
        _cipher = cipher;
        _tls12 = false;
        std::memcpy(_secret.bytes, traffic_secret.bytes, sizeof _secret.bytes);
        _secret.size = traffic_secret.size;
        _derive13();
    }

    void DtlsKeys::next13(DtlsKeys& next) const noexcept {
        next._drop();
        next._cipher = _cipher;
        next._tls12 = false;
        std::memcpy(next._secret.bytes, _secret.bytes, sizeof _secret.bytes);
        next._secret.size = _secret.size;
        update_traffic_secret(hash_of(_cipher), next._secret);
        next._derive13();
    }

    void DtlsKeys::_derive13() noexcept {
        const Hash h = hash_of(_cipher);
        TrafficKeys keys;
        traffic_keys(h, keys, _secret, key_size(_cipher));
        std::memcpy(_iv, keys.iv, 12);
        uint8_t sn[32];
        expand_label(h, room_of(sn, keys.key_size), _secret.view(), "sn", span<const byte>());
        if (chacha(_cipher)) {
            _chacha.emplace(bytes_of(keys.key, keys.key_size));
            std::memcpy(_sn_chacha, sn, 32);
        } else {
            _gcm.emplace(bytes_of(keys.key, keys.key_size));
            crypto::detail::aes_setup(_sn_aes, sn, keys.key_size);
        }
        crypto::detail::secure_zero(sn, sizeof sn);
        _installed = true;
        ZeroingProbe::on_install(_cipher, _secret);
    }

    // TLS 1.3's per-record nonce (RFC 8446 §5.3): the IV XOR the sequence
    // number, left-padded; DTLS 1.2's ChaCha20 the same of epoch ‖ sequence
    void DtlsKeys::_nonce(uint64_t seq, uint8_t nonce[12]) const noexcept {
        std::memcpy(nonce, _iv, 12);
        for (int i = 0; i < 8; ++i) {
            nonce[4 + i] ^= uint8_t(seq >> (56 - 8 * i));
        }
    }

    size_t DtlsKeys::seal12(uint8_t type, uint16_t epoch, uint64_t seq, const uint8_t* in, size_t n, uint8_t* out) const noexcept {
        const size_t e = explicit_nonce12(_cipher);
        const uint64_t record_number = uint64_t(epoch) << 48 | (seq & DtlsMaxSequence);
        dtls_header12(out, type, Dtls12, epoch, seq, e + n + TagSize);
        // the additional data (RFC 6347 §4.1.2.1 with RFC 5246 §6.2.3.3):
        // epoch ‖ sequence, type, version, the plaintext's length
        uint8_t aad[13];
        for (int i = 0; i < 8; ++i) {
            aad[i] = uint8_t(record_number >> (56 - 8 * i));
        }
        aad[8] = type;
        aad[9] = uint8_t(Dtls12 >> 8);
        aad[10] = uint8_t(Dtls12);
        aad[11] = uint8_t(n >> 8);
        aad[12] = uint8_t(n);
        uint8_t nonce[12];
        uint8_t* body = out + DtlsHeader12;
        if (e) {
            // AES-GCM: the salt, then 8 explicit bytes the record carries: epoch ‖ sequence
            std::memcpy(nonce, _iv, 4);
            for (int i = 0; i < 8; ++i) {
                nonce[4 + i] = body[i] = uint8_t(record_number >> (56 - 8 * i));
            }
        } else {
            _nonce(record_number, nonce);
        }
        if (n && in != body + e) {
            sgcl::detail::move_bytes(body + e, in, n);
        }
        const auto room = room_of(body + e, n + TagSize);
        const auto plain = bytes_of(body + e, n);
        if (_chacha) {
            _chacha->seal_to(room, bytes_of(nonce, 12), plain, bytes_of(aad, 13));
        } else {
            _gcm->seal_to(room, bytes_of(nonce, 12), plain, bytes_of(aad, 13));
        }
        return DtlsHeader12 + e + n + TagSize;
    }

    optional<size_t> DtlsKeys::open12(uint8_t type, uint16_t epoch, uint64_t seq, const uint8_t* fragment, size_t n, uint8_t* out) const noexcept {
        const size_t e = explicit_nonce12(_cipher);
        if (n < e + TagSize) {
            return nullopt;
        }
        const size_t plain_size = n - e - TagSize;
        const uint64_t record_number = uint64_t(epoch) << 48 | (seq & DtlsMaxSequence);
        uint8_t aad[13];
        for (int i = 0; i < 8; ++i) {
            aad[i] = uint8_t(record_number >> (56 - 8 * i));
        }
        aad[8] = type;
        aad[9] = uint8_t(Dtls12 >> 8);
        aad[10] = uint8_t(Dtls12);
        aad[11] = uint8_t(plain_size >> 8);
        aad[12] = uint8_t(plain_size);
        uint8_t nonce[12];
        if (e) {
            std::memcpy(nonce, _iv, 4);
            std::memcpy(nonce + 4, fragment, 8);
        } else {
            _nonce(record_number, nonce);
        }
        const auto room = room_of(out, plain_size);
        const auto sealed = bytes_of(fragment + e, n - e);
        const bool ok = _chacha ? _chacha->open_to(room, bytes_of(nonce, 12), sealed, bytes_of(aad, 13)).has_value()
                                : _gcm->open_to(room, bytes_of(nonce, 12), sealed, bytes_of(aad, 13)).has_value();
        if (!ok) {
            return nullopt;
        }
        return plain_size;
    }

    void DtlsKeys::sn_mask(const uint8_t* ciphertext16, uint8_t mask[16]) const noexcept {
        if (chacha(_cipher)) {
            // the ChaCha20 block of counter ciphertext[0..3] (little-endian, as the state's words) and nonce ciphertext[4..15]
            const uint32_t counter = uint32_t(ciphertext16[0]) | uint32_t(ciphertext16[1]) << 8 | uint32_t(ciphertext16[2]) << 16 | uint32_t(ciphertext16[3]) << 24;
            crypto::chacha20 c(bytes_of(_sn_chacha, 32), bytes_of(ciphertext16 + 4, 12));
            c.seek(counter);
            uint8_t zero[16] = {};
            c.xor_key_stream(span<byte>(reinterpret_cast<byte*>(mask), 16), bytes_of(zero, 16));
            return;
        }
        crypto::detail::aes_encrypt_block(_sn_aes, ciphertext16, mask);
    }

    size_t DtlsKeys::seal13(uint8_t inner_type, uint64_t epoch, uint64_t seq, const uint8_t* in, size_t n, const uint8_t* cid, size_t cid_size, size_t padding,
                            uint8_t* out) const noexcept {
        // 001CSLEE: C when a connection id goes, S (16-bit sequence), L (length)
        const size_t header = 1 + cid_size + 2 + 2;
        const size_t inner = n + 1 + padding;
        out[0] = uint8_t(0x20 | (cid_size ? 0x10 : 0) | 0x08 | 0x04 | (epoch & 3));
        if (cid_size) {
            sgcl::detail::copy_bytes(out + 1, cid, cid_size);
        }
        out[1 + cid_size] = uint8_t(seq >> 8);
        out[2 + cid_size] = uint8_t(seq);
        out[3 + cid_size] = uint8_t((inner + TagSize) >> 8);
        out[4 + cid_size] = uint8_t(inner + TagSize);
        uint8_t* body = out + header;
        if (n && in != body) {
            sgcl::detail::move_bytes(body, in, n);
        }
        body[n] = inner_type;
        if (padding) {
            sgcl::detail::fill_bytes(body + n + 1, 0, padding);
        }
        uint8_t nonce[12];
        _nonce(seq, nonce);
        const auto room = room_of(body, inner + TagSize);
        const auto plain = bytes_of(body, inner);
        const auto aad = bytes_of(out, header);
        if (_chacha) {
            _chacha->seal_to(room, bytes_of(nonce, 12), plain, aad);
        } else {
            _gcm->seal_to(room, bytes_of(nonce, 12), plain, aad);
        }
        // the sequence number encrypted (§4.2.3); the ciphertext is at least 17 bytes (type and tag)
        uint8_t mask[16];
        sn_mask(body, mask);
        out[1 + cid_size] ^= mask[0];
        out[2 + cid_size] ^= mask[1];
        return header + inner + TagSize;
    }

    optional<size_t> DtlsKeys::open13(const uint8_t* header, size_t header_size, uint64_t seq, const uint8_t* ciphertext, size_t n, uint8_t* out,
                                      uint8_t& type) const noexcept {
        if (n < TagSize + 1) {
            return nullopt;
        }
        uint8_t nonce[12];
        _nonce(seq, nonce);
        const auto room = room_of(out, n - TagSize);
        const auto sealed = bytes_of(ciphertext, n);
        const auto aad = bytes_of(header, header_size);
        const bool ok = _chacha ? _chacha->open_to(room, bytes_of(nonce, 12), sealed, aad).has_value() : _gcm->open_to(room, bytes_of(nonce, 12), sealed, aad).has_value();
        if (!ok) {
            return nullopt;
        }
        // the inner type: the last byte that is not zero (RFC 8446 §5.4)
        size_t m = n - TagSize;
        while (m > 0 && out[m - 1] == 0) {
            --m;
        }
        if (m == 0) {
            return nullopt;
        }
        type = out[m - 1];
        return m - 1;
    }

    bool dtls_next_record(const uint8_t* p, size_t n, size_t& at, size_t cid_size, DtlsRecord& out) noexcept {
        if (at >= n) {
            return false;
        }
        const uint8_t* r = p + at;
        const size_t left = n - at;
        const uint8_t first = r[0];
        if ((first & 0xE0) == 0x20) {
            // DTLS 1.3's unified header (§4)
            const bool c = first & 0x10, s = first & 0x08, l = first & 0x04;
            if (c && cid_size == 0) {
                return false;   // a connection id where none was agreed
            }
            const size_t cid = c ? cid_size : 0;
            const size_t header = 1 + cid + (s ? 2 : 1) + (l ? 2 : 0);
            if (left < header) {
                return false;
            }
            size_t length = left - header;
            if (l) {
                length = size_t(r[header - 2]) << 8 | r[header - 1];
                if (length > left - header) {
                    return false;
                }
            }
            out.form = DtlsRecord::Form::unified;
            out.type = 0;
            out.epoch = first & 3;
            out.cid = c ? r + 1 : nullptr;
            out.cid_size = cid;
            out.seq = s ? (uint64_t(r[1 + cid]) << 8 | r[2 + cid]) : r[1 + cid];
            out.seq_bits = s ? 16 : 8;
            out.header = r;
            out.header_size = header;
            out.body = r + header;
            out.body_size = length;
            at += header + length;
            return true;
        }
        // DTLS 1.2's header (and the plaintext one of 1.3's first flights);
        // tls12_cid's (RFC 9146 §4) holds the connection id before the length
        const size_t cid = first == DtlsCidType ? cid_size : 0;
        if (first == DtlsCidType && cid_size == 0) {
            return false;
        }
        const size_t header = DtlsHeader12 + cid;
        if (left < header) {
            return false;
        }
        const size_t length = size_t(r[header - 2]) << 8 | r[header - 1];
        if (length > left - header) {
            return false;
        }
        const uint16_t version = uint16_t(r[1] << 8 | r[2]);
        if (version != Dtls12 && version != Dtls10) {
            return false;   // DTLS 1.0's version only on a first hello's record; anything else is no DTLS
        }
        out.form = cid ? DtlsRecord::Form::cid12 : DtlsRecord::Form::plain;
        out.type = first;
        out.epoch = uint16_t(r[3] << 8 | r[4]);
        uint64_t seq = 0;
        for (int i = 0; i < 6; ++i) {
            seq = seq << 8 | r[5 + i];
        }
        out.seq = seq;
        out.seq_bits = 48;
        out.header = r;
        out.header_size = header;
        out.body = r + header;
        out.body_size = length;
        out.cid = cid ? r + 11 : nullptr;
        out.cid_size = cid;
        at += header + length;
        return true;
    }
}
