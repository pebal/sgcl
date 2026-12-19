//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/net/grpc/error.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/checked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/vector.h>

#include <cstddef>
#include <cstdint>

// The framing of gRPC's messages (PROTOCOL-HTTP2: Length-Prefixed-Message):
// a byte of flags (bit 0: compressed; gRPC-Web's bit 7: the trailer), four
// bytes of the length, big-endian, then the message. A message is read only
// once whole, and its length is checked against the limit on its prefix,
// before a byte of it is kept. gRPC-Web (PROTOCOL-WEB) ends the body with a
// frame of flag 0x80 holding the trailer as lines of "name: value\r\n", and
// its -text form is the whole body in base64, decoded four characters at a
// time (a sender may pad every chunk it flushes).
namespace sgcl::inline v1::net::grpc::detail {
    using namespace sgcl::detail;

    inline constexpr uint8_t FlagCompressed = 0x01;
    inline constexpr uint8_t FlagTrailer = 0x80;
    inline constexpr size_t PrefixSize = 5;

    // The most a frame's length (four bytes) carries
    inline constexpr uint64_t MaxFrameBody = 0xFFFFFFFFu;

    // The size a message is refused past (resource_exhausted, before
    // anything is written): max_send (0: none) within what a frame's length
    // carries, so that a message of 4 GiB or more is refused, never framed
    // with its length cut to 32 bits
    constexpr uint64_t send_limit(size_t max_send) noexcept {
        return max_send && uint64_t(max_send) < MaxFrameBody ? uint64_t(max_send) : MaxFrameBody;
    }

    // A message framed: the prefix, then the payload (gzip'd when asked
    // and the bytes are worth it)
    SGCL_API vector<byte> frame(span<const byte> payload, bool gzip, uint8_t extra_flags = 0);

    // A message of a streaming call framed as frame() frames it, waiting to
    // be read into the HTTP/2 stream's body (RequestStream::_pending), in
    // counted plain memory (src/core/detail/counted_memory.h, DESIGN 1399,
    // 1402): the stream's alone, given back once it is read out (the message
    // sent) and when the stream's requests end, and counted by the
    // collector's wake rule while it is held. Its making, reading and
    // release lie in the library (frame.cpp), where the counted allocator is
    class PendingFrame {
    public:
        PendingFrame() noexcept = default;
        PendingFrame(const PendingFrame&) = delete;
        PendingFrame& operator=(const PendingFrame&) = delete;

        ~PendingFrame() {
            let_go();
        }

        // The payload framed in place of what was held (gzip'd when asked
        // and the bytes are worth it, as frame() does)
        SGCL_API void assign(span<const byte> payload, bool gzip);

        // Up to out.size() bytes of what is left copied into out: their
        // count; the block given back once all is read
        SGCL_API size_t take(span<byte> out) noexcept;

        // Whether nothing is left to read
        bool empty() const noexcept {
            return _at == _size;
        }

        // Emptied and the block given back (in the library: once a message,
        // at its last byte, or at the stream's end)
        SGCL_API void let_go() noexcept;

    private:
        byte* _data = nullptr;
        size_t _size = 0;
        size_t _at = 0;
    };

    // One frame taken out of the bytes that came
    struct Frame {
        uint8_t flags = 0;
        vector<byte> payload;
    };

    // The frames of a stream of bytes, as the bytes come: feed() what was
    // read, next() a frame once whole. A length past `limit` (0: none) is
    // resource_exhausted on its prefix; a payload with the compressed flag
    // is gunzip'd, bounded by the same limit, when the stream's coding is
    // gzip, and internal when the stream has no coding. The bytes of a
    // payload go straight into its own vector, sized from the prefix as far
    // as the bytes there are back it (IngressReserve: what has come, and
    // 64 KB more): a payload here whole gets its size at once, one that
    // comes in pieces doubles as they come. A prefix alone, which anyone
    // can send, costs 64 KB, not its length (4 MB at the default limit,
    // times the streams of a connection)
    class Deframer {
    public:
        SGCL_INLINE_HOT explicit Deframer(size_t limit = 0) noexcept
        : _limit(limit) {
        }

