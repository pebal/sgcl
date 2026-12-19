//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/webdav/client.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/net/error.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response.h>
#include <sgcl/net/url.h>
#include <sgcl/net/webdav/types.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/zone.h>

#include <sgcl/net/webdav/client.h>
#include <src/net/detail/secret_base64.h>
#include <src/net/detail/secret_text.h>
#include <src/net/webdav/server_state.h>
#include <sgcl/encoding/xml.h>
#include <src/net/webdav/client_state.h>
#include <src/crypto/detail/key_gate.h>
#include <src/net/http/detail/client_use.h>
#include <cerrno>
#include <ctime>

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::net::webdav {
    namespace detail {
        io::error dav_status_error(int status, const char* op, const std::string& path) noexcept {
            int e = 0;
            switch (status) {
                case 404: e = ENOENT; break;
                case 409: e = ENOENT; break;      // a parent that is not there
                case 401:
                case 403: e = EACCES; break;
                case 405: e = EEXIST; break;      // MKCOL of what is there
                case 412: e = EEXIST; break;      // Overwrite: F and a destination there
                case 413: e = EFBIG; break;
                case 423: e = EBUSY; break;       // locked
                case 507: e = ENOSPC; break;
                default: break;
            }
            if (e) {
                return io::error(error_code(e, std::system_category()), string(op), string(path));
            }
            return io::error(net::make_error_code(net::errc::http_status), string(op), string(path + " " + std::to_string(status)));
        }

        optional<time::datetime> dav_parse_date(std::string_view s) noexcept {
            std::tm tm{};
            std::string t(s);
            if (!::strptime(t.c_str(), "%a, %d %b %Y %H:%M:%S GMT", &tm)) {
                return nullopt;
            }
            return time::datetime::from_unix(int64_t(::timegm(&tm)), time::zone::utc());
        }

        expected<vector<resource>, io::error> dav_read_multistatus(const std::string& text, const std::string& base_path, const char* op, const std::string& path) {
            auto doc = encoding::xml::parse(string(text));
            if (!doc || doc->local_name().as_string_view() != "multistatus" || doc->namespace_uri().as_string_view() != "DAV:") {
                return unexpected(net::detail::net_error(net::errc::http_status, string(op), string(path + ": not a multistatus")));
            }
            vector<resource> out;
            for (auto& r : doc->children()) {
                if (!r.is_element() || r.local_name().as_string_view() != "response") {
                    continue;
                }
                resource res;
                std::string href;
                for (auto& c : r.children()) {
                    if (!c.is_element()) {
                        continue;
                    }
                    if (c.local_name().as_string_view() == "href") {
                        href = std::string(c.text().as_string_view());
                        continue;
                    }
                    if (c.local_name().as_string_view() != "propstat") {
                        continue;
                    }
                    std::string status(c.child(string("{DAV:}status")).text().as_string_view());
                    if (status.find(" 200") == std::string::npos) {
                        continue;
                    }
                    for (auto& prop : c.child(string("{DAV:}prop")).children()) {
                        if (!prop.is_element() || prop.namespace_uri().as_string_view() != "DAV:") {
                            continue;
                        }
                        std::string_view n = prop.local_name().as_string_view();
                        if (n == "resourcetype") {
                            res.collection = prop.child(string("{DAV:}collection")).is_element();
                        } else if (n == "getcontentlength") {
                            res.size = std::strtoull(prop.text().c_str(), nullptr, 10);
                        } else if (n == "getlastmodified") {
                            res.modified = dav_parse_date(prop.text().as_string_view());
                        } else if (n == "getetag") {
                            res.etag = prop.text();
                        } else if (n == "getcontenttype") {
                            res.content_type = prop.text();
                        }
                    }
                }
                // the href: an absolute URL or a path; decoded, the base path taken off
                if (auto u = net::url::parse(string(href)); u && !u->scheme().empty()) {
                    href = std::string(u->path().as_string_view());
                }
                href = net::detail::url_unescape(href);
                if (!base_path.empty() && href.compare(0, base_path.size(), base_path) == 0) {
                    href.erase(0, base_path.size());
                }
                if (href.empty() || href[0] != '/') {
                    href.insert(0, "/");
                }
                if (res.collection && href.back() != '/') {
                    href += '/';
                }
                res.path = string(href);
                out.push_back(std::move(res));
            }
            return out;
        }
    }

    namespace {
        // "Basic " + base64(user ":" password) (RFC 7617 §2), made in wiping
        // storage: user:password lies in a secret_text of this call, the
        // credential in the one returned
        crypto::secret_text basic_authorization(std::string_view user, const crypto::secret_text& password) {
            crypto::secret_text joined = net::detail::secret_concat({user, ":", password.as_string_view()});
            crypto::secret_bytes out(6 + net::detail::base64_secret_size(joined.size()));
            byte* at = out.as_span().data();
            std::memcpy(at, "Basic ", 6);
            (void)net::detail::encode_base64_secret(reinterpret_cast<char*>(at + 6), joined.bytes().as_span());   // the constant-time coder (DESIGN 1582)
            return crypto::secret_text(std::move(out));
        }
    }

    client::client(string_view url, const client_options& o)
    : client(url, http::client(), o) {
        _s->own_client = true;   // made here: closed by close()
    }

    client::client(string_view url, const http::client& h, const client_options& o)
    : _s(make_tracked<State>()) {
        std::string base(url);
        std::string user(o.user.as_string_view());
        crypto::secret_text password(o.password);   // this call's copy of the options' secret, zeroed when it returns
        if (auto u = net::url::parse(url)) {
            if (user.empty() && !u->username().empty()) {
                user = net::detail::url_unescape(u->username().as_string_view());
                password = net::detail::url_password_secret(u->password().as_string_view());
            }
            _s->base_path = std::string(u->path().as_string_view());
        }
        // the credentials out of the URL the requests are sent to (and their
        // errors name), the options' or the URL's, whether or not it parses: up
        // to the last '@' of the authority, as the URL's parser reads a raw '@'
        // of a password
        if (size_t scheme = base.find("://"); scheme != std::string::npos) {
            size_t from = scheme + 3;
            size_t end = base.find_first_of("/?#", from);
            size_t at = base.rfind('@', end == std::string::npos ? std::string::npos : end - 1);
            if (at != std::string::npos && at >= from) {
                base.erase(from, at + 1 - from);
            }
        }
        while (!base.empty() && base.back() == '/') {
            base.pop_back();
        }
        while (!_s->base_path.empty() && _s->base_path.back() == '/') {
            _s->base_path.pop_back();
        }
        _s->base = base;
        _s->cfg = http::detail::ClientAccess::settings(h);
        _s->http = h;
        _s->http.credentials.reset();   // the settings hold them, closed by close()
        if (!user.empty()) {
            _s->authorization = basic_authorization(user, password);
        }
    }

    auto client::_url(const State& s, const string& path) -> std::string {
        std::string p(path.as_string_view());
        if (p.empty() || p[0] != '/') {
            p.insert(0, "/");
        }
        return s.base + detail::dav_escape(p);
    }

    auto client::_request(const State& s, const char* method, const string& path) -> http::request {
        http::request r(string(method), string(_url(s, path)));
        if (string token = s.if_token.load(); !token.empty()) {
            r.set_header(string("If"), string::concat("(<", token.as_string_view(), ">) (Not <DAV:no-lock>)"));
        }
        return r;
    }

    auto client::_co_propfind(tracked_ptr<State> s, string path, const char* depth, const char* op) noexcept -> async::task<expected<vector<resource>, io::error>> {
        auto r = _request(*s, "PROPFIND", path);
        r.set_header(string("Depth"), string(depth));
        r.set_header(string("Content-Type"), string("application/xml; charset=utf-8"));
        r.set_body(string(detail::DavPropfind));
        auto sent = detail::dav_send(*s, r);
        if (!sent) {
            co_return unexpected(io::error(io::errc::closed, string(op), string("the client is closed")));   // closed: nothing sent
        }
        auto res = co_await std::move(*sent);
        r.set_authorization(string_view());   // the library's own request: its secret zeroed once sent (RULES 3.17)
        if (!res) {
            co_return unexpected(res.error());
        }
        auto text = co_await res->async_text();
        if (!text) {
            co_return unexpected(text.error());
        }
        if (res->status() != 207) {
            co_return unexpected(detail::dav_status_error(res->status(), op, std::string(path.as_string_view())));
        }
        co_return detail::dav_read_multistatus(std::string(text->as_string_view()), s->base_path, op, std::string(path.as_string_view()));
    }

    auto client::_co_list(tracked_ptr<State> s, string path) noexcept -> async::task<expected<vector<resource>, io::error>> {
        // rules-lint: ok the program's path, held for the call it awaits
        std::string p(path.as_string_view());
        if (p.empty() || p.back() != '/') {
            p += '/';
        }
        auto all = co_await _co_propfind(s, string(p), "1", "webdav list");
        if (!all) {
            co_return unexpected(all.error());
        }
        vector<resource> out;
        std::string self = p[0] == '/' ? p : "/" + p;
        for (auto& r : *all) {
            std::string rp(r.path.as_string_view());
            if (rp == self || rp + "/" == self || rp == self.substr(0, self.size() - 1)) {
                continue;   // the collection itself
            }
            out.push_back(r);
        }
        co_return out;
    }

    auto client::_co_stat(tracked_ptr<State> s, string path) noexcept -> async::task<expected<resource, io::error>> {
        auto all = co_await _co_propfind(s, path, "0", "webdav stat");
        if (!all) {
            co_return unexpected(all.error());
        }
        if (all->empty()) {
            co_return unexpected(detail::dav_status_error(404, "webdav stat", std::string(path.as_string_view())));
        }
        co_return (*all)[0];
    }

    auto client::_co_read(tracked_ptr<State> s, string path) noexcept -> async::task<expected<string, io::error>> {
        auto r = _request(*s, "GET", path);
        auto sent = detail::dav_send(*s, r);
        if (!sent) {
            co_return unexpected(io::error(io::errc::closed, string("webdav read"), string("the client is closed")));   // closed: nothing sent
        }
        auto res = co_await std::move(*sent);
        r.set_authorization(string_view());   // the library's own request: its secret zeroed once sent (RULES 3.17)
        if (!res) {
            co_return unexpected(res.error());
        }
        auto text = co_await res->async_text();
        if (!text) {
            co_return unexpected(text.error());
        }
        if (res->status() != 200) {
            co_return unexpected(detail::dav_status_error(res->status(), "webdav read", std::string(path.as_string_view())));
        }
        co_return std::move(*text);
    }

    auto client::_co_simple(tracked_ptr<State> s, string method, string path, string body, string destination, string overwrite,
                                                             const char* op, string lock_token) noexcept -> async::task<expected<void, io::error>> {
        auto r = _request(*s, method.c_str(), path);
        if (!destination.empty()) {
            r.set_header(string("Destination"), string(_url(*s, destination)));
            r.set_header(string("Overwrite"), overwrite);
            if (method == "COPY" || method == "MOVE") {
                r.set_header(string("Depth"), string("infinity"));
            }
        }
        if (!lock_token.empty()) {
            r.set_header(string("Lock-Token"), lock_token);
        }
        if (method == "PUT") {
            r.set_body(body);
        }
        auto sent = detail::dav_send(*s, r);
        if (!sent) {
            co_return unexpected(io::error(io::errc::closed, string(op), string("the client is closed")));   // closed: nothing sent
        }
        auto res = co_await std::move(*sent);
        r.set_authorization(string_view());   // the library's own request: its secret zeroed once sent (RULES 3.17)
        if (!res) {
            co_return unexpected(res.error());
        }
        (void)co_await res->async_text();
        int st = res->status();
        if (st < 200 || st > 299 || st == 207) {
            co_return unexpected(detail::dav_status_error(st, op, std::string(path.as_string_view())));
        }
        co_return expected<void, io::error>();
    }

    auto client::_co_lock(tracked_ptr<State> s, string path, duration timeout) noexcept -> async::task<expected<string, io::error>> {
        auto r = _request(*s, "LOCK", path);
        int64_t secs = timeout.milliseconds() / 1000;
        r.set_header(string("Timeout"), string(secs > 0 ? "Second-" + std::to_string(secs) : std::string("Infinite")));
        r.set_header(string("Depth"), string("0"));
        r.set_header(string("Content-Type"), string("application/xml; charset=utf-8"));
        r.set_body(string("<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<D:lockinfo xmlns:D=\"DAV:\"><D:lockscope><D:exclusive/></D:lockscope>"
                          "<D:locktype><D:write/></D:locktype><D:owner>sgcl</D:owner></D:lockinfo>"));
        auto sent = detail::dav_send(*s, r);
        if (!sent) {
            co_return unexpected(io::error(io::errc::closed, string("webdav lock"), string("the client is closed")));   // closed: nothing sent
        }
        auto res = co_await std::move(*sent);
        r.set_authorization(string_view());   // the library's own request: its secret zeroed once sent (RULES 3.17)
        if (!res) {
            co_return unexpected(res.error());
        }
        (void)co_await res->async_text();
        if (res->status() != 200 && res->status() != 201) {
            co_return unexpected(detail::dav_status_error(res->status(), "webdav lock", std::string(path.as_string_view())));
        }
        std::string token(res->header(string("Lock-Token")).as_string_view());
        if (token.size() >= 2 && token.front() == '<' && token.back() == '>') {
            token = token.substr(1, token.size() - 2);
        }
        if (token.empty()) {
            co_return unexpected(net::detail::net_error(net::errc::http_status, "webdav lock", string(std::string(path.as_string_view()) + ": no Lock-Token")));
        }
        co_return string(token);
    }

    void client::if_token(const string& token) const {
        io::detail::held(_s, "net::webdav::client")->if_token.store(token);   // one store of the word
    }

    void client::close() const {
        State& s = *sgcl::detail::nonnull(io::detail::held(_s, "net::webdav::client"));   // an empty handle: logic_error here
        crypto::detail::close_keys(static_cast<detail::DavClientState&>(s));   // the Basic credential zeroed, at once or by the call beside this
        // the HTTP client's credentials zeroed, the pool's spaces answered
        // with them dropped; a client made here closed whole, one the
        // program gave left to it, its idle connections closed (DESIGN 1351)
        http::detail::close_settings(*http::detail::ClientAccess::pool(s.http), *s.cfg);
        if (s.own_client) {
            s.http.close();
        } else {
            s.http.close_idle_connections();
        }
    }

    namespace detail {
        optional<async::task<expected<http::response, io::error>>> dav_send(DavClientState& s, http::request& r) {
            {
                const crypto::detail::KeyUse<DavClientState> use(s);
                if (!use) {
                    return nullopt;
                }
                if (!s.authorization.empty()) {
                    r.set_authorization(s.authorization.as_string_view());   // the request's secret, never a field (DESIGN 1033)
                }
            }
            return http::detail::send_with(s.cfg, http::detail::ClientAccess::pool(s.http), r);
        }
    }
}
