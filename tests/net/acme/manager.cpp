//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// acme::manager against acme::test_server: a certificate obtained at the
// first handshake for a name (tls-alpn-01 on the server's own port), by
// http-01 through http_handler() on a port of its own, by dns-01 for a
// wildcard through the program's publisher; the cache (the files 0600) read
// by a second manager without an order; renewal by the CA's window (ARI)
// and at two thirds of a short lifetime without it; many first handshakes
// for one name making one order; the host policy, a hello without SNI, the
// terms of service, a failure's backoff, close(); every kind of
// certificate key.
#include <tests/expected_access.h>
#include <tests/net/acme/acme_test.h>
#include <tests/common/temp_dir.h>

#include <atomic>
#include <fstream>
#include <sstream>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>

using namespace sgcl;
using namespace acme_test;

namespace {
    // The server a manager feeds: a TCP listener made first (the CA must
    // know its port), TLS over it with the manager's config once the
    // manager is made, answering "ok"
    struct Site {
        optional<net::listener> tcp;
        optional<net::listener> tls;
        optional<async::task<>> serving;

        Site() {
            tcp = *net::tcp::listen("127.0.0.1:0");
        }

        void start(const net::acme::manager& m) {
            start(m, [](net::tls::config&) {});
        }

        // The same, the manager's config changed first by `adjust`
        template<class F>
        void start(const net::acme::manager& m, F adjust) {
            net::tls::config c = m.tls_config();
            adjust(c);
            tls = *net::tls::detail::make_listener(*tcp, c);
            serving = async::spawn([](net::listener l) -> async::task<> {
                for (;;) {
                    auto c = co_await l.async_accept();
                    if (!c) {
                        co_return;
                    }
                    (void)co_await c->async_write("ok\n");
                    (void)co_await c->async_close();
                }
            }(*tls));
        }

        ~Site() {
            if (tls) {
                (void)tls->close();
                serving->wait();
            } else {
                (void)tcp->close();
            }
        }

        uint16_t port() const {
            return tcp->local_endpoint().port();
        }

        // A handshake for the name, the chain verified against the CA's
        // roots: the leaf served
        expected<crypto::x509::certificate, io::error> connect(const net::acme::test_server& ca, const std::string& name) const {
            net::tls::config c;
            c.server_name = string(name);
            c.roots = ca.roots();
            auto conn = net::tls::connect(string("127.0.0.1:" + std::to_string(port())), c);
            if (!conn) {
                return unexpected(conn.error());
            }
            auto line = conn->read_line();
            EXPECT_TRUE(line && *line && **line == "ok");
            return net::tls::state_of(*conn)->peer_certificates[0];
        }
    };

    net::acme::manager::options manager_options(const net::acme::test_server& ca) {
        net::acme::manager::options o;
        o.directory_url = ca.directory_url();
        o.accept_terms = true;
        o.contact = {"mailto:admin@example.test"};
        return o;
    }

    // A directory of the test's own, removed at its end
    struct TempDir {
        string path = io::make_temp_dir(sgcl_test::temp_root_str()).value();

        ~TempDir() {
            (void)io::remove_all(path);
        }
    };

    // A file of the cache written as the manager writes one (the key's PEM,
    // the chain after it): a self-signed certificate of the name valid from
    // not_before to not_after, seconds since 1970, so a test needs no wait
    // for a certificate's age
    crypto::x509::certificate cached_certificate(const string& dir, const std::string& name, int64_t not_before, int64_t not_after) {
        auto key = crypto::p256::private_key::generate();
        crypto::x509::certificate_template t;
        t.common_name = string(name);
        t.dns_names.push_back(string(name));
        t.not_before = time::datetime::from_unix(not_before, time::zone::utc());
        t.not_after = time::datetime::from_unix(not_after, time::zone::utc());
        auto cert = value_of(crypto::x509::create_certificate(t, key));
        EXPECT_TRUE(io::mkdir_all(dir, io::permissions(0700)));
        auto pem = key.to_pem();
        auto k = pem.as_span();
        std::string file(reinterpret_cast<const char*>(k.data()), k.size());
        file += text(encoding::pem(string("CERTIFICATE"), vector<byte>(cert.raw().begin(), cert.raw().end())).to_string());
        EXPECT_TRUE(io::write_file(io::path::join(dir, string(name)), string(file), io::permissions(0600)));
        return cert;
    }

