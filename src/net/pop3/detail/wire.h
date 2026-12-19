//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/tracked_ptr.h>
#include <src/net/detail/lent.h>
#include <src/net/detail/wiping_text.h>

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <string>
#include <string_view>

// What both sides of POP3 read and write by: a connection's bytes as
// lines, the multi-line responses of RFC 1939 §3 (byte-stuffed, ended by
// a line of one dot), the words of a command
namespace sgcl::inline v1::net::pop3::detail {
    using namespace sgcl::detail;
    using net::detail::fail;

    using Pop3Block = array<std::byte, 16384>;

    // APOP's digest (RFC 1939 §7): MD5 of the greeting's timestamp and the
    // shared secret, in lower-case hex as the command sends it
    SGCL_API std::string apop_digest(std::string_view timestamp, std::string_view secret);

    SGCL_INLINE_HOT constexpr char pop3_upper(char c) noexcept {
        return char(c - (unsigned(c - 'a') < 26u) * 32);
    }

    SGCL_API bool pop3_iequal(std::string_view a, std::string_view b) noexcept;

    // A line from the bytes without its CRLF (a bare LF taken too): the
    // bytes it took, 0 when no whole line waits; too_long (0 taken) for a
    // line of more than max bytes up to its LF, or, with no LF yet, more
    // than max + 1 bytes: the one past max is room for the CR of a line of
    // max bytes that a read cut between its CR and its LF. Whether a line
    // is taken does not depend on how the network cut it (DESIGN 959)
    SGCL_API size_t pop3_take_line(std::string_view v, std::string& line, size_t max, bool& too_long);

    // The body of a multi-line response, up to its line of one dot, the
    // dots that stuffed lines taken off, lines joined by CRLF (each ended
    // by one): the bytes it took, 0 while it is not whole. `scanned` is
    // how far the bytes were searched for the end before (0 at first):
    // the search goes on from there, the end's five bytes back, and is
    // left at the size searched when the end is not there yet; a body
    // that comes in pieces is searched once, not again from its start at
    // each piece (O(n²): 6 400 pieces of a 100 MB message)
    SGCL_API size_t pop3_take_multiline(std::string_view v, std::string& out, bool& too_long, size_t max, size_t& scanned);

    // The same without a search to resume: the bytes searched from their
    // start
    inline size_t pop3_take_multiline(std::string_view v, std::string& out, bool& too_long, size_t max) {
        size_t scanned = 0;
        return pop3_take_multiline(v, out, too_long, max, scanned);
    }

    // A connection's bytes as lines: what came is kept in buf, a line taken
    // from its front. A server's lines may carry a password (PASS, AUTH):
    // once such a line is answered, wipe_line() zeroes its bytes in buf and
    // the read block's bytes (RULES 3.17, DESIGN 975), and a server's wire
    // (secret_lines) never leaves a copy where buf was: it grows and drops
    // its front through the wiping helpers (src/net/detail/wiping_text.h);
    // a client's, which reads replies, grows as a string does. discard()
    // zeroes what it drops
    struct Pop3Wire {
        net::connection c;
        tracked_ptr<Pop3Block> block = make_tracked<Pop3Block>();
        std::string buf;   // plain: the connection's bytes not yet read out: a line or a pipelined command's, 16 KB read at a time (DESIGN 886)
        size_t at = 0;
        size_t scanned = 0;   // the bytes from `at` searched for a multi-line response's end
        size_t taken = 0;     // the bytes of the line take_line took last, its end with it (before `at`)
        size_t block_used = 0;   // the most bytes a read put in the block since wipe_line zeroed it
        bool secret_lines = true;   // a server's, whose lines may carry a password; a client's sets it false

        explicit Pop3Wire(const net::connection& conn) noexcept
        : c(conn) {
        }

        size_t buffered() const noexcept {
            return buf.size() - at;
        }

