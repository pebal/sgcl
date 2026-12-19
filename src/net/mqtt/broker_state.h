//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/mqtt/broker.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/function.h>
#include <sgcl/core/map.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/mqtt/types.h>

#include <sgcl/net/mqtt/broker.h>
#include <sgcl/async/mutex.h>
#include <src/core/detail/counted_memory.h>
#include <src/net/mqtt/detail/link.h>
#include <src/net/detail/place_table.h>
#include <sgcl/net/ip.h>
#include <sgcl/async/wait_group.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <atomic>
#include <functional>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::net::mqtt {
    namespace detail {
        struct BrokerConn;

        struct BrokerSettings {
            function<bool(const string&, const string&, string_view)> authenticate;
            function<bool(const string&, const string&, const string&, bool)> authorize;
            uint8_t maximum_qos = 2;
            bool retain_available = true;
            uint32_t maximum_packet_size = 1 << 20;
            uint16_t receive_maximum = 1024;
            uint16_t topic_alias_maximum = 64;
            uint32_t max_session_expiry = 86400;
            uint16_t max_keep_alive = 0;
            size_t max_queued = 1000;
            size_t max_queued_bytes = size_t(16) << 20;
            size_t max_sessions = 10000;
            size_t max_retained = 10000;
            size_t max_retained_bytes = size_t(64) << 20;
            size_t max_subscriptions = 1000;
            size_t max_connections = 10000;
            size_t max_connections_per_address = 0;   // zero: none
            size_t retained_share = SIZE_MAX;         // a user's retained messages (max_retained_per_client, with authenticate alone); SIZE_MAX: none
            size_t retained_bytes_share = SIZE_MAX;   // and their bytes: max_retained_bytes x the share / max_retained (broker_part)
            size_t session_share = SIZE_MAX;          // a user's sessions (max_sessions_per_client, with authenticate alone); SIZE_MAX: none
            size_t retained_address_share = SIZE_MAX;         // an address's retained messages (max_retained_per_address, DESIGN 1314); SIZE_MAX: none
            size_t retained_bytes_address_share = SIZE_MAX;   // and their bytes, as retained_bytes_share
            size_t session_address_share = SIZE_MAX;          // an address's sessions (max_sessions_per_address); SIZE_MAX: none
            duration connect_timeout = 10 * second;
            function<void(const string&)> on_error;
            bool allow_anonymous = false;   // without authenticate: false refuses every CONNECT (0x87, 3.1.1's 5)

            SGCL_API void report(const string& what) const;
        };

        // A subscription a session holds
        struct BrokerSub {
            std::string filter;   // as given, "$share/g/a/+" included
            std::string match;    // what topics are matched against: the filter without its share
            std::string group;    // the share's group; "" for none
            uint8_t qos = 0;
            bool no_local = false;
            bool retain_as_published = false;
            uint32_t id = 0;
        };

        struct BrokerQueued {
            message msg;
            time_point at;
            size_t size = 0;   // broker_size(msg), counted in the session's held_bytes
        };

        // x × n / d, rounded down, for n < d (a share of a bound: a client's
        // bytes of the retained messages, max_retained_bytes × the share /
        // max_retained), with no overflow
        SGCL_API size_t broker_part(size_t x, size_t n, size_t d) noexcept;

        // What a message takes of a session's or the retained messages'
        // budget: its topic, payload and properties, and a little for the
        // entry itself
        SGCL_API size_t broker_size(const message& m) noexcept;

        // The keys of a client's rows in BrokerImpl::clients (DESIGN 1248,
        // 1314): its authenticated user's ("u:", the name as sent, a name
        // past 64 bytes as its SHA-256) and its peer address's ("a:" and the
        // address's sixteen bytes, a scoped one's zone after them), each
        // made only where a share counts by it, empty otherwise. Two tags,
        // one table: a user's and an address's keys never meet, and what a
        // session or a retained message keeps is two string words that share
        // the rows' keys (fewer bytes a client than a table by ip_address,
        // whose key every session would keep as a value of 32 bytes)
        struct BrokerKeys {
            string user;
            string address;
        };

        // A retained message, with when it came: its expiry counts from then
        // (MQTT 5 §3.3.2.3.3), not from each subscribe
        struct BrokerRetained {
            message msg;
            time_point at;
            size_t size = 0;
            BrokerKeys client;   // whose shares it counts in: its rows' keys in BrokerImpl::clients, shared (clients_take); empty: none
        };

        // What one client holds of the stores its requests fill (DESIGN
        // 1248): a row while it holds anything, dropped at zero
        struct BrokerClient {
            size_t sessions = 0;         // the sessions it made, offline ones included (max_sessions_per_client)
            size_t retained = 0;         // its retained messages (max_retained_per_client)
            size_t retained_bytes = 0;   // their broker_size
        };

        SGCL_INLINE_HOT bool broker_expired(const message& m, time_point at, time_point now) noexcept {
            return m.expiry > duration::zero() && duration(now - at) >= m.expiry;
        }

        // A shared subscription's group and filter: whose turn is next, and
        // how many subscriptions of the sessions are its members (the entry
        // goes with the last of them)
        struct BrokerShare {
            size_t next = 0;
            size_t members = 0;
        };

        // A session (MQTT 5 §4.1): its subscriptions, what waits to go to its
        // client, what is in flight both ways; online while it has a connection
        struct BrokerSession {
            std::string client_id;   // plain: a name of the session (the client id, a UTF-8 string of the protocol) (DESIGN 886)
            std::string user;   // plain: a name of the session (the user) (DESIGN 886)
            std::mutex lock;
            std::vector<BrokerSub> subs;   // plain: the session's subscriptions, at most max_subscriptions (1000 by default) (DESIGN 886)
            // plain: the session's subscriptions' places, at most max_subscriptions (1000 by default) (DESIGN 886)
            std::unordered_map<std::string, size_t, sgcl::detail::KeyedHash, std::equal_to<>> sub_at;   // a filter's place in subs (broker_sub_add, broker_sub_erase); the peer's filters: keyed
            vector<BrokerQueued> queue;   // not sent yet, from head on
            size_t head = 0;
            size_t held_bytes = 0;        // broker_size of what is queued from head on and in flight (max_queued_bytes)
            map<uint16_t, BrokerQueued> inflight;   // sent at QoS 1 or 2, PUBACK or PUBREC awaited; with its arrival (expiry) and size
            // plain: packet ids in flight, at most 65535 (DESIGN 886)
            std::set<uint16_t> released;       // PUBREL sent, PUBCOMP awaited
            // plain: packet ids in flight, at most receive_maximum (1024 by default) (DESIGN 886)
            std::set<uint16_t> qos2_in;        // PUBREC sent, PUBREL awaited
            uint16_t next_id = 0;
            tracked_ptr<BrokerConn> conn;
            BrokerKeys client;                 // whose shares it counts in while it is the broker's: its rows' keys in BrokerImpl::clients, shared (clients_take; the client of the connection that made it); empty: none
            uint64_t generation = 0;           // which connection the session is in (the delayed will's and the expiry's check)
            uint32_t expiry = 0;               // seconds kept after the connection ends
            bool gone = false;                 // removed from the broker
            uint8_t level = 5;
            uint16_t receive_max = 65535;      // what its client takes in flight
            uint32_t max_packet = 0;           // its client's largest packet; 0: none
            optional<message> will;
            uint32_t will_delay = 0;

            size_t queued() const noexcept {
                return queue.size() - head;
            }
        };

        struct BrokerConn {
            enum : int { active = 0, idle = 1, closed = 2 };
            tracked_ptr<MqttLink> link;
            async::mutex write_lock;
            async::channel<bool> wake;      // the writer's: something to send
            std::atomic<int> state = {active};
            std::atomic<bool> ended = {false};
            tracked_ptr<BrokerConn> prev;
            tracked_ptr<BrokerConn> next;
            uint8_t level = 5;

            SGCL_API explicit BrokerConn(tracked_ptr<MqttLink> l) noexcept;
        };

        // Bytes written under the connection's write lock; the plain form
        // copies its bytes into the counted one before the task starts
        // (DESIGN 1429)
        SGCL_API async::task<expected<void, io::error>> broker_write(tracked_ptr<BrokerConn> c, sgcl::detail::CountedString data) noexcept;
        SGCL_API async::task<expected<void, io::error>> broker_write(tracked_ptr<BrokerConn> c, const std::string& data) noexcept;

        // A message put in a session's queue (its connection's writer woken),
        // `at` when it came (a retained message's arrival, for its expiry;
        // now when none). Past max_queued messages or max_queued_bytes
        // (what waits and what is in flight) the oldest QoS 0 messages
        // make room; when they cannot, the new one is dropped
        SGCL_API void broker_enqueue(BrokerSession& s, message m, const BrokerSettings& cfg, time_point at = time_point());

        // A subscription added to a session, and one taken out of it (the
        // last put in its place): its filter found by the index, not by a
        // walk of the session's subscriptions. Under the session's lock
        SGCL_API void broker_sub_add(BrokerSession& s, BrokerSub sub);

        SGCL_API void broker_sub_erase(BrokerSession& s, size_t i);

        // The subscriptions of shares a session lets go of (its removal):
        // each group's count down, its entry gone with its last member.
        // Under the broker's lock
        SGCL_API void broker_unshare(BrokerImpl& b, const BrokerSub& sub);

        SGCL_API void broker_unshare(BrokerImpl& b, const std::vector<BrokerSub>& subs);

        // A session that ended (its expiry, or none) taken out of the broker:
        // unless a connection took it back meanwhile (its generation moved
        // on), checked under both locks, so that a CONNECT never resumes a
        // session as it is removed; and only while the broker's entry of
        // its id is still this session (not one that replaced it)
        SGCL_API void broker_remove(BrokerImpl& b, const tracked_ptr<BrokerSession>& s, uint64_t generation);

        // The retained messages that expired, dropped; none looked for
        // before the earliest of them can expire (a quota met by messages
        // that do not expire is not walked at every publication). Under
        // the broker's lock
        SGCL_API void broker_drop_expired(BrokerImpl& b, time_point now);

        // A retained message kept (an empty payload deletes the topic's),
        // counted in its client's shares (`client`, broker_keys; an empty
        // key: none); false when it would pass max_retained,
        // max_retained_bytes or either share of them, after the expired
        // ones are dropped (§3.3.1.3: the server may refuse it, 0x97 quota
        // exceeded)
        SGCL_API bool broker_retain(BrokerImpl& b, const BrokerSettings& cfg, const message& m, const BrokerKeys& client);

        // Whose shares a connection's sessions and retained messages count
        // in (DESIGN 1248, 1314): its user's key where a share by user is
        // set (authenticate set: net::detail::client_key("u:", user)), its
        // address's where a share by address is ("a:" and the bytes of the
        // address as broker_admit reads it, an IPv4-mapped one as its IPv4
        // address; none for a peer without an IP address, a Unix socket's)
        SGCL_API BrokerKeys broker_keys(const BrokerSettings& cfg, const endpoint& remote, const std::string& user);

        // A message from a client (or the broker) to every session that
        // subscribed to its topic; a shared subscription's group gets it
        // once, in turn (§4.8.2). A retained message past the broker's
        // quota of them is not kept: when its sender can be told
        // (`refusable`: an MQTT 5 PUBACK or PUBREC, broker::publish), it is
        // refused, false, nothing routed; when it cannot (QoS 0, 3.1.1, a
        // will), it goes to the subscribers there are now, as published, and
        // is not kept. A retained message counts in `client`'s shares
        SGCL_API bool broker_route(BrokerImpl& b, const BrokerSettings& cfg, const message& m, std::string_view sender, const BrokerKeys& client, bool refusable = true);

        // The PUBLISH of a message to a session: an identifier for QoS 1 and
        // 2, the message kept in flight; "" when it expired or is past the
        // client's maximum packet size. A message sent before and resent
        // (`dup`: its delivery begun, §4.4) goes again even when it expired,
        // with an expiry of a second (§3.3.2.3.3 deletes only a copy whose
        // delivery has not begun; its client may hold its identifier)
        SGCL_API std::string broker_publish_bytes(BrokerSession& s, BrokerQueued& q, bool dup, uint16_t id);

        // The writer of a connection: what is in flight sent again (after a
        // reconnect), then the queue, as many in flight as the client takes
        SGCL_API async::task<> broker_writer(tracked_ptr<BrokerConn> c, tracked_ptr<BrokerSession> s, bool resume) noexcept;

        SGCL_API async::task<> broker_delayed_will(tracked_ptr<BrokerImpl> b, tracked_ptr<BrokerSettings> cfg, tracked_ptr<BrokerSession> s, uint64_t generation, message will,
                                                 duration delay, BrokerKeys client) noexcept;

        SGCL_API async::task<> broker_expire(tracked_ptr<BrokerImpl> b, tracked_ptr<BrokerSession> s, uint64_t generation, duration after) noexcept;

        // The places of a connection taken at its accept, before anything
        // is read or made for it: its slot of max_connections, then its
        // address's place (max_connections_per_address, DESIGN 1102; peer
        // set when it takes one); false, nothing taken, past either
        SGCL_API bool broker_admit(BrokerImpl& b, const BrokerSettings& cfg, const endpoint& remote, ip_address& peer);

        // The places broker_admit gave given back
        SGCL_API void broker_leave(BrokerImpl& b, const ip_address& peer) noexcept;

        // One linked connection: CONNECT and CONNACK, then the packets of
        // the session until DISCONNECT or the end
        SGCL_API async::task<> broker_session(tracked_ptr<BrokerImpl> b, tracked_ptr<BrokerSettings> cfg, tracked_ptr<BrokerConn> c, tracked_ptr<MqttLink> link) noexcept;

        // One connection served with the places broker_admit took for it
        // (peer: its address's, none when it holds none), given back
        // however it ends (broker.cpp)
        SGCL_API async::task<> broker_serve(tracked_ptr<BrokerImpl> b, tracked_ptr<BrokerSettings> cfg, tracked_ptr<MqttLink> link, ip_address peer) noexcept;
    }
}

