//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The memory survey, part 2 (DESIGN 558): A14's tunnels and UDP
// associations through the module's SOCKS5 server (the ping's part is in
// tests/net/memory_survey.cpp): what an idle one holds on today's code and
// the bound the fixed code must meet, derived in each test's comment.
// Fixed by close-net2 (DESIGN 582). Each prints one line
// "memory-survey A14: ...". The server's work runs on the scheduler's
// workers, so it is seen from outside: a type's live bytes after full
// collections (managed, every thread) and the process's malloc heap in use
// (every thread, coarse).
#include <tests/types.h>
#include <tests/common/memory_meter.h>
#include <sgcl/net/net.h>
#include <sgcl/net/socks5.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <typeinfo>

using namespace sgcl;
using namespace std::chrono_literals;

namespace {
    // A moment for the relays, then the shared settle_heap() (three cycles;
    // two before DESIGN 1121), forced inline as it is and called from the
    // test's own frame, never from a lambda's: a frame of its own would keep
    // the words of the caller's earlier calls it never writes (rules_lint W3)
    SGCL_ALWAYS_INLINE void survey_socks_settle() {
        std::this_thread::sleep_for(100ms);
        settle_heap();
    }

    // The live bytes of the objects of a type (not buffers), after a full
    // cycle. The type by its name, not by typeid's ==: a type of the library
    // made by the library (the relay's blocks, src/net/detail/relay.cpp) has
    // in the shared build (SGCL_SHARED) the library's typeinfo, and a hidden
    // type's typeinfo is unique per image, compared by address (DESIGN 580:
    // typeid of a hidden type, left to the owner), so == with the program's
    // typeid(RelayBlock) never held there: 0 blocks counted and both waits
    // for them ran out (120 s)
    size_t survey_socks_live_bytes_of(const std::type_info& type) {
        size_t n = 0;
        for (auto& s : collector::get_type_statistics()) {
            if (!s.buffers && s.type && std::strcmp(s.type->name(), type.name()) == 0) {
                n += s.live_bytes;
            }
        }
        return n;
    }

    // The live bytes of every type, objects and buffers, after a full cycle
    size_t survey_socks_live_all() {
        size_t n = 0;
        for (auto& s : collector::get_type_statistics()) {
            n += s.live_bytes;
        }
        return n;
    }

    long long survey_socks_delta(size_t before, size_t after) {
        return (long long)after - (long long)before;
    }

    // The module's server on the loopback for as long as the object lives
    struct SurveySocksProxy {
        net::socks5::server srv;
        net::listener listener;
        async::task<expected<void, io::error>> serving;

        SurveySocksProxy() {
            srv.allow_anonymous = true;   // open: a survey of memory, not of who is served (DESIGN 1465)
            srv.max_connections_per_address = 0;   // 100 by default (DESIGN 1098), and the survey's tunnels and associations (up to 128 at once) come from one address
            listener = net::tcp::listen("127.0.0.1:0").value();
            serving = async::spawn(srv.async_serve(listener));
        }

        ~SurveySocksProxy() {
            srv.close();
            (void)serving.wait();
        }

        sgcl::string address() const {
            return listener.local_endpoint().to_string();
        }
    };

    // A target that takes connections and holds them, reading nothing: a
    // tunnel to it stays idle both ways
    struct SurveyTargets {
        net::listener listener;
        vector<net::connection> held;
        std::atomic<int> count{0};
    };

    async::task<> survey_hold_targets(tracked_ptr<SurveyTargets> t) {
        for (;;) {
            auto c = co_await t->listener.async_accept();
            if (!c) {
                co_return;
            }
            t->held.push_back(*c);
            t->count.fetch_add(1);
        }
    }

