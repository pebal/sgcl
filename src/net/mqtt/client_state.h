//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/mqtt/client.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/promise.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/map.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/error.h>
#include <sgcl/net/mqtt/types.h>

#include <sgcl/net/mqtt/client.h>
#include <sgcl/async/mutex.h>
#include <sgcl/async/semaphore.h>
#include <src/core/detail/counted_memory.h>
#include <src/net/mqtt/detail/codec.h>
#include <src/net/mqtt/detail/link.h>
#include <atomic>
#include <map>
#include <mutex>
#include <set>
#include <string>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace sgcl::inline v1::net::mqtt {
    namespace detail {
        // What came for an operation waiting on a packet identifier, or
        // the connection's end
        struct MqttAck {
            uint8_t type = 0;
            uint8_t reason = 0;
            std::vector<uint8_t> reasons;
            std::string reason_string;
            optional<io::error> error;
        };

        // The permits of QoS 1 and 2 publications in flight
        struct MqttPermits {
            async::semaphore sem;

            explicit MqttPermits(size_t n)
            : sem(n) {
            }
        };

        SGCL_API time_point mqtt_deadline(const MqttClientState& s) noexcept;

        // Writes packets whole, in turn with every other writer of the session;
        // no bytes (mqtt_encode refused a field too long) is packet_too_large
        SGCL_API async::task<expected<void, io::error>> mqtt_send(tracked_ptr<MqttClientState> s, std::string data) noexcept;

        // A PUBLISH written: its topic alias decided under the write lock,
        // so that the packet that sets an alias goes out before any that
        // uses it; a packet past the broker's maximum size refused
        SGCL_API async::task<expected<void, io::error>> mqtt_send_publish(tracked_ptr<MqttClientState> s, MqttPacket p) noexcept;

        // The session's end: every waiter told, the stream of messages closed
        SGCL_API void mqtt_end(MqttClientState& s, io::error e);

        SGCL_API async::task<expected<void, io::error>> mqtt_ack(tracked_ptr<MqttClientState> s, uint8_t type, uint16_t id) noexcept;

        // The reader: packets taken off the link and dispatched until the end.
        // The packets of one read are taken from an offset into the buffer,
        // which is cut once before the next read (a cut per packet moved the
        // rest of the buffer each time: quadratic in the packets of a read)
        SGCL_API async::task<> mqtt_read_loop(tracked_ptr<MqttClientState> s, sgcl::detail::CountedString buf) noexcept;

        // PINGREQ when the session has been quiet for most of its keep alive
        SGCL_API async::task<> mqtt_keep_alive(tracked_ptr<MqttClientState> s) noexcept;

        // A packet identifier free now, and a promise waiting on it
        SGCL_API uint16_t mqtt_register(MqttClientState& s, const async::promise<MqttAck>& p);

        // An identifier let go of by the call that registered it: its packet
        // not sent (an error that leaves the session up: packet_too_large),
        // or kept by the reader for a PUBREC the call did not wait for
        SGCL_API void mqtt_unregister(MqttClientState& s, uint16_t id);

        // The acknowledgement of an identifier, or the end, or the timeout
        SGCL_API async::task<MqttAck> mqtt_wait(tracked_ptr<MqttClientState> s, async::promise<MqttAck> p, uint16_t id) noexcept;
    }
}

namespace sgcl::inline v1::net::mqtt {
    namespace detail {
        struct MqttClientState {
            tracked_ptr<MqttLink> link;
            async::mutex write_lock;
            std::mutex lock;   // what follows, never held across a wait
            map<uint16_t, async::promise<MqttAck>> pending;
            uint16_t next_id = 0;
            // plain: packet ids in flight, at most the client's receive maximum (DESIGN 886)
            std::set<uint16_t> qos2_in;                     // PUBREC sent, PUBREL awaited
            // plain: the broker's topic aliases, at most the client's topic_alias_maximum (DESIGN 886)
            std::map<uint16_t, std::string> aliases_in;     // the broker's topic aliases
            // plain: our topic aliases, at most the broker's topic alias maximum (alias_max_out) (DESIGN 886)
            std::map<std::string, uint16_t> aliases_out;    // ours
            optional<io::error> end;
            async::channel<message> incoming;
            async::channel<bool> stopped;                   // closed at the end: the keep-alive's wake
            std::atomic<bool> closed = {false};
            std::atomic<int64_t> last_sent = {0};           // the clock's nanoseconds
            uint8_t level = 5;
            duration timeout = 30 * second;
            duration keep_alive = 60 * second;
            uint16_t alias_max_in = 0;                      // what we let the broker use
            uint16_t alias_max_out = 0;                     // what the broker lets us use
            bool use_aliases = true;
            uint16_t server_receive_max = 65535;
            uint8_t server_max_qos = 2;
            bool server_retain = true;
            uint32_t server_max_packet = 0;
            uint32_t max_packet = 0;                        // ours
            string client_id;
            bool session_present = false;
            tracked_ptr<MqttPermits> inflight;              // made with the broker's receive maximum (at most 1024)

            explicit MqttClientState(size_t queue)
            : incoming(queue ? queue : 1) {
            }
        };
    }
}