    // The condition polled until it holds; the limit a net (RULES,
    // tests under load), not a measure
    template<class F>
    bool eventually(F f, std::chrono::milliseconds limit = std::chrono::milliseconds(30000)) {
        auto end = std::chrono::steady_clock::now() + limit;
        while (std::chrono::steady_clock::now() < end) {
            if (f()) {
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        return f();
    }
}

TEST(AcmeManager, ACertificateAtTheFirstHandshake) {
    Site site;
    net::acme::test_server::options so;
    so.tls_port = site.port();
    net::acme::test_server ca(so);
    net::acme::manager m({"example.test", "www.example.test"}, manager_options(ca));
    site.start(m);
    auto leaf = site.connect(ca, "example.test");
    ASSERT_TRUE(leaf.has_value()) << text(leaf.error().message());
    ASSERT_EQ(leaf->dns_names().size(), 1u);
    EXPECT_EQ(text(leaf->dns_names()[0]), "example.test");
    EXPECT_EQ(ca.orders(), 1u);
    // the second handshake from memory, another name its own order
    auto again = site.connect(ca, "example.test");
    ASSERT_TRUE(again.has_value());
    EXPECT_TRUE(*again == *leaf);
    EXPECT_EQ(ca.orders(), 1u);
    auto www = site.connect(ca, "WWW.example.test");
    ASSERT_TRUE(www.has_value()) << text(www.error().message());
    EXPECT_EQ(text(www->dns_names()[0]), "www.example.test");
    EXPECT_EQ(ca.orders(), 2u);
    // certificate() gives the same identity
    auto id = m.certificate("example.test");
    ASSERT_TRUE(id.has_value());
    EXPECT_TRUE(id->certificates()[0] == *leaf);
    // the account's client
    auto c = m.client();
    ASSERT_TRUE(c.has_value());
    EXPECT_FALSE(c->account_url().empty());
    m.close();
}

TEST(AcmeManager, Http01ThroughTheHandler) {
    net::http::server http;
    auto l = *net::tcp::listen("127.0.0.1:0");
    net::acme::test_server::options so;
    so.http_port = l.local_endpoint().port();
    net::acme::test_server ca(so);
    auto mo = manager_options(ca);
    mo.challenges = {"http-01"};
    net::acme::manager m({"example.test"}, mo);
    http.route("/", m.http_handler());
    auto serving = async::spawn(http.async_serve(l));
    auto id = m.certificate("example.test");
    ASSERT_TRUE(id.has_value()) << text(id.error().message());
    EXPECT_EQ(text(id->certificates()[0].dns_names()[0]), "example.test");
    // what else the handler answers: a redirect to https, 400, 404
    net::http::client web;
    web.max_redirects = 0;
    web.proxy = net::http::proxy();
    std::string base = "http://127.0.0.1:" + std::to_string(l.local_endpoint().port());
    // the redirect read as it comes (the client would follow it)
    auto raw = net::tcp::connect(string("127.0.0.1:" + std::to_string(l.local_endpoint().port())));
    ASSERT_TRUE(raw.has_value());
    ASSERT_TRUE(raw->write("GET /a/b?x=1 HTTP/1.1\r\nHost: example.test:8080\r\nConnection: close\r\n\r\n").has_value());
    auto answer = io::read_all(*raw);
    ASSERT_TRUE(answer.has_value());
    std::string head(reinterpret_cast<const char*>(answer->data()), answer->size());
    EXPECT_EQ(head.substr(0, 12), "HTTP/1.1 302");
    EXPECT_NE(head.find("Location: https://example.test/a/b?x=1\r\n"), std::string::npos) << head;
    auto post = web.post(string(base + "/form"), "text/plain", "x");
    ASSERT_TRUE(post.has_value());
    EXPECT_EQ(post->status(), 400);
    auto unknown = web.get(string(base + "/.well-known/acme-challenge/nothing"));
    ASSERT_TRUE(unknown.has_value());
    EXPECT_EQ(unknown->status(), 404);
    m.close();
    http.close();
    (void)serving.wait();
}

TEST(AcmeManager, AWildcardByDns01) {
    tracked_ptr<Board> board = make_tracked<Board>();
    Site site;
    net::acme::test_server::options so;
    so.tls_port = site.port();
    tracked_ptr<Board> b = board;
    so.lookup_txt = [b](const string& name) -> async::task<expected<vector<string>, io::error>> {
        std::lock_guard<std::mutex> g(b->lock);
        auto it = b->txt.find(name);
        co_return it == b->txt.end() ? vector<string>() : it->second;
    };
    net::acme::test_server ca(so);
    auto mo = manager_options(ca);
    std::atomic<int> published = 0, removed = 0;
    mo.dns_publish = [b, &published](const string& name, const string& value) -> async::task<expected<void, io::error>> {
        std::lock_guard<std::mutex> g(b->lock);
        b->txt[name].push_back(value);
        published.fetch_add(1);
        co_return expected<void, io::error>();
    };
    mo.dns_cleanup = [b, &removed](const string& name, const string&) -> async::task<expected<void, io::error>> {
        std::lock_guard<std::mutex> g(b->lock);
        b->txt.erase(name);
        removed.fetch_add(1);
        co_return expected<void, io::error>();
    };
    net::acme::manager m({"*.example.test"}, mo);
    site.start(m);
    auto a = site.connect(ca, "a.example.test");
    ASSERT_TRUE(a.has_value()) << text(a.error().message());
    EXPECT_EQ(text(a->dns_names()[0]), "*.example.test");
    auto other = site.connect(ca, "b.example.test");
    ASSERT_TRUE(other.has_value());
    EXPECT_TRUE(*other == *a);
    EXPECT_EQ(ca.orders(), 1u);
    EXPECT_EQ(published.load(), 1);
    EXPECT_EQ(removed.load(), 1);
    // two labels below is not the wildcard's
    auto deep = site.connect(ca, "x.y.example.test");
    EXPECT_FALSE(deep.has_value());
    // without a publisher a wildcard cannot be had
    auto no_dns = manager_options(ca);
    net::acme::manager m2({"*.other.test"}, no_dns);
    auto none = m2.certificate("a.other.test");
    ASSERT_FALSE(none.has_value());
    EXPECT_EQ(none.error().code(), net::acme::errc::no_challenge);
    m.close();
    m2.close();
}

TEST(AcmeManager, TheCacheIsReadOnTheNextStart) {
    TempDir dir;
    Site site;
    net::acme::test_server::options so;
    so.tls_port = site.port();
    net::acme::test_server ca(so);
    auto mo = manager_options(ca);
    mo.cache = io::path::join(dir.path, "certs");
    optional<crypto::x509::certificate> first;
    {
        net::acme::manager m({"example.test"}, mo);
        site.start(m);
        auto leaf = site.connect(ca, "example.test");
        ASSERT_TRUE(leaf.has_value()) << text(leaf.error().message());
        first = *leaf;
        m.close();
    }
    EXPECT_EQ(ca.orders(), 1u);
    // the files: the account's key and the certificate's key and chain, 0600
    for (const char* f : {"acme_account+key", "example.test"}) {
        struct stat st;
        std::string path = text(io::path::join(mo.cache, f));
        ASSERT_EQ(::stat(path.c_str(), &st), 0) << path;
        EXPECT_EQ(st.st_mode & 0777, 0600u) << path;
    }
    struct stat d;
    ASSERT_EQ(::stat(text(mo.cache).c_str(), &d), 0);
    EXPECT_EQ(d.st_mode & 0777, 0700u);
    // a second manager of the cache: the same certificate, no order, the same account
    net::acme::manager again({"example.test"}, mo);
    auto id = again.certificate("example.test");
    ASSERT_TRUE(id.has_value()) << text(id.error().message());
    EXPECT_TRUE(id->certificates()[0] == *first);
    EXPECT_EQ(ca.orders(), 1u);
    auto c = again.client();
    ASSERT_TRUE(c.has_value());
    auto key = crypto::read_secret(io::path::join(mo.cache, "acme_account+key"));
    ASSERT_TRUE(key.has_value());
    EXPECT_TRUE(c->key() == net::acme::account_key::from_pem(sgcl::span<const sgcl::byte>(*key)).value());
    again.close();
}

TEST(AcmeManager, RenewalByTheCasWindow) {
    Site site;
    net::acme::test_server::options so;
    so.tls_port = site.port();
    net::acme::test_server ca(so);
    // every certificate due now
    auto now = time::now();
    ca.set_renewal_window(now - std::chrono::hours(2), now - std::chrono::hours(1));
    net::acme::manager m({"example.test"}, manager_options(ca));
    site.start(m);
    auto first = site.connect(ca, "example.test");
    ASSERT_TRUE(first.has_value()) << text(first.error().message());
    // renewed in the background, the new certificate served
    ASSERT_TRUE(eventually([&] { return ca.certificates() >= 2; }));
    optional<crypto::x509::certificate> renewed;
    ASSERT_TRUE(eventually([&] {
        auto leaf = site.connect(ca, "example.test");
        if (leaf && !(*leaf == *first)) {
            renewed = *leaf;
            return true;
        }
        return false;
    }));
    EXPECT_EQ(text(renewed->dns_names()[0]), "example.test");
    m.close();
}

// DESIGN 1145: an identity the manager gave the program (certificate()) is
// the program's. The manager closes an identity it replaces once no
// handshake uses it, but never one it handed out: after the renewal that
// replaced it in the manager, the given identity still signs a handshake of
// a server of the program's own
TEST(AcmeManager, AnIdentityGivenOutStillSignsAfterARenewal) {
    net::acme::test_server::options so;
    so.skip_validation = true;
    net::acme::test_server ca(so);
    auto now = time::now();
    ca.set_renewal_window(now - std::chrono::hours(2), now - std::chrono::hours(1));   // every certificate due now
    net::acme::manager m({"example.test"}, manager_options(ca));
    auto given = m.certificate("example.test");
    ASSERT_TRUE(given.has_value()) << text(given.error().message());
    // renewed in the background: the manager serves another identity
    ASSERT_TRUE(eventually([&] {
        auto served = m.certificate("example.test");
        return served && !(served->certificates()[0] == given->certificates()[0]);
    }));
    auto tcp = *net::tcp::listen("127.0.0.1:0");
    net::tls::config sc;
    sc.identities = {*given};
    auto l = *net::tls::detail::make_listener(tcp, sc);
    auto serving = async::spawn([](net::listener l) -> async::task<> {
        auto c = co_await l.async_accept();
        if (c) {
            (void)co_await c->async_write("ok\n");
            (void)co_await c->async_close();
        }
    }(l));
    net::tls::config cc;
    cc.server_name = string("example.test");
    cc.roots = ca.roots();
    auto conn = net::tls::connect(string("127.0.0.1:" + std::to_string(tcp.local_endpoint().port())), cc);
    ASSERT_TRUE(conn.has_value()) << text(conn.error().message());
    auto line = conn->read_line();
    EXPECT_TRUE(line && *line && **line == "ok");
    EXPECT_TRUE(net::tls::state_of(*conn)->peer_certificates[0] == given->certificates()[0]);
    (void)conn->close();
    serving.wait();
    (void)l.close();
    m.close();
}

TEST(AcmeManager, RenewalAtTwoThirdsWithoutRenewalInformation) {
    Site site;
    net::acme::test_server::options so;
    so.tls_port = site.port();
    so.renewal_info = false;
    so.certificate_lifetime = std::chrono::seconds(3);
    net::acme::test_server ca(so);
    // timed from before the manager, so before the certificate is issued:
    // its notBefore (whole seconds) is under a second before that, and two
    // thirds of its 3 s come at least 2 s after it, so over 1 s after this
    // (timed after the first handshake, a loaded machine's slow handshake
    // left less than a second, or the renewal done already)
    auto start = std::chrono::steady_clock::now();
    net::acme::manager m({"example.test"}, manager_options(ca));
    site.start(m);
    auto first = site.connect(ca, "example.test");
    ASSERT_TRUE(first.has_value()) << text(first.error().message());
    ASSERT_TRUE(eventually([&] { return ca.certificates() >= 2; }));
    EXPECT_GE(std::chrono::steady_clock::now() - start, std::chrono::milliseconds(1000));
    m.close();
}

namespace {
    // The manual clock moved on with the steady clock's time from a thread
    // of its own, never past `limit`: the ACME client's polls, the CA's
    // validations and every timeout run as they would on the steady clock,
    // while the test jumps the time days ahead between them (stop, jump,
    // a new pump)
    class Pump {
    public:
        Pump(async::manual_clock& clock, time_point limit)
        : _clock(clock)
        , _limit(limit)
        , _thread([this] { _run(); }) {
        }

        Pump(const Pump&) = delete;
        Pump& operator=(const Pump&) = delete;

        ~Pump() {
            _stop.store(true);
            _thread.join();
        }

    private:
        void _run() {
            auto last = std::chrono::steady_clock::now();
            while (!_stop.load()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
                auto now = std::chrono::steady_clock::now();
                time_point to = _clock.now() + duration(now - last);
                last = now;
                if (to > _limit) {
                    to = _limit;
                }
                if (to > _clock.now()) {
                    _clock.advance_to(to);
                }
            }
        }

        async::manual_clock& _clock;
        time_point _limit;
        std::atomic<bool> _stop = {false};
        std::thread _thread;
    };

    // The manager closed on every way out of a test, the pump made before
    // this still moving the time
    struct Closing {
        const net::acme::manager& m;

        ~Closing() {
            m.close();
        }
    };

    // The manual clock's point at which the wall time (time::now()) reads
    // `unix_seconds` and a fraction under a second
    time_point manual_point(const async::manual_clock& clock, int64_t unix_seconds) {
        return clock.now() + duration((unix_seconds - time::now().unix_seconds()) * second);
    }

    // A manager with `renew_before` over a CA of 6-day certificates whose
    // renewal information (ARI) has every certificate due at once, on the
    // manual clock: one order at the first handshake, none until the point
    // `due` gives for the certificate's notBefore and notAfter (unix
    // seconds), exactly one then. The manager pauses until a whole second
    // of the wall time, `due` read on the clock as it stood when the
    // renewal was timed, so it fires within the second after `due`: the
    // time is moved to a second before it, then to a second after it. A
    // quiet span (no order may come) is the first handshake's time (the
    // account and an order) and half a second: the old code's order at once
    // (DESIGN 1095) is made as soon as the first certificate is kept, before
    // the first handshake ends
    void renews_at(duration renew_before, int64_t (*due)(int64_t nb, int64_t na)) {
        async::manual_clock clock;
        clock.install();
        Site site;
        net::acme::test_server::options so;
        so.tls_port = site.port();
        so.certificate_lifetime = 6 * 24 * hour;
        net::acme::test_server ca(so);
        auto now = time::now();
        ca.set_renewal_window(now - std::chrono::hours(2), now - std::chrono::hours(1));
        auto mo = manager_options(ca);
        mo.renew_before = renew_before;
        mo.client.poll_interval = 50 * millisecond;
        net::acme::manager m({"example.test"}, mo);
        site.start(m);
        optional<Pump> pump;
        pump.emplace(clock, time_point::max());
        Closing closing{m};
        auto start = std::chrono::steady_clock::now();
        auto first = site.connect(ca, "example.test");
        ASSERT_TRUE(first.has_value()) << text(first.error().message());
        auto quiet = (std::chrono::steady_clock::now() - start) + std::chrono::milliseconds(500);
        std::this_thread::sleep_for(quiet);
        EXPECT_EQ(ca.orders(), 1u);   // not at once (the old code's second order)
        const int64_t point = due(first->not_before().unix_seconds(), first->not_after().unix_seconds());
        // a second before the point: from a minute before it, `quiet` of
        // that minute run as on the steady clock (the pump never past a
        // second before it), the rest jumped; nothing fires before the point
        pump.reset();
        clock.advance_to(manual_point(clock, point - 60));
        pump.emplace(clock, manual_point(clock, point - 1));
        std::this_thread::sleep_for(quiet);
        EXPECT_EQ(ca.orders(), 1u);   // not before the point
        pump.reset();
        clock.advance_to(manual_point(clock, point - 1));
        EXPECT_EQ(ca.orders(), 1u);
        // a second after it: the renewal
        clock.advance_to(manual_point(clock, point + 1));
        pump.emplace(clock, time_point::max());
        EXPECT_TRUE(eventually([&] { return ca.certificates() >= 2; }));
        std::this_thread::sleep_for(quiet);
        EXPECT_EQ(ca.orders(), 2u);   // exactly one at the point: the new certificate's own is 6 days on
    }

    int64_t at_two_thirds(int64_t nb, int64_t na) {
        return nb + (na - nb) * 2 / 3;
    }

    int64_t an_hour_before(int64_t, int64_t na) {
        return na - 3600;
    }
}

// renew_before of at least the certificate's lifetime would put the point at
// or before its notBefore: the manager then renews at two thirds of the
// lifetime, as with no renewal information, never by the CA's window, which
// has it due at once here (DESIGN 1095). Before, it renewed at once, and
// again at once after every new certificate (orders back to back)
TEST(AcmeManager, ARenewBeforePastTheLifetimeRenewsAtTwoThirds) {
    renews_at(7 * 24 * hour, at_two_thirds);
}

// The boundary the package decides: a span equal to the lifetime (518400 s
// on the CA's 6-day certificates) is not applied, its point being notBefore
// itself. Fails on 8069550e7 as the 7-day test does, and under a `<=` in the
// manager's `before < na - nb` (src/net/acme/manager.cpp), which would apply
// it and order at once
TEST(AcmeManager, ARenewBeforeOfTheLifetimeRenewsAtTwoThirds) {
    renews_at(6 * 24 * hour, at_two_thirds);
}

TEST(AcmeManager, ARenewBeforeOfMaxRenewsAtTwoThirds) {
    renews_at(duration::max(), at_two_thirds);
}

// A span whose point lies at or before the moment the certificate was kept
// is not applied either (DESIGN 1095, round 2): one second under 6 days puts
// the point a second after notBefore, which the CA backdates a minute (clocks
// apart), so before the certificate came; the renewal is at two thirds, once
// per certificate. Before (ec814c049), the point was the program's: a renewal
// at once, and again at once after every new certificate
TEST(AcmeManager, ARenewBeforeASecondUnderTheLifetimeRenewsAtTwoThirds) {
    renews_at(6 * 24 * hour - second, at_two_thirds);
}

namespace {
    // A manager with `renew_before` over a CA of 6-day certificates that
    // answers every challenge valid at once (skip_validation: an order waits
    // for no poll), its renewal information off, on a manual clock only the
    // test moves: an order runs with the clock standing, so a certificate is
    // issued and kept in the second the clock stands at, w for the first
    // (its notBefore w - 60, the CA's backdating). For `rounds` certificates
    // in turn: no order until the point `due` gives for the certificate's
    // notBefore and notAfter and the second it was kept, exactly one then.
    // The manager pauses for whole seconds from the wall's second, so the
    // point p fires at the manual time t0 + (p - w) s; a certificate renewed
    // there is kept at the second p. A quiet span (no order may come) is the
    // first request's time (the account and an order) and half a second:
    // the order at once of a point applied before the kept moment starts as
    // soon as the certificate is kept
    void renews_from_the_kept_moment(duration renew_before, int64_t (*due)(int64_t nb, int64_t na, int64_t kept), int rounds) {
        async::manual_clock clock;
        clock.install();
        net::acme::test_server::options so;
        so.skip_validation = true;
        so.renewal_info = false;
        so.certificate_lifetime = 6 * 24 * hour;
        net::acme::test_server ca(so);
        auto mo = manager_options(ca);
        mo.renew_before = renew_before;
        net::acme::manager m({"example.test"}, mo);
        Closing closing{m};
        const time_point t0 = clock.now();
        const int64_t w = time::now().unix_seconds();
        auto start = std::chrono::steady_clock::now();
        auto id = m.certificate("example.test");
        ASSERT_TRUE(id.has_value()) << text(id.error().message());
        auto quiet = (std::chrono::steady_clock::now() - start) + std::chrono::milliseconds(500);
        crypto::x509::certificate leaf = id->certificates()[0];
        ASSERT_EQ(leaf.not_before().unix_seconds(), w - 60);   // issued in the second the clock stands at
        ASSERT_EQ(leaf.not_after().unix_seconds() - leaf.not_before().unix_seconds(), 6 * 24 * 3600);
        int64_t kept = w;
        for (int k = 0; k < rounds; ++k) {
            const int64_t point = due(leaf.not_before().unix_seconds(), leaf.not_after().unix_seconds(), kept);
            ASSERT_GT(point, kept);
            const time_point at = t0 + duration((point - w) * second);
            std::this_thread::sleep_for(quiet);
            EXPECT_EQ(ca.orders(), size_t(k + 1));   // none at once
            clock.advance_to(at - millisecond);
            std::this_thread::sleep_for(quiet);
            EXPECT_EQ(ca.orders(), size_t(k + 1));   // none before the point
            clock.advance_to(at);
            optional<crypto::x509::certificate> next;
            ASSERT_TRUE(eventually([&] {
                auto c = m.certificate("example.test");
                if (c && !(c->certificates()[0] == leaf)) {
                    next = c->certificates()[0];
                    return true;
                }
                return false;
            }));
            leaf = *next;
            kept = point;
            EXPECT_EQ(leaf.not_before().unix_seconds(), point - 60);
        }
        std::this_thread::sleep_for(quiet);
        EXPECT_EQ(ca.orders(), size_t(rounds + 1));   // one at each point
    }
}

// The edge of the window, on the side of the program's point: 6 days less
// 61 s puts the point at notBefore + 61 s, a second after the moment the
// certificate was kept (the CA backdating notBefore a minute): applied, the
// certificate renewed there, exactly once, the next one at its own point a
// second after it was kept. Passes on ec814c049 as well (the rule there
// applied it too)
TEST(AcmeManager, ARenewBeforeWhosePointFollowsTheKeptMomentRenewsThere) {
    renews_from_the_kept_moment(6 * 24 * hour - 61 * second, [](int64_t, int64_t na, int64_t) { return na - (6 * 24 * 3600 - 61); }, 2);
}

// The edge on the other side: 6 days less 60 s puts the point at the second
// the certificate was kept, not after it: not applied, the renewal at two
// thirds, once per certificate. Fails on ec814c049 (renewed at once and
// again at once) and under a >= in co_renew's `na - before > kept`
TEST(AcmeManager, ARenewBeforeWhosePointIsTheKeptMomentRenewsAtTwoThirds) {
    renews_from_the_kept_moment(6 * 24 * hour - 60 * second, [](int64_t nb, int64_t na, int64_t) { return nb + (na - nb) * 2 / 3; }, 2);
}

// A cached certificate whose renew_before point passed before the manager
// kept it (read at its first request) is renewed at two thirds of its
// lifetime, not at once: renew_before of 4 days on a certificate from w - 3
// days to w + 3 days puts the point at w - 1 day, two thirds at w + 1 day.
// The CA's certificate after it, kept at w + 1 day, has its own point after
// that (2 days less a minute on): none at once. Fails on ec814c049 (an order
// at once). The quiet span is a fixed 2 s here, an order with no validation
// taking tens of milliseconds
TEST(AcmeManager, ARenewBeforeOfACachedCertificatePastItsPointRenewsAtTwoThirds) {
    TempDir dir;
    async::manual_clock clock;
    clock.install();
    net::acme::test_server::options so;
    so.skip_validation = true;
    so.renewal_info = false;
    so.certificate_lifetime = 6 * 24 * hour;
    net::acme::test_server ca(so);
    auto mo = manager_options(ca);
    mo.cache = io::path::join(dir.path, "certs");
    mo.renew_before = 4 * 24 * hour;
    const time_point t0 = clock.now();
    const int64_t w = time::now().unix_seconds();
    auto cached = cached_certificate(mo.cache, "example.test", w - 3 * 86400, w + 3 * 86400);
    net::acme::manager m({"example.test"}, mo);
    Closing closing{m};
    auto id = m.certificate("example.test");
    ASSERT_TRUE(id.has_value()) << text(id.error().message());
    EXPECT_TRUE(id->certificates()[0] == cached);
    const auto quiet = std::chrono::seconds(2);
    std::this_thread::sleep_for(quiet);
    EXPECT_EQ(ca.orders(), 0u);   // not at once
    const time_point at = t0 + duration(86400 * second);
    clock.advance_to(at - millisecond);
    std::this_thread::sleep_for(quiet);
    EXPECT_EQ(ca.orders(), 0u);   // not before two thirds
    clock.advance_to(at);
    optional<crypto::x509::certificate> renewed;
    ASSERT_TRUE(eventually([&] {
        auto c = m.certificate("example.test");
        if (c && !(c->certificates()[0] == cached)) {
            renewed = c->certificates()[0];
            return true;
        }
        return false;
    }));
    EXPECT_EQ(renewed->not_before().unix_seconds(), w + 86400 - 60);
    std::this_thread::sleep_for(quiet);
    EXPECT_EQ(ca.orders(), 1u);   // exactly one: the new certificate's point is 2 days less a minute on
}

TEST(AcmeManager, ARenewBeforeOfAnHourUnchanged) {
    renews_at(hour, an_hour_before);
}

TEST(AcmeManager, ManyFirstHandshakesMakeOneOrder) {
    Site site;
    net::acme::test_server::options so;
    so.tls_port = site.port();
    net::acme::test_server ca(so);
    net::acme::manager m({"example.test"}, manager_options(ca));
    site.start(m);
    std::atomic<int> ok = 0;
    {
        async::wait_group wg;
        for (int i = 0; i < 16; ++i) {
            wg.add();
            net::tls::config c;
            c.server_name = "example.test";
            c.roots = ca.roots();
            c.handshake_timeout = std::chrono::seconds(30);
            async::go([](net::tls::config c, string where, async::wait_group wg, std::atomic<int>* ok) -> async::task<> {
                auto conn = co_await net::tls::async_connect(where, c);
                if (conn) {
                    ok->fetch_add(1);
                }
                wg.done();
            }(c, string("127.0.0.1:" + std::to_string(site.port())), wg, &ok));
        }
        wg.wait();
    }
    EXPECT_EQ(ok.load(), 16);
    EXPECT_EQ(ca.orders(), 1u);
    m.close();
}

namespace {
    // config::identity_for_timeout set where the config has it (DESIGN
    // 1244, round 1), so that the tests below also build on the code
    // before it, where they fail
    template<class C>
    bool set_identity_for_timeout(C& c, std::chrono::milliseconds d) {
        if constexpr (requires { c.identity_for_timeout = duration(d); }) {
            c.identity_for_timeout = duration(d);
            return true;
        }
        return false;
    }

    template<class C>
    optional<duration> identity_for_timeout_of(const C& c) {
        if constexpr (requires { c.identity_for_timeout; }) {
            return c.identity_for_timeout;
        }
        return nullopt;
    }
}

// The first handshake for a name waits for the name's order and is served
// its certificate, however long the order takes within the bound
// tls_config() sets (6 × the client's poll_timeout, DESIGN 1244 round 1):
// the config's handshake_timeout, 10 s by default, bounds the peer's bytes
// alone. Scaled down: handshake_timeout 100 ms, an order of over a second
// (the CA answers the finalize "processing" with a Retry-After of 1 s), so
// the order passes the handshake's timeout tenfold (before, the handshake
// failed at it, against the page's promise)
TEST(AcmeManager, AnOrderLongerThanTheHandshakeTimeoutIsServed) {
    Site site;
    net::acme::test_server::options so;
    so.tls_port = site.port();
    so.processing_time = std::chrono::milliseconds(300);
    net::acme::test_server ca(so);
    auto mo = manager_options(ca);
    net::acme::manager m({"example.test"}, mo);
    auto given = identity_for_timeout_of(m.tls_config());
    EXPECT_TRUE(given && *given == 6 * mo.client.poll_timeout) << "the bound of an order's handshake";
    EXPECT_TRUE(given && *given == duration(std::chrono::minutes(18)));
    site.start(m, [](net::tls::config& c) {
        c.handshake_timeout = std::chrono::milliseconds(100);
    });
    auto leaf = site.connect(ca, "example.test");
    ASSERT_TRUE(leaf.has_value()) << text(leaf.error().message());
    EXPECT_EQ(text(leaf->dns_names()[0]), "example.test");
    EXPECT_EQ(ca.orders(), 1u);
    m.close();
}

// The bound tls_config() sets: 3 × poll_timeout an order (three waits),
// one order a challenge type of options::challenges, so 3 ×, 6 × and 9 ×
// for one, two and three types (DESIGN 1244, round 1); an empty list
// counts one (a wildcard's dns-01); a poll_timeout of duration::max()
// gives duration::max(). Read from the config, nothing waited
TEST(AcmeManager, TheHandshakeBoundCountsTheChallengeTypes) {
    struct Case {
        vector<string> challenges;
        int times;
    };
    const Case cases[] = {
        {{string("http-01")}, 3},
        {{string("tls-alpn-01"), string("http-01")}, 6},
        {{string("tls-alpn-01"), string("http-01"), string("dns-01")}, 9},
        {{}, 3},
    };
    for (const Case& k : cases) {
        SCOPED_TRACE(testing::Message() << k.challenges.size() << " types");
        net::acme::manager::options o;
        o.directory_url = "https://127.0.0.1:9/directory";   // never asked: nothing is obtained
        o.accept_terms = true;
        o.challenges = k.challenges;
        o.client.poll_timeout = std::chrono::seconds(7);
        net::acme::manager m({"example.test"}, o);
        auto given = identity_for_timeout_of(m.tls_config());
        ASSERT_TRUE(given.has_value());
        EXPECT_EQ(*given, duration(std::chrono::seconds(7 * k.times)));
        m.close();
    }
    // the defaults: two types, 3 min each wait
    net::acme::manager d({"example.test"}, net::acme::manager::options{});
    auto given = identity_for_timeout_of(d.tls_config());
    ASSERT_TRUE(given.has_value());
    EXPECT_EQ(*given, duration(std::chrono::minutes(18)));
    d.close();
    // a poll_timeout of no limit: the product saturates, no limit either
    // (round 2), never wrapped into a short or negative bound
    net::acme::manager::options none;
    none.client.poll_timeout = duration::max();
    none.challenges = {string("tls-alpn-01"), string("http-01"), string("dns-01")};
    net::acme::manager u({"example.test"}, none);
    auto unbounded = identity_for_timeout_of(u.tls_config());
    ASSERT_TRUE(unbounded.has_value());
    EXPECT_EQ(*unbounded, duration::max());
    u.close();
}

// A handshake whose order passes identity_for_timeout fails, and the order
// goes on: it serves the next handshake, one order in all (the bound set
// here to 200 ms, below the order's second; the next ask joins the running
// order, m.certificate() waiting for its end)
TEST(AcmeManager, AHandshakePastTheBoundFailsAndTheOrderGoesOn) {
    Site site;
    net::acme::test_server::options so;
    so.tls_port = site.port();
    so.processing_time = std::chrono::milliseconds(300);
    net::acme::test_server ca(so);
    net::acme::manager m({"example.test"}, manager_options(ca));
    bool bounded = false;
    site.start(m, [&bounded](net::tls::config& c) {
        c.handshake_timeout = std::chrono::milliseconds(100);
        bounded = set_identity_for_timeout(c, std::chrono::milliseconds(200));
    });
    ASSERT_TRUE(bounded);
    auto first = site.connect(ca, "example.test");
    EXPECT_FALSE(first.has_value());
    auto id = m.certificate("example.test");
    ASSERT_TRUE(id.has_value()) << text(id.error().message());
    auto next = site.connect(ca, "example.test");
    ASSERT_TRUE(next.has_value()) << text(next.error().message());
    EXPECT_TRUE(*next == id->certificates()[0]);
    EXPECT_EQ(ca.orders(), 1u);
    m.close();
}

TEST(AcmeManager, TheHostPolicy) {
    Site site;
    net::acme::test_server::options so;
    so.tls_port = site.port();
    net::acme::test_server ca(so);
    auto mo = manager_options(ca);
    mo.host_policy = [](const string& host) {
        return host.as_string_view().ends_with(".allowed.test");
    };
    mo.default_name = "example.test";
    net::acme::manager m({"example.test"}, mo);
    site.start(m);
    auto refused = site.connect(ca, "other.test");
    ASSERT_FALSE(refused.has_value());
    EXPECT_EQ(net::tls::alert_of(refused.error()), net::tls::alert::internal_error);
    auto direct = m.certificate("other.test");
    ASSERT_FALSE(direct.has_value());
    EXPECT_EQ(direct.error().code(), net::acme::errc::host_not_allowed);
    auto allowed = site.connect(ca, "x.allowed.test");
    ASSERT_TRUE(allowed.has_value()) << text(allowed.error().message());
    EXPECT_EQ(ca.orders(), 1u);
    // a hello without SNI: default_name's certificate
    net::tls::config by_address;
    by_address.server_name = "127.0.0.1";
    by_address.insecure_skip_verify = true;
    auto c = net::tls::connect(string("127.0.0.1:" + std::to_string(site.port())), by_address);
    ASSERT_TRUE(c.has_value()) << text(c.error().message());
    EXPECT_EQ(text(net::tls::state_of(*c)->peer_certificates[0].dns_names()[0]), "example.test");
    // a manager with neither names nor policy refuses everything
    net::acme::manager empty(manager_options(ca));
    auto e = empty.certificate("example.test");
    ASSERT_FALSE(e.has_value());
    EXPECT_EQ(e.error().code(), net::acme::errc::host_not_allowed);
    m.close();
}

TEST(AcmeManager, AFailureIsKeptForItsBackoff) {
    Site site;
    net::acme::test_server::options so;
    so.tls_port = site.port();
    net::acme::test_server ca(so);
    net::acme::manager m({"example.test"}, manager_options(ca));
    site.start(m);
    ca.fail_next(net::acme::errc::server_internal, 1, "new-order");
    auto first = m.certificate("example.test");
    ASSERT_FALSE(first.has_value());
    EXPECT_EQ(first.error().code(), net::acme::errc::server_internal);
    // within the backoff: the same error, no request
    auto second = m.certificate("example.test");
    ASSERT_FALSE(second.has_value());
    EXPECT_EQ(second.error().code(), net::acme::errc::server_internal);
    EXPECT_EQ(ca.orders(), 0u);
    m.close();
}

TEST(AcmeManager, TheTermsAndClose) {
    net::acme::test_server::options so;
    so.terms_of_service = "https://ca.test/terms";
    so.skip_validation = true;
    net::acme::test_server ca(so);
    auto mo = manager_options(ca);
    mo.accept_terms = false;
    net::acme::manager m({"example.test"}, mo);
    auto refused = m.certificate("example.test");
    ASSERT_FALSE(refused.has_value());
    EXPECT_EQ(refused.error().code(), net::acme::errc::malformed);
    mo.accept_terms = true;
    net::acme::manager ok({"example.test", "two.test"}, mo);
    auto id = ok.certificate("example.test");
    ASSERT_TRUE(id.has_value()) << text(id.error().message());
    ok.close();
    // after close: what is held is served, nothing new is obtained
    auto held = ok.certificate("example.test");
    ASSERT_TRUE(held.has_value());
    auto none = ok.certificate("two.test");
    ASSERT_FALSE(none.has_value());
    EXPECT_EQ(none.error().code(), io::errc::closed);
}

TEST(AcmeManager, EveryKindOfCertificateKey) {
    net::acme::test_server::options so;
    so.skip_validation = true;
    net::acme::test_server ca(so);
    for (auto k : {net::acme::key_algorithm::es256, net::acme::key_algorithm::es384, net::acme::key_algorithm::eddsa, net::acme::key_algorithm::rs256}) {
        auto mo = manager_options(ca);
        mo.certificate_key = k;
        mo.key = net::acme::account_key(net::acme::key_algorithm::es384);
        net::acme::manager m({"example.test"}, mo);
        auto id = m.certificate("example.test");
        ASSERT_TRUE(id.has_value()) << text(id.error().message());
        auto kind = id->certificates()[0].public_key().kind();
        EXPECT_EQ(kind, k == net::acme::key_algorithm::es256 ? crypto::x509::key_kind::p256
                      : k == net::acme::key_algorithm::es384 ? crypto::x509::key_kind::p384
                      : k == net::acme::key_algorithm::eddsa ? crypto::x509::key_kind::ed25519
                                                             : crypto::x509::key_kind::rsa);
        m.close();
    }
}

// The audit's finding net-mail-cloud 13 (DESIGN 540): a cached certificate
// past two thirds of its life but not expired is served while the CA
// refuses orders, its renewal left to the background (it was obtained
// again in the handshake's path, and every handshake failed while the CA
// was down). The file of a certificate of 90 days, a day before its end,
// is written by the test, so nothing waits for its age
TEST(AcmeManager, ACachedCertificateServedWhileTheCaRefuses) {
    TempDir dir;
    net::acme::test_server::options so;
    so.skip_validation = true;
    so.renewal_info = false;
    net::acme::test_server ca(so);
    auto mo = manager_options(ca);
    mo.cache = io::path::join(dir.path, "certs");
    const int64_t now = time::now().unix_seconds();
    auto cached = cached_certificate(mo.cache, "example.test", now - 89 * 86400, now + 86400);
    ca.fail_next(net::acme::errc::server_internal, 1000, "new-order");
    net::acme::manager again({"example.test"}, mo);
    auto id = again.certificate("example.test");
    ASSERT_TRUE(id.has_value()) << text(id.error().message());
    EXPECT_TRUE(id->certificates()[0] == cached);
    again.close();
}

// Review 2 of net-mail-cloud 13: a cached certificate not valid yet (its
// notBefore ahead of the clock) is not served: it is obtained again, as an
// expired one is
TEST(AcmeManager, ACachedCertificateNotYetValidIsObtainedAgain) {
    TempDir dir;
    net::acme::test_server::options so;
    so.skip_validation = true;
    so.renewal_info = false;
    net::acme::test_server ca(so);
    auto mo = manager_options(ca);
    mo.cache = io::path::join(dir.path, "certs");
    const int64_t now = time::now().unix_seconds();
    auto future = cached_certificate(mo.cache, "example.test", now + 86400, now + 30 * 86400);
    net::acme::manager m({"example.test"}, mo);
    auto id = m.certificate("example.test");
    ASSERT_TRUE(id.has_value()) << text(id.error().message());
    const auto& leaf = id->certificates()[0];
    EXPECT_FALSE(leaf == future);
    EXPECT_LE(leaf.not_before().unix_seconds(), time::now().unix_seconds());
    EXPECT_EQ(ca.orders(), 1u);
    m.close();
}

// The clocks' allowance (detail::CacheClockSkew, 5 minutes): a cached
// certificate whose notBefore is 2 minutes ahead (a CA's clock ahead of ours,
// a restart right after its issuance) is served without an order; one 10
// minutes ahead is past the allowance and ordered again
TEST(AcmeManager, ACachedCertificateWithinTheClockSkewIsServed) {
    net::acme::test_server::options so;
    so.skip_validation = true;
    so.renewal_info = false;
    net::acme::test_server ca(so);
    EXPECT_EQ(net::acme::detail::CacheClockSkew, 5 * 60);
    {
        TempDir dir;
        auto mo = manager_options(ca);
        mo.cache = io::path::join(dir.path, "certs");
        const int64_t now = time::now().unix_seconds();
        auto ahead = cached_certificate(mo.cache, "example.test", now + 2 * 60, now + 30 * 86400);
        net::acme::manager m({"example.test"}, mo);
        auto id = m.certificate("example.test");
        ASSERT_TRUE(id.has_value()) << text(id.error().message());
        EXPECT_TRUE(id->certificates()[0] == ahead);
        EXPECT_EQ(ca.orders(), 0u);
        m.close();
    }
    {
        TempDir dir;
        auto mo = manager_options(ca);
        mo.cache = io::path::join(dir.path, "certs");
        const int64_t now = time::now().unix_seconds();
        auto past = cached_certificate(mo.cache, "example.test", now + 10 * 60, now + 30 * 86400);
        net::acme::manager m({"example.test"}, mo);
        auto id = m.certificate("example.test");
        ASSERT_TRUE(id.has_value()) << text(id.error().message());
        EXPECT_FALSE(id->certificates()[0] == past);
        EXPECT_EQ(ca.orders(), 1u);
        m.close();
    }
}

// The final review of P12, item 11: the cache's files (a certificate's key and
// chain, the account's key) were written through "<path>.tmp" by a plain
// write, which follows a link planted at that known name, and renamed: the
// private key went where the link pointed. Now io's atomic write: a
// temporary of its own made exclusively beside the file, no link followed;
// the file 0600, the planted links and their targets untouched
TEST(AcmeManager, TheCacheFollowsNoPlantedLink) {
    TempDir dir;
    net::acme::test_server::options so;
    so.skip_validation = true;
    net::acme::test_server ca(so);
    auto mo = manager_options(ca);
    mo.cache = io::path::join(dir.path, "certs");
    ASSERT_TRUE(io::mkdir_all(mo.cache, io::permissions(0700)));
    const std::string victim = text(io::path::join(dir.path, "victim"));
    {
        std::ofstream(victim) << "untouched";
    }
    std::vector<std::string> planted;
    for (const char* f : {"example.test.tmp", "acme_account+key.tmp"}) {
        planted.push_back(text(io::path::join(mo.cache, f)));
        ASSERT_EQ(::symlink(victim.c_str(), planted.back().c_str()), 0) << planted.back();
    }
    net::acme::manager m({"example.test"}, mo);
    auto id = m.certificate("example.test");
    ASSERT_TRUE(id.has_value()) << text(id.error().message());
    m.close();
    std::stringstream content;
    content << std::ifstream(victim).rdbuf();
    EXPECT_EQ(content.str(), "untouched");
    for (auto& p : planted) {
        struct stat l;
        ASSERT_EQ(::lstat(p.c_str(), &l), 0) << p;
        EXPECT_TRUE(S_ISLNK(l.st_mode)) << p;
    }
    for (const char* f : {"example.test", "acme_account+key"}) {
        struct stat st;
        std::string path = text(io::path::join(mo.cache, f));
        ASSERT_EQ(::lstat(path.c_str(), &st), 0) << path;
        EXPECT_TRUE(S_ISREG(st.st_mode)) << path;
        EXPECT_EQ(st.st_mode & 0777, 0600u) << path;
    }
}