        // What waits dropped (what came pipelined after STLS in clear text),
        // its bytes zeroed with the block's: a password among them is gone
        void discard() noexcept {
            crypto::detail::secure_zero(buf.data(), buf.size());
            wipe_block();
            buf.clear();
            at = 0;
            scanned = 0;
            taken = 0;
        }

        void compact() {
            if (at == buf.size()) {
                buf.clear();
                at = 0;
            } else if (at > 65536 && at * 2 > buf.size()) {
                if (secret_lines) {
                    net::detail::wiping_drop_front(buf, at);
                } else {
                    buf.erase(0, at);
                }
                at = 0;
            }
            taken = 0;
        }

        // The n bytes a read put at the block's start appended to buf
        void took(size_t n) {
            block_used = std::max(block_used, n);
            if (secret_lines) {
                net::detail::wiping_append(buf, reinterpret_cast<const char*>(block->data()), n);
            } else {
                buf.append(reinterpret_cast<const char*>(block->data()), n);
            }
        }

        // The line take_line took last, answered, carried a password: its
        // bytes in buf zeroed where they stand (what follows it kept), and
        // the read block's, which a read leaves there until the next
        void wipe_line() noexcept {
            if (taken <= at) {
                crypto::detail::secure_zero(buf.data() + (at - taken), taken);
            }
            wipe_block();
        }

        void wipe_block() noexcept {
            crypto::detail::secure_zero(block->data(), block_used);
            block_used = 0;
        }

        // A read without a frame of its own (net's try_read): the bytes
        // there now appended (done), or the readiness to wait for, or slow
        // (the waiting read must serve). The caller loops:
        //   for (;;) { auto t = w.try_fill(); if (t.done) { r = t.result; break; }
        //              if (t.slow) { r = co_await w.fill(); break; }
        //              if (auto ready = co_await t.ready; !ready) { r = fail(ready); break; } }
        struct FillTry {
            expected<size_t, io::error> result = size_t(0);
            bool done = false;
            bool slow = false;
            net::detail::Readiness ready;
        };

        SGCL_API FillTry try_fill();

        // The waiting read, for a transport try_fill cannot serve
        async::task<expected<size_t, io::error>> fill() noexcept {
            compact();
            auto r = co_await net::detail::async_lent_read(c, span<byte>(block->data(), block->size()));
            if (r && *r) {
                took(*r);
            }
            co_return r;
        }

        // A line from the buffer without its CRLF (pop3_take_line)
        SGCL_API bool take_line(std::string& line, size_t max, bool& too_long);

        // The body of a multi-line response (pop3_take_multiline), the
        // search for its end resumed where the last left it
        bool take_multiline(std::string& out, bool& too_long, size_t max) {
            size_t n = pop3_take_multiline(std::string_view(buf.data() + at, buf.size() - at), out, too_long, max, scanned);
            at += n;
            return n != 0;
        }
    };

    // A message as the lines of a multi-line response: CRLF line breaks (a
    // bare LF made CRLF), a line that starts with a dot given another,
    // CRLF at its end, then the line of one dot. The lines are found by
    // memchr and copied whole: a message of CRLF lines without a leading
    // dot is one append a line
    SGCL_API void pop3_put_multiline(std::string& out, std::string_view text);

    // The same, written in parts (a server's RETR, never whole in its
    // buffer): text from `at` appended to out as pop3_put_multiline writes
    // it until out holds `limit` bytes or the text is done (true; the line
    // of one dot then too); `at` and `line_start` say where the next part
    // goes on. A part looks for a line's end in at most limit - out.size()
    // bytes (1 KiB at least), so a line longer than that is written over
    // several parts, each byte searched once; a CR at a part's end waits
    // for the next, where its LF may be. The parts together are byte for
    // byte what pop3_put_multiline writes
    SGCL_API bool pop3_put_multiline_part(std::string& out, std::string_view text, size_t& at, bool& line_start, size_t limit);

    // Writes the bytes of a std::string the caller's frame keeps (for the
    // paths where a frame does not count)
    SGCL_API async::task<expected<size_t, io::error>> pop3_write(net::connection c, const std::string& out) noexcept;
}
