//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::snmp's notifications: traps and informs received (RFC 3416 §4.2.6,
// §4.2.7; RFC 3414 §3.2: a trap's sender is the authoritative engine, an
// inform's receiver is) and sent
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/snmp/client.h>
#include <sgcl/net/snmp/notification.h>
#include <sgcl/net/snmp/value.h>
#include <sgcl/net/socket.h>
#include <src/crypto/detail/key_gate.h>
#include <src/net/snmp/detail/ber.h>
#include <src/net/snmp/detail/client.h>
#include <src/net/snmp/detail/message.h>
#include <src/net/snmp/detail/notification.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/weak_ptr.h>
#include <sgcl/crypto/random.h>
#include <sgcl/net/error.h>
#include <sgcl/time/datetime.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace sgcl::inline v1::net::snmp::detail {
    SGCL_API constinit std::atomic<int> snmp_receiver_readers{0};

    namespace {
        constexpr oid SysUpTime("1.3.6.1.2.1.1.3.0");
        constexpr oid TrapOid("1.3.6.1.6.3.1.1.4.1.0");
        constexpr oid UsmUnsupported("1.3.6.1.6.3.15.1.1.1.0");
        constexpr oid UsmNotInTime("1.3.6.1.6.3.15.1.1.2.0");
        constexpr oid UsmUnknownUsers("1.3.6.1.6.3.15.1.1.3.0");
        constexpr oid UsmUnknownEngines("1.3.6.1.6.3.15.1.1.4.0");
        constexpr oid UsmWrongDigests("1.3.6.1.6.3.15.1.1.5.0");
        constexpr oid UsmDecryption("1.3.6.1.6.3.15.1.1.6.0");

        int64_t now_ns() noexcept {
            return time::detail::now_nanos();
        }

        const int64_t ProcessStart = time::detail::now_nanos();

        uint32_t seconds_since(int64_t start) noexcept {
            const int64_t s = (now_ns() - start) / 1000000000;
            return s < 0 ? 0 : s > SnmpMaxInt ? uint32_t(SnmpMaxInt) : uint32_t(s);
        }

        // RFC 3416 §4.2.6: sysUpTime.0 and snmpTrapOID.0 first; the rest the notification's variables
        bool fill(const SnmpPdu& p, notification& out) {
            if (p.bindings.size() < 2 || p.bindings[0].name != SysUpTime || p.bindings[1].name != TrapOid || p.bindings[0].value.type() != snmp::type::timeticks) {
                return false;
            }
            auto trap = p.bindings[1].value.as_oid();
            if (!trap) {
                return false;
            }
            out.uptime = uint32_t(*p.bindings[0].value.as_unsigned());
            out.trap = *trap;
            out.variables.clear();
            for (size_t i = 2; i < p.bindings.size(); ++i) {
                out.variables.push_back(p.bindings[i]);
            }
            return true;
        }

        std::vector<uint8_t> report(const SnmpReceiverState& st, const SnmpV3Head& h, const oid& counter, uint8_t level, const UsmKeys* keys) {
            SnmpV3 m;
            m.msg_id = h.msg_id;
            m.max_size = int32_t(SnmpMaxMessage);
            m.flags = level;
            m.engine_id = st.engine_id;
            m.boots = 1;
            m.time = seconds_since(st.start_ns);
            m.user = h.user;
            m.context_engine = st.engine_id;
            m.pdu.type = ber::report;
            m.pdu.bindings.push_back(variable{counter, value::counter32(uint32_t(st.dropped.load(std::memory_order_relaxed)))});
            return v3_encode(m, keys, 0);
        }

        bool v2c(SnmpReceiverState& st, const uint8_t* in, size_t n, notification& out, std::vector<uint8_t>& reply) {
            std::string community;
            SnmpPdu p;
            if (st.communities.empty() || !v2c_decode(in, n, community, p) || std::find(st.communities.begin(), st.communities.end(), community) == st.communities.end()) {
                return false;
            }
            if ((p.type != ber::trap && p.type != ber::inform) || !fill(p, out)) {
                return false;
            }
            out.inform = p.type == ber::inform;
            out.community = string(community);
            if (out.inform) {
                SnmpPdu r;
                r.type = ber::response;
                r.request_id = p.request_id;
                r.bindings = p.bindings;
                reply = v2c_encode(community, r);
            }
            return true;
        }

        // An inform: this receiver the authoritative engine (RFC 3414 §3.2 3-8 as an agent does)
        bool inform(SnmpReceiverState& st, const uint8_t* in, size_t n, const SnmpV3Head& h, const SnmpReceiverUser* u, notification& out, std::vector<uint8_t>& reply) {
            if (h.engine_id != st.engine_id) {
                reply = report(st, h, UsmUnknownEngines, 0, nullptr);   // discovery
                return false;
            }
            if (!u) {
                reply = report(st, h, UsmUnknownUsers, 0, nullptr);
                return false;
            }
            const uint8_t level = h.flags & (SnmpFlagAuth | SnmpFlagPriv);
            const uint8_t user_level = u->auth == snmp::auth::none ? 0 : uint8_t(SnmpFlagAuth | (u->privacy != snmp::privacy::none ? SnmpFlagPriv : 0));
            if (level != user_level) {
                reply = report(st, h, UsmUnsupported, 0, nullptr);
                return false;
            }
            if (level & SnmpFlagAuth) {
                if (!v3_authentic(in, n, h, u->own)) {
                    reply = report(st, h, UsmWrongDigests, 0, nullptr);
                    return false;
                }
                const int64_t skew = int64_t(h.time) - int64_t(seconds_since(st.start_ns));
                if (h.boots != 1 || skew > int64_t(SnmpTimeWindow) || skew < -int64_t(SnmpTimeWindow)) {
                    reply = report(st, h, UsmNotInTime, SnmpFlagAuth, &u->own);
                    return false;
                }
            }
            SnmpV3 v;
            if (!v3_scoped(h, level ? &u->own : nullptr, v)) {
                if (h.encrypted) {
                    reply = report(st, h, UsmDecryption, SnmpFlagAuth, &u->own);
                }
                return false;
            }
            if (v.pdu.type != ber::inform || !fill(v.pdu, out)) {
                return false;
            }
            SnmpV3 m;
            m.msg_id = h.msg_id;
            m.max_size = int32_t(SnmpMaxMessage);
            m.flags = level;
            m.engine_id = st.engine_id;
            m.boots = 1;
            m.time = seconds_since(st.start_ns);
            m.user = h.user;
            m.context_engine = v.context_engine;
            m.context_name = v.context_name;
            m.pdu.type = ber::response;
            m.pdu.request_id = v.pdu.request_id;
            m.pdu.bindings = v.pdu.bindings;
            uint64_t salt = 0;
            crypto::random::fill(span<byte>(reinterpret_cast<byte*>(&salt), sizeof salt));
            reply = v3_encode(m, level ? &u->own : nullptr, salt);
            out.inform = true;
            out.user = string(h.user);
            out.engine_id = snmp_owned(h.engine_id);
            out.context = string(v.context_name);
            return true;
        }

        // A trap: its sender the authoritative engine; its keys localized to the sender's engine, its time kept
        // (RFC 3414 §3.2 7b)
        bool trap(SnmpReceiverState& st, const uint8_t* in, size_t n, const SnmpV3Head& h, const SnmpReceiverUser* u, notification& out) {
            const uint8_t level = h.flags & (SnmpFlagAuth | SnmpFlagPriv);
            if (!u || h.engine_id.size() < 5) {
                return false;
            }
            const uint8_t user_level = u->auth == snmp::auth::none ? 0 : uint8_t(SnmpFlagAuth | (u->privacy != snmp::privacy::none ? SnmpFlagPriv : 0));
            if (level != user_level) {
                return false;
            }
            SnmpV3 v;
            if (level == 0) {
                if (!v3_scoped(h, nullptr, v)) {
                    return false;
                }
            } else {
                UsmKeys keys;
                bool known = false;
                uint32_t boots = 0, time = 0;
                {
                    std::lock_guard<std::mutex> g(st.lock);
                    for (const auto& e : st.senders) {
                        if (e.engine_id == h.engine_id && e.user == u->name) {
                            keys = e.keys;
                            boots = e.boots;
                            time = e.time;
                            known = true;
                            break;
                        }
                    }
                }
                if (!known) {
                    // the authentication key alone before the MAC is checked (one hash of Ku, engine id, Ku); the
                    // privacy key only for a trap that authenticated: the Reeder extension of aes192_cisco and
                    // aes256_cisco hashes a megabyte per key, which a spoofed trap must never cost. Kept only once
                    // the trap authenticates, so a flood of made-up engine ids holds nothing
                    keys.auth = u->auth;
                    keys.privacy = u->privacy;
                    keys.auth_key = usm_localize(u->auth, u->auth_ku, h.engine_id.data(), h.engine_id.size());
                }
                if (!v3_authentic(in, n, h, keys)) {
                    return false;
                }
                if (known && (h.boots == uint32_t(SnmpMaxInt) || h.boots < boots || (h.boots == boots && uint64_t(h.time) + SnmpTimeWindow < time))) {
                    return false;   // older than the latest this sender sent: a replay
                }
                if (!known && u->privacy != snmp::privacy::none) {
                    keys.priv_key = usm_priv_key(u->auth, u->privacy, u->priv_ku, h.engine_id.data(), h.engine_id.size());
                }
                if (!v3_scoped(h, &keys, v)) {
                    return false;
                }
                std::lock_guard<std::mutex> g(st.lock);
                ++st.datagrams;
                auto it = std::find_if(st.senders.begin(), st.senders.end(), [&](const SnmpSenderEngine& e) {
                    return e.engine_id == h.engine_id && e.user == u->name;
                });
                if (it == st.senders.end()) {
                    if (st.senders.size() >= SnmpReceiverEngines) {
                        it = std::min_element(st.senders.begin(), st.senders.end(), [](const SnmpSenderEngine& a, const SnmpSenderEngine& b) {
                            return a.used < b.used;
                        });
                    } else {
                        st.senders.emplace_back();
                        it = st.senders.end() - 1;
                    }
                    it->engine_id = h.engine_id;
                    it->user = u->name;
                    it->keys = keys;
                    it->boots = 0;
                    it->time = 0;
                }
                if (h.boots > it->boots || (h.boots == it->boots && h.time > it->time)) {
                    it->boots = h.boots;
                    it->time = h.time;
                    it->time_at = now_ns();
                }
                it->used = st.datagrams;
            }
            if (v.pdu.type != ber::trap || !fill(v.pdu, out)) {
                return false;
            }
            out.inform = false;
            out.user = string(h.user);
            out.engine_id = snmp_owned(h.engine_id);
            out.context = string(v.context_name);
            return true;
        }

        // One datagram, read with the receiver held for this call alone (a
        // frame of its own: the reader's frame keeps nothing of the receiver
        // across its waits, RULES 3.5): its notification queued, its answer
        // in `reply`; false when the receiver is gone
        SGCL_NOINLINE bool reader_take(const weak_ptr<SnmpReceiverState>& weak, const vector<byte>& in, const net::udp::datagram& d, std::vector<uint8_t>& reply) {
            tracked_ptr<SnmpReceiverState> st = weak.lock();
            if (!st) {
                return false;
            }
            notification n;
            reply.clear();
            {
                // the keys read under a use: a receiver closed meanwhile has
                // zeroed them and takes nothing more
                const crypto::detail::KeyUse<SnmpReceiverState> use(*st);
                if (!use || d.truncated || !snmp_receive(*st, reinterpret_cast<const uint8_t*>(in.data()), d.size, d.from, n, reply)) {
                    return true;
                }
            }
            if (!st->queue.try_send(n)) {
                (void)st->queue.try_receive();   // the oldest goes
                st->dropped.fetch_add(1, std::memory_order_relaxed);
                (void)st->queue.try_send(std::move(n));
            }
            return true;
        }

        // A receive that failed: true when the reader ends. A closed socket
        // (close()) ends it, the receiver's queue closed while it is held; a
        // deadline passed is the reader's look: a receiver still held gets the
        // next deadline, a receiver gone ends it; any other failure reads on
        SGCL_NOINLINE bool reader_failed(const weak_ptr<SnmpReceiverState>& weak, const net::udp::socket& sock, time_point& look) {
            tracked_ptr<SnmpReceiverState> st = weak.lock();
            if (sock.is_closed() || (st && st->closed.load())) {
                if (st) {
                    st->queue.close();
                }
                return true;
            }
            const time_point now = sgcl::clock::now();
            if (now < look) {
                return false;
            }
            if (!st) {
                return true;
            }
            look = now + SnmpReceiverLook;
            sock.set_read_deadline(look);
            return false;
        }

        // The receiver's reader: holds its receiver by weak_ptr (DESIGN 1017),
        // so a receiver the program dropped without close() is collected; the
        // reader sees it gone at its next look (a read deadline once a
        // second) or its next datagram, closes the socket itself and ends
        async::task<> read_all(weak_ptr<SnmpReceiverState> weak, net::udp::socket sock) {
            snmp_receiver_readers.fetch_add(1, std::memory_order_relaxed);
            vector<byte> in(SnmpMaxMessage + 1);
            // rules-lint: ok an answer to one datagram, at most SnmpMaxMessage; the reader's waits end at SnmpReceiverLook (set_read_deadline above)
            std::vector<uint8_t> reply;
            time_point look = sgcl::clock::now() + SnmpReceiverLook;
            sock.set_read_deadline(look);
            for (;;) {
                auto d = co_await sock.async_receive_from(in.as_slice());
                if (!d) {
                    if (reader_failed(weak, sock, look)) {
                        break;
                    }
                    continue;
                }
                if (!reader_take(weak, in, *d, reply)) {
                    break;
                }
                if (!reply.empty()) {
                    (void)co_await sock.async_send_to(snmp_owned(reply).as_slice(), d->from);
                }
            }
            (void)sock.close();   // the reader's own end lets go of the socket (RULES 3.13), not a destructor
            snmp_receiver_readers.fetch_sub(1, std::memory_order_relaxed);
        }
    }

    bool snmp_receive(SnmpReceiverState& st, const uint8_t* in, size_t n, const endpoint& from, notification& out, std::vector<uint8_t>& reply) {
        out.from = from;
        const int version = message_version(in, n);
        bool taken = false;
        if (version == 1) {
            taken = v2c(st, in, n, out, reply);
        } else if (version == 3) {
            SnmpV3Head h;
            if (v3_parse(in, n, h)) {
                const SnmpReceiverUser* u = nullptr;
                for (const auto& x : st.users) {
                    if (x.name == h.user) {
                        u = &x;
                        break;
                    }
                }
                // an inform asks for an answer (reportable); a trap does not
                taken = (h.flags & SnmpFlagReportable) ? inform(st, in, n, h, u, out, reply) : trap(st, in, n, h, u, out);
            }
        }
        if (!taken && reply.empty()) {
            st.dropped.fetch_add(1, std::memory_order_relaxed);
        }
        return taken;
    }

    int64_t snmp_process_start() noexcept {
        return ProcessStart;
    }

    std::vector<uint8_t> snmp_random_engine_id() {
        // RFC 3411 §5: the first bit set, the enterprise number (the arc of
        // encoding::sgcl_arc) in the 31 bits after it, big-endian
        constexpr uint32_t first = 0x80000000u | EngineEnterprise;
        std::vector<uint8_t> id = {uint8_t(first >> 24), uint8_t(first >> 16), uint8_t(first >> 8), uint8_t(first), EngineIdOctets, 0, 0, 0, 0, 0, 0, 0, 0};
        crypto::random::fill(span<byte>(reinterpret_cast<byte*>(id.data() + 5), 8));
        return id;
    }

    // rules-lint: ok short: an engine id
    async::task<expected<void, io::error>> snmp_notify_from(string target, oid trap_oid, vector<variable> variables, notify_options o, std::vector<uint8_t> engine_id, uint32_t boots,
                                                            int64_t start_ns) noexcept {
        // rules-lint: ok short: an op's name
        const std::string op = o.inform ? "snmp inform" : "snmp trap";
        if (o.user.name.empty() || !trap_oid || variables.size() + 2 > SnmpMaxBindings) {
            co_return unexpected(net::detail::system_error(EINVAL, string(op), target));
        }
        SnmpPdu p;
        p.type = o.inform ? ber::inform : ber::trap;
        p.bindings.push_back(variable{SysUpTime, value::timeticks(uint32_t((now_ns() - start_ns) / 10000000))});
        p.bindings.push_back(variable{TrapOid, value::object_id(trap_oid)});
        for (const variable& v : variables) {
            if (!v.name || v.value.is_exception()) {
                co_return unexpected(net::detail::system_error(EINVAL, string(op), target));
            }
            p.bindings.push_back(v);
        }
        if (o.inform) {
            // the receiver authoritative: its engine discovered, then the inform until its Response
            options c;
            c.user = o.user;
            c.context = o.context;
            c.timeout = o.timeout;
            c.retries = o.retries;
            c.stop = o.stop;
            auto s = co_await snmp_open(target, 162, std::move(c), op);
            if (!s) {
                co_return unexpected(s.error());
            }
            auto r = co_await snmp_exchange(*s, std::move(p), op);
            if (!r) {
                co_return unexpected(r.error());
            }
            co_return expected<void, io::error>();
        }
        // a trap: this engine authoritative, sent once
        if (engine_id.size() < 5 || engine_id.size() > SnmpMaxEngineId) {
            co_return unexpected(net::detail::system_error(EINVAL, string(op), target));
        }
        SnmpClientState keys;
        if (auto bad = snmp_user_keys(keys, o.user, op.c_str())) {
            co_return unexpected(*bad);
        }
        UsmKeys k;
        k.auth = o.user.auth;
        k.privacy = o.user.privacy;
        if (k.auth != snmp::auth::none) {
            k.auth_key = usm_localize(k.auth, keys.auth_ku, engine_id.data(), engine_id.size());
        }
        if (k.privacy != snmp::privacy::none) {
            k.priv_key = usm_priv_key(k.auth, k.privacy, keys.priv_ku, engine_id.data(), engine_id.size());
        }
        // rules-lint: ok the program's notification, held for the call it awaits
        SnmpV3 m;
        m.msg_id = snmp_random_id();
        m.max_size = int32_t(SnmpMaxMessage);
        m.flags = snmp_level(keys);
        m.engine_id = engine_id;
        m.boots = boots;
        m.time = seconds_since(start_ns);
        m.user = keys.user;
        m.context_engine = engine_id;
        m.context_name = std::string(o.context.as_string_view());
        p.request_id = snmp_random_id();
        m.pdu = std::move(p);
        uint64_t salt = 0;
        crypto::random::fill(span<byte>(reinterpret_cast<byte*>(&salt), sizeof salt));
        // rules-lint: ok the program's notification, encoded, held for the call it awaits
        std::vector<uint8_t> bytes = v3_encode(m, &k, salt);
        if (bytes.size() > SnmpMaxMessage) {
            co_return unexpected(net::detail::system_error(EMSGSIZE, string(op), target));
        }
        // rules-lint: ok the program's target, held for the call it awaits
        std::string address(target.as_string_view());
        if (auto hp = net::detail::split_host_port(address); !hp || hp->host.empty() || hp->port.empty()) {
            address += ":162";
        }
        auto u = co_await net::udp::async_connect(string(address));
        if (!u) {
            co_return unexpected(u.error());
        }
        auto w = co_await u->async_send(snmp_owned(bytes).as_slice());
        (void)u->close();
        if (!w) {
            co_return unexpected(w.error());
        }
        co_return expected<void, io::error>();
    }
}

