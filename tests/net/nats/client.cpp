//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::nats's client against the test server (server.h), and its protocol
// pieces on their own: subjects, the header block, nkeys.
#include <sgcl/encoding/base64.h>
#include <tests/types.h>
#include <tests/net/nats/server.h>
#include <src/net/nats/client_state.h>   // NatsState::requests and NatsRequest::deadline (DESIGN 1427)

#include <arpa/inet.h>
#include <netinet/in.h>
#include <random>
#include <set>
#include <sys/socket.h>
#include <unistd.h>

using namespace nats_test;

namespace {
    // A user's nkey seed made of 32 bytes, as `nk -gen user` writes one
    std::string seed_text(uint8_t fill) {
        uint8_t raw[36];
        raw[0] = nd::NkeySeedPrefix | (nd::NkeyUserPrefix >> 5);
        raw[1] = uint8_t((nd::NkeyUserPrefix & 31) << 3);
        for (int i = 0; i < 32; ++i) {
            raw[2 + i] = uint8_t(fill + i);
        }
        uint16_t crc = nd::nats_crc16(raw, 34);
        raw[34] = uint8_t(crc);
        raw[35] = uint8_t(crc >> 8);
        return str(nd::NkeyBase32.encode(span<const byte>(reinterpret_cast<const byte*>(raw), 36)));
    }
}

TEST(NatsProtocol, SubjectsHeadersNkeys) {
    EXPECT_TRUE(nd::nats_subject_valid("orders.new", false));
    EXPECT_FALSE(nd::nats_subject_valid("orders.*", false));
    EXPECT_TRUE(nd::nats_subject_valid("orders.*", true));
    EXPECT_TRUE(nd::nats_subject_valid("orders.>", true));
    EXPECT_FALSE(nd::nats_subject_valid("orders.>.x", true));
    EXPECT_FALSE(nd::nats_subject_valid("orders..new", true));
    EXPECT_FALSE(nd::nats_subject_valid("a b", true));
    EXPECT_FALSE(nd::nats_subject_valid("", true));
    EXPECT_FALSE(nd::nats_subject_valid("a.b*", true));
    EXPECT_TRUE(nd::nats_match("a.*.c", "a.b.c"));
    EXPECT_FALSE(nd::nats_match("a.*.c", "a.b.c.d"));
    EXPECT_TRUE(nd::nats_match("a.>", "a.b.c.d"));
    EXPECT_FALSE(nd::nats_match("a.>", "a"));
    EXPECT_TRUE(nd::nats_match(">", "a"));
    EXPECT_FALSE(nd::nats_match("a.b", "a.b.c"));
    // the header block, both ways
    nats::message m;
    m.subject = "s";
    m.headers = {{"Content-Type", "text/plain"}, {"X-Id", "1"}, {"X-Id", "2"}};
    std::string out;
    nd::nats_write_pub(out, m);
    EXPECT_EQ(out, "HPUB s 56 56\r\nNATS/1.0\r\nContent-Type: text/plain\r\nX-Id: 1\r\nX-Id: 2\r\n\r\n\r\n");
    nats::message back;
    ASSERT_TRUE(nd::nats_read_headers("NATS/1.0\r\nContent-Type: text/plain\r\nX-Id: 1\r\nX-Id: 2\r\n\r\n", back));
    EXPECT_TRUE(back.headers == m.headers);
    EXPECT_EQ(str(back.header("x-id")), "1");
    nats::message status;
    ASSERT_TRUE(nd::nats_read_headers("NATS/1.0 503 No Responders\r\n\r\n", status));
    EXPECT_EQ(status.status, 503);
    EXPECT_EQ(str(status.description), "No Responders");
    EXPECT_FALSE(nd::nats_read_headers("HTTP/1.1\r\n\r\n", status));
    EXPECT_FALSE(nd::nats_read_headers("NATS/1.0\r\nbad line\r\n\r\n", status));
    // nkeys: a seed read back, its public key a 'U', the CRC checked
    std::string seed = seed_text(7);
    EXPECT_EQ(seed.substr(0, 2), "SU");
    uint8_t kind = 0;
    auto raw = nd::nats_seed(seed, kind);   // a crypto::secret<32>: the seed zeroes itself
    ASSERT_TRUE(raw);
    EXPECT_EQ(kind, nd::NkeyUserPrefix);
    EXPECT_EQ(uint8_t(raw->bytes()[0]), 7);
    std::string broken = seed;
    broken[10] = broken[10] == 'A' ? 'B' : 'A';
    EXPECT_FALSE(nd::nats_seed(broken, kind));
    EXPECT_FALSE(nd::nats_seed(seed + "AAAAAAAAAA", kind));   // past 64 characters: no seed, and no decoding of it
    sgcl::string pub, sig;
    ASSERT_TRUE(nd::nats_sign_nonce(seed, "nonce", pub, sig));
    EXPECT_EQ(str(pub)[0], 'U');
    EXPECT_EQ(pub.size(), 56u);
    EXPECT_EQ(sig.size(), 86u);   // 64 bytes in base64url without padding
}

// A protocol line's words found by a search for the next separator (a
// short line) or by one mask of its separators (64 bytes and more),
// against the split by hand: random lines of words and runs of SP and HTAB
// of every length, the limit of words met and passed
TEST(NatsProtocol, WordsOfALine) {
    std::mt19937 rng(20261014);
    for (int round = 0; round < 5000; ++round) {
        std::string line;
        std::vector<std::string> words;
        for (size_t k = rng() % 9; k > 0; --k) {
            for (size_t g = rng() % 3 + (words.empty() ? 0 : 1); g > 0; --g) {   // a word after another: one at least
                line += rng() % 2 ? ' ' : '\t';
            }
            std::string w(1 + rng() % (rng() % 4 ? 12 : 70), 'a');
            for (char& c : w) {
                c = char('a' + rng() % 26);
            }
            line += w;
            words.push_back(w);
        }
        for (size_t g = rng() % 3; g > 0; --g) {
            line += ' ';
        }
        for (size_t max : {size_t(0), size_t(3), size_t(6), size_t(8)}) {
            std::string_view out[8];
            const size_t n = nd::nats_words(line, out, max);
            if (words.size() > max) {
                EXPECT_EQ(n, max + 1) << line;
                continue;
            }
            ASSERT_EQ(n, words.size()) << line;
            for (size_t i = 0; i < n; ++i) {
                EXPECT_EQ(out[i], words[i]) << line;
            }
        }
    }
}

