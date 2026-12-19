//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The encrypted faces of a name_server: DNS over TLS (RFC 7858) asked by
// the module's own client and by Go's resolver over tls.Dial, its padding
// (RFC 8467), its ALPN and XoT (RFC 9103); DNS over HTTPS (RFC 8484) asked
// by the module's client and by Go's net/http (POST, GET, the status codes
// of malformed requests, Cache-Control), by curl's own DoH client, and its
// JSON form.
#include <tests/net/capped_starts.h>
#include <tests/net/dns_server/name_server_common.h>
#include <tests/net/loopback_target.h>
#include <sgcl/crypto/read_secret.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/encoding/base64.h>
#include <src/net/http/detail/server_state_state.h>   // white box: the http::server states alive
#include <src/net/detail/tsig.h>                       // white box: a request signed, an answer's TSIG checked

#include <atomic>
#include <ctime>
#include <dirent.h>

using namespace ns_test;
using namespace std::chrono_literals;

namespace {
    std::string testdata(const char* f) {
        return (source_root() / "tests/net/tls_testdata" / f).string();
    }

    net::tls::config server_tls() {
        net::tls::config c;
        c.identities = {net::tls::identity(io::read_text(sgcl::string(testdata("ecdsa.pem"))).value(), sgcl::span<const sgcl::byte>(crypto::read_secret(sgcl::string(testdata("ecdsa.key"))).value()))};
        return c;
    }

    dns::zone example() {
        return dns::zone::parse("$ORIGIN example.test.\n@ 60 SOA ns h 1 2 3 4 60\nwww 300 A 192.0.2.10\nwww 300 AAAA 2001:db8::10\n").value();
    }

    std::string build_go(const char* tool) {
        if (go_path().empty()) {
            return "";
        }
        auto d = std::filesystem::temp_directory_path() / ("sgcl_" + std::string(tool) + "_" + std::to_string(::getpid()));
        std::filesystem::create_directories(d);
        std::string bin = (d / tool).string();
        io::command b = test_helpers::capped(test_helpers::BuildCap, go_path(), {sgcl::string("build"), sgcl::string("-o"), sgcl::string(bin), sgcl::string((source_root() / "tools" / (std::string(tool) + ".go")).string())});
        return test_helpers::combined_output_of(b) ? bin : std::string();
    }

    // A TLS listener of 127.0.0.1 and the name_server's DoT on it
    struct DotServed {
        dns::name_server ns;
        net::listener l;
        async::task<expected<void, io::error>> t;

        explicit DotServed(const dns::name_server& server, bool alpn_dot = true)
        : ns(server) {
            auto c = server_tls();
            if (alpn_dot) {
                c.alpn = {"dot"};
            }
            l = net::tls::listen("127.0.0.1:0", c).value();
            t = async::spawn(ns.async_serve(l));
        }

        ~DotServed() {
            ns.close();
            (void)t.wait();
        }

        uint16_t port() const {
            return l.local_endpoint().port();
        }

        dns::options options() const {
            dns::server s = sgcl::string("tls://127.0.0.1:" + std::to_string(port()));
            s.name = "localhost";
            return {.servers = {s}, .timeout = 3s, .attempts = 1, .roots_pem = io::read_text(sgcl::string(testdata("ca.pem"))).value()};
        }
    };

    // An http::server with the DoH handler at /dns-query, over TLS
    struct DohServed {
        dns::name_server ns;
        net::http::server web;
        net::listener l;
        net::listener l6;
        async::task<expected<void, io::error>> t;
        async::task<expected<void, io::error>> t6;

        // With `both_loopbacks` the server listens on 127.0.0.1:P and
        // [::1]:P (tests/net/loopback_target.h), so that a client dialling
        // "localhost" meets the test's own server whichever the race takes;
        // `l` empty when no port held both: the caller skips
        explicit DohServed(const dns::name_server& server, const char* route = "/dns-query", bool both_loopbacks = false)
        : ns(server) {
            web.route(sgcl::string(route), ns.doh());
            auto c = server_tls();
            c.alpn = {"h2", "http/1.1"};
            if (both_loopbacks) {
                auto both = sgcl_test::listen_both_loopbacks([&c](const sgcl::string& at) { return net::tls::listen(at, c); });
                if (!both.ok) {
                    return;
                }
                l = both.v4;
                l6 = both.v6;
                if (l6) {   // empty on a host without an IPv6 loopback
                    t6 = async::spawn(web.async_serve(l6));
                }
            } else {
                l = net::tls::listen("127.0.0.1:0", c).value();
            }
            t = async::spawn(web.async_serve(l));
        }

        ~DohServed() {
            web.close();
            if (l) {
                (void)t.wait();
            }
            if (l6) {
                (void)t6.wait();
            }
        }

        // The address the listener holds (tests/net/loopback_target.h,
        // DESIGN 1482); the options check the certificate's name localhost
        std::string url(const char* path = "/dns-query") const {
            return std::string(sgcl_test::url_of("https", l, path).as_string_view());
        }

