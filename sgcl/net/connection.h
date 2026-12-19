//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/async/coroutine.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/slice.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <sgcl/net/family.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/net/detail/fd.h>
#include <sgcl/net/ip.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/family.h>
#include <sgcl/io/mixin/reader.h>
#include <sgcl/io/mixin/writer.h>
#include <sgcl/io/detail/bytes.h>

#include <cassert>
#include <cerrno>
#include <chrono>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <system_error>
#include <type_traits>
#include <vector>

namespace sgcl::inline v1::io {
    class file;
}

namespace sgcl::inline v1::net {
    // The connections of the module: a stream of bytes both ways (a TCP or
    // unix socket, a pair of ends in memory, a TLS session over either:
    // tls.h) and a listener that accepts them; a UDP socket, udp::socket,
    // is socket.h's. Each is a handle of one word, a tracked_ptr to the
    // object inside: a copy is the same connection (as a *net.TCPConn in
    // Go is), and a handle passed by value into a task keeps the
    // connection alive for as long as the task runs.
    //
    // Every operation that may wait comes twice, as everywhere in the
    // library: read() takes the thread until the data comes, `co_await
    // async_read()` gives the worker back meanwhile. Both wait on the
    // reactor (reactor.h), so that a close from another task or thread
    // ends either at once, and a deadline on the module's clock ends
    // either when it passes (manual_clock included): the blocking form
    // sleeps where the descriptor's slot on the reactor can wake it (in a
    // kernel queue of the thread's own on macOS, on its own word
    // elsewhere), not in a poll of the descriptor, which neither a close
    // nor the manual clock could interrupt.
    //
    // One read and one write may run at once (full duplex); two reads at
    // once are taken one after the other, as are two writes, so that a
    // write from each of two tasks lands whole. A write writes everything
    // or fails. The deadlines are absolute (set_deadline): a read that
    // starts past its deadline, or waits past it, fails with ETIMEDOUT
    // (e.is_timeout()) and reads nothing. close() from another task ends
    // the reads, writes and accepts in progress with io::errc::closed.
    class connection;

    namespace proxy_protocol {
        struct header;   // proxy_protocol.h
    }

    // Who is at the other end of a unix-domain connection, as the kernel
    // saw it when the connection was made (connect, or listen for the
    // listening side): the user and group ids of that process and its id.
    // A value, nothing allocated
    struct peer_credentials {
        uint32_t uid = 0;
        uint32_t gid = 0;
        int pid = 0;   // 0: the system does not say (it does on macOS and Linux)
    };

    namespace detail {
        // A deadline at the clock's end, where a limit of duration::max()
        // saturates (clock::now() + limit), is no deadline: the timers
        // never fire at it, and nothing is armed for it
        SGCL_INLINE_HOT time_point no_deadline_at_max(time_point t) noexcept {
            return t == time_point::max() ? time_point() : t;
        }

        using sgcl::io::detail::fail;

        inline io::error closed_error(const char* op, const string& what) noexcept {
            return io::error(io::errc::closed, op, what);
        }

        // A wait that did not end in readiness, as the operation's error
        SGCL_API io::error wait_error(WaitResult r, const Descriptor& d, const char* op, const string& what) noexcept;

        // The same as an errno value, for the connect, whose error is one:
        // ENOTSUP for a number the reactor has no slot for
        SGCL_INLINE_HOT int wait_errno(WaitResult r, const Descriptor& d) noexcept {
            if (r == WaitResult::failed) {
                auto e = d.wait_failure();
                return e.category() == std::system_category() ? e.value() : ENOTSUP;
            }
            return r == WaitResult::timed_out ? ETIMEDOUT : ECANCELED;
        }

        // TCP_KEEPALIVE is macOS's name of what Linux calls TCP_KEEPIDLE
        SGCL_API int set_keep_alive(int fd, std::chrono::nanoseconds idle) noexcept;

