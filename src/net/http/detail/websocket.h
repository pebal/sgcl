//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/array.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/vector.h>
#include <sgcl/net/http/websocket.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/compress/detail/deflate.h>
#include <sgcl/compress/detail/inflate.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/crypto/random.h>
#include <sgcl/encoding/base64.h>

#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

// The parts of WebSocket (RFC 6455) that do no I/O: a frame's header read
// and written, the mask, UTF-8 checked as it comes, the close frame's
// payload, the opening handshake's key, its checks on either side, and
// permessage-deflate (RFC 7692) over the compress module's DEFLATE. The
// connection (websocket.h) drives them.
namespace sgcl::inline v1::net::http::detail {
    using namespace sgcl::detail;

    // WsOpcode: in websocket.h (its inline sends name them)

    // A frame's header: the first two bytes, the extended length, the mask
    struct WsFrame {
        bool fin = false;
        bool rsv1 = false;            // permessage-deflate: the message is compressed (its first frame)
        WsOpcode opcode = WsOpcode::continuation;
        bool masked = false;
        uint32_t mask = 0;            // the key's four bytes, the first in the low byte
        uint64_t length = 0;
        size_t header = 0;            // the header's bytes, 2 to 14

        SGCL_INLINE_HOT bool control() const noexcept {
            return (uint8_t(opcode) & 0x8) != 0;
        }
    };

    // What a header's read came to: more bytes wanted, the header, or a
    // breach of the protocol (the close code to answer it with: 1002)
    enum class WsParse : uint8_t { more, frame, invalid };

    // The header at p[0, n): its fields, and what of the rules a frame
    // breaks (§5.2, §5.5): a reserved bit not negotiated, a reserved
    // opcode, a control frame fragmented or longer than 125 bytes, a mask
    // where none belongs or none where one must be (a server's frames
    // unmasked, a client's masked), a length whose top bit is set
    SGCL_API WsParse parse_ws_frame(const uint8_t* p, size_t n, bool expect_mask, bool deflate, WsFrame& f, const char*& why) noexcept;

    // A frame's header into out (at least 14 bytes): FIN, RSV1, the opcode,
    // the length in the fewest bytes (§5.2), the mask when there is one;
    // its size
    SGCL_INLINE_HOT size_t write_ws_header(uint8_t* out, bool fin, bool rsv1, WsOpcode op, uint64_t length, bool masked, uint32_t mask) noexcept {
        out[0] = uint8_t((fin ? 0x80 : 0) | (rsv1 ? 0x40 : 0) | uint8_t(op));
        const uint8_t m = masked ? 0x80 : 0;
        size_t h;
        if (length < 126) {
            out[1] = uint8_t(m | length);
            h = 2;
        } else if (length <= 0xFFFF) {
            out[1] = uint8_t(m | 126);
            out[2] = uint8_t(length >> 8);
            out[3] = uint8_t(length);
            h = 4;
        } else {
            out[1] = uint8_t(m | 127);
            for (int i = 0; i < 8; ++i) {
                out[2 + i] = uint8_t(length >> (56 - 8 * i));
            }
            h = 10;
        }
        if (masked) {
            out[h] = uint8_t(mask);
            out[h + 1] = uint8_t(mask >> 8);
            out[h + 2] = uint8_t(mask >> 16);
            out[h + 3] = uint8_t(mask >> 24);
            h += 4;
        }
        return h;
    }

    // The mask (§5.3) over p[0, n), the payload's byte `offset` the first:
    // a counted loop of words the compiler makes vector code; the same
    // call unmasks
    SGCL_API void ws_mask(uint8_t* p, size_t n, uint32_t mask, uint64_t offset) noexcept;

    // The masked copy of in[0, n) into out (apart from in), the payload's
    // first byte the first: one pass where a copy and ws_mask make two
    SGCL_API void ws_mask_copy(uint8_t* out, const uint8_t* in, size_t n, uint32_t mask) noexcept;

