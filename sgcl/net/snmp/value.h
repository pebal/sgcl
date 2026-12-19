//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/net/ip.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/encoding/asn1.h>

#include <cstdint>

namespace sgcl::inline v1::net::snmp {
    // An OBJECT IDENTIFIER: encoding's, a 64-byte value whose literals are
    // checked at compile time (snmp::oid("1.3.6.1.2.1.1.5.0")), ordered arc
    // by arc; 63 bytes of BER at most (about 50 arcs of typical size)
    using oid = encoding::asn1::oid;

    // The types of SMIv2's values (RFC 2578, RFC 3416 §3), and the
    // exceptions of a GET's answer
    enum class type : uint8_t {
        integer,
        octet_string,
        null,
        object_identifier,
        ip_address,
        counter32,
        gauge32,
        timeticks,
        opaque,
        counter64,
        no_such_object,
        no_such_instance,
        end_of_mib_view
    };

    // A value of a variable binding: an immutable value of any of the types
    // (its bytes, for the strings and the OID, in a vector of its own)
    class value {
    public:
        value() noexcept = default;   // null

        SGCL_API static value integer(int32_t v) noexcept;
        SGCL_API static value octets(span<const byte> bytes);            // OCTET STRING
        SGCL_API static value text(string_view s);                       // OCTET STRING of the text's bytes
        SGCL_API static value object_id(const oid& id);
        SGCL_API static value ip(const ip_address& a);                   // IpAddress: IPv4 alone (invalid_argument)
        SGCL_API static value counter32(uint32_t v) noexcept;
        SGCL_API static value gauge32(uint32_t v) noexcept;              // also Unsigned32
        SGCL_API static value timeticks(uint32_t hundredths) noexcept;
        SGCL_API static value counter64(uint64_t v) noexcept;
        SGCL_API static value opaque(span<const byte> bytes);
        SGCL_API static value exception(snmp::type t) noexcept;          // noSuchObject, noSuchInstance, endOfMibView

        SGCL_INLINE_HOT snmp::type type() const noexcept {
            return _t;
        }

        // noSuchObject, noSuchInstance, endOfMibView
        SGCL_INLINE_HOT bool is_exception() const noexcept {
            return _t == snmp::type::no_such_object || _t == snmp::type::no_such_instance || _t == snmp::type::end_of_mib_view;
        }

        // integer, counter32, gauge32, timeticks; counter64 below 2^63
        SGCL_API optional<int64_t> as_int() const noexcept;

        // the counters, gauge, timeticks, a non-negative integer
        SGCL_API optional<uint64_t> as_unsigned() const noexcept;

        // an OCTET STRING's bytes as they are
        SGCL_API optional<string> as_text() const;

        // OCTET STRING, Opaque; empty otherwise
        SGCL_API slice<const byte> as_bytes() const noexcept;

        SGCL_API optional<oid> as_oid() const noexcept;
        SGCL_API optional<ip_address> as_ip() const noexcept;

        // net-snmp's: "INTEGER: 5", "STRING: \"eth0\"", "Timeticks: (4711) 0:00:47.11", "Counter64: 7"
        SGCL_API string to_string() const;

        SGCL_API friend bool operator==(const value& a, const value& b) noexcept;

    private:
        snmp::type _t = snmp::type::null;
        uint64_t _n = 0;          // the numbers (an integer's two's complement)
        vector<byte> _b;          // OCTET STRING, Opaque, IpAddress (4), an OID's BER content
    };

    // A variable binding: a name and its value
    struct variable {
        oid name;
        snmp::value value;

        friend bool operator==(const variable&, const variable&) noexcept = default;
    };

    // USM's protocols (RFC 3414, RFC 7860; RFC 3826, and for the AES keys
    // longer than 128 bits draft-blumenthal-aes-usm's (net-snmp's
    // "AES-192"/"AES-256") or draft-reeder-snmpv3-usm-3desede's (Cisco's,
    // net-snmp's "AES-256-C") key extension). HMAC-MD5 and DES not offered
    enum class auth : uint8_t { none, sha1, sha224, sha256, sha384, sha512 };
    enum class privacy : uint8_t { none, aes128, aes192, aes256, aes192_cisco, aes256_cisco };

    // A USM user (RFC 3414): its name and its passwords, made keys at first
    // use (RFC 3414 §2.6: a megabyte of the hash) and localized to each
    // engine. The passwords are secrets (crypto::secret_text, DESIGN 773): a
    // literal or a designated initializer sets one, a string by name,
    // crypto::secret_text(s); a copy of the user copies them with it, each
    // copy its own zeroed storage; the client, agent and receiver read them
    // once, for the keys, and keep only the keys (zeroed when their state goes)
    struct user {
        string name;
        snmp::auth auth = auth::none;
        crypto::secret_text auth_password;       // at least 8 characters (RFC 3414 §11.2)
        snmp::privacy privacy = privacy::none;   // needs auth
        crypto::secret_text privacy_password;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::snmp::value) == 40);
    static_assert(alignof(sgcl::net::snmp::value) == 8);
    static_assert(sizeof(sgcl::net::snmp::variable) == 104);
    static_assert(alignof(sgcl::net::snmp::variable) == 8);
    static_assert(sizeof(sgcl::net::snmp::user) == 200);
    static_assert(alignof(sgcl::net::snmp::user) == 8);
}
#endif
// ABI layout end