        // What a new TCP connection gets, as in Go: no Nagle, keep-alive
        // probes after fifteen seconds of silence
        SGCL_INLINE_HOT void tune_tcp(int fd) noexcept {
            int one = 1;
            ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
            set_keep_alive(fd, std::chrono::seconds(15));
        }

        class ConnImpl;

        // The readiness of a transport to be read, awaited without a frame
        // of its own (`co_await impl.raw_readable()`: expected<void,
        // io::error>, the error of a close or of the read deadline): a
        // descriptor's wait (io::detail::Descriptor::async_wait) in the
        // awaiting coroutine's frame. A transport with no descriptor to
        // wait on gives none (supported() false), and its reader reads the
        // waiting way.
        //
        // The wait holds the descriptor (Descriptor::acquire), as every
        // operation that waits on it does (Operation), from await_ready to
        // await_resume, or to the awaiter's end when the frame ends first:
        // a close meanwhile wakes it and leaves the ::close, and with it the
        // slot's clear (Reactor::release), to the wait's end. Without the
        // hold, a close whose wake came between the wait's claim and its
        // publication cleared the slot under the park, the wait's look took
        // nothing back (another generation) and the wait slept for ever
        // (DESIGN 1675). A copy is of the readiness, never of a wait in
        // progress: it holds nothing
        class Readiness {
        public:
            Readiness() noexcept = default;

            SGCL_INLINE_HOT Readiness(Descriptor& d, const ConnImpl& c) noexcept
            : _d(&d)
            , _c(&c) {
            }

            SGCL_INLINE_HOT Readiness(const Readiness& o) noexcept
            : _d(o._d)
            , _c(o._c) {
            }

            SGCL_INLINE_HOT Readiness& operator=(const Readiness& o) noexcept {
                _let_go();
                _d = o._d;
                _c = o._c;
                return *this;
            }

            SGCL_INLINE_HOT ~Readiness() {
                _let_go();
            }

            SGCL_INLINE_HOT bool supported() const noexcept {
                return _d != nullptr;
            }

            SGCL_INLINE_HOT bool await_ready() {
                _let_go();
                _held = _d->acquire();   // a closing descriptor is not held, and the wait answers closed at once (Descriptor::_begin)
                _op.emplace(_d->async_wait(Descriptor::Read));
                return _op->await_ready();
            }

            template<class P>
            SGCL_INLINE_HOT bool await_suspend(std::coroutine_handle<P> h) {
                return _op->await_suspend(h);
            }

            SGCL_API expected<void, io::error> await_resume() noexcept;   // below ConnImpl

        private:
            // The wait's hold let go of: by the last operation after a
            // close, the ::close
            SGCL_INLINE_HOT void _let_go() noexcept {
                if (_held) {
                    _held = false;
                    _d->release();
                }
            }

            Descriptor* _d = nullptr;
            const ConnImpl* _c = nullptr;
            optional<Descriptor::wait_op> _op;
            bool _held = false;   // the descriptor held by the wait in progress
        };

        // The implementation under a connection handle, for the modules
        // built on net (http: a write begun without a frame), and the
        // handle made over one: a connection is made over a transport only
        // here (the sockets, the pair in memory, TLS), never by a public
        // constructor
        struct ConnectionAccess {
            static ConnImpl& impl(const connection& c) noexcept;
            static connection make(const tracked_ptr<ConnImpl>& impl) noexcept;
        };

        // The raw side of a connection, under the buffer read_line puts in
        // front of it
        class ConnRawReader final {
        public:
            using families = sgcl::families<io::family::reader>;

            SGCL_INLINE_HOT explicit ConnRawReader(const tracked_ptr<ConnImpl>& c) noexcept
            : _c(c) {
            }

            SGCL_API expected<size_t, io::error> read(span<byte> buffer);
            SGCL_API async::task<expected<size_t, io::error>> async_read(const slice<byte>& buffer) noexcept;

        private:
            tracked_ptr<ConnImpl> _c;
        };

