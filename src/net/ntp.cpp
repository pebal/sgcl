//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/ntp.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/promise.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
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
#include <sgcl/net/ip.h>
#include <sgcl/net/socket.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/zone.h>
#include <src/net/detail/nts.h>

#include <sgcl/net/ntp.h>
#include <sgcl/async/select.h>
#include <sgcl/crypto/random.h>
#include <src/net/ntp_state.h>
#include <src/net/detail/lent.h>
#include <src/net/detail/thrown.h>
#include <atomic>
#include <mutex>
#include <string_view>

#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <string>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::net::ntp {
    const std::error_category& category() noexcept {
        static const detail::NtpCategory instance;
        return instance;
    }

    namespace detail {
        int64_t ntp_to_unix_nanos(uint64_t ts, int64_t now_nanos) noexcept {
            uint64_t secs = ts >> 32;
            uint64_t frac = ts & 0xFFFFFFFFu;
            int64_t nanos_frac = int64_t((frac * 1000000000ull) >> 32);
            int64_t now_secs = now_nanos / 1000000000 + NtpUnixOffset;   // now on NTP's scale
            int64_t era = now_secs >> 32;
            int64_t best = (era << 32) + int64_t(secs);
            for (int64_t e : {era - 1, era + 1}) {
                int64_t t = (e << 32) + int64_t(secs);
                if ((t > now_secs ? t - now_secs : now_secs - t) < (best > now_secs ? best - now_secs : now_secs - best)) {
                    best = t;
                }
            }
            return (best - NtpUnixOffset) * 1000000000 + nanos_frac;
        }

        uint64_t ntp_from_unix_nanos(int64_t nanos) noexcept {
            int64_t secs = nanos / 1000000000 + NtpUnixOffset;
            int64_t rest = nanos % 1000000000;
            if (rest < 0) {
                rest += 1000000000;
                --secs;
            }
            uint64_t frac = (uint64_t(rest) << 32) / 1000000000ull;
            return uint64_t(uint32_t(secs)) << 32 | frac;
        }

        void ntp_request(uint8_t* p, uint64_t transmit) noexcept {
            for (int i = 0; i < 48; ++i) {
                p[i] = 0;
            }
            p[0] = (0 << 6) | (4 << 3) | 3;
            ntp_put64(p + 40, transmit);
        }

        expected<response, io::error> ntp_read(const uint8_t* p, size_t n, uint64_t sent_transmit, int64_t t1, int64_t t4, const string& what) {
            if (n < 48) {
                return unexpected(ntp_error(errc::malformed, "ntp", string("a packet shorter than 48 bytes")));
            }
            int leap = p[0] >> 6;
            int version = (p[0] >> 3) & 7;
            int mode = p[0] & 7;
            int stratum = p[1];
            if (mode != 4 || version < 1 || version > 4) {
                return unexpected(ntp_error(errc::malformed, "ntp", string("not a server's answer")));
            }
            if (ntp_u64(p + 24) != sent_transmit) {
                return unexpected(ntp_error(errc::malformed, "ntp", string("an answer to another query")));   // originate is not our transmit: a stale or a forged packet
            }
            if (stratum == 0) {
                std::string code(reinterpret_cast<const char*>(p + 12), 4);
                while (!code.empty() && code.back() == '\0') {
                    code.pop_back();
                }
                return unexpected(ntp_error(errc::kiss_of_death, "ntp", string(code)));
            }
            uint64_t transmit = ntp_u64(p + 40);
            if (leap == 3 || stratum > 15 || transmit == 0) {
                return unexpected(ntp_error(errc::unsynchronized, "ntp", what));
            }
            int64_t t2 = ntp_to_unix_nanos(ntp_u64(p + 32), t1);
            int64_t t3 = ntp_to_unix_nanos(transmit, t1);
            response r;
            r.offset = std::chrono::nanoseconds(((t2 - t1) + (t3 - t4)) / 2);
            int64_t d = (t4 - t1) - (t3 - t2);
            r.delay = std::chrono::nanoseconds(d < 0 ? 0 : d);
            r.time = time::datetime::from_unix_nano(t3, time::zone::utc());
            r.stratum = stratum;
            r.leap = leap;
            r.version = version;
            r.poll = int(int8_t(p[2]));
            r.precision = 1.0;
            int8_t prec = int8_t(p[3]);
            for (int i = 0; i < (prec < 0 ? -prec : prec); ++i) {
                r.precision = prec < 0 ? r.precision / 2 : r.precision * 2;
            }
            r.root_delay = ntp_short(ntp_u32(p + 4));
            r.root_dispersion = ntp_short(ntp_u32(p + 8));
            if (stratum == 1) {
                std::string code(reinterpret_cast<const char*>(p + 12), 4);
                while (!code.empty() && code.back() == '\0') {
                    code.pop_back();
                }
                r.reference_id = string(code);
            } else {
                r.reference_id = net::ip_address::v4(p[12], p[13], p[14], p[15]).to_string();
            }
            uint64_t ref = ntp_u64(p + 16);
            r.reference_time = time::datetime::from_unix_nano(ref ? ntp_to_unix_nanos(ref, t1) : 0, time::zone::utc());
            return r;
        }

        async::task<expected<response, io::error>> ntp_query(string server, options o) noexcept {
            // rules-lint: ok the program's server, held for the call it awaits
            std::string address(server.as_string_view());
            auto hp = net::detail::split_host_port(address);
            if (!hp || hp->host.empty()) {
                address += ":123";
            }
            // an address: the socket made here (a UDP connect does not wait); a name: resolved by the task form
            auto hp2 = net::detail::split_host_port(address);
            bool literal = hp2 && net::ip_address::parse(string(hp2->host)).has_value();
            auto u = literal ? net::udp::connect(string(address)) : co_await net::udp::async_connect(string(address));
            if (!u) {
                co_return unexpected(u.error());
            }
            uint8_t packet[48];
            uint8_t in[512];
            // the transmit timestamp: the clock's seconds with random low bits of the fraction, so that an answer
            // cannot be guessed (RFC 5905 §9.1's advice), echoed back as originate
            int64_t t1 = time::detail::now_nanos();
            uint64_t transmit = ntp_from_unix_nanos(t1);
            uint8_t noise[2];
            crypto::random::fill(span<byte>(reinterpret_cast<byte*>(noise), 2));
            transmit = (transmit & ~uint64_t(0xFFFF)) | uint64_t(noise[0]) << 8 | noise[1];
            ntp_request(packet, transmit);
            if (o.timeout > duration::zero()) {
                u->set_read_deadline(sgcl::clock::now() + o.timeout);
            }
            if (auto w = co_await net::detail::async_lent_send(*u, span<const byte>(reinterpret_cast<const byte*>(packet), 48)); !w) {
                (void)u->close();
                co_return unexpected(w.error());
            }
            // a stop closes the socket, which ends the wait
            tracked_ptr<async::promise<bool>> done = make_tracked<async::promise<bool>>();
            std::atomic<bool> stopped = {false};
            async::task<> closer;
            if (o.stop.stop_possible()) {
                closer = async::spawn([](net::udp::socket u, async::stop_token stop, tracked_ptr<async::promise<bool>> done, std::atomic<bool>* stopped) -> async::task<> {
                    bool now = false;
                    co_await async::select(stop.on_stop([&] { now = true; }), done->on_done([] {}));
                    if (now) {
                        stopped->store(true);
                        (void)u.close();
                    }
                }(*u, o.stop, done, &stopped));
            }
            auto finish = [&]() -> async::task<> {
                done->set_value(true);
                if (o.stop.stop_possible()) {
                    co_await closer;
                }
            };
            for (;;) {
                auto got = co_await net::detail::async_lent_receive_from(*u, span<byte>(reinterpret_cast<byte*>(in), sizeof in));   // the frame's buffer, lent (DESIGN 827)
                expected<size_t, io::error> r = got ? expected<size_t, io::error>(got->size) : expected<size_t, io::error>(unexpected(got.error()));
                int64_t t4 = time::detail::now_nanos();
                if (!r) {
                    (void)u->close();
                    co_await finish();
                    if (stopped.load()) {
                        co_return unexpected(io::error(error_code(ECANCELED, std::system_category()), "ntp", server));
                    }
                    co_return unexpected(r.error());
                }
                auto resp = ntp_read(in, *r, transmit, t1, t4, server);
                if (!resp && resp.error().code() == errc::malformed && resp.error().path().as_string_view() == "an answer to another query") {
                    continue;   // a stray datagram: the answer may still come
                }
                (void)u->close();
                co_await finish();
                co_return resp;
            }
        }

        uint32_t ntp_short_of(duration d) noexcept {
            int64_t ns = d.nanoseconds();
            if (ns <= 0) {
                return 0;
            }
            const unsigned __int128 v = (unsigned __int128)ns * 65536 / 1000000000;
            return v > 0xFFFFFFFFu ? 0xFFFFFFFFu : uint32_t(v);
        }

        size_t ntp_answer(const uint8_t* in, size_t n, uint8_t* out, const NtpServerSettings& s, int64_t t2, int64_t t3) noexcept {
            if (n < 48) {
                return 0;
            }
            const int version = (in[0] >> 3) & 7;
            const int mode = in[0] & 7;
            if (mode != 3 || version < 1 || version > 4) {
                return 0;
            }
            for (int i = 0; i < 48; ++i) {
                out[i] = 0;
            }
            const int stratum = s.stratum < 1 ? 1 : s.stratum > 15 ? 15 : s.stratum;
            out[0] = uint8_t((s.unsynchronized ? 3 : 0) << 6 | version << 3 | 4);
            out[1] = uint8_t(s.unsynchronized ? 16 : stratum);
            out[2] = in[2];          // the client's poll, echoed
            out[3] = uint8_t(-20);   // a microsecond's precision, about 2^-20 s
            const uint32_t rd = ntp_short_of(s.root_delay);
            const uint32_t rdisp = ntp_short_of(s.root_dispersion);
            for (int i = 0; i < 4; ++i) {
                out[4 + i] = uint8_t(rd >> (24 - 8 * i));
                out[8 + i] = uint8_t(rdisp >> (24 - 8 * i));
            }
            if (s.reference_ready) {
                for (int i = 0; i < 4; ++i) {
                    out[12 + i] = s.reference[i];
                }
            } else {
                ntp_reference_of(s, stratum, out + 12);
            }
            ntp_put64(out + 16, ntp_from_unix_nanos(t2 - t2 % 1000000000));   // the reference time: this second
            for (int i = 0; i < 8; ++i) {
                out[24 + i] = in[40 + i];   // originate: the client's transmit, as it sent it
            }
            ntp_put64(out + 32, ntp_from_unix_nanos(t2));
            ntp_put64(out + 40, ntp_from_unix_nanos(t3));
            return 48;
        }

        // A callable of the program threw inside a peer's unit: on_error
        // told "<what><peer>" with the exception's text (DESIGN 1244). Out
        // of line, called from the coroutine's catch: the peer's text is
        // built in a buffer of this call's own stack, which a coroutine
        // frame would otherwise keep the address of across its suspensions
        // (DESIGN 823, tools/coro_stack_spill.py)
        SGCL_NOINLINE void ntp_report_thrown(const NtpServerSettings& cfg, std::string_view what, const endpoint& peer, const std::exception_ptr& e) {
            net::detail::tell_error(cfg.on_error, "ntp", net::detail::thrown_text(string::concat(what, peer.to_string()), e));
        }

        async::task<expected<void, io::error>> ntp_serve(tracked_ptr<NtpServerState> st, tracked_ptr<NtpServerSettings> cfg, net::udp::socket u) noexcept {
            {
                std::lock_guard<std::mutex> g(st->lock);
                st->sockets.push_back(u);
            }
            if (st->closed.load()) {
                (void)u.close();
            }
            // an NTS request is about a kilobyte (RFC 8915 §5.7): the buffers hold NtsMaxPacket
            vector<byte> in_buffer(NtsMaxPacket), out_buffer(NtsMaxPacket);
            uint8_t* in = reinterpret_cast<uint8_t*>(in_buffer.data());
            uint8_t* out = reinterpret_cast<uint8_t*>(out_buffer.data());
            // the program's clock that throws: that request goes unanswered
            // and on_error is told; the serve goes on with the next datagram
            // (DESIGN 1244)
            auto clock_of = [&](int64_t& t, const endpoint& from) -> bool {
                if (!cfg->clock) {
                    t = time::detail::now_nanos();
                    return true;
                }
                try {
                    t = cfg->clock();
                    return true;
                } catch (...) {
                    ntp_report_thrown(*cfg, "the clock, for a request of ", from, std::current_exception());
                    return false;
                }
            };
            for (;;) {
                auto d = co_await u.async_receive_from(in_buffer.as_slice());
                if (!d) {
                    if (st->closed.load()) {
                        co_return unexpected(net::detail::net_error(net::errc::server_closed, "ntp serve", u.local_endpoint().to_string()));
                    }
                    if (u.is_closed()) {
                        co_return unexpected(d.error());
                    }
                    continue;   // an ICMP error of a client gone, reported on the next receive
                }
                // T2 once a datagram came: a failed receive (the end by
                // close()) reads no clock of the program's (DESIGN 1144)
                int64_t t2 = 0;
                if (!clock_of(t2, d->from)) {
                    continue;
                }
                if (d->truncated) {
                    continue;
                }
                int64_t t3 = 0;
                if (!clock_of(t3, d->from)) {
                    continue;
                }
                size_t n = 0;
                if (nts_request_has_nts(in, d->size)) {
                    n = nts_answer(in, d->size, out, NtsMaxPacket, *cfg, *cfg->cookie_keys, t2, t3);
                } else if (!cfg->require_nts) {
                    n = ntp_answer(in, d->size, out, *cfg, t2, t3);
                }
                if (n == 0) {
                    continue;
                }
                if (co_await net::detail::async_lent_send_to(u, span<const byte>(reinterpret_cast<const byte*>(out), n), d->from)) {
                    st->answered.fetch_add(1, std::memory_order_relaxed);
                }
            }
        }
    }

    server::server()
    : _s(make_tracked<detail::NtpServerState>()) {
    }

    void server::close() const {
        _s->closed.store(true);
        vector<net::udp::socket> all;
        vector<net::listener> listeners;
        {
            std::lock_guard<std::mutex> g(_s->lock);
            all = _s->sockets;
            listeners = _s->listeners;
        }
        for (auto& u : all) {
            (void)u.close();
        }
        for (auto& l : listeners) {
            (void)l.close();
        }
    }

    uint64_t server::answered() const noexcept {
        return _s->answered.load(std::memory_order_relaxed);
    }
}