    // UTF-8 (RFC 3629) checked as it comes, a fragment at a time: a byte
    // that cannot come where it does fails at once (the fail-fast of
    // §8.1), and a message must end with no sequence open
    class Utf8Check {
    public:
        // false at the first byte that makes the text invalid
        bool feed(const uint8_t* p, size_t n) noexcept {
            size_t i = 0;
            while (i < n) {
                if (_need == 0) {
                    // ASCII, eight bytes at a time
                    while (i + 8 <= n) {
                        uint64_t w;
                        std::memcpy(&w, p + i, 8);
                        if (w & 0x8080808080808080ull) {
                            break;
                        }
                        i += 8;
                    }
                    if (i == n) {
                        break;
                    }
                    const uint8_t c = p[i++];
                    if (c < 0x80) {
                        continue;
                    }
                    if (c >= 0xC2 && c <= 0xDF) {
                        _need = 1;
                        _lo = 0x80;
                        _hi = 0xBF;
                    } else if (c >= 0xE0 && c <= 0xEF) {
                        _need = 2;
                        _lo = c == 0xE0 ? 0xA0 : 0x80;   // no overlong form
                        _hi = c == 0xED ? 0x9F : 0xBF;   // no surrogate
                    } else if (c >= 0xF0 && c <= 0xF4) {
                        _need = 3;
                        _lo = c == 0xF0 ? 0x90 : 0x80;   // no overlong form
                        _hi = c == 0xF4 ? 0x8F : 0xBF;   // nothing past U+10FFFF
                    } else {
                        return false;
                    }
                    continue;
                }
                const uint8_t c = p[i++];
                if (c < _lo || c > _hi) {
                    return false;
                }
                _lo = 0x80;
                _hi = 0xBF;
                --_need;
            }
            return true;
        }

        // whether the text so far ends where a character does
        SGCL_INLINE_HOT bool complete() const noexcept {
            return _need == 0;
        }

        SGCL_INLINE_HOT void reset() noexcept {
            _need = 0;
        }

    private:
        uint8_t _need = 0;
        uint8_t _lo = 0x80, _hi = 0xBF;
    };

    SGCL_INLINE_HOT bool valid_utf8(const uint8_t* p, size_t n) noexcept {
        Utf8Check c;
        return c.feed(p, n) && c.complete();
    }

    // A close code a frame may carry (§7.4): 1000-1003, 1007-1014 of the
    // registry, 3000-4999 for libraries and applications; never 1004-1006
    // and 1015, which are not sent
    SGCL_INLINE_HOT bool sendable_close_code(uint16_t code) noexcept {
        return (code >= 1000 && code <= 1003) || (code >= 1007 && code <= 1014) || (code >= 3000 && code <= 4999);
    }

    // A close frame's payload (§5.5.1): nothing, or a code and a reason in
    // UTF-8; the code 1005 when there is none. False for one byte, a code
    // that may not be sent, a reason that is not UTF-8
    SGCL_API bool parse_ws_close(const uint8_t* p, size_t n, uint16_t& code, std::string& reason) noexcept;

    // §1.3: the accept of a key, base64(SHA-1(key + the GUID))
    SGCL_API string ws_accept(std::string_view key) noexcept;

    // A client's key: 16 random bytes in base64 (§4.1)
    inline string ws_key() noexcept {
        array<byte, 16> r;
        crypto::random::fill(span<byte>(r.data(), r.size()));
        // rules-lint: ok K6: the Sec-WebSocket-Key, sent in clear
        return encoding::base64::standard.encode(span<const byte>(r.data(), r.size()));
    }

    // Whether a comma-separated field holds the token (without case)
    inline bool ws_has_token(const headers& h, std::string_view name, std::string_view token) noexcept {
        return HeadersAccess::has_token(h, name, token);
    }

    // The tokens of every field of the name, in order: "a, b", "c" gives
    // a, b, c
    SGCL_API std::vector<std::string> ws_tokens(const headers& h, std::string_view name) noexcept;

    // permessage-deflate's parameters (RFC 7692 §7.1), of an offer or of
    // the answer to one
    struct WsDeflateParams {
        bool server_no_context_takeover = false;
        bool client_no_context_takeover = false;
        int server_max_window_bits = 15;   // 0: given without a value (a client's)
        int client_max_window_bits = 15;   // 0: given without a value (a client's offer: "I can take one")
        bool client_max_window_bits_given = false;
        bool server_max_window_bits_given = false;
    };

    // One extension of a Sec-WebSocket-Extensions list ("permessage-deflate;
    // client_max_window_bits"): its parameters, when it is permessage-deflate
    // and every parameter is one RFC 7692 has, once, with a value it allows
    SGCL_API bool parse_ws_deflate(std::string_view ext, WsDeflateParams& p) noexcept;

    // The server's answer to a client's offers (each extension of the
    // list in order, RFC 7692 §5): the first permessage-deflate offer it
    // can take. Its compressor uses a 32 KB window, so an offer asking the
    // server for less (server_max_window_bits below 15) is declined; the
    // client's window may be any, since a decoder of 32 KB reads every
    // one. The answer: the offer's no_context_takeover parameters echoed
    SGCL_API optional<WsDeflateParams> choose_ws_deflate(const std::vector<std::string>& offers) noexcept;

