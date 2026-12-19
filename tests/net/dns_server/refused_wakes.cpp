//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The name server's walks of wakes where the workers cannot start (DESIGN
// 1130): put_zone's NOTIFYs (ns_notify_all), the close's stop of every
// secondary (ns_stop_secondaries) and erase_zone's stop of every view's
// secondary (ns_erase_origin) stopped at the first wake that threw (rule 5
// of async: the workers stopped and their start refused) and left the
// targets and secondaries after it untold, a secondary waiting for its next
// refresh. Now each walk finishes and the first error is thrown after it,
// the operation done all the same. The close threw at the end of its walk
// before its served connections were closed, which then stayed open: now
// they are closed before the throw too, and since DESIGN 1151 no step of a
// real close's walk throws (DESIGN 1233 round 1)
#include <tests/net/dns_server/name_server_common.h>
#include <tests/common/eventually.h>
#include <tests/common/refused_start.h>
#include <sgcl/async/select.h>
#include <sgcl/async/timeout.h>
#include <sgcl/crypto/read_secret.h>
#include <sgcl/io/file.h>
#include <sgcl/net/socket.h>
#include <src/net/dns_server/detail/rdata.h>
#include <src/net/dns_server/detail/server.h>

#include <array>
#include <atomic>
#include <system_error>

using namespace ns_test;

namespace {
    dns::zone small_zone(const char* origin) {
        std::string text = std::string("$ORIGIN ") + origin + "\n@ 300 SOA ns h 1 1 1 600 60\n@ 300 NS ns\nns 300 A 127.0.0.1\n";
        return dns::zone::parse(sgcl::string(text)).value();
    }

    // A secondary's refresh loop in short: it waits for its poke or an hour
    async::task<> waits_for_its_poke(tracked_ptr<nd::NsSecondary> sec, std::atomic<int>* waiting, std::atomic<int>* poked) {
        ++*waiting;
        size_t served = co_await async::select(sec->poke.on_receive([](optional<bool>) {}), async::timeout(sgcl::clock::now() + 3600 * second, [] {}));
        if (served == 0) {
            ++*poked;
        }
    }

    // A view of the origin with a secondary of its own, its loop waiting
    tracked_ptr<nd::NsSecondary> secondary_view(nd::NsOrigin& o, const char* clients) {
        nd::NsView v;
        v.meta = make_tracked<nd::NsZoneMeta>();
        v.meta->secondary = make_tracked<nd::NsSecondary>();
        if (clients) {
            v.everyone = false;
            v.clients = net::ip_set(clients);
        }
        o.views.push_back(v);
        return v.meta->secondary;
    }

    nd::NsOrigin origin_of(const char* name) {
        nd::NsOrigin o;
        nd::dns_name_from_text(name, o.origin);
        nd::dns_name_lower(o.origin);
        return o;
    }

    // The walk on this thread with the workers stopped and their start
    // refused: one error thrown after it, and every loop poked at the
    // workers' next start; a loop the walk skipped is poked here after the
    // check, so that the test ends on the old code too
    template<class F>
    void walk_where_the_workers_cannot_start(const vector<tracked_ptr<nd::NsSecondary>>& secs, F walk) {
        std::atomic<int> waiting = {0};
        std::atomic<int> poked = {0};
        vector<async::task<>> loops;
        for (const auto& s : secs) {
            loops.push_back(async::spawn(waits_for_its_poke(s, &waiting, &poked)));
        }
        ASSERT_TRUE(test_wait::eventually([&] { return waiting.load() == int(secs.size()); }));
        int threw = 0;
        {
            sgcl_test::RefusedStart refused;   // the workers stopped after the loops' steps: each waits on its poke
            try {
                walk();
            } catch (const std::system_error&) {
                ++threw;   // rule 5 of async: the walk done all the same, its first refused wake thrown after it
            }
            EXPECT_GE(sgcl_test::refused_starts.load(), 1) << "the walk woke nobody: the case was not reached";
        }
        EXPECT_EQ(threw, 1);
        (void)async::scheduler::workers();
        EXPECT_TRUE(test_wait::eventually([&] { return poked.load() == int(secs.size()); })) << "a secondary the walk skipped was never poked";
        for (const auto& s : secs) {
            s->poke.try_send(true);
        }
        for (auto& l : loops) {
            l.wait();
        }
        async::scheduler::stop();
    }
}

TEST(DnsRefusedWakes, AClosesStopOfTheSecondariesWhereTheWorkersCannotStartPokesEveryOne) {
    tracked_ptr<nd::NsState> st = make_tracked<nd::NsState>();
    tracked_ptr<nd::NsZoneSet> zones = make_tracked<nd::NsZoneSet>();
    vector<tracked_ptr<nd::NsSecondary>> secs;
    for (const char* name : {"a.test.", "b.test."}) {
        zones->origins.push_back(origin_of(name));
        secs.push_back(secondary_view(zones->origins.back(), nullptr));
    }
    zones->index();
    st->zones.store(zones);
    walk_where_the_workers_cannot_start(secs, [&] { nd::ns_stop_secondaries(*st); });
    for (const auto& s : secs) {
        EXPECT_TRUE(s->stopped.load());
    }
}

TEST(DnsRefusedWakes, AnEraseOfAZoneWhereTheWorkersCannotStartPokesEveryViewsSecondary) {
    tracked_ptr<nd::NsState> st = make_tracked<nd::NsState>();
    tracked_ptr<nd::NsZoneSet> zones = make_tracked<nd::NsZoneSet>();
    zones->origins.push_back(origin_of("a.test."));
    vector<tracked_ptr<nd::NsSecondary>> secs;
    secs.push_back(secondary_view(zones->origins.back(), "127.0.0.0/8"));
    secs.push_back(secondary_view(zones->origins.back(), "10.0.0.0/8"));
    zones->index();
    st->zones.store(zones);
    nd::DnsName lower = zones->origins.back().origin;
    bool erased = false;
    walk_where_the_workers_cannot_start(secs, [&] { erased = nd::ns_erase_origin(*st, lower); });
    EXPECT_LT(st->zones.load()->find(lower), 0) << "the origin was left in the set";
    (void)erased;   // the walk threw before the result: the erasure is read from the set
}