        // What a read of descriptors gives (ConnImpl::RightsRead): the bytes
        // read and the descriptors that came with them
        struct ConnRightsRead {
            size_t bytes = 0;
            std::vector<int> fds;   // owned by the receiver from now on, close-on-exec
        };

        // A connection, whatever carries it: a stream whose read goes
        // through the line buffer once read_line has made one, and whose
        // reads and writes are each taken one at a time (a mutex of the
        // library per direction, which parks no worker). The transports
        // give the raw operations.
        class ConnImpl;   // src/net/connection_state.h (the library's alone)







        // A connection over a socket, TCP or unix
        class SocketConn;   // src/net/connection_state.h (the library's alone)

        // One direction of a pair of ends in memory (Go's net.Pipe): a
        // write hands its bytes over a rendezvous and waits for the reader
        // to say how many it took, so nothing is buffered and nothing is
        // copied twice; the writer's close and the reader's close are
        // channels closed, which every wait of the other side selects on
        struct MemoryPipe;   // src/net/connection_state.h (the library's alone)

        class MemoryConn;   // src/net/connection_state.h (the library's alone)

        // A regular file's position and the bytes from it to its end (what
        // a connection's read_from and a response's write(file) send);
        // nullopt for any other file (a pipe, a device) or a position that
        // cannot be told
        SGCL_API optional<pair<uint64_t, uint64_t>> file_rest(const io::file& f);

        class ListenerImpl;
        class UdpImpl;
    }