namespace sgcl::inline v1::net::mqtt {
    namespace detail {
        // Called by broker::close() after it has collected the connections,
        // and by a connection's task just before it links itself into the
        // list, when set: a test's way to hold a connection accepted before
        // close() until close() has collected the list
        SGCL_API extern constinit std::atomic<void (*)()> broker_close_test_hook;
        SGCL_API extern constinit std::atomic<void (*)()> broker_link_test_hook;

        struct BrokerImpl {
            std::mutex lock;
            map<string, tracked_ptr<BrokerSession>> sessions;
            map<string, BrokerRetained> retained;
            size_t retained_bytes = 0;                  // broker_size of the retained messages (max_retained_bytes)
            time_point retained_next_expiry = time_point::max();   // no retained message expires before it: none looked for sooner
            // The shared subscriptions' groups, one entry a group and filter
            // the sessions hold, at most max_subscriptions a session where
            // it is set: managed, as the sessions' map beside it (review D7:
            // plain, it grew with the peers' subscriptions uncounted by the
            // collector's trigger)
            map<string, BrokerShare, std::hash<string>, std::equal_to<>> shares;   // by a share's group and filter, "group\nfilter", looked up by a view (re-review R1)
            tracked_ptr<BrokerConn> connections;
            vector<net::listener> listeners;
            async::detail::WaitGroupState running;
            std::atomic<size_t> active = {0};
            std::atomic<bool> shutting_down = {false};
            std::atomic<bool> closed = {false};
            // The places of each peer address (max_connections_per_address,
            // DESIGN 1102; the mail servers' table of DESIGN 1044), under
            // lock: a row per address with a connection linked and counted,
            // dropped with its last connection; at most the connections
            // counted (max_connections rows: a connection either check
            // refuses takes no row), nothing of a peer that left
            net::detail::PlaceTable<ip_address> addresses;   // plain: a row lives while its address holds a connection, freed with the last, never left to the sweep (PlaceTable)
            // What each client holds of the sessions and the retained
            // messages (DESIGN 1248), under lock: a row while it holds
            // anything, dropped at zero, so at most a row a session or a
            // retained message; ordered by the client's key (a key from the
            // peers: never hashed; a user's at most 67 bytes, an address's
            // 18, BrokerKeys), which the sessions and retained messages
            // share: a user's row about 140 B (the node 56, the key at most
            // 84), an address's 92 (the test MqttClientShares.AClientsRowMemory)
            sorted_map<string, BrokerClient> clients;

