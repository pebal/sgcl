//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API, SGCL_TYPE_VISIBLE

#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/io/error.h>

#include <string>
#include <system_error>
#include <type_traits>

namespace sgcl::inline v1::net {
    // The failures of net that neither errno nor io names: an address
    // that cannot be taken apart ("host:port" without a port, a port past
    // 65535, a path too long for a unix socket), a name the resolver does
    // not know, a name that resolved to nothing a socket of the kind asked
    // for can use. They form the net category beside the system one and
    // io's; everything the module reports is an io::error, whose code is
    // in one of those, or in the lookup category below. The rest are
    // HTTP's: a URL that is not one or of a scheme the client cannot
    // speak (https before TLS), a response that breaks RFC 9112, a head
    // or a body past its limit, a chain of redirects too long, a server
    // asked to serve after its shutdown, a Set-Cookie value that holds no
    // cookie. Then the DNS resolver's (dns::lookup_mx and the other
    // records): a name with no record of the type asked (NODATA, RFC 2308),
    // a server's SERVFAIL, and any other refusal of a server or an answer
    // that cannot be read. Then a proxy's (SOCKS5, an HTTP proxy's
    // CONNECT): a failure the proxy reports without a cause errno names, a
    // connection it refused, a request it cannot carry out, credentials it
    // wants or refused, an answer that breaks its protocol; then a
    // multipart body's: one that breaks RFC 2046, one of more parts than
    // allowed, a request whose Content-Type is not multipart; then a
    // WebSocket's: an opening handshake refused or answered wrong, a frame
    // or a message that breaks RFC 6455, a connection the peer closed;
    // then SSH's: a handshake that failed (no common algorithm, a host
    // key's signature that does not verify), a host key known_hosts does
    // not have, one it has another key for, one it revokes, an
    // authentication refused, a message that breaks the protocol, a
    // connection the peer ended, a channel the peer would not open, a
    // request it refused;
    // and SMTP's: a reply refusing a command (the reply in the error's
    // path, smtp::reply_of reads it back), an authentication refused, TLS
    // required where the server offers none, a need the server's
    // extensions do not meet (SMTPUTF8, a size past SIZE, a mechanism of
    // AUTH), and a reply that breaks RFC 5321; then SFTP's: a server's
    // failure that names no errno (SSH_FX_FAILURE, its message in the
    // error's path), and a packet that breaks the protocol; then mail
    // authentication's: a message DKIM cannot sign (no head, no From) or
    // an Authentication-Results field that does not parse, and a DMARC
    // record or aggregate report that breaks RFC 7489; an MTA-STS record
    // or policy that breaks RFC 8461, a TLS-RPT record or report that
    // breaks RFC 8460; an AWS SigV4 signature that does not verify (a
    // malformed one, an unknown key, a time out of its window, a chunk of
    // aws-chunked that does not match); a SAML message that is no SAML
    // (not base64, not XML, of the wrong shape) and one refused (a
    // signature, an issuer, a time, an audience, a replay, a status). Last,
    // limit_exceeded: a bound the client or the library keeps on what a
    // peer sends, passed where the peer broke no RFC (RULES 5 "Nothing
    // silent": a limit ends in it, never in a cut). Then a SAML message
    // refused because the replay cache is full of ids that have not expired.
    enum class SGCL_TYPE_VISIBLE errc {
        invalid_address = 1,
        host_not_found,
        no_suitable_address,
        invalid_url,
        unsupported_scheme,
        malformed_response,
        header_too_large,
        body_too_large,
        too_many_redirects,
        server_closed,
        invalid_cookie,
        http_status,
        no_data,
        server_failure,
        server_misbehaving,
        proxy_failure,
        proxy_refused,
        proxy_unsupported,
        proxy_auth_required,
        malformed_proxy_response,
        malformed_multipart,
        too_many_parts,
        not_multipart,
        websocket_handshake,
        websocket_protocol,
        websocket_closed,
        ssh_handshake,
        ssh_host_key_unknown,
        ssh_host_key_mismatch,
        ssh_host_key_revoked,
        ssh_auth_failed,
        ssh_protocol,
        ssh_disconnected,
        ssh_channel_refused,
        ssh_request_refused,
        smtp_reply,
        smtp_auth_failed,
        smtp_tls_required,
        smtp_unsupported,
        malformed_smtp_reply,
        sftp_failure,
        sftp_protocol,
        malformed_message,
        malformed_dmarc,
        malformed_proxy_header,
        invalid_ssh_config,
        sasl_failed,
        malformed_mta_sts,
        malformed_tls_report,
        sigv4_rejected,
        malformed_saml,
        saml_rejected,
        malformed_zone,
        dnssec_bogus,                 // DNSSEC validation failed (the reason in the error's path)
        dns_prerequisite_failed,      // a DNS UPDATE's prerequisite did not hold (YXDOMAIN, YXRRSET, NXDOMAIN, NXRRSET)
        dns_refused,                  // a DNS UPDATE refused (REFUSED, NOTAUTH, NOTZONE)
        tsig_failed,                  // TSIG: the server refused the key or signature, or its answer did not verify
        invalid_tsig_key,             // a TSIG key's text that is no key (dns::tsig_key::parse; the reason in the error's path)
        render_failed,                // http::response_writer::html: a page's template did not render (the reason and place in the error's path)
        limit_exceeded,               // a bound the client or the library keeps on what a peer sends, passed (today the smtp client's on one EHLO reply; the counts in the error's path)
        saml_replay_cache_full,       // a SAML message refused because the replay cache holds its capacity of unexpired ids (saml::service_provider::accept, accept_logout)
        invalid_known_hosts           // a known_hosts line marked @revoked or @cert-authority that does not read, or of another marker (ssh::known_hosts::load, parse; the file and line in the error's path)
        // (a value appended goes after the last; tests/net/bounds_values.cpp names the last one)
    };

    namespace detail {
        class NetCategory
        : public std::error_category {
        public:
            const char* name() const noexcept override {
                return "net";
            }

            SGCL_API std::string message(int c) const noexcept override;
        };

        // The codes getaddrinfo and getnameinfo return (EAI_*), which are
        // not errno values and would be misread in the system category:
        // EAI_AGAIN is 2 on macOS, and 2 there is ENOENT
        class LookupCategory
        : public std::error_category {
        public:
            const char* name() const noexcept override {
                return "lookup";
            }

            SGCL_API std::string message(int c) const noexcept override;
        };
    }

    SGCL_API const std::error_category& category() noexcept;

    // The category of the EAI_* codes, gai_strerror's text for each
    SGCL_API const std::error_category& lookup_category() noexcept;

    inline error_code make_error_code(errc e) noexcept {
        return error_code(static_cast<int>(e), category());
    }
}

template<>
struct std::is_error_code_enum<sgcl::net::errc> : std::true_type {};

namespace sgcl::inline v1::net::detail {
    using namespace sgcl::detail;
    // The errors the module makes of its own: an errno value in the
    // system category, as io::last_error has it
    inline io::error system_error(int e, const string& op, const string& path = {}) noexcept {
        return io::error(error_code(e, std::system_category()), op, path);
    }

    inline io::error net_error(errc e, const string& op, const string& path = {}) noexcept {
        return io::error(make_error_code(e), op, path);
    }

    // A code of getaddrinfo or getnameinfo as an error: EAI_NONAME (and
    // the EAI_NODATA of the systems that still have it) is the host not
    // found, EAI_SYSTEM is errno, anything else the code itself
    SGCL_API io::error lookup_error(int eai, int saved_errno, const string& op, const string& path) noexcept;
}