    // A stream of io (io::mixin::reader and writer: req::reader and
    // req::writer take it). Its own read_full, read_all, read_all_text and
    // write forms hide the mixins' (the line buffer of read_line sits under
    // them); copy_from comes from the mixin
    class connection
    : public io::mixin::reader<connection>
    , public io::mixin::writer<connection> {
    public:
        using families = sgcl::families<io::family::closer, io::family::reader, io::family::writer>;

        // No connection: operator bool is false and == compares; every other
        // operation throws std::logic_error at the call, an async form before
        // a task is made (DESIGN 782)
        connection() noexcept = default;

        // At most buffer.size() bytes, as many as have come (at least one);
        // 0 at the end of the stream
        // `read(...)` on this thread, `co_await async_read(...)` in a task
        SGCL_API expected<size_t, io::error> read(span<byte> buffer) const;

        SGCL_API async::task<expected<size_t, io::error>> async_read(const slice<byte>& buffer) const;

        // The whole buffer; 0 when the stream ends before its first byte,
        // io::errc::unexpected_eof when it ends part way
        // `read_full(...)` on this thread, `co_await async_read_full(...)` in a task
        SGCL_API expected<size_t, io::error> read_full(span<byte> buffer) const;

        SGCL_API async::task<expected<size_t, io::error>> async_read_full(const slice<byte>& buffer) const;

        // Everything to the end of the stream
        // `read_all(...)` on this thread, `co_await async_read_all(...)` in a task
        SGCL_API expected<vector<byte>, io::error> read_all() const;

        SGCL_API async::task<expected<vector<byte>, io::error>> async_read_all() const;

        // `read_all_text(...)` on this thread, `co_await async_read_all_text(...)` in a task
        SGCL_API expected<string, io::error> read_all_text() const;

        SGCL_API async::task<expected<string, io::error>> async_read_all_text() const;

        // The next line without its "\n" and "\r\n"; nullopt at the end.
        // The first call puts a buffer of 8 KB in front of the connection,
        // which read() takes from first from then on. A line longer than
        // set_max_line (64 KB by default: the input is the network's) is
        // io::errc::line_too_long.
        // `c.read_line()` on this thread, `co_await c.async_read_line()` in a task
        SGCL_API expected<optional<string>, io::error> read_line() const;

        SGCL_API async::task<expected<optional<string>, io::error>> async_read_line() const;

        SGCL_API void set_max_line(size_t bytes) const;

        SGCL_API size_t max_line() const;

        // Everything, or the error
        // `write(...)` on this thread, `co_await async_write(...)` in a task
        SGCL_API expected<size_t, io::error> write(span<const byte> data) const;

        SGCL_API async::task<expected<size_t, io::error>> async_write(const slice<const byte>& data) const;

        // The text's bytes, read where they lie: a string, a text slice, a
        // literal, a std::string, a view — a string_view beside the bytes'
        // span, which no text converts to (DESIGN 971); a char* or a char
        // array is read to its NUL, as std reads one into a view. The async
        // form holds the string for as long as it runs
        // `write(...)` on this thread, `co_await async_write(...)` in a task
        SGCL_INLINE_HOT expected<size_t, io::error> write(string_view text) const {
            return _block_write(io::detail::bytes_of(text));
        }

        SGCL_API async::task<expected<size_t, io::error>> async_write(const string& text) const;

        // A literal, a character array, a std::string_view, a text slice, a std::string given to the async
        // form (an exact match, else the conversions to a string and to bytes tie): a text slice held as it is
        // (it holds its owner), any other text copied into a buffer the task then holds (a string; a managed
        // buffer of bytes for a text longer than a string holds, 4 GiB: no length throws)
        template<sgcl::detail::TextArgument T>
        SGCL_INLINE_HOT async::task<expected<size_t, io::error>> async_write(const T& text) const {
            if constexpr (std::is_same_v<T, string_slice>) {
                return _co_write(as_bytes(text));   // a slice holds its owner: no copy
            } else {
                return _co_write_copy(io::detail::text_span(text));
            }
        }

        // A file from its position to its end, written to the connection:
        // what io::copy(connection, file) calls (Go's ReaderFrom). Over TCP
        // by sendfile, the file's pages going to the socket with no copy
        // through the process; over TLS read in blocks and sealed where
        // they lie. The bytes sent; the file's position moved past them;
        // the write's deadline holds. A file that is not a regular one (a
        // pipe) is copied as io::copy copies any reader
        // `read_from(...)` on this thread, `co_await async_read_from(...)` in a task
        SGCL_API expected<size_t, io::error> read_from(const io::file& f) const;

        SGCL_API async::task<expected<size_t, io::error>> async_read_from(io::file f) const;

        // Everything to the end of this stream, written to w: any writer of
        // io (an io::writer: a file, a buffer, a callable, a stream of the
        // program's made with make_tracked): the bytes copied, by io::copy;
        // another connection — an echo is c.copy_to(c), a proxy two of them
        // — by the library's own loop. The async form holds a copy of this
        // handle and the writer's value in its frame
        // `copy_to(...)` on this thread, `co_await async_copy_to(...)` in a task
        SGCL_API expected<size_t, io::error> copy_to(const io::writer& w) const;

        SGCL_API expected<size_t, io::error> copy_to(const connection& other) const;

        SGCL_API async::task<expected<size_t, io::error>> async_copy_to(io::writer w) const;

        SGCL_API async::task<expected<size_t, io::error>> async_copy_to(const connection& other) const;

        // The connection ended now, both ways: the reads, writes and
        // waits in progress in other tasks end with io::errc::closed; a
        // second close does nothing. The descriptor goes back to the
        // system when the last operation in progress has let go of it.
        // `close()` on this thread, `co_await async_close()` in a task (a
        // socket's close never waits; a transport over one, TLS, sends its
        // closing record first)
        SGCL_API expected<void, io::error> close() const;

        SGCL_API async::task<expected<void, io::error>> async_close() const;

        // The writing half ended (shutdown(SHUT_WR)): the peer reads the
        // end of the stream, and this side can still read
        // `close_write()` on this thread, `co_await async_close_write()` in a
        // task (a socket's half ends without waiting; TLS first writes its
        // close_notify, which waits while the peer reads nothing: the write
        // deadline bounds it, 5 s without one)
        SGCL_API expected<void, io::error> close_write() const;

        SGCL_API async::task<expected<void, io::error>> async_close_write() const;

        SGCL_API bool is_closed() const;

        // The socket's descriptor, owned by the connection, for a call of
        // the system the library does not make (passing the socket to
        // another process: send_descriptors); -1 for a
        // connection without a socket of its own (TLS, in_memory) or a
        // closed one
        SGCL_API int fd() const;

        // What receive_descriptors read: the bytes, and the descriptors that
        // came with them, each a file the program owns from now on (a file,
        // a socket, a pipe: io::file is every descriptor)
        struct received {
            size_t size = 0;
            vector<io::file> files;
        };

        // Descriptors passed to the process at the other end of a
        // unix-domain connection (SCM_RIGHTS, Go's UnixConn.WriteMsgUnix
        // with syscall.UnixRights): the bytes of `data`, not empty, with the
        // descriptors `fds` (1 to 253) in their first message, duplicated
        // into the receiver as it reads them; the sender's stay its own.
        // EOPNOTSUPP for TCP, TLS and the pair in memory. The bytes written.
        // `send_descriptors(...)` on this thread, `co_await
        // async_send_descriptors(...)` in a task (which copies `fds` before
        // it starts)
        SGCL_API expected<size_t, io::error> send_descriptors(span<const byte> data, span<const int> fds) const;

        SGCL_API async::task<expected<size_t, io::error>> async_send_descriptors(const slice<const byte>& data, span<const int> fds) const;

        // A read of the bytes there (at most the buffer's size; 0 at the end
        // of the stream) and of the descriptors that came with them (at
        // most `max`; those past it the kernel drops, and the read is
        // EMSGSIZE with what came closed). Bytes read_line has buffered are
        // refused (EBUSY): descriptors are read beside the connection's
        // buffer, not through it.
        // `receive_descriptors(...)` on this thread, `co_await
        // async_receive_descriptors(...)` in a task
        SGCL_API expected<received, io::error> receive_descriptors(span<byte> buffer, size_t max = 16) const;

        SGCL_API async::task<expected<received, io::error>> async_receive_descriptors(const slice<byte>& buffer, size_t max = 16) const;

        // The addresses of the two ends; empty for a unix socket and for
        // the pair in memory
        SGCL_API endpoint local_endpoint() const;

        SGCL_API endpoint remote_endpoint() const;

        // The path of a unix socket, empty for anything else
        SGCL_API string path() const;

        // Absolute deadlines on the module's clock: a read (write) that
        // starts after the deadline of its direction, or would wait past
        // it, fails with ETIMEDOUT; time_point() removes it. A change
        // applies to the operations in progress too. Where a timeout per
        // operation is wanted, it is c.set_read_deadline(clock::now() + d)
        // before each; a timeout() around a read is not the same (the
        // read goes on after the race is lost, and takes the data).
        SGCL_API void set_deadline(time_point t) const;

        SGCL_API void set_read_deadline(time_point t) const;

        SGCL_API void set_write_deadline(time_point t) const;

        // The deadline of a direction, time_point() when there is none
        SGCL_API time_point read_deadline() const;

        SGCL_API time_point write_deadline() const;

        // TCP only (EOPNOTSUPP for anything else): Nagle's algorithm off
        // (the default, as in Go) or on; keep-alive probes after `idle`
        // of silence (15 s by default, as in Go), zero turns them off
        SGCL_API expected<void, io::error> set_no_delay(bool on) const;

        SGCL_API expected<void, io::error> set_keep_alive(duration idle) const;

        // Who connected, for a unix-domain connection (Linux's SO_PEERCRED,
        // macOS's getpeereid with LOCAL_PEERPID): the user, the group and
        // the process at the other end when the connection was made; a
        // local daemon decides by them who may do what (Docker, polkit).
        // EOPNOTSUPP for TCP, TLS over TCP and the pair in memory
        SGCL_API expected<net::peer_credentials, io::error> peer_credentials() const;

        // Two connected ends in memory (Go's net.Pipe): what one writes the
        // other reads, a write waiting for the reads that take it, nothing
        // buffered; deadlines, close and close_write as on a socket. For
        // tests without sockets.
        SGCL_API static pair<connection, connection> in_memory() noexcept;

        // Whether this handle holds a connection
        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return (bool)_impl;
        }

