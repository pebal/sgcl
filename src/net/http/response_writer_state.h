//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/http/response_writer.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/function.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/io/file.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/http/status.h>
#include <sgcl/time/datetime.h>
#include <src/core/detail/counted_memory.h>
#include <src/net/detail/write_part.h>
#include <src/net/http/detail/h2/hpack.h>
#include <src/net/http/detail/h2/stream.h>
#include <src/net/http/detail/parser.h>

#include <sgcl/net/http/response_writer.h>
#include <src/net/connection_state.h>
#include <src/net/http/detail/wire_state.h>
#include <src/net/http/detail/chunks.h>
#include <src/net/http/detail/wire.h>
#include <src/net/http/request_state.h>
#include <cerrno>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <unistd.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::net::http {
    namespace detail {
        // "Date: Sun, 06 Nov 1994 08:49:37 GMT\r\n" of now, appended to a
        // head (RFC 9110 §6.6.1: a server with a clock sends one); the
        // time is time::now()'s, so a test's manual clock moves it.
        //
        // The line is made once a second, by the first to see the second
        // change, and kept in a sequence lock: a counter, odd while the
        // line is written, and the line in words of its own. A reader takes
        // the counter (acquire), the second and the words (relaxed), a
        // fence (acquire), and the counter again: the same even count, the
        // words are one line whole, never half of one second's and half of
        // the next's. The writer takes the counter odd with a compare-
        // exchange (one writer; another that finds it odd makes its own
        // line this once), fences (release), stores, and makes it even with
        // a release. No lock and no allocation on a response: a mutex and
        // a string copied out were 120 samples of a 24-worker server's
        // profile (measured). A buffer on the managed heap swapped in an
        // atomic word would cost a hazard pointer per read and an
        // allocation per second; the words cost five relaxed loads.
        struct DateCache {
            static constexpr size_t Words = 5;   // 40 bytes: the line is 37
            std::atomic<uint64_t> sequence = {0};
            std::atomic<int64_t> second = {INT64_MIN};
            std::atomic<uint32_t> size = {0};
            std::atomic<uint64_t> words[Words] = {};
        };

        // Called by the writer of the line half way through its stores,
        // when set: a test's way to hold a reader over a half-written line
        SGCL_API extern constinit std::atomic<void (*)()> date_line_test_hook;

        SGCL_API DateCache& date_cache() noexcept;

        // The line of a moment, made: its bytes and their count
        SGCL_API size_t make_date_line(const time::datetime& now, char (&out)[DateCache::Words * 8]) noexcept;

        // The Date line of now ("Date: ...\r\n") into `out`: its count
        SGCL_API size_t date_line_now(char (&out)[DateCache::Words * 8]) noexcept;

        // The Date line of now at the end of a head: a string of the
        // program's or the connection's counted buffer (Wire::out)
        template<class S>
        SGCL_INLINE_HOT void append_date_line(S& head) noexcept {
            char line[DateCache::Words * 8];
            head.append(line, date_line_now(line));
        }

        // The fields of an HTTP/2 response as HPACK encodes them (RFC 9113
        // §8.3.2, §8.2.2): :status first, the names in lower case, the
        // fields of a connection (Connection, Keep-Alive, Proxy-Connection,
        // Transfer-Encoding, Upgrade) left out, the length the server's,
        // Date added when the handler gave none. Made on the stack of the
        // send, encoded under the connection's lock
        struct ResponseFields final : h2::FieldBlock {
            int status;
            const http::headers& fields;
            optional<uint64_t> length;

            SGCL_INLINE_HOT ResponseFields(int status, const http::headers& fields, optional<uint64_t> length) noexcept
            : status(status), fields(fields), length(length) {
            }

            SGCL_INLINE_HOT static bool connection_field(std::string_view n) noexcept {
                return iequal(n, "connection") || iequal(n, "keep-alive") || iequal(n, "proxy-connection") || iequal(n, "transfer-encoding") ||
                       iequal(n, "upgrade") || iequal(n, "content-length");
            }

            SGCL_API void encode(h2::Encoder& e, h2::Bytes& out) const noexcept override;
        };

        // A field of a trailer section the library writes: not one that
        // frames or routes the message (RFC 9110 §6.5.1), which the parsers
        // of both sides refuse in trailers (parser.h), nor one of the
        // connection's
        SGCL_INLINE_HOT bool trailer_allowed(std::string_view n) noexcept {
            return !(iequal(n, "content-length") || iequal(n, "transfer-encoding") || iequal(n, "host") || iequal(n, "trailer")
                     || iequal(n, "connection") || iequal(n, "keep-alive") || iequal(n, "te") || iequal(n, "upgrade")
                     || iequal(n, "proxy-connection") || iequal(n, "content-type") || iequal(n, "content-encoding")
                     || iequal(n, "content-range") || iequal(n, "cache-control") || iequal(n, "expect") || iequal(n, "authorization")
                     || iequal(n, "set-cookie") || iequal(n, "cookie"));
        }

        // The trailers fit to go: every field a token's name and a value
        // without CR, LF or another control, its name allowed in a trailer
        // section. Ones that are not are left out (the writer's trailers are
        // the program's, often copied from another message)
        SGCL_INLINE_HOT bool trailer_writable(std::string_view n, std::string_view v) noexcept {
            if (!is_token(n) || !trailer_allowed(n)) {
                return false;
            }
            for (unsigned char c : v) {
                if (!field_value_char(c)) {
                    return false;
                }
            }
            return true;
        }

        // A trailer section of HTTP/2 (RFC 9113 §8.1): the fields in lower
        // case, no pseudo-field, the ones not fit to go left out
        struct TrailerFields final : h2::FieldBlock {
            const http::headers& fields;

            SGCL_INLINE_HOT explicit TrailerFields(const http::headers& fields) noexcept
            : fields(fields) {
            }

            SGCL_API void encode(h2::Encoder& e, h2::Bytes& out) const noexcept override;
        };

        // An informational response of HTTP/2 (103 Early Hints): :status
        // and the fields, none of a connection's
        struct InformationalFields final : h2::FieldBlock {
            int status;
            const http::headers& fields;

            SGCL_INLINE_HOT InformationalFields(int status, const http::headers& fields) noexcept
            : status(status), fields(fields) {
            }

            SGCL_API void encode(h2::Encoder& e, h2::Bytes& out) const noexcept override;
        };

        // What a response recorder (test.h) keeps of a writer that sends
        // nowhere: the head as it went at the first flush, the bytes the
        // flushes took, the informational responses, the count of flushes
        struct RecordState {
            bool head_sent = false;
            int status = 200;
            http::headers fields;
            vector<byte> body;
            vector<pair<int, http::headers>> informational;
            int flushes = 0;
        };

        // A transform of a body's bytes as they go out (a compression
        // middleware's coding): what is buffered handed to it before each
        // flush and at the end, replaced by what it encodes to; `last` the
        // end of the body
        struct BodyFilter {
            virtual ~BodyFilter() = default;
            virtual void transform(BodyBuffer& body, bool last) = 0;
        };
    }
}

