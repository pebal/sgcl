//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/mqtt/broker.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/scheduler.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/error.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/mqtt/broker.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/net/http/websocket.h>
#include <sgcl/async/mutex.h>
#include <sgcl/net/mqtt/types.h>
#include <sgcl/net/socket.h>
#include <sgcl/net/tls.h>
#include <src/core/detail/counted_memory.h>
#include <src/async/wake_walk.h>
#include <src/net/mqtt/detail/codec.h>
#include <src/net/mqtt/detail/link.h>
#include <sgcl/net/mqtt/error.h>
#include <src/net/mqtt/detail/messages.h>
#include <sgcl/async/wait_group.h>
#include <src/net/mqtt/broker_state.h>
#include <src/net/detail/client_key.h>
#include <src/net/detail/payload.h>
#include <src/net/detail/thrown.h>
#include <sgcl/core/detail/connection_buffer.h>

#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace sgcl::inline v1::net::mqtt {
    namespace detail {
        size_t broker_size(const message& m) noexcept {
            size_t n = 64 + m.topic.size() + m.payload.size() + m.content_type.size() + m.response_topic.size() + m.correlation_data.size();
            for (auto& [k, v] : m.user_properties) {
                n += 4 + k.size() + v.size();
            }
            return n;
        }

        // The bytes, a batch of messages up to 256 KiB and one message or a
        // packet the broker answers with, held across the lock's wait and the
        // write, which the peer holds by not reading: counted (RULES 3.6 e,
        // DESIGN 1429)
        async::task<expected<void, io::error>> broker_write(tracked_ptr<BrokerConn> c, sgcl::detail::CountedString data) noexcept {
            if (c->ended.load()) {
                co_return unexpected(io::error(io::errc::closed, "mqtt", string()));
            }
            auto guard = co_await c->write_lock.scoped_lock();
            co_return co_await c->link->send(span<const byte>(reinterpret_cast<const byte*>(data.data()), data.size()));
        }

        async::task<expected<void, io::error>> broker_write(tracked_ptr<BrokerConn> c, const std::string& data) noexcept {
            return broker_write(std::move(c), sgcl::detail::CountedString(data.begin(), data.end()));   // copied before the task starts
        }

        void broker_enqueue(BrokerSession& s, message m, const BrokerSettings& cfg, time_point at) {
            const size_t size = broker_size(m);
            tracked_ptr<BrokerConn> wake;
            {
                std::lock_guard g(s.lock);
                if (s.gone || size > cfg.max_queued_bytes) {
                    return;
                }
                if (s.queued() >= cfg.max_queued || s.held_bytes + size > cfg.max_queued_bytes) {
                    // the expired ones first: never to be sent (the writer passes them over), they make room
                    // before any other is dropped
                    const time_point now = sgcl::clock::now();
                    auto kept = std::remove_if(s.queue.begin() + ptrdiff_t(s.head), s.queue.end(), [&](const BrokerQueued& q) {
                        if (!broker_expired(q.msg, q.at, now)) {
                            return false;
                        }
                        s.held_bytes -= std::min(s.held_bytes, q.size);
                        return true;
                    });
                    s.queue.erase(kept, s.queue.end());
                }
                if (s.queued() >= cfg.max_queued || s.held_bytes + size > cfg.max_queued_bytes) {
                    size_t can = 0;   // what the QoS 0 messages waiting give back
                    bool any = false;
                    for (size_t i = s.head; i < s.queue.size(); ++i) {
                        if (s.queue[i].msg.qos == qos::at_most_once) {
                            can += s.queue[i].size;
                            any = true;
                        }
                    }
                    if (!any || s.held_bytes - can + size > cfg.max_queued_bytes) {
                        return;   // full of QoS 1 and 2: the new one dropped
                    }
                    size_t i = s.head;
                    while (s.queued() >= cfg.max_queued || s.held_bytes + size > cfg.max_queued_bytes) {
                        while (i < s.queue.size() && s.queue[i].msg.qos != qos::at_most_once) {
                            ++i;
                        }
                        if (i == s.queue.size()) {
                            return;   // a queue past a smaller limit of a later serve(): the new one dropped
                        }
                        s.held_bytes -= s.queue[i].size;
                        s.queue.erase(s.queue.begin() + ptrdiff_t(i));
                    }
                }
                s.queue.push_back(BrokerQueued{std::move(m), at == time_point() ? sgcl::clock::now() : at, size});
                s.held_bytes += size;
                if (s.head > 1024 && s.head * 2 > s.queue.size()) {
                    s.queue.erase(s.queue.begin(), s.queue.begin() + ptrdiff_t(s.head));
                    s.head = 0;
                }
                wake = s.conn;
            }
            if (wake) {
                (void)wake->wake.try_send(true);
            }
        }

        void broker_sub_erase(BrokerSession& s, size_t i) {
            s.sub_at.erase(s.subs[i].filter);
            if (i + 1 < s.subs.size()) {
                s.subs[i] = std::move(s.subs.back());
                s.sub_at[s.subs[i].filter] = i;
            }
            s.subs.pop_back();
        }

        void broker_unshare(BrokerImpl& b, const BrokerSub& sub) {
            if (sub.group.empty()) {
                return;
            }
            const std::string key = sub.group + '\n' + sub.match;
            auto it = b.shares.find(std::string_view(key));
            if (it != b.shares.end() && --it->second.members == 0) {
                b.shares.erase(it);
            }
        }

        void broker_unshare(BrokerImpl& b, const std::vector<BrokerSub>& subs) {
            for (auto& sub : subs) {
                broker_unshare(b, sub);
            }
        }

        // A session's place given back, its client's shares of sessions:
        // under the broker's lock, as the session leaves the broker's map
        static void broker_unsession(BrokerImpl& b, BrokerSession& s) noexcept {
            b.clients_give(s.client, BrokerClient{.sessions = 1});
            s.client = BrokerKeys();
        }

        void broker_remove(BrokerImpl& b, const tracked_ptr<BrokerSession>& s, uint64_t generation) {
            std::lock_guard g(b.lock);
            std::lock_guard sg(s->lock);
            if (s->generation != generation || s->conn) {
                return;
            }
            s->gone = true;
            auto it = b.sessions.find(string(s->client_id));
            if (it != b.sessions.end() && it->second == s) {
                broker_unshare(b, s->subs);
                broker_unsession(b, *s);
                b.sessions.erase(it);
            }
        }

        // A retained message's place given back: the store's count of
        // bytes, and its client's share. Under the broker's lock, before the
        // entry is erased or replaced
        static void broker_unretain(BrokerImpl& b, const BrokerRetained& r) noexcept {
            b.retained_bytes -= r.size;
            b.clients_give(r.client, BrokerClient{.retained = 1, .retained_bytes = r.size});
        }

        void broker_drop_expired(BrokerImpl& b, time_point now) {
            if (now < b.retained_next_expiry) {
                return;
            }
            vector<string> gone;
            time_point next = time_point::max();
            for (auto& [t, r] : b.retained) {
                if (broker_expired(r.msg, r.at, now)) {
                    gone.push_back(t);
                } else if (r.msg.expiry > duration::zero()) {
                    next = std::min(next, r.at + r.msg.expiry);
                }
            }
            b.retained_next_expiry = next;
            for (auto& t : gone) {
                auto it = b.retained.find(t);
                broker_unretain(b, it->second);
                b.retained.erase(it);
            }
        }

        BrokerKeys broker_keys(const BrokerSettings& cfg, const endpoint& remote, const std::string& user) {
            BrokerKeys k;
            // the name as the peer sent it, bounded (net::detail::client_key); a
            // share by user is set only with authenticate (broker::_settings)
            if (cfg.session_share != SIZE_MAX || cfg.retained_share != SIZE_MAX) {
                k.user = string(net::detail::client_key("u:", user));
            }
            if (cfg.session_address_share != SIZE_MAX || cfg.retained_address_share != SIZE_MAX) {
                // "a:" and the address's sixteen bytes (an IPv4 address as
                // ::ffff:a.b.c.d), not its text: a key of 18 bytes made at
                // once, no text made on the way; a scoped address's zone after
                // them
                const ip_address a = remote.address().unmap();
                if (a.is_v4() || a.is_v6()) {
                    const auto bytes = a.bytes();
                    char key[2 + 16] = {'a', ':'};   // after unmap an IPv6 address is never an IPv4-mapped one: the bytes tell the kinds apart
                    for (size_t i = 0; i < 16; ++i) {
                        key[2 + i] = char(bytes[i]);
                    }
                    if (a.has_zone()) {
                        k.address = string::concat(std::string_view(key, 18), "%", a.zone());
                    } else {
                        k.address = string(std::string_view(key, 18));
                    }
                }
            }
            return k;
        }

        // Whether a key of `in` is `key` (a user's and an address's keys never meet)
        static bool broker_counts_for(const BrokerKeys& in, const string& key) noexcept {
            return in.user == key || in.address == key;
        }

        bool broker_retain(BrokerImpl& b, const BrokerSettings& cfg, const message& m, const BrokerKeys& client) {
            std::lock_guard g(b.lock);
            auto it = b.retained.find(m.topic);
            if (m.payload.empty()) {
                if (it != b.retained.end()) {
                    broker_unretain(b, it->second);
                    b.retained.erase(it);
                }
                return true;
            }
            const size_t size = broker_size(m);
            const time_point now = sgcl::clock::now();
            // the keys whose shares count it: its user's, its address's
            const string user = cfg.retained_share != SIZE_MAX ? client.user : string();
            const string address = cfg.retained_address_share != SIZE_MAX ? client.address : string();
            auto fits = [&] {
                const bool kept = it != b.retained.end();
                const size_t old = kept ? it->second.size : 0;
                const size_t count = b.retained.size() + (kept ? 0 : 1);
                if (count > cfg.max_retained || b.retained_bytes - old + size > cfg.max_retained_bytes) {
                    return false;
                }
                // each share: a topic its key holds already is replaced in
                // place, its count and bytes moved by the difference
                auto within = [&](const string& key, size_t share, size_t bytes_share) {
                    if (key.empty()) {
                        return true;
                    }
                    const bool own = kept && broker_counts_for(it->second.client, key);
                    const BrokerClient held = b.client_held(key);
                    return held.retained + (own ? 0 : 1) <= share && held.retained_bytes - (own ? old : 0) + size <= bytes_share;
                };
                return within(user, cfg.retained_share, cfg.retained_bytes_share) && within(address, cfg.retained_address_share, cfg.retained_bytes_address_share);
            };
            if (!fits()) {
                broker_drop_expired(b, now);
                it = b.retained.find(m.topic);
                if (!fits()) {
                    return false;
                }
            }
            BrokerRetained kept{m, now, size};
            kept.msg.subscription_ids.clear();
            if (m.expiry > duration::zero()) {
                b.retained_next_expiry = std::min(b.retained_next_expiry, now + m.expiry);
            }
            kept.client = b.clients_take(user, address, BrokerClient{.retained = 1, .retained_bytes = size});
            if (it != b.retained.end()) {
                broker_unretain(b, it->second);
                it->second = std::move(kept);
            } else {
                b.retained.insert({m.topic, std::move(kept)});
            }
            b.retained_bytes += size;
            return true;
        }

        bool broker_route(BrokerImpl& b, const BrokerSettings& cfg, const message& m, std::string_view sender, const BrokerKeys& client, bool refusable) {
            std::string_view topic = m.topic.as_string_view();
            if (m.retain && cfg.retain_available && !broker_retain(b, cfg, m, client) && refusable) {
                return false;
            }
            vector<tracked_ptr<BrokerSession>> all;
            {
                std::lock_guard g(b.lock);
                for (auto& [id, s] : b.sessions) {
                    all.push_back(s);
                }
            }
            // a share's members: group + filter, the sessions and their subscriptions
            struct Member {
                tracked_ptr<BrokerSession> s;
                uint8_t qos;
                bool rap;
                uint32_t id;
            };
            std::map<std::string, std::vector<size_t>> shares;
            vector<Member> members;
            // Every session given the message, then the first error
            // rethrown (DESIGN 1119, 1130): a wake of a session's writer that
            // cannot start the workers has queued its task, and the sessions
            // after it get the message here or never (broker::publish, on a
            // program's thread; a client's PUBLISH routes on a worker, where a
            // wake starts nothing)
            async::detail::WakeWalk walk;
            for (auto& s : all) {
                int best = -1;
                bool rap = false;
                std::vector<uint32_t> ids;
                {
                    std::lock_guard g(s->lock);
                    for (auto& sub : s->subs) {
                        if (!mqtt_match(sub.match, topic)) {
                            continue;
                        }
                        if (!sub.group.empty()) {
                            shares[sub.group + '\n' + sub.match].push_back(members.size());
                            members.push_back(Member{s, sub.qos, sub.retain_as_published, sub.id});
                            continue;
                        }
                        if (sub.no_local && s->client_id == sender) {
                            continue;
                        }
                        best = std::max(best, int(sub.qos));
                        rap |= sub.retain_as_published;
                        if (sub.id) {
                            ids.push_back(sub.id);
                        }
                    }
                }
                if (best < 0) {
                    continue;
                }
                message copy = m;
                copy.qos = qos(std::min(int(m.qos), best));
                copy.retain = rap && m.retain;
                copy.subscription_ids.clear();
                for (uint32_t id : ids) {
                    copy.subscription_ids.push_back(id);
                }
                walk([&] { broker_enqueue(*s, std::move(copy), cfg); });
            }
            for (auto& [key, list] : shares) {
                size_t pick = 0;
                {
                    std::lock_guard g(b.lock);
                    auto it = b.shares.find(std::string_view(key));
                    if (it != b.shares.end()) {   // never made here: its subscriptions make it, their last removal ends it
                        pick = it->second.next++ % list.size();
                    }
                }
                // an online member first, from the one in turn on
                for (size_t k = 0; k < list.size(); ++k) {
                    Member& mm = members[list[(pick + k) % list.size()]];
                    bool online;
                    {
                        std::lock_guard g(mm.s->lock);
                        online = bool(mm.s->conn);
                    }
                    if (online || k + 1 == list.size()) {
                        message copy = m;
                        copy.qos = qos(std::min(int(m.qos), int(mm.qos)));
                        copy.retain = mm.rap && m.retain;
                        copy.subscription_ids.clear();
                        if (mm.id) {
                            copy.subscription_ids.push_back(mm.id);
                        }
                        walk([&] { broker_enqueue(*mm.s, std::move(copy), cfg); });
                        break;
                    }
                }
            }
            walk.rethrow();
            return true;
        }

        std::string broker_publish_bytes(BrokerSession& s, BrokerQueued& q, bool dup, uint16_t id) {
            message& m = q.msg;
            MqttPacket p = mqtt_publish_of(m);
            p.dup = dup;
            p.id = id;
            if (m.expiry > duration::zero()) {
                duration left = m.expiry - duration(sgcl::clock::now() - q.at);
                if (left <= duration::zero() && !dup) {
                    return std::string();
                }
                p.props.message_expiry = left <= duration::zero() ? 1 : std::max<uint32_t>(1, mqtt_seconds(left));
            }
            for (uint32_t sid : m.subscription_ids) {
                p.props.subscription_ids.push_back(sid);
            }
            if (s.level < 5) {
                p.props = MqttProps();
            }
            std::string bytes = mqtt_encode(p, s.level);
            if (s.max_packet && bytes.size() > s.max_packet) {
                return std::string();
            }
            return bytes;
        }

        async::task<> broker_writer(tracked_ptr<BrokerConn> c, tracked_ptr<BrokerSession> s, bool resume) noexcept {
            if (resume) {
                sgcl::detail::CountedString again;   // moved into broker_write at its await
                {
                    std::lock_guard g(s->lock);
                    for (auto it = s->inflight.begin(); it != s->inflight.end();) {
                        std::string bytes = broker_publish_bytes(*s, it->second, true, it->first);   // its expiry what is left of it
                        if (bytes.empty()) {
                            // past the maximum packet size the client gives now: discarded as if sent
                            // (§3.1.2.11.4), its bytes and its place of the receive maximum given back
                            s->held_bytes -= std::min(s->held_bytes, it->second.size);
                            it = s->inflight.erase(it);
                            continue;
                        }
                        again += bytes;
                        ++it;
                    }
                    for (uint16_t id : s->released) {
                        MqttPacket rel;
                        rel.type = packet::pubrel;
                        rel.id = id;
                        again += mqtt_encode(rel, s->level);
                    }
                }
                if (!again.empty() && !co_await broker_write(c, std::move(again))) {
                    co_return;
                }
            }
            for (;;) {
                // moved into broker_write at its await; empty across the wake's
                sgcl::detail::CountedString out;
                {
                    std::lock_guard g(s->lock);
                    if (s->conn != c) {
                        co_return;   // taken over
                    }
                    while (s->head < s->queue.size() && out.size() < 262144) {
                        BrokerQueued& q = s->queue[s->head];
                        uint16_t id = 0;
                        if (q.msg.qos != qos::at_most_once) {
                            if (s->inflight.size() + s->released.size() >= s->receive_max) {
                                break;   // the client's receive maximum: the rest after an acknowledgement
                            }
                            do {
                                if (++s->next_id == 0) {
                                    s->next_id = 1;
                                }
                            } while (s->inflight.find(s->next_id) != s->inflight.end() || s->released.count(s->next_id));
                            id = s->next_id;
                        }
                        std::string bytes = broker_publish_bytes(*s, q, false, id);
                        if (!bytes.empty() && id) {
                            s->inflight.insert({id, std::move(q)});   // its bytes stay held until its acknowledgement
                        } else {
                            s->held_bytes -= std::min(s->held_bytes, q.size);
                            q.msg = message();   // sent or dropped: its payload not kept behind head
                        }
                        out += bytes;
                        ++s->head;
                    }
                }
                if (!out.empty()) {
                    if (!co_await broker_write(c, std::move(out))) {
                        co_return;
                    }
                    continue;
                }
                auto w = co_await c->wake.receive();
                if (!w || c->ended.load()) {
                    co_return;
                }
            }
        }

        async::task<> broker_delayed_will(tracked_ptr<BrokerImpl> b, tracked_ptr<BrokerSettings> cfg, tracked_ptr<BrokerSession> s, uint64_t generation, message will,
                                                 duration delay, BrokerKeys client) noexcept {
            co_await async::sleep_until(sgcl::clock::now() + delay);
            {
                std::lock_guard g(s->lock);
                if (s->generation != generation || s->conn) {
                    co_return;   // the session came back first: no will (§3.1.3.2.2)
                }
            }
            (void)broker_route(*b, *cfg, will, std::string_view(), client, false);   // a will's refusal has nobody to tell
        }

        constinit std::atomic<void (*)()> broker_close_test_hook = {nullptr};
        constinit std::atomic<void (*)()> broker_link_test_hook = {nullptr};

        bool broker_admit(BrokerImpl& b, const BrokerSettings& cfg, const endpoint& remote, ip_address& peer) {
            const size_t active = b.active.fetch_add(1) + 1;
            if (cfg.max_connections && active > cfg.max_connections) {
                b.active.fetch_sub(1);
                return false;
            }
            if (cfg.max_connections_per_address) {
                const ip_address a = remote.address().unmap();
                if (a.is_v4() || a.is_v6()) {
                    if (!b.enter_address(a, cfg.max_connections_per_address)) {
                        b.active.fetch_sub(1);
                        return false;
                    }
                    peer = a;
                }
            }
            return true;
        }

        // A callable of the program threw inside a peer's unit: on_error
        // told "<peer>: <unit>" with the exception's text (DESIGN 1244).
        // Out of line, called from the coroutines' catches: the peer's text
        // is built in a buffer of this call's own stack, which a coroutine
        // frame would otherwise keep the address of across its suspensions
        // (DESIGN 823, tools/coro_stack_spill.py)
        SGCL_NOINLINE void broker_report_thrown(const BrokerSettings& cfg, const MqttLink& link, std::string_view unit, const std::exception_ptr& e) {
            cfg.report(net::detail::thrown_text(string::concat(link.remote().to_string(), unit), e));
        }

        void broker_leave(BrokerImpl& b, const ip_address& peer) noexcept {
            b.active.fetch_sub(1);
            if (peer.is_valid()) {
                b.leave_address(peer);   // its address's place given back
            }
        }

        // One linked connection's work: its CONNECT, its session, its end.
        // Every way out comes back to broker_serve, which gives its places
        // back; a hook of the program's that throws (authenticate,
        // authorize) ends it there too, after the session's end once the
        // session is linked (DESIGN 1144)
        async::task<> broker_session(tracked_ptr<BrokerImpl> b, tracked_ptr<BrokerSettings> cfg, tracked_ptr<BrokerConn> c, tracked_ptr<MqttLink> link) noexcept {
            sgcl::detail::CountedString buf;   // the client's packets, the CONNECT first: counted (RULES 3.6 e, DESIGN 1423)
            tracked_ptr<BrokerSession> s;
            optional<message> will;
            uint32_t will_delay = 0;
            bool publish_will = false;
            uint64_t generation = 0;
            // ---- CONNECT
            // rules-lint: ok the CONNECT, decoded after its last read and let go before the first write (DESIGN 1423)
            MqttPacket p;
            uint8_t level = 5;
            {
                link->read_deadline(sgcl::clock::now() + cfg->connect_timeout);
                size_t header = 0, total = 0;
                bool got = false;
                for (;;) {
                    int f = mqtt_frame(buf, header, total);
                    if (f < 0 || (f > 0 && total > cfg->maximum_packet_size)) {
                        break;
                    }
                    if (f > 0 && buf.size() >= total) {
                        got = true;
                        break;
                    }
                    auto r = co_await link->fill(buf);
                    if (!r || *r == 0) {
                        break;
                    }
                }
                uint8_t reason = 0;
                bool ok = got && mqtt_decode(uint8_t(buf[0]), std::string_view(buf).substr(header, total - header), 5, p, reason) && p.type == packet::connect;
                if (got && (buf.empty() || (uint8_t(buf[0]) >> 4) != packet::connect)) {
                    ok = false;
                    reason = 0;   // not a CONNECT first: closed without a word (§3.1)
                }
                if (ok) {
                    level = p.level >= 5 ? 5 : 4;
                } else if (got && p.level >= 3 && p.level <= 5) {
                    level = p.level >= 5 ? 5 : 4;
                }
                auto refuse = [&](uint8_t why) -> std::string {
                    MqttPacket a;
                    a.type = packet::connack;
                    a.reason = level >= 5 ? why : mqtt_v3_code(why);
                    return mqtt_encode(a, level);
                };
                // rules-lint: ok short: a refusal packet
                std::string refusal;
                try {
                    if (!ok) {
                        if (got && reason) {
                            refusal = refuse(reason == 0x84 ? 0x84 : reason);
                        }
                    } else if (level < 5 && p.client_id.empty() && !p.clean_start) {
                        refusal = refuse(0x85);
                    } else if (p.props.has_auth_method) {
                        refusal = refuse(0x8C);
                    } else if (b->shutting_down.load()) {
                        refusal = refuse(0x88);
                    } else if (!cfg->authenticate && !cfg->allow_anonymous) {
                        // who is served: authenticate decides; without it
                        // nobody, unless allow_anonymous names the open
                        // broker (DESIGN 1465): Not authorized (3.1.1's 5),
                        // before a session, a will or a subscription is made
                        refusal = refuse(0x87);
                    } else if (cfg->authenticate && !cfg->authenticate(string(p.client_id), string(p.user), p.password.as_string_view())) {
                        refusal = refuse(0x86);
                    } else if (p.has_will && cfg->authorize && !cfg->authorize(string(p.client_id), string(p.user), string(p.will_topic), false)) {
                        refusal = refuse(0x87);   // the will is a publication: authorized as one, before it is taken (as Mosquitto, EMQX)
                    } else if (p.has_will && uint8_t(p.will_qos) > cfg->maximum_qos && level >= 5) {
                        refusal = refuse(0x9B);
                    } else if (p.has_will && p.will_retain && !cfg->retain_available && level >= 5) {
                        refusal = refuse(0x9A);
                    }
                } catch (...) {
                    // a hook threw (authenticate, the will's authorize): the
                    // password and the CONNECT's bytes zeroed below, on_error
                    // told, the CONNECT refused 0x80 (unspecified error; 3.1.1
                    // has no such code, its refusal reads "server
                    // unavailable") and the connection closed, the broker
                    // going on (DESIGN 1244)
                    p.password.clear();
                    broker_report_thrown(*cfg, *link, ": a hook of a CONNECT", std::current_exception());
                    refusal = refuse(0x80);
                }
                // the password's work is done, whether the hook saw it or not: its
                // secret_text zeroed, and the CONNECT's bytes in the read buffer with it
                p.password.clear();
                if (got && buf.size() >= total) {
                    crypto::detail::secure_zero(buf.data(), total);
                }
                if (!ok || !refusal.empty()) {
                    p = MqttPacket();   // let go before the write to a peer that may not read (DESIGN 1423)
                    if (!refusal.empty()) {
                        (void)co_await link->send(refusal);
                    }
                    (void)link->close();
                    co_return;
                }
                buf.erase(0, total);
            }
            c->level = level;
            // whose shares its sessions and retained messages count in
            const BrokerKeys client = broker_keys(*cfg, link->remote(), p.user);
            // ---- the session: taken over, resumed or new
            bool assigned = p.client_id.empty();
            if (assigned) {
                uint8_t r[8];
                crypto::random::fill(span<byte>(reinterpret_cast<byte*>(r), sizeof r));
                static constexpr char hex[] = "0123456789abcdef";
                p.client_id = "sgcl-";
                for (uint8_t x : r) {
                    p.client_id += hex[x >> 4];
                    p.client_id += hex[x & 15];
                }
            }
            uint32_t expiry = level >= 5 && p.props.session_expiry ? std::min(*p.props.session_expiry, cfg->max_session_expiry) : 0;
            if (level < 5 && !p.clean_start) {
                expiry = cfg->max_session_expiry;   // 3.1.1: a session kept until a clean one replaces it
            }
            bool present = false;
            tracked_ptr<BrokerConn> old;
            uint8_t refused = 0;
            {
                std::lock_guard g(b->lock);
                auto it = b->sessions.find(string(p.client_id));
                if (it != b->sessions.end()) {
                    // a session of another user is never resumed, replaced or taken over: its
                    // messages were authorized for its own user (a client id is anyone's to send)
                    std::lock_guard sg(it->second->lock);
                    if (it->second->user != p.user) {
                        refused = 0x87;
                    }
                } else if (b->sessions.size() >= cfg->max_sessions) {
                    refused = 0x97;   // quota exceeded: sessions, offline ones included
                }
                const bool made = it == b->sessions.end() || p.clean_start;   // a new session, in place of the old one if any
                // the keys whose shares of the sessions count it (DESIGN 1248, 1314)
                const string user = cfg->session_share != SIZE_MAX ? client.user : string();
                const string address = cfg->session_address_share != SIZE_MAX ? client.address : string();
                auto past = [&](const string& key, size_t share) {
                    if (key.empty()) {
                        return false;
                    }
                    // a session it replaces gives its place back first
                    size_t held = b->client_held(key).sessions;
                    if (it != b->sessions.end()) {
                        std::lock_guard sg(it->second->lock);
                        held -= broker_counts_for(it->second->client, key) ? 1 : 0;
                    }
                    return held >= share;
                };
                if (!refused && made && (past(user, cfg->session_share) || past(address, cfg->session_address_share))) {
                    refused = 0x97;   // quota exceeded, as past max_sessions
                }
                if (!refused) {
                    if (!made) {
                        s = it->second;
                        present = true;
                    } else {
                        if (it != b->sessions.end()) {
                            std::lock_guard sg(it->second->lock);
                            it->second->gone = true;
                            old = it->second->conn;
                            it->second->conn = tracked_ptr<BrokerConn>();
                            broker_unshare(*b, it->second->subs);
                            broker_unsession(*b, *it->second);
                            b->sessions.erase(it);
                        }
                        s = make_tracked<BrokerSession>();
                        s->client_id = p.client_id;
                        s->client = b->clients_take(user, address, BrokerClient{.sessions = 1});
                        b->sessions[string(p.client_id)] = s;
                    }
                    std::lock_guard sg(s->lock);
                    if (s->conn && s->conn != c) {
                        old = s->conn;
                    }
                    s->conn = c;
                    generation = ++s->generation;
                    s->expiry = expiry;
                    s->level = level;
                    s->user = p.user;
                    s->receive_max = level >= 5 && p.props.receive_maximum ? *p.props.receive_maximum : 65535;
                    s->max_packet = level >= 5 && p.props.maximum_packet_size ? *p.props.maximum_packet_size : 0;
                    s->will = nullopt;
                }
            }
            // what the session needs of the CONNECT taken out of it, and the
            // packet let go before the first write to a peer that may not
            // read: its will (a payload of up to maximum_packet_size) is the
            // will message now, managed (DESIGN 1423)
            if (p.has_will) {
                will = mqtt_message_of(p.will_topic, p.will_payload, p.will_qos, p.will_retain && cfg->retain_available, p.will_props);
                will_delay = p.will_props.will_delay ? *p.will_props.will_delay : 0;
                publish_will = true;
            }
            uint16_t keep_alive = p.keep_alive;
            const optional<uint32_t> asked_expiry = p.props.session_expiry;
            const std::string assigned_id = assigned ? p.client_id : std::string();   // rules-lint: ok short: the server's own id, "sgcl-" and 16 hex digits
            const string client_id(p.client_id);   // the session's names, managed, for the hooks and the routing
            const string user(p.user);
            p = MqttPacket();
            if (refused) {
                // rules-lint: ok short: a CONNACK
                MqttPacket a;
                a.type = packet::connack;
                a.reason = level >= 5 ? refused : mqtt_v3_code(refused);
                (void)co_await link->send(mqtt_encode(a, level));
                (void)link->close();
                co_return;
            }
            if (old) {
                // session taken over (§3.1.4): the old connection told and closed
                if (old->level >= 5) {
                    // rules-lint: ok short: a DISCONNECT
                    MqttPacket d;
                    d.type = packet::disconnect;
                    d.reason = 0x8E;
                    (void)co_await broker_write(old, mqtt_encode(d, 5));
                }
                old->ended.store(true);
                (void)old->link->close();
                (void)old->wake.try_send(true);
            }
            // rules-lint: ok short: a CONNACK
            MqttPacket ack;
            ack.type = packet::connack;
            ack.session_present = present;
            if (level >= 5) {
                if (asked_expiry && expiry != *asked_expiry) {
                    ack.props.session_expiry = expiry;
                }
                if (cfg->receive_maximum != 65535) {
                    ack.props.receive_maximum = cfg->receive_maximum;
                }
                if (cfg->maximum_qos < 2) {
                    ack.props.maximum_qos = cfg->maximum_qos;
                }
                if (!cfg->retain_available) {
                    ack.props.retain_available = 0;
                }
                ack.props.maximum_packet_size = cfg->maximum_packet_size;
                if (cfg->topic_alias_maximum) {
                    ack.props.topic_alias_maximum = cfg->topic_alias_maximum;
                }
                if (assigned) {
                    ack.props.assigned_client_id = assigned_id;
                    ack.props.has_assigned_client_id = true;
                }
                if (cfg->max_keep_alive && (keep_alive == 0 || keep_alive > cfg->max_keep_alive)) {
                    keep_alive = cfg->max_keep_alive;
                    ack.props.server_keep_alive = keep_alive;
                }
            }
            // a hook of the program's that throws while the session is linked
            // (authorize on a PUBLISH or a SUBSCRIBE) ends this session alone
            // (DESIGN 1244): on_error told, a DISCONNECT 0x80 (unspecified
            // error) sent to a client of 5, then the end as at any end of its
            // connection (its link dropped, a session of no expiry removed, a
            // will sent), so that such connections never leave sessions
            // behind to fill max_sessions; the broker goes on
            std::exception_ptr thrown;
            if (!co_await broker_write(c, mqtt_encode(ack, level))) {
                publish_will = true;
            } else try {
                async::go(broker_writer(c, s, present));
                // ---- the session's packets
                // the client's topic aliases (topic_alias_maximum topics of up
                // to 64 KiB), across the session's reads: counted (RULES 3.6 e,
                // DESIGN 1429)
                std::map<uint16_t, sgcl::detail::CountedString, std::less<>, sgcl::detail::CountedAllocator<std::pair<const uint16_t, sgcl::detail::CountedString>>> aliases;
                io::error end(io::errc::closed, "mqtt", string());
                uint8_t disconnect_reason = 0;   // 0: none to send
                size_t at = 0;                   // the packets of a read taken from here; the buffer cut once before the next read
                for (;;) {
                    size_t header = 0, total = 0;
                    const std::string_view rest = std::string_view(buf).substr(at);
                    int f = mqtt_frame(rest, header, total);
                    if (f < 0) {
                        disconnect_reason = 0x81;
                        break;
                    }
                    if (f > 0 && total > cfg->maximum_packet_size) {
                        disconnect_reason = 0x95;
                        break;
                    }
                    if (f == 0 || rest.size() < total) {
                        if (b->shutting_down.load()) {
                            disconnect_reason = 0x8B;
                            break;
                        }
                        sgcl::detail::consume_buffer(buf, at);   // read out: the room past BufferKeep given back
                        at = 0;
                        c->state.store(BrokerConn::idle);
                        if (b->shutting_down.load()) {
                            disconnect_reason = 0x8B;
                            break;
                        }
                        link->read_deadline(keep_alive ? sgcl::clock::now() + std::chrono::milliseconds(uint64_t(keep_alive) * 1500) : time_point());
                        auto r = co_await link->fill(buf);
                        int idle = BrokerConn::idle;
                        if (!c->state.compare_exchange_strong(idle, BrokerConn::active)) {
                            break;   // the shutdown took it
                        }
                        if (!r || *r == 0) {
                            if (!r && r.error().is_timeout()) {
                                disconnect_reason = 0x8D;   // keep alive timeout
                            }
                            break;
                        }
                        continue;
                    }
                    // rules-lint: ok a peer's packet (maximum_packet_size, 1 MiB by default), let go of (q = MqttPacket()) before every write of its scope; the session's reads come before it is made
                    MqttPacket q;
                    uint8_t reason = 0;
                    bool ok = mqtt_decode(uint8_t(rest[0]), rest.substr(header, total - header), level, q, reason);
                    at += total;
                    if (!ok) {
                        disconnect_reason = reason;
                        break;
                    }
                    if (q.type == packet::publish) {
                        if (!q.props.subscription_ids.empty()) {
                            disconnect_reason = 0x82;   // a Subscription Identifier is the server's to send (§3.3.4, MQTT-3.3.4-6)
                            break;
                        }
                        if (q.props.topic_alias) {
                            uint16_t a = *q.props.topic_alias;
                            if (a > cfg->topic_alias_maximum) {
                                disconnect_reason = 0x94;
                                break;
                            }
                            if (q.topic.empty()) {
                                auto it = aliases.find(a);
                                if (it == aliases.end()) {
                                    disconnect_reason = 0x82;
                                    break;
                                }
                                q.topic.assign(it->second.data(), it->second.size());
                            } else {
                                aliases[a].assign(q.topic.data(), q.topic.size());
                            }
                        }
                        if (q.qos > cfg->maximum_qos) {
                            disconnect_reason = 0x9B;
                            break;
                        }
                        if (q.retain && !cfg->retain_available) {
                            disconnect_reason = 0x9A;
                            break;
                        }
                        bool allowed = !cfg->authorize || cfg->authorize(client_id, user, string(q.topic), false);
                        bool fresh = true;
                        if (q.qos == 2) {
                            std::lock_guard g(s->lock);
                            if (s->qos2_in.size() >= cfg->receive_maximum && !s->qos2_in.count(q.id)) {
                                disconnect_reason = 0x93;
                                break;
                            }
                            fresh = s->qos2_in.insert(q.id).second;
                        }
                        bool routed = true;
                        if (allowed && fresh) {
                            q.props.topic_alias = nullopt;
                            message m = mqtt_message_of(q.topic, q.payload, q.qos, q.retain, q.props);
                            routed = broker_route(*b, *cfg, m, client_id.as_string_view(), client, level >= 5 && q.qos > 0);   // false: a retained message past the quota or the client's share, told 0x97
                        }
                        if (q.qos > 0) {
                            // rules-lint: ok short: an acknowledgement
                            MqttPacket a;
                            a.type = q.qos == 1 ? packet::puback : packet::pubrec;
                            a.id = q.id;
                            a.reason = !allowed ? 0x87 : !routed ? 0x97 : 0;
                            if (q.qos == 2 && (!allowed || !routed)) {
                                std::lock_guard g(s->lock);
                                s->qos2_in.erase(q.id);
                            }
                            q = MqttPacket();   // let go of before the write (DESIGN 1429)
                            if (!co_await broker_write(c, mqtt_encode(a, level))) {
                                break;
                            }
                        }
                        continue;
                    }
                    if (q.type == packet::pubrel) {
                        bool had;
                        {
                            std::lock_guard g(s->lock);
                            had = s->qos2_in.erase(q.id) > 0;
                        }
                        // rules-lint: ok short: an acknowledgement
                        MqttPacket a;
                        a.type = packet::pubcomp;
                        a.id = q.id;
                        a.reason = had ? 0 : 0x92;
                        q = MqttPacket();   // let go of before the write (DESIGN 1429)
                        if (!co_await broker_write(c, mqtt_encode(a, level))) {
                            break;
                        }
                        continue;
                    }
                    if (q.type == packet::puback || q.type == packet::pubrec || q.type == packet::pubcomp) {
                        bool send_rel = false;
                        {
                            std::lock_guard g(s->lock);
                            if (q.type == packet::pubcomp) {
                                s->released.erase(q.id);
                            } else if (auto it = s->inflight.find(q.id); it != s->inflight.end()) {
                                s->held_bytes -= std::min(s->held_bytes, it->second.size);
                                s->inflight.erase(it);
                                if (q.type == packet::pubrec && q.reason < 0x80) {
                                    s->released.insert(q.id);
                                    send_rel = true;
                                }
                            }
                        }
                        if (send_rel) {
                            // rules-lint: ok short: a PUBREL
                            MqttPacket rel;
                            rel.type = packet::pubrel;
                            rel.id = q.id;
                            q = MqttPacket();   // let go of before the write (DESIGN 1429)
                            if (!co_await broker_write(c, mqtt_encode(rel, level))) {
                                break;
                            }
                        }
                        (void)c->wake.try_send(true);
                        continue;
                    }
                    if (q.type == packet::subscribe) {
                        // rules-lint: ok a SUBACK, one reason a filter of the packet
                        MqttPacket a;
                        a.type = packet::suback;
                        a.id = q.id;
                        uint32_t sid = q.props.subscription_ids.empty() ? 0 : q.props.subscription_ids[0];
                        // retained messages and their arrival: each filter's once a packet, no more than the
                        // session's queue takes (max_queued, max_queued_bytes), gathered under the broker's lock
                        vector<pair<message, time_point>> to_send;
                        size_t to_send_bytes = 0;
                        bool to_send_full = false;
                        {
                            // the filters' topics and verdicts of this packet, in a scope
                            // that ends before the SUBACK's write (DESIGN 1429)
                            std::set<std::string> gathered;
                            std::unordered_map<std::string, bool, sgcl::detail::KeyedHash, std::equal_to<>> authorized;   // authorize asked once a filter of the packet (the peer's: keyed)
                            for (auto& sub : q.subs) {
                                uint8_t want = sub.options & 3;
                                bool no_local = sub.options & 0x04;
                                bool rap = sub.options & 0x08;
                                uint8_t rh = uint8_t((sub.options >> 4) & 3);
                                std::string_view group;
                                std::string match(mqtt_share(sub.filter, &group));
                                if (!mqtt_filter_valid(sub.filter)) {
                                    a.reasons.push_back(level >= 5 ? 0x8F : 0x80);
                                    continue;
                                }
                                if (!group.empty() && no_local) {
                                    disconnect_reason = 0x82;   // §3.8.3.1
                                    break;
                                }
                                if (cfg->authorize) {
                                    auto known = authorized.find(sub.filter);
                                    if (known == authorized.end()) {
                                        known = authorized.emplace(sub.filter, cfg->authorize(client_id, user, string(sub.filter), true)).first;
                                    }
                                    if (!known->second) {
                                        a.reasons.push_back(level >= 5 ? 0x87 : 0x80);
                                        continue;
                                    }
                                }
                                uint8_t granted = std::min(want, cfg->maximum_qos);
                                bool is_new = false;
                                bool quota = false;
                                {
                                    BrokerSub entry{sub.filter, match, std::string(group), granted, no_local, rap, sid};
                                    std::unique_lock<std::mutex> g(s->lock);
                                    if (auto it = s->sub_at.find(sub.filter); it != s->sub_at.end()) {
                                        s->subs[it->second] = std::move(entry);   // the filter again: its options replaced, a share's members as they were
                                    } else if (s->subs.size() >= cfg->max_subscriptions) {
                                        quota = true;
                                    } else if (group.empty()) {
                                        broker_sub_add(*s, std::move(entry));
                                        is_new = true;
                                    } else {
                                        // a new share's member, counted under the broker's lock, which is taken first:
                                        // the session's let go of, both taken in order, the session looked at again
                                        g.unlock();
                                        std::lock_guard bg(b->lock);
                                        std::lock_guard g2(s->lock);
                                        if (auto again = s->sub_at.find(sub.filter); again != s->sub_at.end()) {
                                            s->subs[again->second] = std::move(entry);
                                        } else if (s->subs.size() >= cfg->max_subscriptions) {
                                            quota = true;
                                        } else {
                                            broker_sub_add(*s, std::move(entry));
                                            is_new = true;
                                            if (!s->gone) {
                                                // the managed key made only for a group not shared yet (re-review R1)
                                                const std::string key = std::string(group) + '\n' + match;
                                                auto it = b->shares.find(std::string_view(key));
                                                if (it == b->shares.end()) {
                                                    it = b->shares.try_emplace(string(key)).first;
                                                }
                                                ++it->second.members;
                                            }
                                        }
                                    }
                                }
                                if (quota) {
                                    a.reasons.push_back(level >= 5 ? 0x97 : 0x80);   // quota exceeded: max_subscriptions
                                    continue;
                                }
                                a.reasons.push_back(granted);
                                // the retained messages of the filter (§3.3.1.3), never to a share; each with
                                // its arrival, so that its expiry is what is left of it (§3.3.2.3.3)
                                if (group.empty() && (rh == 0 || (rh == 1 && is_new)) && !to_send_full && gathered.insert(match).second) {
                                    std::lock_guard g(b->lock);
                                    const time_point now = sgcl::clock::now();
                                    bool expired = false;
                                    // one retained message taken: false once the queue's share is full
                                    auto take = [&](const string& t, const BrokerRetained& r) {
                                        if (broker_expired(r.msg, r.at, now)) {
                                            expired = true;
                                            return true;
                                        }
                                        if (!mqtt_match(match, t.as_string_view())) {
                                            return true;
                                        }
                                        if (to_send.size() >= cfg->max_queued || to_send_bytes + r.size > cfg->max_queued_bytes) {
                                            to_send_full = true;   // the rest would be dropped by the queue anyway
                                            return false;
                                        }
                                        to_send_bytes += r.size;
                                        message copy = r.msg;
                                        copy.qos = qos(std::min(uint8_t(r.msg.qos), granted));
                                        copy.retain = true;
                                        if (sid) {
                                            copy.subscription_ids.push_back(sid);
                                        }
                                        to_send.push_back(pair<message, time_point>(std::move(copy), r.at));
                                        return true;
                                    };
                                    if (match.find_first_of("+#") == std::string::npos) {
                                        // a filter without a wildcard is a topic: its retained message looked up,
                                        // not every one matched against it
                                        if (auto it = b->retained.find(string(match)); it != b->retained.end()) {
                                            (void)take(it->first, it->second);
                                        }
                                    } else {
                                        for (auto& [t, r] : b->retained) {
                                            if (!take(t, r)) {
                                                break;
                                            }
                                        }
                                    }
                                    if (expired) {
                                        broker_drop_expired(*b, now);
                                    }
                                }
                            }
                        }
                        if (disconnect_reason) {
                            break;
                        }
                        q = MqttPacket();   // let go of before the write (DESIGN 1429)
                        if (!co_await broker_write(c, mqtt_encode(a, level))) {
                            break;
                        }
                        for (auto& [m, arrived] : to_send) {
                            broker_enqueue(*s, std::move(m), *cfg, arrived);
                        }
                        continue;
                    }
                    if (q.type == packet::unsubscribe) {
                        // rules-lint: ok an UNSUBACK, one reason a filter
                        MqttPacket a;
                        a.type = packet::unsuback;
                        a.id = q.id;
                        {
                            // a share's member counted down with it, under the broker's lock (taken first):
                            // taken only for a packet that names a share
                            const bool shares = std::any_of(q.filters.begin(), q.filters.end(), [](const std::string& f) { return f.starts_with("$share/"); });
                            optional<std::lock_guard<std::mutex>> bg;
                            if (shares) {
                                bg.emplace(b->lock);
                            }
                            std::lock_guard g(s->lock);
                            for (auto& f : q.filters) {
                                if (auto it = s->sub_at.find(f); it != s->sub_at.end()) {
                                    const size_t i = it->second;
                                    if (!s->gone && !s->subs[i].group.empty()) {   // a share's: its filter "$share/...", the lock held
                                        broker_unshare(*b, s->subs[i]);
                                    }
                                    broker_sub_erase(*s, i);
                                    a.reasons.push_back(0x00);
                                } else {
                                    a.reasons.push_back(0x11);
                                }
                            }
                        }
                        q = MqttPacket();   // let go of before the write (DESIGN 1429)
                        if (!co_await broker_write(c, mqtt_encode(a, level))) {
                            break;
                        }
                        continue;
                    }
                    if (q.type == packet::pingreq) {
                        // rules-lint: ok short: a PINGRESP
                        MqttPacket a;
                        a.type = packet::pingresp;
                        q = MqttPacket();   // let go of before the write (DESIGN 1429)
                        if (!co_await broker_write(c, mqtt_encode(a, level))) {
                            break;
                        }
                        continue;
                    }
                    if (q.type == packet::disconnect) {
                        publish_will = q.reason == 0x04;
                        if (level >= 5 && q.props.session_expiry) {
                            if (expiry == 0 && *q.props.session_expiry != 0) {
                                disconnect_reason = 0x82;   // §3.14.2.2.2
                                publish_will = true;
                                break;
                            }
                            expiry = std::min(*q.props.session_expiry, cfg->max_session_expiry);
                            std::lock_guard g(s->lock);
                            s->expiry = expiry;
                        }
                        break;
                    }
                    disconnect_reason = 0x82;   // CONNECT again, AUTH, a server's packet
                    break;
                }
                if (disconnect_reason && level >= 5 && !c->ended.load()) {
                    // rules-lint: ok short: a DISCONNECT
                    MqttPacket d;
                    d.type = packet::disconnect;
                    d.reason = disconnect_reason;
                    (void)co_await broker_write(c, mqtt_encode(d, level));
                }
                (void)end;
            } catch (...) {
                thrown = std::current_exception();
            }
            if (thrown) {
                broker_report_thrown(*cfg, *link, ": authorize", thrown);
                thrown = std::exception_ptr();
                if (level >= 5 && !c->ended.load()) {
                    // rules-lint: ok short: a DISCONNECT
                    MqttPacket d;
                    d.type = packet::disconnect;
                    d.reason = 0x80;
                    (void)co_await broker_write(c, mqtt_encode(d, level));
                }
            }
            // ---- the end of the connection
            c->ended.store(true);
            c->wake.close();
            (void)link->close();
            bool taken = false;
            {
                std::lock_guard g(s->lock);
                taken = s->conn != c;
                if (!taken) {
                    s->conn = tracked_ptr<BrokerConn>();
                }
            }
            if (!taken) {
                if (publish_will && will) {
                    duration delay = std::chrono::seconds(std::min(will_delay, expiry));
                    if (delay <= duration::zero()) {
                        (void)broker_route(*b, *cfg, *will, std::string_view(), client, false);
                    } else {
                        async::go(broker_delayed_will(b, cfg, s, generation, *will, delay, client));
                    }
                }
                if (expiry == 0) {
                    broker_remove(*b, s, generation);
                } else if (expiry != UINT32_MAX) {
                    async::go(broker_expire(b, s, generation, std::chrono::seconds(expiry)));
                }
            }
        }

        // A connection the accept took places for (broker_admit: its slot
        // of max_connections and its address's): linked and served, its
        // places given back on every way it ends, the session's end, close()
        // and an exception the session did not end on itself (a hook's are
        // caught there, DESIGN 1244): on_error told, the places, the list
        // entry and the running mark given back. A catch, not a guard whose
        // destructor gives them back: that destructor would run on the
        // sweep's thread too, for a frame found unreachable, and touch a
        // broker dying in the same sweep (RULES 3.8)
        async::task<> broker_serve(tracked_ptr<BrokerImpl> b, tracked_ptr<BrokerSettings> cfg, tracked_ptr<MqttLink> link, ip_address peer) noexcept {
            tracked_ptr c = make_tracked<BrokerConn>(link);
            if (auto hook = broker_link_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
                hook();
            }
            if (!b->link(c)) {
                // close() or shutdown() began before this connection was
                // linked, past their collection of the list: closed with no
                // CONNACK
                (void)link->close();
                broker_leave(*b, peer);
                b->running.done();
                co_return;
            }
            try {
                co_await broker_session(b, cfg, c, link);
            } catch (...) {
                broker_report_thrown(*cfg, *link, ": a session", std::current_exception());
                c->ended.store(true);   // the writer, if one runs, ends with the link
                c->wake.close();
            }
            (void)link->close();
            broker_leave(*b, peer);
            b->unlink(c);
            b->running.done();
        }
    }

    broker::broker() noexcept
    : _impl(make_tracked<detail::BrokerImpl>()) {
    }

    auto broker::publish(const message& m) const -> expected<void, io::error> {
        if (!detail::mqtt_topic_valid(m.topic.as_string_view())) {
            return unexpected(detail::mqtt_error(errc::topic_invalid, "mqtt publish", m.topic));
        }
        if (!detail::mqtt_fields_fit(m)) {
            return unexpected(detail::mqtt_error(errc::packet_too_large, "mqtt publish", 0x95));
        }
        // what the broker keeps past this call (the session queues, the
        // retained store) never holds a larger owner: the program's payload
        // copied once into a byte buffer of its size class (a piece of a
        // larger object, a vector's buffer with room past its bytes, a
        // vector the program changes later), the copy shared by every
        // session (DESIGN 1037, 1022). A message off the wire (a client's
        // PUBLISH, a will) has a string of its own already (mqtt_message_of)
        message kept = m;
        kept.payload = net::detail::payload_kept(m.payload);
        kept.correlation_data = net::detail::payload_kept(m.correlation_data);
        if (!detail::broker_route(*_impl, *_settings(), kept, std::string_view(), detail::BrokerKeys())) {   // the program's: in no client's share
            return unexpected(detail::mqtt_error(errc::quota_exceeded, "mqtt publish", 0x97));
        }
        return {};
    }

    void broker::close() const {
        _impl->shutting_down.store(true);
        _impl->closed.store(true);
        _impl->close_listeners();
        for (auto& n : _impl->snapshot()) {
            n->state.store(detail::BrokerConn::closed);
            (void)n->link->close();
        }
        if (auto hook = detail::broker_close_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
            hook();
        }
    }

    size_t broker::connections() const noexcept {
        return _impl->active.load();
    }

    auto broker::_co_serve(tracked_ptr<detail::BrokerImpl> impl, tracked_ptr<detail::BrokerSettings> cfg, net::listener l) noexcept -> async::task<expected<void, io::error>> {
        if (impl->shutting_down.load()) {
            (void)l.close();
            co_return io::detail::fail(net::detail::net_error(net::errc::server_closed, "serve", l.local_endpoint().to_string()));
        }
        {
            std::lock_guard<std::mutex> g(impl->lock);
            impl->listeners.push_back(l);
        }
        if (impl->shutting_down.load()) {
            (void)l.close();
        }
        for (;;) {
            auto c = co_await l.async_accept();
            if (!c) {
                if (impl->shutting_down.load()) {
                    co_return io::detail::fail(net::detail::net_error(net::errc::server_closed, "serve", l.local_endpoint().to_string()));
                }
                if (!async::detail::runtime_exiting()) {
                    cfg->report(string("accept: ") + c.error().message());
                }
                co_return io::detail::fail(c);
            }
            // past max_connections, or past the share of the peer's address
            // (max_connections_per_address, DESIGN 1102; checked second: a
            // connection max_connections refuses never touches the table):
            // closed at once, nothing read, counted or made for it, as the
            // http, dns and SOCKS5 servers refuse. A connection without an IP
            // address (a Unix socket's) counts in no address; an IPv4-mapped
            // one counts as its IPv4 address
            ip_address peer;   // the address this connection holds a place of; none when it holds none
            if (!detail::broker_admit(*impl, *cfg, c->remote_endpoint(), peer)) {
                (void)c->close();
                continue;
            }
            impl->running.add();
            async::go(detail::broker_serve(impl, cfg, tracked_ptr<detail::MqttLink>(make_tracked<detail::MqttStreamLink>(*c)), peer));
        }
    }

    auto broker::async_serve(const net::listener& l) const -> async::task<expected<void, io::error>> {
        io::detail::held(l, "net::listener");   // an empty listener: its logic_error at the call, before a task (DESIGN 1100)
        return _co_serve(_impl, _settings(), l);
    }

    auto broker::_co_serve_address(tracked_ptr<detail::BrokerImpl> impl, tracked_ptr<detail::BrokerSettings> cfg, string address) noexcept -> async::task<expected<void, io::error>> {
        auto l = co_await net::tcp::async_listen(address);
        if (!l) {
            co_return io::detail::fail(l);
        }
        co_return co_await _co_serve(impl, cfg, *l);
    }

    auto broker::_co_serve_tls(tracked_ptr<detail::BrokerImpl> impl, tracked_ptr<detail::BrokerSettings> cfg, string address,
                                                                net::tls::config c) noexcept -> async::task<expected<void, io::error>> {
        auto l = co_await net::tls::async_listen(address, c);
        if (!l) {
            co_return io::detail::fail(l);
        }
        co_return co_await _co_serve(impl, cfg, *l);
    }

    auto broker::_co_accept(tracked_ptr<detail::BrokerImpl> impl, tracked_ptr<detail::BrokerSettings> cfg, http::request r,
                                                             http::response_writer w) noexcept -> async::task<expected<void, io::error>> {
        if (impl->shutting_down.load()) {
            co_return io::detail::fail(net::detail::net_error(net::errc::server_closed, "serve", string()));
        }
        http::websocket::options o;
        o.subprotocols.push_back(string("mqtt"));
        o.origins.push_back(string("*"));
        o.max_message_bytes = cfg->maximum_packet_size + 8;
        auto ws = co_await http::websocket::async_accept(r, w, o);
        if (!ws) {
            co_return io::detail::fail(ws);
        }
        // the limits as the accept loop checks them, by the address of the
        // WebSocket's HTTP connection: past either, its connection closed at
        // once, nothing of MQTT read, and the refusal returned
        ip_address peer;
        if (!detail::broker_admit(*impl, *cfg, ws->connection().remote_endpoint(), peer)) {
            (void)ws->connection().close();
            co_return unexpected(detail::mqtt_error(errc::quota_exceeded, "mqtt accept", 0));
        }
        impl->running.add();
        co_await detail::broker_serve(impl, cfg, tracked_ptr<detail::MqttLink>(make_tracked<detail::MqttWsLink>(*ws)), peer);
        co_return expected<void, io::error>();
    }

    auto broker::_co_shutdown(tracked_ptr<detail::BrokerImpl> impl) noexcept -> async::task<> {
        impl->shutting_down.store(true);
        impl->close_listeners();
        for (auto& n : impl->snapshot()) {
            int idle = detail::BrokerConn::idle;
            if (n->state.compare_exchange_strong(idle, detail::BrokerConn::closed)) {
                if (n->level >= 5) {
                    // rules-lint: ok short: a DISCONNECT
                    detail::MqttPacket d;
                    d.type = detail::packet::disconnect;
                    d.reason = 0x8B;
                    (void)co_await detail::broker_write(n, detail::mqtt_encode(d, 5));
                }
                n->ended.store(true);
                (void)n->link->close();
            }
        }
        co_await impl->running;
    }
}

