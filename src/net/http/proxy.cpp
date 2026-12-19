//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/http/proxy.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/io/error.h>
#include <sgcl/net/error.h>
#include <sgcl/net/http/proxy.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/url.h>
#include <src/net/http/detail/auth.h>
#include <src/net/http/detail/parser.h>
#include <src/net/detail/secret_text.h>
#include <src/net/detail/url_text.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::net::http {
    namespace detail {
        expected<ProxyTarget, io::error> parse_proxy_url(const string& text) noexcept {
            std::string_view v = text.as_string_view();
            string full = v.find("://") == std::string_view::npos ? string::concat("http://", v) : text;
            auto u = net::url::parse(full);
            if (!u) {
                return unexpected(proxy_url_error(errc::invalid_url, text));
            }
            if (!u->has_host() || net::detail::UrlAccess::host_as_written(*u).empty()) {
                return unexpected(net::detail::net_error(errc::invalid_url, "proxy", net::detail::url_in_message(*u)));
            }
            ProxyTarget t;
            auto scheme = u->scheme();
            uint16_t default_port = 0;
            if (scheme == "http") {
                t.kind = ProxyKind::http;
                default_port = 80;
            } else if (scheme == "https") {
                t.kind = ProxyKind::https;
                default_port = 443;
            } else if (scheme == "socks5") {
                t.kind = ProxyKind::socks5;
                default_port = 1080;
            } else if (scheme == "socks5h") {
                t.kind = ProxyKind::socks5h;
                default_port = 1080;
            } else {
                return unexpected(net::detail::net_error(errc::unsupported_scheme, "proxy", net::detail::url_in_message(*u)));
            }
            t.host = net::detail::UrlAccess::host_as_written(*u);
            t.port = u->port() ? *u->port() : default_port;
            if (t.port == 0) {
                return unexpected(net::detail::net_error(errc::invalid_url, "proxy", net::detail::url_in_message(*u)));
            }
            t.username = string(std::string_view(net::detail::url_unescape(u->username().as_string_view())));
            // the password decoded straight into the secret, the decoding's own string zeroed (RULES 3.17)
            t.password = net::detail::url_password_secret(u->password().as_string_view());
            std::string port = std::to_string(t.port);
            t.shown = string::concat(scheme, "://", t.host, ':', port);
            t.named = t.has_credentials() ? string::concat(scheme, "://", u->username(), '@', t.host, ':', port) : t.shown;
            return t;
        }

        io::error proxy_url_error(errc e, const string& text) noexcept {
            return net::detail::net_error(e, "proxy", net::detail::unparsed_url_in_message(text));   // a text whose parse failed, its userinfo left out (DESIGN 1002, 1017)
        }

        crypto::secret_text ProxyTarget::basic() const noexcept {
            return basic_credentials(username.as_string_view(), password.as_string_view());
        }

        bool no_proxy_entry(std::string_view e, std::string_view host, const optional<ip_address>& address, uint16_t port) noexcept {
            if (e == "*") {
                return true;
            }
            if (e.find('/') != std::string_view::npos) {   // an IP network, CIDR: an address in it
                if (!address) {
                    return false;
                }
                auto n = net::detail::parse_network(string(e));
                return n && n->contains(address->unmap());
            }
            // an address alone ("10.1.2.3", "::1", "[::1]"), or with a port
            std::string_view name = e;
            optional<uint16_t> want_port;
            if (auto a = net::detail::IpText::parse(e)) {   // a bare IPv6 address has colons of its own
                return address && a->unmap() == address->unmap();
            }
            if (!e.empty() && e.front() == '[') {
                auto close = e.find(']');
                if (close == std::string_view::npos) {
                    return false;
                }
                name = e.substr(1, close - 1);
                auto rest = e.substr(close + 1);
                if (!rest.empty()) {
                    if (rest.front() != ':') {
                        return false;
                    }
                    auto p = net::detail::parse_port(rest.substr(1));
                    if (!p) {
                        return false;
                    }
                    want_port = *p;
                }
            } else if (auto colon = e.rfind(':'); colon != std::string_view::npos) {
                auto p = net::detail::parse_port(e.substr(colon + 1));
                if (!p) {
                    return false;
                }
                want_port = *p;
                name = e.substr(0, colon);
            }
            if (want_port && *want_port != port) {
                return false;
            }
            if (auto a = net::detail::IpText::parse(name)) {
                return address && a->unmap() == address->unmap();
            }
            if (address) {
                return false;   // a name never matches an address
            }
            // a domain: "example.com", ".example.com" and "*.example.com"
            // each match the name and every name under it, as curl reads
            // them; a dot at the end of either is not counted
            if (name.size() >= 2 && name[0] == '*' && name[1] == '.') {
                name.remove_prefix(2);
            } else if (!name.empty() && name[0] == '.') {
                name.remove_prefix(1);
            }
            if (!name.empty() && name.back() == '.') {
                name.remove_suffix(1);
            }
            if (name.empty()) {
                return false;
            }
            if (host.size() == name.size()) {
                return iequal(host, name);
            }
            return host.size() > name.size() && host[host.size() - name.size() - 1] == '.' && iequal(host.substr(host.size() - name.size()), name);
        }

        bool no_proxy_matches(std::string_view list, std::string_view host, uint16_t port) noexcept {
            if (list.empty()) {
                return false;
            }
            if (!host.empty() && host.back() == '.') {
                host.remove_suffix(1);
            }
            if (host.size() >= 2 && host.front() == '[' && host.back() == ']') {
                host = host.substr(1, host.size() - 2);
            }
            optional<ip_address> address = net::detail::IpText::parse(host);
            size_t i = 0;
            while (i < list.size()) {
                while (i < list.size() && (list[i] == ',' || list[i] == ' ' || list[i] == '\t')) {
                    ++i;
                }
                size_t j = i;
                while (j < list.size() && list[j] != ',' && list[j] != ' ' && list[j] != '\t') {
                    ++j;
                }
                if (j > i && no_proxy_entry(list.substr(i, j - i), host, address, port)) {
                    return true;
                }
                i = j;
            }
            return false;
        }

        crypto::secret_bytes connect_request(const string& authority, std::string_view authorization) noexcept {
            constexpr std::string_view Connect = "CONNECT ", Line = " HTTP/1.1\r\nHost: ", Proxy = "Proxy-Authorization: ", End = "\r\n";
            const std::string_view a = authority.as_string_view();
            const size_t n = Connect.size() + a.size() + Line.size() + a.size() + End.size()
                           + (authorization.empty() ? 0 : Proxy.size() + authorization.size() + End.size()) + End.size();
            crypto::secret_bytes out(n);
            byte* at = out.as_span().data();
            auto put = [&at](std::string_view v) {
                sgcl::detail::copy_bytes(at, v.data(), v.size());
                at += v.size();
            };
            put(Connect);
            put(a);
            put(Line);
            put(a);
            put(End);
            if (!authorization.empty()) {
                put(Proxy);
                put(authorization);
                put(End);
            }
            put(End);
            return out;
        }

        ConnectAnswer read_connect_answer(std::string_view bytes, size_t max_head, size_t from) noexcept {
            ConnectAnswer a;
            size_t end = find_head_end(bytes.data(), bytes.size(), std::min(from, bytes.size()));
            if (end == 0) {
                a.result = bytes.size() >= max_head ? ConnectAnswer::kind::malformed : ConnectAnswer::kind::more;
                return a;
            }
            if (end > max_head) {
                a.result = ConnectAnswer::kind::malformed;
                return a;
            }
            string head(bytes.substr(0, end));
            StatusLine line;
            headers fields;
            if (parse_response_head(head, line, fields)) {
                a.result = ConnectAnswer::kind::malformed;
                return a;
            }
            a.status = line.status;
            a.reason = string(head.as_string_view().substr(line.reason_at, line.reason_size));
            a.head = end;
            if (line.status >= 200 && line.status < 300) {
                a.result = end == bytes.size() ? ConnectAnswer::kind::established : ConnectAnswer::kind::malformed;
            } else if (line.status == 407) {
                a.result = ConnectAnswer::kind::auth_required;
            } else if (line.status < 200) {
                a.result = ConnectAnswer::kind::malformed;   // no 1xx before a tunnel: nothing was asked to continue
            } else {
                a.result = ConnectAnswer::kind::refused;
            }
            return a;
        }
    }

    proxy proxy::from_environment() noexcept {
        proxy p;
        string all = detail::env_first("all_proxy", "ALL_PROXY");
        p.http = detail::env_first("http_proxy");
        if (p.http.empty()) {
            p.http = all;
        }
        p.https = detail::env_first("https_proxy", "HTTPS_PROXY");
        if (p.https.empty()) {
            p.https = all;
        }
        p.no_proxy = detail::env_first("no_proxy", "NO_PROXY");
        return p;
    }

    auto proxy::for_url(const net::url& target) const noexcept -> expected<optional<net::url>, io::error> {
        auto scheme = target.scheme();
        const string& chosen = scheme == "https" ? https : scheme == "http" ? http : string();
        if (chosen.empty() || detail::no_proxy_matches(no_proxy.as_string_view(), net::detail::UrlAccess::host_as_written(target).as_string_view(), target.effective_port())) {
            return optional<net::url>();
        }
        auto t = detail::parse_proxy_url(chosen);
        if (!t) {
            return unexpected(t.error());
        }
        // the URL answered: the scheme and the port the proxy is taken
        // with, the host, and the userinfo as the program wrote it (its own
        // text, as url::password() is; DESIGN 761 Q9): read again from the
        // program's text, never from the target's secret
        std::string_view v = chosen.as_string_view();
        auto written = net::url::parse(v.find("://") == std::string_view::npos ? string::concat("http://", v) : chosen);
        if (!written) {
            return unexpected(detail::proxy_url_error(net::errc::invalid_url, chosen));
        }
        const std::string_view shown = t->shown.as_string_view();
        const std::string_view proxy_scheme = shown.substr(0, shown.find("://"));
        const std::string port = std::to_string(t->port);
        auto u = net::url::parse(written->username().empty() && written->password().empty()
                                     ? t->shown
                                     : string::concat(proxy_scheme, "://", written->username(), ':', written->password(), '@', t->host, ':', port));
        if (!u) {
            return unexpected(detail::proxy_url_error(net::errc::invalid_url, chosen));
        }
        return optional<net::url>(std::move(*u));
    }
}
