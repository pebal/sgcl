//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::dtls: the client's and the server's associations over UDP, each
// run by a task of its own around its engine (src/net/tls/detail/dtls.h);
// the listener's demultiplexing and stateless cookies
#include <sgcl/async/coroutine.h>
#include <sgcl/async/mutex.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/dtls.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/socket.h>
#include <sgcl/net/tls.h>
#include <src/net/dtls_state.h>
#include <src/net/tls/detail/dtls.h>
#include <src/net/tls/detail/dtls_record.h>
#include <src/net/tls/detail/handshake.h>
#include <src/net/tls/detail/schedule.h>
#include <src/net/tls/detail/server_handshake.h>
#include <src/net/tls/detail/session.h>
#include <src/net/tls/detail/types.h>
#include <src/net/tls/error_state.h>
#include <src/net/tls_state.h>
#include <src/net/detail/deadline.h>
#include <src/net/detail/lent.h>
#include <sgcl/async/select.h>
#include <sgcl/async/timeout.h>
#include <sgcl/async/timer.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/hmac.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/net/error.h>
#include <sgcl/time/datetime.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <deque>
#include <iterator>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace sgcl::inline v1::net::dtls::detail {
    namespace {
        namespace td = sgcl::net::tls::detail;

        int64_t now_ns() noexcept {
            return int64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(sgcl::clock::now().time_since_epoch()).count());
        }

        time_point point_of(int64_t ns) noexcept {
            return time_point(std::chrono::duration_cast<time_point::duration>(std::chrono::nanoseconds(ns)));
        }

        int64_t wall_seconds() noexcept {
            return time::detail::now_nanos() / 1000000000;
        }

        vector<byte> owned(const std::vector<uint8_t>& b) {
            vector<byte> v(b.size());
            sgcl::detail::copy_bytes(v.data(), b.data(), b.size());
            return v;
        }

        // The error of an engine that failed: the certificate's, its own alert's, the peer's
        io::error error_of(const td::DtlsEngine& e, const char* op, const string& what) {
            if (e.verify_reason() != crypto::x509::reason::none) {
                return td::certificate_error(e.verify_reason(), string(op), what);
            }
            const td::Alert a = e.alert() ? *e.alert() : td::Alert{td::AlertDescription::internal_error, 0, nullptr};
            if (e.peer_failed()) {
                return td::remote_error(a.description, string(op), what);
            }
            if (a.what && std::string_view(a.what).starts_with("DANE:")) {
                return td::local_error(a.description, string(op), string::concat(what, ": ", string(a.what)));
            }
            return td::local_error(a.description, string(op), what);
        }

        // The datagrams the engine made, sent to the peer
        // rules-lint: ok one step's datagrams; the suspensions are sends to a UDP socket, which no peer holds open
        async::task<> send_out(tracked_ptr<DtlsConnectionState> s, std::vector<std::vector<uint8_t>> out) {
            for (auto& d : out) {
                const span<const byte> b(reinterpret_cast<const byte*>(d.data()), d.size());   // lent: the frame's `out` (DESIGN 827)
                if (s->server) {
                    (void)co_await net::detail::async_lent_send_to(s->socket, b, s->peer);
                } else {
                    (void)co_await net::detail::async_lent_send(s->socket, b);
                }
                crypto::detail::secure_zero(d.data(), d.size());
            }
        }

        // What the engine holds for others taken under the lock: its datagrams, its messages, its end
        struct Taken {
            std::vector<std::vector<uint8_t>> out;
            std::deque<std::vector<uint8_t>> app;
            td::DtlsStatus status = td::DtlsStatus::handshaking;
            int64_t deadline = 0;
        };

        Taken take(DtlsConnectionState& s) {
            Taken t;
            auto& e = *s.engine;
            t.out.swap(e.out);
            t.app.swap(e.app);
            t.status = e.status();
            t.deadline = e.deadline();
            if ((t.status == td::DtlsStatus::failed) && !s.error) {
                s.error = error_of(e, "dtls", s.describe);
            }
            return t;
        }

        void settle(DtlsConnectionState& s, bool established) {
            if (!s.settled_once.exchange(true)) {
                s.settled->set_value(established);
            }
        }

        // A server's place given back (under the listener's lock), with its address's: once, whichever way its
        // handshake ends (established, failed, timed out, replaced by its peer's new one, the association closed or
        // its task ended)
        void release_handshake(DtlsListenerState& l, DtlsConnectionState& s) noexcept {
            if (s.in_handshake) {
                s.in_handshake = false;
                --l.handshaking;
                if (s.place.is_valid()) {
                    l.addresses.leave(s.place);
                    s.place = ip_address();
                }
            }
        }

        // The address a peer's place counts under (DESIGN 1077, as tls::listen's, DESIGN 1073): its IP address
        // without the port, an IPv4-mapped one as its IPv4 address (a client counts once, on a listener of both
        // stacks or of IPv4); none (!is_valid()) when the share is zero or the peer has no IP address
        ip_address place_of(const DtlsListenerState& l, const endpoint& from) noexcept {
            if (!l.max_handshakes_per_address) {
                return ip_address();
            }
            const ip_address a = from.address().unmap();
            return a.is_v4() || a.is_v6() ? a : ip_address();
        }

        // Whether a hello whose cookie checked gets a place now (under the listener's lock): within max_handshakes,
        // then within its address's share; `held`: the unfinished handshake at the same address and port, which the
        // hello replaces, holds a place, which passes to the hello
        bool room_for(const DtlsListenerState& l, const ip_address& place, bool held) noexcept {
            if (l.max_handshakes && l.handshaking - size_t(held) >= l.max_handshakes) {
                return false;
            }
            if (place.is_valid() && !held) {
                auto at = l.addresses.rows.find(place);
                if (at != l.addresses.rows.end() && at->second >= l.max_handshakes_per_address) {
                    return false;
                }
            }
            return true;
        }

        // A server's place taken (under the listener's lock, room_for checked): its handshake starts
        void take_handshake(DtlsListenerState& l, DtlsConnectionState& s, const ip_address& place) {
            if (place.is_valid()) {
                (void)l.addresses.enter(place, 0);   // the share checked by room_for
                s.place = place;
            }
            s.in_handshake = true;
            ++l.handshaking;
        }

        // Whether the unfinished handshake at a peer's address and port (the association's new one, or the
        // association in its handshake) holds a place (under the listener's lock): a hello with a newer cookie from
        // there replaces it
        bool unfinished_holds(const DtlsListenerState& l, const std::string& key) noexcept {
            auto it = l.peers.find(key);
            if (it == l.peers.end()) {
                return false;
            }
            const DtlsConnectionState& a = *it->second;
            return a.successor ? a.successor->in_handshake : a.in_handshake;
        }

        // A cookie (its second, its MAC) older than the one that made x, or that very cookie
        bool cookie_older_or_same(uint32_t time, const uint8_t mac[16], const DtlsConnectionState& x) noexcept {
            return time < x.cookie_time
                || crypto::constant_time::equal(span<const byte>(reinterpret_cast<const byte*>(mac), 16),
                                                span<const byte>(reinterpret_cast<const byte*>(x.cookie_mac), 16));
        }

        // Whether the cookie just checked (checked_time, checked_mac) is a copy of the one that made the association at
        // a peer's address and port or its new handshake, or older than either (under the listener's lock): a replay
        // that proves nothing of the client (RFC 6347 §4.2.8)
        bool replayed(const DtlsListenerState& l, const std::string& key) noexcept {
            auto it = l.peers.find(key);
            if (it == l.peers.end()) {
                return false;
            }
            for (const DtlsConnectionState* x : {it->second.get(), it->second->successor.get()}) {
                if (x && cookie_older_or_same(l.checked_time, l.checked_mac, *x)) {
                    return true;
                }
            }
            return false;
        }

        // The cookie hook of the listener's engines (DtlsCookies::check): the cookie checked (check_cookie: invalid,
        // which the engine answers, RFC 6347 §4.2.1 and RFC 9147 §5.1), then a replay of the address's cookie refused
        // (DESIGN 1085 E2), then a place for its peer, whose address the cookie proved. A replay, or a hello past
        // max_handshakes or the address's share, is refused here, before the server's flight is made (no key share, no
        // signature): the engine drops the hello, nothing is sent and nothing of the peer is kept; its client sends
        // the hello again, taken once a place is free. The place itself is taken where the association is kept
        // (listen_loop), the same tests again under the same lock
        td::CookieCheck admit_cookie(void* listener, const uint8_t* cookie, size_t n, uint8_t* info, size_t& info_size) {
            if (!check_cookie(listener, cookie, n, info, info_size)) {
                return td::CookieCheck::invalid;
            }
            auto& l = *static_cast<DtlsListenerState*>(listener);
            const std::string key = peer_key(l.current_peer);
            std::lock_guard<std::mutex> g(l.lock);
            if (replayed(l, key)) {
                l.dropped.fetch_add(1, std::memory_order_relaxed);
                return td::CookieCheck::refused;
            }
            if (!l.max_handshakes && !l.max_handshakes_per_address) {
                return td::CookieCheck::taken;
            }
            if (room_for(l, place_of(l, l.current_peer), unfinished_holds(l, key))) {
                return td::CookieCheck::taken;
            }
            l.refused.fetch_add(1, std::memory_order_relaxed);
            return td::CookieCheck::refused;
        }

        // A server's association leaves the listener: its handshake slot, its address
        void unregister(const tracked_ptr<DtlsConnectionState>& s) {
            if (!s->server || !s->listener) {
                return;
            }
            DtlsListenerState& l = *s->listener;
            std::lock_guard<std::mutex> g(l.lock);
            release_handshake(l, *s);
            auto it = l.peers.find(s->peer_key);
            if (it == l.peers.end()) {
                return;
            }
            if (it->second == s) {
                // the address's new handshake, if one runs, is its association now
                if (s->successor) {
                    it->second = s->successor;
                    s->successor = tracked_ptr<DtlsConnectionState>();
                } else {
                    l.peers.erase(it);
                }
            } else if (it->second->successor == s) {
                it->second->successor = tracked_ptr<DtlsConnectionState>();   // a new handshake that did not end established
            }
        }

        // The association's task: datagrams in, the timer, datagrams and messages out
        async::task<> pump(tracked_ptr<DtlsConnectionState> s) {
            bool was_established = false;
            for (;;) {
                int64_t deadline = 0;
                {
                    std::lock_guard<std::mutex> g(s->lock);
                    deadline = s->engine->deadline();
                    if (s->engine->status() == td::DtlsStatus::handshaking && s->handshake_deadline
                        && (deadline == 0 || deadline > s->handshake_deadline)) {
                        deadline = s->handshake_deadline;
                    }
                }
                optional<vector<byte>> d;
                bool got = false, timed_out = false;
                if (deadline) {
                    co_await async::select(s->inbox.on_receive([&](optional<vector<byte>> x) {
                                               d = std::move(x);
                                               got = true;
                                           }),
                                           async::at(point_of(deadline)).on_set([&] { timed_out = true; }));
                } else {
                    d = co_await s->inbox.receive();
                    got = true;
                }
                if ((got && !d) || s->closed.load()) {
                    break;   // the inbox closed: the association's end (closed, or replaced: what is queued not taken)
                }
                // a server's timer: its flight sent again under the gate, so that a listener that stops the timer
                // (a hello of another client at the address) knows no copy of the flight leaves after it
                const bool gated = !d && timed_out && s->gate;
                optional<async::mutex::guard> gate;
                if (gated) {
                    if (auto hook = retransmit_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
                        hook(s.get());
                    }
                    gate.emplace(co_await s->gate->scoped_lock());
                }
                // rules-lint: ok one step's datagrams and opened messages, taken under the lock; the suspensions are sends to a UDP socket, which no
                // peer holds open
                Taken t;
                {
                    std::lock_guard<std::mutex> g(s->lock);
                    const int64_t now = now_ns();
                    if (d) {
                        s->engine->datagram(reinterpret_cast<const uint8_t*>(d->data()), d->size(), now);
                    } else if (timed_out) {
                        if (s->engine->status() == td::DtlsStatus::handshaking && s->handshake_deadline && now >= s->handshake_deadline) {
                            s->error = io::error(error_code(ETIMEDOUT, std::system_category()), "dtls handshake", s->describe);
                            // a server's close_notify only under keys: one in the clear reaches whoever holds the
                            // address now (a client that started again there takes it as its own peer's)
                            if (!s->server || s->engine->write_epoch() != 0) {
                                s->engine->close_notify();
                            }
                            t = take(*s);
                            t.status = td::DtlsStatus::failed;
                        } else {
                            s->engine->timer(now);
                        }
                    }
                    if (t.status != td::DtlsStatus::failed) {
                        t = take(*s);
                    }
                }
                const size_t sent = t.out.size();
                co_await send_out(s, std::move(t.out));
                if (gated) {
                    gate.reset();
                    if (auto hook = retransmitted_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
                        hook(s.get(), sent);
                    }
                }
                for (auto& m : t.app) {
                    if (!s->app.try_send(owned(m))) {
                        // the program reads slower than the peer writes: a datagram's fate
                    }
                    crypto::detail::secure_zero(m.data(), m.size());
                }
                if (t.status == td::DtlsStatus::established && !was_established) {
                    was_established = true;
                    settle(*s, true);
                    if (s->server && s->listener) {
                        DtlsListenerState& l = *s->listener;
                        tracked_ptr<DtlsConnectionState> replaced;
                        bool live = false;
                        {
                            std::lock_guard<std::mutex> g(l.lock);
                            live = s->in_handshake;   // not when its peer's new handshake replaced it meanwhile
                            release_handshake(l, *s);
                            // a new handshake from the address of a live association, now established: the client
                            // proved it is there (RFC 6347 §4.2.8), the old association ends
                            auto it = l.peers.find(s->peer_key);
                            if (it != l.peers.end() && it->second != s && it->second->successor == s) {
                                replaced = it->second;
                                replaced->successor = tracked_ptr<DtlsConnectionState>();
                                it->second = s;
                            }
                        }
                        if (replaced) {
                            replaced->inbox.close();
                        }
                        if (!live) {
                            break;   // replaced: never handed out (the address is the new handshake's)
                        }
                        if (!l.ready.try_send(DtlsAccess::make(s))) {
                            // nobody accepts: the association dropped
                            std::lock_guard<std::mutex> g(s->lock);
                            s->engine->close_notify();
                            s->error = net::detail::net_error(net::errc::server_closed, "dtls accept", s->describe);
                            Taken last = take(*s);
                            (void)last;
                            break;
                        }
                    }
                }
                if (t.status == td::DtlsStatus::closed) {
                    s->peer_closed.store(true);
                    s->app.close();
                }
                if (t.status == td::DtlsStatus::failed) {
                    break;
                }
            }
            // every way out (the inbox closed: the association closed or replaced; failed; timed out; not accepted):
            // the engine's secrets zeroed (RULES 3.17), the handshake slot and the address given back here
            {
                std::lock_guard<std::mutex> g(s->lock);
                s->engine->wipe();
            }
            settle(*s, false);
            s->app.close();
            s->closed.store(true);
            unregister(s);
            if (!s->server) {
                (void)s->socket.close();
            }
        }

        // A client's socket into its inbox
        async::task<> read_socket(tracked_ptr<DtlsConnectionState> s) {
            vector<byte> buf(65536);
            for (;;) {
                auto n = co_await s->socket.async_receive(buf.as_slice());
                if (!n) {
                    if (s->socket.is_closed() || s->closed.load()) {
                        break;
                    }
                    continue;   // an ICMP error of an earlier datagram
                }
                vector<byte> d(*n);
                sgcl::detail::copy_bytes(d.data(), buf.data(), *n);
                (void)s->inbox.try_send(std::move(d));   // full: dropped, as the network drops
            }
            s->inbox.close();
        }

        void keep_session(DtlsConnectionState& st, const td::Step& step, const td::Action& a) {
            DtlsConnectionState* s = &st;
            if (!s->cache) {
                return;
            }
            const td::ClientResult& r = s->engine->client_result();
            tracked_ptr<td::Session> session = make_tracked<td::Session>();
            session->version = a.tls12 ? td::Tls12 : td::Tls13;
            session->cipher = uint16_t(a.cipher);
            sgcl::detail::copy_bytes(session->session_id, a.session_id, a.session_id_size);
            session->session_id_size = a.session_id_size;
            session->group = a.group;
            auto ticket = step.bytes(a);
            session->ticket.assign(ticket.data(), ticket.data() + ticket.size());
            session->psk = std::make_unique<td::Secret>();
            std::memcpy(session->psk->bytes, a.secret.bytes, sizeof a.secret.bytes);
            session->psk->size = a.secret.size;
            session->received_ms = a.issued_ms;
            session->lifetime = a.lifetime;
            session->age_add = a.age_add;
            session->peer_certificates = r.peer_certificates;
            session->verified = r.verified;
            s->cache->put(s->cache_key, session);
        }

        // A client's association over its socket: the handshake within the options' time
        async::task<expected<net::dtls::connection, io::error>> co_client(udp::socket u, tls::config c, options o) noexcept {
            if (auto bad = tls::detail::check_client(c)) {
                (void)u.close();
                co_return unexpected(*bad);
            }
            if (!c.ech_config_list.empty()) {
                (void)u.close();
                co_return unexpected(tls::detail::config_error("ECH is not offered over DTLS"));
            }
            tracked_ptr<DtlsConnectionState> s = make_tracked<DtlsConnectionState>();
            s->socket = u;
            s->peer = u.remote_endpoint();
            s->describe = string("dtls ") + s->peer.to_string();
            s->mtu = o.mtu;
            // rules-lint: ok the program's configuration, held for the call it awaits
            td::ClientSettings settings = td::client_settings(c);
            td::identities_of(c.identities, settings.identities, s->keep);
            settings.dtls = true;
            settings.compatibility_mode = false;
            settings.pad_client_hello = false;
            settings.ech = nullopt;
            settings.srtp_profiles = o.srtp_profiles;
            if (c.session_cache) {
                s->cache = td::SessionCacheAccess::state(*c.session_cache);
                s->cache_key = td::session_key(string("dtls ") + c.server_name, s->peer.port(), c.alpn, td::trust_of(c));
                settings.session = s->cache->take(s->cache_key, time::now().unix_milli());
                settings.resumption = true;
                settings.tickets12 = c.session_tickets;
            }
            s->engine = make_tracked<td::DtlsEngine>(settings, params_of(o));
            s->engine->on_ticket = [w = s.get()](const td::Step& step, const td::Action& a) {
                // the state is the engine's owner: alive while the engine calls back
                keep_session(*w, step, a);
            };
            s->handshake_deadline = net::detail::deadline_or_none(now_ns(), o.handshake_timeout);   // max(): none (DESIGN 1085 E4)
            // rules-lint: ok one step's datagrams; the suspensions are sends to a UDP socket, which no peer holds open
            Taken first;
            {
                std::lock_guard<std::mutex> g(s->lock);
                s->engine->start(now_ns());
                first = take(*s);
            }
            if (first.status == td::DtlsStatus::failed) {
                (void)u.close();
                co_return unexpected(*s->error);
            }
            s->reader = async::spawn(read_socket(s));
            s->pump = async::spawn(pump(s));
            co_await send_out(s, std::move(first.out));
            const bool established = co_await *s->settled;
            if (!established) {
                (void)s->socket.close();
                s->inbox.close();
                std::lock_guard<std::mutex> g(s->lock);
                co_return unexpected(s->error ? *s->error : io::error(error_code(ETIMEDOUT, std::system_category()), "dtls handshake", s->describe));
            }
            {
                std::lock_guard<std::mutex> g(s->lock);
                s->engine->let_go_result_bytes();   // nothing reads the OCSP response after the handshake (DESIGN 1413)
            }
            co_return DtlsAccess::make(s);
        }

        enum class Gathered { whole, more, joined };

        // A first hello's fragments (RFC 6347 §4.2.3) of a peer without an association: at most PendingHellos
        // hellos of at most MaxPendingHello bytes kept, each for PendingLifetime, the oldest dropped for a new one
        // (what a flood of fragments costs is bounded: about 1 MB); whole: `whole` holds one record of the hello
        Gathered gather_hello(DtlsListenerState& l, const std::string& key, const uint8_t* p, size_t n, std::vector<uint8_t>& whole) {
            const uint8_t* f = p + td::DtlsHeader12;
            const size_t record = size_t(p[11]) << 8 | p[12];
            if (record + td::DtlsHeader12 > n || record < 12) {
                return Gathered::whole;   // the engine refuses it
            }
            const uint32_t length = uint32_t(f[1]) << 16 | uint32_t(f[2]) << 8 | f[3];
            const uint32_t off = uint32_t(f[6]) << 16 | uint32_t(f[7]) << 8 | f[8];
            const uint32_t flen = uint32_t(f[9]) << 16 | uint32_t(f[10]) << 8 | f[11];
            if (off == 0 && flen == length) {
                return Gathered::whole;
            }
            if (length > MaxPendingHello || off > length || flen > length - off || 12 + size_t(flen) > record) {
                return Gathered::more;   // dropped
            }
            const int64_t now = now_ns();
            std::lock_guard<std::mutex> g(l.lock);
            for (auto it = l.hellos.begin(); it != l.hellos.end();) {
                it = now - it->second.born > PendingLifetime ? l.hellos.erase(it) : std::next(it);
            }
            auto it = l.hellos.find(key);
            if (it == l.hellos.end()) {
                if (l.hellos.size() >= PendingHellos) {
                    auto oldest = l.hellos.begin();
                    for (auto x = l.hellos.begin(); x != l.hellos.end(); ++x) {
                        if (x->second.born < oldest->second.born) {
                            oldest = x;
                        }
                    }
                    l.hellos.erase(oldest);
                }
                PendingHello h;
                h.born = now;
                h.length = length;
                h.mseq = uint16_t(f[4] << 8 | f[5]);
                it = l.hellos.emplace(key, std::move(h)).first;
            }
            PendingHello& h = it->second;
            if (h.length != length || h.mseq != uint16_t(f[4] << 8 | f[5])) {
                l.hellos.erase(it);
                return Gathered::more;
            }
            if (h.body.size() < off + flen) {
                h.body.resize(off + flen);   // as far as bytes came, never past the length
            }
            sgcl::detail::copy_bytes(h.body.data() + off, f + 12, flen);
            h.ranges.emplace_back(off, off + flen);
            std::sort(h.ranges.begin(), h.ranges.end());
            uint32_t covered = 0;
            for (auto r : h.ranges) {
                if (r.first > covered) {
                    break;
                }
                covered = std::max(covered, r.second);
            }
            if (h.ranges.size() > 32) {
                l.hellos.erase(it);
                return Gathered::more;   // a hello of more pieces than a hello needs
            }
            if (covered < length) {
                return Gathered::more;
            }
            // one record of epoch 0 (the last fragment's sequence number) with the hello whole
            whole.resize(td::DtlsHeader12 + 12 + length);
            std::memcpy(whole.data(), p, 11);
            whole[11] = uint8_t((12 + length) >> 8);
            whole[12] = uint8_t(12 + length);
            uint8_t* m = whole.data() + td::DtlsHeader12;
            std::memcpy(m, f, 6);
            m[6] = m[7] = m[8] = 0;
            m[9] = uint8_t(length >> 16);
            m[10] = uint8_t(length >> 8);
            m[11] = uint8_t(length);
            sgcl::detail::copy_bytes(m + 12, h.body.data(), length);
            l.hellos.erase(it);
            return Gathered::joined;
        }

        // A copy of a datagram into an association's inbox (full: dropped, as the network drops)
        void deliver(DtlsListenerState& l, DtlsConnectionState& to, const uint8_t* p, size_t n) {
            vector<byte> copy(n);
            sgcl::detail::copy_bytes(copy.data(), p, n);
            if (!to.inbox.try_send(std::move(copy))) {
                l.dropped.fetch_add(1, std::memory_order_relaxed);
            }
        }

        // The random of a ClientHello record whose first fragment holds it (the record whole: p, n), or null
        const uint8_t* hello_random_of(const uint8_t* p, size_t n) noexcept {
            constexpr size_t At = td::DtlsHeader12 + 12 + 2;   // the record's header, the fragment's, client_version
            if (n < At + 32) {
                return nullptr;
            }
            const uint8_t* f = p + td::DtlsHeader12;
            const size_t record = size_t(p[11]) << 8 | p[12];
            const uint32_t off = uint32_t(f[6]) << 16 | uint32_t(f[7]) << 8 | f[8];
            const uint32_t flen = uint32_t(f[9]) << 16 | uint32_t(f[10]) << 8 | f[11];
            if (off != 0 || flen < 34 || record < 12 + 34 || td::DtlsHeader12 + record > n) {
                return nullptr;
            }
            return p + At;
        }

        // An engine the listener lets go before an association keeps it (a hello answered statelessly or dropped, a
        // flight whose handshake is not kept): its secrets zeroed now, when its work ends, never left to the sweep
        // (RULES 3.17). An engine that failed has zeroed them itself (_settle); one that answered statelessly or made
        // a flight nobody keeps has not, and the flight's engine holds its handshake's keys. The count of those left
        // unwiped is raised before the count of all, so a reader that saw the second sees the first (the tests')
        void let_go_engine(DtlsListenerState& l, td::DtlsEngine& e) noexcept {
            e.wipe();
            if (!e.wiped()) {
                l.let_go_unwiped.fetch_add(1, std::memory_order_release);
            }
            l.let_go.fetch_add(1, std::memory_order_release);
        }

        // A new handshake's cookie older than another's of the address, or that very cookie
        bool older_or_same(const DtlsConnectionState& s, const DtlsConnectionState& x) noexcept {
            return cookie_older_or_same(s.cookie_time, s.cookie_mac, x);
        }

        // The listener's loop: each datagram to its peer's association, or a hello answered statelessly
        async::task<> listen_loop(tracked_ptr<DtlsListenerState> l) {
            vector<byte> buf(65536);
            for (;;) {
                auto d = co_await l->socket.async_receive_from(buf.as_slice());
                if (!d) {
                    if (l->closed.load() || l->socket.is_closed()) {
                        break;
                    }
                    continue;
                }
                if (d->truncated || d->size == 0) {
                    l->dropped.fetch_add(1, std::memory_order_relaxed);
                    continue;
                }
                const uint8_t* p = reinterpret_cast<const uint8_t*>(buf.data());
                // rules-lint: ok short: a peer's key text
                const std::string key = peer_key(d->from);
                // the address's association, its new handshake, and the handshake still incomplete there (the new
                // one, or the association itself while in its handshake): under the listener's lock, where the
                // handshake slots are kept
                tracked_ptr<DtlsConnectionState> a, next, pending;
                {
                    std::lock_guard<std::mutex> g(l->lock);
                    auto it = l->peers.find(key);
                    if (it != l->peers.end()) {
                        a = it->second;
                        next = a->successor;
                        pending = next ? next : a->in_handshake ? a : tracked_ptr<DtlsConnectionState>();
                    }
                }
                // a plaintext ClientHello record (epoch 0) may be a new client at the address (one that started
                // again): it is looked at below; anything else goes to the association, and to the address's new
                // handshake while one runs: each engine takes only the records it can (the other's are dropped there)
                const bool hello = d->size >= td::DtlsHeader12 + 12 && p[0] == uint8_t(td::ContentType::handshake) && p[3] == 0 && p[4] == 0
                                && p[td::DtlsHeader12] == uint8_t(td::HandshakeType::client_hello);
                if (a && !hello) {
                    for (auto* to : {&a, &next}) {
                        if (*to) {
                            deliver(*l, **to, p, d->size);
                        }
                    }
                    continue;
                }
                if (!hello) {
                    l->dropped.fetch_add(1, std::memory_order_relaxed);
                    continue;
                }
                // a hello cut in fragments (OpenSSL cuts its second one to a guess of the MTU): gathered, bounded,
                // into one record first
                // rules-lint: ok one datagram (at most 64 KiB), the listener's own read; no peer holds it open
                std::vector<uint8_t> whole;
                switch (gather_hello(*l, key, p, d->size, whole)) {
                case Gathered::whole:
                    break;
                case Gathered::more:
                    continue;
                case Gathered::joined:
                    p = whole.data();
                    break;
                }
                const size_t size = whole.empty() ? d->size : whole.size();
                const uint8_t* random = hello_random_of(p, size);
                if (pending && random && std::memcmp(random, pending->hello_random, 32) == 0) {
                    // the client of the incomplete handshake sends its hello again: to that handshake (which answers
                    // a copy with its flight)
                    deliver(*l, *pending, p, size);
                    continue;
                }
                if (pending) {
                    // another client at the address (one that started again there): the incomplete handshake's flight
                    // no longer sent again on its timer, and none of it leaves after this hello's answer (its copies
                    // would reach the new client, which would take its ServerHello for its own server's); its own
                    // client's copies of its hello (the same random, routed above) are still answered with the flight
                    // in both versions (the engine takes a hello copy in the clear as a duplicate even once the 1.3
                    // handshake keys are read), so a hello that only claims the address costs that client nothing:
                    // a lost flight comes again when the client sends its hello again
                    auto gate = co_await pending->gate->scoped_lock();
                    std::lock_guard<std::mutex> g(pending->lock);
                    pending->engine->stop_timer();
                }
                // a hello of a peer without an association, or of a client that started again: its cookie checked,
                // or one asked for, keeping nothing. The engine alone first, nothing else of an association: a hello
                // answered statelessly (without a cookie, or with an invalid one) or dropped costs the engine and no
                // association's state (DESIGN 1085 E3); the engine is the association's once its hello is kept
                l->current_peer = d->from;
                l->checked_time = 0;
                tracked_ptr<td::DtlsEngine> engine = make_tracked<td::DtlsEngine>(l->setup.settings, params_of(l->o));
                const bool ok = engine->first_datagram(p, size, now_ns());   // nobody else holds it: no lock
                if (!ok || engine->stateless()) {
                    // rules-lint: ok one stateless answer; the suspensions are sends to a UDP socket, which no peer holds open
                    std::vector<std::vector<uint8_t>> answer;
                    answer.swap(engine->out);
                    let_go_engine(*l, *engine);
                    engine = nullptr;
                    for (auto& x : answer) {
                        const span<const byte> b(reinterpret_cast<const byte*>(x.data()), x.size());   // lent: the frame's `answer` (DESIGN 827)
                        (void)co_await net::detail::async_lent_send_to(l->socket, b, d->from);
                    }
                    continue;   // nothing of the peer kept
                }
                l->flights.fetch_add(1, std::memory_order_relaxed);
                tracked_ptr<DtlsConnectionState> s = make_tracked<DtlsConnectionState>();
                s->server = true;
                s->listener = l;
                s->socket = l->socket;
                s->peer = d->from;
                s->peer_key = key;
                s->describe = string("dtls ") + d->from.to_string();
                s->mtu = l->o.mtu;
                s->keep = l->setup.keep;
                s->engine = engine;
                // rules-lint: ok one step's datagrams; the suspensions are sends to a UDP socket, which no peer holds open
                Taken t;
                {
                    std::lock_guard<std::mutex> g(s->lock);
                    t = take(*s);
                }
                s->cookie_time = l->checked_time;
                std::memcpy(s->cookie_mac, l->checked_mac, sizeof s->cookie_mac);   // 16 bytes, the two fields alike
                bool kept = random != nullptr;   // a hello the engine took has its random (34 bytes past its start)
                if (kept) {
                    std::memcpy(s->hello_random, random, sizeof s->hello_random);   // 32 bytes
                }
                // a hello with a cookie from the address of an association: a new handshake, never one of a cookie
                // older than the association's (or than its incomplete handshake's) or the very cookie that made
                // either (a copy replayed: it proves nothing of the client, RFC 6347 §4.2.8); nothing answered then
                for (auto* x : {&a, &next}) {
                    kept = kept && !(*x && older_or_same(*s, **x));
                }
                tracked_ptr<DtlsConnectionState> replaced;
                bool refused = false;
                if (kept) {
                    const ip_address place = place_of(*l, d->from);
                    // kept first, answered then: a hello whose handshake is not kept gets no answer
                    s->handshake_deadline = net::detail::deadline_or_none(now_ns(), l->o.handshake_timeout);
                    s->gate.emplace();
                    std::lock_guard<std::mutex> g(l->lock);
                    auto it = l->peers.find(key);
                    const tracked_ptr<DtlsConnectionState> cur = it != l->peers.end() ? it->second : tracked_ptr<DtlsConnectionState>();
                    // the address as this hello found it (else, changed meanwhile: dropped, the client sends it again);
                    // the incomplete handshake there replaced at once (RFC 6347 §4.2.8, RFC 9147 §5: a new
                    // ClientHello with a valid cookie): its client started again, its handshake can never end now
                    kept = !l->closed.load() && cur == a && (!cur || cur->successor == next);
                    const tracked_ptr<DtlsConnectionState> old = !cur ? cur : next ? next : cur->in_handshake ? cur : tracked_ptr<DtlsConnectionState>();
                    // the caps (admit_cookie refused the hello past them; a place freed meanwhile only adds room)
                    if (kept && !room_for(*l, place, old && old->in_handshake)) {
                        kept = false;
                        refused = true;
                    }
                    if (kept) {
                        if (old) {
                            release_handshake(*l, *old);
                            replaced = old;
                        }
                        take_handshake(*l, *s, place);
                        if (!cur) {
                            l->peers.insert_or_assign(key, s);
                        } else if (old == cur) {
                            it->second = s;   // the association was in its handshake: this one in its place
                        } else {
                            cur->successor = s;   // the live association stays until this one is established (pump)
                        }
                    }
                }
                if (replaced) {
                    replaced->closed.store(true);   // its task ends at once: nothing more of it is sent
                    replaced->inbox.close();
                }
                if (!kept) {
                    (refused ? l->refused : l->dropped).fetch_add(1, std::memory_order_relaxed);
                    for (auto& x : t.out) {
                        crypto::detail::secure_zero(x.data(), x.size());
                    }
                    let_go_engine(*l, *s->engine);   // nobody else holds s: kept nowhere
                    continue;
                }
                co_await send_out(s, std::move(t.out));
                s->pump = async::spawn(pump(s));
            }
            l->ready.close();
            vector<tracked_ptr<DtlsConnectionState>> all;
            {
                std::lock_guard<std::mutex> g(l->lock);
                for (auto& e : l->peers) {
                    all.push_back(e.second);
                    if (e.second->successor) {
                        all.push_back(e.second->successor);
                    }
                }
                l->peers.clear();
            }
            wipe_cookie_keys(*l);
            for (auto& a : all) {
                a->inbox.close();
            }
        }

        // The keys fresh at the first cookie and every CookieKeyPeriod after; under the listener's lock
        void rotate(DtlsListenerState& l) {
            const int64_t now = wall_seconds();
            if (l.key_born == 0) {
                crypto::random::fill(span<byte>(reinterpret_cast<byte*>(l.keys[0]), 32));
                crypto::random::fill(span<byte>(reinterpret_cast<byte*>(l.keys[1]), 32));
                l.key_born = now;
                return;
            }
            if (now - l.key_born >= CookieKeyPeriod) {
                l.key_id ^= 1;
                crypto::random::fill(span<byte>(reinterpret_cast<byte*>(l.keys[l.key_id]), 32));
                l.key_born = now;
            }
        }

        void cookie_mac(const uint8_t key[32], const endpoint& peer, const uint8_t* body, size_t n, uint8_t out[16]) {
            crypto::hmac<crypto::sha256> h(span<const byte>(reinterpret_cast<const byte*>(key), 32));
            const std::string p = peer_key(peer);
            h.update(span<const byte>(reinterpret_cast<const byte*>(p.data()), p.size()));
            h.update(span<const byte>(reinterpret_cast<const byte*>(body), n));
            auto v = h.value();
            std::memcpy(out, v.data(), 16);
            crypto::detail::secure_zero(v.data(), v.size());
        }
    }

    constinit std::atomic<void (*)(const DtlsConnectionState*)> retransmit_test_hook = {nullptr};
    constinit std::atomic<void (*)(const DtlsConnectionState*, size_t)> retransmitted_test_hook = {nullptr};

    DtlsListenerState::~DtlsListenerState() {
        crypto::detail::secure_zero(keys, sizeof keys);   // a state never closed nor looped (the end zeroes them: wipe_cookie_keys)
    }

    void wipe_cookie_keys(DtlsListenerState& l) noexcept {
        std::lock_guard<std::mutex> g(l.lock);
        crypto::detail::secure_zero(l.keys, sizeof l.keys);
        l.keys_wiped = true;
    }

    tls::detail::DtlsParams params_of(const options& o) noexcept {
        tls::detail::DtlsParams p;
        p.mtu = o.mtu;
        p.retransmit = o.retransmit > duration::zero() ? o.retransmit.nanoseconds() : 1000000000;
        return p;
    }

    std::string peer_key(const endpoint& e) {
        const auto b = e.address().bytes();
        std::string k(reinterpret_cast<const char*>(b.data()), 16);
        k += char(e.port() >> 8);
        k += char(e.port() & 0xFF);
        return k;
    }

    // A cookie: the key's id, the time (seconds), the info, HMAC-SHA-256 (16 bytes) of the peer, those and the info
    size_t make_cookie(void* listener, const uint8_t* info, size_t n, uint8_t* out) {
        auto& l = *static_cast<DtlsListenerState*>(listener);
        if (1 + 4 + n + 16 > 255) {
            return 0;
        }
        uint8_t key[32];   // the key's copy for the MAC, outside the lock; zeroed after
        uint8_t id = 0;
        {
            std::lock_guard<std::mutex> g(l.lock);
            if (l.keys_wiped) {
                return 0;
            }
            rotate(l);
            id = l.key_id;
            std::memcpy(key, l.keys[id], 32);
        }
        const uint32_t t = uint32_t(wall_seconds());
        out[0] = id;
        out[1] = uint8_t(t >> 24);
        out[2] = uint8_t(t >> 16);
        out[3] = uint8_t(t >> 8);
        out[4] = uint8_t(t);
        sgcl::detail::copy_bytes(out + 5, info, n);
        cookie_mac(key, l.current_peer, out, 5 + n, out + 5 + n);
        crypto::detail::secure_zero(key, sizeof key);
        return 5 + n + 16;
    }

    bool check_cookie(void* listener, const uint8_t* cookie, size_t n, uint8_t* info, size_t& info_size) {
        auto& l = *static_cast<DtlsListenerState*>(listener);
        if (n < 5 + 16 || n - 5 - 16 > 64 || cookie[0] > 1) {
            return false;
        }
        uint8_t key[32];   // the key's copy for the MAC, outside the lock; zeroed after
        {
            std::lock_guard<std::mutex> g(l.lock);
            if (l.keys_wiped) {
                return false;
            }
            rotate(l);
            std::memcpy(key, l.keys[cookie[0]], 32);
        }
        const int64_t t = int64_t(uint32_t(cookie[1]) << 24 | uint32_t(cookie[2]) << 16 | uint32_t(cookie[3]) << 8 | cookie[4]);
        const int64_t now = wall_seconds();
        if (t > now + 1 || now - t > CookieLifetime) {
            crypto::detail::secure_zero(key, sizeof key);
            return false;
        }
        uint8_t mac[16];
        cookie_mac(key, l.current_peer, cookie, n - 16, mac);
        crypto::detail::secure_zero(key, sizeof key);
        if (!crypto::constant_time::equal(span<const byte>(reinterpret_cast<const byte*>(mac), 16), span<const byte>(reinterpret_cast<const byte*>(cookie + n - 16), 16))) {
            return false;
        }
        info_size = n - 5 - 16;
        sgcl::detail::copy_bytes(info, cookie + 5, info_size);
        l.checked_time = uint32_t(t);
        std::memcpy(l.checked_mac, cookie + n - 16, 16);
        return true;
    }
}