TEST(NatsClient, PublishSubscribe) {
    Server s;
    auto nc = nats::client::connect(s.url());
    ASSERT_TRUE(nc) << str(nc.error().message());
    EXPECT_EQ(str(nc->server_id()), "NTEST");
    EXPECT_EQ(nc->max_payload(), size_t(1) << 20);
    auto all = nc->subscribe("orders.>").value();
    auto one = nc->subscribe("orders.*.paid").value();
    ASSERT_TRUE(nc->flush());
    ASSERT_TRUE(nc->publish("orders.42.paid", "{\"id\":42}"));
    ASSERT_TRUE(nc->publish("orders.43.new", "{\"id\":43}"));
    ASSERT_TRUE(nc->publish("other", "x"));
    auto a1 = all.receive().value();
    EXPECT_EQ(str(a1.subject), "orders.42.paid");
    EXPECT_EQ(str(a1.text()), "{\"id\":42}");
    EXPECT_EQ(str(all.receive()->subject), "orders.43.new");
    auto o1 = one.receive().value();
    EXPECT_EQ(str(o1.subject), "orders.42.paid");
    ASSERT_TRUE(nc->flush());
    EXPECT_FALSE(one.try_receive());
    // headers, a reply subject, an empty payload, binary data
    nats::message m;
    m.subject = "orders.1.paid";
    m.reply = "answers";
    m.data = sgcl::string(std::string("\0\r\n\xff", 4));
    m.headers = {{"Trace-Id", "abc"}};
    ASSERT_TRUE(nc->publish(m));
    auto h = one.receive().value();
    EXPECT_EQ(str(h.reply), "answers");
    EXPECT_EQ(h.data.size(), 4u);
    EXPECT_EQ(str(h.header("trace-id")), "abc");
    ASSERT_TRUE(nc->publish("orders.2.paid", ""));
    EXPECT_EQ(one.receive()->data.size(), 0u);
    // refusals of the client's own
    EXPECT_EQ(nc->publish("orders.*", "x").error().code(), nats::errc::invalid_subject);
    EXPECT_EQ(nc->publish("a b", "x").error().code(), nats::errc::invalid_subject);
    EXPECT_EQ(nc->subscribe("a..b").error().code(), nats::errc::invalid_subject);
    EXPECT_EQ(nc->publish("big", sgcl::string(std::string((1 << 20) + 1, 'x'))).error().code(), nats::errc::max_payload);
    // unsubscribe: at once (what came before stays receivable), and after a count of the
    // subscription's messages, as the server counts them
    ASSERT_TRUE(all.unsubscribe());
    EXPECT_EQ(str(all.receive()->subject), "orders.1.paid");
    EXPECT_EQ(str(all.receive()->subject), "orders.2.paid");
    EXPECT_FALSE(all.receive());
    EXPECT_FALSE(all.unsubscribe());
    ASSERT_TRUE(one.unsubscribe());
    one = nc->subscribe("orders.*.paid").value();
    ASSERT_TRUE(one.unsubscribe(2));
    for (int i = 0; i < 3; ++i) {
        ASSERT_TRUE(nc->publish("orders.9.paid", sgcl::string(std::to_string(i))));
    }
    EXPECT_EQ(str(one.receive()->text()), "0");
    EXPECT_EQ(str(one.receive()->text()), "1");
    EXPECT_FALSE(one.receive());
    ASSERT_TRUE(nc->flush());
    EXPECT_EQ(s.subscriptions(), 0u);
    nc->close();
    EXPECT_FALSE(nc->publish("x", "y"));
}

TEST(NatsClient, QueueGroupsAndRequests) {
    Server s;
    auto nc = nats::client::connect(s.url()).value();
    auto w1 = nc.subscribe("jobs", "workers").value();
    auto w2 = nc.subscribe("jobs", "workers").value();
    ASSERT_TRUE(nc.flush());
    for (int i = 0; i < 10; ++i) {
        ASSERT_TRUE(nc.publish("jobs", sgcl::string(std::to_string(i))));
    }
    ASSERT_TRUE(nc.flush());
    int n1 = 0, n2 = 0;
    while (w1.try_receive()) {
        ++n1;
    }
    while (w2.try_receive()) {
        ++n2;
    }
    EXPECT_EQ(n1 + n2, 10);   // each message to one member
    EXPECT_GT(n1, 0);
    EXPECT_GT(n2, 0);
    // request and reply: a responder on its own connection
    auto rc = nats::client::connect(s.url()).value();
    auto service = rc.subscribe("time.now").value();
    ASSERT_TRUE(rc.flush());
    auto responder = async::spawn([](nats::client rc, nats::subscription service) -> async::task<int> {
        int n = 0;
        for (;;) {
            auto m = co_await service.async_receive();
            if (!m) {
                co_return n;
            }
            ++n;
            (void)co_await rc.async_respond(*m, sgcl::string("re: " + str(m->text())));
        }
    }(rc, service));
    // the requests' waits nets (RULES, tests under load), not the
    // default 2 s a loaded machine's 50 at once could pass
    auto r = nc.request("time.now", "ping", std::chrono::seconds(30)).value();
    EXPECT_EQ(str(r.text()), "re: ping");
    // many at once over the one inbox
    vector<async::task<bool>> all;
    for (int i = 0; i < 50; ++i) {
        all.push_back(async::spawn([](nats::client nc, int i) -> async::task<bool> {
            auto r = co_await nc.async_request(sgcl::string("time.now"), sgcl::string(std::to_string(i)), std::chrono::seconds(30));
            co_return r && str(r->text()) == "re: " + std::to_string(i);
        }(nc, i)));
    }
    for (auto& t : all) {
        EXPECT_TRUE(t.wait());
    }
    // no one listening: no responders at once, not a timeout (the code tells
    // them apart; the timeout is past the hang net, which is no measure,
    // RULES, tests under load)
    auto start = sgcl::clock::now();
    auto none = nc.request("nobody.home", "x", std::chrono::seconds(60));
    ASSERT_FALSE(none);
    EXPECT_EQ(none.error().code(), nats::errc::no_responders);
    EXPECT_LT(sgcl::clock::now() - start, std::chrono::seconds(30));
    // a responder that never answers: the timeout
    auto mute = rc.subscribe("mute").value();
    ASSERT_TRUE(rc.flush());
    auto late = nc.request("mute", "x", std::chrono::milliseconds(200));
    ASSERT_FALSE(late);
    EXPECT_TRUE(late.error().is_timeout());
    EXPECT_FALSE(nc.respond(nats::message("s", "d"), "x"));   // no reply subject
    // drain: what came before stays receivable, then the end
    ASSERT_TRUE(rc.drain());
    EXPECT_EQ(responder.wait(), 51);
    EXPECT_FALSE(rc.publish("x", "y"));
}