TEST(DnsRefusedWakes, APutZoneWhereTheWorkersCannotStartNotifiesEveryTarget) {
    dns::name_server ns;
    auto a = net::udp::bind("127.0.0.1:0").value();
    auto b = net::udp::bind("127.0.0.1:0").value();
    dns::name_server::zone_options o;
    o.notify = {dns::server(a.local_endpoint().to_string()), dns::server(b.local_endpoint().to_string())};
    int threw = 0;
    {
        sgcl_test::RefusedStart refused;
        try {
            ns.put_zone(small_zone("n.test."), o);
        } catch (const std::system_error&) {
            ++threw;   // rule 5 of async: the zone published and every NOTIFY queued, the first refused start thrown after
        }
        EXPECT_GE(sgcl_test::refused_starts.load(), 1) << "put_zone started nothing: the case was not reached";
    }
    EXPECT_EQ(threw, 1);
    EXPECT_TRUE(ns.find_zone("n.test.")) << "the zone was not published";
    (void)async::scheduler::workers();
    for (auto* u : {&a, &b}) {
        u->set_read_deadline(sgcl::clock::now() + 20 * second);   // a net; a NOTIFY comes in milliseconds
        std::array<byte, 512> buf;
        EXPECT_TRUE(u->receive_from(span<byte>(buf))) << "a target the walk skipped was never notified";
    }
    ns.close();
    (void)a.close();
    (void)b.close();
    async::scheduler::stop();
}

// The close's walk where the workers cannot start: close_all's walk threw
// its first error before the served connections were closed, which stayed
// open (DESIGN 1130). The one wake of a real close that threw was the stop
// of an HTTPS serve's requests; since DESIGN 1151 http::server::close is
// noexcept and makes it quietly, as the listeners', sockets' and
// connections' closes wake, and the secondaries' loops are woken by the
// server's stop (ns_stop, quiet) before their poke: no step of the walk
// throws any more. The test held a hook throwing inside that noexcept close,
// which ended the program (DESIGN 1233 round 1); it now makes the real close
// with the workers stopped and their start refused: the wakes are counted,
// nothing is thrown, and every served connection is closed, its reader and
// the serves queued for the workers' next start
TEST(DnsRefusedWakes, ACloseWhereTheWorkersCannotStartClosesEveryServedConnection) {
    dns::name_server ns;
    ns.idle_timeout = 3600 * second;   // only the close ends the served connection
    ns.put_zone(small_zone("c.test."));
    net::tls::config tls;
    tls.identities = {net::tls::identity(io::read_text(sgcl::string((source_root() / "tests/net/tls_testdata/ecdsa.pem").string())).value(),
                                         sgcl::span<const sgcl::byte>(crypto::read_secret(sgcl::string((source_root() / "tests/net/tls_testdata/ecdsa.key").string())).value()))};
    auto https = async::spawn(ns.async_serve_https(sgcl::string("127.0.0.1:0"), tls));   // a closer of the close's walk: its stop the wake that threw
    auto l = net::tcp::listen("127.0.0.1:0").value();
    auto serving = async::spawn(ns.async_serve(l));
    auto c = net::tcp::connect(l.local_endpoint().to_string()).value();
    // one query answered: the server holds the connection, its reader
    // waiting for the next query
    auto q = query_bytes({.name = "c.test.", .type = 6});
    std::vector<uint8_t> framed(q.size() + 2);
    framed[0] = uint8_t(q.size() >> 8);
    framed[1] = uint8_t(q.size());
    std::copy(q.begin(), q.end(), framed.begin() + 2);
    ASSERT_TRUE(c.write(span<const byte>(reinterpret_cast<const byte*>(framed.data()), framed.size())));
    c.set_read_deadline(sgcl::clock::now() + 30 * second);
    std::array<byte, 2> head;
    ASSERT_TRUE(c.read_full(span<byte>(head)));
    std::vector<byte> body(size_t(uint8_t(head[0])) << 8 | size_t(uint8_t(head[1])));
    ASSERT_TRUE(c.read_full(span<byte>(body)));
    int threw = 0;
    {
        sgcl_test::RefusedStart refused;   // the workers stopped with the serves and the reader in their waits
        try {
            ns.close();
        } catch (const std::system_error&) {
            ++threw;
        }
        EXPECT_GE(sgcl_test::refused_starts.load(), 1) << "the close woke nobody: the case was not reached";
    }
    EXPECT_EQ(threw, 0) << "the close threw: a wake of its walk that is not quiet";
    // the woken tasks queued for the workers' next start. A served
    // connection's descriptor goes back to the system when its reader, which
    // the close woke, lets go of it (connection's close): at that start. Its
    // end then reaches this side at once; a connection the close skipped
    // stays open for the idle timeout of an hour, and the read ends at its
    // deadline (a net of 20 s)
    (void)async::scheduler::workers();
    c.set_read_deadline(sgcl::clock::now() + 20 * second);
    std::array<byte, 1> one;
    auto r = c.read(span<byte>(one));
    const bool ended = r ? *r == 0 : !r.error().is_timeout();
    EXPECT_TRUE(ended) << "a served connection the close skipped stayed open";
    (void)c.close();
    (void)serving.wait();
    (void)https.wait();
    async::scheduler::stop();
}