    // RFC 1928 by hand: no authentication, then a request of `cmd` for
    // 0.0.0.0:0; the reply's REP, -1 when the exchange failed
    int survey_socks_request(net::connection& c, uint8_t cmd) {
        const std::string hello("\x05\x01\x00", 3);
        if (!c.write(sgcl::string(hello))) {
            return -1;
        }
        vector<byte> two(2);
        if (!c.read_full(two.as_slice())) {
            return -1;
        }
        const std::string req{char(5), char(cmd), char(0), char(1), char(0), char(0), char(0), char(0), char(0), char(0)};
        if (!c.write(sgcl::string(req))) {
            return -1;
        }
        vector<byte> head(10);   // VER REP RSV ATYP=1 ADDR(4) PORT(2)
        if (!c.read_full(head.as_slice())) {
            return -1;
        }
        return int(uint8_t(head[1]));
    }
}

// memory survey A14: measured 64 KB relay blocks per idle tunnel (2 MB for 32), 334-340 KB managed per tunnel on 675b0e0e2; fixed by close-net2
// An idle CONNECT tunnel: relay_pump (net/detail/relay.h) takes an
// array<std::byte, 32768> for each direction when the relay starts, held
// for the tunnel's life: 64 KB a tunnel that passes nothing, as Go's
// io.Copy (32 KB a direction; the owner's call: the blocks stay). The
// 334-340 KB managed a tunnel beside them on 675b0e0e2 was the managed
// memory in use of every thread (the per-worker pools' pages) after 32
// tunnels, over 32; the tunnels' own objects were 2 x 32 KB and 17 KB:
// the request's frame (its strings, the dial's stop source) kept by the
// relay, and each direction's read in three frames. The fix (DESIGN 582):
// the handshake's frame ends before the relay; each pump waits for
// readiness in its own frame and reads what is there (try_read).
// Measured: the live bytes of every type (objects and buffers) after full
// collections, the tunnels' share as the margin of n2 tunnels past n1
// ones (the threads' pools and the first tunnels' warm-up in n1), less the
// test's own two ends of each (a connection to the target held by both
// sides, the same margin of n2 such pairs). Measured on close-net2: 64 KB
// of blocks and 6.9-7.0 KB beside them a tunnel (the two connections with
// their locks, about 3.5 KB; the frames of the serve, the relay and the
// two pumps, 2.9 KB; timers and cells). Bound: the two blocks exactly,
// and less than 8 KiB beside them.
TEST(Socks5MemorySurvey, A14_AnIdleTunnelHoldsTwoBlocks) {
    using RelayBlock = sgcl::array<std::byte, 32768>;
    SurveySocksProxy proxy;
    tracked_ptr<SurveyTargets> targets = make_tracked<SurveyTargets>();
    targets->listener = net::tcp::listen("127.0.0.1:0").value();
    const sgcl::string target = targets->listener.local_endpoint().to_string();
    auto accepting = async::spawn(survey_hold_targets(targets));
    sgcl::vector<net::connection> tunnels;
    tunnels.reserve(256);
    targets->held.reserve(256);
    // k more tunnels (or the test's own pairs of ends), waited for by their conditions: the target took
    // them, and each tunnel's relay started (its two blocks live); 60 s only a safety net under load
    auto open = [&](size_t k, bool through_proxy) {
        const int want = targets->count.load() + int(k);
        const size_t blocks_want = survey_socks_live_bytes_of(typeid(RelayBlock)) + (through_proxy ? k * 2 * 32768 : 0);
        for (size_t i = 0; i < k; ++i) {
            auto c = through_proxy ? net::socks5::connect(proxy.address(), target) : net::tcp::connect(target);
            ASSERT_TRUE(c) << c.error().message().c_str();
            tunnels.push_back(*c);
        }
        const auto net_until = std::chrono::steady_clock::now() + 60s;
        while (targets->count.load() < want && std::chrono::steady_clock::now() < net_until) {
            std::this_thread::sleep_for(10ms);
        }
        EXPECT_EQ(targets->count.load(), want);
        while (survey_socks_live_bytes_of(typeid(RelayBlock)) < blocks_want && std::chrono::steady_clock::now() < net_until) {
            std::this_thread::sleep_for(10ms);
        }
    };
    const size_t n1 = 32, n2 = 64;   // 4 descriptors a tunnel in this process
    open(n1, true);
    survey_socks_settle();
    const size_t blocks1 = survey_socks_live_bytes_of(typeid(RelayBlock));
    const size_t live1 = survey_socks_live_all();
    open(n2, true);
    survey_socks_settle();
    const size_t blocks2 = survey_socks_live_bytes_of(typeid(RelayBlock));
    const size_t live2 = survey_socks_live_all();
    open(n2, false);   // the test's own ends alone
    survey_socks_settle();
    const size_t live3 = survey_socks_live_all();
    const long long blocks = survey_socks_delta(blocks1, blocks2) / (long long)n2;
    const long long tunnel = survey_socks_delta(live1, live2) / (long long)n2;
    const long long ends = survey_socks_delta(live2, live3) / (long long)n2;
    const long long beside = tunnel - ends - blocks;
    std::printf("memory-survey A14: case=tunnel tunnels=%zu+%zu relay_block_bytes_per_tunnel=%lld live_per_tunnel=%lld test_ends=%lld beside_blocks=%lld bound=%d\n", n1, n2,
                blocks, tunnel, ends, beside, 8192);
    std::fflush(stdout);
    EXPECT_EQ(blocks, 2 * 32768) << "the relay blocks of an idle tunnel";
    EXPECT_LT(beside, 8192) << "an idle tunnel's managed bytes beside its two blocks";
    for (auto& c : tunnels) {
        (void)c.close();
    }
    (void)targets->listener.close();
    accepting.wait();
    for (auto& c : targets->held) {
        (void)c.close();
    }
}