    // The answer's text of the parameters taken
    SGCL_API std::string ws_deflate_answer(const WsDeflateParams& p) noexcept;

    // A direction of decompression: the inflater's state and its window
    // (two of DEFLATE's 32 KB and a match), about 82 KB
    struct WsInflater {
        compress::detail::InflateState state;
        std::vector<uint8_t> window;
        size_t pos = 0;
        bool ended = false;

        WsInflater()
        : window(2 * compress::detail::WindowSize + compress::detail::MaxMatch + 8) {
            state.reset();
        }

        // As made: the next message a stream of its own over an empty window
        SGCL_INLINE_HOT void reset() noexcept {
            state.reset();
            pos = 0;
            ended = false;
        }
    };

    // The states of the directions whose context is not kept
    // (no_context_takeover): taken for one message and given back, reset,
    // to a pool the process shares (gorilla's flate pools; Go's
    // sync.Pool), which keeps at most one of each per hardware thread. A
    // compression or a decompression is one call that never waits, so a
    // state is held only for that call: the pool holds what the threads
    // were using at once, never one per connection
    SGCL_API std::unique_ptr<compress::detail::Deflater> ws_take_deflater();
    SGCL_API void ws_give_deflater(std::unique_ptr<compress::detail::Deflater> d) noexcept;
    SGCL_API std::unique_ptr<WsInflater> ws_take_inflater();
    SGCL_API void ws_give_inflater(std::unique_ptr<WsInflater> i) noexcept;

    // permessage-deflate's two directions (RFC 7692 §7.2): a message
    // compressed by a sync flush with its last four bytes (00 00 FF FF)
    // taken off, and a message decompressed with them put back, each
    // direction's window kept from one message to the next unless its
    // no_context_takeover was agreed. The compressor at level 1, as Go's
    // and the browsers' are by default: speed over the last bytes. A
    // direction's state is made at its first message, never at the
    // handshake (a connection that agreed the extension and sends nothing
    // compressed holds none); a direction whose context is not kept
    // borrows it from the shared pool for the message alone
    class WsDeflate {
    public:
        SGCL_INLINE_HOT WsDeflate(bool reset_out, bool reset_in) noexcept
        : _reset_out(reset_out)
        , _reset_in(reset_in) {
        }

        // The message's compressed bytes
        SGCL_API void compress(const uint8_t* data, size_t n, std::vector<uint8_t>& out) noexcept;

        // The message's bytes appended to out, at most `limit` of them in
        // all: false for data that is not DEFLATE (corrupt), or past the
        // limit (`too_large` set)
        SGCL_API bool decompress(const uint8_t* in, size_t n, vector<byte>& out, size_t limit, bool& too_large) noexcept;

        // Whether a direction holds its state now (made, not borrowed)
        SGCL_INLINE_HOT bool holds_deflater() const noexcept {
            return (bool)_deflater;
        }

        SGCL_INLINE_HOT bool holds_inflater() const noexcept {
            return (bool)_inflater;
        }

    private:
        // in decoded into the window and appended to out; the input past a
        // last block's end is not read
        SGCL_API static bool _feed(WsInflater& z, const uint8_t* in, size_t n, vector<byte>& out, size_t limit, bool& too_large) noexcept;

        std::unique_ptr<compress::detail::Deflater> _deflater;   // the context kept: made at the first message
        std::unique_ptr<WsInflater> _inflater;                   // the same
        bool _reset_out;
        bool _reset_in;
    };

    // What the client's handshake checks of the server's answer (§4.1):
    // 101, Upgrade: websocket, Connection: upgrade, the accept of its key,
    // a subprotocol it offered (or none), an extension it offered; the
    // fault, or none
    struct WsAnswer {
        string subprotocol;
        optional<WsDeflateParams> deflate;
    };

    SGCL_API const char* check_ws_answer(int status, const headers& h, std::string_view key, const std::vector<std::string>& offered_protocols, bool offered_deflate,
                                       WsAnswer& out) noexcept;

    // What the server checks of a client's opening request (§4.2.1): GET,
    // HTTP/1.1, Upgrade: websocket, Connection: upgrade, a key of 16 bytes
    // in base64, version 13. The status to refuse it with (400, or 426
    // for another version) and why, or 0
    SGCL_API int check_ws_request(std::string_view method, int minor, const headers& h, const char*& why) noexcept;

    // Whether the Origin of a request is one the server takes: none (not
    // a browser), the request's own host, or one of `allowed` (a host, or
    // "*" for every one), as Go's gorilla checks it by default
    SGCL_API bool ws_origin_allowed(const headers& h, const std::vector<std::string>& allowed) noexcept;
}