TEST(NatsClient, Authentication) {
    {
        Server s;
        s.user = "alice";
        s.password = "s3cret";
        EXPECT_TRUE(nats::client::connect(s.url("alice:s3cret@")));
        auto bad = nats::client::connect(s.url("alice:wrong@"));
        ASSERT_FALSE(bad);
        EXPECT_EQ(bad.error().code(), nats::errc::authorization_violation);
        nats::client::options o;
        o.user = "alice";
        o.password = "s3cret";
        o.name = "tester";
        EXPECT_TRUE(nats::client::connect(s.url(), o));
        std::lock_guard g(s.mu);
        EXPECT_NE(s.last_connect.find("\"name\":\"tester\""), std::string::npos);
    }
    {
        Server s;
        s.token = "t0ken";
        EXPECT_TRUE(nats::client::connect(s.url("t0ken@")));
        EXPECT_FALSE(nats::client::connect(s.url()));
    }
    {
        Server s;
        std::string seed = seed_text(42);
        sgcl::string pub, sig;
        ASSERT_TRUE(nd::nats_sign_nonce(seed, "x", pub, sig));
        s.nkey = str(pub);
        nats::client::options o;
        o.nkey_seed = crypto::secret_text(std::string_view(seed));
        EXPECT_TRUE(nats::client::connect(s.url(), o));
        o.nkey_seed = crypto::secret_text(std::string_view(seed_text(43)));   // another key
        auto other = nats::client::connect(s.url(), o);
        ASSERT_FALSE(other);
        EXPECT_EQ(other.error().code(), nats::errc::authorization_violation);
        o.nkey_seed = "SUBROKEN";
        EXPECT_FALSE(nats::client::connect(s.url(), o));
    }
}

TEST(NatsClient, ServerErrorsAndLiveness) {
    Server s;
    s.deny_subscribe = "secret.stuff";
    auto nc = nats::client::connect(s.url()).value();
    auto denied = nc.subscribe("secret.stuff").value();
    auto r = denied.receive();
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), nats::errc::permissions_violation);
    EXPECT_TRUE(nc.flush());   // the connection goes on
    // a payload past the server's limit, which the client did not know: the server ends the connection
    s.max_payload = 1 << 20;
    // a server that stops answering PINGs: stale after max_pings_out
    nats::client::options o;
    o.ping_interval = std::chrono::milliseconds(100);
    o.max_pings_out = 2;
    auto live = nats::client::connect(s.url(), o).value();
    auto sub = live.subscribe("x").value();
    std::this_thread::sleep_for(std::chrono::milliseconds(400));
    EXPECT_TRUE(live.flush());   // the PINGs answered: alive
    s.silent = true;
    auto end = sub.receive();   // the subscription ends with the connection
    ASSERT_FALSE(end);
    EXPECT_NE(str(end.error().path()).find("stale"), std::string::npos);
    // not a NATS server
    auto l = net::tcp::listen("127.0.0.1:0").value();
    auto other = async::spawn([](net::listener l) -> async::task<> {
        auto c = co_await l.async_accept();
        if (c) {
            std::string hello = "SSH-2.0-OpenSSH_9.0\r\n";
            (void)co_await c->async_write(hello);
            co_await async::sleep_until(sgcl::clock::now() + std::chrono::milliseconds(100));
            (void)c->close();
        }
    }(l));
    auto bad = nats::client::connect(l.local_endpoint().to_string());
    ASSERT_FALSE(bad);
    EXPECT_EQ(bad.error().code(), nats::errc::malformed);
    other.wait();
    EXPECT_EQ(nats::client::connect("http://127.0.0.1:1").error().code(), net::errc::unsupported_scheme);
    EXPECT_FALSE(nats::client::connect("127.0.0.1:1"));
    nats::client none;
    EXPECT_FALSE(none);
}

TEST(NatsClient, SlowConsumerAndManyPublishers) {
    Server s;
    nats::client::options o;
    o.queue = 10;
    auto nc = nats::client::connect(s.url(), o).value();
    auto sub = nc.subscribe("flood").value();
    ASSERT_TRUE(nc.flush());
    for (int i = 0; i < 100; ++i) {
        ASSERT_TRUE(nc.publish("flood", "x"));
    }
    ASSERT_TRUE(nc.flush());
    EXPECT_EQ(sub.dropped(), 90u);   // past the queue of 10, dropped as NATS's clients drop
    int kept = 0;
    while (sub.try_receive()) {
        ++kept;
    }
    EXPECT_EQ(kept, 10);
    // publishers in many tasks, one subscriber: every message whole
    auto many = nats::client::connect(s.url()).value();
    auto in = many.subscribe("m.*").value();
    ASSERT_TRUE(many.flush());
    vector<async::task<bool>> pubs;
    for (int p = 0; p < 8; ++p) {
        pubs.push_back(async::spawn([](nats::client c, int p) -> async::task<bool> {
            for (int i = 0; i < 500; ++i) {
                if (!co_await c.async_publish(sgcl::string("m." + std::to_string(p)), sgcl::string(std::string(100, char('a' + p))))) {
                    co_return false;
                }
            }
            co_return true;
        }(many, p)));
    }
    for (auto& p : pubs) {
        EXPECT_TRUE(p.wait());
    }
    ASSERT_TRUE(many.flush());
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    int got = 0;
    bool whole = true;
    while (auto m = in.try_receive()) {
        ++got;
        char c = str(m->subject).back() - '0' + 'a';
        whole &= m->data.size() == 100 && str(m->text()) == std::string(100, c);
    }
    EXPECT_EQ(got, 4000);
    EXPECT_TRUE(whole);
}

