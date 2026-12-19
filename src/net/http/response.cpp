//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/http/response.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/io/error.h>
#include <sgcl/io/functions.h>
#include <sgcl/io/reader.h>
#include <sgcl/net/error.h>
#include <sgcl/net/http/cookie.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/http/response.h>
#include <sgcl/net/url.h>
#include <src/net/http/detail/wire.h>
#include <src/net/http/response_state.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <system_error>
#include <stdexcept>
#include <utility>

namespace sgcl::inline v1::net::http {
    int response::status() const noexcept {
        return _impl->status;
    }

    auto response::proto() const noexcept -> string {
        return _impl->h2 ? "HTTP/2.0" : _impl->minor == 0 ? "HTTP/1.0" : "HTTP/1.1";
    }

    bool response::ok() const noexcept {
        return _impl->status >= 200 && _impl->status < 300;
    }

    auto response::header(string_view name) const noexcept -> string {
        return _impl->fields.get(name);
    }

    auto response::headers() const noexcept -> const http::headers& {
        return _impl->fields;
    }

    auto response::content_length() const noexcept -> optional<uint64_t> {
        return _impl->content_length;
    }

    auto response::from_cache() const noexcept -> cache_status {
        return cache_status(_impl->cache);
    }

    auto response::age() const noexcept -> optional<duration> {
        if (!_impl->age) {
            return nullopt;
        }
        return duration(std::chrono::seconds(*_impl->age));
    }

    bool response::uncompressed() const noexcept {
        return _impl->uncompressed;
    }

    auto response::cookies() const noexcept -> vector<http::cookie> {
        vector<http::cookie> out;
        for (auto& f : detail::HeadersAccess::fields(_impl->fields)) {
            if (detail::iequal(f.first.as_string_view(), "set-cookie")) {
                if (auto c = detail::parse_cookie(f.second.as_string_view())) {
                    out.push_back(std::move(*c));
                }
            }
        }
        return out;
    }

    auto response::url() const noexcept -> net::url {
        return *_impl->url;
    }

    auto response::body() const noexcept -> io::reader {
        return _impl->reads_decoded ? _impl->decoded : io::reader(_impl->body);
    }

    auto response::trailers() const noexcept -> http::headers {
        return _impl->body->trailers();
    }

    // Safe beside a read on another thread (package 1412, round 4): the
    // body's claim stops that read, and its end is taken once, by the side
    // that claims it first (Body::close). Never throws: an HTTP/2 body not
    // read to its end resets its stream, which wakes the connection's
    // writer, and where that wake has to start the workers and the system
    // refuses a thread it threw (async's rule 5). Quiet: the writer is
    // queued for the workers' next start, which sends the reset. A start of
    // another thread of the library the quiet scope does not cover is
    // caught, a net: the one on this path was the timers', for an HTTP/1.1
    // connection given back to the pool with its idle expiry, which the
    // pool now keeps for the thread's next start and throws nothing for
    // (DESIGN 1500); the stop of a read under way goes through noexcept
    // calls that wake quietly. The claim is taken first, so the body counts
    // as closed and nothing closes it again (DESIGN 1495)
    void response::close() const noexcept {
        async::detail::QuietWakes quiet;
        try {
            _impl->body->close();
        } catch (const std::system_error&) {
        }
    }

    auto response::_decoded(const tracked_ptr<detail::ResponseImpl>& impl) noexcept -> io::reader {
        return impl->max_read ? io::reader(make_tracked<detail::BoundedRead>(impl->decoded, impl->max_read)) : impl->decoded;
    }

