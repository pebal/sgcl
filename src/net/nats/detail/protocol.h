//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/crypto/secret.h>
#include <sgcl/net/nats/types.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/encoding/base32.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

// The client protocol of NATS (docs.nats.io, "Client Protocol"): the
// lines, the header block of NATS/1.0, the subjects, the nkeys
namespace sgcl::inline v1::net::nats::detail {
    // A subject's tokens: not empty, no white space; wildcards ("*" a token,
    // ">" the last) only where a subscription may have them
    SGCL_API bool nats_subject_valid(std::string_view s, bool wildcards) noexcept;

    // Whether a subscription's subject matches a message's
    SGCL_API bool nats_match(std::string_view filter, std::string_view subject) noexcept;

    SGCL_API bool nats_number(std::string_view t, uint64_t& out) noexcept;

    // A line's words split by spaces and tabs
    SGCL_API size_t nats_words(std::string_view line, std::string_view* out, size_t max) noexcept;

    // The header block of HPUB and HMSG: "NATS/1.0[ status[ text]]\r\n",
    // then "Name: value\r\n" lines, then an empty line
    SGCL_API bool nats_read_headers(std::string_view b, message& m);

    SGCL_API void nats_write_headers(std::string& out, const message& m);

    // A header's name or value fit to be sent: no CR or LF, a name without ':'
    SGCL_API bool nats_header_valid(const message& m) noexcept;

    // PUB or HPUB of a message
    // `block`: the header block made already (nats_write_headers), empty
    // for a message without headers
    SGCL_API void nats_write_pub(std::string& out, const message& m, const std::string& block);

    // The same with `data` in place of m's (a synchronous publication lends
    // the caller's bytes: m carries the subject, the reply and the headers)
    SGCL_API void nats_write_pub(std::string& out, const message& m, const std::string& block, span<const byte> data);

    SGCL_API void nats_write_pub(std::string& out, const message& m);

    // One unit of what a server sends: a message (MSG, HMSG), PING, PONG,
    // +OK, -ERR with its text, INFO with its JSON
    struct NatsFrame {
        enum class kind : uint8_t { msg, ping, pong, ok, err, info } k = kind::ok;
        uint64_t sid = 0;
        message m;
        std::string_view text;   // -ERR's text, INFO's JSON: a view of the buffer
    };

    inline constexpr size_t NatsLineMax = 64 * 1024 + 256;

    // The most a message from the server may hold, whatever its INFO
    // announces (max_payload): nats-server's own ceiling (its max_pending,
    // 64 MB by default, bounds max_payload). The client keeps
    // min(announced, this) as its limit, both ways
    inline constexpr size_t NatsPayloadCeiling = size_t(64) << 20;

    // A message's data from this size up is read into the message's own
    // string as it comes (IngressString), never gathered in the reader's
    // buffer and copied out: the buffer holds lines and small messages only
    inline constexpr size_t NatsStreamFrom = 32 * 1024;

    // The limit an INFO's max_payload sets: the announced value under the
    // ceiling above
    constexpr size_t nats_payload_limit(int64_t announced) noexcept {
        return uint64_t(announced) < NatsPayloadCeiling ? size_t(announced) : NatsPayloadCeiling;
    }

    // The line of a MSG or HMSG read: its sid, the payload's size (headers
    // and data) and the header block's (0 for MSG), the subject and the
    // reply (views of the buffer)
    struct NatsMsgHead {
        uint64_t sid = 0;
        uint64_t total = 0;
        uint64_t hlen = 0;
        bool hmsg = false;
        std::string_view subject;
        std::string_view reply;
    };

    // The MSG or HMSG line at the buffer's front: the line's size with its
    // CRLF; 0 when the front is no whole line of a MSG or HMSG; -1 for a
    // line that does not read or a payload past max_payload (why says how)
    SGCL_API long nats_msg_head(std::string_view b, size_t max_payload, NatsMsgHead& h, const char*& why) noexcept;

    // The unit at the buffer's front: the bytes it took; 0 when it is not
    // whole yet; -1 for bytes that break the protocol (why says how)
    SGCL_API long nats_parse(std::string_view b, size_t max_payload, NatsFrame& f, const char*& why);

    // nkeys (NATS's Ed25519 keys as text): base32 of a prefix byte, the 32
    // bytes and a CRC-16 (XMODEM) of them, little-endian
    SGCL_API uint16_t nats_crc16(const uint8_t* p, size_t n) noexcept;

    inline constexpr uint8_t NkeySeedPrefix = 18 << 3;   // 'S'
    inline constexpr uint8_t NkeyUserPrefix = 20 << 3;   // 'U'

    inline constexpr encoding::base32 NkeyBase32 = encoding::base32::standard.without_padding();

    // A user seed ("SU...") read: its 32 bytes of Ed25519 seed, in a secret
    // that zeroes itself (the text's decoding lies in wiping storage of the
    // call); nullopt for a seed of another kind, another length or a CRC
    // that does not match
    SGCL_API optional<crypto::secret<32>> nats_seed(std::string_view text, uint8_t& kind);

    // A public key of the kind as text: "U..." for a user
    SGCL_API string nats_public_key(uint8_t kind, span<const byte> key);

    // The nonce of INFO signed with the seed: the public key and the
    // signature (base64url without padding), as CONNECT sends them
    SGCL_API bool nats_sign_nonce(std::string_view seed_text, std::string_view nonce, string& public_key, string& signature);
}