// TLS set up in the options is TLS the client requires (Go's nats.Secure()):
// a cleartext INFO without tls_required or tls_available, which a man in the
// middle can write, ends the connect before CONNECT, so that no credential
// goes out in clear (net-msg 15)
TEST(NatsClient, TlsSetUpIsTlsRequired) {
    Server s;
    s.user = "alice";
    s.password = "s3cret";
    nats::client::options o;
    o.user = "alice";
    o.password = "s3cret";
    o.tls.server_name = "localhost";
    auto c = nats::client::connect(s.url(), o);
    ASSERT_FALSE(c);
    EXPECT_EQ(c.error().code(), nats::errc::server_error);
    {
        std::lock_guard g(s.mu);
        EXPECT_TRUE(s.last_connect.empty());   // no CONNECT, no password, written
    }
    // without TLS in the options the same server is taken in clear, as before
    nats::client::options plain;
    plain.user = "alice";
    plain.password = "s3cret";
    EXPECT_TRUE(nats::client::connect(s.url(), plain));
    std::lock_guard g(s.mu);
    EXPECT_NE(s.last_connect.find("\"tls_required\":false"), std::string::npos);
}

// Any field of options::tls other than a default config's is TLS set up:
// a program that only narrows the ciphers or the groups, changes the
// handshake's timeout or keeps a key log expects TLS as much as one that
// gives roots (the fixed list of fields checked before missed these)
TEST(NatsClient, AnyTlsFieldSetUpIsTlsRequired) {
    Server s;
    for (int k = 0; k < 6; ++k) {
        nats::client::options o;
        o.user = "alice";
        o.password = "s3cret";
        switch (k) {
            case 0: o.tls.ciphers = {net::tls::cipher::aes_128_gcm_sha256}; break;
            case 1: o.tls.groups = {net::tls::group::x25519}; break;
            case 2: o.tls.handshake_timeout = std::chrono::seconds(3); break;
            case 3: o.tls.session_tickets = false; break;
            case 4: o.tls.fetch_crls = false; break;
            default: o.tls.max_version = net::tls::version::tls12; break;
        }
        auto c = nats::client::connect(s.url(), o);
        ASSERT_FALSE(c) << k;
        EXPECT_EQ(c.error().code(), nats::errc::server_error) << k;
    }
    std::lock_guard g(s.mu);
    EXPECT_TRUE(s.last_connect.empty());   // no CONNECT written by any of them
}

// max_payload covers HPUB's header block and data together, checked before
// anything is written: a message whose data alone fits but whose headers
// take it past the limit is refused by the client, and the connection goes
// on (the server would answer -ERR and close it) (net-msg 29)
TEST(NatsClient, MaxPayloadCoversTheHeaders) {
    Server s;
    s.max_payload = 1024;
    auto nc = nats::client::connect(s.url()).value();
    EXPECT_EQ(nc.max_payload(), 1024u);
    auto sub = nc.subscribe("h.>").value();
    ASSERT_TRUE(nc.flush());
    nats::message m;
    m.subject = "h.big";
    m.data = sgcl::string(std::string(600, 'd'));
    m.headers = {{"Trace", sgcl::string(std::string(600, 't'))}};
    auto r = nc.publish(m);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), nats::errc::max_payload);
    auto q = nc.request(m, std::chrono::milliseconds(500));
    ASSERT_FALSE(q);
    EXPECT_EQ(q.error().code(), nats::errc::max_payload);
    // the boundary: header block and data of exactly max_payload are taken
    nats::message fits;
    fits.subject = "h.fits";
    fits.headers = {{"Trace", "x"}};
    std::string block = "NATS/1.0\r\nTrace: x\r\n\r\n";
    fits.data = sgcl::string(std::string(1024 - block.size(), 'd'));
    ASSERT_TRUE(nc.publish(fits));
    ASSERT_TRUE(nc.flush());   // the connection lives
    auto got = sub.receive();
    ASSERT_TRUE(got);
    EXPECT_EQ(str(got->subject), "h.fits");
    EXPECT_EQ(got->data.size(), 1024 - block.size());
    fits.data = sgcl::string(std::string(1024 - block.size() + 1, 'd'));
    EXPECT_EQ(error_of(nc.publish(fits)).code(), nats::errc::max_payload);
    EXPECT_TRUE(nc.flush());
}

// request() checks a message as publish() does, before the request is
// registered: a header with CR or LF is malformed (it would have written
// lines of the program's choosing), and a request refused first leaves the
// inbox's subscription to the next one (it was counted as sent and never
// written: every later request timed out)
TEST(NatsClient, RequestsCheckedBeforeTheyAreSent) {
    Server s;
    auto nc = nats::client::connect(s.url()).value();
    auto bad = nc.request("a b", "x", std::chrono::milliseconds(500));
    ASSERT_FALSE(bad);
    EXPECT_EQ(bad.error().code(), nats::errc::invalid_subject);
    nats::message injected("svc.echo", "x");
    injected.headers = {{"Trace", "a\r\nPUB evil 1\r\nx"}};
    auto inj = nc.request(injected, std::chrono::milliseconds(500));
    ASSERT_FALSE(inj);
    EXPECT_EQ(inj.error().code(), nats::errc::malformed);
    nats::message colon("svc.echo", "x");
    colon.headers = {{"Bad:Name", "v"}};
    EXPECT_EQ(error_of(nc.request(colon, std::chrono::milliseconds(500))).code(), nats::errc::malformed);
    // the first request that is sent subscribes the inbox: the reply comes
    auto rc = nats::client::connect(s.url()).value();
    auto service = rc.subscribe("svc.echo").value();
    ASSERT_TRUE(rc.flush());
    auto responder = async::spawn([](nats::client rc, nats::subscription service) -> async::task<bool> {
        auto m = co_await service.async_receive();
        if (!m) {
            co_return false;
        }
        co_return bool(co_await rc.async_respond(*m, sgcl::string("re: " + str(m->text()))));
    }(rc, service));
    auto r = nc.request("svc.echo", "ping", std::chrono::seconds(30));   // a net (RULES, tests under load), not a measure
    ASSERT_TRUE(r) << str(r.error().message());
    EXPECT_EQ(str(r->text()), "re: ping");
    EXPECT_TRUE(responder.wait());
    EXPECT_EQ(s.published.load(), 2);   // the request and its reply; nothing of the refused ones
}

