//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::dns::name_server at its edges: a server never served, served after
// close, closed twice, shut down with queries in flight; options that do
// not read; the TCP limits (connections, idle timeout, a message of 65535
// bytes); response rate limiting and cookies' exemption; Go's resolver
// against the authoritative answers over UDP and TCP; many threads asking
// while zones and blocklists change (for TSan).
#include <tests/net/capped_starts.h>
#include <tests/net/dns_server/name_server_common.h>
#include <sgcl/core/atomic.h>
#include <sgcl/core/weak_ptr.h>
#include <sgcl/core/detail/os.h>   // SGCL_NOINLINE
#include <src/net/dns_server/detail/server.h>   // white box: where dns64 lies in a serve's settings

#include <array>
#include <cstddef>
#include <cstdlib>   // std::_Exit
#include <cstring>

using namespace ns_test;
using namespace std::chrono_literals;

TEST(DnsServer_Tests, AServerAtRest) {
    dns::name_server ns;
    auto st = ns.stats();
    EXPECT_EQ(st.queries, 0u);
    EXPECT_EQ(st.cache_entries, 0u);
    EXPECT_TRUE(ns.zones().empty());
    EXPECT_FALSE(ns.find_zone("example.test."));
    EXPECT_FALSE(ns.find_zone("not a name.."));
    EXPECT_FALSE(ns.erase_zone("example.test."));
    EXPECT_FALSE(ns.erase_zone(""));
    ns.flush_cache();
    ns.flush_cache("example.test.");
    ns.flush_cache("..");
    ns.close();
    ns.close();   // twice: nothing
    ns.shutdown();
    dns::name_server copy = ns;
    EXPECT_TRUE(copy == ns);
    EXPECT_FALSE(copy == dns::name_server());
    // serve after close: server_closed at once
    auto u = net::udp::bind("127.0.0.1:0").value();
    auto r = ns.serve(u);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), net::errc::server_closed);
}

TEST(DnsServer_Tests, FieldsThatDoNotRead) {
    dns::name_server ns;
    ns.forward = dns::options{.servers = {"tls://"}};
    auto r = ns.serve("127.0.0.1:0");
    ASSERT_FALSE(r);
    dns::name_server zones;
    zones.forward_zones["not..a.name"] = {};
    EXPECT_FALSE(zones.serve("127.0.0.1:0"));
    dns::name_server policy;
    policy.policy_zones = {".."};
    EXPECT_FALSE(policy.serve("127.0.0.1:0"));
    dns::name_server roots;
    roots.recursive = true;
    roots.root_hints = {"https://not.an/address"};
    EXPECT_FALSE(roots.serve("127.0.0.1:0"));
    EXPECT_FALSE(dns::name_server().serve("256.0.0.1:53"));   // an address that does not read
}

TEST(DnsServer_Tests, ServeOnAnAddressAndShutdown) {
    dns::name_server ns;
    ns.put_zone(dns::zone("example.test.", {rr("www.example.test. 60 A 192.0.2.1")}));
    // a port taken by a listener of a moment, then served on
    uint16_t port = 0;
    {
        auto u = net::udp::bind("127.0.0.1:0").value();
        port = u.local_endpoint().port();
        (void)u.close();
    }
    auto t = async::spawn(ns.async_serve(sgcl::string("127.0.0.1:" + std::to_string(port))));
    Reply r;
    for (int i = 0; i < 100 && !r.ok; ++i) {
        r = ask_udp(port, {.name = "www.example.test.", .type = 1}, 100ms);
    }
    ASSERT_TRUE(r.ok);
    EXPECT_EQ(ask_tcp(port, {.name = "www.example.test.", .type = 1}).data(dns::type::a), (std::vector<std::string>{"192.0.2.1"}));
    ns.shutdown();
    auto end = t.wait();
    ASSERT_FALSE(end);
    EXPECT_EQ(end.error().code(), net::errc::server_closed);
}

