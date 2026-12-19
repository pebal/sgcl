//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/amqp/client.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/promise.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/ingress_string.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/map.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/amqp/types.h>
#include <sgcl/net/connection.h>
#include <src/core/detail/counted_memory.h>

#include <sgcl/net/amqp/client.h>
#include <sgcl/async/mutex.h>
#include <atomic>
#include <mutex>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>

namespace sgcl::inline v1::net::amqp {
    namespace detail {
        struct AmqpConsumerState {
            async::channel<amqp::delivery> incoming;
            string tag;
            optional<io::error> end;                 // why the deliveries ended: a cancel, the channel's end

            explicit AmqpConsumerState(size_t queue)
            : incoming(queue ? queue : 1) {
            }
        };

        // A synchronous method waited for: the replies it takes, what came
        // (moved here from sgcl/net/amqp/client.h, which declares it alone:
        // nothing public reads it; DESIGN 1413)
        struct AmqpRpc {
            uint32_t want = 0;                       // the reply's method
            uint32_t also = 0;                       // a second reply it may be (get-empty beside get-ok)
            uint32_t got = 0;
            // when it times out, the clock's count (sgcl::clock): the options'
            // timeout after the method was written; 0 none. Stored once the
            // write is done, read by the connection's watch (amqp_rpc_watch)
            std::atomic<time_point::rep> deadline = {0};
            // The reply's arguments, one method frame's (at most frame_max,
            // 128 KB by default), stored by the reader as the reply comes:
            // counted (DESIGN 1413). The record is the waiting call's alone
            // (the channel lets go of it as the reply comes, the client's
            // end before one came, when it holds none); the calls that read
            // the arguments give them back once read (_co_count,
            // _co_declare_queue), _co_void at once; the others' (consume,
            // get, a channel's open and close, a few bytes) go with the
            // record the call lets go of as it returns, counted
            sgcl::detail::CountedString args;
            amqp::delivery content;                  // get-ok's message
            async::promise<bool> done;               // true: the reply came; false: the channel or the connection ended
            tracked_ptr<AmqpConsumerState> consumer;   // consume: registered by the reader at consume-ok
        };

