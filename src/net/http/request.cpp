//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/http/request.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/io/reader.h>
#include <sgcl/net/error.h>
#include <sgcl/net/http/form.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/http/multipart.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/tls.h>
#include <sgcl/net/url.h>
#include <src/core/detail/counted_memory.h>
#include <src/net/http/detail/parser.h>

#include <sgcl/net/http/request.h>
#include <sgcl/encoding/mime.h>
#include <sgcl/net/http/cookie.h>
#include <src/net/http/detail/auth.h>
#include <src/net/http/detail/wire.h>
#include <src/net/http/request_state.h>
#include <src/net/detail/secret_text.h>
#include <cassert>

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::net::http {
    request::request(const string& method, const string& url) noexcept
    : _impl(make_tracked<detail::RequestImpl>()) {
        _impl->method = method;
        _impl->url_text = url;
        if (auto u = net::url::parse(url)) {
            _impl->url = std::move(*u);
        }
    }

    auto request::method() const noexcept -> string {
        return _impl->method;
    }

    auto request::proto() const noexcept -> string {
        return _impl->h2 ? "HTTP/2.0" : _impl->minor == 0 ? "HTTP/1.0" : "HTTP/1.1";
    }

    auto request::url() const -> net::url {
        auto u = _impl->url_of();
        if (!u) {
            throw invalid_argument("http::request: the URL does not parse");
        }
        return *u;
    }

    auto request::header(string_view name) const noexcept -> string {
        return _impl->fields.get(name);
    }

    auto request::headers() const noexcept -> http::headers& {
        return _impl->fields;
    }

    request& request::set_header(const string& name, const string& value) noexcept {
        _impl->fields.set(name, value);
        return *this;
    }

    request& request::add_header(const string& name, const string& value) noexcept {
        _impl->fields.add(name, value);
        return *this;
    }

    request& request::set_body(const string& text) noexcept {
        _impl->secret_body.reset();   // a secret body it replaces zeroed now
        _impl->body_kind = detail::RequestBodyKind::text;
        _impl->text = text;
        return *this;
    }

    request& request::set_body(vector<byte> bytes) noexcept {   // by value: a vector's copy copies the bytes, its move does not
        _impl->secret_body.reset();
        _impl->body_kind = detail::RequestBodyKind::bytes;
        _impl->bytes = std::move(bytes);
        return *this;
    }

    request& request::set_body(const io::reader& stream, optional<uint64_t> length) {
        const io::reader& kept = io::detail::kept(stream, "net::http::request::set_body", "reader");   // an empty stream refused, the request unchanged (DESIGN 782)
        _impl->secret_body.reset();
        _impl->body_kind = detail::RequestBodyKind::stream;
        _impl->stream = kept;
        detail::set_optional(_impl->stream_length, length);
        return *this;
    }

    request& request::set_body(const http::form& f) noexcept {
        _impl->secret_body.reset();
        _impl->body_kind = detail::RequestBodyKind::form;
        _impl->form = detail::FormAccess::state(f);
        _impl->fields.set("Content-Type", f.content_type());
        return *this;
    }

    request& request::set_secret_body(string_view text) noexcept {
        if (text.empty()) {
            _impl->secret_body.reset();   // its secret_text zeroes it
            if (_impl->body_kind == detail::RequestBodyKind::secret) {
                _impl->body_kind = detail::RequestBodyKind::none;
            }
            return *this;
        }
        if (_impl->secret_body) {
            *_impl->secret_body = crypto::secret_text(text);   // the old text zeroed as it is replaced
        } else {
            _impl->secret_body = sgcl::detail::make_counted<crypto::secret_text>(text);
        }
        _impl->body_kind = detail::RequestBodyKind::secret;
        return *this;
    }

    auto request::secret_body() const noexcept -> const crypto::secret_text& {
        static const crypto::secret_text none;   // no secret: holds no byte
        return _impl->secret_body ? *_impl->secret_body : none;
    }

    request& request::set_secret_response(bool on) noexcept {
        _impl->secret_response = on;
        return *this;
    }

    bool request::secret_response() const noexcept {
        return _impl->secret_response;
    }

    request& request::set_authorization(string_view value) noexcept {
        if (value.empty()) {
            _impl->authorization.clear();
        } else {
            _impl->authorization = crypto::secret_text(value);
        }
        return *this;
    }

    request& request::set_bearer_token(string_view token) noexcept {
        if (token.empty()) {
            _impl->authorization.clear();
        } else {
            _impl->authorization = net::detail::secret_concat({"Bearer ", token});
        }
        return *this;
    }

    auto request::authorization() const noexcept -> const crypto::secret_text& {
        return _impl->authorization;
    }

    request& request::set_secret_header(const string& name, string_view value) noexcept {
        auto& list = _impl->secret_fields;
        for (size_t i = 0; i < list.size(); ++i) {
            if (detail::iequal(list[i].name.as_string_view(), name.as_string_view())) {
                if (value.empty()) {
                    list.erase(list.begin() + std::ptrdiff_t(i));   // the records after it moved over it, the last one destroyed: each value zeroed as it goes
                } else {
                    list[i].value = crypto::secret_text(value);   // the old value zeroed as it is replaced
                }
                return *this;
            }
        }
        if (!value.empty()) {
            list.push_back(detail::SecretField{name, crypto::secret_text(value)});   // a growth moves the records: their sources zeroed
        }
        return *this;
    }

    auto request::secret_header(string_view name) const noexcept -> const crypto::secret_text& {
        static const crypto::secret_text none;   // no secret: holds no byte
        const detail::SecretField* f = detail::secret_field_of(_impl->secret_fields, name);
        return f ? f->value : none;
    }

    request& request::set_basic_auth(string_view user, string_view password) noexcept {
        _impl->authorization = detail::basic_credentials(user, password);
        return *this;
    }

    auto request::basic_auth() const noexcept -> optional<http::credentials> {
        auto field = detail::authorization_of(*_impl);
        if (!field) {
            return nullopt;
        }
        auto up = detail::read_basic(*field);
        if (!up) {
            return nullopt;
        }
        return http::credentials{string(std::string_view(up->user)), std::move(up->password)};
    }

    request& request::set_credentials(const string& user, string_view password) noexcept {
        _impl->credentials.emplace(http::credentials{user, crypto::secret_text(password)});
        return *this;
    }

    auto request::authenticated_user() const noexcept -> string {
        auto u = _impl->attachment(&detail::AuthUserKey).template as<string>();
        return u ? *u : string();
    }

    auto request::path_value(string_view name) const noexcept -> string {
        for (auto& p : _impl->path_values) {
            if (p.first == name) {
                return p.second;
            }
        }
        return string();
    }

    auto request::query(string_view name) const noexcept -> string {
        auto u = _impl->url_of();
        if (!u || !u->has_query()) {
            return string();
        }
        return net::detail::UrlAccess::query_first(*u, name);
    }

    auto request::cookie(string_view name) const noexcept -> string {
        auto c = detail::request_cookie(_impl->fields, name);
        return c ? *c : string();
    }

    auto request::content_length() const noexcept -> optional<uint64_t> {
        return _impl->content_length;
    }

    auto request::remote_endpoint() const noexcept -> net::endpoint {
        return _impl->remote;
    }

    auto request::tls() const noexcept -> optional<net::tls::state> {
        return net::tls::state_of(_impl->conn);
    }

    auto request::stop() const noexcept -> async::stop_token {
        return _impl->stop;
    }

    request& request::set_stop(const async::stop_token& token) noexcept {
        _impl->stop = token;
        return *this;
    }

    request& request::set_url(const string& url) noexcept {
        _impl->url_text = url;
        _impl->url.reset();
        if (auto u = net::url::parse(url)) {
            _impl->url.emplace(std::move(*u));
        }
        _impl->url_later = false;
        _impl->url_set = true;
        return *this;
    }

    auto request::body() const noexcept -> io::reader {
        if (!_impl->body) {
            return io::reader(detail::no_body);
        }
        return io::reader(_impl->body);
    }

    auto request::multipart(const multipart_reader::limits& l) const noexcept -> expected<multipart_reader, io::error> {
        auto boundary = detail::multipart_boundary(_impl->fields.get("Content-Type").as_string_view());
        if (!boundary) {
            return unexpected(net::detail::net_error(boundary.error(), "multipart", _impl->fields.get("Content-Type")));
        }
        return multipart_reader(body(), *boundary, l);
    }

    auto request::trailers() const noexcept -> http::headers {
        return _impl->body ? _impl->body->trailers() : http::headers();
    }

    auto request::_co_bytes(tracked_ptr<detail::RequestImpl> impl) noexcept -> async::task<expected<vector<byte>, io::error>> {
        if (!impl->body) {
            co_return vector<byte>();
        }
        co_return co_await impl->body->read_everything();
    }

    auto request::_co_form(tracked_ptr<detail::RequestImpl> impl) noexcept -> async::task<expected<net::query_params, io::error>> {
        if (impl->form_read) {
            co_return *impl->form_read;
        }
        auto type = encoding::mime::essence_of(impl->fields.get("Content-Type"));
        if (type == "application/x-www-form-urlencoded") {
            expected<string, io::error> text = string();
            if (impl->body) {
                impl->body->lower_limit(detail::FormValuesMax);   // read no further than the form may be: 413 past it, not the server's 32 MB first
                text = co_await impl->body->read_text();
            }
            if (!text) {
                co_return unexpected(text.error());
            }
            if (text->size() > detail::FormValuesMax) {
                co_return unexpected(net::detail::net_error(net::errc::body_too_large, "form"));
            }
            co_return net::query_params::parse(*text);
        }
        net::query_params out;
        if (type != "multipart/form-data") {
            co_return out;
        }
        request self(impl);
        auto m = self.multipart();
        if (!m) {
            co_return unexpected(m.error());
        }
        tracked_ptr block = make_tracked<detail::MultipartBlock>();   // managed: the body's reads may run on the pool
        size_t total = 0;
        for (;;) {
            auto p = co_await m->async_next();
            if (!p) {
                co_return unexpected(p.error());
            }
            if (!*p) {
                co_return out;
            }
            if (!(*p)->filename.empty() || (*p)->name.empty()) {
                continue;   // a file, or a part of no field: read past by the next
            }
            // a field's value of the peer's body (at most FormValuesMax),
            // across its reads: counted (RULES 3.6 e, DESIGN 1429)
            sgcl::detail::CountedString value;
            for (;;) {
                auto n = co_await m->async_read(slice<byte>(block, block->data(), block->size()));
                if (!n) {
                    co_return unexpected(n.error());
                }
                if (*n == 0) {
                    break;
                }
                total += *n;
                if (total > detail::FormValuesMax) {
                    co_return unexpected(net::detail::net_error(net::errc::body_too_large, "form"));
                }
                value.append(reinterpret_cast<const char*>(block->data()), *n);
            }
            if (auto added = out.add((*p)->name, string(std::string_view(value))); !added) {
                co_return unexpected(added.error());
            }
        }
    }

    auto request::_co_text(tracked_ptr<detail::RequestImpl> impl) noexcept -> async::task<expected<string, io::error>> {
        if (!impl->body) {
            co_return string();
        }
        co_return co_await impl->body->read_text();   // straight into the string
    }

    namespace detail {
        void RequestAccess::set_body(const request& r, slice<const byte> body) noexcept {
            r._impl->secret_body.reset();
            r._impl->body_kind = RequestBodyKind::held;
            r._impl->held = std::move(body);
        }

        void RequestAccess::forget_secrets(const request& r) noexcept {
            r._impl->authorization.clear();
            r._impl->secret_fields.clear();   // each value zeroed as its record goes
            r._impl->secret_body.reset();     // its secret_text zeroes it
            if (r._impl->body_kind == RequestBodyKind::secret) {
                r._impl->body_kind = RequestBodyKind::none;
            }
        }

        void RequestAccess::set_duplex(const request& r) noexcept {
            r._impl->duplex = true;
        }

        void RequestAccess::set_close_body(const request& r) noexcept {
            r._impl->close_body = true;
        }
    }
}

namespace sgcl::inline v1::net::http {
    auto request::async_text() const noexcept -> async::task<expected<string, io::error>> {
        return _co_text(_impl);
    }

    auto request::async_bytes() const noexcept -> async::task<expected<vector<byte>, io::error>> {
        return _co_bytes(_impl);
    }

    auto request::multipart() const noexcept -> expected<multipart_reader, io::error> {
        return multipart(multipart_reader::limits());
    }

    auto request::form() const -> expected<net::query_params, io::error> {
        return _co_form(_impl).wait();
    }

    auto request::async_form() const noexcept -> async::task<expected<net::query_params, io::error>> {
        return _co_form(_impl);
    }
}
