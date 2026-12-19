//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/connection.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/detail/tables.h>
#include <sgcl/io/error.h>
#include <sgcl/io/functions.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <sgcl/net/detail/fd.h>
#include <sgcl/net/error.h>
#include <sgcl/net/ip.h>

#include <sgcl/net/connection.h>
#include <sgcl/io/file.h>
#include <src/net/connection_state.h>
#include <src/net/detail/lent.h>
#include <algorithm>
#include <cassert>
#include <cstring>
#include <sys/stat.h>
#include <sys/types.h>
#include <fcntl.h>
#include <sys/uio.h>
#include <sys/un.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string_view>
#include <utility>
#include <vector>
#if defined(__linux__)
#include <csignal>
#include <pthread.h>
#include <sys/sendfile.h>
#endif

namespace sgcl::inline v1::net {
    namespace detail {
        constinit std::atomic<void (*)(time_point)> idle_arm_test_hook = {nullptr};
        constinit std::atomic<void (*)(const ConnImpl*, long)> socket_recv_test_hook = {nullptr};

        io::error wait_error(WaitResult r, const Descriptor& d, const char* op, const string& what) noexcept {
            if (r == WaitResult::closed) {
                return closed_error(op, what);
            }
            if (r == WaitResult::failed) {
                return io::error(d.wait_failure(), op, what);
            }
            return system_error(r == WaitResult::timed_out ? ETIMEDOUT : ECANCELED, op, what);
        }

        int set_keep_alive(int fd, std::chrono::nanoseconds idle) noexcept {
            int on = idle > std::chrono::nanoseconds::zero() ? 1 : 0;
            if (::setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &on, sizeof(on)) != 0) {
                return errno;
            }
            if (!on) {
                return 0;
            }
            auto s = std::chrono::ceil<std::chrono::seconds>(idle).count();
            int secs = int(std::clamp<long long>(s, 1, 0x7fffffff));
#if defined(TCP_KEEPALIVE)
            ::setsockopt(fd, IPPROTO_TCP, TCP_KEEPALIVE, &secs, sizeof(secs));
#elif defined(TCP_KEEPIDLE)
            ::setsockopt(fd, IPPROTO_TCP, TCP_KEEPIDLE, &secs, sizeof(secs));
#endif
#if defined(TCP_KEEPINTVL)
            ::setsockopt(fd, IPPROTO_TCP, TCP_KEEPINTVL, &secs, sizeof(secs));
#endif
#if defined(TCP_KEEPCNT)
            int count = 9;
            ::setsockopt(fd, IPPROTO_TCP, TCP_KEEPCNT, &count, sizeof(count));
#endif
            return 0;
        }

        expected<void, io::error> Readiness::await_resume() noexcept {
            auto r = _op->await_resume();
            _let_go();   // the wait's end: a close made meanwhile closes the number here (DESIGN 1675)
            _c->waited_readable();   // the edge this wait took is no more the readiness's: the next read tries (DESIGN 1436)
            if (r == WaitResult::ready) {
                return expected<void, io::error>();
            }
            return fail(wait_error(r, *_d, "read", _c->describe()));
        }

        expected<size_t, io::error> ConnRawReader::read(span<byte> buffer) {
            return _c->raw_read(buffer);
        }

        // The async form holds its slice, and so the buffer's owner, until
        // the read ends, as every async form of io's families does (DESIGN
        // 833); the raw read itself takes the buffer lent. A transport that
        // tries reads (the simulated network) gives the bytes there with no
        // frame of its own, as a task's async_read takes them
        static async::task<expected<size_t, io::error>> raw_read_held(tracked_ptr<ConnImpl> c, slice<byte> buffer) noexcept {
            if (c->tries_reads()) {
                auto r = c->try_raw_read(buffer);
                if (!r) {
                    co_return fail(r);
                }
                if (*r) {
                    co_return **r;
                }
            }
            co_return co_await c->awaited_raw_read(buffer);
        }

        async::task<expected<size_t, io::error>> ConnRawReader::async_read(const slice<byte>& buffer) noexcept {
            return raw_read_held(_c, buffer);
        }