namespace sgcl::inline v1::net::http {
    namespace detail {
        struct WriterImpl {
            tracked_ptr<Wire> wire;
            tracked_ptr<h2::StreamState> h2;
            int status = 200;
            http::headers fields;
            BodyBuffer body;                  // written, not yet sent: 64 B in place, then managed blocks (DESIGN 277)
            bool head_request = false;
            int request_minor = 1;
            bool keep_alive_asked = false;    // an HTTP/1.0 request's "Connection: keep-alive"
            bool close_after = false;         // the connection ends with this response
            bool head_sent = false;
            bool chunked = false;             // after a flush: the body goes chunked
            bool until_close = false;         // after a flush to HTTP/1.0: the body ends with the connection
            optional<uint64_t> declared;      // the handler's Content-Length, after a flush
            uint64_t sent = 0;                // body bytes sent after a flush
            uint64_t flushed = 0;             // body bytes handed to flushes (the access log's count; sent counts the framing too)
            bool touched = false;             // a status set or a byte written
            bool hijacked = false;
            bool ended = false;               // the response finished (finish_start): a writer kept past it writes nothing
            optional<io::error> failed;       // a write that failed
            io::file file;                    // write(file) with nothing else written: the body, sent after the head by sendfile
            uint64_t file_at = 0;             // its bytes: from file_at, file_n of them
            uint64_t file_n = 0;
            bool has_file = false;
            bool aborted = false;             // the response broken off after its head (a handler's throw, a proxy's backend failed half-way, HTTP/2's body not its content-length): no end is sent, HTTP/2's stream reset INTERNAL_ERROR
            http::headers trailers;           // sent after the body (a chunked body's trailer section, HTTP/2's trailing HEADERS)
            // plain: the last chunk and the trailers' section of one response, while they are written (DESIGN 886)
            std::string trailer_tail;         // the last chunk and the trailer section of HTTP/1.1, while they are written
            tracked_ptr<RecordState> record;  // a response recorder's writer: nothing sent, everything kept
            tracked_ptr<RequestImpl> request; // the request answered (the server's; a middleware's for a recorder): its Accept and CSP nonce
            // the hooks of middlewares: before_head once, when the head is
            // about to be made (a flush, or the end: the fields' last
            // changes, a session's cookie); after_end once the response has
            // gone, with the body's bytes (a log's record), on every end:
            // HTTP/1.1 (server.cpp), HTTP/2 (detail/h2/serve.cpp), a
            // hijacked request once its handler's task has ended, with 0
            // bytes (a WebSocket's accept, hijack(): what idempotency's hook
            // lets go; a hook tells that end by `hijacked`, request_log
            // writing no record there), the recorder's end and its handler's
            // throw. Each chains the one set before it
            function<void(WriterImpl&)> before_head;
            function<void(const WriterImpl&, uint64_t)> after_end;
            tracked_ptr<BodyFilter> filter;   // the body's coding, when a middleware set one at the head
            bool finishing = false;            // the end of the response is being made (finish_start): a hook sees the whole body

