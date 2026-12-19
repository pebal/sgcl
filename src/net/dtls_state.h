//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of sgcl/net/dtls.h's
// handles. An association's engine (src/net/tls/detail/dtls.h) under a
// mutex, fed by one task of its own (the pump: datagrams from its inbox,
// the retransmission timer), the messages it opens queued for receive().
// A client's datagrams come from its own socket (a reader task fills the
// inbox), a server's from the listener's, which hands each peer's to its
// association by address; a peer without one is answered statelessly.
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/dtls.h>
#include <sgcl/async/channel.h>
#include <sgcl/async/mutex.h>
#include <sgcl/async/promise.h>
#include <sgcl/core/map.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/socket.h>
#include <src/net/detail/place_table.h>
#include <src/net/tls/detail/dtls.h>
#include <src/net/tls/detail/session_state.h>
#include <src/net/tls_state.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace sgcl::inline v1::net::dtls::detail {
    inline constexpr size_t InboxSize = 64;            // datagrams waiting for an association's pump; past it dropped
    inline constexpr size_t ReadyQueue = 64;           // associations handshaken and not yet accepted
    inline constexpr int64_t CookieLifetime = 60;      // seconds a cookie is taken
    inline constexpr int64_t CookieKeyPeriod = 3600;   // the cookie key's life
    inline constexpr size_t PendingHellos = 128;       // first hellos in fragments gathered at once
    inline constexpr uint32_t MaxPendingHello = 8192;  // the longest of them
    inline constexpr int64_t PendingLifetime = 10000000000;   // ns a hello's fragments wait for the rest

    // A first ClientHello in fragments, its bytes so far
    struct PendingHello {
        int64_t born = 0;
        uint32_t length = 0;
        uint16_t mseq = 0;
        std::vector<uint8_t> body;
        std::vector<std::pair<uint32_t, uint32_t>> ranges;
    };

    struct DtlsConnectionState {
        std::mutex lock;                                    // the engine
        tracked_ptr<tls::detail::DtlsEngine> engine;   // the DTLS record layer and handshake: keys (secrets their holder zeroes, RULES 3.17) and one flight's records; made before the association, which a hello answered statelessly never gets (DESIGN 1085 E3)
        net::udp::socket socket;                            // the client's own, or the listener's
        endpoint peer;
        bool server = false;
        tracked_ptr<DtlsListenerState> listener;            // a server's
        std::string peer_key;   // plain: a name (the peer's key, its address) (DESIGN 886)
        async::channel<vector<byte>> inbox{InboxSize};
        async::channel<vector<byte>> app{256};
        tracked_ptr<async::promise<bool>> settled = make_tracked<async::promise<bool>>();   // the handshake's end: established or not
        std::atomic<bool> settled_once = {false};
        std::atomic<bool> closed = {false};
        std::atomic<bool> peer_closed = {false};
        std::atomic<int64_t> read_deadline = {0};
        std::atomic<int64_t> write_deadline = {0};
        int64_t handshake_deadline = 0;
        size_t mtu = 1200;
        string describe;
        optional<io::error> error;                          // why the association ended (under lock)
        vector<tracked_ptr<const void>> keep;               // what the identities' keys live in
        tracked_ptr<tls::detail::SessionCacheState> cache;  // a client's sessions
        string cache_key;
        async::task<> pump;
        async::task<> reader;
        // a server's: the cookie its hello carried (its second, its MAC) and the hello's random (the client's copies
        // of that hello carry it; a client that started again has another), a new handshake from the same address
        // while this one lives (RFC 6347 §4.2.8: this one ends only once that one is established; under the
        // listener's lock), and whether it holds one of the listener's places (under the listener's lock: set when its
        // handshake starts, cleared once by release_handshake whichever way the handshake ends), with the address
        // whose share the place is of (none when it counts in none: the share zero)
        uint32_t cookie_time = 0;
        uint8_t cookie_mac[16] = {};
        uint8_t hello_random[32] = {};
        tracked_ptr<DtlsConnectionState> successor;
        ip_address place;
        bool in_handshake = false;
        // a server's flight sent again on its timer only under it (the pump), and the listener takes it to stop
        // that timer: no copy of the flight leaves after the listener's next answer (made for a server's kept
        // handshake before the listener publishes it; a client's and a stateless hello's have none)
        optional<async::mutex> gate;
    };

    struct DtlsListenerState {
        net::udp::socket socket;
        tls::detail::ServerSetup setup;   // plain: the listener's settings, the program's configuration (DESIGN 886)
        options o;
        std::mutex lock;                                    // what follows
        map<std::string, tracked_ptr<DtlsConnectionState>, sgcl::detail::KeyedHash, std::equal_to<>> peers;
        // the places (DESIGN 1077, tls::config's caps as tls::listen reads them, DESIGN 1073): a peer takes one once its
        // cookie proved its address, for its handshake in progress, and gives it back when the handshake ends
        size_t handshaking = 0;                             // the associations whose in_handshake is set
        net::detail::PlaceTable<ip_address> addresses;      // plain: a row per address holding places, freed with its last, never left to the sweep (PlaceTable)
        uint32_t max_handshakes = 0;                        // tls::config::max_handshakes; zero: none
        uint32_t max_handshakes_per_address = 0;            // tls::config::max_handshakes_per_address; zero: none
        uint8_t keys[2][32] = {};                           // the cookie keys: the current one and the one before
        int64_t key_born = 0;
        uint8_t key_id = 0;
        bool keys_wiped = false;                            // the keys zeroed with the end of the listener's work (wipe_cookie_keys): no cookie made or taken
        endpoint current_peer;                              // the peer whose hello is answered now (the loop's)
        uint32_t checked_time = 0;                          // the last cookie check_cookie took: its second, its MAC (the loop's)
        uint8_t checked_mac[16] = {};
        // plain: first hellos in fragments, at most PendingHellos (128) (DESIGN 886)
        std::unordered_map<std::string, PendingHello, sgcl::detail::KeyedHash, std::equal_to<>> hellos;   // under lock
        async::channel<net::dtls::connection> ready{ReadyQueue};
        std::atomic<bool> closed = {false};
        std::atomic<uint64_t> dropped = {0};
        std::atomic<uint64_t> refused = {0};                // hellos with a valid cookie refused past a cap (the tests')
        std::atomic<uint64_t> flights = {0};                // server flights made for a first hello the cookie hook took (the tests'; DESIGN 1085 E2)
        std::atomic<uint64_t> let_go = {0};                 // engines let go before an association kept them (let_go_engine), and of them
        std::atomic<uint64_t> let_go_unwiped = {0};         // those whose secrets were not zeroed then (the tests'; DESIGN 1085 F1: none)
        async::task<> loop;

        ~DtlsListenerState();
    };

    struct DtlsAccess {
        static net::dtls::connection make(tracked_ptr<DtlsConnectionState> s) noexcept {
            return net::dtls::connection(std::move(s));
        }

        static net::dtls::listener make(tracked_ptr<DtlsListenerState> s) noexcept {
            return net::dtls::listener(std::move(s));
        }

        static const tracked_ptr<DtlsConnectionState>& state(const net::dtls::connection& c) noexcept {
            return c._s;
        }

        static const tracked_ptr<DtlsListenerState>& state(const net::dtls::listener& l) noexcept {
            return l._s;
        }
    };

    // The tests' hooks (tests/net/dtls/connection.cpp): a server association's timer due, before its flight is sent
    // again (before the gate), and after it (the datagrams sent: none once the timer was stopped)
    SGCL_API extern constinit std::atomic<void (*)(const DtlsConnectionState*)> retransmit_test_hook;
    SGCL_API extern constinit std::atomic<void (*)(const DtlsConnectionState*, size_t)> retransmitted_test_hook;

    // The parameters of an engine from the options
    SGCL_API tls::detail::DtlsParams params_of(const options& o) noexcept;

    // The key of a peer's address in a listener's table
    SGCL_API std::string peer_key(const endpoint& e);

    // The listener's cookies (tls::detail::DtlsCookies over a listener's state): the keys read under its lock; once
    // they are zeroed (wipe_cookie_keys) no cookie is made (0) and none is taken (false)
    SGCL_API size_t make_cookie(void* listener, const uint8_t* info, size_t n, uint8_t* out);
    SGCL_API bool check_cookie(void* listener, const uint8_t* cookie, size_t n, uint8_t* info, size_t& info_size);

    // The cookie keys zeroed under the listener's lock when its work ends (close(), the loop's end), never left to the
    // destructor the collector runs (RULES 3.17)
    SGCL_API void wipe_cookie_keys(DtlsListenerState& l) noexcept;
}