        SGCL_INLINE_HOT void set_limit(size_t limit) noexcept {
            _limit = limit;
        }

        // The stream's grpc-encoding: gzip (true) or identity
        SGCL_INLINE_HOT void set_gzip(bool on) noexcept {
            _gzip = on;
        }

        SGCL_API void feed(span<const byte> data);

        // The rest of the payload being filled, for a reader that reads
        // straight into it (then taken(n)); empty between payloads
        SGCL_INLINE_HOT slice<byte> room() {
            if (_head_n < PrefixSize || _error || _got == _want) {
                return slice<byte>();
            }
            if (_got == _payload.size()) {
                _grow();
            }
            return _payload.as_slice().subspan(_got);
        }

        // n bytes read into room()
        SGCL_INLINE_HOT void taken(size_t n) {
            _got += n;
            if (_got == _want) {
                _complete();
            }
        }

        // A whole frame, nullopt while one is not; or the error
        SGCL_API expected<optional<Frame>, error> next();

        // Bytes taken that make no whole frame yet (a stream that ended there was cut)
        SGCL_INLINE_HOT size_t pending() const noexcept {
            return _head_n == PrefixSize ? PrefixSize + _got : _head_n;
        }

    private:
        // Twice what has come (64 KB more at least), never past the prefix's length
        void _grow() {
            _payload.resize(IngressReserve{.declared = _want}.next(_got));
        }

        SGCL_API void _complete();

        uint8_t _head[PrefixSize] = {};
        size_t _head_n = 0;           // the prefix's bytes taken
        vector<byte> _payload;        // the payload being filled, the prefix's length or less while it grows
        size_t _want = 0;             // the prefix's length
        size_t _got = 0;
        // The frames whole and not yet taken, from _ready_at on: a list,
        // not a deque, whose first block (4 KB) was made again for every
        // message of a call that takes each as it comes (the deque lets its
        // blocks go when it is empty: 12 KB a message of 5 bytes in
        // grpc_frame_fuzz's run of 2026-10-15). Emptied, it keeps its room
        // up to ReadyKeep frames, more given back (a burst's room); fed
        // while frames wait, the taken ones are dropped from its front when
        // they are half of it (_complete)
        static constexpr size_t ReadyKeep = 16;
        vector<Frame> _ready;
        size_t _ready_at = 0;
        optional<error> _error;       // a prefix refused: given once the frames before it are taken
        size_t _limit;
        bool _gzip = false;
    };

    // gRPC-Web's trailer frame: the fields as "name: value\r\n" lines
    SGCL_API vector<byte> web_trailer(const http::headers& fields);

    // And read: the lines of the payload of a trailer frame (\r\n or \n
    // between them), each name and its value trimmed; nullopt for a line
    // with no colon or a name that is not a token
    SGCL_API optional<http::headers> parse_web_trailer(span<const byte> payload);

    // gRPC-Web's -text body as it comes: base64 in groups of four
    // characters, each group decoded on its own (a group may end in its
    // padding wherever a sender flushed); the characters of a group not
    // yet whole kept for the next feed. Whitespace between the groups is
    // skipped. false for a character outside the alphabet
    class TextDecoder {
    public:
        SGCL_API bool feed(span<const byte> data, vector<byte>& out);

        // Characters left that make no whole group (a body that ended there was cut)
        SGCL_INLINE_HOT size_t pending() const noexcept {
            return _n;
        }

    private:
        SGCL_API bool _flush(vector<byte>& out);

        char _group[4] = {};
        size_t _n = 0;
    };

    // The -text form of bytes to send: base64, padded (each flush its own
    // groups, which TextDecoder and every gRPC-Web client read)
    SGCL_API vector<byte> web_text(span<const byte> data);
}