        optional<pair<uint64_t, uint64_t>> file_rest(const io::file& f) {
            const int fd = f.fd();
            struct stat st;
            if (fd < 0 || ::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
                return nullopt;
            }
            const off_t at = ::lseek(fd, 0, SEEK_CUR);
            if (at < 0) {
                return nullopt;
            }
            const uint64_t size = uint64_t(st.st_size);
            return pair<uint64_t, uint64_t>(uint64_t(at), size > uint64_t(at) ? size - uint64_t(at) : 0);
        }
    }

    auto connection::read(span<byte> buffer) const -> expected<size_t, io::error> {
        return _block_read(buffer);
    }

    auto connection::async_read(const slice<byte>& buffer) const -> async::task<expected<size_t, io::error>> {
        return _co_read(buffer);
    }

    auto connection::read_full(span<byte> buffer) const -> expected<size_t, io::error> {
        return _get().read_full(buffer);
    }

    auto connection::async_read_full(const slice<byte>& buffer) const -> async::task<expected<size_t, io::error>> {
        return _get().async_read_full(buffer);
    }

    auto connection::read_all() const -> expected<vector<byte>, io::error> {
        return _get().read_all();
    }

    auto connection::async_read_all() const -> async::task<expected<vector<byte>, io::error>> {
        return _get().async_read_all();
    }

    auto connection::read_all_text() const -> expected<string, io::error> {
        return _get().read_all_text();
    }

    auto connection::async_read_all_text() const -> async::task<expected<string, io::error>> {
        return _get().async_read_all_text();
    }

    void connection::set_max_line(size_t bytes) const {
        _get().set_max_line(bytes);
    }

    size_t connection::max_line() const {
        return _get().max_line();
    }

    auto connection::read_from(const io::file& f) const -> expected<size_t, io::error> {
        detail::ConnImpl& c = _get();   // an empty connection first, then an empty file (file_rest)
        auto span = detail::file_rest(f);
        if (!span) {
            return io::copy(*this, f);   // the loop through a block (functions.h)
        }
        auto r = c.send_file(f.fd(), span->first, span->second);
        if (r) {
            ::lseek(f.fd(), off_t(span->first + *r), SEEK_SET);
        }
        return r;
    }

    auto connection::copy_to(const io::writer& w) const -> expected<size_t, io::error> {
        (void)_get();   // this connection's logic_error before the writer's
        return io::copy(w, *this);
    }

    auto connection::copy_to(const net::connection& other) const -> expected<size_t, io::error> {
        return _copy_to(other);
    }

    auto connection::async_copy_to(io::writer w) const -> async::task<expected<size_t, io::error>> {
        (void)_get();
        return io::async_copy(std::move(w), *this);
    }

    auto connection::async_copy_to(const net::connection& other) const -> async::task<expected<size_t, io::error>> {
        return _async_copy_to(other);
    }

    auto connection::_copy_to(const net::connection& other) const -> expected<size_t, io::error> {
        (void)_get();   // either connection empty: its logic_error, this one's first
        (void)other._get();
        return io::copy(io::writer(other), io::reader(*this));
    }

    auto connection::_async_copy_to(const net::connection& other) const -> async::task<expected<size_t, io::error>> {
        (void)_get();
        (void)other._get();
        return io::async_copy(io::writer(other), io::reader(*this));
    }

    auto connection::close() const -> expected<void, io::error> {
        return _get().close();
    }

    auto connection::close_write() const -> expected<void, io::error> {
        return _get().close_write();
    }

    bool connection::is_closed() const {
        return _get().is_closed();
    }

    int connection::fd() const {
        return _get().socket_fd();
    }

    auto connection::send_descriptors(span<const byte> data, span<const int> fds) const -> expected<size_t, io::error> {
        return _get().send_rights(data, fds);
    }

    auto connection::async_send_descriptors(const slice<const byte>& data, span<const int> fds) const -> async::task<expected<size_t, io::error>> {
        return _get().async_send_rights(data, std::vector<int>(fds.begin(), fds.end()));
    }

    auto connection::receive_descriptors(span<byte> buffer, size_t max) const -> expected<received, io::error> {
        auto r = _get().receive_rights(buffer, max);
        if (!r) {
            return detail::fail(r);
        }
        return _received(*r);
    }

    auto connection::local_endpoint() const -> endpoint {
        return _get().local_endpoint();
    }

    auto connection::remote_endpoint() const -> endpoint {
        return _get().remote_endpoint();
    }

    auto connection::path() const -> string {
        return _get().path();
    }

    void connection::set_deadline(time_point t) const {
        _get().set_deadline(detail::Descriptor::Read, t);
        _get().set_deadline(detail::Descriptor::Write, t);
    }

    void connection::set_read_deadline(time_point t) const {
        _get().set_deadline(detail::Descriptor::Read, t);
    }

    void connection::set_write_deadline(time_point t) const {
        _get().set_deadline(detail::Descriptor::Write, t);
    }

    auto connection::read_deadline() const -> time_point {
        return _get().deadline(detail::Descriptor::Read);
    }

    auto connection::write_deadline() const -> time_point {
        return _get().deadline(detail::Descriptor::Write);
    }

    auto connection::set_no_delay(bool on) const -> expected<void, io::error> {
        return _get().set_no_delay(on);
    }

    auto connection::set_keep_alive(duration idle) const -> expected<void, io::error> {
        return _get().set_keep_alive(std::chrono::nanoseconds(idle));
    }

    auto connection::peer_credentials() const -> expected<net::peer_credentials, io::error> {
        return _get().peer_credentials();
    }

    pair<connection, connection> connection::in_memory() noexcept {
        tracked_ptr<detail::MemoryPipe> a = make_tracked<detail::MemoryPipe>();
        tracked_ptr<detail::MemoryPipe> b = make_tracked<detail::MemoryPipe>();
        return pair<connection, connection>(connection(tracked_ptr<detail::ConnImpl>(make_tracked<detail::MemoryConn>(a, b))),
                                connection(tracked_ptr<detail::ConnImpl>(make_tracked<detail::MemoryConn>(b, a))));
    }

    auto connection::_close(tracked_ptr<detail::ConnImpl> c) noexcept -> async::task<expected<void, io::error>> {
        co_return co_await c->async_close();
    }

    auto connection::_close_write(tracked_ptr<detail::ConnImpl> c) noexcept -> async::task<expected<void, io::error>> {
        co_return co_await c->async_close_write();
    }

    auto connection::_get() const -> detail::ConnImpl& {
        return *io::detail::held(_impl, "net::connection");
    }

    auto connection::_block_read(span<byte> buffer) const -> expected<size_t, io::error> {
        return _get().read(buffer);
    }

    auto connection::_co_read(const slice<byte>& buffer) const -> async::task<expected<size_t, io::error>> {
        return _get().async_read(buffer);
    }

    auto connection::_block_read_line() const -> expected<optional<string>, io::error> {
        return _get()._block_read_line();
    }

    auto connection::_co_read_line() const -> async::task<expected<optional<string>, io::error>> {
        return _get()._co_read_line();
    }

    auto connection::_block_write(span<const byte> data) const -> expected<size_t, io::error> {
        return _get().lent_write(data);
    }

    auto connection::_co_write(const slice<const byte>& data) const -> async::task<expected<size_t, io::error>> {
        return _get().async_write(data);
    }

    auto connection::_co_write(const string& text) const -> async::task<expected<size_t, io::error>> {
        return _get().async_write(as_bytes(text.as_slice()));
    }

    // Text without an owner, copied once into what the task holds: a string
    // up to a string's max_size(), a managed buffer of bytes above it (4 GiB
    // and more write as the slice form does; no length throws)
    auto connection::_co_write_copy(span<const byte> text) const -> async::task<expected<size_t, io::error>> {
        auto& c = _get();   // an empty handle throws here, before the copy
        if (text.size() <= string::max_size()) {
            return c.async_write(as_bytes(string(text).as_slice()));
        }
        vector<byte> copy;
        sgcl::detail::VectorOverwrite::resize(copy, text.size());   // every byte written below
        sgcl::detail::copy_bytes(copy.data(), text.data(), text.size());
        return c.async_write(copy.as_slice());   // the task holds the slice, and so the buffer
    }

    auto connection::_received(const detail::ConnRightsRead& r) noexcept -> received {
        received out;
        out.size = r.bytes;
        for (int fd : r.fds) {
            out.files.push_back(io::from_fd(fd, string("descriptor")));
        }
        return out;
    }

    auto connection::_co_receive_descriptors(tracked_ptr<detail::ConnImpl> c, slice<byte> buffer, size_t max) noexcept -> async::task<expected<received, io::error>> {
        auto r = co_await c->async_receive_rights(buffer, max);
        if (!r) {
            co_return detail::fail(r);
        }
        co_return _received(*r);
    }

    auto connection::_co_read_from(net::connection self, io::file f) noexcept -> async::task<expected<size_t, io::error>> {
        auto span = detail::file_rest(f);
        if (!span) {
            co_return co_await io::async_copy(io::writer(self), io::reader(f));   // the loop through a managed block (functions.h)
        }
        auto r = co_await self._get().async_send_file(f.fd(), span->first, span->second);
        if (r) {
            ::lseek(f.fd(), off_t(span->first + *r), SEEK_SET);
        }
        co_return r;
    }

    auto listener::close() const -> expected<void, io::error> {
        return _get().close();
    }

    bool listener::is_closed() const {
        return _get().is_closed();
    }

    auto listener::local_endpoint() const -> endpoint {
        return _get().local_endpoint();
    }

    auto listener::path() const -> string {
        return _get().path();
    }

    auto listener::_get() const -> detail::ListenerImpl& {
        return *io::detail::held(_impl, "net::listener");
    }

    auto listener::_block_accept() const -> expected<connection, io::error> {
        return _get()._block_accept();
    }

    auto listener::_co_accept() const -> async::task<expected<connection, io::error>> {
        return _get()._co_accept();
    }
}

