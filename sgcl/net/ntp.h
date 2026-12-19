//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API, SGCL_TYPE_VISIBLE

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/net/socket.h>
#include <sgcl/net/tls.h>
#include <sgcl/net/family.h>
#include <sgcl/net/mixin/server.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/function.h>
#include <sgcl/core/string.h>
#include <sgcl/io/error.h>
#include <sgcl/time/datetime.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <system_error>
#include <type_traits>

// SNTP (RFC 4330, the client's part of NTPv4, RFC 5905): one query of a
// server and what its answer says of this machine's clock; and a server
// that answers from this machine's clock
namespace sgcl::inline v1::net::ntp {
    // What a server's answer may be refused for
    enum class SGCL_TYPE_VISIBLE errc {
        kiss_of_death = 1,     // stratum 0 with a code: DENY, RSTR (go away), RATE (ask less often); the code in the path
        unsynchronized,        // leap 3 or a stratum past 15: the server's clock is not set
        malformed,             // an answer that is not a server's to this query
        nts_key_exchange,      // NTS: the key exchange failed: the server's Error or Warning record (its code in the path), a
                               // malformed answer, no AEAD or protocol in common, no cookie, ALPN "ntske/1" not agreed
        nts_refused,           // NTS: the server answered NTS NAK (its cookies refused) again after a new key exchange
    };

    namespace detail {
        class NtpCategory
        : public std::error_category {
        public:
            const char* name() const noexcept override {
                return "ntp";
            }

            SGCL_API std::string message(int c) const noexcept override;
        };
    }

    // The category of errc, named "ntp"
    SGCL_API const std::error_category& category() noexcept;

    inline error_code make_error_code(errc e) noexcept {
        return error_code(static_cast<int>(e), category());
    }
}

template<>
struct std::is_error_code_enum<sgcl::net::ntp::errc> : std::true_type {};

namespace sgcl::inline v1::net::ntp {
    // What a server answered (RFC 5905 §7.3), and what it says of this
    // machine's clock: offset, the server's clock less this one's
    // (θ = ((T2 - T1) + (T3 - T4)) / 2), and delay, the round trip less the
    // server's time (δ = (T4 - T1) - (T3 - T2))
    struct response {
        duration offset;                  // add it to this clock to have the server's
        duration delay;                   // the round trip, the server's own time taken out
        time::datetime time;              // the server's clock when it answered (T3), in UTC
        int stratum = 0;                  // 1: a reference clock of its own (GPS, an atomic clock); 2..15: that many servers away
        int leap = 0;                     // 0 none, 1 a 61-second minute, 2 a 59-second minute at the end of the day
        int version = 0;                  // the server's NTP version
        string reference_id;              // stratum 1: its clock's code ("GPS", "PPS"); above: the upstream server's IPv4 address
        int poll = 0;                     // log2 of the server's poll interval in seconds
        double precision = 0;             // its clock's precision in seconds
        duration root_delay;              // the round trip to its reference clock
        duration root_dispersion;         // the error it allows itself to its reference clock
        time::datetime reference_time;    // when its clock was last set, in UTC
        bool authenticated = false;       // the answer authenticated by NTS (RFC 8915 §5.7)
    };

    // How a query is made
    struct options {
        duration timeout = std::chrono::seconds(5);   // the answer waited for at most; zero: none
        async::stop_token stop;                       // the wait ended with ECANCELED
        // Network Time Security (RFC 8915): a key exchange over TLS 1.3 with
        // the server ("host[:4460]") first, then the query authenticated; an
        // answer that does not authenticate is dropped and waited past
        bool nts = false;
        // nts: the key exchange's roots, client certificate, server name
        // (empty: the host's); its ALPN and versions are NTS's (ntske/1, TLS
        // 1.3). nullopt: the system's roots, no client certificate (a query
        // without NTS copies no TLS config)
        optional<tls::config> tls;
    };

    namespace detail {
        // Seconds from 1900 (NTP's era 0) to 1970
        inline constexpr int64_t NtpUnixOffset = 2208988800;

        inline io::error ntp_error(errc e, const string& op, const string& what = {}) noexcept {
            return io::error(make_error_code(e), op, what);
        }

        // A 64-bit timestamp (32.32 since 1900) as nanoseconds since 1970;
        // the era (2036's rollover) taken as the one nearest now
        SGCL_API int64_t ntp_to_unix_nanos(uint64_t ts, int64_t now_nanos) noexcept;

        SGCL_API uint64_t ntp_from_unix_nanos(int64_t nanos) noexcept;

