//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/tls/error.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/crypto/error.h>

#include <sgcl/net/tls/error.h>
#include <src/net/tls/error_state.h>
#include <string>

#include <system_error>

namespace sgcl::inline v1::net::tls {
    const std::error_category& category() noexcept {
        static const detail::TlsCategory instance;
        return instance;
    }
}

namespace sgcl::inline v1::net::tls {
    namespace detail {
        const char* alert_text(int a) noexcept {
            switch (a) {
                case 0: return "close notify";
                case 10: return "unexpected message";
                case 20: return "bad record MAC";
                case 22: return "record overflow";
                case 40: return "handshake failure";
                case 42: return "bad certificate";
                case 43: return "unsupported certificate";
                case 44: return "revoked certificate";
                case 45: return "expired certificate";
                case 46: return "unknown certificate";
                case 47: return "illegal parameter";
                case 48: return "unknown certificate authority";
                case 49: return "access denied";
                case 50: return "error decoding message";
                case 51: return "error decrypting message";
                case 70: return "protocol version not supported";
                case 71: return "insufficient security level";
                case 80: return "internal error";
                case 86: return "inappropriate fallback";
                case 90: return "user canceled";
                case 100: return "no renegotiation";
                case 109: return "missing extension";
                case 110: return "unsupported extension";
                case 112: return "unrecognized name";
                case 113: return "bad certificate status response";
                case 115: return "unknown PSK identity";
                case 116: return "certificate required";
                case 120: return "no application protocol";
                case 121: return "encrypted client hello required";
            }
            return nullptr;
        }

        const char* reason_text(int r) noexcept {
            using crypto::x509::reason;
            switch (reason(r)) {
                case reason::expired:
                case reason::not_yet_valid: return "certificate has expired or is not yet valid";
                case reason::unknown_authority: return "certificate signed by unknown authority";
                case reason::hostname_mismatch: return "certificate is not valid for the server name";
                case reason::name_constraints: return "certificate is outside a name constraint of its issuer";
                case reason::unsupported_algorithm: return "certificate of an algorithm not supported";
                case reason::insecure_algorithm: return "certificate signed with an insecure algorithm";
                case reason::invalid_signature: return "certificate signature does not verify";
                case reason::too_many_intermediates: return "too many intermediate certificates";
                case reason::path_length: return "certificate chain past a path length constraint";
                case reason::not_a_ca: return "certificate issued by one that is not a CA";
                case reason::missing_cert_sign: return "certificate issued by a CA not allowed to sign certificates";
                case reason::incompatible_usage: return "certificate specifies an incompatible key usage";
                case reason::unhandled_critical_extension: return "certificate with an unhandled critical extension";
                case reason::too_many_constraints: return "certificate chain with too many name constraints";
                case reason::revoked: return "certificate is revoked";
                case reason::revocation_unknown: return "certificate revocation status unknown";
                case reason::none: break;
            }
            return "certificate does not verify";
        }

        auto TlsCategory::message(int c) const noexcept -> std::string {
            if (c >= 512 && c < 1024) {
                return std::string("tls: ") + reason_text(c - 512);
            }
            const int a = c & 0xFF;
            const char* t = alert_text(a);
            std::string text = (c >= 256 ? "remote error: tls: " : "tls: ") + (t ? std::string(t) : "alert(" + std::to_string(a) + ")");
            if (c >= 1024) {
                text += a == 0 || a == 70 ? ", before the server's hello (no TLS 1.3?)" : ", before the server's hello";
            }
            return text;
        }
    }
}