    namespace {
        // A whole-body read's end of its use of the body: after a read that
        // failed, the body given up (abandon: HTTP/2's stream reset, its
        // window given back), then the user's leave, whose last user gives
        // the body up when a close() came meanwhile. Both wake the
        // connection's writer over HTTP/2 (the reset, the window), and the
        // read may run where no worker runs (an executor's thread): a wake
        // that has to start the workers and cannot threw out of the read
        // (async's rule 5), its page saying it throws nothing, and the leave
        // was skipped, the body's user counted for good (a later close()
        // only stopped it). Quiet: the writer is queued for the workers'
        // next start, which sends the reset. A start of another thread of
        // the library is caught, and the leave runs all the same (DESIGN
        // 1500, the review of package 1495, L4). No suspension inside: the
        // scope is this thread's
        void end_body_use(detail::Body& body, bool failed) noexcept {
            async::detail::QuietWakes quiet;
            if (failed) {
                try {
                    body.abandon();
                } catch (const std::system_error&) {
                }
            }
            try {
                body.leave();
            } catch (const std::system_error&) {
            }
        }
    }

    // The whole body read as one user of it (Body::enter, leave): a close()
    // beside it never gives the body up under the read or its abandon. The
    // user leaves on every path, a read that throws included, which gives
    // the body up first (end_body_use)
    auto response::_co_bytes(tracked_ptr<detail::ResponseImpl> impl) noexcept -> async::task<expected<vector<byte>, io::error>> {
        if (!impl->body->enter()) {
            co_return unexpected(io::error(io::errc::closed, "read", "body"));
        }
        expected<vector<byte>, io::error> r;
        try {
            if (impl->reads_decoded) {
                r = co_await io::async_read_all(_decoded(impl));
            } else {
                impl->body->lower_limit(impl->max_read);   // 0 lowers nothing
                r = co_await impl->body->read_everything();
            }
        } catch (...) {
            end_body_use(*impl->body, true);
            throw;
        }
        end_body_use(*impl->body, !r);
        co_return r;
    }

    auto response::_co_secret_text(tracked_ptr<detail::ResponseImpl> impl) noexcept -> async::task<expected<crypto::secret_text, io::error>> {
        if (!impl->body->enter()) {
            co_return unexpected(io::error(io::errc::closed, "read", "body"));
        }
        expected<crypto::secret_bytes, io::error> r;
        try {
            impl->body->lower_limit(impl->max_read);   // 0 lowers nothing
            r = co_await impl->body->read_secret();   // the client asked for no coding: never through a decoder
        } catch (...) {
            end_body_use(*impl->body, true);
            throw;
        }
        end_body_use(*impl->body, !r);
        if (!r) {
            co_return unexpected(r.error());
        }
        co_return crypto::secret_text(std::move(*r));
    }

    auto response::_co_text(tracked_ptr<detail::ResponseImpl> impl) noexcept -> async::task<expected<string, io::error>> {
        if (!impl->body->enter()) {
            co_return unexpected(io::error(io::errc::closed, "read", "body"));
        }
        expected<string, io::error> r;
        try {
            if (impl->reads_decoded) {
                r = co_await io::async_read_all_text(_decoded(impl));
            } else {
                impl->body->lower_limit(impl->max_read);   // 0 lowers nothing
                r = co_await impl->body->read_text();   // straight into the string
            }
        } catch (...) {
            end_body_use(*impl->body, true);
            throw;
        }
        end_body_use(*impl->body, !r);
        co_return r;
    }
}

namespace sgcl::inline v1::net::http {
    namespace detail {
        auto BoundedRead::async_read(slice<byte> out) noexcept -> async::task<expected<size_t, io::error>> {
            auto r = co_await _from.async_read(out);
            if (r && (_read += *r) > _most) {
                co_return unexpected(net::detail::net_error(net::errc::body_too_large, "read", "body"));
            }
            co_return r;
        }
    }
}

namespace sgcl::inline v1::net::http {
    auto response::async_text() const noexcept -> async::task<expected<string, io::error>> {
        return _co_text(_impl);
    }

    auto response::async_bytes() const noexcept -> async::task<expected<vector<byte>, io::error>> {
        return _co_bytes(_impl);
    }

    auto response::async_secret_text() const -> async::task<expected<crypto::secret_text, io::error>> {
        if (!_impl->secret) {
            throw std::logic_error("sgcl::net::http::response::secret_text: the request was sent without set_secret_response");
        }
        return _co_secret_text(_impl);
    }

    auto response::secret_text() const -> expected<crypto::secret_text, io::error> {
        return async_secret_text().wait();
    }
}