        // A confirmed publication waited for (publisher confirms): its
        // broker's word, and its deadline, which the connection's watch
        // (amqp_rpc_watch) looks after in place of a timer of its own
        // (DESIGN 1427). Taken off the channel's unconfirmed publications by
        // whoever settles it, under the channel's lock: the reader at the
        // broker's ack or nack, the watch past the deadline (timed_out set
        // before the promise), the channel's end
        struct AmqpConfirm {
            async::promise<bool> done;               // true: acked; false: nacked, timed out or the channel ended
            // when it times out, the clock's count (sgcl::clock): the options'
            // timeout after the publication was written; 0 none yet. Stored
            // once the write is done, read by the watch
            std::atomic<time_point::rep> deadline = {0};
            bool timed_out = false;                  // set by the watch under the channel's lock, read after done
        };
    }
}
namespace sgcl::inline v1::net::amqp {
    namespace detail {
        struct AmqpChannelState {
            uint16_t id = 0;
            tracked_ptr<AmqpConnState> conn;
            async::mutex rpc_lock;                   // one synchronous method at a time (0-9-1 §2.3.5.1)
            std::mutex lock;
            tracked_ptr<AmqpRpc> rpc;
            optional<io::error> end;
            // a synchronous method timed out: channel.close sent, every frame
            // but close and close-ok dropped until close-ok (0-9-1 channel.close),
            // then the channel erased by the reader
            std::atomic<bool> closing = {false};
            map<string, tracked_ptr<AmqpConsumerState>> consumers;
            // the content being read after deliver, get-ok or return
            int content = 0;                         // 0 none, 1 deliver, 2 get-ok, 3 return
            amqp::delivery current;
            amqp::returned current_return;
            uint64_t body_size = 0;
            // a body of many frames, made in the delivery's own string as
            // they come (its room grown with what arrived, never past the
            // declared size; nothing kept on the channel after: DESIGN 561)
            sgcl::detail::IngressString body;
            // publisher confirms
            bool confirms = false;
            uint64_t next_seq = 1;
            map<uint64_t, tracked_ptr<AmqpConfirm>> unconfirmed;
            // no publication below it waits for its confirm: the watch's
            // look starts here (each number passed once, as the
            // publications are settled), the oldest's deadline the earliest
            uint64_t unconfirmed_low = 1;
            async::channel<amqp::returned> returns{1024};
            size_t queue = 1000;
        };
    }
}
namespace sgcl::inline v1::net::amqp {
    namespace detail {
        struct AmqpConnState {
            net::connection conn;
            tracked_ptr<AmqpBlock> block = make_tracked<AmqpBlock>();
            std::mutex lock;
            map<uint16_t, tracked_ptr<AmqpChannelState>> channels;
            uint16_t next_channel = 0;
            uint16_t channel_max = 2047;
            uint32_t frame_max = 131072;
            uint16_t heartbeat = 0;
            optional<io::error> end;
            std::atomic<bool> closed = {false};
            std::atomic<bool> blocked = {false};
            std::atomic<bool> wrote = {false};       // something written since the heartbeat last looked
            tracked_ptr<AmqpRpc> close_rpc;          // our connection.close waiting for close-ok
            async::channel<bool> stopped{1};         // closed at the end: the heartbeat's wake, the watch's
            // the watch of the methods' deadlines (amqp_rpc_watch): idle when
            // its last look found no method waiting, then rung by the next
            // method that stores its deadline (both sides seq_cst: a method
            // either is seen by the look or sees the watch idle)
            std::atomic<bool> watch_idle = {false};
            async::channel<bool> watch_bell{1};
            // the watch's looks (amqp_rpc_look) and the channels they went
            // through, counted for the tests under `lock`, which the look
            // holds anyway: a test reads its own connection's count (DESIGN
            // 1082 C, O1; 1085 D3: a count of the process mixed in every
            // other connection's watch)
            uint64_t looks = 0;
            uint64_t look_channels = 0;
            string server;
            duration timeout = std::chrono::seconds(30);
            size_t queue = 1000;
            uint64_t max_body = uint64_t(128) << 20;   // options::max_body, 0 read as the 4 GB a string holds
            // what is written: appended in the order of the calls, written by the flusher (amqp_send)
            // What waits for the flusher, at most AmqpOutboxLimit (4 MiB)
            // and one write before a write waits for room: counted (DESIGN
            // 1413), swapped with the flusher's own block, both given back at
            // the connection's end (amqp_end, the flusher's end), never left
            // to the sweep (AmqpDroppedPlain.ClientsLetGoOfWithAFullOutboxLeaveNoPlainMemory)
            sgcl::detail::CountedString outbox;
            bool flushing = false;
            async::channel<bool> doorbell{1};
            vector<tracked_ptr<async::promise<bool>>> room;
        };

        // The reader: frames off the connection, each method given to its
        // channel; the end of the connection when the broker closes it, a
        // frame breaks the protocol or two heartbeats are missed. `buf` is
        // what the handshake read past its last frame, then the frames
        // gathered across reads: the server's bytes (one frame, at most
        // frame_max, and the start of the next), counted (RULES 3.6 e: the
        // frame's memory; DESIGN 1433), declared here, not in
        // sgcl/net/amqp/client.h, which cannot name a counted type
        SGCL_API async::task<> amqp_read_loop(tracked_ptr<AmqpConnState> s, sgcl::detail::CountedString buf) noexcept;

        // One frame of the handshake read whole into `buf` (the server's
        // bytes, counted as the reader's): its type and payload
        SGCL_API async::task<expected<std::string, io::error>> amqp_handshake_frame(net::connection& c, sgcl::detail::CountedString& buf, uint8_t& type) noexcept;

        // A method of the handshake on channel 0: its arguments
        SGCL_API async::task<expected<std::string, io::error>> amqp_handshake_method(net::connection& c, sgcl::detail::CountedString& buf, uint32_t want) noexcept;
    }
}
