//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <src/net/http/detail/h2/error.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>

// The frames of HTTP/2 (RFC 9113 §4, §6): the frame header, the ten frame
// types, each read into a view of its own bytes with the rules of §6
// checked — the stream identifier a type must or must not have, the
// lengths a type allows, padding, the settings' values (§6.5.2) — and
// written into a buffer. A frame longer than the SETTINGS_MAX_FRAME_SIZE in
// force is refused from its header alone, before its payload is waited for
// (§4.2). A frame of an unknown type is read and passed over (§4.1, §5.5).
//
// What a frame breaks is an Error: of the connection (GOAWAY, stream 0) or
// of one stream (RST_STREAM), with its code (§7). What depends on the state
// of the connection or of a stream (a frame on a closed stream, a
// CONTINUATION that does not follow its HEADERS, the flow-control windows)
// is the connection machine's to decide, not the reader's.
//
// Reading makes no copy: a Frame's payload is a view of the bytes given,
// valid while they are; it lives in a frame of the stack (a slice), never
// in an object that outlives the bytes.
namespace sgcl::inline v1::net::http::detail::h2 {
    enum class FrameType : uint8_t {
        data = 0x0,
        headers = 0x1,
        priority = 0x2,
        rst_stream = 0x3,
        settings = 0x4,
        push_promise = 0x5,
        ping = 0x6,
        goaway = 0x7,
        window_update = 0x8,
        continuation = 0x9,
    };

    // The flags of §6 (END_STREAM and ACK share a bit, each in its types)
    namespace flag {
        inline constexpr uint8_t end_stream = 0x1;
        inline constexpr uint8_t ack = 0x1;
        inline constexpr uint8_t end_headers = 0x4;
        inline constexpr uint8_t padded = 0x8;
        inline constexpr uint8_t priority = 0x20;
    }

    // §6.5.2
    enum class SettingId : uint16_t {
        header_table_size = 0x1,
        enable_push = 0x2,
        max_concurrent_streams = 0x3,
        initial_window_size = 0x4,
        max_frame_size = 0x5,
        max_header_list_size = 0x6,
    };

    inline constexpr size_t FrameHeaderSize = 9;
    inline constexpr uint32_t DefaultMaxFrameSize = 16384;          // 2^14 (§4.2)
    inline constexpr uint32_t LargestMaxFrameSize = (1u << 24) - 1;
    inline constexpr uint32_t LargestWindow = (1u << 31) - 1;       // §6.9.1
    inline constexpr uint32_t DefaultWindow = 65535;                // §6.9.2
    inline constexpr uint32_t DefaultHeaderTableSize = 4096;        // SETTINGS_HEADER_TABLE_SIZE's initial value (§6.5.2)

    // The connection preface of the client (§3.4), 24 bytes
    inline constexpr char Preface[] = "PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n";
    inline constexpr size_t PrefaceSize = sizeof(Preface) - 1;

    struct FrameHeader {
        uint32_t length = 0;     // 24 bits
        uint8_t type = 0;        // a FrameType, or an unknown one
        uint8_t flags = 0;
        uint32_t stream = 0;     // 31 bits, the reserved bit dropped (§4.1)

        SGCL_INLINE_HOT bool has(uint8_t f) const noexcept {
            return (flags & f) != 0;
        }
    };

    SGCL_API FrameHeader read_frame_header(const uint8_t* p) noexcept;

    SGCL_INLINE_HOT uint32_t read32(const uint8_t* p) noexcept {
        return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
    }

    // The priority of a HEADERS or PRIORITY frame (§5.3.2, §6.3): read and
    // checked, nothing done with it (§5.3: RFC 9113 leaves it to the peer)
    struct Priority {
        bool exclusive = false;
        uint32_t depends_on = 0;
        uint8_t weight = 0;      // the weight less 1
    };

    // One setting (§6.5.1)
    struct Setting {
        uint16_t id = 0;
        uint32_t value = 0;
    };

    // A frame read: its header and what its type carries. `payload` is the
    // DATA's data, the field block fragment of HEADERS, PUSH_PROMISE and
    // CONTINUATION (padding and priority taken off), the settings' entries,
    // PING's eight bytes, GOAWAY's debug data, an unknown type's payload
    struct Frame {
        FrameHeader header;
        span<const byte> payload;      // a view into the bytes parsed (DESIGN 827)
        optional<Priority> priority;
        uint32_t error_code = 0;       // RST_STREAM, GOAWAY
        uint32_t promised_stream = 0;  // PUSH_PROMISE
        uint32_t last_stream = 0;      // GOAWAY
        uint32_t increment = 0;        // WINDOW_UPDATE