        dns::options options() const {
            dns::server s = sgcl::string(url());
            s.name = "localhost";
            return {.servers = {s}, .timeout = 3s, .attempts = 1, .roots_pem = io::read_text(sgcl::string(testdata("ca.pem"))).value()};
        }
    };
}

TEST(DnsServerDot_Tests, TheModulesClient) {
    dns::name_server ns;
    ns.put_zone(example());
    DotServed s(ns);
    auto r = dns::lookup("www.example.test.", s.options());
    ASSERT_TRUE(r) << str(r.error().message());
    ASSERT_EQ(r->size(), 2u);
    EXPECT_EQ(str((*r)[0].to_string()), "192.0.2.10");
    EXPECT_GE(ns.stats().tls, 2u);
    EXPECT_EQ(ns.stats().udp, 0u);
}

TEST(DnsServerDot_Tests, PaddingAndPipelining) {
    dns::name_server ns;
    ns.put_zone(example());
    DotServed s(ns);
    auto c = server_tls();
    net::tls::config client;
    client.roots = crypto::x509::certificate_pool::from_pem(io::read_text(sgcl::string(testdata("ca.pem"))).value());
    client.server_name = "localhost";
    client.alpn = {"dot"};
    auto conn = net::tls::connect(sgcl::string("127.0.0.1:" + std::to_string(s.port())), client).value();
    EXPECT_EQ(str(net::tls::state_of(conn)->alpn), "dot");
    conn.set_deadline(sgcl::clock::now() + 5s);
    // eight queries written at once, each padded (RFC 8467): answered in any order, each padded to 468
    std::vector<uint8_t> all;
    for (int i = 0; i < 8; ++i) {
        auto q = query_bytes({.name = "www.example.test.", .type = 1, .id = uint16_t(1000 + i), .options = {{12, std::vector<uint8_t>(20, 0)}}});
        all.push_back(uint8_t(q.size() >> 8));
        all.push_back(uint8_t(q.size()));
        all.insert(all.end(), q.begin(), q.end());
    }
    (void)conn.write(span<const byte>(reinterpret_cast<const byte*>(all.data()), all.size()));
    std::set<int> ids;
    for (int i = 0; i < 8; ++i) {
        uint8_t head[2];
        ASSERT_TRUE(conn.read_full(span<byte>(reinterpret_cast<byte*>(head), 2)));
        size_t len = size_t(head[0]) << 8 | head[1];
        EXPECT_EQ(len % 468, 0u) << len;
        std::vector<uint8_t> in(len);
        ASSERT_TRUE(conn.read_full(span<byte>(reinterpret_cast<byte*>(in.data()), len)));
        auto r = read_reply(in.data(), len);
        ids.insert(r.header.id);
        EXPECT_EQ(r.data(dns::type::a), (std::vector<std::string>{"192.0.2.10"}));
        EXPECT_NE(r.option(12), nullptr);
    }
    EXPECT_EQ(ids.size(), 8u);
    (void)conn.close();
}

TEST(DnsServerDot_Tests, GoResolverOverTls) {
    std::string oracle = build_go("dns_oracle");
    if (oracle.empty()) {
        GTEST_SKIP() << "no go";
    }
    dns::name_server ns;
    ns.put_zone(dns::zone::parse("$ORIGIN example.test.\n@ 60 SOA ns h 1 2 3 4 60\n@ 60 MX 10 mx\nwww 300 A 192.0.2.10\ntxt 60 TXT \"hello\"\n").value());
    DotServed s(ns);
    sgcl::vector<sgcl::string> args = {"-tls", "-ca", sgcl::string(testdata("ca.pem")), "-server", sgcl::string("127.0.0.1:" + std::to_string(s.port())),
                                       "host www.example.test.", "mx example.test.", "txt txt.example.test."};
    io::command go = test_helpers::capped(test_helpers::QueryCap, oracle, args);   // a run the cap ended fails the test
    auto out = test_helpers::output_of(go);
    ASSERT_TRUE(out);
    auto got = lines(str(*out));
    std::sort(got.begin(), got.end());
    EXPECT_EQ(got, (std::vector<std::string>{"host www.example.test. | HOST 192.0.2.10", "mx example.test. | MX 10 mx.example.test.", "txt txt.example.test. | TXT \"hello\""}));
}

