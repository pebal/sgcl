//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/http/response_writer.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/io/file.h>
#include <sgcl/io/reader.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/http/cookie.h>
#include <sgcl/net/http/headers.h>
#include <src/net/http/detail/h2/hpack.h>

#include <sgcl/net/http/response_writer.h>
#include <sgcl/time/layout.h>
#include <sgcl/time/datetime.h>
#include <src/net/http/detail/wire_state.h>
#include <src/net/http/response_writer_state.h>
#include <cerrno>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <unistd.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <system_error>

namespace sgcl::inline v1::net::http {
    namespace detail {
        constinit std::atomic<void (*)()> date_line_test_hook = {nullptr};

        DateCache& date_cache() noexcept {
            static DateCache cache;
            return cache;
        }
    }

    response_writer& response_writer::set_status(int code) {
        _check_status(code);
        if (!_impl->head_sent) {
            _impl->status = code;
            _impl->touched = true;
        }
        return *this;
    }

    int response_writer::status() const noexcept {
        return _impl->status;
    }

    response_writer& response_writer::set_header(const string& name, const string& value) noexcept {
        _impl->fields.set(name, value);
        return *this;
    }

    response_writer& response_writer::add_header(const string& name, const string& value) noexcept {
        _impl->fields.add(name, value);
        return *this;
    }

    response_writer& response_writer::add_cookie(const cookie& c) {
        _impl->fields.add("Set-Cookie", c.to_string());
        return *this;
    }

    auto response_writer::headers() const noexcept -> http::headers& {
        return _impl->fields;
    }

    namespace {
        // A write into a response that has gone (a writer kept past it)
        io::error gone_error() noexcept {
            return io::error(io::errc::closed, "write", "response");
        }
    }

    auto response_writer::write(span<const byte> data) const noexcept -> expected<size_t, io::error> {
        return _write(data);
    }

    auto response_writer::_write(span<const byte> data) const noexcept -> expected<size_t, io::error> {
        if (_impl->ended) {
            return io::detail::fail(gone_error());
        }
        if (_impl->failed) [[unlikely]] {
            return io::detail::fail(*_impl->failed);
        }
        _impl->take_file();
        _impl->body.append(data.data(), data.size());
        _impl->touched = true;
        return data.size();
    }

    auto response_writer::write(const io::file& f) const -> expected<size_t, io::error> {
        io::detail::check_empty(f);   // an empty file: logic_error at the call, the writer untouched
        if (_impl->ended) {
            return io::detail::fail(gone_error());
        }
        if (_impl->failed) [[unlikely]] {
            return io::detail::fail(*_impl->failed);
        }
        return _impl->write_file(f);
    }

    void response_writer::error(int code, string_view message) {
        set_status(code);
        if (_impl->ended) {
            return;
        }
        if (!_impl->head_sent) {
            _impl->file = io::file();
            _impl->has_file = false;
            _impl->body.release();
            _impl->fields.erase("Content-Length");
            _impl->fields.set("Content-Type", "text/plain; charset=utf-8");
            _impl->fields.set("X-Content-Type-Options", "nosniff");
        }
        _impl->body.append(message);
        _impl->body.append("\n", 1);
    }

    void response_writer::redirect(const string& location, int code) {
        if (code < 300 || code > 399) {
            throw invalid_argument("http::response_writer: a redirect's status is 3xx");
        }
        set_status(code);
        _impl->fields.set("Location", location);
    }

    auto response_writer::hijack() noexcept -> expected<pair<net::connection, io::reader>, io::error> {
        if (_impl->record) {
            return io::detail::fail(io::error(std::make_error_code(std::errc::operation_not_supported), "hijack", "response recorder"));
        }
        if (_impl->h2) {
            // an HTTP/2 stream is not a connection (Go: no Hijacker in HTTP/2)
            return io::detail::fail(io::error(std::make_error_code(std::errc::operation_not_supported), "hijack", "HTTP/2 response"));
        }
        if (_impl->head_sent || _impl->hijacked) {
            return io::detail::fail(io::error(io::errc::closed, "hijack", "response"));
        }
        _impl->hijacked = true;
        _impl->close_after = true;
        _impl->wire->disarm_idle();   // a body's idle deadline (body_idle_timeout) not handed over with the connection
        return pair<net::connection, io::reader>(_impl->wire->connection(), io::reader(_impl->wire));
    }

