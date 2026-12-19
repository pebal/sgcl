//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/net/error.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/url.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/io/error.h>

#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>

// The proxies of the HTTP client: which one a request goes through (the
// environment's http_proxy, HTTPS_PROXY, ALL_PROXY and NO_PROXY by default,
// as curl and Go read them, or one given), and the pieces the client's
// dial is made of: the proxy's URL read, NO_PROXY's list matched, the
// CONNECT of a tunnel written and its answer read (RFC 9110 §9.3.6).
namespace sgcl::inline v1::net::http {
    namespace detail {
        using namespace sgcl::detail;

        enum class ProxyKind : uint8_t { http, https, socks5, socks5h };

        // A proxy's URL as the client uses it: the kind, where it is, the
        // credentials (percent-decoded; the password a crypto::secret_text,
        // in storage zeroed when the target goes, DESIGN 769), the text its
        // connections are pooled under without the password
        // ("http://user@host:port"; the client adds a keyed hash of the
        // password, client_state.h proxy_pool_key), and how it is named in
        // an error (no credentials)
        struct ProxyTarget {
            ProxyKind kind = ProxyKind::http;
            string host;          // as written: an IPv6 address in its brackets
            uint16_t port = 0;
            string username;
            crypto::secret_text password;
            string named;         // "http://user@host:port": the pool key's text without the password
            string shown;         // "http://host:port"

            SGCL_INLINE_HOT bool has_credentials() const noexcept {
                return !username.empty() || !password.empty();
            }

            // "host:port", the address dialed
            SGCL_INLINE_HOT string address() const noexcept {
                return string::concat(host, ':', std::to_string(port));
            }

            // Basic credentials (RFC 7617) of the Proxy-Authorization field:
            // the value ("Basic " and the base64 of user:password) a secret
            // written once at its size, the pair gathered in a buffer
            // zeroed as it goes (DESIGN 1033)
            SGCL_API crypto::secret_text basic() const noexcept;
        };

        // The error of a proxy's URL that does not parse: the text named
        // without its userinfo (everything from the scheme's "://" through
        // its last '@'), never the password a program's URL carries (RULES
        // 4 "Errors": no secret in a message; DESIGN 1002, 1017). A URL that
        // parses and is refused is named by url_in_message of its parse
        // (src/net/http/proxy.cpp)
        SGCL_API io::error proxy_url_error(errc e, const string& text) noexcept;

        // A proxy's URL: http://, https://, socks5:// (the target resolved
        // here) or socks5h:// (resolved by the proxy), the scheme http://
        // when none is written (curl and Go take "host:port" so), the port
        // the scheme's (80, 443, 1080) when none is, user:password@ the
        // credentials; a path, a query and a fragment are ignored. A text
        // that is not a URL, has no host or names another scheme is an
        // error: invalid_url, unsupported_scheme
        SGCL_API expected<ProxyTarget, io::error> parse_proxy_url(const string& text) noexcept;

        // One entry of NO_PROXY against the host (a name, or an address
        // without brackets) and the port of a request
        SGCL_API bool no_proxy_entry(std::string_view e, std::string_view host, const optional<ip_address>& address, uint16_t port) noexcept;

        // Whether NO_PROXY's list names the host of a request: entries
        // apart by commas or white space, each a name with what is under
        // it, an address, an IP network, any of them with a port, or "*"
        // for every host. Nothing is resolved: an address matches only a
        // URL that is written with one
        SGCL_API bool no_proxy_matches(std::string_view list, std::string_view host, uint16_t port) noexcept;

        // The environment's value of the first name set and not empty
        SGCL_INLINE_HOT string env_first(const char* a, const char* b = nullptr, const char* c = nullptr, const char* d = nullptr) noexcept {
            for (const char* name : {a, b, c, d}) {
                if (!name) {
                    break;
                }
                const char* v = std::getenv(name);
                if (v && *v) {
                    return string(v);
                }
            }
            return string();
        }

        // The CONNECT of a tunnel to "host:port" (RFC 9110 §9.3.6): the
        // request-target in authority-form and Host the same
        // (RFC 9112 §3.2.3), the proxy's credentials when there are; in
        // wiping storage of its exact size, which the caller zeroes once
        // written (DESIGN 1033)
        SGCL_API crypto::secret_bytes connect_request(const string& authority, std::string_view authorization) noexcept;

        // What a proxy answered a CONNECT: more bytes wanted, the tunnel up
        // (a 2xx, its head `head` bytes long), credentials wanted (407),
        // the tunnel refused (another status), or an answer that is not a
        // response. A 2xx ends at its head (RFC 9110 §9.3.6: no content,
        // whatever Content-Length says); bytes past it, which the proxy
        // had no reason to send before the client spoke, are malformed
        struct ConnectAnswer {
            enum class kind : uint8_t { more, established, auth_required, refused, malformed };
            kind result = kind::more;
            int status = 0;
            string reason;
            size_t head = 0;
        };

        // `from`: where the search for the head's end goes on, the bytes
        // before it searched by an earlier call over fewer of them (a
        // reader passes how far its last `more` searched, so that a head
        // read in pieces is searched in time linear in it, each byte at most
        // three times; DESIGN 1628)
        SGCL_API ConnectAnswer read_connect_answer(std::string_view bytes, size_t max_head, size_t from = 0) noexcept;
    }

    // Which proxy a request of the client goes through: the URL of the
    // proxy of http:// requests and of https:// ones (empty: direct), and
    // NO_PROXY's list of hosts reached directly. A value of three strings,
    // read by each request; the URLs are checked when a request uses them.
    struct proxy {
        string http;       // http://, https://, socks5://, socks5h://, user:password@ for the credentials; empty: direct
        string https;
        string no_proxy;   // "localhost,.internal,10.0.0.0/8,example.com:8080", "*" for every host

        // None: every request direct
        proxy() noexcept = default;

        // Every request through the one at url, http:// and https:// alike
        SGCL_INLINE_HOT explicit proxy(const string& url) noexcept
        : http(url)
        , https(url) {
        }

        // The environment's, as curl reads it: http_proxy (in lower case
        // only: a CGI program gets a request's Proxy field as HTTP_PROXY)
        // for http://, https_proxy or HTTPS_PROXY for https://, all_proxy
        // or ALL_PROXY for either when its own is not set, no_proxy or
        // NO_PROXY; the lower case first, an empty value as none
        SGCL_API static proxy from_environment() noexcept;

        // The proxy a request to target goes through: its URL (with the
        // scheme and port it is taken with), none for a direct one, or the
        // error of a URL that is not a proxy's (net::errc::invalid_url,
        // unsupported_scheme)
        SGCL_API expected<optional<net::url>, io::error> for_url(const net::url& target) const noexcept;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::http::proxy) == 24);
    static_assert(alignof(sgcl::net::http::proxy) == 8);
}
#endif
// ABI layout end