TEST(DnsServer_Tests, TheStreamsLimits) {
    async::manual_clock clock;
    clock.install();
    dns::name_server ns;
    ns.max_connections = 2;
    ns.idle_timeout = 3s;
    sgcl::vector<dns::record> many;
    for (int i : range(700)) {
        many.push_back({.name = "big", .type = dns::type::txt, .ttl = 60, .data = sgcl::string("\"" + std::string(80, 'x') + std::to_string(i) + "\"")});
    }
    ns.put_zone(dns::zone("t.test.", many));
    Served s(ns);
    ASSERT_TRUE(s.ok());
    // an answer past 64 KB: TC over TCP too, never cut
    auto big = ask_tcp(s.port, {.name = "big.t.test.", .type = 16});
    ASSERT_TRUE(big.ok);
    EXPECT_TRUE(big.tc());
    // two connections held; the third closed at once
    auto c1 = net::tcp::connect(sgcl::string(s.address())).value();
    auto c2 = net::tcp::connect(sgcl::string(s.address())).value();
    std::this_thread::sleep_for(50ms);
    auto c3 = net::tcp::connect(sgcl::string(s.address())).value();
    c3.set_deadline(sgcl::clock::now() + 1s);
    uint8_t b[2];
    std::this_thread::sleep_for(50ms);
    auto read3 = c3.read(span<byte>(reinterpret_cast<byte*>(b), 2));
    EXPECT_TRUE(!read3 || *read3 == 0);
    // idle past idle_timeout: closed by the server. The time moves on until
    // the read ends, from a thread of its own: the server arms the idle
    // deadline when it comes to the connection, which on a loaded machine
    // may be after a single advance, and then waited for a time never
    // reached (a hang of 10 minutes, 2026-10-17); a net of 30 s of wall time
    std::atomic<bool> read_ended{false}, gave_up{false};
    std::thread mover([&] {
        for (auto end = std::chrono::steady_clock::now() + 30s; !read_ended.load();) {
            if (std::chrono::steady_clock::now() >= end) {
                gave_up.store(true);
                (void)c1.close();
                return;
            }
            clock.advance(4s);
            std::this_thread::sleep_for(20ms);
        }
    });
    c1.set_deadline(time_point());
    auto read1 = c1.read(span<byte>(reinterpret_cast<byte*>(b), 2));
    read_ended.store(true);
    mover.join();
    EXPECT_FALSE(gave_up.load()) << "the server never closed the idle connection";
    EXPECT_TRUE(!read1 || *read1 == 0);
    (void)c1.close();
    (void)c2.close();
    (void)c3.close();
}

TEST(DnsServer_Tests, RateLimitAndCookies) {
    dns::name_server ns;
    ns.rate_limit = 5;
    ns.put_zone(dns::zone("example.test.", {rr("www.example.test. 60 A 192.0.2.1")}));
    Served s(ns);
    ASSERT_TRUE(s.ok());
    int answered = 0, truncated = 0, silent = 0;
    for (int i = 0; i < 40; ++i) {
        auto r = ask_udp(s.port, {.name = "www.example.test.", .type = 1, .id = uint16_t(i)}, 200ms);
        if (!r.ok) {
            ++silent;
        } else if (r.tc()) {
            ++truncated;
        } else {
            ++answered;
        }
    }
    EXPECT_LT(answered, 40);   // the burst of two seconds, and what the rate adds meanwhile
    EXPECT_GT(truncated, 0);   // every second one over the rate slips
    EXPECT_GT(silent, 0);
    EXPECT_GT(s.ns.stats().rate_limited, 0u);
    // a client with a valid server cookie is never limited. The cookie is
    // fetched over TCP, which is never limited (no wait on a reply over UDP
    // that the limit may drop), and is the client's address's for UDP too;
    // the queries with it wait the default 3 s each, a net: time is not the
    // property here, a limited one would be dropped or truncated
    auto first = ask_tcp(s.port, {.name = "www.example.test.", .type = 1, .options = {{10, {1, 2, 3, 4, 5, 6, 7, 8}}}});
    ASSERT_TRUE(first.ok && first.option(10));
    std::vector<uint8_t> cookie = *first.option(10);
    ASSERT_EQ(cookie.size(), 24u);
    int ok = 0;
    for (int i = 0; i < 30; ++i) {
        auto r = ask_udp(s.port, {.name = "www.example.test.", .type = 1, .options = {{10, cookie}}});
        ok += r.ok && !r.tc();
    }
    EXPECT_EQ(ok, 30);
}