// A server that takes no headers: a request with headers is refused as a
// publication with them is, nothing sent
TEST(NatsClient, RequestHeadersToAServerWithoutThem) {
    Server s;
    s.headers = false;
    auto nc = nats::client::connect(s.url()).value();
    nats::message m("svc", "x");
    m.headers = {{"Trace", "1"}};
    auto r = nc.request(m, std::chrono::milliseconds(500));
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), nats::errc::server_error);
    EXPECT_EQ(error_of(nc.publish(m)).code(), nats::errc::server_error);
    EXPECT_TRUE(nc.flush());
}

// Many first requests at once: the inbox's SUB goes before every request's
// PUB (a PUB written before it had its reply dropped by the server, and
// timed out)
TEST(NatsClient, ManyFirstRequestsAtOnce) {
    Server s;
    auto rc = nats::client::connect(s.url()).value();
    auto service = rc.subscribe("svc.many").value();
    ASSERT_TRUE(rc.flush());
    auto responder = async::spawn([](nats::client rc, nats::subscription service) -> async::task<int> {
        int n = 0;
        while (auto m = co_await service.async_receive()) {
            ++n;
            (void)co_await rc.async_respond(*m, sgcl::string("re: " + str(m->text())));
        }
        co_return n;
    }(rc, service));
    for (int round = 0; round < 5; ++round) {
        auto nc = nats::client::connect(s.url()).value();   // a fresh client: its inbox not subscribed yet
        vector<async::task<bool>> all;
        for (int i = 0; i < 20; ++i) {
            all.push_back(async::spawn([](nats::client nc, int i) -> async::task<bool> {
                // a net (RULES, tests under load), not a measure: a reply
                // the server dropped (the defect) still ends in a timeout
                auto r = co_await nc.async_request(sgcl::string("svc.many"), sgcl::string(std::to_string(i)), std::chrono::seconds(30));
                co_return r && str(r->text()) == "re: " + std::to_string(i);
            }(nc, i)));
        }
        for (auto& t : all) {
            EXPECT_TRUE(t.wait()) << round;
        }
        nc.close();
    }
    ASSERT_TRUE(rc.drain());
    EXPECT_EQ(responder.wait(), 100);
}

// options::password, token and nkey_seed are crypto::secret_text (DESIGN
// 770): a literal as before, a string by name, the URL's percent-decoded;
// the CONNECT line carries them as JSON strings the server reads back —
// a quote, a backslash, a tab, a colon and non-ASCII bytes among the
// characters — written into a wiping buffer of the connect, never into the
// json document. A wrong, an empty and a moved-from one are refused
TEST(NatsClient, SecretTextPasswordForms) {
    const std::string odd = "p\"q\\r\t:\xC3\xA4$s";
    {
        Server s;
        s.user = "carol";
        s.password = odd;
        nats::client::options o;
        o.user = "carol";
        o.password = crypto::secret_text(odd);
        ASSERT_TRUE(nats::client::connect(s.url(), o));
        {
            std::lock_guard g(s.mu);
            EXPECT_NE(s.last_connect.find("\"pass\":\"p\\\"q\\\\r\\u0009:\xC3\xA4$s\""), std::string::npos) << s.last_connect;
        }
        nats::client::options copy = o;   // the options copy their secret with themselves
        EXPECT_TRUE(copy.password == o.password);
        EXPECT_TRUE(nats::client::connect(s.url(), copy));
        EXPECT_TRUE(nats::client::connect(s.url("carol:p%22q%5Cr%09%3A%C3%A4%24s@")));
        o.password = "p\"q\\r\t:\xC3\xA4$";
        auto wrong = nats::client::connect(s.url(), o);
        ASSERT_FALSE(wrong);
        EXPECT_EQ(wrong.error().code(), nats::errc::authorization_violation);
        o.password = crypto::secret_text();
        EXPECT_FALSE(nats::client::connect(s.url(), o));
        crypto::secret_text once(odd);
        o.password = std::move(once);
        EXPECT_TRUE(nats::client::connect(s.url(), o));
        o.password = std::move(once);   // moved-from: an empty secret
        EXPECT_TRUE(o.password.empty());
        EXPECT_FALSE(nats::client::connect(s.url(), o));
    }
    {
        Server s;
        s.token = odd;
        nats::client::options o;
        o.token = crypto::secret_text(odd);
        EXPECT_TRUE(nats::client::connect(s.url(), o));
        EXPECT_TRUE(nats::client::connect(s.url("p%22q%5Cr%09%3A%C3%A4%24s@")));
        o.token = "other";
        EXPECT_FALSE(nats::client::connect(s.url(), o));
    }
    static_assert(std::is_same_v<decltype(nats::client::options::password), crypto::secret_text>);
    static_assert(std::is_same_v<decltype(nats::client::options::token), crypto::secret_text>);
    static_assert(std::is_same_v<decltype(nats::client::options::nkey_seed), crypto::secret_text>);
}

namespace {
    // Everything of `text` to the socket `fd`, or false
    bool send_all(int fd, std::string_view text) {
        while (!text.empty()) {
            const ssize_t n = ::send(fd, text.data(), text.size(), 0);
            if (n <= 0) {
                return false;
            }
            text.remove_prefix(size_t(n));
        }
        return true;
    }
}