        SGCL_INLINE_HOT FrameType type() const noexcept {
            return FrameType(header.type);
        }

        SGCL_INLINE_HOT bool known() const noexcept {
            return header.type <= uint8_t(FrameType::continuation);
        }

        SGCL_INLINE_HOT bool end_stream() const noexcept {
            return (type() == FrameType::data || type() == FrameType::headers) && header.has(flag::end_stream);
        }

        SGCL_INLINE_HOT bool end_headers() const noexcept {
            return (type() == FrameType::headers || type() == FrameType::push_promise || type() == FrameType::continuation) && header.has(flag::end_headers);
        }

        SGCL_INLINE_HOT bool ack() const noexcept {
            return (type() == FrameType::settings || type() == FrameType::ping) && header.has(flag::ack);
        }

        // HEADERS or PRIORITY naming its own stream as its dependency
        // (§5.3.1): PRIORITY is refused by the reader, HEADERS read for its
        // field block, the error then the connection's to give
        SGCL_INLINE_HOT bool self_dependent() const noexcept {
            return priority.has_value() && priority->depends_on == header.stream;
        }

        // SETTINGS: the entries, each six bytes
        SGCL_INLINE_HOT size_t settings_count() const noexcept {
            return payload.size() / 6;
        }

        SGCL_INLINE_HOT Setting setting(size_t i) const noexcept {
            const uint8_t* p = reinterpret_cast<const uint8_t*>(payload.data()) + 6 * i;
            return Setting{uint16_t(uint16_t(p[0]) << 8 | p[1]), read32(p + 2)};
        }
    };

    // A frame at the front of the bytes: `size` the bytes it takes (0 when
    // more are needed; the header alone is enough to refuse a frame too
    // long), `frame` what it carries
    struct Parsed {
        size_t size = 0;
        Frame frame;
    };

    namespace frame_detail {
        SGCL_INLINE_HOT span<const byte> view(const uint8_t* p, size_t n) noexcept {
            return span<const byte>(reinterpret_cast<const byte*>(p), n);
        }

        // Padding (§6.1, §6.2, §6.6): the Pad Length byte taken off the
        // front; a padded frame without it is too short (FRAME_SIZE_ERROR)
        SGCL_API bool pad_length(const FrameHeader& h, const uint8_t*& p, size_t& n, size_t& pad, Error& e) noexcept;

        // The padding taken off the end, after the fixed fields: padding
        // that reaches into them or past the payload is a PROTOCOL_ERROR
        // of the connection
        SGCL_INLINE_HOT bool unpad(size_t pad, size_t& n, Error& e) noexcept {
            if (pad > n) {
                e = connection_error(ErrorCode::protocol_error, "padding as long as the frame's payload");
                return false;
            }
            n -= pad;
            return true;
        }
    }

    // The frame at the front of `bytes`, its payload checked by §6; a frame
    // longer than max_frame_size is a FRAME_SIZE_ERROR of the connection
    // (§4.2) from its header alone
    [[nodiscard]] SGCL_API expected<Parsed, Error> parse_frame(const uint8_t* bytes, size_t size, uint32_t max_frame_size) noexcept;

    // --- writing ------------------------------------------------------------

    // Frames appended to a buffer the connection keeps (its counted Bytes,
    // hpack.h, as HPACK's encoder writes its blocks; a test's std::string);
    // the frame header
    // first, the payload after it. A payload past 2^24 - 1 and a stream
    // identifier past 2^31 - 1 are mistakes of the program (asserted in a
    // Debug build; the callers bound them: a body's frames by the peer's
    // SETTINGS_MAX_FRAME_SIZE, a field block split into CONTINUATIONs). A
    // PING's opaque data is its caller's 8 bytes
    template<class Out>
    class FrameWriter {
    public:
        SGCL_INLINE_HOT explicit FrameWriter(Out& out) noexcept
        : _out(&out) {
        }

        SGCL_INLINE_HOT void header(uint32_t length, FrameType type, uint8_t flags, uint32_t stream) noexcept {
            header(length, uint8_t(type), flags, stream);
        }

        SGCL_INLINE_HOT void header(uint32_t length, uint8_t type, uint8_t flags, uint32_t stream) noexcept {
            assert(length <= LargestMaxFrameSize && "an HTTP/2 frame's payload past 2^24 - 1");
            assert(stream <= 0x7FFFFFFFu && "an HTTP/2 stream identifier past 2^31 - 1");
            const char h[9] = {char(length >> 16), char(length >> 8), char(length), char(type), char(flags),
                               char((stream >> 24) & 0x7F), char(stream >> 16), char(stream >> 8), char(stream)};
            _out->append(h, 9);
        }

