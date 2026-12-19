//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/http/form.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/detail/drbg.h>
#include <sgcl/io/error.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/reader.h>

#include <sgcl/net/http/form.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/io/file.h>
#include <src/net/http/detail/mime.h>
#include <src/net/http/form_state.h>
#include <algorithm>
#include <string>
#include <string_view>

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::net::http {
    namespace detail {
        void quote_param(std::string& out, std::string_view v) noexcept {
            static constexpr char hex[] = "0123456789ABCDEF";
            out += '"';
            for (char c : v) {
                const auto u = uint8_t(c);
                if (c == '"' || c == '\\') {
                    out += '\\';
                    out += c;
                } else if ((u < 0x20 && c != '\t') || u == 0x7F) {
                    out += '%';
                    out += hex[u >> 4];
                    out += hex[u & 15];
                } else {
                    out += c;
                }
            }
            out += '"';
        }

        std::string form_part_head(const FormState& f, size_t i) noexcept {
            const FormPart& p = f.parts[i];
            std::string h;
            h.reserve(96 + p.name.size() + p.filename.size() + p.content_type.size() + f.boundary.size());
            if (i) {
                h += "\r\n";
            }
            h += "--";
            h += f.boundary.as_string_view();
            h += "\r\nContent-Disposition: form-data; name=";
            quote_param(h, p.name.as_string_view());
            if (!p.path.empty()) {
                h += "; filename=";
                quote_param(h, p.filename.as_string_view());
                h += "\r\nContent-Type: ";
                for (char c : p.content_type.as_string_view()) {
                    h += (uint8_t(c) < 0x20 && c != '\t') || uint8_t(c) == 0x7F ? ' ' : c;   // a type never ends the line
                }
            }
            h += "\r\n\r\n";
            return h;
        }

        std::string form_tail(const FormState& f) noexcept {
            std::string t;
            if (!f.parts.empty()) {
                t += "\r\n";
            }
            t += "--";
            t += f.boundary.as_string_view();
            t += "--\r\n";
            return t;
        }

        auto FormReader::_part() const noexcept -> const FormPart& {
            return _form->parts[_index];
        }

        bool FormReader::_is_file() const noexcept {
            return _index < _form->parts.size() && !_part().path.empty();
        }

        void FormReader::_start(size_t i) noexcept {
            _index = i;
            _at = 0;
            _phase = Phase::head;
            _text = i < _form->parts.size() ? form_part_head(*_form, i) : form_tail(*_form);
            _cur = _text;
        }

        void FormReader::_content() noexcept {
            _phase = Phase::content;
            _at = 0;
            if (_is_file()) {
                _left = _sizes[_index];
                _file = io::file();
                if (_left == 0) {
                    _start(_index + 1);
                }
            } else {
                _cur = _part().value.as_string_view();   // the form's string, which the form holds
                if (_cur.empty()) {
                    _start(_index + 1);
                }
            }
        }

        size_t FormReader::_copy_text(span<byte> out, size_t done) noexcept {
            if (_phase == Phase::done) {
                return 0;
            }
            size_t n = std::min(out.size() - done, _cur.size() - _at);
            sgcl::detail::copy_bytes(out.data() + done, _cur.data() + _at, n);
            _at += n;
            if (_at == _cur.size()) {
                if (_phase == Phase::head) {
                    if (_index < _form->parts.size()) {
                        _content();
                    } else {
                        _phase = Phase::done;
                    }
                } else {
                    _start(_index + 1);
                }
            }
            return n;
        }

        expected<pair<io::reader, uint64_t>, io::error> form_body(const tracked_ptr<FormState>& form) noexcept {
            vector<uint64_t> sizes;
            sizes.resize(form->parts.size());
            uint64_t total = form_tail(*form).size();
            for (size_t i = 0; i < form->parts.size(); ++i) {
                const FormPart& p = form->parts[i];
                total += form_part_head(*form, i).size();
                if (p.path.empty()) {
                    total += p.value.size();
                    continue;
                }
                auto st = io::stat(p.path);
                if (!st) {
                    return unexpected(st.error());
                }
                if (st->is_directory()) {
                    return unexpected(io::error(error_code(EISDIR, std::system_category()), "open", p.path));
                }
                sizes[i] = st->size;
                total += st->size;
            }
            tracked_ptr reader = make_tracked<FormReader>(form, std::move(sizes));
            return pair<io::reader, uint64_t>(io::reader(reader), total);
        }

        string form_boundary() noexcept {
            unsigned char r[16];
            crypto::detail::drbg_fill(r, sizeof r);
            static constexpr char hex[] = "0123456789abcdef";
            char b[32];
            for (size_t i = 0; i < 16; ++i) {
                b[2 * i] = hex[r[i] >> 4];
                b[2 * i + 1] = hex[r[i] & 15];
            }
            return string(std::string_view(b, sizeof b));
        }
    }

    form::form() noexcept
    : _s(make_tracked<detail::FormState>()) {
        _s->boundary = detail::form_boundary();
    }

    form::form(std::initializer_list<part> parts) noexcept
    : form() {
        for (const part& p : parts) {
            _s->parts.push_back(p._p);
        }
    }

    form& form::add(const string& name, const string& value) noexcept {
        return add(part(name, value));
    }

    form& form::add(const part& p) noexcept {
        _s->parts.push_back(p._p);
        return *this;
    }

    auto form::boundary() const noexcept -> string {
        return _s->boundary;
    }

    auto form::content_type() const noexcept -> string {
        return string::concat("multipart/form-data; boundary=", _s->boundary);
    }
}

