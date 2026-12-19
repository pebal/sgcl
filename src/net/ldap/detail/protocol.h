//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <src/net/ldap/detail/filter.h>
#include <sgcl/net/ldap/error.h>
#include <sgcl/net/ldap/types.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/encoding/asn1.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

// LDAP's messages (RFC 4511 §4): the envelope, the operations' tags, the
// result, the controls; the frame of a BER element in a stream
namespace sgcl::inline v1::net::ldap::detail {
    using encoding::asn1;

    namespace op {
        inline constexpr uint32_t bind_request = 0;
        inline constexpr uint32_t bind_response = 1;
        inline constexpr uint32_t unbind_request = 2;
        inline constexpr uint32_t search_request = 3;
        inline constexpr uint32_t search_entry = 4;
        inline constexpr uint32_t search_done = 5;
        inline constexpr uint32_t modify_request = 6;
        inline constexpr uint32_t modify_response = 7;
        inline constexpr uint32_t add_request = 8;
        inline constexpr uint32_t add_response = 9;
        inline constexpr uint32_t del_request = 10;
        inline constexpr uint32_t del_response = 11;
        inline constexpr uint32_t moddn_request = 12;
        inline constexpr uint32_t moddn_response = 13;
        inline constexpr uint32_t compare_request = 14;
        inline constexpr uint32_t compare_response = 15;
        inline constexpr uint32_t abandon_request = 16;
        inline constexpr uint32_t search_reference = 19;
        inline constexpr uint32_t extended_request = 23;
        inline constexpr uint32_t extended_response = 24;
        inline constexpr uint32_t intermediate_response = 25;
    }

    inline constexpr std::string_view OidStartTls = "1.3.6.1.4.1.1466.20037";
    inline constexpr std::string_view OidWhoAmI = "1.3.6.1.4.1.4203.1.11.3";
    inline constexpr std::string_view OidNoticeOfDisconnection = "1.3.6.1.4.1.1466.20036";
    inline constexpr std::string_view OidPagedResults = "1.2.840.113556.1.4.319";

    // The size of the BER element at the buffer's front: 1 with its total
    // size, 0 when its header is not whole, -1 for one that cannot be a
    // message (an indefinite length, a length of more than four bytes)
    SGCL_API int ldap_frame(std::string_view b, size_t& total) noexcept;

    // Whether a message's bytes hold only definite lengths, each element
    // inside the one that holds it (RFC 4511 §5.1: LDAP has no indefinite
    // form); checked before the BER parse, one pass over the headers
    SGCL_API bool ldap_definite(const uint8_t* p, size_t n) noexcept;

    SGCL_API std::string ldap_text(const asn1& e);

    inline asn1 ldap_app(uint32_t number, const vector<asn1>& items) {
        return ldap_cons(asn1::tag_class::application, number, items);
    }

    // The envelope: SEQUENCE { messageID, protocolOp, controls [0] OPTIONAL }
    SGCL_API vector<byte> ldap_message(int32_t id, const asn1& operation, const vector<asn1>& controls = {});

    SGCL_API asn1 ldap_control(std::string_view oid, bool critical, const asn1& value);

    // A BindRequest (RFC 4511 4.2) encoded in wiping storage sized once from
    // its length, as it carries a password (RULES 3.17, DESIGN 1017): simple
    // ([0] the password) under the DN, or SASL ([3] the mechanism and its
    // credentials, none when !with_credentials) under an empty name
    SGCL_API crypto::secret_bytes ldap_bind_simple(std::string_view dn, std::string_view password);
    SGCL_API crypto::secret_bytes ldap_bind_sasl(std::string_view mechanism, std::string_view credentials, bool with_credentials);

    // The envelope of id around an operation encoded already, in wiping
    // storage sized once (the bind's: ldap_message's for a secret)
    SGCL_API crypto::secret_bytes ldap_secret_message(int32_t id, span<const byte> operation);

    // An LDAPResult's fields from the operation's element (RFC 4511 §4.1.9)
    SGCL_API bool ldap_read_result(const asn1& op, result& r);

    // A SearchResultEntry into an entry
    SGCL_API bool ldap_read_entry(const asn1& op, entry& out);

    SGCL_API asn1 ldap_attributes(const vector<attribute>& attrs);
}