            // before_head run, once, as the head is about to be made; then
            // the filter, when one is set, given what is buffered (a file
            // kept for sendfile read in first: the coding goes through
            // memory)
            SGCL_INLINE_HOT void head_coming() {
                if (before_head && !head_sent && !hijacked) [[unlikely]] {
                    auto f = std::move(before_head);
                    before_head = nullptr;
                    f(*this);
                }
                if (filter && !hijacked) [[unlikely]] {
                    take_file();
                    filter->transform(body, finishing);
                }
            }

            SGCL_INLINE_HOT static bool bodiless(int status) noexcept {
                return (status >= 100 && status < 200) || status == 204 || status == 304;
            }

            // The bytes of the body the handler gave: what went by flushes,
            // what is buffered and a file kept for sendfile; none for HEAD
            // and a status without a body (the access log's `bytes`)
            SGCL_INLINE_HOT uint64_t body_bytes() const noexcept {
                if (head_request || bodiless(status)) {
                    return 0;
                }
                return flushed + body.size() + (has_file ? file_n : 0);
            }

            // write(file): the file from its position to its end is the
            // body, its position moved to the end. Kept as the file, to be
            // sent by sendfile after the head, when it is all the body will
            // be (HTTP/1.1, nothing written before it, no flush); else its
            // bytes read into the body now
            expected<size_t, io::error> write_file(const io::file& f) {
                touched = true;
                if (wire && !h2 && !head_sent && !has_file && body.empty()) {
                    if (auto rest = net::detail::file_rest(f)) {
                        file = f;
                        file_at = rest->first;
                        file_n = rest->second;
                        has_file = true;
                        ::lseek(f.fd(), off_t(file_at + file_n), SEEK_SET);
                        return size_t(file_n);
                    }
                }
                take_file();
                // read straight into the body's blocks: no buffer on the
                // stack (a deep one leaves words of this request on the
                // worker's dead stack, which keep it alive)
                size_t taken = 0;
                optional<io::error> failure;
                body.append_read([&](std::byte* at, size_t room) -> size_t {
                    auto got = f.read(span<byte>(at, room));
                    if (!got) {
                        failure = got.error();
                        if (!failed) {
                            failed = got.error();
                        }
                        return 0;
                    }
                    taken += *got;
                    return *got;
                });
                if (failure) {
                    return io::detail::fail(*failure);
                }
                return taken;
            }

            // A file kept by write(file) read into the body: something else
            // is written after it, or it goes out by a flush
            void take_file() noexcept {
                if (!has_file) {
                    return;
                }
                has_file = false;
                append_region(file.fd(), file_at, file_n);
                file = io::file();
            }

            // Bytes [at, at + n) of the file read into the body by pread
            // (the file's position untouched): how many there were, fewer
            // when the file shrank
            uint64_t append_region(int fd, uint64_t at, uint64_t n) noexcept {
                uint64_t from = at;
                const uint64_t end = at + n;
                body.append_read([&](std::byte* to, size_t room) -> size_t {
                    while (from < end) {
                        ssize_t got = ::pread(fd, to, size_t(std::min<uint64_t>(room, end - from)), off_t(from));
                        if (got < 0 && errno == EINTR) {
                            continue;
                        }
                        if (got <= 0) {
                            return 0;   // the file shrank: the body is what there was
                        }
                        from += uint64_t(got);
                        return size_t(got);
                    }
                    return 0;
                });
                return from - at;
            }

            // Bytes [at, at + n) of the file as the body's next bytes
            // (serve.h's ranges): kept as the file, to go by sendfile after
            // the head, when they are all the body will be (as write_file),
            // else read into the body now
            void write_region(const io::file& f, uint64_t at, uint64_t n) {
                touched = true;
                if (wire && !h2 && !head_sent && !has_file && body.empty()) {
                    file = f;
                    file_at = at;
                    file_n = n;
                    has_file = true;
                    return;
                }
                take_file();
                append_region(f.fd(), at, n);
            }

            // The head (in the wire's buffer), then the file by sendfile
            // (over TLS its blocks sealed where they lie); a file that
            // shrank since is short of the Content-Length sent, and the
            // connection ends after it
            static async::task<expected<void, io::error>> _sent_file(tracked_ptr<WriterImpl> self) noexcept {
                auto& c = net::detail::ConnectionAccess::impl(self->wire->connection());
                const auto& out = self->wire->out;
                auto head = co_await c.async_lent_write(span<const byte>(reinterpret_cast<const byte*>(out.data()), out.size()));   // lent: the wire keeps its buffer
                if (!head) {
                    co_return self->sent_result(head);
                }
                auto r = co_await c.async_send_file(self->file.fd(), self->file_at, self->file_n);
                self->file = io::file();
                if (r && *r != self->file_n) {
                    self->close_after = true;
                    co_return self->sent_result(io::detail::fail(io::error(std::make_error_code(std::errc::io_error), "write", "a file shorter than its Content-Length")));
                }
                co_return self->sent_result(r);
            }