    auto response_writer::trailers() const noexcept -> http::headers& {
        return _impl->trailers;
    }

    auto response_writer::send_informational(int code, const http::headers& fields) const -> expected<void, io::error> {
        _check_informational(code);
        return _impl->informational(code, fields).wait();
    }

    auto response_writer::async_send_informational(int code, const http::headers& fields) const -> async::task<expected<void, io::error>> {
        _check_informational(code);
        return _impl->informational(code, fields);
    }

    bool response_writer::header_sent() const noexcept {
        return _impl->head_sent;
    }

    auto response_writer::_co_flush(tracked_ptr<detail::WriterImpl> impl) noexcept -> async::task<expected<void, io::error>> {
        if (impl->hijacked || impl->ended) {
            co_return io::detail::fail(io::error(io::errc::closed, "flush", "response"));
        }
        co_return co_await impl->flush();
    }

    namespace detail {
        void WriterAccess::json_head(const response_writer& w) {
            if (!w._impl->ended && !w._impl->head_sent) {
                w._impl->file = io::file();
                w._impl->has_file = false;
                w._impl->body.release();
                w._impl->fields.erase("Content-Length");
            }
            w._impl->fields.set("Content-Type", "application/json");
        }

        auto WriterAccess::held_error(const response_writer& w) noexcept -> expected<void, io::error> {
            if (w._impl->ended) {
                return io::detail::fail(gone_error());
            }
            if (w._impl->failed) [[unlikely]] {
                return io::detail::fail(*w._impl->failed);
            }
            return {};
        }

        void WriterAccess::abort(const response_writer& w) noexcept {
            w._impl->aborted = true;
            w._impl->close_after = true;
            if (w._impl->head_sent) {
                w._impl->body.clear();   // never sent (WriterImpl::_broken_off): not counted as the body's bytes either
            }
        }

        auto WriterAccess::flush_start(const response_writer& w, expected<void, io::error>& now) -> optional<async::task<expected<void, io::error>>> {
            auto& impl = *w._impl;
            if (impl.hijacked || impl.ended) {
                now = io::detail::fail(io::error(io::errc::closed, "flush", "response"));
                return nullopt;
            }
            return impl.flush_start(now);
        }

        auto WriterAccess::take_over(const response_writer& w, std::string& rest) noexcept -> expected<net::connection, io::error> {
            auto h = const_cast<response_writer&>(w).hijack();
            if (!h) {
                return unexpected(h.error());
            }
            auto& wire = *w._impl->wire;
            rest.assign(wire.view());
            wire.consume(rest.size());
            return h->first;
        }
    }
}

namespace sgcl::inline v1::net::http {
    namespace detail {
        size_t make_date_line(const time::datetime& now, char (&out)[DateCache::Words * 8]) noexcept {
            auto text = now.format(time::http);
            auto v = text.as_string_view();
            size_t n = 0;
            for (char c : std::string_view("Date: ")) {
                out[n++] = c;
            }
            for (size_t i = 0; i < v.size() && n < sizeof(out) - 2; ++i) {
                out[n++] = v[i];
            }
            out[n++] = '\r';
            out[n++] = '\n';
            return n;
        }