namespace sgcl::inline v1::net::ntp {
    namespace detail {
        auto NtpCategory::message(int c) const noexcept -> std::string {
            switch (static_cast<errc>(c)) {
                case errc::kiss_of_death: return "kiss-o'-death";
                case errc::unsynchronized: return "the server is not synchronized";
                case errc::malformed: return "malformed NTP packet";
                case errc::nts_key_exchange: return "the NTS key exchange failed";
                case errc::nts_refused: return "the server refused the NTS cookies";
            }
            return "unknown ntp error";
        }

        void ntp_put64(uint8_t* p, uint64_t v) noexcept {
            for (int i = 0; i < 8; ++i) {
                p[i] = uint8_t(v >> (56 - 8 * i));
            }
        }

        void ntp_reference_of(const NtpServerSettings& s, int stratum, uint8_t out[4]) noexcept {
            out[0] = out[1] = out[2] = out[3] = 0;
            std::string_view ref = s.reference_id.as_string_view();
            if (stratum > 1) {
                if (auto p = net::ip_address::parse(s.reference_id); p && p->is_v4()) {
                    auto b = p->bytes();
                    for (int i = 0; i < 4; ++i) {
                        out[i] = b[size_t(12 + i)];
                    }
                    return;
                }
            }
            for (size_t i = 0; i < 4 && i < ref.size(); ++i) {
                out[i] = uint8_t(ref[i]);
            }
        }
    }