            // The head, with the framing decided, at the end of `h` (the
            // wire's buffer): `length` for a whole body known now, nullopt
            // for a flush (chunked, the handler's length, or to the close)
            void head_to(sgcl::detail::CountedString& h, optional<uint64_t> length) noexcept {
                if (h.capacity() < 256) {
                    h.reserve(256);   // once a connection: the buffer is kept
                }
                h += "HTTP/1.1 ";
                h += std::to_string(status);
                h += ' ';
                h += reason(status);
                h += "\r\n";
                bool close = close_after;
                for (auto& f : HeadersAccess::fields(fields)) {
                    auto n = f.first.as_string_view();
                    // the framing is the server's: the handler's length is
                    // honoured through `declared`, its Connection: close by
                    // ending the connection
                    if (iequal(n, "content-length") || iequal(n, "transfer-encoding") || iequal(n, "connection")) {
                        if (iequal(n, "connection") && HeadersAccess::has_token(fields, "connection", "close")) {
                            close = true;
                        }
                        continue;
                    }
                    h += n;
                    h += ": ";
                    h += f.second.as_string_view();
                    h += "\r\n";
                }
                if (!HeadersAccess::count(fields, "date")) {
                    append_date_line(h);
                }
                if (!bodiless(status)) {
                    if (length) {
                        h += "Content-Length: ";
                        h += std::to_string(*length);
                        h += "\r\n";
                    } else if (declared) {
                        h += "Content-Length: ";
                        h += std::to_string(*declared);
                        h += "\r\n";
                    } else if (request_minor >= 1) {
                        chunked = true;
                        h += "Transfer-Encoding: chunked\r\n";
                    } else {
                        until_close = true;
                        close = true;
                    }
                }
                if (chunked && !trailers.empty() && !HeadersAccess::count(fields, "trailer")) {
                    // the names of the trailers known now announced (RFC
                    // 9110 §6.6.2); ones set later still go
                    bool first = true;
                    for (auto& f : HeadersAccess::fields(trailers)) {
                        if (!trailer_writable(f.first.as_string_view(), f.second.as_string_view())) {
                            continue;
                        }
                        h += first ? "Trailer: " : ", ";
                        h += f.first.as_string_view();
                        first = false;
                    }
                    if (!first) {
                        h += "\r\n";
                    }
                }
                if (close) {
                    close_after = true;
                    h += "Connection: close\r\n";
                } else if (request_minor == 0 && keep_alive_asked) {
                    h += "Connection: keep-alive\r\n";
                }
                h += "\r\n";
            }

            // The length of a body sent whole: what is buffered; to a HEAD,
            // the handler's Content-Length when it gave one (the length a
            // GET would have had: a reverse proxy's, a handler of its own)
            SGCL_INLINE_HOT uint64_t whole_length() const noexcept {
                if (head_request && body.empty()) {
                    if (auto h = handler_length()) {
                        return *h;
                    }
                }
                return uint64_t(body.size());
            }

            // The handler's Content-Length, when it gave one that is a number
            SGCL_INLINE_HOT optional<uint64_t> handler_length() const noexcept {
                optional<uint64_t> cl;
                if (!HeadersAccess::count(fields, "content-length") || !content_length(fields, cl)) {
                    return nullopt;
                }
                return cl;
            }

            // The wire's buffer (wire->out) sent, begun without a frame
            // (net: ConnImpl::start_write): the buffer held by the wire
            // while it goes, the result in `now` when the connection took
            // it at once or failed, a task for the rest only when it would
            // wait
            optional<async::task<expected<void, io::error>>> send_start(expected<void, io::error>& now) {
                if (failed) {
                    now = io::detail::fail(*failed);
                    return nullopt;
                }
                const auto& out = wire->out;
                if (out.empty()) {
                    now = expected<void, io::error>();
                    return nullopt;
                }
                span<const byte> data(reinterpret_cast<const byte*>(out.data()), out.size());
                auto s = net::detail::ConnectionAccess::impl(wire->connection()).start_lent_write(data);   // the wire keeps its buffer to the rest's end
                if (s.rest) {
                    return _sent(tracked_ptr<WriterImpl>(this), std::move(*s.rest));
                }
                now = sent_result(s.done);
                return nullopt;
            }

            // The head in the wire's buffer and the body's blocks after it as
            // one write (net: ConnImpl::start_write_parts): a socket takes
            // them in one sendmsg, TLS seals its records straight from the
            // blocks, and the body is not copied into the wire's buffer
            // first. The blocks go back to the worker's pool when the write
            // is done: at once when the connection took all of it, else at
            // the end of the task that writes the rest
            optional<async::task<expected<void, io::error>>> send_parts(expected<void, io::error>& now) {
                const auto& out = wire->out;
                vector<net::detail::WritePart> parts;
                parts.push_back(net::detail::WritePart(span<const byte>(reinterpret_cast<const byte*>(out.data()), out.size())));   // lent: the wire's buffer
                body.each([&](const net::detail::WritePart& part) {
                    parts.push_back(part);
                });
                return _write_parts(parts, now);
            }