// memory survey A14: measured 74-76 KB process heap per idle UDP association on 675b0e0e2; fixed by close-net2
// An idle UDP association: socks5_udp_relay (net/socks5_server.h) received
// into std::vector<char>(65536), a datagram whole, from the association's
// start to its end (its TCP connection's end, or idle_timeout without a
// datagram: 10 minutes). The fix (DESIGN 582): the relay waits for a
// datagram with no buffer (UdpImpl::_co_readable), takes the 64 KiB block
// then, receives what is there without a wait (_receive_now), and gives
// the block back when the socket has none. n associations made by hand
// (RFC 1928 UDP ASSOCIATE for 0.0.0.0:0), none sending. Measured: the
// process's malloc heap in use and the live bytes of every managed type
// after full collections (the relay runs on the workers), the margin of
// n2 associations past n1 ones (the threads' first use in n1), per
// association, the test's own end of each control connection with it. Measured on close-net2: 8.2-8.3 KB of heap and
// about 5 KB managed. Bound: less than 16 KiB an association, both kinds.
TEST(Socks5MemorySurvey, A14_AnIdleUdpAssociationHoldsNoBlock) {
    SurveySocksProxy proxy;
    sgcl::vector<net::connection> controls;
    controls.reserve(256);
    auto open = [&](size_t k) {
        for (size_t i = 0; i < k; ++i) {
            auto c = net::tcp::connect(proxy.address());
            ASSERT_TRUE(c);
            c->set_deadline(sgcl::clock::now() + 30s);   // a net (RULES, tests under load), not a measure
            ASSERT_EQ(survey_socks_request(*c, 3), 0);
            c->set_deadline(time_point());
            controls.push_back(*c);
        }
    };
    const size_t n1 = 32, n2 = 96;   // 3 descriptors an association in this process
    open(n1);
    survey_socks_settle();
    const size_t heap1 = memory_meter::process_heap_in_use();
    const size_t live1 = survey_socks_live_all();
    open(n2);
    survey_socks_settle();
    const long long heap = survey_socks_delta(heap1, memory_meter::process_heap_in_use()) / (long long)n2;
    const long long managed = survey_socks_delta(live1, survey_socks_live_all()) / (long long)n2;
    std::printf("memory-survey A14: case=udp_association associations=%zu+%zu heap_per_association=%lld managed_per_association=%lld bound=%d\n", n1, n2, heap,
                managed, 16384);
    std::fflush(stdout);
    EXPECT_LT(heap + managed, 16384) << "memory held by an idle UDP association";
    for (auto& c : controls) {
        (void)c.close();
    }
}
