//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/asn1.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

// A search filter's text (RFC 4515) read into its BER (RFC 4511 §4.5.1.7)
namespace sgcl::inline v1::net::ldap::detail {
    using encoding::asn1;

    // A constructed element of the tag whose content is the elements given
    // in their order (a SET OF of a filter keeps the order it was written in)
    SGCL_API asn1 ldap_cons(asn1::tag_class c, uint32_t number, const vector<asn1>& items);

    inline asn1 ldap_prim(asn1::tag_class c, uint32_t number, std::string_view content) {
        return asn1::raw(c, number, false, span<const byte>(reinterpret_cast<const byte*>(content.data()), content.size()));
    }

    inline asn1 ldap_str(std::string_view s) {
        return asn1::octet_string(span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size()));
    }

    // An element's header and content appended: the tag byte (a context-
    // specific tag below 31), the definite length, the content
    SGCL_API void ldap_tlv(std::string& out, uint8_t tag, std::string_view content);

    // An element opened in place: its tag and a length byte written, the
    // content written after them, the length set when it is closed (bytes
    // inserted only for a content of 128 bytes or more)
    inline size_t ldap_open(std::string& out, uint8_t tag) {
        out += char(tag);
        out += char(0);
        return out.size();
    }

    SGCL_API void ldap_close(std::string& out, size_t content_at);

    // The parser writes the filter's BER as it reads, into one string (no
    // element made per node)
    struct LdapFilterParser {
        std::string_view s;
        size_t at = 0;
        int depth = 0;
        bool bad = false;

        static int hex(char c) noexcept {
            if (c >= '0' && c <= '9') {
                return c - '0';
            }
            c = char(c | 0x20);
            if (c >= 'a' && c <= 'f') {
                return c - 'a' + 10;
            }
            return -1;
        }

        // An attribute description: a descr or a numeric OID with options
        // (RFC 4512 §2.5)
        SGCL_API bool attr(std::string_view a) const noexcept;

        // A value up to the next unescaped "*" or ")", its \XX undone
        bool value(std::string& out, bool stop_at_star) {
            out.clear();
            while (at < s.size()) {
                char c = s[at];
                if (c == ')' || (stop_at_star && c == '*')) {
                    return true;
                }
                if (c == '(' || (!stop_at_star && c == '*')) {
                    return false;
                }
                if (c == '\\') {
                    if (at + 2 >= s.size()) {
                        return false;
                    }
                    int h = hex(s[at + 1]), l = hex(s[at + 2]);
                    if (h < 0 || l < 0) {
                        return false;
                    }
                    out += char(h * 16 + l);
                    at += 3;
                    continue;
                }
                out += c;
                ++at;
            }
            return true;
        }

        // A filter and the filters in it, 64 deep
        SGCL_API bool filter(std::string& out);

        SGCL_API static void pair(std::string& out, uint8_t tag, std::string_view a, std::string_view v);

        SGCL_API bool item(std::string& out);

        // attr [":dn"] [":" rule] ":=" value, or [":dn"] ":" rule ":=" value
        SGCL_API bool extensible(std::string& out, std::string_view left);
    };

    // A filter's text into its element; asn1() for one that breaks RFC 4515.
    // A text without its outer parentheses ("cn=alice") is taken as if it
    // had them, as ldapsearch takes it
    SGCL_API asn1 ldap_filter(std::string_view text);
}