            // The body written so far in the framing of a flushed response,
            // after what the wire's buffer holds (the head, when it goes
            // now), as the pieces of one write: the buffer with a chunk's
            // size line, the body's blocks where they lie, and the chunk's
            // CRLF (with the last chunk when `last`), a static piece. The
            // bytes held in the body buffer itself (64 at most, no blocks)
            // are copied into the wire's buffer instead. With the
            // handler's Content-Length, what goes past it is dropped and
            // the connection ends after the response, as before
            optional<async::task<expected<void, io::error>>> send_framed(expected<void, io::error>& now, bool last) {
                if (failed) {
                    now = io::detail::fail(*failed);
                    return nullopt;
                }
                auto& out = wire->out;
                const bool bodyful = !head_request && !bodiless(status);
                size_t n = bodyful ? body.size() : 0;
                std::string_view tail;
                if (n) {
                    if (chunked) {
                        char size[20];
                        int k = std::snprintf(size, sizeof(size), "%zx\r\n", n);
                        out.append(size, size_t(k));
                        sent += size_t(k) + n + 2;
                        tail = last ? _last_chunk(true) : std::string_view("\r\n");
                    } else if (declared) {
                        const uint64_t room = *declared > sent ? *declared - sent : 0;
                        if (n > room) {
                            n = size_t(room);
                            close_after = true;   // more than it said: the rest is dropped
                        }
                        sent += n;
                    } else {
                        sent += n;
                    }
                } else if (bodyful && chunked && last) {
                    tail = _last_chunk(false);
                }
                if (last && aborted) {
                    // broken off: no last chunk, the connection ends with
                    // what went (a client reads a body cut short, never a
                    // whole one)
                    tail = std::string_view();
                    close_after = true;
                }
                if (last && declared && sent != *declared) {
                    close_after = true;
                }
                if (n == 0 || body.chunks().empty()) {
                    if (n) {
                        body.copy_to(out, n);
                    }
                    out.append(tail);
                    body.release();
                    return send_start(now);
                }
                vector<net::detail::WritePart> parts;
                parts.push_back(net::detail::WritePart(span<const byte>(reinterpret_cast<const byte*>(out.data()), out.size())));   // lent: the wire's buffer
                size_t left = n;
                body.chunks().each([&](const slice<const byte>& part) {
                    if (left == 0) {
                        return;
                    }
                    const size_t k = std::min(left, part.size());
                    parts.push_back(slice<const byte>(part.owner(), part.data(), k));
                    left -= k;
                });
                if (!tail.empty()) {
                    parts.push_back(net::detail::WritePart(span<const byte>(reinterpret_cast<const byte*>(tail.data()), tail.size())));   // lent: static, or the writer's trailer_tail
                }
                return _write_parts(parts, now);
            }

            // The last chunk of a chunked body with the trailer section
            // (RFC 9112 §7.1.2), after the CRLF of the chunk before it when
            // `after_data`: static text without trailers, else made in
            // trailer_tail, which the writer holds while it goes
            std::string_view _last_chunk(bool after_data) noexcept {
                bool any = false;
                for (auto& f : HeadersAccess::fields(trailers)) {
                    any = any || trailer_writable(f.first.as_string_view(), f.second.as_string_view());
                }
                if (!any) {
                    return after_data ? std::string_view("\r\n0\r\n\r\n") : std::string_view("0\r\n\r\n");
                }
                trailer_tail.clear();
                if (after_data) {
                    trailer_tail += "\r\n";
                }
                trailer_tail += "0\r\n";
                for (auto& f : HeadersAccess::fields(trailers)) {
                    if (trailer_writable(f.first.as_string_view(), f.second.as_string_view())) {
                        trailer_tail += f.first.as_string_view();
                        trailer_tail += ": ";
                        trailer_tail += f.second.as_string_view();
                        trailer_tail += "\r\n";
                    }
                }
                trailer_tail += "\r\n";
                return trailer_tail;
            }

            // The pieces as one write begun without a frame; the body's
            // blocks back to the pool when it is done
            SGCL_INLINE_HOT optional<async::task<expected<void, io::error>>> _write_parts(const vector<net::detail::WritePart>& parts, expected<void, io::error>& now) {
                auto s = net::detail::ConnectionAccess::impl(wire->connection()).start_write_parts(parts);
                if (s.rest) {
                    return _sent_parts(tracked_ptr<WriterImpl>(this), std::move(*s.rest));
                }
                body.release();
                now = sent_result(s.done);
                return nullopt;
            }

