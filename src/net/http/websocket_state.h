//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/http/websocket.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/weak_ptr.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/error.h>

#include <sgcl/net/http/websocket.h>
#include <src/net/detail/conn_lock.h>
#include <src/net/http/detail/websocket.h>
#include <atomic>
#include <string>
#include <vector>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>

namespace sgcl::inline v1::net::http {
    namespace detail {
        // How long a close waits for the peer's close frame before it
        // closes the connection anyway
        inline constexpr duration WsCloseWait = 5 * second;

        // The read buffer: a connection's first is 4 KB (a size class of
        // the managed heap whole, its header inside: 4080 bytes), doubled
        // (within the classes: 2n + 16) each time a read fills it, up to
        // 32 KB (32752, two to a page). An idle connection holds the
        // first; a busy one reads up to 32 KB a call
        inline constexpr size_t WsReadFirst = 4080;
        inline constexpr size_t WsReadBuffer = 32752;

        // A send's scratch (a client's masked payload, a compressed one)
        // kept past a frame up to this much room; more is given back at
        // the frame's end
        inline constexpr size_t WsScratchKeep = size_t(64) << 10;

        inline io::error ws_error(net::errc e, const char* what) noexcept {
            return net::detail::net_error(e, "websocket", string(what));
        }

        // More bytes into the read buffer: false at the end or an error
        // (the failure kept)
        SGCL_API async::task<bool> ws_fill(tracked_ptr<WsImpl> s) noexcept;

        // The connection failed by this side (§7.1.7): a close frame with
        // the code, the connection closed, the error kept
        SGCL_API async::task<io::error> ws_fail(tracked_ptr<WsImpl> s, uint16_t code, io::error e) noexcept;

        // n payload bytes into dst: what the buffer holds, then straight
        // from the connection
        SGCL_API async::task<bool> ws_payload(tracked_ptr<WsImpl> s, slice<byte> dst, uint32_t mask, uint64_t offset) noexcept;

        // A message: frames read, control frames answered on the way (a
        // ping by its pong, a close by its close), data frames put together
        SGCL_API async::task<expected<pair<bool, vector<byte>>, io::error>> ws_receive(tracked_ptr<WsImpl> s) noexcept;

        // Keep-alive: a ping each interval; the connection is closed
        // (ETIMEDOUT for what reads it; DESIGN 1246) when a receive has
        // waited in one read of the connection from the moment a ping was
        // written to a look one interval later, and nothing of the peer
        // came meanwhile (a pong, a frame, a frame's bytes). While no
        // receive waits nothing is judged; a ping still waiting behind this
        // side's own write is judged at no look, and no second one starts.
        // Like ws_watch_stop, it holds the connection's state by a weak_ptr
        // and waits on its end (`done`) held apart (RULES 3.4): a
        // connection the program let go of without close() is collected
        SGCL_API async::task<void> ws_keep_alive(weak_ptr<WsImpl> s, tracked_ptr<async::detail::ChannelState<void>> done, duration interval) noexcept;

        // One ping of the keep-alive, by a task of its own (ping_out): the
        // time it was written and the read a receive waited in then kept
        // for the keep-alive's judgement
        SGCL_API async::task<void> ws_ping(weak_ptr<WsImpl> s) noexcept;

        // The stop: the connection closed with 1001 (going away)
        SGCL_API async::task<void> ws_watch_stop(weak_ptr<WsImpl> s, tracked_ptr<async::detail::ChannelState<void>> done, async::stop_token stop) noexcept;
    }
    namespace detail {

    }
}

namespace sgcl::inline v1::net::http {
    namespace detail {
        struct WsImpl {
            // What both directions read on every frame and nobody writes per
            // frame, and what changes once, at the end, on the object's first
            // lines; then the reader's fields and lock, and the writer's,
            // each group after a pad of a cache line, so that a reader and
            // a writer on two threads never write a line the other reads
            // (the end's fields, touched once, after the writer's)
            net::connection c;
            bool client = false;              // masks its frames, expects them unmasked
            size_t max_message = 0;
            string subprotocol;
            std::unique_ptr<WsDeflate> deflate;   // plain: the permessage-deflate contexts: the compressor's counters (its tables managed, DESIGN 885) and the decompressor's window, made at the first message (DESIGN 886)
            std::atomic<bool> close_sent{false};
            std::atomic<bool> close_received{false};
            std::atomic<bool> tcp_closed{false};
            [[maybe_unused]] unsigned char pad_shared[sgcl::config::cache_line_size] = {};