namespace sgcl::inline v1::net::dtls {
    namespace td = sgcl::net::tls::detail;
    using detail::DtlsConnectionState;

    // --- the connection --------------------------------------------------------------

    namespace {
        // A message into the buffer: a slice (async_receive, its owner kept
        // in the frame) or a span (receive, lent until its wait ends; DESIGN 827)
        template<class B>
        async::task<expected<size_t, io::error>> receive_into(tracked_ptr<DtlsConnectionState> s, B buffer) noexcept {
            const int64_t dl = s->read_deadline.load();
            optional<vector<byte>> m;
            bool timed_out = false;
            if (dl) {
                bool got = false;
                co_await async::select(s->app.on_receive([&](optional<vector<byte>> x) {
                                           m = std::move(x);
                                           got = true;
                                       }),
                                       async::at(detail::point_of(dl)).on_set([&] { timed_out = true; }));
                (void)got;
            } else {
                m = co_await s->app.receive();
            }
            if (timed_out && !m) {
                co_return unexpected(io::error(error_code(ETIMEDOUT, std::system_category()), "dtls read", s->describe));
            }
            if (!m) {
                if (s->peer_closed.load()) {
                    // close_notify: the end (0 is an empty message's size, so the end is an error)
                    co_return unexpected(io::error(io::errc::closed, "dtls read", string::concat(s->describe, ": the peer's close_notify")));
                }
                std::lock_guard<std::mutex> g(s->lock);
                if (s->error) {
                    co_return unexpected(*s->error);
                }
                co_return unexpected(net::detail::closed_error("dtls read", s->describe));
            }
            const size_t n = std::min(buffer.size(), m->size());
            sgcl::detail::copy_bytes(buffer.data(), m->data(), n);
            crypto::detail::secure_zero(m->data(), m->size());
            co_return n;
        }