namespace sgcl::inline v1::net::snmp {
    expected<trap_receiver, io::error> trap_receiver::listen(const string& address, const receiver_options& o) {
        return async_listen(address, o).wait();
    }

    async::task<expected<trap_receiver, io::error>> trap_receiver::async_listen(string address, receiver_options o) noexcept {
        tracked_ptr<detail::SnmpReceiverState> st = make_tracked<detail::SnmpReceiverState>(o.queue);
        for (const string& c : o.communities) {
            st->communities.push_back(std::string(c.as_string_view()));
        }
        if (o.engine_id.empty()) {
            st->engine_id = detail::snmp_random_engine_id();
        } else if (o.engine_id.size() < 5 || o.engine_id.size() > detail::SnmpMaxEngineId) {
            co_return unexpected(net::detail::system_error(EINVAL, "snmp listen", "an engine id of 5 to 32 bytes"));
        } else {
            st->engine_id.assign(reinterpret_cast<const uint8_t*>(o.engine_id.data()), reinterpret_cast<const uint8_t*>(o.engine_id.data()) + o.engine_id.size());
        }
        for (const snmp::user& u : o.users) {
            detail::SnmpClientState keys;
            if (auto bad = detail::snmp_user_keys(keys, u, "snmp listen")) {
                co_return unexpected(*bad);
            }
            detail::SnmpReceiverUser r;
            r.name = keys.user;
            r.auth = u.auth;
            r.privacy = u.privacy;
            r.auth_ku = keys.auth_ku.clone();
            r.priv_ku = keys.priv_ku.clone();
            r.own.auth = u.auth;
            r.own.privacy = u.privacy;
            if (u.auth != snmp::auth::none) {
                r.own.auth_key = detail::usm_localize(u.auth, keys.auth_ku, st->engine_id.data(), st->engine_id.size());
            }
            if (u.privacy != snmp::privacy::none) {
                r.own.priv_key = detail::usm_priv_key(u.auth, u.privacy, keys.priv_ku, st->engine_id.data(), st->engine_id.size());
            }
            st->users.push_back(std::move(r));
        }
        auto u = co_await net::udp::async_bind(address);
        if (!u) {
            co_return unexpected(u.error());
        }
        st->socket = *u;
        st->start_ns = time::detail::now_nanos();
        async::go(detail::read_all(weak_ptr<detail::SnmpReceiverState>(st), st->socket));   // detached: it ends by close() or with its receiver
        co_return trap_receiver(st);
    }