        inline uint32_t ntp_u32(const uint8_t* p) noexcept {
            return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
        }

        inline uint64_t ntp_u64(const uint8_t* p) noexcept {
            return uint64_t(ntp_u32(p)) << 32 | ntp_u32(p + 4);
        }

        SGCL_API void ntp_put64(uint8_t* p, uint64_t v) noexcept;

        // A short format (16.16 seconds) as a duration
        inline duration ntp_short(uint32_t v) noexcept {
            return std::chrono::nanoseconds(int64_t((uint64_t(v) * 1000000000ull) >> 16));
        }

        // The client's packet (RFC 4330 §5): LI 0, VN 4, mode 3, the
        // transmit timestamp the server echoes as originate
        SGCL_API void ntp_request(uint8_t* p, uint64_t transmit) noexcept;

        // A server's answer read (RFC 4330 §5, the checks of §5 and of RFC
        // 5905 §8): the response, given T1 (sent, as transmit), T4 (the
        // answer's arrival) in nanoseconds since 1970
        SGCL_API expected<response, io::error> ntp_read(const uint8_t* p, size_t n, uint64_t sent_transmit, int64_t t1, int64_t t4, const string& what);

        SGCL_API async::task<expected<response, io::error>> ntp_query(string server, options o) noexcept;
    }

    // One query of the server ("host[:123]"): its answer and what it says
    // of this machine's clock. pool.ntp.org when no server is named.
    // errc::kiss_of_death for a server that says to go away or ask less
    // often (its code in the path), errc::unsynchronized for one whose
    // clock is not set, ETIMEDOUT past the timeout.
    //
    //     auto r = net::ntp::query("time.cloudflare.com");
    //     println("off by {} ms", r->offset.milliseconds());
    // `query(...)` on this thread, `co_await async_query(...)` in a task
    SGCL_API expected<response, io::error> query(const string& server = string("pool.ntp.org"), const options& o = {});

    SGCL_API async::task<expected<response, io::error>> async_query(string server = string("pool.ntp.org"), options o = {}) noexcept;

    namespace detail {
        struct NtsCookieKeysState;   // src/net/detail/nts.h (the library's alone)
        struct NtpClientState;       // src/net/ntp_state.h
    }

    // A client of one server for many queries (a program that keeps its
    // clock in step). With NTS it keeps the keys and the cookies of one key
    // exchange, each cookie used once and replaced by the answer's (RFC 8915
    // §5.7, eight held), and makes a new exchange when they run out or the
    // server answers NTS NAK. A key exchange retried after one that failed,
    // or after one whose keys got no answer, waits min(10 * 1.5^(n-1),
    // 432000) s after the one before (RFC 8915 §4.2, n the retries since
    // keys last worked); a query before then is errc::nts_key_exchange
    // without contacting the server (query() with options::nts keeps
    // nothing between calls: its caller spaces them). Without NTS each
    // query is query()'s. A handle
    // of one word, its state made in the constructor (no I/O there: the
    // exchange is made by the first query); copies share it; queries of one
    // client in flight at once take a cookie each
    class client {
    public:
        SGCL_API client();                                        // pool.ntp.org, no NTS
        SGCL_API explicit client(const string& server, const options& o = {});

        // `query()` on this thread, `co_await async_query()` in a task
        SGCL_API expected<response, io::error> query() const;
        SGCL_API async::task<expected<response, io::error>> async_query() const noexcept;

        // NTS cookies held now
        SGCL_API size_t cookies() const noexcept;

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return (bool)_s;
        }

        SGCL_INLINE_HOT friend bool operator==(const client& a, const client& b) noexcept {
            return a._s == b._s;
        }