    auto server::_settings() const -> tracked_ptr<detail::NtpServerSettings> {
        tracked_ptr cfg = make_tracked<detail::NtpServerSettings>();
        cfg->stratum = stratum;
        cfg->reference_id = reference_id;
        cfg->root_delay = root_delay;
        cfg->root_dispersion = root_dispersion;
        cfg->unsynchronized = unsynchronized;
        cfg->clock = clock;
        cfg->cookie_keys = cookie_keys._s;
        cfg->nts_tls = nts_tls;
        cfg->nts_server = nts_server;
        cfg->nts_port = nts_port;
        cfg->require_nts = require_nts;
        cfg->on_error = on_error;
        cfg->max_connections = max_connections;
        cfg->max_connections_per_address = max_connections_per_address;
        detail::ntp_reference_of(*cfg, stratum < 1 ? 1 : stratum > 15 ? 15 : stratum, cfg->reference);   // once, not per request
        cfg->reference_ready = true;
        return cfg;
    }

    auto server::async_serve(const net::udp::socket& u) const -> async::task<expected<void, io::error>> {
        io::detail::held(u, "net::udp::socket");   // an empty socket: its logic_error at the call, before a task (DESIGN 1100)
        return detail::ntp_serve(_s, _settings(), u);
    }

    auto server::async_serve_key_exchange(const net::listener& l) const -> async::task<expected<void, io::error>> {
        io::detail::held(l, "net::listener");   // an empty listener: its logic_error at the call, before a task (DESIGN 1100)
        return _co_serve_ke(_s, _settings(), l);
    }

    auto server::_co_serve_address(tracked_ptr<detail::NtpServerState> s, tracked_ptr<detail::NtpServerSettings> cfg, string address) noexcept -> async::task<expected<void, io::error>> {
        auto u = co_await net::udp::async_bind(address);
        if (!u) {
            co_return unexpected(u.error());
        }
        co_return co_await detail::ntp_serve(s, cfg, *u);
    }
}

namespace sgcl::inline v1::net::ntp {
    expected<response, io::error> query(const string& server, const options& o) {
        return async_query(server, o).wait();
    }

    async::task<expected<response, io::error>> async_query(string server, options o) noexcept {
        if (o.nts) {
            return detail::nts_query_once(std::move(server), std::move(o));
        }
        return detail::ntp_query(std::move(server), std::move(o));
    }
}