        // The same connection
        SGCL_INLINE_HOT friend bool operator==(const connection& a, const connection& b) noexcept {
            return a._impl == b._impl;
        }

    private:
        friend struct detail::ConnectionAccess;
        friend struct io::detail::HandleAccess;

        // A connection over the transport given: the module's own (the
        // sockets, the pair in memory, TLS), through ConnectionAccess
        SGCL_INLINE_HOT explicit connection(const tracked_ptr<detail::ConnImpl>& impl) noexcept
        : _impl(impl) {
        }

        // What an io::reader or io::writer made of the handle binds: the
        // connection itself, not the handle, which may go first
        SGCL_INLINE_HOT const tracked_ptr<detail::ConnImpl>& _stream_state() const noexcept {
            return _impl;
        }

        SGCL_API static async::task<expected<void, io::error>> _close(tracked_ptr<detail::ConnImpl> c) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _close_write(tracked_ptr<detail::ConnImpl> c) noexcept;

        // The connection, or the logic_error of an empty handle: the one
        // test of the word every operation loads
        SGCL_API detail::ConnImpl& _get() const;

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT connection(sgcl::detail::FromWord, const tracked_ptr<detail::ConnImpl>& w) noexcept
        : _impl(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::ConnImpl>& _handle_word() noexcept {
            return _impl;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::ConnImpl>& _handle_word() const noexcept {
            return _impl;
        }

        tracked_ptr<detail::ConnImpl> _impl;

        // the two halves of the operations above: a thread's and a task's
        SGCL_API expected<size_t, io::error> _block_read(span<byte> buffer) const;

        SGCL_API async::task<expected<size_t, io::error>> _co_read(const slice<byte>& buffer) const;

        SGCL_API expected<optional<string>, io::error> _block_read_line() const;

        SGCL_API async::task<expected<optional<string>, io::error>> _co_read_line() const;

        SGCL_API expected<size_t, io::error> _block_write(span<const byte> data) const;

        SGCL_API async::task<expected<size_t, io::error>> _co_write(const slice<const byte>& data) const;

        SGCL_API async::task<expected<size_t, io::error>> _co_write(const string& text) const;

        SGCL_API async::task<expected<size_t, io::error>> _co_write_copy(span<const byte> text) const;

        SGCL_API expected<size_t, io::error> _copy_to(const net::connection& other) const;

        SGCL_API async::task<expected<size_t, io::error>> _async_copy_to(const net::connection& other) const;

        SGCL_API static received _received(const detail::ConnRightsRead& r) noexcept;

        SGCL_API static async::task<expected<received, io::error>> _co_receive_descriptors(tracked_ptr<detail::ConnImpl> c, slice<byte> buffer, size_t max) noexcept;

        SGCL_API static async::task<expected<size_t, io::error>> _co_read_from(net::connection self, io::file f) noexcept;
    };

    namespace detail {
        // The library's own look at a connection it holds: no test (the
        // program's empty one is refused where it enters, DESIGN 782)
        SGCL_INLINE_HOT ConnImpl& ConnectionAccess::impl(const connection& c) noexcept {
            assert(c._impl && "an empty net::connection");
            return *c._impl;
        }

        SGCL_INLINE_HOT connection ConnectionAccess::make(const tracked_ptr<ConnImpl>& impl) noexcept {
            return connection(impl);
        }
    }
}

namespace sgcl::inline v1::io::detail {
    // A connection is a stream handle (io/stream.h): a stream made of one
    // binds its ConnImpl, as one made of an io::file binds the file's state
    template<>
    inline constexpr bool IsStreamHandle<net::connection> = true;