        // A message sealed at the call (the bytes read before it returns), then
        // sent by the task: async_send's and send's
        async::task<expected<size_t, io::error>> seal_and_send(const tracked_ptr<DtlsConnectionState>& s, span<const byte> message) noexcept {
            // the write deadline (set_write_deadline): past it at the call, nothing sealed (no record number taken);
            // reached while the socket has no room, the send ends with it (the datagram may still leave after)
            const int64_t dl = s->write_deadline.load();
            std::vector<std::vector<uint8_t>> out;
            td::DtlsEngine::Seal r = td::DtlsEngine::Seal::ok;
            const bool late = dl && detail::now_ns() >= dl;
            if (!late) {
                std::lock_guard<std::mutex> g(s->lock);
                if (s->closed.load()) {
                    r = td::DtlsEngine::Seal::not_ready;
                } else {
                    r = s->engine->seal(reinterpret_cast<const uint8_t*>(message.data()), message.size());
                    out.swap(s->engine->out);
                }
            }
            const size_t n = message.size();
            // rules-lint: ok one record's datagrams; the suspensions are sends to a UDP socket, which no peer holds open
            return [](tracked_ptr<DtlsConnectionState> s, std::vector<std::vector<uint8_t>> out, td::DtlsEngine::Seal r, size_t n, bool late, int64_t dl) -> async::task<expected<size_t, io::error>> {
                if (late) {
                    co_return unexpected(io::error(error_code(ETIMEDOUT, std::system_category()), "dtls write", s->describe));
                }
                if (r == td::DtlsEngine::Seal::too_big) {
                    co_return unexpected(io::error(error_code(EMSGSIZE, std::system_category()), "dtls write", s->describe));
                }
                if (r != td::DtlsEngine::Seal::ok) {
                    std::lock_guard<std::mutex> g(s->lock);
                    co_return unexpected(s->error ? *s->error : net::detail::closed_error("dtls write", s->describe));
                }
                if (dl) {
                    if (!co_await async::with_deadline(detail::send_out(s, std::move(out)), detail::point_of(dl))) {
                        co_return unexpected(io::error(error_code(ETIMEDOUT, std::system_category()), "dtls write", s->describe));
                    }
                    co_return n;
                }
                co_await detail::send_out(s, std::move(out));
                co_return n;
            }(s, std::move(out), r, n, late, dl);
        }
    }

