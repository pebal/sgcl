//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/detail/bytes.h>
#include <src/net/detail/lent.h>
#include <src/net/detail/wiping_text.h>
#include <src/core/detail/counted_memory.h>
#include <sgcl/crypto/secure_zero.h>

#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

// The bytes of an IMAP connection both sides read through: a buffer of
// their own in front of the connection (never the connection's read_line,
// whose buffer a STARTTLS would have to drain into the TLS layer), lines
// to CRLF and literals of a size given. discard() drops what is buffered:
// after STARTTLS, bytes sent in the clear behind the command are never
// read as the first of the protected stream (RFC 9051 §6.2.1, the
// injection of CVE-2011-0411).
namespace sgcl::inline v1::net::imap::detail {
    enum class LineEnd : uint8_t { ok, eof, too_long };

    class Reader {
    public:
        // 16 KB for a server's connection (a command is mostly a line); a
        // client takes 64 KB, so that a message of FETCH is read whole. The
        // block is counted plain memory (src/core/detail/counted_memory.h,
        // DESIGN 1402): a reader is a member of a session's or a client's
        // state, which the collector may destroy
        explicit Reader(size_t capacity = size_t(16) << 10) noexcept
        : _data(capacity)
        , _cap(capacity) {
        }

        SGCL_INLINE_HOT void reset(const net::connection& c) noexcept {
            _c = c;
        }

        SGCL_INLINE_HOT const net::connection& connection() const noexcept {
            return _c;
        }

        // What is buffered dropped; the whole block zeroed (it may hold a
        // credential line read before a STARTTLS; RULES 3.17)
        void discard() noexcept {
            wipe();
        }

        // A server's reader, whose lines may carry a password (LOGIN,
        // AUTHENTICATE and its answers): a line grows its string by
        // wiping_append, so that no growth leaves a copy in a block freed
        // unzeroed. A client's reader reads replies: false, the plain path
        bool secret_lines = false;

        // The bytes read out of the block zeroed, those before what is
        // buffered and those after it a read once left there (a line read
        // in parts leaves its first part past a later, shorter read): once
        // a line that held a credential is taken, answered or refused
        // (RULES 3.17). What is buffered, the next commands, stays
        void wipe_read() noexcept {
            crypto::detail::secure_zero(_data.data(), _begin);
            crypto::detail::secure_zero(_data.data() + _end, _cap - _end);
            _scan_at = NoScan;
        }

        // The whole block zeroed and emptied: at discard() and at the end
        // of a server's session
        void wipe() noexcept {
            crypto::detail::secure_zero(_data.data(), _cap);
            _begin = _end = 0;
            _scan_at = NoScan;
        }

        // The end of a server's session (Session::let_go): the block zeroed
        // whole and given back, nothing read after (DESIGN 1388)
        void release() noexcept {
            wipe();
            _data.reset();
            _cap = 0;
        }

        // The whole block as it lies, for the tests of what it keeps
        std::string_view block() const noexcept {
            return std::string_view(_data.data(), _cap);
        }

        // What is buffered and not yet read
        SGCL_INLINE_HOT std::string_view pending() const noexcept {
            return std::string_view(_data.data() + _begin, _end - _begin);
        }

        SGCL_INLINE_HOT size_t buffered() const noexcept {
            return _end - _begin;
        }

        // Whether a line (to its LF) is already buffered whole
        SGCL_INLINE_HOT bool has_line() const noexcept {
            return std::memchr(_data.data() + _begin, '\n', _end - _begin) != nullptr;
        }

        // The size of the response the buffer holds whole: its lines, each
        // ended by CRLF, and the literals they announce (none past max, and
        // not past max together); 0 when it is not all there, or a line
        // ends with a bare LF before a literal, or the literals pass max
        // (the slow road reads it, and refuses what it must)
        SGCL_API size_t complete_response(uint64_t max) const noexcept;

        // The response complete_response found, into out without its last
        // CRLF (the inner ones before literals kept, as the lexer reads them)
        SGCL_API void take_response(std::string& out, size_t size);
        SGCL_API void take_response(sgcl::detail::CountedString& out, size_t size);