    const tracked_ptr<detail::SnmpReceiverState>& trap_receiver::_state() const {
        return io::detail::held(_s, "net::snmp::trap_receiver");
    }

    expected<notification, io::error> trap_receiver::receive() const {
        return async_receive().wait();
    }

    async::task<expected<notification, io::error>> trap_receiver::async_receive() const {
        const tracked_ptr<detail::SnmpReceiverState>& state = _state();   // an empty handle: logic_error here
        return [](tracked_ptr<detail::SnmpReceiverState> st) -> async::task<expected<notification, io::error>> {
            auto n = co_await st->queue.receive();
            if (!n) {
                co_return unexpected(net::detail::net_error(net::errc::server_closed, "snmp receive", st->socket.local_endpoint().to_string()));
            }
            co_return std::move(*n);
        }(state);
    }

    void trap_receiver::close() const {
        const tracked_ptr<detail::SnmpReceiverState>& state = _state();   // an empty handle: logic_error here
        state->closed.store(true);
        (void)state->socket.close();
        // the users' and senders' keys zeroed: at once, or by the datagram's
        // read running beside this (RULES 3.17, DESIGN 1101's form)
        crypto::detail::close_keys(*state);
    }

    endpoint trap_receiver::local_endpoint() const {
        const tracked_ptr<detail::SnmpReceiverState>& state = _state();   // an empty handle: logic_error here
        return state->socket.local_endpoint();
    }

