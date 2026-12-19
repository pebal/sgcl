//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/nats/client.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/promise.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/map.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/nats/types.h>
#include <src/core/detail/counted_memory.h>

#include <sgcl/net/nats/client.h>
#include <atomic>
#include <mutex>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>

namespace sgcl::inline v1::net::nats {
    namespace detail {
        struct NatsSubState {
            int64_t sid = 0;
            string subject;
            string queue;
            async::channel<message> incoming;
            uint64_t delivered = 0;
            uint64_t max = 0;                        // unsubscribed after this many; 0: no limit
            std::atomic<uint64_t> dropped = {0};     // messages past the queue's limit
            optional<io::error> end;

            explicit NatsSubState(size_t queue)
            : incoming(queue ? queue : 1) {
            }
        };
    }
}
namespace sgcl::inline v1::net::nats {
    namespace detail {
        // A request waiting for its reply (moved here from
        // sgcl/net/nats/client.h, which declares it alone: nothing public
        // reads it; DESIGN 1427). Its deadline, when the request has a
        // timeout, is looked after by the client's watch
        // (nats_request_watch) in place of a timer of its own. Taken off
        // the client by whoever settles it, under the client's lock: the
        // reader at the reply, the watch past the deadline (timed_out set
        // before the promise), the client's end
        struct NatsRequest {
            async::promise<bool> done;               // true: the reply came; false: timed out or the client ended
            message reply;
            string token;                            // its key in NatsState::requests, the reply subject's last token
            uint64_t number = 0;                     // the token's number
            std::atomic<time_point::rep> deadline = {0};   // the clock's count (sgcl::clock) when it times out; 0 none (yet): stored by its task, read by the watch
            bool timed_out = false;                  // set by the watch under the lock, read after done
        };
    }
}
namespace sgcl::inline v1::net::nats {
    namespace detail {
        struct NatsState {
            net::connection conn;
            tracked_ptr<NatsBlock> block = make_tracked<NatsBlock>();
            std::mutex lock;
            map<int64_t, tracked_ptr<NatsSubState>> subs;
            int64_t next_sid = 0;
            string inbox;                            // "_INBOX.<random>.": the requests' replies under it
            int64_t inbox_sid = 0;
            async::promise<bool> inbox_sent;         // the inbox's SUB written (queued): no request's PUB before it
            map<string, tracked_ptr<NatsRequest>> requests;
            uint64_t next_token = 0;
            // The request watch (nats_request_watch): it looks over the
            // requests (NatsRequest::deadline) and sleeps until the earliest
            // deadline it saw, watch_next (0: none, or a look in progress:
            // every request rings). A request stores its deadline and then
            // reads watch_next, both seq_cst against the watch's stores of
            // it around its look, and rings when its deadline comes before
            // it: no lock and no allocation a request (a sorted set under a
            // lock of its own took a fifth more of the process's CPU with
            // 64 tasks on one client, DESIGN 1427)
            std::atomic<time_point::rep> watch_next = {0};
            async::channel<bool> watch_bell{1};
            vector<tracked_ptr<async::promise<bool>>> pongs;   // the PINGs waiting, in their order
            int pings_out = 0;
            optional<io::error> end;
            std::atomic<bool> closed = {false};
            size_t max_payload = 1 << 20;
            bool headers = false;
            string server_id;
            string server;
            duration timeout = std::chrono::seconds(30);
            duration ping_interval = std::chrono::minutes(2);
            int max_pings_out = 2;
            size_t queue = 65536;
            async::channel<bool> stopped{1};
            // what is written: appended here in the order of the calls, written by the flusher
            // What waits for the flusher, at most NatsOutboxLimit (4 MiB) and
            // one write before a write waits for room: counted (DESIGN 1413),
            // swapped with the flusher's own block, both given back at the
            // connection's end (nats_end, the flusher's end), never left to
            // the sweep (NatsDroppedPlain.ClientsLetGoOfWithAFullOutboxLeaveNoPlainMemory)
            sgcl::detail::CountedString outbox;
            bool flushing = false;                   // the flusher was rung and has not emptied the outbox yet
            async::channel<bool> doorbell{1};
            vector<tracked_ptr<async::promise<bool>>> room;   // writers waiting while the outbox is past its limit
            std::mutex flush_lock;                   // a PING's promise and the PING in the same order
        };

        // The reader: the server's units off the connection (nats_parse).
        // `buf` is what the handshake read past its last line, then the
        // units gathered across reads: the server's bytes (a line and a
        // payload under NatsStreamFrom, a large payload going into its own
        // string), counted (RULES 3.6 e: the frame's memory; DESIGN 1433),
        // declared here, not in sgcl/net/nats/client.h, which cannot name a
        // counted type
        SGCL_API async::task<> nats_read_loop(tracked_ptr<NatsState> s, sgcl::detail::CountedString buf) noexcept;

        // A line of the handshake read whole into `buf` (the server's bytes,
        // at most 64 KiB, counted as the reader's)
        SGCL_API async::task<expected<std::string, io::error>> nats_handshake_line(net::connection& c, sgcl::detail::CountedString& buf) noexcept;
    }
}