// A reply larger than the socket takes at once (RULES §7 "Network writes":
// the peer's receive buffer small, its reads in pieces with a pause after
// each) against a bare server on a socket of this test. A reply (respond),
// like a request, a subscription or a PING, is written by the caller itself
// from the memory of its own frame (a publication goes to the outbox, and
// the flusher writes it from a buffer of its own), so respond returns only
// once every byte of its frame is written: what the peer has read by then
// is the frame but for what the kernel still holds, the sender's buffer (at
// most the 4 MiB this system lets it grow to, net.inet.tcp.autosndbufmax;
// 0.75 MiB measured: 15 990 576 of 16 777 236 bytes at the peer) and the
// peer's 4 KiB, so more than half of a frame of 16 MiB. At the branch's
// head the rest of a write the socket took a part of was left to a task of
// its own: respond returned with the peer at 65 328 bytes (measured), the
// task wrote on from the freed frame, and the texts the test fills after
// the return, each of the frame's size, stood on the wire in place of the
// payload (the freed block handed to them, the frame read back differing;
// the count at the return fails on its own). The payload's pattern names
// each byte's position, so a block reused for another text shows where
TEST(NatsClient, ReplyLargerThanSendBufferReachesPeerIntact) {
    const int listening = ::socket(AF_INET, SOCK_STREAM, 0);
    ASSERT_GE(listening, 0);
    const int small = 4096;
    ::setsockopt(listening, SOL_SOCKET, SO_RCVBUF, &small, sizeof(small));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    ASSERT_EQ(::bind(listening, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)), 0);
    ASSERT_EQ(::listen(listening, 1), 0);
    socklen_t len = sizeof(addr);
    ASSERT_EQ(::getsockname(listening, reinterpret_cast<sockaddr*>(&addr), &len), 0);
    const uint16_t port = ntohs(addr.sin_port);
    const size_t payload_size = size_t(16) << 20;
    std::string payload(payload_size, '\0');
    for (size_t i = 0; i < payload_size; ++i) {
        payload[i] = char('a' + (i * 7 + i / 4096) % 26);
    }
    const std::string frame = "PUB big " + std::to_string(payload_size) + "\r\n" + payload + "\r\n";
    std::string got;
    std::atomic<size_t> had{0};   // what the peer has of the frame, as it reads
    std::string peer_error;
    std::thread peer([&] {
        const int c = ::accept(listening, nullptr, nullptr);
        if (c < 0) {
            peer_error = "accept";
            return;
        }
        ::setsockopt(c, SOL_SOCKET, SO_RCVBUF, &small, sizeof(small));
        if (!send_all(c, "INFO {\"server_id\":\"RAW\",\"max_payload\":33554432,\"headers\":true}\r\n")) {
            peer_error = "INFO";
            ::close(c);
            return;
        }
        // CONNECT and the PING behind it, answered; anything after the PING is the client's next write
        char piece[65536];
        while (got.find("PING\r\n") == std::string::npos) {
            const ssize_t n = ::recv(c, piece, sizeof(piece), 0);
            if (n <= 0) {
                peer_error = "CONNECT";
                ::close(c);
                return;
            }
            got.append(piece, size_t(n));
        }
        got.erase(0, got.find("PING\r\n") + 6);
        if (!send_all(c, "PONG\r\n")) {
            peer_error = "PONG";
            ::close(c);
            return;
        }
        // the frame, as a slow consumer reads it: a piece, a pause, until the frame is whole
        while (got.size() < frame.size()) {
            const ssize_t n = ::recv(c, piece, sizeof(piece), 0);
            if (n <= 0) {
                peer_error = "the frame ended after " + std::to_string(got.size()) + " bytes";
                break;
            }
            got.append(piece, size_t(n));
            had.store(got.size());
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        ::close(c);
    });
    auto nc = nats::client::connect(sgcl::string("nats://127.0.0.1:" + std::to_string(port)));
    ASSERT_TRUE(nc) << str(nc.error().message());
    EXPECT_EQ(nc->max_payload(), size_t(32) << 20);
    nats::message to;
    to.subject = "ask";
    to.reply = "big";
    ASSERT_TRUE(nc->respond(to, sgcl::string(payload)));
    const size_t at_return = had.load();
    EXPECT_GE(at_return, frame.size() / 2) << "respond returned with " << at_return << " of " << frame.size() << " bytes at the peer: the rest written after the return";
    // the reply's frame given back (a collection), then memory of the frame's size filled and
    // held while the peer reads
    collector::force_collect(true);
    std::vector<std::string> fills;
    for (int i : range(8)) {
        (void)i;
        fills.emplace_back();
        fills.back().reserve(frame.size() + 48);
        fills.back().assign(fills.back().capacity(), 'X');
    }
    peer.join();
    ::close(listening);
    EXPECT_EQ(peer_error, "");
    ASSERT_EQ(got.size(), frame.size());
    size_t differ = 0;
    while (differ < frame.size() && got[differ] == frame[differ]) {
        ++differ;
    }
    EXPECT_EQ(differ, frame.size()) << "the frame differs from byte " << differ << " on: " << got.substr(differ, 16);
    nc->close();
}

namespace {
    // What a client still waits for of its requests, read under its lock,
    // which guards the requests; a request's deadline is an atomic of its
    // own (DESIGN 1427): `deadlines` counts those stored
    struct Waiting {
        size_t requests = 0;
        size_t deadlines = 0;
    };

    Waiting waiting_of(const nats::client& nc) {
        const auto& s = sgcl::detail::HandleWord::word(nc);
        std::lock_guard g(s->lock);
        Waiting w{s->requests.size(), 0};
        for (auto& [token, req] : s->requests) {
            w.deadlines += req->deadline.load() != 0 ? 1 : 0;
        }
        return w;
    }

    // A responder on its own client that never answers (DESIGN 1427 tests)
    struct Mute {
        nats::client rc;
        nats::subscription sub;
    };

    Mute mute_of(const Server& s, const char* subject) {
        auto rc = nats::client::connect(s.url()).value();
        auto sub = rc.subscribe(subject).value();
        EXPECT_TRUE(rc.flush());
        return Mute{rc, sub};
    }
}

