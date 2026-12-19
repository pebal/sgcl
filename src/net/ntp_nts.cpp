//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::ntp's Network Time Security (RFC 8915): the client (ntp::client, and
// query() with options::nts), the key exchange's client and server, the
// cookie keys (src/net/detail/nts.h for the codecs)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/promise.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/error.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/ntp.h>
#include <sgcl/async/select.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/net/socket.h>
#include <sgcl/net/tls.h>
#include <sgcl/time/datetime.h>
#include <src/net/ntp_state.h>
#include <src/net/detail/nts.h>
#include <src/net/detail/lent.h>
#include <src/net/detail/thrown.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <exception>
#include <mutex>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace sgcl::inline v1::net::ntp {
    namespace detail {
        NtpClientState::~NtpClientState() {
            crypto::detail::secure_zero(c2s, sizeof c2s);
            crypto::detail::secure_zero(s2c, sizeof s2c);
        }

        namespace {
            // "host:port" of a host and a port, an IPv6 host in brackets
            std::string join_host_port(std::string_view host, uint16_t port) {
                std::string h(host);
                if (!h.empty() && h.back() == '.') {
                    h.pop_back();   // a FQDN of record 6 (§4.1.7) resolves the same without its root
                }
                if (h.find(':') != std::string::npos && (h.empty() || h.front() != '[')) {
                    h = "[" + h + "]";
                }
                return h + ":" + std::to_string(port);
            }

            // The host of "host[:port]" and the port given or `fallback`
            bool split(const string& address, std::string& host, uint16_t& port, uint16_t fallback) {
                std::string_view v = address.as_string_view();
                auto hp = net::detail::split_host_port(v);
                if (hp && !hp->host.empty()) {
                    auto p = net::detail::parse_port(hp->port);
                    if (!p) {
                        return false;
                    }
                    host = std::string(hp->host);
                    port = *p;
                    return true;
                }
                if (v.empty()) {
                    return false;
                }
                host = std::string(v);
                if (host.size() > 2 && host.front() == '[' && host.back() == ']') {
                    host = host.substr(1, host.size() - 2);
                }
                port = fallback;
                return true;
            }

            // A stop closes the socket (or connection), which ends the wait; the watcher ends with `done`
            template<class Closable>
            async::task<> close_on_stop(Closable c, async::stop_token stop, tracked_ptr<async::promise<bool>> done, tracked_ptr<std::atomic<bool>> stopped) {
                bool now = false;
                co_await async::select(stop.on_stop([&] { now = true; }), done->on_done([] {}));
                if (now) {
                    stopped->store(true);
                    (void)c.close();
                }
            }

            io::error cancelled(const string& server) noexcept {
                return io::error(error_code(ECANCELED, std::system_category()), "ntp", server);
            }
        }

        // The key exchange (RFC 8915 §4) of the client's server: its keys, cookies and NTPv4 server put into
        // the state, replacing what it held
        async::task<expected<void, io::error>> nts_key_exchange(tracked_ptr<NtpClientState> st) noexcept {
            // rules-lint: ok the program's server, held for the call it awaits
            std::string host;
            uint16_t port = 0;
            if (!split(st->server, host, port, NtsKePort)) {
                co_return unexpected(net::detail::net_error(net::errc::invalid_address, "nts key exchange", st->server));
            }
            if (st->o.stop.stop_requested()) {
                co_return unexpected(cancelled(st->server));
            }
            tls::config cfg = st->o.tls ? *st->o.tls : tls::config();
            cfg.alpn = {string("ntske/1")};
            cfg.min_version = tls::version::tls13;
            cfg.max_version = tls::version::tls13;
            if (st->o.timeout > duration::zero()) {
                cfg.handshake_timeout = st->o.timeout;
            }
            const time_point deadline = st->o.timeout > duration::zero() ? sgcl::clock::now() + st->o.timeout : time_point();
            auto c = co_await tls::async_connect(string(join_host_port(host, port)), cfg);
            if (!c) {
                co_return unexpected(c.error());
            }
            const string peer = c->remote_endpoint().address().to_string();
            auto agreed = tls::state_of(*c);
            if (!agreed || agreed->alpn.as_string_view() != "ntske/1" || agreed->version != tls::version::tls13) {
                (void)c->close();
                co_return unexpected(ntp_error(errc::nts_key_exchange, "nts key exchange", string("the server did not agree to ntske/1 over TLS 1.3")));
            }
            if (deadline != time_point()) {
                c->set_deadline(deadline);
            }
            tracked_ptr<async::promise<bool>> done = make_tracked<async::promise<bool>>();
            tracked_ptr<std::atomic<bool>> stopped = make_tracked<std::atomic<bool>>(false);
            async::task<> closer;
            if (st->o.stop.stop_possible()) {
                closer = async::spawn(close_on_stop(*c, st->o.stop, done, stopped));
            }
            // rules-lint: ok fixed: two numbers
            const std::vector<uint16_t> offered = {NtsAeadSivCmac256, NtsAeadGcmSiv128};
            // rules-lint: ok short: a fixed request
            const std::string request = nts_ke_request(offered);
            auto w = co_await net::detail::async_lent_write(*c, span<const byte>(reinterpret_cast<const byte*>(request.data()), request.size()));
            // the response read until its End of Message, at most NtsMaxKeResponse bytes
            vector<byte> buffer(4096);
            size_t have = 0;
            size_t end = 0;
            size_t scanned = 0;   // the records before it walked: each once, however the stream is cut
            optional<io::error> failed;
            if (!w) {
                failed = w.error();
            }
            while (!failed) {
                if (have == buffer.size()) {
                    if (buffer.size() >= NtsMaxKeResponse) {
                        failed = ntp_error(errc::nts_key_exchange, "nts key exchange", string("a response past 64 KB"));
                        break;
                    }
                    vector<byte> bigger(buffer.size() * 2);
                    sgcl::detail::copy_bytes(bigger.data(), buffer.data(), have);
                    buffer = std::move(bigger);
                }
                auto r = co_await net::detail::async_lent_read(*c, span<byte>(buffer.data() + have, buffer.size() - have));
                if (!r) {
                    failed = r.error();
                    break;
                }
                if (*r == 0) {
                    failed = ntp_error(errc::nts_key_exchange, "nts key exchange", string("the server closed before End of Message"));
                    break;
                }
                have += *r;
                end = nts_ke_end(reinterpret_cast<const uint8_t*>(buffer.data()), have, scanned);
                if (end) {
                    break;
                }
            }
            done->set_value(true);
            if (st->o.stop.stop_possible()) {
                co_await closer;
            }
            if (stopped->load()) {
                (void)c->close();
                co_return unexpected(cancelled(st->server));
            }
            if (failed) {
                (void)c->close();
                co_return unexpected(*failed);
            }
            auto got = nts_ke_read_response(reinterpret_cast<const uint8_t*>(buffer.data()), end, offered);
            if (!got) {
                (void)c->close();
                co_return unexpected(got.error());
            }
            const size_t key_size = NtsAead::key_size(got->aead);
            uint8_t context[5] = {0, 0, uint8_t(got->aead >> 8), uint8_t(got->aead), 0};
            auto c2s = tls::export_keying_material(*c, NtsExporterLabel, span<const byte>(reinterpret_cast<const byte*>(context), 5), key_size);
            context[4] = 1;
            auto s2c = tls::export_keying_material(*c, NtsExporterLabel, span<const byte>(reinterpret_cast<const byte*>(context), 5), key_size);
            (void)c->close();
            if (!c2s || !s2c) {
                co_return unexpected(!c2s ? c2s.error() : s2c.error());
            }
            {
                std::lock_guard<std::mutex> g(st->m);
                ++st->generation;
                st->aead = got->aead;
                st->key_size = key_size;
                sgcl::detail::copy_bytes(st->c2s, c2s->as_span().data(), key_size);
                sgcl::detail::copy_bytes(st->s2c, s2c->as_span().data(), key_size);
                st->cookies.clear();
                for (auto& k : got->cookies) {
                    st->cookies.push_back(std::move(k));
                }
                // §4.1.7: without record 6, the NTPv4 server at the same IP address as the key exchange's
                st->ntp_host = got->server.empty() ? peer : string(got->server);
                st->ntp_port = got->port ? got->port : 123;
            }
            co_return expected<void, io::error>();   // the exported keys zeroed as they go (secret_bytes)
        }

        namespace {
            // What one query took from the state: a cookie and the keys it goes with
            struct NtsTicket {
                uint64_t generation = 0;
                uint16_t aead = 0;
                uint8_t c2s[32] = {};
                uint8_t s2c[32] = {};
                size_t key_size = 0;
                std::string cookie;
                size_t placeholders = 0;
                std::string address;

                ~NtsTicket() {
                    crypto::detail::secure_zero(c2s, sizeof c2s);
                    crypto::detail::secure_zero(s2c, sizeof s2c);
                }
            };

            bool take(NtpClientState& st, NtsTicket& t) {
                std::lock_guard<std::mutex> g(st.m);
                if (st.aead == 0 || st.cookies.empty()) {
                    return false;
                }
                t.generation = st.generation;
                t.aead = st.aead;
                t.key_size = st.key_size;
                sgcl::detail::copy_bytes(t.c2s, st.c2s, st.key_size);
                sgcl::detail::copy_bytes(t.s2c, st.s2c, st.key_size);
                t.cookie = std::move(st.cookies.front());
                st.cookies.pop_front();
                // §5.7: N placeholders so that N + 1 cookies back bring the jar to eight
                const size_t held = st.cookies.size();
                t.placeholders = held + 1 >= NtsCookiesHeld ? 0 : NtsCookiesHeld - held - 1;
                t.address = join_host_port(st.ntp_host.as_string_view(), st.ntp_port);
                return true;
            }

            void give_back(NtpClientState& st, uint64_t generation, std::vector<std::string>& cookies) {
                std::lock_guard<std::mutex> g(st.m);
                if (st.generation != generation) {
                    return;   // a new exchange since: its cookies are the ones to use
                }
                for (auto& c : cookies) {
                    if (st.cookies.size() >= NtsCookiesHeld) {
                        break;
                    }
                    st.cookies.push_back(std::move(c));
                }
            }

            void drop(NtpClientState& st, uint64_t generation) {
                std::lock_guard<std::mutex> g(st.m);
                if (st.generation == generation) {
                    st.cookies.clear();
                    st.aead = 0;
                }
            }

            enum class NtsOutcome : uint8_t {
                answered,
                nak,
                failed
            };

            // One authenticated exchange with the NTPv4 server: the request of the ticket sent, the datagrams
            // read until one authenticates (or the NAK echoing the UID), the timeout or the stop
            async::task<NtsOutcome> nts_exchange(tracked_ptr<NtpClientState> st, NtsTicket& t, expected<response, io::error>& out) {
                const string what = st->server;
                auto u = co_await net::udp::async_connect(string(t.address));
                if (!u) {
                    out = unexpected(u.error());
                    co_return NtsOutcome::failed;
                }
                NtsAead c2s, s2c;
                c2s.set(t.aead, t.c2s, t.key_size);
                s2c.set(t.aead, t.s2c, t.key_size);
                uint8_t uid[NtsUniqueIdSize];
                crypto::random::fill(span<byte>(reinterpret_cast<byte*>(uid), sizeof uid));
                const int64_t t1 = time::detail::now_nanos();
                uint64_t transmit = ntp_from_unix_nanos(t1);
                uint8_t noise[2];
                crypto::random::fill(span<byte>(reinterpret_cast<byte*>(noise), 2));
                transmit = (transmit & ~uint64_t(0xFFFF)) | uint64_t(noise[0]) << 8 | noise[1];
                vector<byte> packet(NtsMaxPacket);
                const size_t n = nts_request(reinterpret_cast<uint8_t*>(packet.data()), packet.size(), transmit, uid, t.cookie, t.placeholders, c2s);
                if (n == 0) {
                    (void)u->close();
                    out = unexpected(ntp_error(errc::nts_key_exchange, "ntp", string("a cookie too long for a request")));
                    co_return NtsOutcome::failed;
                }
                if (st->o.timeout > duration::zero()) {
                    u->set_read_deadline(sgcl::clock::now() + st->o.timeout);
                }
                if (auto w = co_await net::detail::async_lent_send(*u, span<const byte>(packet.data(), n)); !w) {
                    (void)u->close();
                    out = unexpected(w.error());
                    co_return NtsOutcome::failed;
                }
                tracked_ptr<async::promise<bool>> done = make_tracked<async::promise<bool>>();
                tracked_ptr<std::atomic<bool>> stopped = make_tracked<std::atomic<bool>>(false);
                async::task<> closer;
                if (st->o.stop.stop_possible()) {
                    closer = async::spawn(close_on_stop(*u, st->o.stop, done, stopped));
                }
                vector<byte> in(NtsMaxPacket);
                NtsOutcome outcome = NtsOutcome::failed;
                for (;;) {
                    auto r = co_await u->async_receive(in.as_slice());
                    const int64_t t4 = time::detail::now_nanos();
                    if (!r) {
                        out = stopped->load() ? unexpected(cancelled(what)) : unexpected(r.error());
                        break;
                    }
                    const uint8_t* p = reinterpret_cast<const uint8_t*>(in.data());
                    auto reply = nts_read_reply(p, *r, uid, s2c);
                    if (!reply) {
                        continue;   // not authenticated: a spoofed or stray datagram, waited past (§5.7)
                    }
                    if (*r < 48 || ntp_u64(p + 24) != transmit) {
                        continue;   // authentic but not this request's (its originate is not our transmit)
                    }
                    if (reply->nak) {
                        outcome = NtsOutcome::nak;
                        break;
                    }
                    auto resp = ntp_read(p, 48, transmit, t1, t4, what);
                    if (resp) {
                        resp->authenticated = true;
                        give_back(*st, t.generation, reply->cookies);
                    }
                    out = std::move(resp);
                    outcome = NtsOutcome::answered;
                    break;
                }
                (void)u->close();
                done->set_value(true);
                if (st->o.stop.stop_possible()) {
                    co_await closer;
                }
                co_return outcome;
            }
        }

        namespace {
            // RFC 8915 §4.2: the nth retry no sooner than min(10 * 1.5^(n-1), 432000) s after the exchange before
            duration ke_retry_interval(uint32_t n) noexcept {
                double s = 10;
                for (uint32_t i = 1; i < n && s < 432000; ++i) {
                    s *= 1.5;
                }
                return std::chrono::milliseconds(int64_t(std::min(s, 432000.0) * 1000));
            }

            // A key exchange may start now: a retry (one after an exchange that failed, or after one whose keys
            // never got an answer) waits out its interval; refused, the error says how long is left
            optional<io::error> ke_start(NtpClientState& st) {
                std::lock_guard<std::mutex> g(st.m);
                if (st.ke_unconfirmed) {
                    ++st.ke_retries;   // the last exchange's keys never worked: this one is a retry
                    st.ke_unconfirmed = false;
                }
                const time_point now = sgcl::clock::now();
                if (st.ke_retries > 0) {
                    const time_point next = st.ke_last + ke_retry_interval(st.ke_retries);
                    if (now < next) {
                        const int64_t left = std::chrono::duration_cast<std::chrono::milliseconds>(next - now).count();
                        return ntp_error(errc::nts_key_exchange, "nts key exchange",
                                         string("a retry before its interval (RFC 8915 4.2): " + std::to_string((left + 999) / 1000) + " s left"));
                    }
                }
                st.ke_last = now;
                return nullopt;
            }

            void ke_end(NtpClientState& st, bool made) {
                std::lock_guard<std::mutex> g(st.m);
                if (made) {
                    st.ke_unconfirmed = true;
                } else {
                    ++st.ke_retries;
                }
            }

            // An authenticated answer: the exchange's keys work, the retries start again from the first
            void ke_confirmed(NtpClientState& st) {
                std::lock_guard<std::mutex> g(st.m);
                st.ke_retries = 0;
                st.ke_unconfirmed = false;
            }

            async::task<expected<void, io::error>> ke_paced(tracked_ptr<NtpClientState> st) noexcept {
                if (auto refused = ke_start(*st)) {
                    co_return unexpected(*refused);
                }
                auto ke = co_await nts_key_exchange(st);
                ke_end(*st, bool(ke));
                co_return ke;
            }
        }

        async::task<expected<response, io::error>> nts_query(tracked_ptr<NtpClientState> st) noexcept {
            bool exchanged = false;   // a key exchange made by this query
            for (;;) {
                // rules-lint: ok a ticket of the exchange, short
                NtsTicket t;
                if (!take(*st, t)) {
                    if (exchanged) {
                        co_return unexpected(ntp_error(errc::nts_key_exchange, "ntp", string("no cookie")));
                    }
                    auto ke = co_await ke_paced(st);
                    if (!ke) {
                        co_return unexpected(ke.error());
                    }
                    exchanged = true;
                    continue;
                }
                expected<response, io::error> out = unexpected(ntp_error(errc::malformed, "ntp", st->server));
                NtsOutcome o = co_await nts_exchange(st, t, out);
                if (o == NtsOutcome::nak) {
                    // §5.7: the cookies refused: dropped, one new exchange, then refused for good
                    drop(*st, t.generation);
                    if (exchanged) {
                        co_return unexpected(ntp_error(errc::nts_refused, "ntp", st->server));
                    }
                    auto ke = co_await ke_paced(st);
                    if (!ke) {
                        co_return unexpected(ke.error());
                    }
                    exchanged = true;
                    continue;
                }
                if (o == NtsOutcome::answered && out) {
                    ke_confirmed(*st);
                }
                co_return out;
            }
        }

        async::task<expected<response, io::error>> nts_query_once(string server, options o) noexcept {
            tracked_ptr<NtpClientState> st = make_tracked<NtpClientState>();
            st->server = std::move(server);
            st->o = std::move(o);
            co_return co_await nts_query(st);
        }
    }

    // ------------------------------------------------------------ ntp::client
    client::client()
    : client(string("pool.ntp.org")) {
    }

    client::client(const string& server, const options& o)
    : _s(make_tracked<detail::NtpClientState>()) {
        _s->server = server;
        _s->o = o;
    }

    expected<response, io::error> client::query() const {
        return async_query().wait();
    }

    async::task<expected<response, io::error>> client::async_query() const noexcept {
        if (!_s->o.nts) {
            return detail::ntp_query(_s->server, _s->o);
        }
        return detail::nts_query(_s);
    }

    size_t client::cookies() const noexcept {
        std::lock_guard<std::mutex> g(_s->m);
        return _s->cookies.size();
    }

    // ------------------------------------------------------------ ntp::cookie_keys
    cookie_keys::cookie_keys()
    : _s(make_tracked<detail::NtsCookieKeysState>()) {
    }

    cookie_keys::cookie_keys(tracked_ptr<detail::NtsCookieKeysState> s) noexcept
    : _s(std::move(s)) {
    }

    cookie_keys cookie_keys::from_secret(span<const byte> secret, duration period) {
        if (secret.empty()) {
            throw invalid_argument("sgcl::net::ntp::cookie_keys::from_secret: an empty secret");
        }
        if (period < std::chrono::seconds(1)) {
            throw invalid_argument("sgcl::net::ntp::cookie_keys::from_secret: a period under a second");
        }
        tracked_ptr<detail::NtsCookieKeysState> s = make_tracked<detail::NtsCookieKeysState>();
        s->derived = true;
        s->secret.assign(secret.data(), secret.data() + secret.size());
        s->period_ns = period.nanoseconds();
        return cookie_keys(s);
    }

    void cookie_keys::rotate() const noexcept {
        std::lock_guard<std::mutex> g(_s->m);
        if (!_s->derived) {
            ++_s->rotated;
        }
    }

    // ------------------------------------------------------------ the key exchange's server
    namespace detail {
        namespace {
            // A callable of the program threw inside a peer's unit: on_error
            // told "<what><peer>" with the exception's text (DESIGN 1244). Out
            // of line, called from the coroutine's catch: the peer's text is
            // built in a buffer of this call's own stack, which a coroutine
            // frame would otherwise keep the address of across its suspensions
            // (DESIGN 823, tools/coro_stack_spill.py)
            SGCL_NOINLINE void nts_report_thrown(const NtpServerSettings& cfg, std::string_view what, const endpoint& peer, const std::exception_ptr& e) {
                net::detail::tell_error(cfg.on_error, "ntp", net::detail::thrown_text(string::concat(what, peer.to_string()), e));
            }

            async::task<> ke_session(tracked_ptr<NtpServerState> st, tracked_ptr<NtpServerSettings> cfg, net::connection c) {
                auto agreed = tls::state_of(c);
                if (!agreed || agreed->alpn.as_string_view() != "ntske/1") {
                    (void)c.close();   // §4: ntske/1 or nothing
                    co_return;
                }
                // the request read until its End of Message, at most NtsMaxKeRequest bytes, within 10 s
                c.set_deadline(sgcl::clock::now() + std::chrono::seconds(10));
                vector<byte> buffer(1024);
                size_t have = 0, end = 0, scanned = 0;
                bool bad = false;
                for (;;) {
                    if (have == buffer.size()) {
                        if (buffer.size() >= NtsMaxKeRequest) {
                            bad = true;
                            break;
                        }
                        vector<byte> bigger(buffer.size() * 2);
                        sgcl::detail::copy_bytes(bigger.data(), buffer.data(), have);
                        buffer = std::move(bigger);
                    }
                    auto r = co_await net::detail::async_lent_read(c, span<byte>(buffer.data() + have, buffer.size() - have));
                    if (!r || *r == 0) {
                        bad = true;
                        break;
                    }
                    have += *r;
                    end = nts_ke_end(reinterpret_cast<const uint8_t*>(buffer.data()), have, scanned);
                    if (end) {
                        break;
                    }
                }
                // rules-lint: ok short: the server's key exchange answer
                std::string out;
                NtsKeRequest req;
                bool timed = true;   // false: the program's clock threw, the exchange answered an error
                if (bad) {
                    req.error = 1;   // §4.1.3: not complete within the timeout, or too long
                } else {
                    req = nts_ke_read_request(reinterpret_cast<const uint8_t*>(buffer.data()), end);
                }
                if (req.error >= 0) {
                    nts_ke_put16(out, true, NtsKeError, uint16_t(req.error));
                } else if (!req.ntpv4) {
                    nts_ke_put(out, true, NtsKeNextProtocol, nullptr, 0);
                } else if (req.aead == 0) {
                    nts_ke_put16(out, true, NtsKeNextProtocol, NtsProtocolNtpv4);
                    nts_ke_put(out, true, NtsKeAead, nullptr, 0);
                } else {
                    const size_t key_size = NtsAead::key_size(req.aead);
                    uint8_t context[5] = {0, 0, uint8_t(req.aead >> 8), uint8_t(req.aead), 0};
                    auto c2s = tls::export_keying_material(c, NtsExporterLabel, span<const byte>(reinterpret_cast<const byte*>(context), 5), key_size);
                    context[4] = 1;
                    auto s2c = tls::export_keying_material(c, NtsExporterLabel, span<const byte>(reinterpret_cast<const byte*>(context), 5), key_size);
                    if (!c2s || !s2c) {
                        nts_ke_put16(out, true, NtsKeError, 2);
                    } else {
                        nts_ke_put16(out, true, NtsKeNextProtocol, NtsProtocolNtpv4);
                        nts_ke_put16(out, true, NtsKeAead, req.aead);
                        if (!cfg->nts_server.empty()) {
                            nts_ke_put(out, false, NtsKeServer, cfg->nts_server.data(), cfg->nts_server.size());
                        }
                        if (cfg->nts_port) {
                            nts_ke_put16(out, false, NtsKePortRecord, cfg->nts_port);
                        }
                        int64_t now = 0;
                        try {
                            now = cfg->clock ? cfg->clock() : time::detail::now_nanos();
                        } catch (...) {
                            // the program's clock threw: on_error told, the
                            // exchange answered Internal Server Error (RFC
                            // 8915 §4.1.3, error code 2) and ended, the
                            // server going on (DESIGN 1244)
                            nts_report_thrown(*cfg, "the clock, for a key exchange of ", c.remote_endpoint(), std::current_exception());
                            timed = false;
                        }
                        if (!timed) {
                            out.clear();
                            nts_ke_put16(out, true, NtsKeError, 2);
                        } else {
                            for (size_t i = 0; i < NtsCookiesHeld; ++i) {
                                std::string cookie = nts_cookie_seal(*cfg->cookie_keys, now, req.aead, reinterpret_cast<const uint8_t*>(c2s->as_span().data()),
                                                                     reinterpret_cast<const uint8_t*>(s2c->as_span().data()), key_size);
                                // rules-lint: ok no secret: out takes the cookies, sealed by AES-SIV under the server's cookie key (nts_cookie_seal),
                                // sent in the clear in NTP requests (RFC 8915 section 5.7); c2s and s2c stay in secret_bytes
                                nts_ke_put(out, false, NtsKeCookie, cookie.data(), cookie.size());
                            }
                        }
                    }
                }
                nts_ke_put(out, true, NtsKeEnd, nullptr, 0);
                auto w = co_await net::detail::async_lent_write(c, span<const byte>(reinterpret_cast<const byte*>(out.data()), out.size()));
                if (w && timed && req.error < 0 && req.ntpv4 && req.aead) {
                    st->key_exchanges.fetch_add(1, std::memory_order_relaxed);
                }
                (void)co_await c.async_close();
            }

            // A place of the sessions in progress, unless they are at the cap
            // (zero: none): the count never passes it, even for a moment
            bool ke_take_place(std::atomic<size_t>& sessions, size_t cap) noexcept {
                size_t now = sessions.load(std::memory_order_relaxed);
                do {
                    if (cap && now >= cap) {
                        return false;
                    }
                } while (!sessions.compare_exchange_weak(now, now + 1, std::memory_order_relaxed));
                return true;
            }

            // One session to its end, then its places given back: of
            // max_connections, and of its address (peer; none: it holds
            // none), whatever ended it. A throw is held while they are given
            // back, then goes on (a catch, never a guard object, whose
            // destructor would run on the sweep's thread for a frame found
            // unreachable and touch a state dying in the same sweep: RULES 3.8)
            async::task<> ke_session_one(tracked_ptr<NtpServerState> st, tracked_ptr<NtpServerSettings> cfg, net::connection c, ip_address peer) {
                std::exception_ptr thrown;
                try {
                    co_await ke_session(st, cfg, c);
                } catch (...) {
                    thrown = std::current_exception();
                    (void)c.close();
                }
                if (peer.is_valid()) {
                    st->leave_address(peer);
                }
                st->ke_sessions.fetch_sub(1);
                if (thrown) {
                    std::rethrow_exception(thrown);
                }
            }
        }

        async::task<expected<void, io::error>> ntp_serve_ke(tracked_ptr<NtpServerState> st, tracked_ptr<NtpServerSettings> cfg, net::listener inner) noexcept {
            tls::config c = cfg->nts_tls;
            c.alpn = {string("ntske/1")};
            c.min_version = tls::version::tls13;
            c.max_version = tls::version::tls13;
            auto l = tls::listen(inner, c);
            if (!l) {
                (void)inner.close();
                co_return unexpected(l.error());
            }
            {
                std::lock_guard<std::mutex> g(st->lock);
                st->listeners.push_back(*l);
            }
            if (st->closed.load()) {
                (void)l->close();
            }
            for (;;) {
                auto c = co_await l->async_accept();
                if (!c) {
                    if (st->closed.load() || l->is_closed()) {
                        co_return unexpected(net::detail::net_error(net::errc::server_closed, "nts key exchange serve", l->local_endpoint().to_string()));
                    }
                    continue;
                }
                // past max_connections, or past the share of the client's
                // address (max_connections_per_address, checked second, as
                // the sibling servers do: DESIGN 1098, 1102): closed at once,
                // before a session is made for it. The place is taken by a
                // compare-exchange that never passes the cap, so that two
                // accept loops never both take the last one and
                // connections() never reads past it. A client without an IP
                // address (a unix socket's) counts in no address; an
                // IPv4-mapped address counts as its IPv4 one
                if (!ke_take_place(st->ke_sessions, cfg->max_connections)) {
                    (void)c->close();
                    continue;
                }
                ip_address peer;   // the address this session holds a place of; none (is_valid() false) when it holds none
                if (cfg->max_connections_per_address) {
                    const ip_address a = c->remote_endpoint().address().unmap();
                    if (a.is_v4() || a.is_v6()) {
                        if (!st->enter_address(a, cfg->max_connections_per_address)) {
                            st->ke_sessions.fetch_sub(1);
                            (void)c->close();
                            continue;
                        }
                        peer = a;
                    }
                }
                async::go(ke_session_one(st, cfg, *c, peer));
            }
        }
    }

    async::task<expected<void, io::error>> server::_co_serve_ke_address(tracked_ptr<detail::NtpServerState> s, tracked_ptr<detail::NtpServerSettings> cfg, string address) noexcept {
        if (cfg->nts_tls.identities.empty() && !cfg->nts_tls.identity_for) {
            co_return unexpected(io::error(error_code(EINVAL, std::system_category()), "nts key exchange serve", string("nts_tls has no identity")));
        }
        auto l = co_await net::tcp::async_listen(address);
        if (!l) {
            co_return unexpected(l.error());
        }
        co_return co_await detail::ntp_serve_ke(s, cfg, *l);
    }

    async::task<expected<void, io::error>> server::_co_serve_ke(tracked_ptr<detail::NtpServerState> s, tracked_ptr<detail::NtpServerSettings> cfg, net::listener l) noexcept {
        if (cfg->nts_tls.identities.empty() && !cfg->nts_tls.identity_for) {
            co_return unexpected(io::error(error_code(EINVAL, std::system_category()), "nts key exchange serve", string("nts_tls has no identity")));
        }
        co_return co_await detail::ntp_serve_ke(s, cfg, l);
    }

    uint64_t server::key_exchanges() const noexcept {
        return _s->key_exchanges.load(std::memory_order_relaxed);
    }

    size_t server::connections() const noexcept {
        return _s->ke_sessions.load(std::memory_order_relaxed);
    }
}