    private:
        tracked_ptr<detail::NtpClientState> _s;
    };

    // The keys a server seals its NTS cookies under (AES-SIV-CMAC-256): a
    // handle of one word, safe from many threads, shared by the servers
    // that take each other's cookies (copies share the keys). A key per
    // period, the current one sealing, the two before it still opening (a
    // cookie lives through a client's polls, RFC 8915 §6)
    class cookie_keys {
    public:
        // Random keys, a period of an hour: each made when its period starts
        SGCL_API cookie_keys();

        // Keys derived from a secret the servers of a pool share (HKDF-SHA256
        // of the secret and the period's number since 1970): every server of
        // the pool seals and opens the same keys with no coordination. An
        // empty secret or a period under a second: std::invalid_argument
        SGCL_API static cookie_keys from_secret(span<const byte> secret, duration period = std::chrono::hours(1));

        // Random keys only: a new current key now (the old ones still open
        // for two periods); keys from a secret are the period's, unchanged
        SGCL_API void rotate() const noexcept;

        SGCL_INLINE_HOT friend bool operator==(const cookie_keys& a, const cookie_keys& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend class server;

        SGCL_API explicit cookie_keys(tracked_ptr<detail::NtsCookieKeysState> s) noexcept;

        tracked_ptr<detail::NtsCookieKeysState> _s;
    };

    namespace detail {
        // The settings of a server, taken when it serves
        struct NtpServerSettings {
            int stratum = 10;
            string reference_id = "LOCL";
            duration root_delay;
            duration root_dispersion;
            bool unsynchronized = false;
            function<int64_t()> clock;   // nanoseconds since 1970; empty: the system's
            bool reference_ready = false;   // reference: the 4 bytes of reference_id, worked out once when serving
            uint8_t reference[4] = {};
            // NTS (RFC 8915): the cookies' keys, the NTPv4 server and port the key exchange names, and whether
            // a request without NTS goes unanswered
            tracked_ptr<NtsCookieKeysState> cookie_keys;
            tls::config nts_tls;
            string nts_server;
            uint16_t nts_port = 0;
            bool require_nts = false;
            function<void(const string&)> on_error;   // the clock's exception told (DESIGN 1244)
            size_t max_connections = 1000;              // the key exchanges' sessions in progress; zero: none (DESIGN 1465)
            size_t max_connections_per_address = 100;   // one address's of them; zero: none
        };

        // The reference field (RFC 5905 §7.3): a code of up to 4 characters
        // at stratum 1, an upstream's IPv4 address above (a code where it is none)
        SGCL_API void ntp_reference_of(const NtpServerSettings& s, int stratum, uint8_t out[4]) noexcept;

        struct NtpServerState;   // src/net/ntp_state.h (the library's alone)

        // NTP's short format, 16.16 seconds, saturated
        SGCL_API uint32_t ntp_short_of(duration d) noexcept;

        // The answer to a client's packet (RFC 4330 §5, RFC 5905 §7.3): the
        // version echoed, mode 4, the stratum and the reference, originate the
        // request's transmit, receive T2 and transmit T3 from the clock; 0
        // for a packet that is not a client's request (mode 3, version 1 to 4,
        // 48 bytes or more), which gets no answer
        SGCL_API size_t ntp_answer(const uint8_t* in, size_t n, uint8_t* out, const NtpServerSettings& s, int64_t t2, int64_t t3) noexcept;

        SGCL_API async::task<expected<void, io::error>> ntp_serve(tracked_ptr<NtpServerState> st, tracked_ptr<NtpServerSettings> cfg, net::udp::socket u) noexcept;
    }

    // An SNTP server (RFC 4330 §5, the server's part of RFC 5905): each
    // client's request answered from this machine's clock, with the
    // stratum and reference the program gives — a time server for a
    // network of its own (a lab, devices without the internet, tests).
    // It keeps no state of its clients and sets no clock. A handle of one
    // word: copies share the sockets; the fields are read when serve()
    // is called.
    //
    // A server of the module (net::mixin::server): its serve of an address
    // takes a default, so its own forms stand; a server of datagrams ends
    // by close(), with no shutdown of connections in progress
    class server
    : public net::mixin::server<server> {
    public:
        using families = sgcl::families<net::family::server>;

        SGCL_API server();

        // Binds the UDP address (":123", "127.0.0.1:0") and answers until
        // close(): then net::errc::server_closed
        // `serve(...)` on this thread, `co_await async_serve(...)` in a task
        expected<void, io::error> serve(const string& address = ":123") const {
            return async_serve(address).wait();
        }

        async::task<expected<void, io::error>> async_serve(const string& address = ":123") const noexcept {
            return _co_serve_address(_s, _settings(), address);
        }

        // The requests of a socket the program bound
        expected<void, io::error> serve(const net::udp::socket& u) const {
            return async_serve(u).wait();
        }

        SGCL_API async::task<expected<void, io::error>> async_serve(const net::udp::socket& u) const;

        // The NTS key exchange (RFC 8915 §4) over TLS 1.3 at the address,
        // with nts_tls's identities and ALPN "ntske/1": each client gets the
        // AEAD's keys exported from its TLS session, eight cookies sealed
        // under cookie_keys, and the NTPv4 server to use (nts_server,
        // nts_port); serve() then answers its requests authenticated, with
        // new cookies. Until close(): then net::errc::server_closed
        // `serve_key_exchange(...)` on this thread, `co_await async_serve_key_exchange(...)` in a task
        expected<void, io::error> serve_key_exchange(const string& address = ":4460") const {
            return async_serve_key_exchange(address).wait();
        }

        async::task<expected<void, io::error>> async_serve_key_exchange(const string& address = ":4460") const noexcept {
            return _co_serve_ke_address(_s, _settings(), address);
        }

        // The key exchange over a TCP listener of the program's
        expected<void, io::error> serve_key_exchange(const net::listener& l) const {
            return async_serve_key_exchange(l).wait();
        }

        SGCL_API async::task<expected<void, io::error>> async_serve_key_exchange(const net::listener& l) const;

        // Every socket and listener closed; the serves end with server_closed
        SGCL_API void close() const;

        // The requests answered so far
        SGCL_API uint64_t answered() const noexcept;

        // The NTS key exchanges completed so far
        SGCL_API uint64_t key_exchanges() const noexcept;

        // The NTS key exchanges in progress now
        SGCL_API size_t connections() const noexcept;

        int stratum = 10;                          // 1: a reference clock of its own; 2..15 that many servers from one; 10 by default, chrony's `local`'s
        string reference_id = "LOCL";              // stratum 1: the clock's code (up to 4 characters); above: the upstream's IPv4 address, or a code
        duration root_delay = duration::zero();    // the round trip to the reference clock it says
        duration root_dispersion = duration::zero();   // the error to it it says
        bool unsynchronized = false;               // answered with leap 3 and stratum 16: a clock not set, which clients refuse
        // The clock answered from, nanoseconds since 1970 UTC; empty: the system's
        function<int64_t()> clock;
        // NTS (RFC 8915)
        tls::config nts_tls;                       // the key exchange's identities (TLS 1.3 alone, ALPN ntske/1 set by NTS)
        ntp::cookie_keys cookie_keys;              // what cookies are sealed under (shared by the servers of a pool)
        string nts_server;                         // the NTPv4 server the exchange names (record 6); empty: none, the clients ask the exchange's host
        uint16_t nts_port = 0;                     // the NTPv4 port it names (record 7); 0: none (123)
        bool require_nts = false;                  // a request without NTS goes unanswered
        function<void(const string&)> on_error;    // the clock's exception (that request then unanswered, a key exchange answered Internal Server Error); a line on stderr by default
        // The key exchanges in progress at once, over every listener of the
        // server and its copies: a connection past it, its TLS handshake
        // done, is closed at once at its accept, before a session is made.
        // A session ends with its answer written, at most 10 s after it
        // starts (a request that does not come, a peer that does not read).
        // Zero: none
        size_t max_connections = 1000;
        // The key exchanges one peer address holds at once (an IPv4-mapped
        // address as its IPv4 one; a Unix socket's counts in none): one past
        // it is closed at once, as one past max_connections, checked after
        // it. Not caught: clients behind one NAT share an address's share;
        // an IPv6 client holds a /64 or more, a share an address. Zero: none
        size_t max_connections_per_address = 100;

    private:
        SGCL_API tracked_ptr<detail::NtpServerSettings> _settings() const;

        SGCL_API static async::task<expected<void, io::error>> _co_serve_address(tracked_ptr<detail::NtpServerState> s, tracked_ptr<detail::NtpServerSettings> cfg, string address) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_serve_ke_address(tracked_ptr<detail::NtpServerState> s, tracked_ptr<detail::NtpServerSettings> cfg, string address) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_serve_ke(tracked_ptr<detail::NtpServerState> s, tracked_ptr<detail::NtpServerSettings> cfg, net::listener l) noexcept;

        tracked_ptr<detail::NtpServerState> _s;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::ntp::response) == 112);
    static_assert(alignof(sgcl::net::ntp::response) == 8);
    static_assert(sizeof(sgcl::net::ntp::options) == 584);
    static_assert(alignof(sgcl::net::ntp::options) == 8);
    static_assert(sizeof(sgcl::net::ntp::server) == 704);
    static_assert(alignof(sgcl::net::ntp::server) == 8);
    static_assert(sizeof(sgcl::net::ntp::client) == 8);
    static_assert(alignof(sgcl::net::ntp::client) == 8);
    static_assert(sizeof(sgcl::net::ntp::cookie_keys) == 8);
    static_assert(alignof(sgcl::net::ntp::cookie_keys) == 8);
}
#endif
// ABI layout end