namespace sgcl::inline v1::io::detail {
    template<>
    const ReaderTable& reader_table<net::detail::ConnImpl>() noexcept {
        return make_reader_table<net::detail::ConnImpl>();
    }

    template<>
    const WriterTable& writer_table<net::detail::ConnImpl>() noexcept {
        return make_writer_table<net::detail::ConnImpl>();
    }
}

namespace sgcl::inline v1::net {
    async::task<expected<size_t, io::error>> connection::async_read_from(io::file f) const {
        (void)_get();                 // an empty connection: logic_error at the call, before the task
        io::detail::check_empty(f);   // an empty file likewise
        return _co_read_from(*this, std::move(f));
    }
}

namespace sgcl::inline v1::net {
    auto connection::read_line() const -> expected<optional<string>, io::error> {
        return _block_read_line();
    }

    auto connection::async_read_line() const -> async::task<expected<optional<string>, io::error>> {
        return _co_read_line();
    }

    auto connection::write(span<const byte> data) const -> expected<size_t, io::error> {
        return _block_write(data);
    }

    auto connection::async_write(const slice<const byte>& data) const -> async::task<expected<size_t, io::error>> {
        return _co_write(data);
    }

    auto connection::async_write(const string& text) const -> async::task<expected<size_t, io::error>> {
        return _co_write(text);
    }