TEST(DnsServerDot_Tests, ZoneTransfersOverTlsNeedDot) {
    dns::name_server ns;
    ns.transfer_clients = net::ip_set("127.0.0.1");
    ns.put_zone(example());
    DotServed with(ns, true);
    DotServed without(ns, false);
    auto ask = [](uint16_t port, bool alpn) {
        net::tls::config client;
        client.roots = crypto::x509::certificate_pool::from_pem(io::read_text(sgcl::string(testdata("ca.pem"))).value());
        client.server_name = "localhost";
        if (alpn) {
            client.alpn = {"dot"};
        }
        auto conn = net::tls::connect(sgcl::string("127.0.0.1:" + std::to_string(port)), client).value();
        conn.set_deadline(sgcl::clock::now() + 5s);
        auto q = query_bytes({.name = "example.test.", .type = 252, .edns = false});
        std::vector<uint8_t> framed = {uint8_t(q.size() >> 8), uint8_t(q.size())};
        framed.insert(framed.end(), q.begin(), q.end());
        (void)conn.write(span<const byte>(reinterpret_cast<const byte*>(framed.data()), framed.size()));
        uint8_t head[2];
        (void)conn.read_full(span<byte>(reinterpret_cast<byte*>(head), 2));
        size_t len = size_t(head[0]) << 8 | head[1];
        std::vector<uint8_t> in(len);
        (void)conn.read_full(span<byte>(reinterpret_cast<byte*>(in.data()), len));
        return read_reply(in.data(), len);
    };
    EXPECT_EQ(ask(with.port(), true).rcode, 0);
    EXPECT_EQ(ask(without.port(), false).rcode, int(dns::refused));
}

// A secondary's primary over XoT pinned by its key (RFC 9103 §9.3.3, as DoT:
// RFC 7858 §4.2): the pin of the primary's leaf lets the transfer through
// with no root that signs it; another pin refuses it. The pins of the
// primaries were dropped before (r2-g9 review 8): the right pin failed on
// the certificate the system's roots do not sign
TEST(DnsServerDot_Tests, AnXotPrimaryIsCheckedByItsPins) {
    dns::name_server primary;
    primary.transfer_clients = net::ip_set("127.0.0.1");
    primary.put_zone(example());
    DotServed p(primary);
    auto cert = crypto::x509::certificate::from_pem(io::read_text(sgcl::string(testdata("ecdsa.pem"))).value());
    ASSERT_TRUE(cert);
    auto digest = crypto::sha256::of(cert->raw_subject_public_key_info());
    dns::server pinned = sgcl::string("tls://127.0.0.1:" + std::to_string(p.port()));
    pinned.name = "localhost";
    pinned.pins = {encoding::base64::standard.encode(slice<const byte>(digest))};
    dns::name_server secondary;
    auto ok = secondary.put_secondary("example.test.", {.primaries = {pinned}});
    ASSERT_TRUE(ok) << str(ok.error().message());
    ASSERT_TRUE(secondary.find_zone("example.test."));
    EXPECT_EQ(secondary.find_zone("example.test.")->size(), example().size());
    dns::server wrong = pinned;
    wrong.pins = {sgcl::string(std::string(43, 'A') + "=")};
    dns::name_server other;
    auto refused = other.put_secondary("example.test.", {.primaries = {wrong}});
    ASSERT_FALSE(refused);
    EXPECT_NE(str(refused.error().message()).find("pinned"), std::string::npos) << str(refused.error().message());
    EXPECT_FALSE(other.find_zone("example.test."));
    // a pin that is not base64 of 32 bytes: refused at once
    dns::server bad = pinned;
    bad.pins = {"not base64!"};
    EXPECT_FALSE(dns::name_server().put_secondary("example.test.", {.primaries = {bad}}));
    secondary.close();
    other.close();
}

TEST(DnsServerDoh_Tests, TheModulesClientPostAndGet) {
    dns::name_server ns;
    ns.put_zone(example());
    DohServed s(ns);
    auto r = dns::lookup("www.example.test.", s.options());
    ASSERT_TRUE(r) << str(r.error().message());
    EXPECT_EQ(r->size(), 2u);
    auto o = s.options();
    o.https_get = true;
    auto g = dns::lookup_mx("example.test.", o);
    EXPECT_FALSE(g);   // NODATA: an answer, not a failure of the transport
    EXPECT_EQ(g.error().code(), net::errc::no_data);
    EXPECT_GE(ns.stats().https, 3u);
}

TEST(DnsServerDoh_Tests, GoNetHttpAndTheStatusCodes) {
    std::string oracle = build_go("doh_oracle");
    if (oracle.empty()) {
        GTEST_SKIP() << "no go";
    }
    dns::name_server ns;
    ns.put_zone(example());
    DohServed s(ns);
    auto run = [&](std::vector<std::string> extra) {
        sgcl::vector<sgcl::string> args = {"-url", sgcl::string(s.url()), "-ca", sgcl::string(testdata("ca.pem"))};
        for (auto& e : extra) {
            args.push_back(sgcl::string(e));
        }
        io::command go = test_helpers::capped(test_helpers::QueryCap, oracle, args);   // a run the cap ended fails the test
        auto out = test_helpers::output_of(go);
        return out ? lines(str(*out)) : std::vector<std::string>{"FAILED"};
    };
    auto post = run({"www.example.test.", "1", "nothing.example.test.", "1"});
    ASSERT_EQ(post.size(), 2u);
    EXPECT_EQ(post[0], "POST 200 application/dns-message max-age=300 0 1 HTTP/2.0");
    EXPECT_EQ(post[1], "POST 200 application/dns-message max-age=60 3 0 HTTP/2.0");   // NXDOMAIN: the SOA's negative TTL
    auto get = run({"-method", "GET", "www.example.test.", "28"});
    ASSERT_EQ(get.size(), 1u);
    EXPECT_EQ(get[0], "GET 200 application/dns-message max-age=300 0 1 HTTP/2.0");
    auto bad = run({"--", "-raw", "x", "-raw", "not a dns message at all, long enough"});   // "--": Go's flag package takes no more flags after it
    EXPECT_EQ(bad[0].substr(0, 8), "POST 400");
    auto type = run({"-type", "text/plain", "www.example.test.", "1"});
    EXPECT_EQ(type[0].substr(0, 8), "POST 415");
    auto put = run({"-method", "PUT", "www.example.test.", "1"});
    EXPECT_EQ(put[0].substr(0, 7), "PUT 405");
}

