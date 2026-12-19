//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/amqp/detail/codec.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/string.h>
#include <sgcl/net/amqp/types.h>
#include <src/net/amqp/detail/codec.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace sgcl::inline v1::net::amqp::detail {
    void AmqpWriter::bit(bool v) {
        if (_nbits == 8) {
            _flush_bits();
        }
        _bits |= uint8_t(v) << _nbits;
        ++_nbits;
    }

    void AmqpWriter::properties(const amqp::properties& p) {
        uint16_t flags = 0;
        flags |= uint16_t(!p.content_type.empty()) << 15;
        flags |= uint16_t(!p.content_encoding.empty()) << 14;
        flags |= uint16_t(!p.headers.empty()) << 13;
        flags |= uint16_t(p.delivery_mode != delivery_mode::none) << 12;
        flags |= uint16_t(p.priority != 0) << 11;
        flags |= uint16_t(!p.correlation_id.empty()) << 10;
        flags |= uint16_t(!p.reply_to.empty()) << 9;
        flags |= uint16_t(!p.expiration.empty()) << 8;
        flags |= uint16_t(!p.message_id.empty()) << 7;
        flags |= uint16_t(p.timestamp.has_value()) << 6;
        flags |= uint16_t(!p.type.empty()) << 5;
        flags |= uint16_t(!p.user_id.empty()) << 4;
        flags |= uint16_t(!p.app_id.empty()) << 3;
        u16(flags);
        if (flags & 0x8000) shortstr(p.content_type.as_string_view());
        if (flags & 0x4000) shortstr(p.content_encoding.as_string_view());
        if (flags & 0x2000) table(p.headers);
        if (flags & 0x1000) u8(uint8_t(p.delivery_mode));
        if (flags & 0x0800) u8(p.priority);
        if (flags & 0x0400) shortstr(p.correlation_id.as_string_view());
        if (flags & 0x0200) shortstr(p.reply_to.as_string_view());
        if (flags & 0x0100) shortstr(p.expiration.as_string_view());
        if (flags & 0x0080) shortstr(p.message_id.as_string_view());
        if (flags & 0x0040) u64(uint64_t(p.timestamp->unix_seconds()));
        if (flags & 0x0020) shortstr(p.type.as_string_view());
        if (flags & 0x0010) shortstr(p.user_id.as_string_view());
        if (flags & 0x0008) shortstr(p.app_id.as_string_view());
    }

    bool AmqpReader::bit() noexcept {
        if (_nbits == 0 || _nbits == 8) {
            if (_at >= _b.size()) {
                ok = false;
                return false;
            }
            _bits = uint8_t(_b[_at++]);
            _nbits = 0;
        }
        return (_bits >> _nbits++) & 1;
    }

    auto AmqpReader::properties() -> amqp::properties {
        amqp::properties p;
        uint16_t flags = u16();
        if (flags & 1) {
            ok = false;   // a second flags word: none of the basic class's properties needs one
            return p;
        }
        if (flags & 0x8000) p.content_type = string(shortstr());
        if (flags & 0x4000) p.content_encoding = string(shortstr());
        if (flags & 0x2000) p.headers = table();
        if (flags & 0x1000) p.delivery_mode = amqp::delivery_mode(u8());
        if (flags & 0x0800) p.priority = u8();
        if (flags & 0x0400) p.correlation_id = string(shortstr());
        if (flags & 0x0200) p.reply_to = string(shortstr());
        if (flags & 0x0100) p.expiration = string(shortstr());
        if (flags & 0x0080) p.message_id = string(shortstr());
        if (flags & 0x0040) p.timestamp = amqp_time(u64());
        if (flags & 0x0020) p.type = string(shortstr());
        if (flags & 0x0010) p.user_id = string(shortstr());
        if (flags & 0x0008) p.app_id = string(shortstr());
        if (flags & 0x0004) (void)shortstr();   // cluster-id, deprecated
        return p;
    }

    auto AmqpReader::_take(size_t n) noexcept -> std::string_view {
        if (!ok || _b.size() - _at < n) {
            ok = false;
            _at = _b.size();
            return {};
        }
        auto r = _b.substr(_at, n);
        _at += n;
        return r;
    }

    int amqp_frame_head(std::string_view b, uint8_t& type, uint16_t& channel, uint32_t& size) noexcept {
        if (b.size() < 7) {
            return 0;
        }
        type = uint8_t(b[0]);
        channel = uint16_t(uint8_t(b[1]) << 8 | uint8_t(b[2]));
        size = uint32_t(uint8_t(b[3])) << 24 | uint32_t(uint8_t(b[4])) << 16 | uint32_t(uint8_t(b[5])) << 8 | uint8_t(b[6]);
        return 1;
    }

    size_t amqp_method_begin(std::string& out, uint16_t channel, uint32_t method) {
        size_t at = out.size();
        char h[11] = {char(FrameMethod), char(channel >> 8), char(channel), 0, 0, 0, 0, char(method >> 24), char(method >> 16), char(method >> 8), char(method)};
        out.append(h, 11);
        return at;
    }

    void amqp_frame_end(std::string& out, size_t at) {
        uint32_t size = uint32_t(out.size() - at - 7);
        out[at + 3] = char(size >> 24);
        out[at + 4] = char(size >> 16);
        out[at + 5] = char(size >> 8);
        out[at + 6] = char(size);
        out += char(FrameEnd);
    }

    AmqpContent amqp_content(std::string& out, uint16_t channel, const amqp::properties& p, std::string_view body, uint32_t frame_max) {
        const uint32_t limit = frame_max == 0 ? uint32_t(131072) : frame_max < FrameMin ? FrameMin : frame_max;
        size_t at = out.size();
        char h[7] = {char(FrameHeader), char(channel >> 8), char(channel), 0, 0, 0, 0};
        out.append(h, 7);
        AmqpWriter w(out);
        w.u16(60);
        w.u16(0);
        w.u64(body.size());
        w.properties(p);
        if (w.cut()) {
            return AmqpContent::too_long;   // a property past a shortstr: refused before the body is copied
        }
        amqp_frame_end(out, at);
        if (out.size() - at > limit) {
            return AmqpContent::too_big;
        }
        const size_t chunk = size_t(limit) - 8;
        for (size_t off = 0; off < body.size(); off += chunk) {
            size_t n = body.size() - off < chunk ? body.size() - off : chunk;
            size_t b = out.size();
            char bh[7] = {char(FrameBody), char(channel >> 8), char(channel), 0, 0, 0, 0};
            out.append(bh, 7);
            out.append(body.data() + off, n);
            amqp_frame_end(out, b);
        }
        return AmqpContent::ok;
    }
}