namespace sgcl::inline v1::net::http {
    namespace detail {
        auto FormReader::read(span<byte> out) -> expected<size_t, io::error> {
            size_t done = 0;
            while (done < out.size()) {
                if (_phase == Phase::content && _is_file()) {
                    if (done) {
                        break;   // a file's read on its own: what is there is given now
                    }
                    if (!_file) {
                        auto f = io::open(_part().path);
                        if (!f) {
                            return io::detail::fail(f.error());
                        }
                        _file = *f;
                    }
                    auto n = _file.read(out.first(size_t(std::min<uint64_t>(out.size(), _left))));
                    if (auto r = _after_file_read(n)) {
                        return *r;
                    }
                    return *n;
                }
                size_t n = _copy_text(out, done);
                if (n == 0 && _phase == Phase::done) {
                    break;
                }
                done += n;
            }
            return done;
        }

        auto FormReader::async_read(slice<byte> out) noexcept -> async::task<expected<size_t, io::error>> {
            size_t done = 0;
            while (done < out.size()) {
                if (_phase == Phase::content && _is_file()) {
                    if (done) {
                        break;
                    }
                    if (!_file) {
                        auto f = co_await io::async_open(_part().path);
                        if (!f) {
                            co_return io::detail::fail(f.error());
                        }
                        _file = *f;
                    }
                    auto n = co_await _file.async_read(out.first(size_t(std::min<uint64_t>(out.size(), _left))));
                    if (auto r = _after_file_read(n)) {
                        co_return *r;
                    }
                    co_return *n;
                }
                size_t n = _copy_text(out, done);
                if (n == 0 && _phase == Phase::done) {
                    break;
                }
                done += n;
            }
            co_return done;
        }

        auto FormReader::_after_file_read(const expected<size_t, io::error>& n) -> optional<expected<size_t, io::error>> {
            if (!n) {
                (void)_file.close();
                return expected<size_t, io::error>(io::detail::fail(n.error()));
            }
            if (*n == 0) {
                (void)_file.close();
                return expected<size_t, io::error>(io::detail::fail(io::error(io::errc::unexpected_eof, "read", _part().path)));
            }
            _left -= *n;
            if (_left == 0) {
                (void)_file.close();
                _file = io::file();
                _start(_index + 1);
            }
            return nullopt;
        }
    }
}

namespace sgcl::inline v1::net::http {
    form::part form::file(const string& name, const string& path) noexcept {
        return file(name, path, detail::content_type_of(path.as_string_view()));
    }
}