TEST(DnsServerDoh_Tests, CurlsOwnDohClient) {
    std::string curl = which({"/usr/bin/curl"});
    if (curl.empty()) {
        GTEST_SKIP() << "no curl";
    }
    // a page on the loopback named by our DoH: curl resolves www.example.test through it
    net::http::server page;
    page.route("GET /", [](net::http::request, net::http::response_writer w) { w.write("resolved by DoH"); });
    net::listener pl = net::tcp::listen("127.0.0.1:0").value();
    auto pt = async::spawn(page.async_serve(pl));
    dns::name_server ns;
    ns.put_zone(dns::zone::parse("$ORIGIN example.test.\n@ 60 SOA ns h 1 2 3 4 60\nwww 60 A 127.0.0.1\n").value());
    DohServed s(ns);
    // curl's own --max-time 10 ends its query; the query's cap is the net
    // behind it, over the whole process group
    io::command c = test_helpers::capped(test_helpers::QueryCap, curl,
                                         {sgcl::string("-s"), sgcl::string("--max-time"), sgcl::string("10"), sgcl::string("--doh-url"), sgcl::string(s.url()),
                                          sgcl::string("--doh-insecure"), sgcl::string("--ipv4"),
                                          sgcl::string("http://www.example.test:" + std::to_string(pl.local_endpoint().port()) + "/")});
    auto out = test_helpers::output_of(c);
    ASSERT_TRUE(out);
    EXPECT_EQ(str(*out), "resolved by DoH");
    page.close();
    (void)pt.wait();
}

TEST(DnsServerDoh_Tests, TheJsonForm) {
    dns::name_server ns;
    ns.put_zone(example());
    DohServed s(ns);
    net::http::client web;
    web.tls.roots = crypto::x509::certificate_pool::from_pem(io::read_text(sgcl::string(testdata("ca.pem"))).value());
    auto r = web.get(sgcl::string(s.url() + "?name=www.example.test&type=AAAA"));
    ASSERT_TRUE(r);
    EXPECT_EQ(r->status(), 200);
    EXPECT_EQ(str(r->header("Content-Type")), "application/dns-json");
    EXPECT_EQ(str(r->text().value()),
              "{\"Status\":0,\"TC\":false,\"RD\":true,\"RA\":false,\"AD\":false,\"CD\":false,\"Question\":[{\"name\":\"www.example.test.\",\"type\":28}],"
              "\"Answer\":[{\"name\":\"www.example.test.\",\"type\":28,\"TTL\":300,\"data\":\"2001:db8::10\"}]}");
    auto nx = web.get(sgcl::string(s.url() + "?name=none.example.test.&type=1"));
    ASSERT_TRUE(nx);
    EXPECT_EQ(str(nx->text().value()).substr(0, 12), "{\"Status\":3,");
    auto bad = web.get(sgcl::string(s.url() + "?name=www.example.test&type=NOTATYPE"));
    ASSERT_TRUE(bad);
    EXPECT_EQ(bad->status(), 400);
}

TEST(DnsServerDoh_Tests, ThePathAndTheHostInTheFact) {
    dns::name_server ns;
    ns.put_zone(example());
    std::string seen;
    std::mutex m;
    ns.on_query = [&](const dns::query& q) {
        std::lock_guard g(m);
        seen = str(q.path) + " " + str(q.server_name) + " " + str(to_string(q.transport));
        return decision<dns::answer>::allow();
    };
    // The fact's server name is the request's Host, told apart from the
    // address the connection came to only by a name: the client dials
    // "localhost", and the server listens on both loopbacks at its port so
    // that the dial's race meets it whichever it takes (DESIGN 1482; the
    // resolver's DoH server has no field naming its Host apart from the
    // address dialled, so the name cannot be given by an option)
    DohServed s(ns, "/dns-query/", true);
    if (!s.l) {
        GTEST_SKIP() << "no port held on 127.0.0.1 and [::1]";
    }
    auto o = s.options();
    // lint-rules-grep: ok the Host under test is the name; both loopbacks served (DESIGN 1482)
    o.servers = {sgcl::string("https://localhost:" + std::to_string(s.l.local_endpoint().port()) + "/dns-query/kids")};
    ASSERT_TRUE(dns::lookup_txt("www.example.test.", o).error().code() == net::errc::no_data);
    std::lock_guard g(m);
    EXPECT_EQ(seen, "/dns-query/kids localhost https");
}