// A request's timeout is one deadline the client's watch looks after
// (DESIGN 1427), in place of a timer of its own: under the test's clock, a
// request to a responder that never answers still waits a millisecond
// before its deadline and fails with a timeout at it, taken off the client
// (no request, no deadline left). The reply that comes after finds nothing
// and changes nothing: the next request gets its own. Each advance returns
// once the tasks it woke reached their next waits (manual_clock)
TEST(NatsClient, ARequestTimesOutAtItsDeadlineNeverBefore) {
    Server s;
    async::manual_clock clock;   // declared after the server: the steady clock again before the server ends
    auto nc = nats::client::connect(s.url()).value();
    auto mute = mute_of(s, "mute");
    clock.install();
    auto waiting = async::spawn(nc.async_request(sgcl::string("mute"), sgcl::string("x"), std::chrono::seconds(30)));
    ASSERT_TRUE(test_wait::eventually([&] { return waiting_of(nc).deadlines == 1; }));   // written, its deadline stored
    clock.advance(std::chrono::seconds(30) - std::chrono::milliseconds(1));
    EXPECT_FALSE(waiting.done());
    clock.advance(std::chrono::milliseconds(1));
    ASSERT_TRUE(test_wait::eventually([&] { return waiting.done(); }));
    auto r = waiting.wait();
    ASSERT_FALSE(r);
    EXPECT_TRUE(r.error().is_timeout());
    EXPECT_EQ(r.error().code(), std::errc::timed_out);
    auto w = waiting_of(nc);
    EXPECT_EQ(w.requests, 0u);
    EXPECT_EQ(w.deadlines, 0u);
    // the steady clock again before the server's connections end: their
    // last wait is a sleep, which the test's clock would hold
    clock.uninstall();
    auto asked = mute.sub.receive();   // the request the mute responder had: answered now, late
    ASSERT_TRUE(asked);
    ASSERT_TRUE(mute.rc.respond(*asked, "late"));
    ASSERT_TRUE(mute.rc.flush());
    ASSERT_TRUE(nc.flush());   // the late reply read by now: it found nothing
    EXPECT_EQ(waiting_of(nc).requests, 0u);
    auto responder = async::spawn([](Mute m) -> async::task<bool> {
        auto q = co_await m.sub.async_receive();
        if (!q) {
            co_return false;
        }
        co_return bool(co_await m.rc.async_respond(*q, sgcl::string("on time")));
    }(mute));
    auto next = nc.request("mute", "y", std::chrono::seconds(30));   // a net (RULES, tests under load), not a measure
    ASSERT_TRUE(next) << str(next.error().message());
    EXPECT_EQ(str(next->text()), "on time");
    EXPECT_TRUE(responder.wait());
    nc.close();
    mute.rc.close();
}

// A request whose deadline comes before the one the watch sleeps until
// rings it: one of 60 s, then one of 10 s (test's clock); the second ends
// at its own deadline, the first goes on to its own
TEST(NatsClient, AnEarlierDeadlineRingsTheWatch) {
    Server s;
    async::manual_clock clock;
    auto nc = nats::client::connect(s.url()).value();
    auto mute = mute_of(s, "mute");
    clock.install();
    auto first = async::spawn(nc.async_request(sgcl::string("mute"), sgcl::string("1"), std::chrono::seconds(60)));
    ASSERT_TRUE(test_wait::eventually([&] { return waiting_of(nc).deadlines == 1; }));
    clock.advance(std::chrono::milliseconds(1));   // the watch asleep until the first's deadline
    auto second = async::spawn(nc.async_request(sgcl::string("mute"), sgcl::string("2"), std::chrono::seconds(10)));
    ASSERT_TRUE(test_wait::eventually([&] { return waiting_of(nc).deadlines == 2; }));
    clock.advance(std::chrono::seconds(10) - std::chrono::milliseconds(1));
    EXPECT_FALSE(second.done());
    clock.advance(std::chrono::milliseconds(1));   // the second's deadline
    ASSERT_TRUE(test_wait::eventually([&] { return second.done(); }));
    EXPECT_FALSE(first.done());
    auto r2 = second.wait();
    ASSERT_FALSE(r2);
    EXPECT_TRUE(r2.error().is_timeout());
    EXPECT_EQ(waiting_of(nc).deadlines, 1u);
    clock.advance(std::chrono::seconds(50) - std::chrono::milliseconds(2));   // 60 s after the first's write but 1 ms
    EXPECT_FALSE(first.done());
    clock.advance(std::chrono::milliseconds(1));   // the first's
    ASSERT_TRUE(test_wait::eventually([&] { return first.done(); }));
    auto r1 = first.wait();
    ASSERT_FALSE(r1);
    EXPECT_TRUE(r1.error().is_timeout());
    auto w = waiting_of(nc);
    EXPECT_EQ(w.requests, 0u);
    EXPECT_EQ(w.deadlines, 0u);
    clock.uninstall();
    nc.close();
    mute.rc.close();
}

// A request with a timeout of zero waits for its reply alone: no deadline
// stored, a day of the test's clock passes, the reply then comes
TEST(NatsClient, WithoutATimeoutARequestWaitsForItsReplyAlone) {
    Server s;
    async::manual_clock clock;
    auto nc = nats::client::connect(s.url()).value();
    auto mute = mute_of(s, "mute");
    clock.install();
    auto waiting = async::spawn(nc.async_request(sgcl::string("mute"), sgcl::string("x"), duration()));
    ASSERT_TRUE(test_wait::eventually([&] { return waiting_of(nc).requests == 1; }));
    clock.advance(std::chrono::hours(24));
    EXPECT_FALSE(waiting.done());
    EXPECT_EQ(waiting_of(nc).deadlines, 0u);
    clock.uninstall();
    auto asked = mute.sub.receive();
    ASSERT_TRUE(asked);
    ASSERT_TRUE(mute.rc.respond(*asked, "at last"));
    auto r = waiting.wait();
    ASSERT_TRUE(r) << str(r.error().message());
    EXPECT_EQ(str(r->text()), "at last");
    nc.close();
    mute.rc.close();
}

