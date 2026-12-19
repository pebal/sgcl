//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): SNMP's messages — the PDUs and
// their variable bindings (RFC 3416), SNMPv2c's community message (RFC
// 1901), SNMPv3's message (RFC 3412 §6) with the User-based Security
// Model's parameters, keys, MACs and AES-CFB (RFC 3414, RFC 7860, RFC
// 3826). Pure functions over buffers: the fuzz harnesses and the tests
// reach them without sockets.
#include <sgcl/core/detail/api.h>
#include <sgcl/core/vector.h>
#include <sgcl/net/snmp/value.h>
#include <sgcl/crypto/secret.h>
#include <src/net/snmp/detail/ber.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace sgcl::inline v1::net::snmp::detail {
    inline constexpr size_t SnmpMaxMessage = 65507;      // a UDP datagram's most
    inline constexpr size_t SnmpMaxBindings = 4096;      // bindings of one PDU read at most (a 64 KB message holds ~4500 of 14 bytes)
    inline constexpr size_t SnmpMaxEngineId = 32;        // RFC 3411: SnmpEngineID (SIZE(5..32))
    inline constexpr size_t SnmpMaxUserName = 32;        // RFC 3414: (SIZE(0..32))
    inline constexpr int64_t SnmpMaxInt = 2147483647;
    inline constexpr uint32_t SnmpTimeWindow = 150;      // RFC 3414 §3.2 7)

    // ------------------------------------------------------------ PDUs
    struct SnmpPdu {
        uint8_t type = ber::get;
        int32_t request_id = 0;
        int32_t error_status = 0;   // GetBulk: non-repeaters
        int32_t error_index = 0;    // GetBulk: max-repetitions
        vector<variable> bindings;
    };

    SGCL_API void value_write(BerWriter& w, const value& v);

    // A value of a TLV: false for a tag no SMIv2 type has, or contents that do not fit it
    SGCL_API bool value_read(const BerItem& it, value& out);

    SGCL_API void pdu_write(BerWriter& w, const SnmpPdu& p);

    // The PDU of a TLV (its tag one of the PDUs'): false when it does not read, has more than max bindings, or a
    // name longer than an oid holds
    SGCL_API bool pdu_read(const BerItem& it, SnmpPdu& out, size_t max_bindings = SnmpMaxBindings);

    // ------------------------------------------------------------ SNMPv2c (RFC 1901)
    SGCL_API std::vector<uint8_t> v2c_encode(const std::string& community, const SnmpPdu& p);

    // version 1 (v2c) alone; v1's 0 and v3's 3 refused
    SGCL_API bool v2c_decode(const uint8_t* m, size_t n, std::string& community, SnmpPdu& p);

    // The version of a message (0 v1, 1 v2c, 3 v3); -1 for one that does not read
    SGCL_API int message_version(const uint8_t* m, size_t n) noexcept;

    // ------------------------------------------------------------ USM keys (RFC 3414 §2.6, A.2; RFC 7860; RFC 3826)
    SGCL_API size_t usm_hash_size(snmp::auth a) noexcept;      // the hash's (Kul's) length
    SGCL_API size_t usm_mac_size(snmp::auth a) noexcept;       // the MAC's on the wire: 12, 16, 24, 32, 48
    SGCL_API size_t usm_priv_key_size(snmp::privacy p) noexcept;

    // Ku: the hash of a megabyte of the password repeated (RFC 3414 A.2), the password read where it lies and
    // fed to the hash 64 bytes at a time from one chunk on the stack; the chunk and the hasher (its chaining
    // state and its block's buffer) zeroed after, the digest finished in place into the key, so no megabyte
    // buffer and no copy of the password or of the key stays behind; false for a password of fewer than 8
    // characters (RFC 3414 §11.2: and the empty one, which would repeat nothing). The key lands in a
    // secret_bytes, zeroed when it goes (DESIGN 773)
    SGCL_API bool usm_password_key(snmp::auth a, std::string_view password, crypto::secret_bytes& out);

    // Kul = H(Ku || engineID || Ku), the hasher that held Ku zeroed after, as above
    SGCL_API crypto::secret_bytes usm_localize(snmp::auth a, const crypto::secret_bytes& ku, const uint8_t* engine, size_t engine_size);

    // The privacy key of a user at an engine: its localized key, extended to the cipher's length by
    // draft-blumenthal-aes-usm (Kul || H(Kul) ...) or draft-reeder (Kul || localize(password_key(Kul)) ...), cut
    SGCL_API crypto::secret_bytes usm_priv_key(snmp::auth a, snmp::privacy p, const crypto::secret_bytes& priv_ku, const uint8_t* engine,
                                               size_t engine_size);

    // The keys of a user localized to one engine, in secret_bytes (zeroed when they go); a copy clones them
    struct UsmKeys {
        snmp::auth auth = snmp::auth::none;
        snmp::privacy privacy = snmp::privacy::none;
        crypto::secret_bytes auth_key;   // Kul
        crypto::secret_bytes priv_key;   // the cipher's key

        UsmKeys() = default;
        UsmKeys(UsmKeys&&) noexcept = default;
        UsmKeys& operator=(UsmKeys&&) noexcept = default;

        UsmKeys(const UsmKeys& o)
        : auth(o.auth), privacy(o.privacy), auth_key(o.auth_key.clone()), priv_key(o.priv_key.clone()) {
        }

        UsmKeys& operator=(const UsmKeys& o) {
            if (this != &o) {
                auth = o.auth;
                privacy = o.privacy;
                auth_key = o.auth_key.clone();
                priv_key = o.priv_key.clone();
            }
            return *this;
        }
    };

    // ------------------------------------------------------------ SNMPv3 (RFC 3412 §6, RFC 3414 §2.4)
    inline constexpr uint8_t SnmpFlagAuth = 1;
    inline constexpr uint8_t SnmpFlagPriv = 2;
    inline constexpr uint8_t SnmpFlagReportable = 4;

    struct SnmpV3 {
        int32_t msg_id = 0;
        int32_t max_size = 65507;
        uint8_t flags = 0;
        std::vector<uint8_t> engine_id;    // msgAuthoritativeEngineID
        uint32_t boots = 0;
        uint32_t time = 0;
        std::string user;
        std::vector<uint8_t> context_engine;
        std::string context_name;
        SnmpPdu pdu;
    };

    // The message, its auth parameters filled with the MAC and the scoped PDU encrypted when the flags say so;
    // `salt` the 64-bit counter of AES's IV (RFC 3826 §3.1.2.1). keys may be null for noAuthNoPriv
    SGCL_API std::vector<uint8_t> v3_encode(const SnmpV3& m, const UsmKeys* keys, uint64_t salt);

    // What a v3 message says before its security is checked
    struct SnmpV3Head {
        int32_t msg_id = 0;
        int32_t max_size = 0;
        uint8_t flags = 0;
        std::vector<uint8_t> engine_id;
        uint32_t boots = 0;
        uint32_t time = 0;
        std::string user;
        size_t auth_at = 0;               // the auth parameters' contents in the message
        size_t auth_n = 0;
        std::vector<uint8_t> priv;        // msgPrivacyParameters
        const uint8_t* data = nullptr;    // msgData: a ScopedPDU's TLV, or an encryptedPDU's contents
        size_t data_n = 0;
        bool encrypted = false;
    };

    // The header and the security parameters; false for a message that does not read (or not v3, not USM)
    SGCL_API bool v3_parse(const uint8_t* m, size_t n, SnmpV3Head& out);

    // The MAC of the message checked (its auth parameters zeroed in a copy), in constant time
    SGCL_API bool v3_authentic(const uint8_t* m, size_t n, const SnmpV3Head& h, const UsmKeys& keys);

    // The scoped PDU: decrypted when encrypted (keys' privacy), read; false when it does not decrypt or read
    SGCL_API bool v3_scoped(const SnmpV3Head& h, const UsmKeys* keys, SnmpV3& out);

    // AES-CFB-128 (RFC 3826 §3.1.3), in place
    SGCL_API void usm_aes_cfb(const crypto::secret_bytes& key, const uint8_t iv[16], uint8_t* data, size_t n, bool encrypt);
}