        // One line appended to out without its CRLF (a bare LF taken as
        // the end too); eof when the stream ends before a line, too_long
        // past max bytes of out (the line's rest left unread). out is a
        // std::string or a counted one (sgcl::detail::CountedString)
        template<class S>
        async::task<expected<LineEnd, io::error>> read_line(S& out, size_t max) noexcept {
            const size_t start = out.size();   // out may hold a literal before this line's rest: its bytes are not the line's
            for (;;) {
                const char* p = _data.data() + _begin;
                const size_t n = _end - _begin;
                const char* lf = _find_lf();
                if (lf) {
                    size_t len = size_t(lf - p);
                    const size_t take = len + 1;
                    if (len && p[len - 1] == '\r') {
                        --len;
                    }
                    if (out.size() + len > max) {
                        _begin += take;
                        co_return LineEnd::too_long;
                    }
                    _append(out, p, len);
                    _begin += take;
                    co_return LineEnd::ok;
                }
                if (out.size() + n > max + 1) {
                    _begin = _end = 0;
                    co_return LineEnd::too_long;
                }
                _append(out, p, n);
                _begin = _end = 0;
                auto r = co_await _fill();
                if (!r) {
                    co_return unexpected(r.error());
                }
                if (*r == 0) {
                    co_return LineEnd::eof;
                }
                // a CR at the end of what this call appended belongs with
                // the LF that may come first in the next read (a CR before
                // start is a literal's last byte: a literal ending in CR
                // whose LF came in the next read lost that CR, and the
                // command shrank under the caller's offsets)
                if (out.size() > start && out.back() == '\r' && _end > _begin && _data[_begin] == '\n') {
                    out.pop_back();
                    _begin += 1;
                    co_return LineEnd::ok;
                }
            }
        }

        // Exactly n bytes appended to out; false when the stream ends first.
        // out grows as the bytes come, by the reader's block or by what
        // came so far (doubling), never to n before its bytes arrive: a
        // peer announcing a literal of 64 MiB and sending nothing holds no
        // 64 MiB of the server's
        SGCL_API async::task<expected<bool, io::error>> read_exact(std::string& out, size_t n) noexcept;

        SGCL_API async::task<expected<bool, io::error>> read_exact(sgcl::detail::CountedString& out, size_t n) noexcept;

        // n bytes skipped (a literal refused); false when the stream ends first
        SGCL_API async::task<expected<bool, io::error>> skip(uint64_t n) noexcept;

    private:
        // take_response's two forms (io.cpp)
        template<class S>
        void _take_response(S& out, size_t size);

        // read_exact's two forms (io.cpp)
        template<class S>
        async::task<expected<bool, io::error>> _read_exact(S& out, size_t n) noexcept;

        template<class S>
        SGCL_INLINE_HOT void _append(S& out, const char* p, size_t n) {
            if (secret_lines) {
                net::detail::wiping_append(out, p, n);
            } else {
                out.append(p, n);
            }
        }

        // The first '\n' of the unread bytes, or null: from the line mask
        // kept between the calls, a new one of the 64 bytes after it when
        // it runs out, memchr for a tail under 64 (io.cpp)
        SGCL_API const char* _find_lf() noexcept;

        async::task<expected<size_t, io::error>> _fill() noexcept {
            // the line mask dropped wherever the bytes it saw are written
            // over (from the front) or move; a read behind _end leaves them
            if (_begin == _end) {
                _begin = _end = 0;
                _scan_at = NoScan;
            } else if (_end == _cap) {
                sgcl::detail::move_bytes(_data.data(), _data.data() + _begin, _end - _begin);   // DESIGN 313
                _end -= _begin;
                _begin = 0;
                _scan_at = NoScan;
            }
            auto r = co_await net::detail::async_lent_read(_c, span<byte>(reinterpret_cast<byte*>(_data.data() + _end), _cap - _end));
            if (r) {
                _end += *r;
            }
            co_return r;
        }

        net::connection _c;
        sgcl::detail::CountedArray<char> _data;   // plain: counted (DESIGN 1402): the read block, the size made with, fixed; given back by release()
        size_t _cap;
        size_t _begin = 0;
        size_t _end = 0;
        // The line mask: one bit for each '\n' of the 64 bytes from
        // _data + _scan_at, kept between read_line calls (a memchr a line
        // costs ~7 ns at 40 bytes, a bit of a kept mask ~1). Used only while
        // those bytes are all buffered (_scan_at + 64 <= _end: the resets to
        // an empty buffer drop it) and unchanged: _fill, the one writer of
        // the buffer, drops it before a read that writes over them or after
        // a move
        static constexpr size_t NoScan = size_t(1) << 62;
        size_t _scan_at = NoScan;
        uint64_t _scan_mask = 0;
    };

    // Writes the bytes of a std::string the caller's frame keeps
    inline async::task<expected<size_t, io::error>> write_all(net::connection c, const std::string& out) noexcept {
        if (out.empty()) {
            co_return size_t(0);
        }
        co_return co_await net::detail::async_lent_write(c, span<const byte>(reinterpret_cast<const byte*>(out.data()), out.size()));
    }

    // Writes a part of a std::string the caller's frame keeps (a command
    // written up to each of its synchronizing literals: no copy of a part)
    inline async::task<expected<size_t, io::error>> write_all(net::connection c, std::string_view out) noexcept {
        if (out.empty()) {
            co_return size_t(0);
        }
        co_return co_await net::detail::async_lent_write(c, span<const byte>(reinterpret_cast<const byte*>(out.data()), out.size()));
    }
}