    expected<size_t, io::error> connection::receive(span<byte> buffer) const {
        return receive_into(_held(), buffer).wait();
    }

    async::task<expected<size_t, io::error>> connection::async_receive(const slice<byte>& buffer) const {
        return receive_into(_held(), buffer);
    }

    expected<size_t, io::error> connection::send(span<const byte> message) const {
        return seal_and_send(_held(), message).wait();
    }

    async::task<expected<size_t, io::error>> connection::async_send(const slice<const byte>& message) const {
        return seal_and_send(_held(), message);
    }

    size_t connection::max_message_size() const {
        const auto& s = _held();
        std::lock_guard<std::mutex> g(s->lock);
        return s->engine->max_message();
    }

    expected<void, io::error> connection::close() const {
        const auto& s = _held();
        if (s->closed.exchange(true)) {
            return {};
        }
        std::vector<std::vector<uint8_t>> out;
        {
            std::lock_guard<std::mutex> g(s->lock);
            s->engine->close_notify();
            out.swap(s->engine->out);
            s->engine->wipe();   // the association's work ended: its secrets zeroed now (RULES 3.17)
        }
        for (auto& d : out) {
            const span<const byte> b(reinterpret_cast<const byte*>(d.data()), d.size());
            if (s->server) {
                (void)s->socket.send_to(b, s->peer);
            } else {
                (void)s->socket.send(b);
            }
        }
        s->inbox.close();
        s->app.close();
        if (!s->server) {
            (void)s->socket.close();
        }
        detail::unregister(s);
        return {};
    }

