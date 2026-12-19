//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/mqtt/client.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/promise.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/map.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/error.h>
#include <sgcl/net/mqtt/types.h>
#include <sgcl/net/socket.h>
#include <sgcl/net/tls.h>
#include <sgcl/net/url.h>

#include <sgcl/net/mqtt/client.h>
#include <sgcl/crypto/random.h>
#include <src/core/detail/counted_memory.h>
#include <src/net/detail/payload.h>
#include <src/net/detail/secret_text.h>
#include <src/net/detail/url_text.h>
#include <sgcl/net/http/websocket.h>
#include <sgcl/async/mutex.h>
#include <sgcl/async/select.h>
#include <sgcl/async/semaphore.h>
#include <src/net/mqtt/detail/codec.h>
#include <sgcl/net/mqtt/error.h>
#include <src/net/mqtt/detail/link.h>
#include <src/net/mqtt/detail/messages.h>
#include <sgcl/net/http/client.h>
#include <src/net/mqtt/client_state.h>
#include <src/async/wake_walk.h>
#include <sgcl/core/detail/connection_buffer.h>
#include <atomic>
#include <chrono>
#include <map>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::net::mqtt {
    namespace detail {
        time_point mqtt_deadline(const MqttClientState& s) noexcept {
            return s.timeout > duration::zero() ? net::detail::no_deadline_at_max(sgcl::clock::now() + s.timeout) : time_point();
        }

        // rules-lint: ok the program's packet bytes, held for the call it awaits
        async::task<expected<void, io::error>> mqtt_send(tracked_ptr<MqttClientState> s, std::string data) noexcept {
            if (s->closed.load()) {
                std::lock_guard g(s->lock);
                co_return unexpected(s->end ? *s->end : io::error(io::errc::closed, "mqtt", string()));
            }
            if (data.empty()) {
                co_return unexpected(mqtt_error(errc::packet_too_large, "mqtt", 0x95));
            }
            auto guard = co_await s->write_lock.scoped_lock();
            auto w = co_await s->link->send(data);
            s->last_sent.store(sgcl::clock::now().time_since_epoch().count());
            co_return w;
        }

        // rules-lint: ok the program's PUBLISH, held for the call it awaits
        async::task<expected<void, io::error>> mqtt_send_publish(tracked_ptr<MqttClientState> s, MqttPacket p) noexcept {
            if (s->closed.load()) {
                std::lock_guard g(s->lock);
                co_return unexpected(s->end ? *s->end : io::error(io::errc::closed, "mqtt", string()));
            }
            auto guard = co_await s->write_lock.scoped_lock();
            uint16_t added = 0;
            if (s->level >= 5 && s->use_aliases && s->alias_max_out) {
                std::lock_guard g(s->lock);
                auto it = s->aliases_out.find(p.topic);
                if (it != s->aliases_out.end()) {
                    p.props.topic_alias = it->second;
                    p.topic.clear();
                } else if (s->aliases_out.size() < s->alias_max_out) {
                    added = uint16_t(s->aliases_out.size() + 1);
                    p.props.topic_alias = added;
                }
            }
            // rules-lint: ok the program's PUBLISH, encoded, held for the call it awaits
            std::string bytes = mqtt_encode(p, s->level);
            if (bytes.empty() || (s->server_max_packet && bytes.size() > s->server_max_packet)) {   // empty: a field past 65535 bytes
                co_return unexpected(mqtt_error(errc::packet_too_large, "mqtt publish", 0x95));
            }
            auto w = co_await s->link->send(bytes);
            if (w && added) {
                std::lock_guard g(s->lock);
                s->aliases_out.emplace(p.topic, added);
            }
            s->last_sent.store(sgcl::clock::now().time_since_epoch().count());
            co_return w;
        }

        void mqtt_end(MqttClientState& s, io::error e) {
            map<uint16_t, async::promise<MqttAck>> waiting;
            {
                std::lock_guard g(s.lock);
                if (!s.end) {
                    s.end = e;
                }
                waiting = std::move(s.pending);
                s.pending = map<uint16_t, async::promise<MqttAck>>();
            }
            s.closed.store(true);
            // Every waiter woken, then the first error rethrown (DESIGN 1119,
            // 1130): a wake that cannot start the workers (close() on a
            // program thread) has queued its task, and the waiters after it
            // are off the state, so they are woken here or never
            async::detail::WakeWalk walk;
            for (auto& [id, p] : waiting) {
                walk([&p, &e] {
                    MqttAck a;
                    a.error = e;
                    p.set_value(std::move(a));
                });
            }
            walk([&s] { s.incoming.close(); });
            walk([&s] { s.stopped.close(); });
            (void)s.link->close();
            walk.rethrow();
        }

        async::task<expected<void, io::error>> mqtt_ack(tracked_ptr<MqttClientState> s, uint8_t type, uint16_t id) noexcept {
            // rules-lint: ok short: an acknowledgement
            MqttPacket p;
            p.type = type;
            p.id = id;
            co_return co_await mqtt_send(s, mqtt_encode(p, s->level));
        }

        namespace {
            // What the reader does after a packet: a publication to hand to
            // the program, an answer to write (an acknowledgement's type and
            // its identifier, or a PUBREL of an unknown PUBREC), or its end
            struct MqttTaken {
                optional<message> deliver;
                uint16_t id = 0;
                uint8_t ack = 0;   // puback, pubrec or pubcomp to write; 0 none
                bool release = false;
                bool stop = false;   // `end` set: the reader ends
            };

            // One packet of the server's taken in, without a wait: what the
            // reader then does (a publication handed to the program, an
            // answer written). The packet and the publication's topic are the
            // server's (up to the packet limit) and stay in this call's
            // frame, which ends before the reader's next wait (RULES 3.6 d;
            // DESIGN 1433): only the message, managed, and the numbers cross it
            SGCL_NOINLINE MqttTaken mqtt_take(MqttClientState& s, char first, std::string_view body, io::error& end) {
                MqttTaken t;
                MqttPacket p;
                uint8_t reason = 0;
                if (!mqtt_decode(uint8_t(first), body, s.level, p, reason)) {
                    end = mqtt_error(errc::malformed_packet, "mqtt", reason);
                    t.stop = true;
                    return t;
                }
                if (p.type == packet::publish) {
                    std::string topic = p.topic;
                    if (p.props.topic_alias) {
                        uint16_t a = *p.props.topic_alias;
                        std::lock_guard g(s.lock);
                        if (a > s.alias_max_in) {
                            end = mqtt_error(errc::protocol_error, "mqtt", 0x94);
                            t.stop = true;
                            return t;
                        }
                        if (topic.empty()) {
                            auto it = s.aliases_in.find(a);
                            if (it == s.aliases_in.end()) {
                                end = mqtt_error(errc::protocol_error, "mqtt", 0x82);
                                t.stop = true;
                                return t;
                            }
                            topic = it->second;
                        } else {
                            s.aliases_in[a] = topic;
                        }
                    }
                    bool deliver = true;
                    if (p.qos == 2) {
                        std::lock_guard g(s.lock);
                        deliver = s.qos2_in.insert(p.id).second;   // a duplicate of one held: not again
                    }
                    if (deliver) {
                        t.deliver = mqtt_message_of(topic, p.payload, p.qos, p.retain, p.props);
                    }
                    t.ack = p.qos == 1 ? packet::puback : p.qos == 2 ? packet::pubrec : 0;
                    t.id = p.id;
                    return t;
                }
                if (p.type == packet::pubrel) {
                    {
                        std::lock_guard g(s.lock);
                        s.qos2_in.erase(p.id);
                    }
                    t.ack = packet::pubcomp;
                    t.id = p.id;
                    return t;
                }
                if (p.type == packet::puback || p.type == packet::pubrec || p.type == packet::pubcomp || p.type == packet::suback || p.type == packet::unsuback) {
                    optional<async::promise<MqttAck>> waiter;
                    {
                        std::lock_guard g(s.lock);
                        auto it = s.pending.find(p.id);
                        if (it != s.pending.end()) {
                            waiter = it->second;
                            if (p.type == packet::pubrec && p.reason < 0x80) {
                                // the identifier stays the publication's until PUBCOMP: a fresh
                                // promise in place for it, never a gap another call could take
                                it->second = async::promise<MqttAck>();
                            } else {
                                s.pending.erase(it);
                            }
                        }
                    }
                    if (waiter) {
                        MqttAck a;
                        a.type = p.type;
                        a.reason = p.reason;
                        a.reasons = std::move(p.reasons);
                        a.reason_string = std::move(p.props.reason_string);
                        waiter->set_value(std::move(a));
                    } else if (p.type == packet::pubrec) {
                        t.release = true;
                        t.id = p.id;
                    }
                    return t;
                }
                if (p.type == packet::pingresp) {
                    return t;
                }
                if (p.type == packet::disconnect) {
                    end = mqtt_error(errc::disconnected, "mqtt", p.reason, p.props.reason_string);
                } else {
                    end = mqtt_error(errc::protocol_error, "mqtt", 0x82);   // CONNACK again, AUTH, a packet of a server's
                }
                t.stop = true;
                return t;
            }
        }

        async::task<> mqtt_read_loop(tracked_ptr<MqttClientState> s, sgcl::detail::CountedString buf) noexcept {   // the server's packets: counted (RULES 3.6 e, DESIGN 1423), each taken in by mqtt_take (DESIGN 1433)
            io::error end(io::errc::closed, "mqtt", string());
            size_t at = 0;
            for (;;) {
                size_t header = 0, total = 0;
                const std::string_view rest = std::string_view(buf).substr(at);
                int f = mqtt_frame(rest, header, total);
                if (f < 0 || (f > 0 && s->max_packet && total > s->max_packet)) {
                    end = mqtt_error(f < 0 ? errc::malformed_packet : errc::packet_too_large, "mqtt", f < 0 ? 0x81 : 0x95);
                    break;
                }
                if (f == 0 || rest.size() < total) {
                    sgcl::detail::consume_buffer(buf, at);   // read out: the room past BufferKeep given back
                    at = 0;
                    if (s->keep_alive > duration::zero()) {
                        s->link->read_deadline(sgcl::clock::now() + s->keep_alive * 2);
                    }
                    auto r = co_await s->link->fill(buf);
                    if (!r) {
                        end = r.error();
                        break;
                    }
                    if (*r == 0) {
                        end = io::error(io::errc::unexpected_eof, "mqtt", string());
                        break;
                    }
                    continue;
                }
                MqttTaken t = mqtt_take(*s, rest[0], rest.substr(header, total - header), end);
                at += total;
                if (t.stop) {
                    break;
                }
                if (t.deliver && !co_await s->incoming.send(std::move(*t.deliver))) {
                    break;   // the stream was closed by the program's close()
                }
                if (t.ack) {
                    (void)co_await mqtt_ack(s, t.ack, t.id);
                } else if (t.release) {
                    // a PUBREC of nothing we sent: PUBREL so the broker lets go (§4.3.3)
                    // rules-lint: ok short: a PUBREL
                    MqttPacket rel;
                    rel.type = packet::pubrel;
                    rel.id = t.id;
                    rel.reason = 0x92;
                    (void)co_await mqtt_send(s, mqtt_encode(rel, s->level));
                }
            }
            mqtt_end(*s, end);
        }

        async::task<> mqtt_keep_alive(tracked_ptr<MqttClientState> s) noexcept {
            const duration every = s->keep_alive * 3 / 4;
            for (;;) {
                bool stop = false;
                co_await async::select(s->stopped.on_receive([&](optional<bool>) { stop = true; }), async::timeout(every, [] {}));
                if (stop || s->closed.load()) {
                    co_return;
                }
                int64_t quiet = sgcl::clock::now().time_since_epoch().count() - s->last_sent.load();
                if (quiet >= std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::nanoseconds(every)).count()) {
                    // rules-lint: ok short: a PINGREQ
                    MqttPacket p;
                    p.type = packet::pingreq;
                    if (!co_await mqtt_send(s, mqtt_encode(p, s->level))) {
                        co_return;
                    }
                }
            }
        }

        uint16_t mqtt_register(MqttClientState& s, const async::promise<MqttAck>& p) {
            std::lock_guard g(s.lock);
            if (s.end) {
                MqttAck a;   // the session ended: the wait answered at once
                a.error = *s.end;
                p.set_value(std::move(a));
                return 1;
            }
            for (;;) {
                if (++s.next_id == 0) {
                    s.next_id = 1;
                }
                if (s.pending.find(s.next_id) == s.pending.end()) {
                    s.pending.insert({s.next_id, p});
                    return s.next_id;
                }
            }
        }

        void mqtt_unregister(MqttClientState& s, uint16_t id) {
            std::lock_guard g(s.lock);
            s.pending.erase(id);
        }

        async::task<MqttAck> mqtt_wait(tracked_ptr<MqttClientState> s, async::promise<MqttAck> p, uint16_t id) noexcept {
            if (s->timeout <= duration::zero()) {
                co_return co_await p;
            }
            bool late = false;
            co_await async::select(p.on_done([] {}), async::timeout(s->timeout, [&] { late = true; }));
            if (late && !p.done()) {
                {
                    std::lock_guard g(s->lock);
                    s->pending.erase(id);
                }
                MqttAck a;
                a.error = io::error(error_code(ETIMEDOUT, std::system_category()), "mqtt", string("no acknowledgement"));
                co_return a;
            }
            co_return p.result();
        }
    }

    auto client::_no_session() -> const tracked_ptr<detail::MqttClientState>& {
        throw std::logic_error("sgcl::net::mqtt::client: used without a session (default-constructed)");
    }

    auto client::try_receive() const -> optional<message> {
        return _session()->incoming.try_receive();
    }

    auto client::close() const -> expected<void, io::error> {
        const auto& s = _session();
        auto r = s->link->close();
        detail::mqtt_end(*s, io::error(io::errc::closed, "mqtt", string()));
        return r;
    }

    bool client::session_present() const {
        return _session()->session_present;
    }

    auto client::client_id() const -> string {
        return _session()->client_id;
    }

    bool client::is_connected() const {
        return !_session()->closed.load();
    }

    auto client::_ended(const tracked_ptr<detail::MqttClientState>& s) -> io::error {
        std::lock_guard g(s->lock);
        return s->end ? *s->end : io::error(io::errc::closed, "mqtt", string());
    }

    async::task<expected<client, io::error>> client::_co_connect(string url, net::connection transport, options o) noexcept {
        using namespace detail;
        tracked_ptr<MqttLink> link;
        const time_point deadline = o.timeout > duration::zero() ? sgcl::clock::now() + o.timeout : time_point();
        if (!transport) {
            auto u = net::url::parse(url);
            if (!u) {
                co_return unexpected(net::detail::net_error(net::errc::invalid_url, "mqtt", net::detail::unparsed_url_in_message(url)));
            }
            if (u->hostname().empty()) {
                co_return unexpected(net::detail::net_error(net::errc::invalid_url, "mqtt", net::detail::url_in_message(*u)));
            }
            // rules-lint: ok the program's URL, held for the call it awaits
            std::string scheme(u->scheme().as_string_view());
            bool tls = scheme == "mqtts" || scheme == "wss";
            bool ws = scheme == "ws" || scheme == "wss";
            if (!tls && !ws && scheme != "mqtt") {
                co_return unexpected(net::detail::net_error(net::errc::unsupported_scheme, "mqtt", net::detail::url_in_message(*u)));
            }
            if (o.user.empty() && !u->username().empty()) {
                o.user = string(net::detail::url_unescape(u->username().as_string_view()));
            }
            if (o.password.empty() && !u->password().empty()) {
                o.password = net::detail::url_password_secret(u->password().as_string_view());
            }
            // rules-lint: ok the program's URL, held for the call it awaits
            std::string host(u->hostname().as_string_view());
            net::tls::config tc = o.tls;
            if (tc.server_name.empty()) {
                tc.server_name = string(host);
            }
            if (deadline != time_point()) {
                tc.handshake_timeout = o.timeout;
            }
            if (ws) {
                http::client hc;
                hc.tls = tc;
                http::websocket::options wo;
                wo.subprotocols.push_back(string("mqtt"));
                if (o.timeout > duration::zero()) {
                    wo.handshake_timeout = o.timeout;
                }
                wo.stop = o.stop;
                // the WebSocket's URL without the userinfo: the credentials go
                // in CONNECT, from the options, never in a copy of the URL
                // (RULES 3.17)
                auto w = co_await hc.async_websocket(string::concat(tls ? "wss://" : "ws://", u->host(), u->request_target()), wo);
                if (!w) {
                    co_return unexpected(w.error());
                }
                link = make_tracked<MqttWsLink>(*w);
            } else {
                if (host.find(':') != std::string::npos) {
                    host = "[" + host + "]";
                }
                // rules-lint: ok the program's URL, held for the call it awaits
                std::string address = host + ":" + std::to_string(u->port() ? *u->port() : tls ? 8883 : 1883);
                async::stop_source dial_stop;
                if (o.timeout > duration::zero()) {
                    dial_stop.stop_after(o.timeout);
                }
                if (o.stop.stop_possible()) {
                    async::go(_link_stop(o.stop, dial_stop));
                }
                auto t = co_await net::tcp::async_connect(string(address), dial_stop.token());
                dial_stop.request_stop();
                if (!t) {
                    co_return unexpected(t.error());
                }
                transport = *t;
                if (tls) {
                    auto tt = co_await net::tls::async_client(transport, tc);
                    if (!tt) {
                        (void)transport.close();
                        co_return unexpected(tt.error());
                    }
                    transport = *tt;
                }
            }
        }
        if (!link) {
            link = make_tracked<MqttStreamLink>(transport);
        }
        const uint8_t level = uint8_t(o.version);
        tracked_ptr s = make_tracked<MqttClientState>(o.max_received);
        s->link = link;
        s->level = level;
        s->timeout = o.timeout;
        s->keep_alive = o.keep_alive;
        s->alias_max_in = level >= 5 ? o.topic_alias_maximum : 0;
        s->use_aliases = o.topic_aliases;
        s->max_packet = o.maximum_packet_size;
        s->client_id = o.client_id;
        // CONNECT
        // rules-lint: ok the program's CONNECT, held for the call it awaits
        MqttPacket c;
        c.type = packet::connect;
        c.level = level;
        c.clean_start = o.clean_start;
        c.keep_alive = uint16_t(std::min<int64_t>(o.keep_alive.milliseconds() / 1000, 65535));
        // rules-lint: ok the program's client id, held for the call it awaits
        std::string id(o.client_id.as_string_view());
        if (id.empty() && level < 5) {
            // 3.1.1 asks the client for an id: one of its own, random
            uint8_t r[8];
            crypto::random::fill(span<byte>(reinterpret_cast<byte*>(r), sizeof r));
            static constexpr char hex[] = "0123456789abcdef";
            id = "sgcl-";
            for (uint8_t b : r) {
                id += hex[b >> 4];
                id += hex[b & 15];
            }
            s->client_id = string(id);
        }
        c.client_id = id;
        if (level >= 5) {
            if (uint32_t e = mqtt_seconds(o.session_expiry)) {
                c.props.session_expiry = e;
            }
            if (o.receive_maximum != 65535 && o.receive_maximum) {
                c.props.receive_maximum = o.receive_maximum;
            }
            if (o.maximum_packet_size) {
                c.props.maximum_packet_size = o.maximum_packet_size;
            }
            if (o.topic_alias_maximum) {
                c.props.topic_alias_maximum = o.topic_alias_maximum;
            }
        }
        if (o.will) {
            const message& w = *o.will;
            if (!mqtt_topic_valid(w.topic.as_string_view())) {
                (void)link->close();
                co_return unexpected(mqtt_error(errc::topic_invalid, "mqtt connect", w.topic));
            }
            c.has_will = true;
            c.will_qos = uint8_t(w.qos);
            c.will_retain = w.retain;
            c.will_topic = std::string(w.topic.as_string_view());
            c.will_payload.assign(reinterpret_cast<const char*>(w.payload.data()), w.payload.size());
            mqtt_props_of(w, c.will_props);
            if (uint32_t d = mqtt_seconds(o.will_delay); d && level >= 5) {
                c.will_props.will_delay = d;
            }
        }
        if (!o.user.empty()) {
            c.has_user = true;
            c.user = std::string(o.user.as_string_view());
        }
        if (!o.password.empty()) {
            c.has_password = true;
            c.password = std::move(o.password);   // the options' copy in this frame: nothing reads it after CONNECT (no reconnect)
        }
        // CONNECT written whole into wiping storage sized once (the password
        // its last field, no writer's growth behind it), lent to the write
        // this frame awaits, zeroed when the frame lets it go, on every path
        // (RULES 3.17, DESIGN 1017)
        crypto::secret_bytes connect_bytes = mqtt_encode_connect(c, level);
        c.password.clear();
        if (connect_bytes.empty()) {   // a client id, user, password or a will's field past 65535 bytes
            (void)link->close();
            co_return unexpected(mqtt_error(errc::packet_too_large, "mqtt connect", 0x95));
        }
        auto w = co_await link->send_secret(span<const byte>(connect_bytes));
        connect_bytes = crypto::secret_bytes();   // zeroed and freed now
        if (!w) {
            (void)link->close();
            co_return unexpected(w.error());
        }
        s->last_sent.store(sgcl::clock::now().time_since_epoch().count());
        // CONNACK
        sgcl::detail::CountedString buf;   // the server's packets during the connect: counted (DESIGN 1423)
        if (deadline != time_point()) {
            link->read_deadline(deadline);
        }
        size_t header = 0, total = 0;
        for (;;) {
            int f = mqtt_frame(buf, header, total);
            if (f < 0) {
                (void)link->close();
                co_return unexpected(mqtt_error(errc::malformed_packet, "mqtt connect", 0x81));
            }
            if (f > 0 && o.maximum_packet_size && total > o.maximum_packet_size) {   // before its bytes are kept
                (void)link->close();
                co_return unexpected(mqtt_error(errc::packet_too_large, "mqtt connect", 0x95));
            }
            if (f > 0 && buf.size() >= total) {
                break;
            }
            // rules-lint: ok no secret: buf takes the CONNACK; the password went out in connect_bytes (mqtt_encode_connect, a
            // secret_bytes zeroed after its write)
            auto r = co_await link->fill(buf);
            if (!r || *r == 0) {
                (void)link->close();
                co_return unexpected(r ? io::error(io::errc::unexpected_eof, "mqtt connect", string()) : r.error());
            }
        }
        MqttPacket a;
        uint8_t reason = 0;
        if (!mqtt_decode(uint8_t(buf[0]), std::string_view(buf).substr(header, total - header), level, a, reason) || a.type != packet::connack) {
            (void)link->close();
            if (a.type == packet::disconnect && level >= 5) {
                co_return unexpected(mqtt_error(errc::refused, "mqtt connect", a.reason, a.props.reason_string));
            }
            co_return unexpected(mqtt_error(errc::protocol_error, "mqtt connect", 0x82));
        }
        buf.erase(0, total);
        uint8_t code = level >= 5 ? a.reason : mqtt_v3_reason(a.reason);
        if (code >= 0x80) {
            (void)link->close();
            co_return unexpected(mqtt_error(errc::refused, "mqtt connect", code, a.props.reason_string));
        }
        s->session_present = a.session_present;
        if (a.props.has_assigned_client_id) {
            s->client_id = string(a.props.assigned_client_id);
        }
        if (a.props.server_keep_alive) {
            s->keep_alive = std::chrono::seconds(*a.props.server_keep_alive);
        }
        if (a.props.receive_maximum) {
            s->server_receive_max = *a.props.receive_maximum;
        }
        if (a.props.maximum_qos) {
            s->server_max_qos = *a.props.maximum_qos;
        }
        if (a.props.retain_available) {
            s->server_retain = *a.props.retain_available != 0;
        }
        if (a.props.topic_alias_maximum) {
            s->alias_max_out = *a.props.topic_alias_maximum;
        }
        if (a.props.maximum_packet_size) {
            s->server_max_packet = *a.props.maximum_packet_size;
        }
        s->inflight = make_tracked<MqttPermits>(std::min<size_t>(s->server_receive_max, 1024));
        link->read_deadline(time_point());
        async::go(mqtt_read_loop(s, std::move(buf)));
        if (s->keep_alive > duration::zero()) {
            async::go(mqtt_keep_alive(s));
        }
        co_return client(s);
    }

    auto client::_co_publish(tracked_ptr<detail::MqttClientState> s, message m, optional<span<const byte>> lent) noexcept -> async::task<expected<void, io::error>> {
        using namespace detail;
        if (!mqtt_topic_valid(m.topic.as_string_view())) {
            co_return unexpected(mqtt_error(errc::topic_invalid, "mqtt publish", m.topic));
        }
        if (uint8_t(m.qos) > s->server_max_qos || uint8_t(m.qos) > 2) {
            co_return unexpected(mqtt_error(errc::publish_refused, "mqtt publish", 0x9B));
        }
        if (m.retain && !s->server_retain) {
            co_return unexpected(mqtt_error(errc::publish_refused, "mqtt publish", 0x9A));
        }
        if (s->closed.load()) {
            co_return unexpected(_ended(s));
        }
        // rules-lint: ok the program's PUBLISH, held for the call it awaits
        MqttPacket p = mqtt_publish_of(m);
        if (lent) {
            p.payload = std::string_view(reinterpret_cast<const char*>(lent->data()), lent->size());   // the synchronous caller's bytes: its frame waits for this task
        }
        if (s->level < 5) {
            p.props = MqttProps();
        }
        if (m.qos == mqtt::qos::at_most_once) {
            co_return co_await mqtt_send_publish(s, std::move(p));
        }
        // QoS 1 and 2: a permit of the broker's receive maximum while in flight
        tracked_ptr<detail::MqttPermits> permits = s->inflight;
        (void)co_await permits->sem.acquire();
        async::promise<MqttAck> done;
        p.id = mqtt_register(*s, done);
        const uint16_t pid = p.id;
        expected<void, io::error> result;
        if (auto w = co_await mqtt_send_publish(s, std::move(p)); !w) {
            {
                std::lock_guard g(s->lock);
                s->pending.erase(pid);
            }
            result = unexpected(w.error());
        } else {
            // rules-lint: ok the server's acknowledgement (reasons and reason string, up to the packet limit), let go of with the promise's copy (a = MqttAck(), done.result() = MqttAck()) before the waits that follow it, the PUBREL's write and the PUBCOMP
            MqttAck a = co_await mqtt_wait(s, done, pid);
            if (a.error) {
                result = unexpected(*a.error);
            } else if (a.reason >= 0x80) {
                result = unexpected(mqtt_error(errc::publish_refused, "mqtt publish", a.reason, a.reason_string));
            } else if (m.qos == mqtt::qos::exactly_once) {
                if (a.type != packet::pubrec) {
                    result = unexpected(mqtt_error(errc::protocol_error, "mqtt publish", 0x82));
                } else {
                    // the server's reasons let go of before the PUBREL's write
                    // (DESIGN 1433), and the promise's copy of them, `done`
                    // being a local to the call's end: the reader set it and
                    // holds a fresh promise for the identifier now
                    a = MqttAck();
                    done.result() = MqttAck();
                    // the reader left the identifier ours with a fresh promise (it never let go of it)
                    async::promise<MqttAck> complete;
                    bool held = false;
                    {
                        std::lock_guard g(s->lock);
                        auto it = s->pending.find(pid);
                        if (it != s->pending.end()) {
                            complete = it->second;
                            held = true;
                        }
                    }
                    if (!held) {   // the session ended between the two: its error
                        complete.set_value(MqttAck{0, 0, {}, {}, _ended(s)});
                    }
                    // rules-lint: ok short: a PUBREL
                    MqttPacket rel;
                    rel.type = packet::pubrel;
                    rel.id = pid;
                    if (auto w2 = co_await mqtt_send(s, mqtt_encode(rel, s->level)); !w2) {
                        mqtt_unregister(*s, pid);
                        result = unexpected(w2.error());
                    } else {
                        MqttAck c = co_await mqtt_wait(s, complete, pid);
                        if (c.error) {
                            result = unexpected(*c.error);
                        } else if (c.type != packet::pubcomp) {
                            // a second PUBREC (the reader kept the identifier again), or another packet
                            // in place of PUBCOMP: the exchange broken, never taken as completed
                            if (c.type == packet::pubrec && c.reason < 0x80) {
                                mqtt_unregister(*s, pid);
                            }
                            result = unexpected(mqtt_error(errc::protocol_error, "mqtt publish", 0x82));
                        } else if (c.reason >= 0x80) {
                            result = unexpected(mqtt_error(errc::publish_refused, "mqtt publish", c.reason, c.reason_string));
                        }
                    }
                }
            } else if (a.type != packet::puback) {
                result = unexpected(mqtt_error(errc::protocol_error, "mqtt publish", 0x82));
                if (a.type == packet::pubrec) {   // a PUBREC for QoS 1: the reader kept the identifier, let go here
                    mqtt_unregister(*s, pid);
                }
            }
        }
        permits->sem.release();
        co_return result;
    }

    auto client::_co_subscribe_one(tracked_ptr<detail::MqttClientState> s, string filter, mqtt::qos q) noexcept -> async::task<expected<mqtt::qos, io::error>> {
        vector<subscription> one;
        subscription sub;
        sub.filter = filter;
        sub.qos = q;
        one.push_back(sub);
        auto r = co_await _co_subscribe(s, std::move(one));
        if (!r) {
            co_return unexpected(r.error());
        }
        co_return (*r)[0];
    }

    auto client::_co_subscribe(tracked_ptr<detail::MqttClientState> s, vector<subscription> subs) noexcept -> async::task<expected<vector<mqtt::qos>, io::error>> {
        using namespace detail;
        if (subs.empty()) {
            co_return vector<mqtt::qos>();
        }
        for (auto& x : subs) {
            if (!mqtt_filter_valid(x.filter.as_string_view())) {
                co_return unexpected(mqtt_error(errc::topic_invalid, "mqtt subscribe", x.filter));
            }
        }
        // one SUBSCRIBE per identifier
        vector<mqtt::qos> granted(subs.size(), mqtt::qos::at_most_once);
        optional<io::error> refused;
        size_t done = 0;
        vector<bool> sent(subs.size(), false);
        while (done < subs.size()) {
            uint32_t ident = 0;
            bool first = true;
            // rules-lint: ok the program's SUBSCRIBE, held for the call it awaits
            MqttPacket p;
            p.type = packet::subscribe;
            vector<size_t> which;
            for (size_t i = 0; i < subs.size(); ++i) {
                if (sent[i]) {
                    continue;
                }
                if (first) {
                    ident = subs[i].identifier;
                    first = false;
                } else if (subs[i].identifier != ident) {
                    continue;
                }
                sent[i] = true;
                which.push_back(i);
                const subscription& x = subs[i];
                uint8_t o = uint8_t(x.qos) | (x.no_local ? 0x04 : 0) | (x.retain_as_published ? 0x08 : 0) | uint8_t(uint8_t(x.retain_handling) << 4);
                p.subs.push_back(MqttSub{std::string(x.filter.as_string_view()), o});
            }
            if (ident && s->level >= 5) {
                p.props.subscription_ids.push_back(ident);
            }
            done += which.size();
            async::promise<MqttAck> ack;
            p.id = mqtt_register(*s, ack);
            if (auto w = co_await mqtt_send(s, mqtt_encode(p, s->level)); !w) {
                mqtt_unregister(*s, p.id);   // packet_too_large leaves the session up: the identifier free again
                co_return unexpected(w.error());
            }
            MqttAck a = co_await mqtt_wait(s, ack, p.id);
            if (a.error) {
                co_return unexpected(*a.error);
            }
            if (a.type == packet::pubrec && a.reason < 0x80) {
                mqtt_unregister(*s, p.id);   // a PUBREC for it: the reader kept the identifier
            }
            if (a.type != packet::suback || a.reasons.size() != which.size()) {
                co_return unexpected(mqtt_error(errc::protocol_error, "mqtt subscribe", 0x82));
            }
            for (size_t k = 0; k < which.size(); ++k) {
                uint8_t r = a.reasons[k];
                if (r >= 0x80) {
                    if (!refused) {
                        refused = mqtt_error(errc::subscribe_refused, "mqtt subscribe", r, a.reason_string);
                    }
                } else {
                    granted[which[k]] = mqtt::qos(r > 2 ? 2 : r);
                }
            }
        }
        if (refused) {
            co_return unexpected(*refused);
        }
        co_return granted;
    }

    auto client::_co_unsubscribe(tracked_ptr<detail::MqttClientState> s, vector<string> filters) noexcept -> async::task<expected<void, io::error>> {
        using namespace detail;
        if (filters.empty()) {
            co_return expected<void, io::error>();
        }
        // rules-lint: ok the program's UNSUBSCRIBE, held for the call it awaits
        MqttPacket p;
        p.type = packet::unsubscribe;
        for (auto& f : filters) {
            if (!mqtt_filter_valid(f.as_string_view())) {
                co_return unexpected(mqtt_error(errc::topic_invalid, "mqtt unsubscribe", f));
            }
            p.filters.push_back(std::string(f.as_string_view()));
        }
        async::promise<MqttAck> ack;
        p.id = mqtt_register(*s, ack);
        if (auto w = co_await mqtt_send(s, mqtt_encode(p, s->level)); !w) {
            mqtt_unregister(*s, p.id);
            co_return unexpected(w.error());
        }
        MqttAck a = co_await mqtt_wait(s, ack, p.id);
        if (a.error) {
            co_return unexpected(*a.error);
        }
        if (a.type == packet::pubrec && a.reason < 0x80) {
            mqtt_unregister(*s, p.id);
        }
        if (a.type != packet::unsuback) {
            co_return unexpected(mqtt_error(errc::protocol_error, "mqtt unsubscribe", 0x82));
        }
        for (uint8_t r : a.reasons) {
            if (r >= 0x80) {
                co_return unexpected(mqtt_error(errc::subscribe_refused, "mqtt unsubscribe", r, a.reason_string));
            }
        }
        co_return expected<void, io::error>();
    }

    auto client::_co_receive(tracked_ptr<detail::MqttClientState> s) noexcept -> async::task<expected<message, io::error>> {
        auto m = co_await s->incoming.receive();
        if (!m) {
            co_return unexpected(_ended(s));
        }
        co_return std::move(*m);
    }

    auto client::_co_disconnect(tracked_ptr<detail::MqttClientState> s) noexcept -> async::task<expected<void, io::error>> {
        using namespace detail;
        if (s->closed.load()) {
            co_return unexpected(_ended(s));
        }
        // rules-lint: ok short: a DISCONNECT
        MqttPacket p;
        p.type = packet::disconnect;
        auto w = co_await mqtt_send(s, mqtt_encode(p, s->level));
        mqtt_end(*s, io::error(io::errc::closed, "mqtt", string()));
        co_return w;
    }
}