            static async::task<expected<void, io::error>> _sent_parts(tracked_ptr<WriterImpl> self, async::task<expected<size_t, io::error>> rest) noexcept {
                auto r = co_await rest;
                self->body.release();
                co_return self->sent_result(r);
            }

            SGCL_INLINE_HOT expected<void, io::error> sent_result(const expected<size_t, io::error>& r) noexcept {
                if (!r) {
                    failed = r.error();
                    close_after = true;
                    return io::detail::fail(r);
                }
                return expected<void, io::error>();
            }

            // The rest of a send that would wait; the writer (and its bytes)
            // held by the task
            static async::task<expected<void, io::error>> _sent(tracked_ptr<WriterImpl> self, async::task<expected<size_t, io::error>> rest) noexcept {
                auto r = co_await rest;
                co_return self->sent_result(r);
            }

            // The handler's fields checked before a head of them goes out:
            // a name that is not a token or a value with CR, LF, NUL or
            // another control (a user's text splitting the response) is the
            // writer's first error, kept and given back by every flush
            // after it, and nothing of the head is sent
            SGCL_INLINE_HOT bool fields_writable() {
                if (auto e = invalid_field(fields)) {
                    if (!failed) {
                        failed = io::error(std::make_error_code(std::errc::invalid_argument), "response", *e);
                    }
                    close_after = true;
                    return false;
                }
                return true;
            }

            async::task<expected<void, io::error>> flush() noexcept {
                expected<void, io::error> now;
                if (auto rest = flush_start(now)) {
                    co_return co_await *rest;
                }
                co_return now;
            }

            // flush() begun without a frame: what is written sent as far as
            // the connection takes it at once (the result in `now`), a task
            // only for what would wait (and for HTTP/2's stream). A server's
            // event (events.h) flushed this way costs its own frame alone
            optional<async::task<expected<void, io::error>>> flush_start(expected<void, io::error>& now) {
                head_coming();
                if (failed) {
                    now = io::detail::fail(*failed);
                    return nullopt;
                }
                if (record) {
                    record_flush();
                    now = expected<void, io::error>();
                    return nullopt;
                }
                if (h2) {
                    flushed += body.size();
                    return _h2_flush();
                }
                take_file();   // a flush sends what is written: the file's bytes among them
                flushed += body.size();
                auto& out = wire->out;
                out.clear();
                if (!head_sent) {
                    if (!fields_writable()) {
                        now = io::detail::fail(*failed);
                        return nullopt;
                    }
                    set_optional(declared, handler_length());
                    head_to(out, nullopt);
                    head_sent = true;
                }
                return send_framed(now, false);
            }

            // After the handler: the rest of the response
            async::task<expected<void, io::error>> finish() noexcept {
                expected<void, io::error> now;
                if (auto rest = finish_start(now)) {
                    co_return co_await *rest;
                }
                co_return now;
            }

            // finish() begun without a frame: the rest of the response made
            // and sent as far as the connection takes it at once (the
            // result in `now`), a task only for what would wait
            optional<async::task<expected<void, io::error>>> finish_start(expected<void, io::error>& now) {
                finishing = true;
                if (aborted && head_sent && !hijacked && !record) [[unlikely]] {
                    _broken_off(now);
                    return nullopt;
                }
                head_coming();
                ended = true;
                if (hijacked) {
                    now = expected<void, io::error>();
                    return nullopt;
                }
                if (record) {
                    record_flush();
                    now = expected<void, io::error>();
                    return nullopt;
                }
                if (h2) {
                    return _h2_finish_start(now);
                }
                auto& out = wire->out;
                out.clear();
                if (!head_sent && !trailers.empty() && request_minor >= 1 && !head_request && !bodiless(status)) {
                    // trailers go after a chunked body only: the head as a
                    // flush makes it (no length of the handler's: the body
                    // is chunked), then the body, the last chunk and them
                    take_file();
                    if (!fields_writable()) {
                        now = io::detail::fail(*failed);
                        return nullopt;
                    }
                    declared.reset();
                    head_to(out, nullopt);
                    head_sent = true;
                    if (chunked) {
                        flushed += body.size();
                        return send_framed(now, true);
                    }
                    body.copy_to(out);   // not chunked after all (a length the handler set): the body whole, the trailers dropped
                    body.release();
                    return send_start(now);
                }
                if (has_file && !head_sent) {
                    // the body is the file alone: its length from fstat
                    // (write_file), the head, then sendfile
                    if (!fields_writable()) {
                        file = io::file();
                        has_file = false;
                        now = io::detail::fail(*failed);
                        return nullopt;
                    }
                    head_to(out, file_n);
                    head_sent = true;
                    if (head_request || bodiless(status) || file_n == 0) {
                        file = io::file();
                        has_file = false;
                        return send_start(now);
                    }
                    has_file = false;
                    return _sent_file(tracked_ptr<WriterImpl>(this));
                }
                if (!head_sent) {
                    if (!fields_writable()) {
                        now = io::detail::fail(*failed);
                        return nullopt;
                    }
                    head_to(out, whole_length());
                    head_sent = true;
                    if (!head_request && !bodiless(status)) {
                        if (!body.chunks().empty() && !failed) {
                            return send_parts(now);   // the blocks written where they are
                        }
                        body.copy_to(out);
                    }
                } else {
                    return send_framed(now, true);   // the rest after a flush: its blocks where they lie
                }
                body.release();   // copied into the wire's buffer: the blocks back to the worker's pool
                return send_start(now);
            }