            // The share of `client` (non-empty) changed by what it takes and
            // gives back; its row made at its first and dropped at zero.
            // Under lock. The taker keeps the row's key it returns (the
            // same string, one a client however many sessions and retained
            // messages refer to it: review D2), never a key of its own
            string client_take(const string& client, const BrokerClient& what) {
                auto it = clients.try_emplace(client).first;
                it->second.sessions += what.sessions;
                it->second.retained += what.retained;
                it->second.retained_bytes += what.retained_bytes;
                return it->first;
            }

            void client_give(const string& client, const BrokerClient& what) noexcept {
                auto it = clients.find(client);
                if (it == clients.end()) {
                    return;
                }
                it->second.sessions -= what.sessions;
                it->second.retained -= what.retained;
                it->second.retained_bytes -= what.retained_bytes;
                if (it->second.sessions == 0 && it->second.retained == 0 && it->second.retained_bytes == 0) {
                    clients.erase(it);
                }
            }

            // What `client` holds; zero for none
            BrokerClient client_held(const string& client) const noexcept {
                auto it = clients.find(client);
                return it != clients.end() ? it->second : BrokerClient();
            }

            // Each non-empty key's share taken, the rows' keys returned (a
            // key empty where none was taken). Under lock
            BrokerKeys clients_take(const string& user, const string& address, const BrokerClient& what) {
                BrokerKeys kept;
                if (!user.empty()) {
                    kept.user = client_take(user, what);
                }
                if (!address.empty()) {
                    kept.address = client_take(address, what);
                }
                return kept;
            }

