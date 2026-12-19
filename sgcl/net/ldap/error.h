//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API, SGCL_TYPE_VISIBLE

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>

#include <string>
#include <system_error>
#include <type_traits>

namespace sgcl::inline v1::net::ldap {
    // The result codes of LDAP (RFC 4511 §4.1.9, Appendix A), the same
    // numbers, for a result that is not success; and two of the client's
    // own: a message that breaks RFC 4511, a filter's text that breaks
    // RFC 4515, a server's answer past what the client takes
    enum class SGCL_TYPE_VISIBLE errc {
        operations_error = 1,
        protocol_error = 2,
        time_limit_exceeded = 3,
        size_limit_exceeded = 4,
        auth_method_not_supported = 7,
        stronger_auth_required = 8,
        referral = 10,
        admin_limit_exceeded = 11,
        unavailable_critical_extension = 12,
        confidentiality_required = 13,
        sasl_bind_in_progress = 14,
        no_such_attribute = 16,
        undefined_attribute_type = 17,
        inappropriate_matching = 18,
        constraint_violation = 19,
        attribute_or_value_exists = 20,
        invalid_attribute_syntax = 21,
        no_such_object = 32,
        alias_problem = 33,
        invalid_dn_syntax = 34,
        alias_dereferencing_problem = 36,
        inappropriate_authentication = 48,
        invalid_credentials = 49,
        insufficient_access_rights = 50,
        busy = 51,
        unavailable = 52,
        unwilling_to_perform = 53,
        loop_detect = 54,
        naming_violation = 64,
        object_class_violation = 65,
        not_allowed_on_non_leaf = 66,
        not_allowed_on_rdn = 67,
        entry_already_exists = 68,
        object_class_mods_prohibited = 69,
        affects_multiple_dsas = 71,
        other = 80,
        malformed = 1000,      // a message that breaks RFC 4511
        invalid_filter,        // a filter's text that breaks RFC 4515
        limit_exceeded         // more of a server's answer than the client takes (an extended operation's
                               // intermediate responses past 100 000 or 256 MiB)
    };

    namespace detail {
        SGCL_API const char* ldap_code_text(int c) noexcept;

        class LdapCategory
        : public std::error_category {
        public:
            const char* name() const noexcept override {
                return "ldap";
            }

            std::string message(int c) const noexcept override {
                return ldap_code_text(c);
            }
        };
    }

    // The category of errc, named "ldap"
    SGCL_API const std::error_category& category() noexcept;

    inline error_code make_error_code(errc e) noexcept {
        return error_code(static_cast<int>(e), category());
    }

    // A server's answer to an operation (RFC 4511 §4.1.9): the result code,
    // the DN matched as far as the server could, its diagnostic message, the
    // URLs of a referral
    struct result {
        int code = 0;
        string matched_dn;
        string message;
        vector<string> referrals;

        friend bool operator==(const result&, const result&) noexcept = default;
    };
}

template<>
struct std::is_error_code_enum<sgcl::net::ldap::errc> : std::true_type {};

namespace sgcl::inline v1::net::ldap {
    namespace detail {
        // A result as an error: its code in the category, the message in the
        // path, then the matched DN and each referral on lines of their own
        SGCL_API io::error ldap_error(const result& r, const string& op) noexcept;

        inline io::error ldap_error(errc e, const string& op, const string& what = {}) noexcept {
            return io::error(make_error_code(e), op, what);
        }
    }

    // The server's result an error carries (an error of the category
    // "ldap" from a result); nullopt for any other error
    SGCL_API optional<result> result_of(const io::error& e) noexcept;
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::ldap::result) == 48);
    static_assert(alignof(sgcl::net::ldap::result) == 8);
}
#endif
// ABI layout end