TEST(DnsServer_Tests, GoResolverAgainstTheAuthority) {
    if (go_path().empty()) {
        GTEST_SKIP() << "no go";
    }
    auto d = std::filesystem::temp_directory_path() / ("sgcl_ns_oracle_" + std::to_string(::getpid()));
    std::filesystem::create_directories(d);
    std::string bin = (d / "dns_oracle").string();
    io::command b = test_helpers::capped(test_helpers::BuildCap, go_path(), {sgcl::string("build"), sgcl::string("-o"), sgcl::string(bin), sgcl::string((source_root() / "tools/dns_oracle.go").string())});
    ASSERT_TRUE(test_helpers::combined_output_of(b));
    dns::name_server ns;
    ns.put_zone(dns::zone::parse(R"($ORIGIN example.test.
@ 60 SOA ns h 1 2 3 4 60
@ 60 NS ns1
@ 60 NS ns2
@ 60 MX 10 mx1
@ 60 MX 20 mx2
@ 60 TXT "v=spf1 " "-all"
@ 60 A 192.0.2.7
www 60 CNAME host
host 60 A 192.0.2.1
host 60 AAAA 2001:db8::1
_sip._tcp 60 SRV 10 60 5060 sip1
_sip._tcp 60 SRV 20 0 5060 sip2
)").value());
    Served s(ns);
    ASSERT_TRUE(s.ok());
    sgcl::vector<sgcl::string> args = {"-server", sgcl::string(s.address()), "mx example.test.", "txt example.test.", "srv sip tcp example.test.",
                                       "ns example.test.", "cname www.example.test.", "host host.example.test.", "mx nothing.example.test."};
    io::command go = test_helpers::capped(test_helpers::QueryCap, bin, args);   // a run the cap ended fails the test
    auto out = test_helpers::output_of(go);
    ASSERT_TRUE(out);
    auto got = lines(str(*out));
    std::sort(got.begin(), got.end());
    std::vector<std::string> expected = {
        "cname www.example.test. | CNAME host.example.test.",
        "host host.example.test. | HOST 192.0.2.1",
        "host host.example.test. | HOST 2001:db8::1",
        "mx example.test. | MX 10 mx1.example.test.",
        "mx example.test. | MX 20 mx2.example.test.",
        "mx nothing.example.test. | ERR notfound",
        "ns example.test. | NS ns1.example.test.",
        "ns example.test. | NS ns2.example.test.",
        "srv sip tcp example.test. | SRV 10 60 5060 sip1.example.test.",
        "srv sip tcp example.test. | SRV 20 0 5060 sip2.example.test.",
        "txt example.test. | TXT \"v=spf1 -all\"",
    };
    EXPECT_EQ(got, expected);
    std::filesystem::remove_all(d);
}

TEST(DnsServer_Tests, ManyThreadsWhileTheDataChanges) {
    dns::name_server ns;
    ns.put_zone(dns::zone("example.test.", {rr("www.example.test. 60 A 192.0.2.1")}));
    Served s(ns);
    ASSERT_TRUE(s.ok());
    std::atomic<bool> stop{false};
    std::atomic<int> answered{0}, wrong{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < 8; ++t) {
        threads.emplace_back([&, t] {
            for (int i = 0; i < 200; ++i) {
                auto r = (i % 4 == 0) ? ask_tcp(s.port, {.name = "www.example.test.", .type = 1, .id = uint16_t(t * 1000 + i)})
                                      : ask_udp(s.port, {.name = "www.example.test.", .type = 1, .id = uint16_t(t * 1000 + i)});
                if (!r.ok) {
                    continue;
                }
                ++answered;
                auto a = r.data(dns::type::a);
                if (r.rcode == 0 && !(a.size() == 1 && (a[0] == "192.0.2.1" || a[0] == "192.0.2.2" || a[0] == "0.0.0.0"))) {
                    ++wrong;
                }
            }
        });
    }
    std::thread changer([&] {
        for (int i = 0; !stop.load(); ++i) {
            ns.put_zone(dns::zone("example.test.", {rr(i % 2 ? "www.example.test. 60 A 192.0.2.2" : "www.example.test. 60 A 192.0.2.1")}));
            ns.set_blocklist(i % 3 == 0 ? dns::blocklist::parse("www.example.test\n") : dns::blocklist());
            std::this_thread::sleep_for(1ms);
        }
    });
    for (auto& t : threads) {
        t.join();
    }
    stop = true;
    changer.join();
    EXPECT_GT(answered.load(), 1500);
    EXPECT_EQ(wrong.load(), 0);
}

// ---------------------------------------------------------------- the module review's D2, D5 and the empty keys (DESIGN 1014)
// The handles of dns join the atomic protocol: on 34ecd489d none of these
// had HandleWord's members, so an atomic of a zone (a reloaded zone
// published to readers) did not compile
static_assert(sgcl::req::handle<dns::zone>);
static_assert(sgcl::req::handle<dns::blocklist>);
static_assert(sgcl::req::handle<dns::validator>);
static_assert(sgcl::req::handle<dns::tsig_key>);

TEST(DnsHandles_Tests, AnAtomicOfEachHandle) {
    const dns::zone z = dns::zone::parse("$ORIGIN a.test.\n@ 60 SOA ns h 1 2 3 4 60\n").value();
    sgcl::atomic<dns::zone> az;
    EXPECT_FALSE(az.load());
    az.store(z);
    EXPECT_TRUE(az.load() == z);
    const dns::zone other = dns::zone::parse("$ORIGIN b.test.\n@ 60 SOA ns h 1 2 3 4 60\n").value();
    EXPECT_TRUE(az.exchange(other) == z);
    EXPECT_EQ(str(az.load().origin()), "b.test.");
    const dns::blocklist b = dns::blocklist::parse("||x.test^\n");
    sgcl::atomic<dns::blocklist> ab(b);
    EXPECT_TRUE(ab.load() == b);
    EXPECT_TRUE(ab.load().contains("y.x.test."));
    const dns::tsig_key k = dns::tsig_key::generate("k.test.");
    sgcl::atomic<dns::tsig_key> ak(k);
    EXPECT_TRUE(ak.load() == k);
    const dns::validator v;
    sgcl::atomic<dns::validator> av(v);
    EXPECT_TRUE(av.load() == v);
}

// Every operation of an empty zone and tsig_key but operator bool and ==
// throws std::logic_error at the call: on 34ecd489d each was a null
// dereference in an optimized build (SIGSEGV), an assertion in Debug. A
// moved-from handle is the same handle (a move copies its word)
TEST(DnsHandles_Tests, AnEmptyZoneAndKeyThrowLogicError) {
    const dns::zone z;
    EXPECT_FALSE(z);
    EXPECT_TRUE(z == dns::zone());
    EXPECT_THROW((void)z.origin(), std::logic_error);
    EXPECT_THROW((void)z.serial(), std::logic_error);
    EXPECT_THROW((void)z.size(), std::logic_error);
    EXPECT_THROW((void)z.records(), std::logic_error);
    EXPECT_THROW((void)z.find("a.test.", dns::type::a), std::logic_error);
    EXPECT_THROW((void)z.to_string(), std::logic_error);
    EXPECT_THROW((void)z.apply({}), std::logic_error);
    try {
        (void)z.serial();
    } catch (const std::logic_error& e) {
        EXPECT_STREQ(e.what(), "sgcl::net::dns::zone: an operation on an empty handle (default-constructed)");
    }
    dns::zone full = dns::zone::parse("$ORIGIN a.test.\n@ 60 SOA ns h 7 2 3 4 60\n").value();
    dns::zone moved = std::move(full);
    EXPECT_EQ(full.serial(), 7u);   // the same handle
    EXPECT_EQ(moved.serial(), 7u);
    EXPECT_TRUE(full == moved);

    const dns::tsig_key k;
    EXPECT_FALSE(k);
    EXPECT_TRUE(k == dns::tsig_key());
    EXPECT_THROW((void)k.name(), std::logic_error);
    EXPECT_THROW((void)k.algorithm(), std::logic_error);
    EXPECT_THROW((void)k.to_string(), std::logic_error);
    dns::tsig_key key = dns::tsig_key::generate("k.test.", dns::tsig_algorithm::hmac_sha512);
    dns::tsig_key taken = std::move(key);
    EXPECT_EQ(key.algorithm(), dns::tsig_algorithm::hmac_sha512);
    EXPECT_TRUE(key == taken);
    EXPECT_EQ(str(taken.name()), "k.test.");
}

// put_zone of an empty zone: std::invalid_argument at the call, nothing
// changed (on 34ecd489d a null dereference, SIGSEGV in Release)
TEST(DnsHandles_Tests, PutZoneRefusesAnEmptyZone) {
    dns::name_server ns;
    EXPECT_THROW(ns.put_zone(dns::zone()), std::invalid_argument);
    EXPECT_THROW(ns.put_zone(dns::zone(), {}), std::invalid_argument);
    try {
        ns.put_zone(dns::zone());
    } catch (const std::invalid_argument& e) {
        EXPECT_STREQ(e.what(), "sgcl::net::dns::name_server::put_zone: an empty zone");
    }
    EXPECT_TRUE(ns.zones().empty());
}

// An empty key among update_keys or transfer_keys is the serve's error
// (EINVAL), never a key skipped: on 34ecd489d it was skipped, so that a
// list of one empty key served UPDATEs and transfers as if none were asked
TEST(DnsHandles_Tests, AServeRefusesAnEmptyKey) {
    for (int which = 0; which < 2; ++which) {
        dns::name_server ns;
        ns.put_zone(dns::zone::parse("$ORIGIN a.test.\n@ 60 SOA ns h 1 2 3 4 60\n").value());
        (which == 0 ? ns.update_keys : ns.transfer_keys) = {dns::tsig_key::generate("k.test."), dns::tsig_key()};
        auto u = net::udp::bind("127.0.0.1:0").value();
        auto t = async::spawn(ns.async_serve(u));
        ns.close();   // the old code served: the close ends it, server_closed
        auto r = t.wait();
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code(), std::errc::invalid_argument) << str(r.error().message());
        EXPECT_NE(str(r.error().message()).find("an empty tsig key"), std::string::npos) << str(r.error().message());
        (void)u.close();
    }
}