            // The end of a response broken off after its head (abort: a
            // handler's throw, a proxy's backend failed half-way): nothing
            // more goes, neither what is buffered (it could make a body of
            // the handler's Content-Length whole) nor an end (a last chunk,
            // trailers, a coding's end), so a peer never takes the body for
            // whole (RFC 9112 §8). HTTP/1.1: the connection ends after what
            // went, through the server's usual tail (a body left unread
            // drained or lingered); HTTP/2: the result is an error, and the
            // server resets the stream INTERNAL_ERROR (RFC 9113 §5.4.2)
            SGCL_NOINLINE void _broken_off(expected<void, io::error>& now) noexcept {
                ended = true;
                close_after = true;
                body.clear();   // dropped, not given back to the pool: a flush begun and not awaited may still hold its blocks
                if (h2) {
                    now = io::detail::fail(io::error(io::errc::closed, "write", "response broken off"));   // the stream reset by the server
                } else if (failed) {
                    now = io::detail::fail(*failed);
                } else {
                    now = expected<void, io::error>();
                }
            }

            // --- HTTP/2 ---------------------------------------------------------

            SGCL_INLINE_HOT expected<void, io::error> _h2_head(optional<uint64_t> length, bool end_stream) {
                ResponseFields block(status, fields, bodiless(status) ? nullopt : length);
                auto r = h2->owner->send_headers(h2->id, block, end_stream);
                head_sent = true;
                if (!r) {
                    failed = r.error();
                }
                return r;
            }

            // The body's bytes as DATA, block by block (each slice owned by
            // its block and sent in place by the connection, then retired;
            // the bytes held inside the buffer itself are copied), END_STREAM
            // with the last when asked; the first `skip` bytes already sent
            async::task<expected<void, io::error>> _h2_send(BodyBuffer data, bool end_stream, size_t skip = 0) noexcept {
                size_t left = data.size() - skip;
                expected<void, io::error> r;
                if (left == 0) {
                    r = co_await h2->owner->send_data(h2->id, span<const byte>(), end_stream);
                } else {
                    // the in-place bytes first, then the blocks; each awaited
                    // here (no frame of a helper's per piece)
                    auto small = data.small();
                    if (!small.empty()) {
                        const size_t cut = std::min(skip, small.size());
                        skip -= cut;
                        if (small.size() > cut) {
                            left -= small.size() - cut;
                            r = co_await h2->owner->send_data(h2->id, span<const byte>(reinterpret_cast<const byte*>(small.data()) + cut, small.size() - cut), end_stream && left == 0);   // lent: `data` in this frame
                        }
                    }
                    for (tracked_ptr<ByteChunk> c = data.chunks().head(); r && c; c = c->next) {
                        size_t n = c->end - c->begin;
                        const size_t cut = std::min(skip, n);
                        skip -= cut;
                        n -= cut;
                        if (n) {
                            left -= n;
                            r = co_await h2->owner->send_block(h2->id, slice<const byte>(c, c->bytes + c->begin + cut, n), end_stream && left == 0);
                        }
                    }
                }
                h2->owner->retire(data);   // every piece queued (in place): the blocks back to the pool once written
                if (!r) {
                    failed = r.error();
                }
                co_return r;
            }

            // The head (unless it has gone) and what is buffered in one step
            // of the connection (StreamOwner::send_now: one write, over TLS
            // one record, when the windows take it all); END_STREAM with
            // the last byte when `end`. Whatever the windows did not take is
            // left for _h2_send: the bytes taken in `taken`
            expected<void, io::error> _h2_now(bool end, optional<uint64_t> length, size_t& taken) {
                taken = 0;
                const bool bodyless = head_request || bodiless(status);
                const bool data = !bodyless && !body.empty();
                optional<ResponseFields> block;
                if (!head_sent) {
                    if (!fields_writable()) {
                        return io::detail::fail(*failed);
                    }
                    block.emplace(status, fields, bodiless(status) ? nullopt : length);
                    head_sent = true;
                }
                if (!block && !data && !end) {
                    return expected<void, io::error>();   // a flush of nothing
                }
                auto r = h2->owner->send_now(h2->id, block ? &*block : nullptr, block && !data && end, data ? &body : nullptr, end);
                if (!r) {
                    failed = r.error();
                    return io::detail::fail(r);
                }
                taken = *r;
                if (!data || taken == body.size()) {
                    h2->owner->retire(body);   // all of it queued (in place): the blocks back to the pool once written
                    taken = SIZE_MAX;
                }
                return expected<void, io::error>();
            }