    uint64_t trap_receiver::dropped() const {
        const tracked_ptr<detail::SnmpReceiverState>& state = _state();   // an empty handle: logic_error here
        return state->dropped.load(std::memory_order_relaxed);
    }

    vector<byte> trap_receiver::engine_id() const {
        const tracked_ptr<detail::SnmpReceiverState>& state = _state();   // an empty handle: logic_error here
        return detail::snmp_owned(state->engine_id);
    }

    expected<void, io::error> notify(const string& target, const oid& trap, const vector<variable>& variables, const notify_options& o) {
        return async_notify(target, trap, variables, o).wait();
    }

    async::task<expected<void, io::error>> async_notify(string target, oid trap, vector<variable> variables, notify_options o) noexcept {
        std::vector<uint8_t> id;
        if (o.engine_id.empty()) {
            auto p = process_engine_id();
            id.assign(reinterpret_cast<const uint8_t*>(p.data()), reinterpret_cast<const uint8_t*>(p.data()) + p.size());
        } else {
            id.assign(reinterpret_cast<const uint8_t*>(o.engine_id.data()), reinterpret_cast<const uint8_t*>(o.engine_id.data()) + o.engine_id.size());
        }
        const uint32_t boots = o.engine_boots;
        return detail::snmp_notify_from(std::move(target), trap, std::move(variables), std::move(o), std::move(id), boots, detail::snmp_process_start());
    }

    vector<byte> process_engine_id() {
        static const std::vector<uint8_t> id = detail::snmp_random_engine_id();
        return detail::snmp_owned(id);
    }
}