// A secondary given an empty key refuses before it sends anything (EINVAL):
// on 34ecd489d the empty key was taken as no key, the transfer asked
// unsigned, the program believing it signed
TEST(DnsHandles_Tests, ASecondaryRefusesAnEmptyKeyBeforeSending) {
    dns::name_server ns;
    auto primary = net::udp::bind("127.0.0.1:0").value();
    dns::name_server::secondary_options o;
    o.primaries = {dns::server(primary.local_endpoint().to_string())};
    o.key = dns::tsig_key();
    auto r = ns.put_secondary("a.test.", o);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), std::errc::invalid_argument) << str(r.error().message());
    EXPECT_FALSE(ns.find_zone("a.test."));
    // whatever was sent is in the socket's buffer by now (loopback): nothing
    primary.set_read_deadline(sgcl::clock::now() + 200 * millisecond);
    std::array<byte, 512> buf;
    EXPECT_FALSE(primary.receive_from(span<byte>(buf))) << "a query reached the primary";
    ns.close();
    (void)primary.close();
}

namespace {
    struct KeptByAWord {
        int value = 0;
    };

    // What a case of a serve's settings ends with: the object a word named
    // collected, kept by the settings, or the test's layout stale
    enum SettingsWord : int { Collected = 0, Kept = 1, LayoutStale = 2 };