TEST(DnsServerDoh_Tests, ServeHttpsOfItsOwn) {
    dns::name_server ns;
    ns.put_zone(example());
    // a free port: the listener of a moment, closed, its port taken by serve_https
    uint16_t port = 0;
    {
        auto l = net::tcp::listen("127.0.0.1:0").value();
        port = l.local_endpoint().port();
        (void)l.close();
    }
    auto t = async::spawn(ns.async_serve_https(sgcl::string("127.0.0.1:" + std::to_string(port)), server_tls()));
    dns::server named = sgcl_test::loopback_url("https", port, "/dns-query");
    named.name = "localhost";
    dns::options o{.servers = {named}, .timeout = 3s, .attempts = 1,
                   .roots_pem = io::read_text(sgcl::string(testdata("ca.pem"))).value()};
    expected<sgcl::vector<net::ip_address>, io::error> r = unexpected(io::error());
    for (int i = 0; i < 50; ++i) {
        r = dns::lookup("www.example.test.", o);
        if (r) {
            break;
        }
        std::this_thread::sleep_for(20ms);
    }
    ASSERT_TRUE(r);
    ns.close();
    auto end = t.wait();
    EXPECT_FALSE(end);
}

namespace {
    // The http::server states alive after a full collection
    size_t live_http_servers() {
        size_t n = 0;
        for (auto& t : collector::get_type_statistics()) {
            if (*t.type == typeid(net::http::detail::ServerImpl)) {
                n += t.live_objects;
            }
        }
        return n;
    }
}

// serve_https's http::server is closed by close() and shutdown() while its
// serve runs, and let go when the serve ends: on 34ecd489d every call added
// its server to the name server's closers for good (the module review's
// D8), so that a server kept every earlier call's http::server and handler
// while it lived. Serves ended by an address that does not read, by close(),
// and after the close (each refused at once): none of their servers left
TEST(DnsServerDoh_Tests, AServeHttpsThatEndedKeepsNoServer) {
    dns::name_server ns;
    ns.put_zone(example());
    collector::force_collect(true);
    const size_t before = live_http_servers();
    for (int i = 0; i < 4; ++i) {
        EXPECT_FALSE(ns.serve_https(sgcl::string("no address at all"), server_tls()));
    }
    uint16_t port = 0;
    {
        auto l = net::tcp::listen("127.0.0.1:0").value();
        port = l.local_endpoint().port();
        (void)l.close();
    }
    [&] {   // the serve's task in a frame of its own, gone before the count
        auto t = async::spawn(ns.async_serve_https(sgcl::string("127.0.0.1:" + std::to_string(port)), server_tls()));
        dns::server named = sgcl_test::loopback_url("https", port, "/dns-query");
        named.name = "localhost";
        dns::options o{.servers = {named}, .timeout = 3s, .attempts = 1,
                       .roots_pem = io::read_text(sgcl::string(testdata("ca.pem"))).value()};
        bool answered = false;
        for (int i = 0; i < 50 && !answered; ++i) {
            answered = (bool)dns::lookup("www.example.test.", o);
            if (!answered) {
                std::this_thread::sleep_for(20ms);
            }
        }
        EXPECT_TRUE(answered);
        ns.close();
        EXPECT_FALSE(t.wait());
    }();
    // after the close: refused at once, its server closed before it serves
    for (int i = 0; i < 3; ++i) {
        auto r = ns.serve_https(sgcl::string("127.0.0.1:" + std::to_string(port)), server_tls());
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code(), net::errc::server_closed);
    }
    collector::force_collect(true);
    EXPECT_EQ(live_http_servers(), before);
}

namespace {
    // The descriptors the process holds now
    int open_descriptors() {
        int n = 0;
        DIR* dir = ::opendir("/dev/fd");
        if (!dir) {
            return -1;
        }
        while (::readdir(dir)) {
            ++n;
        }
        ::closedir(dir);
        return n;
    }

    // A name server whose settings do not read, one field at a time: an empty
    // tsig key in update_keys, one in transfer_keys, a policy zone whose name
    // does not read
    dns::name_server refused_settings(int which) {
        dns::name_server ns;
        ns.put_zone(example());
        if (which == 0) {
            ns.update_keys = {dns::tsig_key::generate("k.test."), dns::tsig_key()};
        } else if (which == 1) {
            ns.transfer_keys = {dns::tsig_key()};
        } else {
            ns.policy_zones = {sgcl::string("bad..name.")};
        }
        return ns;
    }

    const char* const refused_text[] = {"an empty tsig key in update_keys", "an empty tsig key in transfer_keys", "bad..name."};
}