// DESIGN 1122, 1427: requests from 64 tasks at once, more than the
// machine's cores, on one client and on 8 clients, answered by 8 responders
// of a queue group on another client, every tenth to a responder that never
// answers with a timeout of 20 ms, the rest with one of 30 s (a net, never
// reached): every answered request gets its own reply, every unanswered one
// times out, and no client keeps a request or a deadline after
TEST(NatsClient, ManyTasksRequestAtOnce) {
    constexpr int Tasks = 64, Clients = 8, Each = 50, Responders = 8;
    Server s;
    auto rc = nats::client::connect(s.url()).value();
    vector<async::task<int>> responders;
    for (int k = 0; k < Responders; ++k) {
        auto service = rc.subscribe("svc.many", "workers").value();
        responders.push_back(async::spawn([](nats::client rc, nats::subscription service) -> async::task<int> {
            int n = 0;
            while (auto m = co_await service.async_receive()) {
                ++n;
                (void)co_await rc.async_respond(*m, sgcl::string("re: " + str(m->text())));
            }
            co_return n;
        }(rc, service)));
    }
    auto mute = rc.subscribe("svc.mute").value();
    ASSERT_TRUE(rc.flush());
    for (bool many : {false, true}) {
        vector<nats::client> clients;
        for (int k = 0; k < (many ? Clients : 1); ++k) {
            clients.push_back(nats::client::connect(s.url()).value());
        }
        vector<async::task<int>> all;
        for (int k = 0; k < Tasks; ++k) {
            all.push_back(async::spawn([](nats::client nc, int k) -> async::task<int> {
                int good = 0;
                for (int i = 0; i < Each; ++i) {
                    const std::string text = std::to_string(k * Each + i);
                    if (i % 10 == 9) {
                        auto r = co_await nc.async_request(sgcl::string("svc.mute"), sgcl::string(text), std::chrono::milliseconds(20));
                        good += !r && r.error().is_timeout() ? 1 : 0;
                    } else {
                        auto r = co_await nc.async_request(sgcl::string("svc.many"), sgcl::string(text), std::chrono::seconds(30));
                        good += r && str(r->text()) == "re: " + text ? 1 : 0;
                    }
                }
                co_return good;
            }(clients[size_t(k) % clients.size()], k)));
        }
        int good = 0;
        for (auto& t : all) {
            good += t.wait();
        }
        EXPECT_EQ(good, Tasks * Each) << many;
        for (auto& nc : clients) {
            auto w = waiting_of(nc);
            EXPECT_EQ(w.requests, 0u) << many;
            EXPECT_EQ(w.deadlines, 0u) << many;
            nc.close();
        }
    }
    ASSERT_TRUE(rc.drain());
    int answered = 0;
    for (auto& t : responders) {
        answered += t.wait();
    }
    EXPECT_EQ(answered, 2 * Tasks * Each * 9 / 10);
    (void)mute;
}

// A write deadline is given to a write that waits, and to it alone (DESIGN
// 1427, as amqp's, DESIGN 1048: moved on every write, it woke the reader
// once a request and once a reply). Under the test's clock and a peer of 4
// KB buffers: a reply of 8 MiB the peer does not read waits 29 s and goes
// on once the peer reads it; 31 s later a small reply goes at once (a
// deadline left behind by the first would have passed); a second large one
// the peer does not read ends the connection at its deadline with a
// timeout, the error of every call after it
TEST(NatsClient, AWriteThatWaitsHasTheTimeoutAlone) {
    const int listening = ::socket(AF_INET, SOCK_STREAM, 0);
    ASSERT_GE(listening, 0);
    const int small = 4096;
    ::setsockopt(listening, SOL_SOCKET, SO_RCVBUF, &small, sizeof(small));
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    ASSERT_EQ(::bind(listening, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)), 0);
    ASSERT_EQ(::listen(listening, 1), 0);
    socklen_t len = sizeof(addr);
    ASSERT_EQ(::getsockname(listening, reinterpret_cast<sockaddr*>(&addr), &len), 0);
    const uint16_t port = ntohs(addr.sin_port);
    const std::string big(size_t(8) << 20, 'b');
    // the bytes the peer reads once told to: the first reply's frame and the small one's
    const size_t first_frame = std::string("PUB big ").size() + std::to_string(big.size()).size() + 2 + big.size() + 2;
    const size_t small_frame = std::string("PUB big 5\r\nsmall\r\n").size();
    std::atomic<int> phase{0};   // 1: read the two frames; 2: close
    std::atomic<size_t> had{0};
    std::string peer_error;
    std::thread peer([&] {
        const int c = ::accept(listening, nullptr, nullptr);
        if (c < 0) {
            peer_error = "accept";
            return;
        }
        ::setsockopt(c, SOL_SOCKET, SO_RCVBUF, &small, sizeof(small));
        std::string got;
        char piece[65536];
        bool good = send_all(c, "INFO {\"server_id\":\"RAW\",\"max_payload\":33554432,\"headers\":true}\r\n");
        while (good && got.find("PING\r\n") == std::string::npos) {
            const ssize_t n = ::recv(c, piece, sizeof(piece), 0);
            good = n > 0;
            if (good) {
                got.append(piece, size_t(n));
            }
        }
        good = good && send_all(c, "PONG\r\n");
        if (!good) {
            peer_error = "CONNECT";
        }
        while (good && phase.load() < 1) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        size_t taken = 0;
        while (good && taken < first_frame + small_frame) {
            const ssize_t n = ::recv(c, piece, std::min(sizeof(piece), first_frame + small_frame - taken), 0);
            good = n > 0;
            if (good) {
                taken += size_t(n);
                had.store(taken);
            }
        }
        while (phase.load() < 2) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        ::close(c);
    });
    async::manual_clock clock;
    nats::client::options o;
    o.timeout = std::chrono::seconds(30);
    o.ping_interval = std::chrono::hours(1);
    auto nc = nats::client::connect(sgcl::string("nats://127.0.0.1:" + std::to_string(port)), o);
    ASSERT_TRUE(nc) << str(nc.error().message());
    nats::message to;
    to.subject = "ask";
    to.reply = "big";
    clock.install();
    auto first = async::spawn(nc->async_respond(to, sgcl::string(big)));
    clock.advance(std::chrono::seconds(29));
    EXPECT_FALSE(first.done());
    phase = 1;   // the peer reads it now: the write ends
    auto r1 = first.wait();
    ASSERT_TRUE(r1) << str(r1.error().message());
    clock.advance(std::chrono::seconds(31));
    auto r2 = async::spawn(nc->async_respond(to, sgcl::string("small"))).wait();
    ASSERT_TRUE(r2) << str(r2.error().message());   // written: no deadline of the first write's on it
    ASSERT_TRUE(test_wait::eventually([&] { return had.load() == first_frame + small_frame; }));
    auto third = async::spawn(nc->async_respond(to, sgcl::string(big)));   // not read
    clock.advance(std::chrono::seconds(30) - std::chrono::milliseconds(1));
    EXPECT_FALSE(third.done());
    clock.advance(std::chrono::milliseconds(1));
    ASSERT_TRUE(test_wait::eventually([&] { return third.done(); }));
    auto r3 = third.wait();
    ASSERT_FALSE(r3);
    EXPECT_TRUE(r3.error().is_timeout()) << str(r3.error().message());
    auto after = nc->publish("x", "y");
    ASSERT_FALSE(after);
    EXPECT_TRUE(after.error().is_timeout()) << str(after.error().message());
    clock.uninstall();
    phase = 2;
    peer.join();
    ::close(listening);
    EXPECT_EQ(peer_error, "");
    nc->close();
}