    // An empty connection: the provider's forms throw at the call, as its
    // own operations do (DESIGN 782)
    template<>
    struct EmptyHandle<net::connection> {
        static constexpr const char* name = "net::connection";
    };

    // its tables of methods, made by the library where ConnImpl is
    // complete (stream.h: make_reader_table; DESIGN 571 point 2)
    template<>
    SGCL_API const ReaderTable& reader_table<net::detail::ConnImpl>() noexcept;

    template<>
    SGCL_API const WriterTable& writer_table<net::detail::ConnImpl>() noexcept;
}

namespace sgcl::inline v1::net {

    namespace detail {
        // A listening socket, TCP or unix
        class ListenerImpl;   // src/net/connection_state.h (the library's alone)
    }

    class listener;

    namespace detail {
        // The module's way to make a listener over its object (a socket's,
        // TLS's), never a public constructor
        struct ListenerAccess {
            static listener make(const tracked_ptr<ListenerImpl>& impl) noexcept;
        };
    }

    // A listening socket (tcp::listen, unix_domain::listen): the
    // connections it accepts (net::family::listener)
    class listener {
    public:
        using families = sgcl::families<net::family::listener>;

        listener() noexcept = default;

        // The next connection. A connection aborted before it was taken
        // (ECONNABORTED) is skipped; when the descriptors run out (EMFILE)
        // the accept waits, 5 ms and doubling to a second, and tries again
        // rather than spin. It fails with io::errc::closed after close()
        // (from any task: an accept in progress ends), or on an error that
        // will not pass.
        // `x.accept(...)` on this thread, `co_await x.async_accept(...)` in a task
        SGCL_API expected<connection, io::error> accept() const;