// serve_https refuses settings that do not read as every serve does, before
// anything listens (answer (c) of DESIGN 1014): on 3bf54c056 it served until
// close() with blank settings (no keys, no hooks, no forwarding), its handler
// never told; the docs agent's check of every fact found it. The serve's
// error is serve()'s, nothing opened (the descriptors counted)
TEST(DnsServerDoh_Tests, ServeHttpsRefusesSettingsThatDoNotRead) {
    for (int which = 0; which < 3; ++which) {
        dns::name_server ns = refused_settings(which);
        auto u = net::udp::bind("127.0.0.1:0").value();
        auto plain = async::spawn(ns.async_serve(u)).wait();   // serve()'s answer, the reference
        ASSERT_FALSE(plain);
        (void)u.close();
        const int before = open_descriptors();
        auto r = async::spawn(ns.async_serve_https(sgcl::string("127.0.0.1:0"), server_tls())).wait();
        const int after = open_descriptors();
        ASSERT_FALSE(r) << which;
        EXPECT_EQ(r.error().code(), plain.error().code()) << which;
        EXPECT_EQ(str(r.error().message()), str(plain.error().message())) << which;
        EXPECT_NE(str(r.error().message()).find(refused_text[which]), std::string::npos) << str(r.error().message());
        EXPECT_EQ(after, before) << which << ": a descriptor opened";
        ns.close();
    }
}

// doh() has no error channel: settings that do not read are
// std::invalid_argument at the call, with the serve's error text; on
// 3bf54c056 it returned a handler that answered with blank settings
TEST(DnsServerDoh_Tests, DohRefusesSettingsThatDoNotRead) {
    for (int which = 0; which < 3; ++which) {
        dns::name_server ns = refused_settings(which);
        try {
            (void)ns.doh();
            ADD_FAILURE() << which << ": doh() made a handler";
        } catch (const std::invalid_argument& e) {
            const std::string what = e.what();
            EXPECT_EQ(what.rfind("sgcl::net::dns::name_server::doh: ", 0), 0u) << what;
            EXPECT_NE(what.find(refused_text[which]), std::string::npos) << what;
        }
        ns.close();
    }
    // settings that read: a handler
    dns::name_server good;
    good.put_zone(example());
    EXPECT_NO_THROW((void)good.doh());
}

namespace {
    // A free port of 127.0.0.1: a listener of a moment, closed, its port for
    // serve_https
    uint16_t free_local_port() {
        auto l = net::tcp::listen("127.0.0.1:0").value();
        const uint16_t port = l.local_endpoint().port();
        (void)l.close();
        return port;
    }

    // A TLS connection to the DoH serve of the port (HTTP/1.1 by ALPN),
    // tried for a while until serve_https listens (30 s a net)
    net::connection doh_connection(uint16_t port) {
        net::tls::config c;
        c.roots = crypto::x509::certificate_pool::from_pem(io::read_text(sgcl::string(testdata("ca.pem"))).value());
        c.server_name = sgcl::string("localhost");
        c.alpn = {sgcl::string("http/1.1")};
        for (const auto until = std::chrono::steady_clock::now() + 30s; std::chrono::steady_clock::now() < until;) {
            auto t = net::tls::connect(sgcl::string("127.0.0.1:" + std::to_string(port)), c);
            if (t) {
                return *t;
            }
            std::this_thread::sleep_for(20ms);
        }
        return net::connection();
    }

    // A POST of RFC 8484 §4.1 on a kept connection: whether "200" came back
    // (the response read to the end of its head; its body, 60-odd bytes,
    // in the same reads). false: the connection ended or failed first, as
    // the server's close of a connection past its limits does; a read of
    // 30 s a net for an answer that comes (RULES, tests under load)
    bool doh_answered(const net::connection& c) {
        auto q = query_bytes({.name = "www.example.test.", .type = 1});
        std::string req = "POST /dns-query HTTP/1.1\r\nHost: localhost\r\nContent-Type: application/dns-message\r\nContent-Length: " +
                          std::to_string(q.size()) + "\r\n\r\n";
        req.append(q.begin(), q.end());
        if (!c.write(span<const byte>(reinterpret_cast<const byte*>(req.data()), req.size()))) {
            return false;
        }
        c.set_read_deadline(sgcl::clock::now() + 30s);
        std::string got;
        char buf[1024];
        while (got.find("\r\n\r\n") == std::string::npos) {
            auto n = c.read(span<byte>(reinterpret_cast<byte*>(buf), sizeof buf));
            if (!n || *n == 0) {
                return false;
            }
            got.append(buf, *n);
        }
        const size_t length_at = got.find("Content-Length: ");
        if (length_at != std::string::npos) {
            const size_t body = got.find("\r\n\r\n") + 4;
            const size_t want = body + size_t(std::stoul(got.substr(length_at + 16)));
            while (got.size() < want) {   // the body read out, so that the next request's response starts the next read
                auto n = c.read(span<byte>(reinterpret_cast<byte*>(buf), sizeof buf));
                if (!n || *n == 0) {
                    return false;
                }
                got.append(buf, *n);
            }
        }
        return got.starts_with("HTTP/1.1 200");
    }