        size_t date_line_now(char (&out)[DateCache::Words * 8]) noexcept {
            auto now = time::now();
            int64_t second = now.unix_seconds();
            auto& c = date_cache();
            uint64_t s = c.sequence.load(std::memory_order_acquire);
            if (!(s & 1) && c.second.load(std::memory_order_relaxed) == second) {
                uint64_t w[DateCache::Words];
                for (size_t i = 0; i < DateCache::Words; ++i) {
                    w[i] = c.words[i].load(std::memory_order_relaxed);
                }
                auto n = c.size.load(std::memory_order_relaxed);
                std::atomic_thread_fence(std::memory_order_acquire);   // the loads above before the count's second look
                if (c.sequence.load(std::memory_order_relaxed) == s && n <= sizeof(w)) {
                    sgcl::detail::copy_bytes(out, w, n);
                    return n;
                }
            }
            char line[DateCache::Words * 8] = {};
            size_t n = make_date_line(now, line);
            sgcl::detail::copy_bytes(out, line, n);
            if (!(s & 1) && c.sequence.compare_exchange_strong(s, s + 1, std::memory_order_acquire, std::memory_order_relaxed)) {
                std::atomic_thread_fence(std::memory_order_release);   // the odd count before the stores below, for a reader's second look
                uint64_t w[DateCache::Words];
                std::memcpy(w, line, sizeof(w));
                c.second.store(second, std::memory_order_relaxed);   // any order: the count makes the stores one
                c.size.store(uint32_t(n), std::memory_order_relaxed);
                for (size_t i = 0; i < DateCache::Words; ++i) {
                    c.words[i].store(w[i], std::memory_order_relaxed);
                    if (i == DateCache::Words / 2) {
                        if (auto hook = date_line_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
                            hook();
                        }
                    }
                }
                c.sequence.store(s + 2, std::memory_order_release);
            }
            return n;
        }

        void ResponseFields::encode(h2::Encoder& e, h2::Bytes& out) const noexcept {
            char code[4] = {char('0' + status / 100 % 10), char('0' + status / 10 % 10), char('0' + status % 10), 0};
            e.encode(out, ":status", std::string_view(code, 3));
            thread_local std::string lower;   // scratch: the names' lower case, kept with its capacity
            bool dated = false;
            for (auto& f : HeadersAccess::fields(fields)) {
                auto n = f.first.as_string_view();
                if (connection_field(n)) {
                    continue;
                }
                lower.assign(n);
                for (auto& c : lower) {
                    c = (c >= 'A' && c <= 'Z') ? char(c + 32) : c;
                }
                dated = dated || lower == "date";
                e.encode(out, lower, trim_ows(f.second.as_string_view()));   // no SP or HTAB at either end over HTTP/2 (RFC 9113 §8.2.1; HTTP/1.1's reader drops them)
            }
            if (length) {
                char digits[24];
                int k = std::snprintf(digits, sizeof(digits), "%llu", (unsigned long long)*length);
                e.encode(out, "content-length", std::string_view(digits, size_t(k)));
            }
            if (!dated) {
                thread_local std::string line;
                line.clear();
                append_date_line(line);   // "Date: ...\r\n"
                if (line.size() > 8) {
                    e.encode(out, "date", std::string_view(line).substr(6, line.size() - 8));
                }
            }
        }

        void TrailerFields::encode(h2::Encoder& e, h2::Bytes& out) const noexcept {
            thread_local std::string lower;
            for (auto& f : HeadersAccess::fields(fields)) {
                if (!trailer_writable(f.first.as_string_view(), f.second.as_string_view())) {
                    continue;
                }
                lower.assign(f.first.as_string_view());
                for (auto& c : lower) {
                    c = ascii_lower(c);
                }
                e.encode(out, lower, trim_ows(f.second.as_string_view()));   // no SP or HTAB at either end over HTTP/2 (RFC 9113 §8.2.1; HTTP/1.1's reader drops them)
            }
        }

        void InformationalFields::encode(h2::Encoder& e, h2::Bytes& out) const noexcept {
            char code[4] = {char('0' + status / 100 % 10), char('0' + status / 10 % 10), char('0' + status % 10), 0};
            e.encode(out, ":status", std::string_view(code, 3));
            thread_local std::string lower;
            for (auto& f : HeadersAccess::fields(fields)) {
                if (ResponseFields::connection_field(f.first.as_string_view())) {
                    continue;
                }
                lower.assign(f.first.as_string_view());
                for (auto& c : lower) {
                    c = ascii_lower(c);
                }
                e.encode(out, lower, trim_ows(f.second.as_string_view()));   // no SP or HTAB at either end over HTTP/2 (RFC 9113 §8.2.1; HTTP/1.1's reader drops them)
            }
        }
    }
}

namespace sgcl::inline v1::net::http {
    auto response_writer::flush() const -> expected<void, io::error> {
        return _co_flush(_impl).wait();
    }

    auto response_writer::async_flush() const noexcept -> async::task<expected<void, io::error>> {
        return _co_flush(_impl);
    }
}
