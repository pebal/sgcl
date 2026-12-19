//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/socks5_server.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/detail/scheduler_core.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/error.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/socket.h>
#include <sgcl/net/socks5.h>

#include <sgcl/net/socks5_server.h>
#include <sgcl/async/select.h>
#include <sgcl/net/dns.h>
#include <sgcl/async/wait_group.h>
#include <src/net/detail/relay.h>
#include <src/net/socks5_server_state.h>
#include <src/net/socket_state.h>
#include <src/net/connection_state.h>
#include <sgcl/crypto/secure_zero.h>
#include <src/net/detail/lent.h>
#include <src/net/detail/wiping_text.h>
#include <src/net/detail/thrown.h>
#include <memory>
#include <algorithm>
#include <cstdio>
#include <exception>
#include <mutex>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::net {
    namespace detail {
        uint8_t socks5_rep_of(const io::error& e) noexcept {
            auto c = e.code();
            if (c == std::errc::permission_denied) {
                return 0x02;
            }
            if (c == std::errc::connection_refused) {
                return 0x05;
            }
            if (c == std::errc::network_unreachable) {
                return 0x03;
            }
            if (c == std::errc::host_unreachable || c == make_error_code(net::errc::host_not_found)) {
                return 0x04;
            }
            if (c == std::errc::timed_out) {
                return 0x06;
            }
            return 0x01;
        }

        void socks5_put_endpoint(std::string& out, const endpoint& e) {
            auto a = e.address();
            auto b = a.bytes();
            if (a.is_v4() || a.is_v4_mapped()) {
                out += char(Socks5Ipv4);
                out.append(reinterpret_cast<const char*>(b.data()) + 12, 4);
            } else {
                out += char(Socks5Ipv6);
                out.append(reinterpret_cast<const char*>(b.data()), 16);
            }
            out += char(e.port() >> 8);
            out += char(e.port());
        }

        std::string socks5_reply(uint8_t rep, const endpoint& bound) {
            std::string out;
            out += char(Socks5Version);
            out += char(rep);
            out += char(0);
            if (bound.is_valid()) {
                socks5_put_endpoint(out, bound);
            } else {
                out.append("\x01\x00\x00\x00\x00\x00\x00", 7);
            }
            return out;
        }

        int socks5_read_address(std::string_view b, std::string& target, size_t& used) {
            if (b.empty()) {
                return 0;
            }
            uint8_t atyp = uint8_t(b[0]);
            size_t n;
            if (atyp == Socks5Ipv4) {
                n = 1 + 4 + 2;
            } else if (atyp == Socks5Ipv6) {
                n = 1 + 16 + 2;
            } else if (atyp == Socks5Domain) {
                if (b.size() < 2) {
                    return 0;
                }
                n = 2 + size_t(uint8_t(b[1])) + 2;
                if (uint8_t(b[1]) == 0) {
                    return -1;
                }
            } else {
                return -2;
            }
            if (b.size() < n) {
                return 0;
            }
            uint16_t port = uint16_t(uint8_t(b[n - 2]) << 8 | uint8_t(b[n - 1]));
            if (atyp == Socks5Ipv4) {
                target = std::to_string(uint8_t(b[1])) + "." + std::to_string(uint8_t(b[2])) + "." + std::to_string(uint8_t(b[3])) + "." + std::to_string(uint8_t(b[4]));
            } else if (atyp == Socks5Ipv6) {
                array<uint8_t, 16> bytes;
                for (size_t i = 0; i < 16; ++i) {
                    bytes[i] = uint8_t(b[1 + i]);
                }
                target = "[" + std::string(ip_address::v6(bytes).to_string().as_string_view()) + "]";
            } else {
                target.assign(b.data() + 2, uint8_t(b[1]));
                for (char c : target) {
                    if (uint8_t(c) <= ' ' || c == ':' || c == '[' || c == ']' || uint8_t(c) == 0x7F) {
                        return -1;   // a name that is no host
                    }
                }
            }
            target += ":" + std::to_string(port);
            used = n;
            return 1;
        }

        int socks5_take_greeting(std::string_view b, bool user_pass, size_t& used, uint8_t& method) noexcept {
            if (!b.empty() && uint8_t(b[0]) != Socks5Version) {
                return -1;   // not SOCKS5: told at its first byte
            }
            if (b.size() < 2 || b.size() < 2 + size_t(uint8_t(b[1]))) {
                return 0;
            }
            std::string_view methods = b.substr(2, uint8_t(b[1]));
            uint8_t wanted = user_pass ? Socks5UserPass : Socks5NoAuth;
            method = methods.find(char(wanted)) != std::string_view::npos ? wanted : Socks5NoAcceptable;
            used = 2 + methods.size();
            return 1;
        }

        constinit std::atomic<void (*)(std::string_view)> socks5_handshake_test_hook = {nullptr};

        int socks5_take_userpass(std::string_view b, size_t& used, std::string& user, crypto::secret_text& password) {
            if (b.size() < 2) {
                return 0;
            }
            if (uint8_t(b[0]) != 1) {
                return -1;
            }
            size_t ulen = uint8_t(b[1]);
            if (ulen == 0) {
                return -1;
            }
            if (b.size() < 3 + ulen) {
                return 0;
            }
            size_t plen = uint8_t(b[2 + ulen]);
            if (b.size() < 3 + ulen + plen) {
                return 0;
            }
            user.assign(b.data() + 2, ulen);
            password = crypto::secret_text(std::string_view(b.data() + 3 + ulen, plen));
            used = 3 + ulen + plen;
            return 1;
        }

        int socks5_take_request(std::string_view b, size_t& used, uint8_t& cmd, std::string& target) {
            if (!b.empty() && uint8_t(b[0]) != Socks5Version) {
                return -1;
            }
            if (b.size() < 4) {
                return 0;
            }
            size_t n = 0;
            int r = socks5_read_address(b.substr(3), target, n);
            if (r <= 0) {
                return r;
            }
            cmd = uint8_t(b[1]);
            used = 3 + n;
            return 1;
        }

        async::task<> socks5_relay(net::connection a, net::connection b, duration idle) noexcept {
            tracked_ptr<RelayActivity> activity = relay_activity();
            auto there = async::spawn(relay_pump(a, b, idle, activity));
            co_await relay_pump(b, a, idle, activity);
            co_await there;
            (void)a.close();
            (void)b.close();
        }

        void Socks5UdpNames::keep(std::string name, const ip_address& a, time_point now) {
            Entry e{std::move(name), a, now + Keep};
            if (entries.size() < Max) {
                entries.push_back(std::move(e));
                return;
            }
            size_t oldest = 0;
            for (size_t i = 1; i < entries.size(); ++i) {
                if (entries[i].until < entries[oldest].until) {
                    oldest = i;
                }
            }
            entries[oldest] = std::move(e);
        }

        bool Socks5UdpNames::may_look_up(time_point now) noexcept {
            if (now - window >= std::chrono::seconds(1)) {
                window = now;
                lookups = 0;
            }
            if (lookups >= LookupsPerSecond) {
                return false;
            }
            ++lookups;
            return true;
        }

        async::task<> socks5_udp_relay(net::udp::socket u, net::connection control, tracked_ptr<Socks5ServerSettings> cfg, endpoint peer, endpoint client_hint) noexcept {
            const ip_address client_ip = peer.address();
            const duration idle = cfg->idle_timeout;
            endpoint client = client_hint.port() ? client_hint : endpoint();
            async::stop_source ended;
            auto watch = async::spawn([](net::connection control, async::stop_source ended, net::udp::socket u) -> async::task<> {
                char b[256];
                const span<byte> room(reinterpret_cast<byte*>(b), sizeof b);
                ConnImpl& impl = ConnectionAccess::impl(control);   // the frame's `control` keeps it
                for (;;) {   // the association lasts as long as its TCP connection (§7)
                    // what is there now (net's try_read), the readiness waited for in this frame: an idle
                    // association holds no read's frames (DESIGN 582)
                    bool slow = false;
                    auto t = impl.try_read(room, slow);
                    if (slow) {
                        auto r = co_await net::detail::async_lent_read(control, room);
                        if (!r || *r == 0) {
                            break;
                        }
                        continue;
                    }
                    if (!t || (*t && **t == 0)) {
                        break;
                    }
                    if (!*t) {
                        if (auto ready = co_await impl.raw_readable(); !ready) {
                            break;
                        }
                    }
                }
                ended.request_stop();
                (void)u.close();
            }(control, ended, u));
            // a datagram whole (64 KiB, past a managed array's page) in a block taken once a datagram is there
            // and given back when the socket has none: an idle association holds no block (DESIGN 582)
            // rules-lint: ok fixed: one datagram's block, given back before each wait
            std::unique_ptr<char[]> block;
            UdpImpl& socket = UdpAccess::impl(u);   // the frame's u keeps it
            bool drained = false;                   // the last receive found none: the wait starts at once
            // rules-lint: ok a bounded cache of names
            Socks5UdpNames names;
            const bool v4 = u.local_endpoint().address().unmap().is_v4();   // the family the relay sends in
            for (;;) {
                if (idle > duration::zero()) {
                    u.set_read_deadline(sgcl::clock::now() + idle);   // silent both ways that long: the association ends
                }
                if (!block) {
                    if (!co_await socket._co_readable(drained)) {
                        break;
                    }
                    block = std::make_unique_for_overwrite<char[]>(Socks5UdpBlock);
                }
                auto got = socket._receive_now(span<byte>(reinterpret_cast<byte*>(block.get()), Socks5UdpBlock));
                if (!got) {
                    break;
                }
                drained = !*got;
                if (drained) {
                    block.reset();
                    continue;
                }
                const udp::datagram* d = &**got;
                std::string_view data(block.get(), d->size);
                bool from_client = d->from.address() == client_ip && (!client.port() || d->from.port() == client.port());
                if (from_client) {
                    client = d->from;
                    // RSV RSV FRAG ATYP DST.ADDR DST.PORT DATA; a fragment (FRAG != 0) is dropped (§7)
                    if (data.size() < 4 || data[0] != 0 || data[1] != 0 || data[2] != 0) {
                        continue;
                    }
                    // rules-lint: ok short: a target (at most 255 bytes)
                    std::string target;
                    size_t used = 0;
                    if (socks5_read_address(data.substr(3), target, used) != 1) {
                        continue;
                    }
                    if (cfg->allow && !cfg->allow(peer, string(target))) {
                        continue;   // each datagram's target, as a request's
                    }
                    auto hp = split_host_port(target);
                    if (!hp) {
                        continue;
                    }
                    auto port = parse_port(hp->port);
                    if (!port) {
                        continue;
                    }
                    // rules-lint: ok short: a host
                    std::string host(hp->host);
                    optional<ip_address> address;
                    if (auto ip = ip_address::parse(string(host))) {
                        address = *ip;
                    } else {
                        const time_point now = sgcl::clock::now();
                        address = names.find(host, now);
                        if (!address) {
                            if (!names.may_look_up(now)) {
                                continue;   // past the lookups of a second
                            }
                            auto found = co_await net::dns::async_lookup(string(host), ended.token());
                            if (!found || found->empty()) {
                                continue;
                            }
                            address = (*found)[0];
                            for (auto& a : *found) {   // one of the relay socket's family ("localhost": ::1 first on macOS)
                                if (a.unmap().is_v4() == v4) {
                                    address = a;
                                    break;
                                }
                            }
                            names.keep(std::move(host), *address, sgcl::clock::now());
                        }
                    }
                    const endpoint to(*address, *port);
                    if (cfg->allow_address && !address_allowed(to, cfg->allow_address)) {
                        continue;   // the address it would reach, refused (the unspecified one with it)
                    }
                    (void)co_await net::detail::async_lent_send_to(u, span<const byte>(reinterpret_cast<const byte*>(data.data()) + 3 + used, data.size() - 3 - used), to);
                } else if (client.port()) {
                    // rules-lint: ok one datagram, at most 64 KiB; the suspensions are sends to a UDP socket, which no peer holds open
                    std::string out("\x00\x00\x00", 3);
                    socks5_put_endpoint(out, d->from);
                    out.append(data.data(), data.size());
                    (void)co_await net::detail::async_lent_send_to(u, span<const byte>(reinterpret_cast<const byte*>(out.data()), out.size()), client);
                }
            }
            (void)u.close();
            (void)control.close();
            co_await watch;
        }

        async::task<> socks5_bind_watch(net::connection c, async::stop_source stop, tracked_ptr<Socks5BindWait> wait) noexcept {
            char b[512];
            for (;;) {
                // no more than one byte past Max read: the bytes kept never pass it by more
                const size_t room = std::min(sizeof b, Socks5BindWait::Max + 1 - std::min(wait->early.size(), Socks5BindWait::Max));
                auto r = co_await net::detail::async_lent_read(c, span<byte>(reinterpret_cast<byte*>(b), room));
                if (r && *r > 0) {
                    wait->early.append(b, *r);
                    if (!wait->waiting.load()) {
                        co_return;
                    }
                    if (wait->early.size() <= Socks5BindWait::Max) {
                        continue;
                    }
                }
                if (wait->waiting.load()) {
                    stop.request_stop();   // the client gone, the server closing, or too much sent: the wait ends
                }
                co_return;
            }
        }

        // What the client sent next, into the handshake's buffer. RFC 1929's PASSWD may be in it (RULES 3.17): the
        // frame's block is zeroed once appended, and a growth zeroes the block it leaves (wiping_append), so no copy of
        // the password stays in the frame or in a freed block (a request cut by the network, its rest grown in)
        async::task<bool> socks5_read_more(net::connection& c, std::string& buf) noexcept {
            char block[512];
            auto r = co_await net::detail::async_lent_read(c, span<byte>(reinterpret_cast<byte*>(block), sizeof block));
            if (!r || *r == 0) {
                co_return false;
            }
            wiping_append(buf, block, *r);
            crypto::detail::secure_zero(block, *r);
            co_return true;
        }

        // What a request leads to once answered: a tunnel's other end, or a UDP association's socket; neither:
        // the connection ends
        struct Socks5Next {
            net::connection tunnel;
            tracked_ptr<Socks5Held> held;   // the tunnel's entry in the server's list, let go of at the relay's end
            net::udp::socket udp;
            endpoint peer;   // the client's, and the address it gave for its datagrams
            endpoint hint;
        };

        // A hook of the program's that threw inside a client's work told to
        // on_error (a line on stderr without it), named with the client
        // (DESIGN 1244)
        void socks5_hook_threw(const Socks5ServerSettings& cfg, const endpoint& client, std::string_view hook, const std::exception_ptr& e) noexcept {
            net::detail::tell_error(cfg.on_error, "socks5", net::detail::thrown_text(string::concat(client.to_string(), ": ", hook), e));
        }

        // The handshake and the request, up to the reply that starts the relay: its frame (the request's
        // strings, the dial's stop source, the reply's awaiters) is given back before the relay runs: an idle
        // tunnel holds its two blocks and under 8 KiB beside them (DESIGN 582)
        async::task<Socks5Next> socks5_handshake(tracked_ptr<Socks5ServerImpl> s, tracked_ptr<Socks5ServerSettings> cfg, net::connection c) noexcept {
            const endpoint peer = c.remote_endpoint();
            // rules-lint: ok short: a reply
            auto send = [&](std::string bytes) -> async::task<bool> {
                co_return bool(co_await net::detail::async_lent_write(c, span<const byte>(reinterpret_cast<const byte*>(bytes.data()), bytes.size())));
            };
            if (cfg->timeout > duration::zero()) {
                c.set_deadline(sgcl::clock::now() + cfg->timeout);   // the handshake's whole
            }
            // rules-lint: ok short: a handshake (at most about 600 bytes by the protocol), zeroed
            std::string buf;
            // Until a request has been read, buf may hold a password the
            // protocol did not ask for: a client may send its RFC 1929
            // sub-negotiation behind the greeting whatever the server then
            // answers — USER/PASS, the refusal 05 FF, or no authentication,
            // whose request then reads those bytes and does not read. So the
            // whole buffer, its room past size() included (an erase leaves a
            // copy of the bytes it moved there), is zeroed on every way out
            // until a request has been read: every refusal (a greeting or a
            // sub-negotiation of another version, no acceptable method, a
            // failed authentication, a request that does not read) and the
            // end of the connection (RULES 3.17). It is disarmed once a
            // request has been read: then the buffer's front was that request
            // (VER 5), the PASSWD of USER/PASS before it zeroed in place, and
            // what stands behind it are the client's bytes for the target
            struct WipeBuffer {
                std::string& buf;
                bool armed = true;

                ~WipeBuffer() {
                    if (armed) {
                        crypto::detail::secure_zero(buf.data(), buf.capacity());
                    }
                    if (auto hook = socks5_handshake_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
                        hook(std::string_view(buf.data(), buf.capacity()));
                    }
                }
            } wipe{buf};
            size_t used = 0;
            // the greeting: VER NMETHODS METHODS
            uint8_t method = 0;
            // who is served: authenticate or clients decides; with neither
            // nobody, unless allow_anonymous names the open server (DESIGN
            // 1465): the greeting answered 05 FF, no acceptable method (RFC
            // 1928 §3), nothing read or started after it
            const bool open = cfg->authenticate || !cfg->clients.empty() || cfg->allow_anonymous;
            for (;;) {
                int r = socks5_take_greeting(buf, bool(cfg->authenticate), used, method);
                if (r < 0) {
                    co_return {};
                }
                if (r > 0) {
                    break;
                }
                if (!co_await socks5_read_more(c, buf)) {
                    co_return {};
                }
            }
            if (!open) {
                method = Socks5NoAcceptable;
            }
            buf.erase(0, used);
            // the erase moved the bytes behind the greeting down and left the
            // last `used` of them past size(), inside the capacity (the old
            // size was size() + used): a PASSWD sent with the greeting
            crypto::detail::secure_zero(buf.data() + buf.size(), used);
            if (!co_await send(std::string{char(Socks5Version), char(method)}) || method == Socks5NoAcceptable) {
                co_return {};
            }
            if (method == Socks5UserPass) {
                // rules-lint: ok short: a user (at most 255 bytes)
                std::string user;
                crypto::secret_text password;   // the wire's password, held for the hook's call
                for (;;) {
                    int r = socks5_take_userpass(buf, used, user, password);
                    if (r < 0) {
                        co_return {};
                    }
                    if (r > 0) {
                        break;
                    }
                    if (!co_await socks5_read_more(c, buf)) {
                        co_return {};
                    }
                }
                // the password's bytes in the read buffer (after VER ULEN UNAME PLEN) zeroed before the buffer moves on
                crypto::detail::secure_zero(buf.data() + 3 + user.size(), password.size());
                buf.erase(0, used);
                bool ok = false;
                try {
                    ok = cfg->authenticate(string(user), password.as_string_view());
                } catch (...) {
                    // a hook that throws: on_error told, the client answered
                    // as for a failed authentication and closed (DESIGN 1244)
                    password.clear();
                    socks5_hook_threw(*cfg, peer, "authenticate", std::current_exception());
                }
                password.clear();   // zeroed once the hook answered, before the reply is sent
                (void)co_await send(std::string{char(1), char(ok ? 0 : 1)});
                if (!ok) {
                    co_return {};   // RFC 1929 §2: the connection closed after a failure
                }
            }
            // the request: VER CMD RSV ATYP DST.ADDR DST.PORT
            // rules-lint: ok short: a target (at most 255 bytes)
            std::string target;
            uint8_t cmd = 0;
            for (;;) {
                int r = socks5_take_request(buf, used, cmd, target);
                if (r < 0) {
                    (void)co_await send(socks5_reply(r == -2 ? 0x08 : 0x01, endpoint()));   // address type not supported; a general failure
                    co_return {};
                }
                if (r > 0) {
                    break;
                }
                if (!co_await socks5_read_more(c, buf)) {
                    co_return {};
                }
            }
            wipe.armed = false;   // a request read: nothing behind it the protocol asked for (above)
            buf.erase(0, used);
            c.set_deadline(time_point());
            if (cfg->allow) {
                bool allowed = false;
                bool threw = false;
                try {
                    allowed = cfg->allow(peer, string(target));
                } catch (...) {
                    socks5_hook_threw(*cfg, peer, "allow", std::current_exception());
                    threw = true;
                }
                if (!allowed) {
                    (void)co_await send(socks5_reply(threw ? 0x01 : 0x02, endpoint()));   // a general failure (the hook threw, DESIGN 1244); not allowed by the ruleset
                    co_return {};
                }
            }
            if (cmd == Socks5Connect) {
                async::stop_source dial_stop(s->closed.token());   // a close() of the server ends the dial
                if (cfg->timeout > duration::zero()) {
                    dial_stop.stop_after(cfg->timeout);
                }
                expected<net::connection, io::error> out = unexpected(io::error(io::errc::closed, "socks5 dial", string()));
                bool threw = false;
                try {
                    out = cfg->dial ? co_await cfg->dial(string(target), dial_stop.token())
                                    : co_await net::detail::dial(string(target), dial_stop.token(), time_point(), cfg->allow_address);
                } catch (...) {
                    // dial, or allow_address inside the library's dial, threw:
                    // on_error told, the client answered a general failure (DESIGN 1244)
                    socks5_hook_threw(*cfg, peer, cfg->dial ? "dial" : "allow_address", std::current_exception());
                    threw = true;
                }
                dial_stop.request_stop();
                if (threw) {
                    (void)co_await send(socks5_reply(0x01, endpoint()));
                    co_return {};
                }
                if (!out) {
                    (void)co_await send(socks5_reply(socks5_rep_of(out.error()), endpoint()));
                    co_return {};
                }
                tracked_ptr<Socks5Held> held = s->keep(*out);
                if (!held) {   // made as close() ran: closed at once, the client with it
                    co_return {};
                }
                endpoint bound = out->local_endpoint();
                if (!co_await send(socks5_reply(0x00, bound.is_valid() ? bound : c.local_endpoint()))) {
                    (void)out->close();
                    (void)s->let_go(held);
                    co_return {};
                }
                if (!buf.empty()) {   // the client's bytes that came with the request
                    if (!co_await relay_first(*out, span<const byte>(reinterpret_cast<const byte*>(buf.data()), buf.size()), cfg->idle_timeout)) {
                        (void)out->close();
                        (void)s->let_go(held);
                        co_return {};
                    }
                }
                co_return Socks5Next{.tunnel = *out, .held = held};
            }
            if (cmd == Socks5Bind && cfg->bind && !cfg->dial) {
                // the peer the client expects (DST.ADDR, RFC 1928 §4): a connection from another address is
                // closed and the wait goes on; the unspecified address takes any
                vector<ip_address> wanted;
                if (auto hp = split_host_port(target)) {
                    const string host(hp->host);
                    if (auto ip = ip_address::parse(host)) {
                        if (!ip->unmap().is_unspecified()) {   // ::ffff:0.0.0.0 too: any peer
                            wanted.push_back(ip->unmap());
                        }
                    } else {
                        async::stop_source look_stop;
                        if (cfg->timeout > duration::zero()) {
                            look_stop.stop_after(cfg->timeout);
                        }
                        auto found = co_await net::dns::async_lookup(host, look_stop.token());
                        look_stop.request_stop();
                        if (!found || found->empty()) {
                            (void)co_await send(socks5_reply(found ? 0x04 : socks5_rep_of(found.error()), endpoint()));
                            co_return {};
                        }
                        for (auto& a : *found) {
                            wanted.push_back(a.unmap());
                        }
                    }
                }
                // a listener on the address the client reached us by; its address told (the first reply), the
                // connection that comes (the second, with its peer), then the relay
                endpoint here = c.local_endpoint();
                auto l = net::tcp::listen(string(endpoint(here.address(), 0).to_string()));
                if (!l) {
                    (void)co_await send(socks5_reply(0x01, endpoint()));
                    co_return {};
                }
                if (!co_await send(socks5_reply(0x00, l->local_endpoint()))) {
                    (void)l->close();
                    co_return {};
                }
                async::stop_source wait_stop;
                if (cfg->timeout > duration::zero()) {
                    wait_stop.stop_after(cfg->timeout);
                }
                auto closer = async::spawn([](net::listener l, async::stop_token t) -> async::task<> {
                    co_await async::select(t.on_stop([] {}));
                    (void)l.close();
                }(*l, wait_stop.token()));
                // the client's connection watched while it waits: its end (or the server's close) ends the wait,
                // and what it sends meanwhile (and with the request) goes to the peer first
                tracked_ptr<Socks5BindWait> wait = make_tracked<Socks5BindWait>();
                wait->early = std::move(buf);
                auto watch = async::spawn(socks5_bind_watch(c, wait_stop, wait));
                net::connection in;
                bool threw = false;   // allow_address threw: the wait ends, the client answered a general failure (DESIGN 1244)
                for (;;) {
                    auto a = co_await l->async_accept();
                    if (!a) {
                        break;   // the wait's end (timeout), or the listener closed
                    }
                    const endpoint from = a->remote_endpoint();
                    bool taken = wanted.empty() || std::find(wanted.begin(), wanted.end(), from.address().unmap()) != wanted.end();
                    if (taken && cfg->allow_address) {
                        try {
                            taken = cfg->allow_address(from);
                        } catch (...) {
                            socks5_hook_threw(*cfg, peer, "allow_address", std::current_exception());
                            threw = true;
                            taken = false;
                        }
                    }
                    if (threw) {
                        (void)a->close();
                        break;
                    }
                    if (taken) {
                        in = *a;
                        break;
                    }
                    (void)a->close();   // not the peer expected, or refused: the wait goes on
                }
                wait->waiting.store(false);
                c.set_read_deadline(sgcl::clock::now());   // the watch's read ended
                co_await watch;
                // the watch done: the client's bytes of the wait are this
                // frame's from here, given back when it ends, on every way
                // out, and not with the wait's record at the sweep, which
                // the collector's trigger would not hasten (DESIGN 1388)
                // rules-lint: ok early bytes (at most 64 KiB) relayed under the idle timeout (package 1413's mark)
                std::string early = std::move(wait->early);
                c.set_read_deadline(time_point());
                wait_stop.request_stop();
                co_await closer;
                if (!in) {
                    (void)co_await send(socks5_reply(threw ? 0x01 : 0x06, endpoint()));
                    co_return {};
                }
                tracked_ptr<Socks5Held> held = s->keep(in);
                if (!held) {   // taken as close() ran: closed at once, the client with it
                    co_return {};
                }
                if (!co_await send(socks5_reply(0x00, in.remote_endpoint()))) {
                    (void)in.close();
                    (void)s->let_go(held);
                    co_return {};
                }
                if (!early.empty()) {   // up to 64 KB: a peer that does not read holds it no longer than a relay's write
                    if (!co_await relay_first(in, span<const byte>(reinterpret_cast<const byte*>(early.data()), early.size()), cfg->idle_timeout)) {
                        (void)in.close();
                        (void)s->let_go(held);
                        co_return {};
                    }
                }
                co_return Socks5Next{.tunnel = in, .held = held};
            }
            if (cmd == Socks5Udp && cfg->udp && !cfg->dial) {
                endpoint here = c.local_endpoint();
                auto u = net::udp::bind(string(endpoint(here.address(), 0).to_string()));
                if (!u) {
                    (void)co_await send(socks5_reply(0x01, endpoint()));
                    co_return {};
                }
                if (!co_await send(socks5_reply(0x00, u->local_endpoint()))) {
                    (void)u->close();
                    co_return {};
                }
                // the client's own address and port when it gave them (zeros: learnt from its first datagram)
                endpoint hint;
                if (auto e = endpoint::parse(string(target)); e && !e->address().unmap().is_unspecified()) {
                    hint = *e;
                }
                co_return Socks5Next{.udp = *u, .peer = peer, .hint = hint};
            }
            (void)co_await send(socks5_reply(0x07, endpoint()));   // command not supported
            co_return {};
        }

        async::task<> socks5_serve(tracked_ptr<Socks5ServerImpl> s, tracked_ptr<Socks5ServerSettings> cfg, net::connection c) noexcept {
            Socks5Next next = co_await socks5_handshake(s, cfg, c);
            if (next.tunnel) {
                co_await socks5_relay(c, next.tunnel, cfg->idle_timeout);   // closes both
                (void)s->let_go(next.held);
            } else if (next.udp) {
                co_await socks5_udp_relay(next.udp, c, cfg, next.peer, next.hint);
            }
        }

        async::task<> socks5_serve_one(tracked_ptr<Socks5ServerImpl> s, tracked_ptr<Socks5ServerSettings> cfg, net::connection c, tracked_ptr<Socks5Held> held, ip_address peer) noexcept {
            // every way a client ends comes back here: the handshake's failure
            // or timeout, the relay's end, close(), and a hook of the
            // program's that throws (the handshake's are caught where they
            // are called and answered; a UDP association's allow and
            // allow_address end it here): on_error told, the client's places
            // given back as at any end, the server going on (DESIGN 1244). A
            // catch, not a guard whose destructor gives them back: that
            // destructor would run on the sweep's thread too, for a frame
            // found unreachable, and touch a server dying in the same sweep
            // (RULES 3.8)
            try {
                co_await socks5_serve(s, cfg, c);
            } catch (...) {
                socks5_hook_threw(*cfg, c.remote_endpoint(), "a hook", std::current_exception());
            }
            (void)c.close();
            {
                std::lock_guard g(s->lock);
                (void)s->let_go_locked(held);   // its entry, in constant time
                if (peer.is_valid()) {
                    s->addresses.leave(peer);   // the place of its address given back
                }
            }
            s->count.fetch_sub(1);
            s->running.done();
        }

        // A client of a Unix socket's own (Socks5ServerImpl::unix_peers): no
        // network address, the connection a Unix socket's (its path set),
        // and no PROXY header: a header's connection is judged by the address
        // it gives, and one that gives none (LOCAL, UNKNOWN, a v2 family of no
        // IP) may carry a client of any host the balancer relays, so it is
        // not taken as this machine's (DESIGN 1465, round 2)
        static bool socks5_unix_peer(const net::connection& c) noexcept {
            const auto& impl = net::detail::ConnectionAccess::impl(c);   // an accepted connection: never empty
            return !impl.remote_endpoint().address().is_valid() && !impl.path().empty() && !impl.proxy_header();
        }

        async::task<expected<void, io::error>> socks5_accept_loop(tracked_ptr<Socks5ServerImpl> s, tracked_ptr<Socks5ServerSettings> cfg, net::listener l) noexcept {
            {
                std::lock_guard g(s->lock);
                s->listeners.push_back(l);
            }
            // a close() or shutdown() that came first: its flag is set before
            // it takes the lock, so either it saw the listener or this sees it
            if (s->closing.load()) {
                (void)l.close();
                co_return unexpected(net_error(net::errc::server_closed, "socks5 serve", string()));
            }
            for (;;) {
                auto c = co_await l.async_accept();
                if (!c) {
                    if (s->closing.load() || c.error().code() == io::errc::closed) {   // closed by close(), shutdown() or the program
                        co_return unexpected(net_error(net::errc::server_closed, "socks5 serve", string()));
                    }
                    if (cfg->on_error) {
                        net::detail::tell_error(cfg->on_error, "socks5", c.error().message());   // what on_error throws dropped, as everywhere (DESIGN 1244)
                    }
                    co_return unexpected(c.error());
                }
                if (!cfg->clients.empty() && !cfg->clients.contains(c->remote_endpoint().address()) && !(s->unix_peers && socks5_unix_peer(*c))) {
                    (void)c->close();   // not one of the clients served
                    continue;
                }
                // past the limit, or past the share of the client's address
                // (max_connections_per_address, DESIGN 1098; checked second,
                // as the mail servers do, DESIGN 1044): closed at once, before
                // anything is made for it. A client without an IP address (a
                // unix socket's) counts in no address; an IPv4-mapped address
                // counts as its IPv4 one. The slot is taken before the check
                // and given back on a refusal, so that two accept loops of the
                // server never both take its last one
                const size_t served = s->count.fetch_add(1);   // the clients served before this one
                if (cfg->max_connections && served >= cfg->max_connections) {
                    s->count.fetch_sub(1);
                    (void)c->close();
                    continue;
                }
                ip_address peer;   // the address this client holds a place of; none (is_valid() false) when it holds none
                if (cfg->max_connections_per_address) {
                    const ip_address a = c->remote_endpoint().address().unmap();
                    if (a.is_v4() || a.is_v6()) {
                        if (!s->enter_address(a, cfg->max_connections_per_address)) {
                            s->count.fetch_sub(1);
                            (void)c->close();
                            continue;
                        }
                        peer = a;
                    }
                }
                s->running.add();
                tracked_ptr<Socks5Held> held = s->hold(*c);
                if (s->closing.load()) {
                    (void)c->close();   // accepted as close() ran: its relay ends at once
                }
                async::go(socks5_serve_one(s, cfg, *c, std::move(held), peer));
            }
        }
    }

    // socks5::server (defined outside struct socks5: its members moved and
    // its state hidden by hand, the tool takes such a class for a
    // specialization; DESIGN 571 point 2)
    socks5::server::server()
    : _impl(make_tracked<detail::Socks5ServerImpl>()) {
    }

    void socks5::server::close() const {
        // every wake below (a read or an accept the closes end, the dials'
        // stop) that cannot start a worker is queued for the workers' next
        // start rather than thrown (DESIGN 1130): close() throws nothing (its
        // page)
        async::detail::QuietWakes quiet;
        _impl->closing.store(true);
        _impl->closed_now.store(true);   // before the lock: a connection out kept after the copy sees it (keep)
        vector<net::listener> ls;
        vector<tracked_ptr<detail::Socks5Held>> cs;
        {
            std::lock_guard g(_impl->lock);
            ls = _impl->listeners;
            cs = _impl->conns;
        }
        for (auto& l : ls) {
            (void)l.close();
        }
        for (auto& h : cs) {
            (void)h->c.close();   // set at the record's making, never written again
        }
        _impl->closed.request_stop();   // the dials in progress stopped, last: everything else is closed already
    }

    size_t socks5::server::connections() const noexcept {
        return _impl->count.load();
    }

    auto socks5::server::_settings() const -> tracked_ptr<detail::Socks5ServerSettings> {
        tracked_ptr cfg = make_tracked<detail::Socks5ServerSettings>();
        cfg->authenticate = authenticate;
        cfg->allow = allow;
        cfg->allow_address = allow_address;
        cfg->clients = clients;
        cfg->dial = dial;
        cfg->bind = bind;
        cfg->udp = udp;
        cfg->timeout = timeout;
        cfg->idle_timeout = idle_timeout;
        cfg->max_connections = max_connections;
        cfg->on_error = on_error;
        cfg->max_connections_per_address = max_connections_per_address;
        cfg->allow_anonymous = allow_anonymous;
        return cfg;
    }

    auto socks5::server::async_serve(const net::listener& l) const -> async::task<expected<void, io::error>> {
        io::detail::held(l, "net::listener");   // an empty listener: its logic_error at the call, before a task (DESIGN 1100)
        return detail::socks5_accept_loop(_impl, _settings(), l);
    }

    auto socks5::server::_co_serve_address(tracked_ptr<detail::Socks5ServerImpl> s, tracked_ptr<detail::Socks5ServerSettings> cfg, string address) noexcept -> async::task<expected<void, io::error>> {
        auto l = net::tcp::listen(address);
        if (!l) {
            co_return unexpected(l.error());
        }
        co_return co_await detail::socks5_accept_loop(s, cfg, *l);
    }

    auto socks5::server::_co_shutdown(tracked_ptr<detail::Socks5ServerImpl> s) noexcept -> async::task<> {
        s->closing.store(true);
        vector<net::listener> ls;
        {
            std::lock_guard g(s->lock);
            ls = s->listeners;
        }
        for (auto& l : ls) {
            (void)l.close();
        }
        co_await s->running;
    }
}

namespace sgcl::inline v1::net {
    namespace detail {
        auto Socks5UdpNames::find(std::string_view name, time_point now) const noexcept -> optional<ip_address> {
            for (auto& e : entries) {
                if (e.name == name && now < e.until) {
                    return e.address;
                }
            }
            return nullopt;
        }
    }
}