            void clients_give(const BrokerKeys& k, const BrokerClient& what) noexcept {
                if (!k.user.empty()) {
                    client_give(k.user, what);
                }
                if (!k.address.empty()) {
                    client_give(k.address, what);
                }
            }

            // A place of the address's: false, nothing taken, when it holds
            // cap places already (a cap of zero: no limit)
            bool enter_address(const ip_address& a, size_t cap) {
                std::lock_guard<std::mutex> g(lock);
                return addresses.enter(a, cap);
            }

            void leave_address(const ip_address& a) noexcept {
                std::lock_guard<std::mutex> g(lock);
                addresses.leave(a);
            }

            // Linked unless close() or shutdown() has begun: false then, and
            // the connection is closed without a word. They store
            // shutting_down before they take this lock to collect the list
            // (snapshot), so a connection is either in their collection or
            // refused here; one linked past it got a CONNACK from a closed
            // broker
            [[nodiscard]] bool link(const tracked_ptr<BrokerConn>& n) noexcept {
                std::lock_guard<std::mutex> g(lock);
                if (shutting_down.load()) {
                    return false;
                }
                n->next = connections;
                if (connections) {
                    connections->prev = n;
                }
                connections = n;
                return true;
            }

            void unlink(const tracked_ptr<BrokerConn>& n) noexcept {
                std::lock_guard<std::mutex> g(lock);
                if (n->prev) {
                    n->prev->next = n->next;
                } else if (connections == n) {
                    connections = n->next;
                }
                if (n->next) {
                    n->next->prev = n->prev;
                }
                n->prev = tracked_ptr<BrokerConn>();
                n->next = tracked_ptr<BrokerConn>();
            }

            vector<tracked_ptr<BrokerConn>> snapshot() noexcept {
                std::lock_guard<std::mutex> g(lock);
                vector<tracked_ptr<BrokerConn>> all;
                for (auto n = connections; n; n = n->next) {
                    all.push_back(n);
                }
                return all;
            }

            void close_listeners() {
                vector<net::listener> ls;
                {
                    std::lock_guard<std::mutex> g(lock);
                    ls = listeners;
                }
                for (auto& l : ls) {
                    (void)l.close();
                }
            }
        };
    }
}