    auto connection::async_close() const -> async::task<expected<void, io::error>> {
        return _close(io::detail::held(_impl, "net::connection"));
    }

    auto connection::async_close_write() const -> async::task<expected<void, io::error>> {
        return _close_write(io::detail::held(_impl, "net::connection"));
    }

    auto connection::async_receive_descriptors(const slice<byte>& buffer, size_t max) const -> async::task<expected<received, io::error>> {
        return _co_receive_descriptors(io::detail::held(_impl, "net::connection"), buffer, max);
    }

    auto listener::accept() const -> expected<connection, io::error> {
        return _block_accept();
    }

    auto listener::async_accept() const -> async::task<expected<connection, io::error>> {
        return _co_accept();
    }
}

namespace sgcl::inline v1::net::detail {
    // The lent operations (src/net/detail/lent.h, DESIGN 827)
    expected<size_t, io::error> lent_read(const connection& c, span<byte> buffer) {
        return ConnectionAccess::impl(c).lent_read(buffer);
    }

    async::task<expected<size_t, io::error>> async_lent_read(const connection& c, span<byte> buffer) noexcept {
        return ConnectionAccess::impl(c).async_lent_read(buffer);
    }

    expected<size_t, io::error> lent_read_full(const connection& c, span<byte> buffer) {
        return ConnectionAccess::impl(c).lent_read_full(buffer);
    }

    async::task<expected<size_t, io::error>> async_lent_read_full(const connection& c, span<byte> buffer) noexcept {
        return ConnectionAccess::impl(c).async_lent_read_full(buffer);
    }

    expected<size_t, io::error> lent_write(const connection& c, span<const byte> data) {
        return ConnectionAccess::impl(c).lent_write(data);
    }

    async::task<expected<size_t, io::error>> async_lent_write(const connection& c, span<const byte> data) noexcept {
        return ConnectionAccess::impl(c).async_lent_write(data);
    }

    expected<size_t, io::error> lent_write(const connection& c, std::string_view text) {
        return ConnectionAccess::impl(c).lent_write(span<const byte>(reinterpret_cast<const byte*>(text.data()), text.size()));
    }

    async::task<expected<size_t, io::error>> async_lent_write(const connection& c, std::string_view text) noexcept {
        return ConnectionAccess::impl(c).async_lent_write(span<const byte>(reinterpret_cast<const byte*>(text.data()), text.size()));
    }
}