            // A flush: the head (with the handler's length, if it set one)
            // and what is buffered, as DATA without END_STREAM
            async::task<expected<void, io::error>> _h2_flush() noexcept {
                if (!head_sent) {
                    set_optional(declared, handler_length());
                }
                size_t taken = 0;
                if (auto r = _h2_now(false, declared, taken); !r) {
                    co_return r;
                }
                if (taken == SIZE_MAX) {
                    co_return expected<void, io::error>();
                }
                BodyBuffer data = std::move(body);
                body.clear();
                co_return co_await _h2_send(std::move(data), false, taken);
            }

            // After the handler, with trailers: the head (with the length
            // of a body known whole), the body without END_STREAM, then the
            // trailers' HEADERS with it
            async::task<expected<void, io::error>> _h2_finish_trailers() noexcept {
                size_t taken = 0;
                if (auto r = _h2_now(false, head_sent ? declared : optional<uint64_t>(uint64_t(body.size())), taken); !r) {
                    co_return r;
                }
                if (taken != SIZE_MAX && !body.empty()) {
                    BodyBuffer rest = std::move(body);
                    body.clear();
                    if (auto r = co_await _h2_send(std::move(rest), false, taken); !r) {
                        co_return r;
                    }
                }
                TrailerFields block(trailers);
                auto r = h2->owner->send_headers(h2->id, block, true);
                if (!r) {
                    failed = r.error();
                }
                co_return r;
            }

            // A recorder's flush: the head kept as it is now (the first
            // time), what is buffered moved into the record
            void record_flush() {
                take_file();
                if (!record->head_sent) {
                    record->head_sent = true;
                    record->status = status;
                    record->fields = fields;
                    head_sent = true;
                }
                if (!head_request && !bodiless(status)) {
                    body.each([&](const net::detail::WritePart& part) {
                        record->body.insert(record->body.end(), part.data(), part.data() + part.size());
                    });
                }
                flushed += body.size();
                body.release();
                ++record->flushes;
            }

            // An informational response (1xx but 101) sent now, before the
            // head: on HTTP/1.1 its own head, on HTTP/2 a HEADERS without
            // END_STREAM; nothing to a client of HTTP/1.0 (RFC 9110 §15.2)
            async::task<expected<void, io::error>> informational(int code, http::headers f) noexcept {
                if (hijacked || ended || head_sent) {
                    co_return io::detail::fail(io::error(io::errc::closed, "write", "informational response after the head"));
                }
                if (auto e = invalid_field(f)) {
                    co_return io::detail::fail(io::error(std::make_error_code(std::errc::invalid_argument), "response", *e));
                }
                if (record) {
                    record->informational.push_back(pair<int, http::headers>(code, f));
                    co_return expected<void, io::error>();
                }
                if (h2) {
                    InformationalFields block(code, f);
                    co_return h2->owner->send_headers(h2->id, block, false);
                }
                if (request_minor == 0) {
                    co_return expected<void, io::error>();
                }
                // rules-lint: ok the program's informational head, held for the call it awaits
                std::string h;
                h.reserve(64);
                h += "HTTP/1.1 ";
                h += std::to_string(code);
                h += ' ';
                h += reason(code);
                h += "\r\n";
                for (auto& x : HeadersAccess::fields(f)) {
                    auto n = x.first.as_string_view();
                    if (ResponseFields::connection_field(n)) {
                        continue;
                    }
                    h += n;
                    h += ": ";
                    h += x.second.as_string_view();
                    h += "\r\n";
                }
                h += "\r\n";
                auto r = co_await wire->connection().async_write(string(std::string_view(h)));
                if (!r) {
                    failed = r.error();
                    close_after = true;
                    co_return io::detail::fail(r);
                }
                co_return expected<void, io::error>();
            }

            // After the handler: the head with the length of a body known
            // whole, or the rest after a flush, and END_STREAM; at once
            // when the windows take it (no frame), a task only for the rest
            optional<async::task<expected<void, io::error>>> _h2_finish_start(expected<void, io::error>& now) {
                if (failed) {
                    now = io::detail::fail(*failed);
                    return nullopt;
                }
                if (head_sent && declared && !head_request && !bodiless(status) && flushed + body.size() != *declared) [[unlikely]] {
                    // the handler's content-length, sent with the head, not
                    // what the body is: ended with END_STREAM the response
                    // would be malformed (RFC 9113 §8.1.1), a short one
                    // taken for whole by a lax client; broken off instead
                    aborted = true;
                    _broken_off(now);
                    return nullopt;
                }
                if (!trailers.empty() && !head_request && !bodiless(status)) {
                    return _h2_finish_trailers();
                }
                size_t taken = 0;
                now = _h2_now(true, whole_length(), taken);
                if (!now || taken == SIZE_MAX) {
                    return nullopt;
                }
                BodyBuffer rest = std::move(body);
                body.clear();
                return _h2_send(std::move(rest), true, taken);
            }
        };
    }
}
