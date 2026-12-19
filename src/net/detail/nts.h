//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): Network Time Security (RFC
// 8915) under net::ntp — the NTS-KE records (§4), the two AEADs, the
// extension fields of NTPv4 (§5, RFC 7822's framing), the cookies of §6's
// suggested format, the client's request and its reading of the answer, the
// server's answer. Pure functions over buffers, so that the fuzz harnesses
// and the tests reach them without sockets.
#include <sgcl/core/detail/api.h>
#include <sgcl/core/expected.h>
#include <sgcl/io/error.h>
#include <sgcl/net/ntp.h>
#include <sgcl/crypto/gcm_siv.h>
#include <sgcl/crypto/siv.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace sgcl::inline v1::net::ntp::detail {
    // ------------------------------------------------------------ constants
    inline constexpr uint16_t NtsProtocolNtpv4 = 0;
    inline constexpr uint16_t NtsAeadSivCmac256 = 15;    // RFC 5297, mandatory (RFC 8915 §4.1.5)
    inline constexpr uint16_t NtsAeadGcmSiv128 = 30;     // RFC 8452's AEAD_AES_128_GCM_SIV
    inline constexpr const char* NtsExporterLabel = "EXPORTER-network-time-security";
    inline constexpr uint16_t NtsKePort = 4460;

    // NTS-KE record types (§4.1)
    inline constexpr uint16_t NtsKeEnd = 0;
    inline constexpr uint16_t NtsKeNextProtocol = 1;
    inline constexpr uint16_t NtsKeError = 2;
    inline constexpr uint16_t NtsKeWarning = 3;
    inline constexpr uint16_t NtsKeAead = 4;
    inline constexpr uint16_t NtsKeCookie = 5;
    inline constexpr uint16_t NtsKeServer = 6;
    inline constexpr uint16_t NtsKePortRecord = 7;

    // NTP extension field types (§5)
    inline constexpr uint16_t NtsEfUniqueId = 0x0104;
    inline constexpr uint16_t NtsEfCookie = 0x0204;
    inline constexpr uint16_t NtsEfPlaceholder = 0x0304;
    inline constexpr uint16_t NtsEfAuthenticator = 0x0404;

    inline constexpr size_t NtsUniqueIdSize = 32;
    inline constexpr size_t NtsCookiesHeld = 8;          // §5.7: eight unused cookies kept
    inline constexpr size_t NtsMaxCookie = 1024;         // a cookie of a server longer than this is refused (ours: 102 bytes)
    inline constexpr size_t NtsMaxKeRequest = 16384;     // a KE request read at most (§4: at least 1024 must be taken)
    inline constexpr size_t NtsMaxKeResponse = 65536;    // a KE response read at most (§4: clients SHOULD take 65536)
    inline constexpr size_t NtsMaxPacket = 2048;         // an NTP datagram of NTS read at most (a full request is 988 bytes)

    // ------------------------------------------------------------ the AEADs
    // One of the two AEADs negotiated, keyed: AES-SIV-CMAC-256 (32-byte
    // key, a 16-byte nonce sent) or AES-128-GCM-SIV (16-byte key, 12-byte
    // nonce). Both put 16 bytes of tag beside the ciphertext; SIV's in front
    struct NtsAead {
        uint16_t id = 0;
        std::optional<crypto::aes_siv> siv;
        std::optional<crypto::aes_gcm_siv> gcm;

        // The key's length of an AEAD id, 0 for one not offered
        static size_t key_size(uint16_t id) noexcept {
            return id == NtsAeadSivCmac256 ? 32 : id == NtsAeadGcmSiv128 ? 16 : 0;
        }

        // N_REQ of §5.6: the nonce length a request must at least have padded
        static size_t nonce_required(uint16_t id) noexcept {
            return id == NtsAeadGcmSiv128 ? 12 : 16;
        }

        static size_t nonce_size(uint16_t id) noexcept {
            return id == NtsAeadGcmSiv128 ? 12 : 16;
        }

        // A key of the id's length; false otherwise
        SGCL_API bool set(uint16_t aead, const uint8_t* key, size_t n);

        bool ready() const noexcept {
            return siv.has_value() || gcm.has_value();
        }

        // ciphertext with its tag into out (n + 16 bytes)
        SGCL_API void seal(const uint8_t* nonce, size_t nonce_size, const uint8_t* aad, size_t aad_size, const uint8_t* in, size_t n, uint8_t* out) const;

        // false when it does not authenticate (out zeroed); out holds n - 16
        SGCL_API bool open(const uint8_t* nonce, size_t nonce_size, const uint8_t* aad, size_t aad_size, const uint8_t* in, size_t n, uint8_t* out) const;
    };

    // ------------------------------------------------------------ NTS-KE records (§4)
    struct NtsKeRecord {
        bool critical = false;
        uint16_t type = 0;
        const uint8_t* body = nullptr;
        size_t size = 0;
    };

    // The next record of [p, p + n) at `at`: false when the bytes there do
    // not hold a whole one (more must come, or the stream ended short)
    SGCL_API bool nts_ke_next(const uint8_t* p, size_t n, size_t& at, NtsKeRecord& r) noexcept;

    // Where a message of records ends: the offset past its End of Message,
    // 0 while it has not come whole. A stream read in parts walks on from
    // `from` (0 at its start), which is left at the first record not yet
    // whole: each record walked once, however small the parts
    SGCL_API size_t nts_ke_end(const uint8_t* p, size_t n, size_t& from) noexcept;

    inline size_t nts_ke_end(const uint8_t* p, size_t n) noexcept {
        size_t from = 0;
        return nts_ke_end(p, n, from);
    }

    SGCL_API void nts_ke_put(std::string& out, bool critical, uint16_t type, const void* body, size_t size);

    SGCL_API void nts_ke_put16(std::string& out, bool critical, uint16_t type, uint16_t value);

    // The client's request: NTPv4, the AEADs in preference order
    SGCL_API std::string nts_ke_request(const std::vector<uint16_t>& aeads);

    // What a server's KE response said
    struct NtsKeResult {
        uint16_t aead = 0;
        std::vector<std::string> cookies;
        std::string server;          // record 6; empty: none
        uint16_t port = 0;           // record 7; 0: none
    };

    // The response read: errc::nts_key_exchange with what was wrong (an
    // Error record's code, a Warning, an unknown critical record, no NTPv4,
    // no AEAD of those offered, no cookie, a malformed record)
    SGCL_API expected<NtsKeResult, io::error> nts_ke_read_response(const uint8_t* p, size_t n, const std::vector<uint16_t>& offered);

    // What a server's KE request asked: the AEAD chosen of those offered
    // (0: none in common), whether NTPv4 was among the protocols, and the
    // error code to answer with (-1: none; 0 unknown critical record, 1 bad
    // request)
    struct NtsKeRequest {
        uint16_t aead = 0;
        bool ntpv4 = false;
        int error = -1;
    };

    SGCL_API NtsKeRequest nts_ke_read_request(const uint8_t* p, size_t n) noexcept;

    // ------------------------------------------------------------ cookies (§6)
    // The keys a server seals its cookies under: by period number, the
    // current one and the two before it; derived from a shared secret by
    // HKDF-SHA256 (info: "sgcl nts cookie key" and the period's number) or
    // random, made when a period starts
    struct NtsCookieKeysState {
        std::mutex m;
        bool derived = false;
        // plain: the cookie pool's secret, a secret its holder zeroes (RULES 3.17), one key (DESIGN 886)
        std::vector<std::byte> secret;          // derived: the pool's secret (outside the managed heap: zeroed at the end)
        int64_t period_ns = 3600LL * 1000000000;
        struct Slot {
            uint32_t id = 0;
            bool used = false;
            std::unique_ptr<crypto::aes_siv> key;
        };
        Slot slots[3];
        uint32_t rotated = 0;                   // random keys: rotate()'s ids past the clock's

        SGCL_API ~NtsCookieKeysState();
    };

    // The key id of now
    SGCL_API uint32_t nts_period(const NtsCookieKeysState& k, int64_t now_ns) noexcept;

    // A cookie of the AEAD and its two keys: key id (4) || nonce (16) ||
    // AES-SIV(cookie key, nonce, aead id || C2S || S2C)
    SGCL_API std::string nts_cookie_seal(NtsCookieKeysState& k, int64_t now_ns, uint16_t aead, const uint8_t* c2s, const uint8_t* s2c, size_t key_size);

    // The cookie opened: its AEAD and keys; false for a cookie of an unknown
    // or expired key, or one that does not authenticate
    SGCL_API bool nts_cookie_open(NtsCookieKeysState& k, int64_t now_ns, const uint8_t* cookie, size_t n, uint16_t& aead, uint8_t* c2s, uint8_t* s2c, size_t& key_size);

    // ------------------------------------------------------------ the NTP packets (§5)
    // An extension field of a packet (RFC 7822): its type and its body
    struct NtsField {
        uint16_t type = 0;
        size_t at = 0;      // the field's start in the packet
        size_t length = 0;  // its whole length, header and padding included
        const uint8_t* body = nullptr;
        size_t size = 0;    // its body's (length - 4)
    };

    // The fields after the 48-byte header, in order; false when one does
    // not fit the packet or its length is not a multiple of 4 or below 4.
    // At most `max` read (a request has a fixed number of NTS fields)
    SGCL_API bool nts_fields(const uint8_t* p, size_t n, size_t start, std::vector<NtsField>& out, size_t max = 64);

    // The client's packet: header (48 bytes, transmit given), Unique
    // Identifier, the cookie, `placeholders` placeholders, the
    // Authenticator over all of it under C2S. Its size, 0 when it does not
    // fit `cap`
    SGCL_API size_t nts_request(uint8_t* out, size_t cap, uint64_t transmit, const uint8_t* uid, const std::string& cookie, size_t placeholders, const NtsAead& c2s);

    // A server's answer to an NTS request read by the client: the header's
    // checks as ntp_read's, the UID echoed, the Authenticator under S2C, the
    // cookies it carries. `nak`: a Kiss-o'-Death NTSN echoing the UID (not
    // authenticated, §5.7). A packet of none of those: errc::malformed
    // ("not authenticated"), to be waited past
    struct NtsReply {
        bool nak = false;
        std::vector<std::string> cookies;
    };

    SGCL_API expected<NtsReply, io::error> nts_read_reply(const uint8_t* p, size_t n, const uint8_t* uid, const NtsAead& s2c);

    // The server's side of a request with NTS fields: the answer (the
    // header ntp_answer writes, the UID echoed, the Authenticator under S2C
    // with 1 + placeholders new cookies, never larger than the request), or
    // a Kiss-o'-Death NTSN when the cookie or the authentication fails; 0
    // for a packet to drop (no UID, a malformed field, too short a nonce)
    SGCL_API size_t nts_answer(const uint8_t* in, size_t n, uint8_t* out, size_t cap, const NtpServerSettings& s, NtsCookieKeysState& keys, int64_t t2, int64_t t3);

    // Whether a request carries NTS fields at all (a UID, a cookie or an authenticator)
    SGCL_API bool nts_request_has_nts(const uint8_t* in, size_t n) noexcept;
}