        SGCL_API async::task<expected<connection, io::error>> async_accept() const;

        // No more connections; the accepts in progress end. A unix
        // listener removes its socket's file.
        SGCL_API expected<void, io::error> close() const;

        SGCL_API bool is_closed() const;

        // The address it listens on: ":0" given, the port the system chose
        SGCL_API endpoint local_endpoint() const;

        // The path of a unix listener, empty for TCP
        SGCL_API string path() const;

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return (bool)_impl;
        }

        SGCL_INLINE_HOT friend bool operator==(const listener& a, const listener& b) noexcept {
            return a._impl == b._impl;
        }

    private:
        friend struct detail::ListenerAccess;

        SGCL_INLINE_HOT explicit listener(const tracked_ptr<detail::ListenerImpl>& impl) noexcept
        : _impl(impl) {
        }

        // The listener, or the logic_error of an empty handle: the one
        // test of the word every operation loads (DESIGN 1100)
        SGCL_API detail::ListenerImpl& _get() const;

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT listener(sgcl::detail::FromWord, const tracked_ptr<detail::ListenerImpl>& w) noexcept
        : _impl(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::ListenerImpl>& _handle_word() noexcept {
            return _impl;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::ListenerImpl>& _handle_word() const noexcept {
            return _impl;
        }

        tracked_ptr<detail::ListenerImpl> _impl;

        // the two halves of the operations above: a thread's and a task's
        SGCL_API expected<connection, io::error> _block_accept() const;

        SGCL_API async::task<expected<connection, io::error>> _co_accept() const;
    };

    namespace detail {
        SGCL_INLINE_HOT listener ListenerAccess::make(const tracked_ptr<ListenerImpl>& impl) noexcept {
            return listener(impl);
        }
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::peer_credentials) == 12);
    static_assert(alignof(sgcl::net::peer_credentials) == 4);
    static_assert(sizeof(sgcl::net::connection) == 8);
    static_assert(alignof(sgcl::net::connection) == 8);
    static_assert(sizeof(sgcl::net::connection::received) == 32);
    static_assert(alignof(sgcl::net::connection::received) == 8);
    static_assert(sizeof(sgcl::net::listener) == 8);
    static_assert(alignof(sgcl::net::listener) == 8);
}
#endif
// ABI layout end