    // The DoH serve of a name server with these limits, for the life of the
    // object, closed with the server
    struct HttpsServed {
        dns::name_server ns;
        uint16_t port = free_local_port();
        async::task<expected<void, io::error>> serving;

        HttpsServed(size_t max_connections, size_t share) {
            ns.max_connections = max_connections;
            ns.max_connections_per_address = share;
            ns.put_zone(example());
            serving = async::spawn(ns.async_serve_https(sgcl::string("127.0.0.1:" + std::to_string(port)), server_tls()));
        }

        ~HttpsServed() {
            ns.close();
            (void)serving.wait();
        }
    };
}

// serve_https's own http::server takes the name server's limits (DESIGN
// 1144): a share of 2 closes 127.0.0.1's third TLS connection once its
// handshake is done, the two keep their answers, and once one ends a new
// one is answered. Before, the HTTP server of serve_https had the http
// defaults: no share at all, the third answered
TEST(DnsServerDoh_Tests, ServeHttpsKeepsTheShareOfAnAddress) {
    HttpsServed s(100, 2);
    auto a = doh_connection(s.port);
    ASSERT_TRUE(a);
    ASSERT_TRUE(doh_answered(a));
    auto b = doh_connection(s.port);
    ASSERT_TRUE(b);
    ASSERT_TRUE(doh_answered(b));
    auto c = doh_connection(s.port);
    EXPECT_FALSE(c && doh_answered(c));   // closed after its handshake, or during it
    (void)c.close();
    EXPECT_TRUE(doh_answered(b));
    (void)a.close();
    bool again = false;
    for (const auto until = std::chrono::steady_clock::now() + 30s; !again && std::chrono::steady_clock::now() < until;) {
        auto d = doh_connection(s.port);
        again = d && doh_answered(d);   // a's place given back once the server has seen its end
        (void)d.close();
        if (!again) {
            std::this_thread::sleep_for(50ms);
        }
    }
    EXPECT_TRUE(again);
    (void)b.close();
}

// ... and its max_connections: with 2, the third connection closed (before:
// the http default of 10000); 0 is none there as on TCP and TLS: five
// connections answered (DESIGN 1144: before, the name server read 0 as 1)
TEST(DnsServerDoh_Tests, ServeHttpsKeepsMaxConnections) {
    {
        HttpsServed s(2, 0);
        auto a = doh_connection(s.port);
        auto b = doh_connection(s.port);
        ASSERT_TRUE(doh_answered(a));
        ASSERT_TRUE(doh_answered(b));
        auto c = doh_connection(s.port);
        EXPECT_FALSE(c && doh_answered(c));
        (void)a.close();
        (void)b.close();
        (void)c.close();
    }
    {
        HttpsServed s(0, 0);
        sgcl::vector<net::connection> held;
        for (int i = 0; i < 5; ++i) {
            held.push_back(doh_connection(s.port));
            EXPECT_TRUE(doh_answered(held.back())) << i;
        }
        for (auto& c : held) {
            (void)c.close();
        }
    }
}

namespace {
    // The body of a POST of RFC 8484 §4.1 on a kept connection, the request's
    // bytes as given; empty when no 200 came (a read of 30 s a net for an
    // answer that comes: RULES, tests under load)
    std::vector<uint8_t> doh_posted(const net::connection& c, const std::vector<uint8_t>& q) {
        std::string req = "POST /dns-query HTTP/1.1\r\nHost: localhost\r\nContent-Type: application/dns-message\r\nContent-Length: " +
                          std::to_string(q.size()) + "\r\n\r\n";
        req.append(q.begin(), q.end());
        if (!c.write(span<const byte>(reinterpret_cast<const byte*>(req.data()), req.size()))) {
            return {};
        }
        c.set_read_deadline(sgcl::clock::now() + 30s);
        std::string got;
        char buf[4096];
        for (;;) {
            const size_t head = got.find("\r\n\r\n");
            const size_t length_at = got.find("Content-Length: ");
            if (head != std::string::npos && length_at != std::string::npos && got.size() >= head + 4 + size_t(std::stoul(got.substr(length_at + 16)))) {
                if (!got.starts_with("HTTP/1.1 200")) {
                    return {};
                }
                return std::vector<uint8_t>(got.begin() + std::ptrdiff_t(head + 4), got.end());
            }
            auto n = c.read(span<byte>(reinterpret_cast<byte*>(buf), sizeof buf));
            if (!n || *n == 0) {
                return {};
            }
            got.append(buf, *n);
        }
    }

    // A key closed by ns_tsig_sign_test_hook before the signing of message
    // `at` (0: the first, or a single answer), once
    std::atomic<int> doh_close_before{-1};
    std::atomic<dns::tsig_key*> doh_key_to_close{nullptr};

