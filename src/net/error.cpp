//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/error.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/io/error.h>

#include <sgcl/net/error.h>
#include <cerrno>
#include <netdb.h>

#include <string>
#include <system_error>

namespace sgcl::inline v1::net {
    const std::error_category& category() noexcept {
        static const detail::NetCategory instance;
        return instance;
    }

    const std::error_category& lookup_category() noexcept {
        static const detail::LookupCategory instance;
        return instance;
    }
}

namespace sgcl::inline v1::net {
    namespace detail {
        auto NetCategory::message(int c) const noexcept -> std::string {
            switch (static_cast<errc>(c)) {
                case errc::invalid_address: return "invalid address";
                case errc::host_not_found: return "no such host";
                case errc::no_suitable_address: return "no suitable address found";
                case errc::invalid_url: return "invalid URL";
                case errc::unsupported_scheme: return "unsupported protocol scheme";
                case errc::malformed_response: return "malformed HTTP response";
                case errc::header_too_large: return "header too large";
                case errc::body_too_large: return "body too large";
                case errc::too_many_redirects: return "stopped after too many redirects";
                case errc::server_closed: return "server closed";
                case errc::invalid_cookie: return "invalid cookie";
                case errc::http_status: return "the response's status is not 2xx";
                case errc::no_data: return "no DNS record of the type asked";
                case errc::server_failure: return "DNS server failure";
                case errc::server_misbehaving: return "DNS server misbehaving";
                case errc::proxy_failure: return "proxy failure";
                case errc::proxy_refused: return "the proxy refused the connection";
                case errc::proxy_unsupported: return "the proxy does not support the request";
                case errc::proxy_auth_required: return "proxy authentication required";
                case errc::malformed_proxy_response: return "malformed proxy response";
                case errc::malformed_multipart: return "malformed multipart body";
                case errc::too_many_parts: return "too many parts";
                case errc::not_multipart: return "the body is not multipart";
                case errc::websocket_handshake: return "WebSocket handshake failed";
                case errc::websocket_protocol: return "WebSocket protocol violation";
                case errc::websocket_closed: return "WebSocket closed by the peer";
                case errc::ssh_handshake: return "SSH handshake failed";
                case errc::ssh_host_key_unknown: return "SSH host key unknown";
                case errc::ssh_host_key_mismatch: return "SSH host key mismatch";
                case errc::ssh_host_key_revoked: return "SSH host key revoked";
                case errc::ssh_auth_failed: return "SSH authentication failed";
                case errc::ssh_protocol: return "SSH protocol error";
                case errc::ssh_disconnected: return "SSH connection closed by the peer";
                case errc::ssh_channel_refused: return "SSH channel refused";
                case errc::ssh_request_refused: return "SSH request refused";
                case errc::smtp_reply: return "the SMTP server refused";
                case errc::smtp_auth_failed: return "SMTP authentication failed";
                case errc::smtp_tls_required: return "TLS required but not available";
                case errc::smtp_unsupported: return "the SMTP server does not support what the message needs";
                case errc::malformed_smtp_reply: return "malformed SMTP reply";
                case errc::sftp_failure: return "SFTP failure";
                case errc::sftp_protocol: return "SFTP protocol error";
                case errc::malformed_message: return "malformed mail message";
                case errc::malformed_dmarc: return "malformed DMARC record";
                case errc::malformed_proxy_header: return "malformed PROXY protocol header";
                case errc::invalid_ssh_config: return "invalid ssh_config";
                case errc::sasl_failed: return "SASL authentication failed";
                case errc::malformed_mta_sts: return "malformed MTA-STS record or policy";
                case errc::malformed_tls_report: return "malformed TLS-RPT record or report";
                case errc::sigv4_rejected: return "AWS Signature Version 4 rejected";
                case errc::malformed_saml: return "malformed SAML message";
                case errc::saml_rejected: return "SAML message rejected";
                case errc::malformed_zone: return "malformed DNS zone";
                case errc::dnssec_bogus: return "DNSSEC validation failed";
                case errc::dns_prerequisite_failed: return "DNS UPDATE prerequisite failed";
                case errc::dns_refused: return "DNS UPDATE refused";
                case errc::tsig_failed: return "TSIG verification failed";
                case errc::invalid_tsig_key: return "invalid TSIG key";
                case errc::render_failed: return "template render failed";
                case errc::limit_exceeded: return "limit exceeded";
                case errc::saml_replay_cache_full: return "SAML replay cache full";
                case errc::invalid_known_hosts: return "invalid known_hosts";
            }
            return "unknown net error";
        }

        auto LookupCategory::message(int c) const noexcept -> std::string {
            const char* m = ::gai_strerror(c);
            return m ? std::string(m) : std::string("unknown lookup error");
        }
    }
}

namespace sgcl::inline v1::net::detail {
    io::error lookup_error(int eai, int saved_errno, const string& op, const string& path) noexcept {
        if (eai == EAI_NONAME
#if defined(EAI_NODATA) && EAI_NODATA != EAI_NONAME
            || eai == EAI_NODATA
#endif
        ) {
            return net_error(errc::host_not_found, op, path);
        }
        if (eai == EAI_SYSTEM) {
            return system_error(saved_errno, op, path);
        }
        return io::error(error_code(eai, lookup_category()), op, path);
    }
}