    // An absent dns64 whose storage holds a word naming an object of the
    // case's own, laid where the settings' copy put it on a word's boundary
    SGCL_NOINLINE int an_absent_dns64_case() {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Winvalid-offsetof"
        const size_t at = offsetof(net::detail::NsSettings, dns64);   // the optional's storage first, its flag after
#pragma clang diagnostic pop
        // ip_network's storage: the address's kind (a byte), its 16 bytes,
        // its zone; the first word boundary of the settings among those bytes
        size_t first = 1;
        while ((at + first) % sizeof(void*) != 0) {
            ++first;
        }
        if (first + sizeof(void*) > 17) {
            return LayoutStale;   // no word of the settings lies inside the address's bytes
        }
        net::udp::socket u = net::udp::bind("127.0.0.1:0").value();
        async::task<expected<void, io::error>> serving;
        sgcl::weak_ptr<KeptByAWord> kept;
        bool laid = false;
        off_frame([&] {
            tracked_ptr<KeptByAWord> k = make_tracked<KeptByAWord>();
            kept = k;
            const uintptr_t word = reinterpret_cast<uintptr_t>(k.get());
            sgcl::array<uint8_t, 16> bytes = {};
            std::memcpy(bytes.data() + (first - 1), &word, sizeof word);
            dns::name_server ns;
            ns.dns64 = net::ip_network(net::ip_address::v6(bytes), 128);
            ns.dns64.reset();   // absent: its storage keeps the bytes
            // the word where the old copy read it: a change of ip_network's
            // or optional's layout fails the case instead of emptying it
            laid = std::memcmp(reinterpret_cast<const unsigned char*>(&ns.dns64) + first, &word, sizeof word) == 0;
            serving = async::spawn(ns.async_serve(u));
        });
        settle_heap();
        const int verdict = !laid ? LayoutStale : kept.expired() ? Collected : Kept;
        (void)u.close();
        (void)serving.wait();
        return verdict;
    }

