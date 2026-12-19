//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/tls/detail/record.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/crypto/secure_zero.h>
#include <src/net/tls/detail/record.h>
#include <src/net/tls/detail/schedule.h>
#include <src/net/tls/detail/types.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>

namespace sgcl::inline v1::net::tls::detail {
    constinit std::atomic<void (*)(Cipher, const Secret&)> ZeroingProbe::installed{nullptr};
    constinit std::atomic<void (*)(const void*, size_t, ZeroingProbe::Kind)> ZeroingProbe::released{nullptr};
    constinit std::atomic<void (*)(const void*, size_t)> ZeroingProbe::derived{nullptr};

    RecordBlocks::Lists::~Lists() {
        for (auto* p : small) {
            delete[] p;
        }
        for (auto* p : large) {
            delete[] p;
        }
    }

    auto RecordFramer::room() noexcept -> span<byte> {
        _drop();
        if (!_data) {
            _data = RecordBlocks::take(RecordBlocks::Small);
            _cap = RecordBlocks::Small;
            _start = _end = _written = 0;
        }
        if (_start == _end) {
            _start = _end = 0;
        }
        // the record at the front: all of it must fit
        size_t need = HeaderSize;
        if (_end - _start >= HeaderSize) {
            const uint8_t* h = _data + _start;
            need = HeaderSize + (size_t(h[3]) << 8 | h[4]);
        }
        if (need > _cap - _start || (_cap == Capacity && _end + MaxRecord > _cap) || _end == _cap) {
            if (need > _cap) {
                _grow();
            } else if (_start > 0) {
                const size_t rest = _end - _start;
                sgcl::detail::move_bytes(_data, _data + _start, rest);   // to the front of the same block: may overlap
                crypto::detail::secure_zero(_data + rest, _end - rest);
                _start = 0;
                _end = rest;
            }
        }
        return room_of(_data + _end, _cap - _end);
    }

    auto RecordFramer::next() noexcept -> expected<span<byte>, Alert> {
        _drop();
        const size_t have = _end - _start;
        if (have < HeaderSize) {
            return span<byte>();
        }
        const uint8_t* h = _data + _start;
        if (h[0] < uint8_t(ContentType::change_cipher_spec) || h[0] > uint8_t(ContentType::application_data)) {
            return unexpected(record_alert(AlertDescription::unexpected_message, "a record of an unknown content type"));
        }
        const size_t length = size_t(h[3]) << 8 | h[4];
        if (length > MaxCiphertext) {
            return unexpected(record_alert(AlertDescription::record_overflow, "a record over 2^14 + 256 bytes"));
        }
        if (have < HeaderSize + length) {
            return span<byte>();
        }
        _taken = HeaderSize + length;
        return room_of(_data + _start, _taken);
    }

    void RecordFramer::_grow() noexcept {
        uint8_t* d = RecordBlocks::take(Capacity);
        const size_t rest = _end - _start;
        sgcl::detail::copy_bytes(d, _data + _start, rest);
        RecordBlocks::give(_data, _cap, _written);
        _data = d;
        _cap = Capacity;
        _start = 0;
        _end = _written = rest;
    }

    auto HandshakeAssembler::push(span<const byte> fragment, Epoch epoch) noexcept -> expected<void, Alert> {
        _drop();
        if (fragment.empty()) {
            return unexpected(record_alert(AlertDescription::unexpected_message, "an empty handshake fragment"));
        }
        if (_end > _start && epoch != _epoch) {
            return unexpected(record_alert(AlertDescription::unexpected_message, "a handshake message spans a change of keys"));
        }
        _epoch = epoch;
        if (!_buffer) {
            _buffer = std::make_unique<SecureBuffer>(MaxPlaintext);   // for as long as a message is held
        }
        // Move what is left to the front, then append
        if (_start > 0) {
            const size_t rest = _end - _start;
            sgcl::detail::move_bytes(_buffer->data(), _buffer->data() + _start, rest);   // to the front of the same buffer: may overlap
            crypto::detail::secure_zero(_buffer->data() + rest, _end - rest);
            _start = 0;
            _end = rest;
        }
        _buffer->reserve(_end + fragment.size(), _end);
        sgcl::detail::copy_bytes(_buffer->data() + _end, fragment.data(), fragment.size());
        _end += fragment.size();
        // Every header now whole, checked before more is buffered
        size_t at = _start;
        while (_end - at >= 4) {
            const uint8_t* h = _buffer->data() + at;
            const size_t length = size_t(h[1]) << 16 | size_t(h[2]) << 8 | h[3];
            const size_t limit = h[0] == uint8_t(HandshakeType::certificate) ? MaxCertificate : MaxMessage;
            if (length > limit) {
                return unexpected(record_alert(AlertDescription::illegal_parameter, "a handshake message over the size limit"));
            }
            if (_end - at < 4 + length) {
                break;
            }
            at += 4 + length;
        }
        return {};
    }

    auto HandshakeAssembler::next() noexcept -> optional<span<const byte>> {
        _drop();
        const size_t have = _end - _start;
        if (have < 4) {
            return nullopt;
        }
        const uint8_t* h = _buffer->data() + _start;
        const size_t length = size_t(h[1]) << 16 | size_t(h[2]) << 8 | h[3];
        if (have < 4 + length) {
            return nullopt;
        }
        _taken = 4 + length;
        return bytes_of(h, _taken);
    }
}