        SGCL_INLINE_HOT void data(uint32_t stream, const uint8_t* p, size_t n, bool end_stream) noexcept {
            assert(n <= LargestMaxFrameSize && "an HTTP/2 frame's payload past 2^24 - 1");
            header(uint32_t(n), FrameType::data, end_stream ? flag::end_stream : 0, stream);
            _append(p, n);
        }

        SGCL_INLINE_HOT void headers(uint32_t stream, const uint8_t* block, size_t n, bool end_stream, bool end_headers, const Priority* priority = nullptr) noexcept {
            const uint8_t flags = uint8_t((end_stream ? flag::end_stream : 0) | (end_headers ? flag::end_headers : 0) | (priority ? flag::priority : 0));
            assert(n <= LargestMaxFrameSize - (priority ? 5 : 0) && "an HTTP/2 frame's payload past 2^24 - 1");
            header(uint32_t(n + (priority ? 5 : 0)), FrameType::headers, flags, stream);
            if (priority) {
                _priority(*priority);
            }
            _append(block, n);
        }

        SGCL_INLINE_HOT void push_promise(uint32_t stream, uint32_t promised, const uint8_t* block, size_t n, bool end_headers) noexcept {
            assert(n <= LargestMaxFrameSize - 4 && "an HTTP/2 frame's payload past 2^24 - 1");
            header(uint32_t(4 + n), FrameType::push_promise, end_headers ? flag::end_headers : 0, stream);
            _u32(promised & 0x7FFFFFFFu);
            _append(block, n);
        }

        SGCL_INLINE_HOT void continuation(uint32_t stream, const uint8_t* block, size_t n, bool end_headers) noexcept {
            assert(n <= LargestMaxFrameSize && "an HTTP/2 frame's payload past 2^24 - 1");
            header(uint32_t(n), FrameType::continuation, end_headers ? flag::end_headers : 0, stream);
            _append(block, n);
        }

        SGCL_INLINE_HOT void priority(uint32_t stream, const Priority& p) noexcept {
            header(5, FrameType::priority, 0, stream);
            _priority(p);
        }

        SGCL_INLINE_HOT void rst_stream(uint32_t stream, ErrorCode code) noexcept {
            header(4, FrameType::rst_stream, 0, stream);
            _u32(uint32_t(code));
        }

        void settings(const Setting* s, size_t n) noexcept {
            assert(n <= LargestMaxFrameSize / 6 && "an HTTP/2 frame's payload past 2^24 - 1");
            header(uint32_t(6 * n), FrameType::settings, 0, 0);
            for (size_t i = 0; i < n; ++i) {
                _out->push_back(char(s[i].id >> 8));
                _out->push_back(char(s[i].id));
                _u32(s[i].value);
            }
        }

        SGCL_INLINE_HOT void settings_ack() noexcept {
            header(0, FrameType::settings, flag::ack, 0);
        }

        SGCL_INLINE_HOT void ping(const uint8_t data[8], bool ack) noexcept {
            header(8, FrameType::ping, ack ? flag::ack : 0, 0);
            _append(data, 8);
        }

        SGCL_INLINE_HOT void goaway(uint32_t last_stream, ErrorCode code, const uint8_t* debug = nullptr, size_t n = 0) noexcept {
            assert(n <= LargestMaxFrameSize - 8 && "an HTTP/2 frame's payload past 2^24 - 1");
            header(uint32_t(8 + n), FrameType::goaway, 0, 0);
            _u32(last_stream & 0x7FFFFFFFu);
            _u32(uint32_t(code));
            _append(debug, n);
        }

        SGCL_INLINE_HOT void window_update(uint32_t stream, uint32_t increment) noexcept {
            assert(increment <= LargestWindow && "an HTTP/2 WINDOW_UPDATE's increment past 2^31 - 1");   // 0 written by tests of a peer's error
            header(4, FrameType::window_update, 0, stream);
            _u32(increment & 0x7FFFFFFFu);
        }

    private:
        Out* _out;

        SGCL_INLINE_HOT void _append(const uint8_t* p, size_t n) noexcept {
            if (n) {
                _out->append(reinterpret_cast<const char*>(p), n);
            }
        }

        SGCL_INLINE_HOT void _priority(const Priority& p) noexcept {
            _u32((p.exclusive ? 0x80000000u : 0) | (p.depends_on & 0x7FFFFFFFu));
            _out->push_back(char(p.weight));
        }

        SGCL_INLINE_HOT void _u32(uint32_t v) noexcept {
            const char b[4] = {char(v >> 24), char(v >> 16), char(v >> 8), char(v)};
            _out->append(b, 4);
        }
    };
}
