//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/crypto/error.h>
#include <sgcl/io/error.h>

#include <cstdint>
#include <system_error>
#include <type_traits>

namespace sgcl::inline v1::net::tls {
    // The alerts of TLS 1.3 (RFC 8446 §6.2) and TLS 1.2's no_renegotiation
    // (RFC 5246 §7.2.2), by their numbers on the wire
    enum class alert : uint8_t {
        close_notify = 0,
        unexpected_message = 10,
        bad_record_mac = 20,
        record_overflow = 22,
        handshake_failure = 40,
        bad_certificate = 42,
        unsupported_certificate = 43,
        certificate_revoked = 44,
        certificate_expired = 45,
        certificate_unknown = 46,
        illegal_parameter = 47,
        unknown_ca = 48,
        access_denied = 49,
        decode_error = 50,
        decrypt_error = 51,
        protocol_version = 70,
        insufficient_security = 71,
        internal_error = 80,
        inappropriate_fallback = 86,
        user_canceled = 90,
        no_renegotiation = 100,         // TLS 1.2 (RFC 5246 §7.2.2): a server's answer to a renegotiation, which ends the connection
        missing_extension = 109,
        unsupported_extension = 110,
        unrecognized_name = 112,
        bad_certificate_status_response = 113,
        unknown_psk_identity = 115,
        certificate_required = 116,
        no_application_protocol = 120,
        ech_required = 121,             // RFC 9849: the server rejected Encrypted Client Hello
    };

    // The failures of a TLS connection form the tls category of io::error:
    // an alert this side sent (the code is the alert's number: "tls: bad
    // certificate"), one the peer sent (256 + its number: "remote error:
    // tls: bad certificate", as Go words both), and a server's chain that
    // did not verify (512 + its x509::reason: "tls: certificate signed by
    // unknown authority"; the alert sent for it follows from the reason),
    // and an alert the server sent before its hello (1024 + its number:
    // "remote error: tls: no application protocol, before the server's
    // hello"; a close_notify or a protocol_version there, what a server
    // without TLS 1.3 answers a hello of 1.3 alone with, adds "(no TLS
    // 1.3?)").
    // `e.code() == tls::alert::decode_error` asks for an alert of this
    // side; alert_of, is_remote and certificate_reason take any of them
    // apart.

    SGCL_API const std::error_category& category() noexcept;

    inline error_code make_error_code(alert a) noexcept {
        return error_code(int(a), category());
    }

    // The alert of a tls error, this side's or the peer's; nullopt for
    // another error and for a chain that did not verify
    SGCL_INLINE_HOT optional<alert> alert_of(const io::error& e) noexcept {
        if (e.code().category() != category() || (e.code().value() >= 512 && e.code().value() < 1024)) {
            return nullopt;
        }
        return alert(uint8_t(e.code().value() & 0xFF));
    }

    // Whether the error is an alert the peer sent
    SGCL_INLINE_HOT bool is_remote(const io::error& e) noexcept {
        return e.code().category() == category() && e.code().value() >= 256 && (e.code().value() < 512 || e.code().value() >= 1024);
    }

    // Why the server's chain did not verify, for an error that says so
    SGCL_INLINE_HOT optional<crypto::x509::reason> certificate_reason(const io::error& e) noexcept {
        if (e.code().category() != category() || e.code().value() < 512 || e.code().value() >= 1024) {
            return nullopt;
        }
        return crypto::x509::reason(e.code().value() - 512);
    }

}

template<>
struct std::is_error_code_enum<sgcl::net::tls::alert> : std::true_type {};