    // Words naming the case's object over the dead stack below the caller
    // (32 KB), where the frames of the next call lie
    SGCL_NOINLINE void lay_words_below(uintptr_t hidden) {
        volatile uintptr_t words[4096];
        for (size_t i = 0; i < 4096; ++i) {
            words[i] = ~hidden;
        }
    }

    // The default, empty identity over a stack whose dead words name an
    // object of the case's own: the serve's settings made by the next call
    SGCL_NOINLINE int an_empty_identity_case() {
        net::udp::socket u = net::udp::bind("127.0.0.1:0").value();
        async::task<expected<void, io::error>> serving;
        sgcl::weak_ptr<KeptByAWord> kept;
        volatile uintptr_t hidden = 0;
        dns::name_server ns;   // identity "", the default
        off_frame([&] {
            tracked_ptr<KeptByAWord> k = make_tracked<KeptByAWord>();
            kept = k;
            hidden = ~reinterpret_cast<uintptr_t>(k.get());
        });
        lay_words_below(hidden);
        hidden = 0;
        serving = async::spawn(ns.async_serve(u));   // settings_of's frame on the words laid
        settle_heap();
        const int verdict = kept.expired() ? Collected : Kept;
        (void)u.close();
        (void)serving.wait();
        return verdict;
    }
}

// A serve's settings take nothing of the memory the program's object or
// the stack held before (DESIGN 1664), each case in a process of its own
// (a death test), where the settings' map of pointer words is new: an
// earlier serve in the process puts data at those offsets, which drops them
// from the map for good, and the old code then passed (the review of round
// 0: after one serving test, and in the whole program).
// - dns64 absent: an optional of a trivially copyable type copied whole
//   copies its storage, which an absent value leaves as the memory held it
//   (on a program's stack, the words of dead frames); the settings then
//   kept the program's object whose address lay there for as long as the
//   serve ran (the drop rows of net::dns::name_server without optimisation).
//   Here the storage holds a word naming an object of the case's own.
// - identity "": a std::string made from a view of a few characters writes
//   them, the terminator and the size, and its other inline bytes keep the
//   stack's; moved into the settings whole, they kept an object a dead word
//   named, in an optimized build too (the review's probe: the settings'
//   word at byte 400, the identity's third). Here the dead stack below the
//   call holds words naming an object of the case's own.
// While the serve runs, the object is collected
TEST(DnsServer_Tests, AnAbsentDns64KeepsNothingOfTheProgramsObject) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");   // the process has the collector's threads
    EXPECT_EXIT(std::_Exit(an_absent_dns64_case()), ::testing::ExitedWithCode(Collected), "");
}

TEST(DnsServer_Tests, AnEmptyIdentityKeepsNothingOfTheStack) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(std::_Exit(an_empty_identity_case()), ::testing::ExitedWithCode(Collected), "");
}