namespace sgcl::inline v1::net::mqtt {
    // The forms of the payload (DESIGN 1037): a family's slice made at the
    // call, a span or a text without an owner copied once into a payload of
    // its own (net/detail/payload.h); the message made at the call, before
    // the task: an asynchronous form keeps nothing of the caller's frame
    auto client::_async_publish(const string& topic, const slice<const byte>& payload, mqtt::qos q, bool retain) const
        -> async::task<expected<void, io::error>> {
        return _co_publish(_session(), message(topic, payload, q, retain));
    }

    auto client::async_publish(const string& topic, span<const byte> payload, mqtt::qos q, bool retain) const -> async::task<expected<void, io::error>> {
        return _async_publish(topic, net::detail::payload_of(payload), q, retain);
    }

    auto client::async_publish(const string& topic, string_view payload, mqtt::qos q, bool retain) const -> async::task<expected<void, io::error>> {
        return _async_publish(topic, net::detail::payload_of(std::string_view(payload)), q, retain);
    }

    // The synchronous forms lend the caller's bytes (DESIGN 1037 Q2): the
    // PUBLISH is encoded of them by the task this call waits for, its
    // message a head without a payload; no copy of the payload but the
    // packet's
    auto client::_publish_lent(const string& topic, span<const byte> payload, mqtt::qos q, bool retain) const -> expected<void, io::error> {
        return _co_publish(_session(), message(topic, slice<const byte>(), q, retain), payload).wait();
    }

    auto client::publish(const string& topic, span<const byte> payload, mqtt::qos q, bool retain) const -> expected<void, io::error> {
        return _publish_lent(topic, payload, q, retain);
    }

    auto client::publish(const string& topic, string_view payload, mqtt::qos q, bool retain) const -> expected<void, io::error> {
        return _publish_lent(topic, span<const byte>(reinterpret_cast<const byte*>(payload.data()), payload.size()), q, retain);
    }

    auto client::async_publish(const message& m) const -> async::task<expected<void, io::error>> {
        return _co_publish(_session(), m);
    }

    auto client::async_unsubscribe(const string& filter) const -> async::task<expected<void, io::error>> {
        const auto& s = _session();
        vector<string> one;
        one.push_back(filter);
        return _co_unsubscribe(s, std::move(one));
    }

    auto client::async_unsubscribe(vector<string> filters) const -> async::task<expected<void, io::error>> {
        return _co_unsubscribe(_session(), std::move(filters));
    }

    auto client::_link_stop(async::stop_token from, async::stop_source to) noexcept -> async::task<void> {
        auto t = to.token();
        co_await async::select(from.on_stop([&] { to.request_stop(); }), t.on_stop([] {}));
    }
}
