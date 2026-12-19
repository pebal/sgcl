//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/http/detail/h2/frame.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/expected.h>
#include <src/net/http/detail/h2/error.h>
#include <src/net/http/detail/h2/frame.h>

#include <cassert>
#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::net::http::detail::h2 {
    FrameHeader read_frame_header(const uint8_t* p) noexcept {
        FrameHeader h;
        h.length = uint32_t(p[0]) << 16 | uint32_t(p[1]) << 8 | p[2];
        h.type = p[3];
        h.flags = p[4];
        h.stream = (uint32_t(p[5]) << 24 | uint32_t(p[6]) << 16 | uint32_t(p[7]) << 8 | p[8]) & 0x7FFFFFFFu;
        return h;
    }

    namespace frame_detail {
        bool pad_length(const FrameHeader& h, const uint8_t*& p, size_t& n, size_t& pad, Error& e) noexcept {
            pad = 0;
            if (!h.has(flag::padded)) {
                return true;
            }
            if (n < 1) {
                e = connection_error(ErrorCode::frame_size_error, "a padded frame without its Pad Length");
                return false;
            }
            pad = p[0];
            ++p;
            --n;
            return true;
        }
    }

    expected<Parsed, Error> parse_frame(const uint8_t* bytes, size_t size, uint32_t max_frame_size) noexcept {
        using namespace frame_detail;
        Parsed out;
        if (size < FrameHeaderSize) {
            return out;
        }
        const FrameHeader h = read_frame_header(bytes);
        if (h.length > max_frame_size) {
            return unexpected(connection_error(ErrorCode::frame_size_error, "a frame longer than SETTINGS_MAX_FRAME_SIZE"));
        }
        if (size < FrameHeaderSize + h.length) {
            return out;
        }
        out.size = FrameHeaderSize + h.length;
        Frame& f = out.frame;
        f.header = h;
        const uint8_t* p = bytes + FrameHeaderSize;
        size_t n = h.length;
        Error e;
        size_t pad = 0;
        switch (FrameType(h.type)) {
        case FrameType::data:
            // §6.1
            if (h.stream == 0) {
                return unexpected(connection_error(ErrorCode::protocol_error, "DATA on stream 0"));
            }
            if (!pad_length(h, p, n, pad, e) || !unpad(pad, n, e)) {
                return unexpected(e);
            }
            f.payload = view(p, n);
            break;
        case FrameType::headers:
            // §6.2
            if (h.stream == 0) {
                return unexpected(connection_error(ErrorCode::protocol_error, "HEADERS on stream 0"));
            }
            if (!pad_length(h, p, n, pad, e)) {
                return unexpected(e);
            }
            if (h.has(flag::priority)) {
                if (n < 5) {
                    return unexpected(connection_error(ErrorCode::frame_size_error, "HEADERS too short for its priority"));
                }
                Priority pr;
                const uint32_t d = read32(p);
                pr.exclusive = (d >> 31) != 0;
                pr.depends_on = d & 0x7FFFFFFFu;
                pr.weight = p[4];
                // depending on itself is the stream's PROTOCOL_ERROR (§5.3.1),
                // but its field block must still be decoded (§4.3): the
                // frame is read and the connection gives the error
                f.priority = pr;
                p += 5;
                n -= 5;
            }
            if (!unpad(pad, n, e)) {
                return unexpected(e);
            }
            f.payload = view(p, n);
            break;
        case FrameType::priority: {
            // §6.3
            if (h.stream == 0) {
                return unexpected(connection_error(ErrorCode::protocol_error, "PRIORITY on stream 0"));
            }
            if (n != 5) {
                return unexpected(stream_error(h.stream, ErrorCode::frame_size_error, "PRIORITY of a length other than 5"));
            }
            Priority pr;
            const uint32_t d = read32(p);
            pr.exclusive = (d >> 31) != 0;
            pr.depends_on = d & 0x7FFFFFFFu;
            pr.weight = p[4];
            if (pr.depends_on == h.stream) {
                return unexpected(stream_error(h.stream, ErrorCode::protocol_error, "a stream that depends on itself"));
            }
            f.priority = pr;
            break;
        }
        case FrameType::rst_stream:
            // §6.4
            if (h.stream == 0) {
                return unexpected(connection_error(ErrorCode::protocol_error, "RST_STREAM on stream 0"));
            }
            if (n != 4) {
                return unexpected(connection_error(ErrorCode::frame_size_error, "RST_STREAM of a length other than 4"));
            }
            f.error_code = read32(p);
            break;
        case FrameType::settings:
            // §6.5
            if (h.stream != 0) {
                return unexpected(connection_error(ErrorCode::protocol_error, "SETTINGS on a stream"));
            }
            if (h.has(flag::ack)) {
                if (n != 0) {
                    return unexpected(connection_error(ErrorCode::frame_size_error, "a SETTINGS acknowledgement with a payload"));
                }
                break;
            }
            if (n % 6 != 0) {
                return unexpected(connection_error(ErrorCode::frame_size_error, "SETTINGS of a length not a multiple of 6"));
            }
            f.payload = view(p, n);
            for (size_t i = 0; i < f.settings_count(); ++i) {
                const Setting s = f.setting(i);
                switch (SettingId(s.id)) {
                case SettingId::enable_push:
                    if (s.value > 1) {
                        return unexpected(connection_error(ErrorCode::protocol_error, "SETTINGS_ENABLE_PUSH other than 0 or 1"));
                    }
                    break;
                case SettingId::initial_window_size:
                    if (s.value > LargestWindow) {
                        return unexpected(connection_error(ErrorCode::flow_control_error, "SETTINGS_INITIAL_WINDOW_SIZE past 2^31 - 1"));
                    }
                    break;
                case SettingId::max_frame_size:
                    if (s.value < DefaultMaxFrameSize || s.value > LargestMaxFrameSize) {
                        return unexpected(connection_error(ErrorCode::protocol_error, "SETTINGS_MAX_FRAME_SIZE outside 2^14 .. 2^24 - 1"));
                    }
                    break;
                default:
                    break;   // the others take any value; an unknown one is passed over
                }
            }
            break;
        case FrameType::push_promise:
            // §6.6: read; whether one may come at all is the connection's
            if (h.stream == 0) {
                return unexpected(connection_error(ErrorCode::protocol_error, "PUSH_PROMISE on stream 0"));
            }
            if (!pad_length(h, p, n, pad, e)) {
                return unexpected(e);
            }
            if (n < 4) {
                return unexpected(connection_error(ErrorCode::frame_size_error, "PUSH_PROMISE too short for its stream"));
            }
            f.promised_stream = read32(p) & 0x7FFFFFFFu;
            p += 4;
            n -= 4;
            if (!unpad(pad, n, e)) {
                return unexpected(e);
            }
            f.payload = view(p, n);
            break;
        case FrameType::ping:
            // §6.7
            if (h.stream != 0) {
                return unexpected(connection_error(ErrorCode::protocol_error, "PING on a stream"));
            }
            if (n != 8) {
                return unexpected(connection_error(ErrorCode::frame_size_error, "PING of a length other than 8"));
            }
            f.payload = view(p, 8);
            break;
        case FrameType::goaway:
            // §6.8
            if (h.stream != 0) {
                return unexpected(connection_error(ErrorCode::protocol_error, "GOAWAY on a stream"));
            }
            if (n < 8) {
                return unexpected(connection_error(ErrorCode::frame_size_error, "GOAWAY shorter than 8"));
            }
            f.last_stream = read32(p) & 0x7FFFFFFFu;
            f.error_code = read32(p + 4);
            f.payload = view(p + 8, n - 8);
            break;
        case FrameType::window_update:
            // §6.9
            if (n != 4) {
                return unexpected(connection_error(ErrorCode::frame_size_error, "WINDOW_UPDATE of a length other than 4"));
            }
            f.increment = read32(p) & 0x7FFFFFFFu;
            if (f.increment == 0) {
                return unexpected(h.stream == 0 ? connection_error(ErrorCode::protocol_error, "WINDOW_UPDATE of 0 on the connection")
                                                : stream_error(h.stream, ErrorCode::protocol_error, "WINDOW_UPDATE of 0 on a stream"));
            }
            break;
        case FrameType::continuation:
            // §6.10
            if (h.stream == 0) {
                return unexpected(connection_error(ErrorCode::protocol_error, "CONTINUATION on stream 0"));
            }
            f.payload = view(p, n);
            break;
        default:
            f.payload = view(p, n);   // an unknown type: passed over by the connection (§5.5)
            break;
        }
        return out;
    }
}