namespace sgcl::inline v1::net::mqtt {
    namespace detail {
        void BrokerSettings::report(const string& what) const {
            // on_error's own throw swallowed (DESIGN 1244, as the other
            // servers' report): a hook of the log never skips a session's
            // end nor its places
            net::detail::tell_error(on_error, "mqtt", what);
        }

        BrokerConn::BrokerConn(tracked_ptr<MqttLink> l) noexcept
        : link(std::move(l))
        , wake(1) {
        }

        size_t broker_part(size_t x, size_t n, size_t d) noexcept {
            // the quotient's part exact, the remainder's (below n) in long
            // double: no product of two sizes overflows
            return x / d * n + size_t((long double)(x % d) * (long double)n / (long double)d);
        }

        void broker_sub_add(BrokerSession& s, BrokerSub sub) {
            s.sub_at[sub.filter] = s.subs.size();
            s.subs.push_back(std::move(sub));
        }

        async::task<> broker_expire(tracked_ptr<BrokerImpl> b, tracked_ptr<BrokerSession> s, uint64_t generation, duration after) noexcept {
            co_await async::sleep_until(sgcl::clock::now() + after);
            broker_remove(*b, s, generation);
        }
    }

    auto broker::_settings() const -> tracked_ptr<detail::BrokerSettings> {
        tracked_ptr cfg = make_tracked<detail::BrokerSettings>();
        cfg->authenticate = authenticate;
        cfg->authorize = authorize;
        cfg->maximum_qos = uint8_t(maximum_qos);
        cfg->retain_available = retain_available;
        cfg->maximum_packet_size = maximum_packet_size ? maximum_packet_size : (1 << 20);
        cfg->receive_maximum = receive_maximum ? receive_maximum : 1;
        cfg->topic_alias_maximum = topic_alias_maximum;
        cfg->max_session_expiry = detail::mqtt_seconds(max_session_expiry);
        cfg->max_keep_alive = uint16_t(std::min<uint32_t>(detail::mqtt_seconds(max_keep_alive), 65535));
        cfg->max_queued = max_queued ? max_queued : 1;
        cfg->max_queued_bytes = max_queued_bytes ? max_queued_bytes : SIZE_MAX;   // zero: no limit, as max_connections
        cfg->max_sessions = max_sessions ? max_sessions : SIZE_MAX;
        cfg->max_retained = max_retained ? max_retained : SIZE_MAX;
        cfg->max_retained_bytes = max_retained_bytes ? max_retained_bytes : SIZE_MAX;
        cfg->max_subscriptions = max_subscriptions ? max_subscriptions : SIZE_MAX;
        cfg->max_connections = max_connections;
        cfg->max_connections_per_address = max_connections_per_address;
        // a share at or past its store's bound leaves the bound alone to
        // refuse; the shares by user count only where authenticate is set,
        // those by address whether or not it is (DESIGN 1314)
        auto share = [&](size_t per, size_t& sessions, size_t& retained, size_t& retained_bytes, size_t per_retained) {
            if (per && per < cfg->max_sessions) {
                sessions = per;
            }
            if (per_retained && per_retained < cfg->max_retained) {
                retained = per_retained;
                if (max_retained && max_retained_bytes) {
                    retained_bytes = detail::broker_part(max_retained_bytes, per_retained, max_retained);
                }
            }
        };
        if (authenticate) {
            share(max_sessions_per_client, cfg->session_share, cfg->retained_share, cfg->retained_bytes_share, max_retained_per_client);
        }
        share(max_sessions_per_address, cfg->session_address_share, cfg->retained_address_share, cfg->retained_bytes_address_share, max_retained_per_address);
        cfg->on_error = on_error;
        cfg->allow_anonymous = allow_anonymous;
        return cfg;
    }
}
