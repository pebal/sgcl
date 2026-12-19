//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API, SGCL_TYPE_VISIBLE

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>     // SGCL_INLINE_HOT

#include <string>
#include <system_error>
#include <type_traits>

namespace sgcl::inline v1::net::snmp {
    // The codes of an agent's error-status (RFC 3416 §3, their numbers),
    // USM's and VACM's reports (RFC 3414 §5, RFC 3412, RFC 3413) and the
    // module's own; category "snmp"
    enum class SGCL_TYPE_VISIBLE errc {
        too_big = 1,
        no_such_name,
        bad_value,
        read_only,
        gen_err,
        no_access,
        wrong_type,
        wrong_length,
        wrong_encoding,
        wrong_value,
        no_creation,
        inconsistent_value,
        resource_unavailable,
        commit_failed,
        undo_failed,
        authorization_error,
        not_writable,
        inconsistent_name,             // 1..18
        unknown_user = 100,            // usmStatsUnknownUserNames
        wrong_digest,                  // usmStatsWrongDigests
        not_in_time_window,            // usmStatsNotInTimeWindows (after one resynchronisation)
        decryption_error,              // usmStatsDecryptionErrors
        unsupported_security_level,    // usmStatsUnsupportedSecLevels
        unknown_engine_id,             // usmStatsUnknownEngineIDs (after discovery)
        unknown_context,               // snmpUnknownContexts
        malformed,                     // a message that does not read
        not_increasing,                // a walk's agent answered a name not after the one asked (a loop)
        v2c_read_only,                 // SET over SNMPv2c: refused here, never sent
        weak_password                  // a password of fewer than 8 characters (RFC 3414 §11.2)
    };

    namespace detail {
        class SnmpCategory
        : public std::error_category {
        public:
            const char* name() const noexcept override {
                return "snmp";
            }

            SGCL_API std::string message(int c) const noexcept override;
        };
    }

    // The category of errc, named "snmp"
    SGCL_API const std::error_category& category() noexcept;

    SGCL_INLINE_HOT error_code make_error_code(errc e) noexcept {
        return error_code(static_cast<int>(e), category());
    }
}

template<>
struct std::is_error_code_enum<sgcl::net::snmp::errc> : std::true_type {};