            // the reader's: what has come and not been read (a managed
            // vector, so that a read's slice holds it), the last frame's
            // time, the assembly of a message across frames, its lock
            vector<byte> in;
            size_t at = 0, end = 0;
            std::atomic<int64_t> last_heard{0};   // the clock's nanoseconds of the last frame read
            uint64_t read_seq = 0;                 // the reads a receive made, under read_lock
            std::atomic<uint64_t> read_pending{0}; // the read a receive waits in (its read_seq), 0 for none: the keep-alive judges only a waiting receive (DESIGN 1246)
            bool assembling = false;
            bool assembling_binary = false;
            bool assembling_compressed = false;
            vector<byte> message;
            Utf8Check utf8;
            net::detail::ConnLock read_lock;   // in this object, where an async::mutex's state was 720 bytes of its own
            [[maybe_unused]] unsigned char pad_read[sgcl::config::cache_line_size] = {};

            // the writer's
            net::detail::ConnLock write_lock;  // a frame's write, and the compressor's order
            std::atomic<bool> ping_out{false};  // the keep-alive's ping on its way (ws_ping): one at a time
            std::atomic<int64_t> ping_sent_at{0};    // the clock's nanoseconds when that ping was written: its interval's start
            std::atomic<int64_t> ping_from{0};       // the clock's nanoseconds when that ping was started: a frame heard since answers it
            std::atomic<uint64_t> ping_sent_read{0}; // the read a receive waited in when it was started (read_pending), 0 for none or a ping not written
            // plain: one frame's masked or compressed payload, at most max_message (DESIGN 886)
            std::vector<uint8_t> scratch;     // a client's masked payload, a compressed one (under write_lock)

            // closed with the connection: the watchers' end. An object of
            // its own, not a member by value: the keep-alive and the stop's
            // watcher wait on it holding this state by a weak_ptr, so that a
            // connection let go of without close() is collected (RULES 3.4;
            // DESIGN 1246, round 3)
            tracked_ptr<async::detail::ChannelState<void>> done = make_tracked<async::detail::ChannelState<void>>(0);

            // the end, once known (set before tcp_closed): the peer's close
            // code and reason, or the failure
            std::mutex end_lock;
            uint16_t close_status = 0;
            std::string close_reason;   // plain: the close frame's reason, at most 123 bytes (RFC 6455 §5.5) (DESIGN 886)
            optional<io::error> failure;

            SGCL_INLINE_HOT void heard() noexcept {
                last_heard.store(sgcl::clock::now().time_since_epoch().count(), std::memory_order_relaxed);
            }

            // A receive's read of the connection begins and ends (under
            // read_lock): a store on each side, nothing on a frame the
            // buffer holds already. The keep-alive takes the read pending
            // at a ping and judges the peer silent only when that same read
            // is still pending one interval later
            SGCL_INLINE_HOT void read_begins() noexcept {
                read_pending.store(++read_seq, std::memory_order_relaxed);
            }

            SGCL_INLINE_HOT void read_ends() noexcept {
                read_pending.store(0, std::memory_order_relaxed);
            }

            // The connection closed, once; what waits on `done` woken
            void close_tcp() noexcept {
                if (!tcp_closed.exchange(true)) {
                    (void)c.close();
                    async::detail::QuietWakes quiet;   // noexcept: the waiters woken quietly (DESIGN 1130)
                    done->close();
                }
            }

            void fail(const io::error& e) noexcept {
                {
                    std::lock_guard g(end_lock);
                    if (!failure) {
                        failure = e;
                    }
                }
                close_tcp();
            }

            io::error ended() noexcept {
                std::lock_guard g(end_lock);
                if (failure) {
                    return *failure;
                }
                return io::error(io::errc::closed, "websocket", "connection");
            }
        };

        // A test hook of the keep-alive's ping (DESIGN 1246, round 4): a
        // call in ws_ping between the ping's write and the stores of its
        // marks, where a fast peer's pong may be read
        SGCL_API extern constinit std::atomic<void (*)(const WsImpl&)> ws_ping_written_test_hook;
    }
}
