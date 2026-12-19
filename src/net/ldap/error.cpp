//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/ldap/error.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/io/error.h>

#include <sgcl/net/ldap/error.h>
#include <string_view>

#include <cstddef>
#include <string>
#include <system_error>

namespace sgcl::inline v1::net::ldap {
    namespace detail {
        const char* ldap_code_text(int c) noexcept {
            switch (c) {
                case 1: return "operations error";
                case 2: return "protocol error";
                case 3: return "time limit exceeded";
                case 4: return "size limit exceeded";
                case 7: return "authentication method not supported";
                case 8: return "stronger authentication required";
                case 10: return "referral";
                case 11: return "administrative limit exceeded";
                case 12: return "unavailable critical extension";
                case 13: return "confidentiality required";
                case 14: return "SASL bind in progress";
                case 16: return "no such attribute";
                case 17: return "undefined attribute type";
                case 18: return "inappropriate matching";
                case 19: return "constraint violation";
                case 20: return "attribute or value exists";
                case 21: return "invalid attribute syntax";
                case 32: return "no such object";
                case 33: return "alias problem";
                case 34: return "invalid DN syntax";
                case 36: return "alias dereferencing problem";
                case 48: return "inappropriate authentication";
                case 49: return "invalid credentials";
                case 50: return "insufficient access rights";
                case 51: return "busy";
                case 52: return "unavailable";
                case 53: return "unwilling to perform";
                case 54: return "loop detected";
                case 64: return "naming violation";
                case 65: return "object class violation";
                case 66: return "not allowed on non-leaf";
                case 67: return "not allowed on RDN";
                case 68: return "entry already exists";
                case 69: return "object class modifications prohibited";
                case 71: return "affects multiple DSAs";
                case 80: return "other";
                case 1000: return "malformed LDAP message";
                case 1001: return "invalid LDAP filter";
                case 1002: return "limit exceeded";
            }
            return "unknown LDAP result";
        }
    }

    const std::error_category& category() noexcept {
        static const detail::LdapCategory instance;
        return instance;
    }

    namespace detail {
        io::error ldap_error(const result& r, const string& op) noexcept {
            std::string p(r.message.as_string_view());
            if (!r.matched_dn.empty()) {
                p += "\nmatched-dn: ";
                p += r.matched_dn.as_string_view();
            }
            for (auto& u : r.referrals) {
                p += "\nreferral: ";
                p += u.as_string_view();
            }
            return io::error(error_code(r.code, category()), op, string(p));
        }
    }

    optional<result> result_of(const io::error& e) noexcept {
        if (e.code().category() != category() || e.code().value() >= 1000) {
            return nullopt;
        }
        result r;
        r.code = e.code().value();
        std::string_view p = e.path().as_string_view();
        size_t nl = p.find('\n');
        r.message = string(p.substr(0, nl));
        while (nl != std::string_view::npos) {
            size_t next = p.find('\n', nl + 1);
            std::string_view line = p.substr(nl + 1, next == std::string_view::npos ? std::string_view::npos : next - nl - 1);
            if (line.substr(0, 12) == "matched-dn: ") {
                r.matched_dn = string(line.substr(12));
            } else if (line.substr(0, 10) == "referral: ") {
                r.referrals.push_back(string(line.substr(10)));
            }
            nl = next;
        }
        return r;
    }
}