    bool connection::is_closed() const {
        return _held()->closed.load();
    }

    endpoint connection::local_endpoint() const {
        return _held()->socket.local_endpoint();
    }

    endpoint connection::remote_endpoint() const {
        return _held()->peer;
    }

    void connection::set_read_deadline(time_point t) const {
        _held()->read_deadline.store(t == time_point() ? 0 : int64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(t.time_since_epoch()).count()));
    }

    void connection::set_write_deadline(time_point t) const {
        _held()->write_deadline.store(t == time_point() ? 0 : int64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(t.time_since_epoch()).count()));
    }

    time_point connection::read_deadline() const {
        const int64_t v = _held()->read_deadline.load();
        return v ? detail::point_of(v) : time_point();
    }

    time_point connection::write_deadline() const {
        const int64_t v = _held()->write_deadline.load();
        return v ? detail::point_of(v) : time_point();
    }

    tls::state connection::state() const {
        const auto& s = _held();
        std::lock_guard<std::mutex> g(s->lock);
        tls::state st;
        const auto& e = *s->engine;
        if (e.is_server()) {
            const auto& r = e.server_result();
            st.version = tls::version(r.version);
            st.cipher = tls::cipher(uint16_t(r.cipher));
            st.group = tls::group(uint16_t(r.group));
            st.server_name = r.server_name;
            st.alpn = r.alpn;
            st.peer_certificates = r.peer_certificates;
            st.resumed = r.resumed;
            return st;
        }
        const auto& r = e.client_result();
        st.version = tls::version(r.version);
        st.cipher = tls::cipher(uint16_t(r.cipher));
        st.group = tls::group(uint16_t(r.group));
        st.server_name = r.server_name;
        st.alpn = r.alpn;
        st.peer_certificates = r.peer_certificates;
        st.resumed = r.resumed;
        st.dane = r.dane;
        return st;
    }

    uint16_t connection::srtp_profile() const {
        const auto& s = _held();
        std::lock_guard<std::mutex> g(s->lock);
        const auto& e = *s->engine;
        return e.is_server() ? e.server_result().srtp_profile : e.client_result().srtp_profile;
    }

    expected<crypto::secret_bytes, io::error> connection::export_keying_material(string_view label, span<const byte> context, size_t length) const {
        const auto& s = _held();
        // the one rule of both exporters (export_arguments), with the largest
        // hash before the result is allocated; the suite's own in the engine
        if (!td::export_arguments(label, context.size(), length, td::MaxHashSize)) {
            return unexpected(io::error(error_code(EINVAL, std::system_category()), "dtls export", s->describe));
        }
        crypto::secret_bytes out(length);   // plain memory zeroed when it goes, never a managed vector (RULES 3.17)
        std::lock_guard<std::mutex> g(s->lock);
        const td::ExportAnswer a = s->engine->export_keying_material(label, context, out);
        if (a == td::ExportAnswer::done) {
            return out;
        }
        if (a == td::ExportAnswer::refused) {   // a length past 255 times the suite's hash
            return unexpected(io::error(error_code(EINVAL, std::system_category()), "dtls export", s->describe));
        }
        if (s->engine->wiped()) {   // closed or failed: the exporter's secret zeroed with the end of its work
            return unexpected(net::detail::closed_error("dtls export", s->describe));
        }
        return unexpected(io::error(error_code(ENOTCONN, std::system_category()), "dtls export", s->describe));
    }

    // --- the client ----------------------------------------------------------------

    expected<connection, io::error> connect(const string& address, const tls::config& c, const options& o) {
        return async_connect(address, c, o).wait();
    }

    async::task<expected<connection, io::error>> async_connect(string address, tls::config c, options o) noexcept {
        auto cfg = tls::detail::for_address(address, c);
        if (!cfg) {
            co_return unexpected(cfg.error());
        }
        auto u = co_await udp::async_connect(address);
        if (!u) {
            co_return unexpected(u.error());
        }
        co_return co_await detail::co_client(*u, std::move(*cfg), std::move(o));
    }

    expected<connection, io::error> client(const udp::socket& s, const tls::config& c, const options& o) {
        return async_client(s, c, o).wait();
    }

    async::task<expected<connection, io::error>> async_client(udp::socket s, tls::config c, options o) {
        if (!s) [[unlikely]] {
            io::detail::used_empty("net::udp::socket");   // at the call, before the task (DESIGN 1100)
        }
        return detail::co_client(std::move(s), std::move(c), std::move(o));
    }

    // --- the server ----------------------------------------------------------------

    expected<connection, io::error> listener::accept() const {
        return async_accept().wait();
    }

    async::task<expected<connection, io::error>> listener::async_accept() const {
        return [](tracked_ptr<detail::DtlsListenerState> l) -> async::task<expected<connection, io::error>> {
            auto c = co_await l->ready.receive();
            if (!c) {
                co_return unexpected(net::detail::closed_error("dtls accept", string("dtls ") + l->socket.local_endpoint().to_string()));
            }
            co_return *c;
        }(_held());
    }

    expected<void, io::error> listener::close() const {
        const auto& s = _held();
        if (s->closed.exchange(true)) {
            return {};
        }
        detail::wipe_cookie_keys(*s);   // the end of the listener's work: no cookie made or taken after it
        (void)s->socket.close();
        s->ready.close();
        while (auto c = s->ready.try_receive()) {
            (void)c->close();
        }
        return {};
    }

    bool listener::is_closed() const {
        return _held()->closed.load();
    }

    endpoint listener::local_endpoint() const {
        return _held()->socket.local_endpoint();
    }

    namespace {
        expected<tracked_ptr<detail::DtlsListenerState>, io::error> listener_of(const udp::socket& u, const tls::config& c, const options& o) {
            if (c.identities.empty() && !c.identity_for) {
                return unexpected(tls::detail::config_error("a DTLS server without an identity"));
            }
            if (c.identity_for) {
                return unexpected(tls::detail::config_error("identity_for is not taken by a DTLS listener: its identities are the config's"));
            }
            tracked_ptr<detail::DtlsListenerState> l = make_tracked<detail::DtlsListenerState>();
            l->socket = u;
            l->o = o;
            l->setup = tls::detail::server_setup(c);
            l->max_handshakes = c.max_handshakes;
            l->max_handshakes_per_address = c.max_handshakes_per_address;
            auto& s = l->setup.settings;
            s.dtls = true;
            s.ech_keys.clear();
            s.ech_retry_configs.clear();
            s.tls13 = c.max_version >= tls::version::tls13;
            s.srtp_profiles = o.srtp_profiles;
            s.cookies.make = &detail::make_cookie;
            s.cookies.check = &detail::admit_cookie;
            s.cookies.context = l.get();
            bool any13 = false;
            for (uint16_t x : s.ciphers) {
                any13 |= td::known(td::Cipher(x));
            }
            s.tls13 &= any13;
            if (!s.tls13 && !s.tls12) {
                return unexpected(tls::detail::config_error("a DTLS server config with no version it can take"));
            }
            l->loop = async::spawn(detail::listen_loop(l));
            return l;
        }
    }

    expected<listener, io::error> listen(const string& address, const tls::config& c, const options& o) {
        return async_listen(address, c, o).wait();
    }

    async::task<expected<listener, io::error>> async_listen(string address, tls::config c, options o) noexcept {
        auto u = co_await udp::async_bind(address);
        if (!u) {
            co_return unexpected(u.error());
        }
        auto l = listener_of(*u, c, o);
        if (!l) {
            (void)u->close();
            co_return unexpected(l.error());
        }
        co_return detail::DtlsAccess::make(*l);
    }

    expected<listener, io::error> listen(const udp::socket& s, const tls::config& c, const options& o) {
        if (!s) [[unlikely]] {
            io::detail::used_empty("net::udp::socket");   // before the configuration's checks (DESIGN 1100)
        }
        auto l = listener_of(s, c, o);
        if (!l) {
            return unexpected(l.error());
        }
        return detail::DtlsAccess::make(*l);
    }
}