    void doh_close_key_before(size_t i) {
        int at = int(i);
        if (doh_close_before.compare_exchange_strong(at, -1)) {
            doh_key_to_close.load()->close();
        }
    }
}

// A TSIG-signed AXFR over serve_https (DESIGN 1144): DoH carries one
// message, as UDP does, so the transfer's answer is its FORMERR (RFC 5936
// §4.2), made by the transfer path (ns_transfer_messages, signed by
// ns_tsig_sign_messages); it has exactly one TSIG, whose MAC verifies
// against the request's (RFC 8945 §5.3); with the key closed before that message is signed, the
// answer is one NOTAUTH with an unsigned TSIG of error BADKEY, and on_error
// reports it once. Before, the message went through ns_keep after
// ns_tsig_sign_messages and was signed again: two TSIG records (ARCOUNT 2,
// a message no strict client reads), and with the closed key two BADKEY
// reports for one response
TEST(DnsServerDoh_Tests, ASignedTransferCarriesOneTsig) {
    dns::name_server ns;
    auto xfr = dns::tsig_key::generate("xfr.example.", dns::tsig_algorithm::hmac_sha256);
    auto client = dns::tsig_key::parse(xfr.to_string().as_string_view()).value();   // the client's own state of the key
    ns.transfer_keys = {xfr};
    ns.transfer_clients = net::ip_set("127.0.0.1");
    ns.put_zone(example());
    std::atomic<int> badkey{0};
    ns.on_error = [&](const sgcl::string& line) {
        if (str(line).find("BADKEY") != std::string::npos) {
            ++badkey;
        }
    };
    const uint16_t port = free_local_port();
    auto serving = async::spawn(ns.async_serve_https(sgcl::string("127.0.0.1:" + std::to_string(port)), server_tls()));
    // the AXFR signed by the client's key; its MAC kept for the answer's check
    auto signed_request = [&](std::vector<uint8_t>& mac) {
        auto q = query_bytes({.name = "example.test.", .type = 252, .rd = false, .edns = false});
        size_t size = q.size();
        q.resize(size + 512);
        nd::TsigVariables v;
        v.time_signed = uint64_t(std::time(nullptr));
        EXPECT_TRUE(nd::tsig_sign(q.data(), size, q.size(), *nd::DnsAccess::key_state(client), uint16_t(q[0] << 8 | q[1]), v, nullptr, 0, false, nullptr));
        q.resize(size);
        nd::TsigRecord t;
        EXPECT_EQ(nd::tsig_find(q.data(), q.size(), t), nd::TsigFind::found);
        mac.assign(t.mac, t.mac + t.mac_size);
        return q;
    };
    auto arcount = [](const std::vector<uint8_t>& m) { return m.size() >= 12 ? int(m[10] << 8 | m[11]) : -1; };
    {
        auto c = doh_connection(port);
        ASSERT_TRUE(c);
        std::vector<uint8_t> mac;
        auto q = signed_request(mac);
        auto a = doh_posted(c, q);
        ASSERT_GE(a.size(), 12u);
        EXPECT_EQ(a[3] & 0x0f, 1);   // FORMERR: an AXFR never off a stream (RFC 5936 §4.2), signed back
        EXPECT_EQ(arcount(a), 1);    // the TSIG alone
        nd::TsigRecord t;
        EXPECT_EQ(nd::tsig_check(a.data(), a.size(), *nd::DnsAccess::key_state(client), mac.data(), mac.size(), int64_t(std::time(nullptr)), t),
                  nd::TsigCheck::ok);
        EXPECT_EQ(t.mac_size, 32u);   // HMAC-SHA256
        (void)c.close();
    }
    {
        struct Hooked {
            explicit Hooked(dns::tsig_key& k) {
                doh_key_to_close.store(&k);
                doh_close_before.store(0);
                nd::ns_tsig_sign_test_hook.store(&doh_close_key_before);
            }
            ~Hooked() {
                nd::ns_tsig_sign_test_hook.store(nullptr);
                doh_close_before.store(-1);
                doh_key_to_close.store(nullptr);
            }
        } hooked(xfr);
        auto c = doh_connection(port);
        ASSERT_TRUE(c);
        std::vector<uint8_t> mac;
        auto q = signed_request(mac);
        auto a = doh_posted(c, q);
        ASSERT_GE(a.size(), 12u);
        EXPECT_EQ(a[3] & 0x0f, 9);   // NOTAUTH
        EXPECT_EQ(arcount(a), 1);
        nd::TsigRecord t;
        ASSERT_EQ(nd::tsig_find(a.data(), a.size(), t), nd::TsigFind::found);
        EXPECT_EQ(t.mac_size, 0u);
        EXPECT_EQ(t.error, 17);      // BADKEY
        (void)c.close();
    }
    EXPECT_EQ(badkey.load(), 1);
    ns.close();
    (void)serving.wait();
}
