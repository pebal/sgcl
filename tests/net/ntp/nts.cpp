//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Network Time Security (RFC 8915) of net::ntp: the NTS-KE records (§4) and
// their readers on both sides, the cookies (§6's construction: key ids,
// rotation, pools from one secret), the NTPv4 packets (§5: the request, the
// server's answer, the client's reading, NTS NAK), the client and the server
// on the loopback (both AEADs, eight cookies kept, NAK and one new exchange,
// nts_refused, require_nts, spoofed answers waited past, stop), and chrony
// 4.9 as the oracle both ways (chronyd -U as the NTS server our client
// asks; chronyd -Q as the client of our server), skipped where chronyd is
// not installed. Expected bytes come from the RFC's figures (§4.1, §5.6).
#include <tests/types.h>
#include <tests/common/eventually.h>
#include <tests/net/helper_process.h>
#include <tests/net/hook_throw.h>
#include <tests/net/loopback_target.h>
#include <tests/source_root.h>
#include <sgcl/async/timer.h>
#include <sgcl/crypto/crypto.h>
#include <sgcl/io/io.h>
#include <sgcl/net/net.h>
#include <sgcl/net/ntp.h>
#include <sgcl/net/tls.h>
#include <src/net/detail/nts.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <exception>
#include <fstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {
    namespace nd = sgcl::net::ntp::detail;

    std::string str(const sgcl::string& s) {
        return std::string(s.as_string_view());
    }

    std::string testdata(const char* name) {
        return (source_root() / "tests/net/tls_testdata" / name).string();
    }

    net::tls::config server_tls() {
        net::tls::config c;
        c.identities = {net::tls::identity(io::read_text(sgcl::string(testdata("ecdsa.pem"))).value(), sgcl::span<const sgcl::byte>(crypto::read_secret(sgcl::string(testdata("ecdsa.key"))).value()))};
        return c;
    }

    net::tls::config client_tls() {
        net::tls::config c;
        c.server_name = "localhost";
        c.roots = crypto::x509::certificate_pool::from_pem(io::read_text(sgcl::string(testdata("ca.pem"))).value());
        return c;
    }

    net::ntp::options nts_options(int timeout_s = 30) {
        net::ntp::options o;
        o.nts = true;
        o.tls = client_tls();
        o.timeout = std::chrono::seconds(timeout_s);
        return o;
    }

    std::vector<uint8_t> bytes_of(const std::string& s) {
        return std::vector<uint8_t>(s.begin(), s.end());
    }

    // A server of NTP and NTS-KE on the loopback, until the object goes
    struct Served {
        net::ntp::server srv;
        net::udp::socket sock;
        net::listener ke;
        async::task<expected<void, io::error>> serving, exchanging;

        explicit Served(net::ntp::server s, bool name_port = true)
        : srv(s) {
            sock = net::udp::bind(sgcl::string("127.0.0.1:0")).value();
            ke = net::tcp::listen(sgcl::string("127.0.0.1:0")).value();
            if (srv.nts_tls.identities.empty()) {
                srv.nts_tls = server_tls();
            }
            if (name_port && srv.nts_port == 0) {
                srv.nts_port = sock.local_endpoint().port();
            }
            serving = async::spawn(srv.async_serve(sock));
            exchanging = async::spawn(srv.async_serve_key_exchange(ke));
        }

        ~Served() {
            srv.close();
            (void)serving.wait();
            (void)exchanging.wait();
        }

        // The address the KE listener holds (the certificate's name localhost
        // checked by the options' tls.server_name; DESIGN 1482)
        sgcl::string ke_address() const {
            return sgcl_test::target_of(ke);
        }
    };

    // The KE records of a response, each as (critical, type, body)
    struct Rec {
        bool critical;
        uint16_t type;
        std::string body;
    };

    std::vector<Rec> records(const std::string& s) {
        std::vector<Rec> out;
        size_t at = 0;
        nd::NtsKeRecord r;
        while (nd::nts_ke_next(reinterpret_cast<const uint8_t*>(s.data()), s.size(), at, r)) {
            out.push_back({r.critical, r.type, std::string(reinterpret_cast<const char*>(r.body), r.size)});
        }
        return out;
    }

    // One raw KE exchange over TLS with the server: the response's bytes
    std::string raw_exchange(const sgcl::string& address, const std::string& request) {
        auto cfg = client_tls();
        cfg.alpn = {sgcl::string("ntske/1")};
        cfg.min_version = net::tls::version::tls13;
        auto c = net::tls::connect(address, cfg);
        EXPECT_TRUE(c) << (c ? std::string() : str(c.error().message()));
        if (!c) {
            return {};
        }
        c->set_deadline(sgcl::clock::now() + 30 * second);
        EXPECT_TRUE(c->write(span<const byte>(reinterpret_cast<const byte*>(request.data()), request.size())));
        std::string out;
        char buf[4096];
        for (;;) {
            auto r = c->read(span<byte>(reinterpret_cast<byte*>(buf), sizeof buf));
            if (!r || *r == 0) {
                break;
            }
            out.append(buf, *r);
        }
        (void)c->close();
        return out;
    }

    const int64_t Now = int64_t(1800000000) * 1000000000;   // a fixed time for the cookie tests

    struct Keys {
        uint8_t c2s[32], s2c[32];

        Keys() {
            for (int i = 0; i < 32; ++i) {
                c2s[i] = uint8_t(i);
                s2c[i] = uint8_t(100 + i);
            }
        }
    };

    int free_port(bool tcp) {
        if (tcp) {
            auto l = net::tcp::listen(sgcl::string("127.0.0.1:0")).value();
            int p = l.local_endpoint().port();
            (void)l.close();
            return p;
        }
        auto u = net::udp::bind(sgcl::string("127.0.0.1:0")).value();
        int p = u.local_endpoint().port();
        (void)u.close();
        return p;
    }

    // A server's counter reaching n: its task counts after the answer is written, which the client may read
    // first; waited for (a minute at most, a net), never assumed
    uint64_t reaches(const std::function<uint64_t()>& f, uint64_t n) {
        for (int i = 0; i < 6000 && f() < n; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return f();
    }

    bool have_chronyd() {
        static const bool have = test_helpers::have_tool("chronyd");
        return have;
    }
}

// §4.1: the client's request, byte by byte: NTS Next Protocol Negotiation
// (critical, type 1, NTPv4 = 0), AEAD Algorithm Negotiation (critical, type
// 4, 15 then 30), End of Message (critical, type 0, empty)
TEST(Nts, KeRequestBytes) {
    std::string r = nd::nts_ke_request({15, 30});
    const uint8_t want[] = {0x80, 0x01, 0x00, 0x02, 0x00, 0x00, 0x80, 0x04, 0x00, 0x04, 0x00, 0x0F, 0x00, 0x1E, 0x80, 0x00, 0x00, 0x00};
    ASSERT_EQ(r.size(), sizeof want);
    EXPECT_EQ(std::memcmp(r.data(), want, sizeof want), 0);
    EXPECT_EQ(nd::nts_ke_end(reinterpret_cast<const uint8_t*>(r.data()), r.size()), r.size());
    for (size_t cut = 0; cut < r.size(); ++cut) {
        EXPECT_EQ(nd::nts_ke_end(reinterpret_cast<const uint8_t*>(r.data()), cut), 0u) << cut;   // not whole yet
    }
    auto q = nd::nts_ke_read_request(reinterpret_cast<const uint8_t*>(r.data()), r.size());
    EXPECT_EQ(q.error, -1);
    EXPECT_TRUE(q.ntpv4);
    EXPECT_EQ(q.aead, 15);
    EXPECT_EQ(nd::nts_ke_read_request(reinterpret_cast<const uint8_t*>(nd::nts_ke_request({30, 15}).data()), 18).aead, 30);   // the client's preference
    EXPECT_EQ(nd::nts_ke_read_request(reinterpret_cast<const uint8_t*>(nd::nts_ke_request({1, 2}).data()), 18).aead, 0);     // none in common
}

TEST(Nts, KeRequestRefusals) {
    auto read = [](const std::string& s) {
        return nd::nts_ke_read_request(reinterpret_cast<const uint8_t*>(s.data()), s.size());
    };
    std::string end;
    nd::nts_ke_put(end, true, 0, nullptr, 0);
    std::string next;
    nd::nts_ke_put16(next, true, 1, 0);
    std::string aead;
    nd::nts_ke_put16(aead, true, 4, 15);
    EXPECT_EQ(read(next + aead + end).error, -1);
    // an unknown critical record: error 0 (§4.1.3); an unknown non-critical one ignored
    std::string unknown;
    nd::nts_ke_put16(unknown, true, 0x1234, 1);
    EXPECT_EQ(read(next + unknown + aead + end).error, 0);
    std::string ignored;
    nd::nts_ke_put16(ignored, false, 0x1234, 1);
    EXPECT_EQ(read(next + ignored + aead + end).error, -1);
    // bad requests: error 1
    EXPECT_EQ(read(aead + end).error, 1);                        // no Next Protocol
    EXPECT_EQ(read(next + next + aead + end).error, 1);          // two
    EXPECT_EQ(read(next + end).error, 1);                        // NTPv4 without AEAD
    EXPECT_EQ(read(next + aead).error, 1);                       // no End
    EXPECT_EQ(read(next + aead + aead + end).error, 1);
    for (uint16_t t : {2, 3, 5}) {                               // Error, Warning, Cookie: never from a client
        std::string bad;
        nd::nts_ke_put16(bad, true, t, 0);
        EXPECT_EQ(read(next + bad + aead + end).error, 1) << t;
    }
    std::string empty_next;
    nd::nts_ke_put(empty_next, true, 1, nullptr, 0);
    EXPECT_EQ(read(empty_next + aead + end).error, 1);
    std::string odd;
    nd::nts_ke_put(odd, true, 4, "\x00\x0f\x00", 3);
    EXPECT_EQ(read(next + odd + end).error, 1);
    EXPECT_EQ(read(std::string()).error, 1);
    // a protocol other than NTPv4 alone: no error, not ntpv4
    std::string other;
    nd::nts_ke_put16(other, true, 1, 0x8000);
    auto q = read(other + end);
    EXPECT_EQ(q.error, -1);
    EXPECT_FALSE(q.ntpv4);
}

TEST(Nts, KeResponseReading) {
    auto read = [](const std::string& s) {
        return nd::nts_ke_read_response(reinterpret_cast<const uint8_t*>(s.data()), s.size(), {15, 30});
    };
    std::string end, next, aead, cookie, server, port;
    nd::nts_ke_put(end, true, 0, nullptr, 0);
    nd::nts_ke_put16(next, true, 1, 0);
    nd::nts_ke_put16(aead, true, 4, 15);
    nd::nts_ke_put(cookie, false, 5, "cookie-bytes", 12);
    nd::nts_ke_put(server, true, 6, "time.example.", 13);
    nd::nts_ke_put16(port, true, 7, 12300);
    auto ok = read(next + aead + server + port + cookie + cookie + end);
    ASSERT_TRUE(ok) << str(ok.error().message());
    EXPECT_EQ(ok->aead, 15);
    EXPECT_EQ(ok->cookies.size(), 2u);
    EXPECT_EQ(ok->cookies[0], "cookie-bytes");
    EXPECT_EQ(ok->server, "time.example.");
    EXPECT_EQ(ok->port, 12300);
    // eight kept at most
    std::string many;
    for (int i = 0; i < 20; ++i) {
        many += cookie;
    }
    EXPECT_EQ(read(next + aead + many + end)->cookies.size(), 8u);
    // what fails: each errc::nts_key_exchange
    auto fails = [&](const std::string& s, const char* why) {
        auto r = read(s);
        ASSERT_FALSE(r) << why;
        EXPECT_EQ(r.error().code(), net::ntp::errc::nts_key_exchange) << why;
    };
    std::string error, warning, unknown, bad_aead, other_proto, empty_aead;
    nd::nts_ke_put16(error, true, 2, 1);
    nd::nts_ke_put16(warning, true, 3, 7);
    nd::nts_ke_put16(unknown, true, 999, 0);
    nd::nts_ke_put16(bad_aead, true, 4, 99);
    nd::nts_ke_put16(other_proto, true, 1, 7);
    nd::nts_ke_put(empty_aead, true, 4, nullptr, 0);
    fails(next + aead + cookie, "no End of Message");
    std::string end_with_body;
    nd::nts_ke_put(end_with_body, true, 0, "\x80", 1);   // §4.1.1: End's body is empty (the fuzzer's find)
    fails(next + aead + cookie + end_with_body, "an End of Message with a body");
    EXPECT_EQ(nd::nts_ke_end(reinterpret_cast<const uint8_t*>(end_with_body.data()), end_with_body.size()), 0u);
    fails(error + end, "an Error record");
    fails(next + aead + warning + cookie + end, "a Warning record");
    fails(next + aead + unknown + cookie + end, "an unknown critical record");
    fails(next + bad_aead + cookie + end, "an AEAD not offered");
    fails(next + empty_aead + cookie + end, "no AEAD in common");
    fails(other_proto + aead + cookie + end, "a protocol not offered");
    fails(aead + cookie + end, "no Next Protocol");
    fails(next + aead + end, "no cookie");
    fails(next + next + aead + cookie + end, "two Next Protocol records");
    fails(next + aead + server + server + cookie + end, "two server records");
    std::string big_cookie;
    std::string body(nd::NtsMaxCookie + 1, 'x');
    nd::nts_ke_put(big_cookie, false, 5, body.data(), body.size());
    fails(next + aead + big_cookie + end, "a cookie past the limit");
    std::string unknown_ok;
    nd::nts_ke_put16(unknown_ok, false, 999, 0);
    EXPECT_TRUE(read(next + aead + unknown_ok + cookie + end));   // non-critical: ignored
    auto e = read(error + end);
    EXPECT_NE(str(e.error().path()).find("error 1"), std::string::npos) << str(e.error().path());
}

// A message read in parts (the client's response, the server's request): the walk for its End of Message goes
// on from where the last part's whole records end, never from the stream's start (each read walked them all
// before: 64 KiB in 4-byte TLS records was ~0.1 s). 3000 records of 4 + 1 bytes and the End, given 3 bytes more
// each call: `from` stays at the first record not whole, the end found once, at the stream's end
TEST(Nts, KeEndWalksOnFromTheLastPart) {
    std::string stream;
    for (int i = 0; i < 3000; ++i) {
        nd::nts_ke_put(stream, false, 999, "x", 1);
    }
    nd::nts_ke_put(stream, true, 0, nullptr, 0);
    const auto* p = reinterpret_cast<const uint8_t*>(stream.data());
    size_t from = 0, found = 0, calls = 0;
    for (size_t have = 3; found == 0; have = std::min(have + 3, stream.size())) {
        const size_t before = from;
        found = nd::nts_ke_end(p, have, from);
        ++calls;
        EXPECT_GE(from, before);
        EXPECT_EQ(from, found ? from : have - have % 5);   // the whole records' end (records of 5 bytes)
        ASSERT_LE(calls, stream.size());
    }
    EXPECT_EQ(found, stream.size());
    EXPECT_EQ(nd::nts_ke_end(p, stream.size()), stream.size());   // the one-shot form agrees
    // the End past `from` found from there; a cut End is no end
    size_t mid = 5 * 2999;
    EXPECT_EQ(nd::nts_ke_end(p, stream.size(), mid), stream.size());
    mid = 0;
    EXPECT_EQ(nd::nts_ke_end(p, stream.size() - 1, mid), 0u);
    EXPECT_EQ(mid, stream.size() - 4);
}

// §6: key id (4) || nonce (16) || AES-SIV(aead id, C2S, S2C); 104 bytes for
// AES-SIV-CMAC-256's keys, 72 for AES-128-GCM-SIV's; opened back, refused
// when changed, of a key id unknown, or older than the two periods before
TEST(Nts, CookiesSealOpenAndPeriods) {
    tracked_ptr<nd::NtsCookieKeysState> k = make_tracked<nd::NtsCookieKeysState>();
    Keys keys;
    std::string c = nd::nts_cookie_seal(*k, Now, 15, keys.c2s, keys.s2c, 32);
    ASSERT_EQ(c.size(), 104u);
    const uint32_t id = uint32_t(Now / (3600LL * 1000000000));
    EXPECT_EQ(uint32_t(uint8_t(c[0])) << 24 | uint32_t(uint8_t(c[1])) << 16 | uint32_t(uint8_t(c[2])) << 8 | uint8_t(c[3]), id);
    uint16_t aead = 0;
    uint8_t c2s[32], s2c[32];
    size_t ks = 0;
    ASSERT_TRUE(nd::nts_cookie_open(*k, Now, reinterpret_cast<const uint8_t*>(c.data()), c.size(), aead, c2s, s2c, ks));
    EXPECT_EQ(aead, 15);
    EXPECT_EQ(ks, 32u);
    EXPECT_EQ(std::memcmp(c2s, keys.c2s, 32), 0);
    EXPECT_EQ(std::memcmp(s2c, keys.s2c, 32), 0);
    std::string g = nd::nts_cookie_seal(*k, Now, 30, keys.c2s, keys.s2c, 16);
    ASSERT_EQ(g.size(), 72u);
    ASSERT_TRUE(nd::nts_cookie_open(*k, Now, reinterpret_cast<const uint8_t*>(g.data()), g.size(), aead, c2s, s2c, ks));
    EXPECT_EQ(aead, 30);
    EXPECT_EQ(ks, 16u);
    // any byte changed, any length other than the two
    for (size_t i = 0; i < c.size(); ++i) {
        std::string bad = c;
        bad[i] = char(bad[i] ^ 0x40);
        EXPECT_FALSE(nd::nts_cookie_open(*k, Now, reinterpret_cast<const uint8_t*>(bad.data()), bad.size(), aead, c2s, s2c, ks)) << i;
    }
    for (size_t n : {size_t(0), size_t(36), size_t(71), size_t(103), size_t(105)}) {
        std::string cut = (c + c).substr(0, n);
        EXPECT_FALSE(nd::nts_cookie_open(*k, Now, reinterpret_cast<const uint8_t*>(cut.data()), cut.size(), aead, c2s, s2c, ks)) << n;
    }
    // random keys: the key of the period it was sealed in is kept while it is current; a later period's
    // server opens it (one or two periods on) only while it holds that key: three new periods drop it
    const int64_t hour = 3600LL * 1000000000;
    EXPECT_TRUE(nd::nts_cookie_open(*k, Now + hour, reinterpret_cast<const uint8_t*>(c.data()), c.size(), aead, c2s, s2c, ks));
    (void)nd::nts_cookie_seal(*k, Now + hour, 15, keys.c2s, keys.s2c, 32);
    (void)nd::nts_cookie_seal(*k, Now + 2 * hour, 15, keys.c2s, keys.s2c, 32);
    EXPECT_TRUE(nd::nts_cookie_open(*k, Now + 2 * hour, reinterpret_cast<const uint8_t*>(c.data()), c.size(), aead, c2s, s2c, ks));
    (void)nd::nts_cookie_seal(*k, Now + 3 * hour, 15, keys.c2s, keys.s2c, 32);
    EXPECT_FALSE(nd::nts_cookie_open(*k, Now + 3 * hour, reinterpret_cast<const uint8_t*>(c.data()), c.size(), aead, c2s, s2c, ks));
    // a cookie of a period not yet started (a forged id ahead of the clock) opens nothing
    std::string ahead = nd::nts_cookie_seal(*k, Now + 5 * hour, 15, keys.c2s, keys.s2c, 32);
    EXPECT_FALSE(nd::nts_cookie_open(*k, Now + 3 * hour, reinterpret_cast<const uint8_t*>(ahead.data()), ahead.size(), aead, c2s, s2c, ks));
}

// cookie_keys::from_secret: two servers of a pool open each other's cookies,
// for the period sealed and the two after it; another secret opens none
TEST(Nts, CookiePoolsFromOneSecret) {
    auto pool = [](const char* secret) {
        tracked_ptr<nd::NtsCookieKeysState> k = make_tracked<nd::NtsCookieKeysState>();
        k->derived = true;
        k->secret.assign(reinterpret_cast<const std::byte*>(secret), reinterpret_cast<const std::byte*>(secret) + std::strlen(secret));
        return k;
    };
    auto a = pool("the pool's secret"), b = pool("the pool's secret"), other = pool("another secret");
    Keys keys;
    std::string c = nd::nts_cookie_seal(*a, Now, 15, keys.c2s, keys.s2c, 32);
    uint16_t aead = 0;
    uint8_t c2s[32], s2c[32];
    size_t ks = 0;
    const int64_t hour = 3600LL * 1000000000;
    EXPECT_TRUE(nd::nts_cookie_open(*b, Now, reinterpret_cast<const uint8_t*>(c.data()), c.size(), aead, c2s, s2c, ks));
    EXPECT_TRUE(nd::nts_cookie_open(*b, Now + 2 * hour, reinterpret_cast<const uint8_t*>(c.data()), c.size(), aead, c2s, s2c, ks));
    EXPECT_FALSE(nd::nts_cookie_open(*b, Now + 3 * hour, reinterpret_cast<const uint8_t*>(c.data()), c.size(), aead, c2s, s2c, ks));
    EXPECT_FALSE(nd::nts_cookie_open(*other, Now, reinterpret_cast<const uint8_t*>(c.data()), c.size(), aead, c2s, s2c, ks));
    // the public form's contract
    EXPECT_THROW((void)net::ntp::cookie_keys::from_secret(span<const byte>()), std::invalid_argument);
    const char s[] = "x";
    EXPECT_THROW((void)net::ntp::cookie_keys::from_secret(span<const byte>(reinterpret_cast<const byte*>(s), 1), 999 * millisecond), std::invalid_argument);
    auto k1 = net::ntp::cookie_keys::from_secret(span<const byte>(reinterpret_cast<const byte*>(s), 1));
    auto k2 = k1;
    EXPECT_TRUE(k1 == k2);
    EXPECT_FALSE(k1 == net::ntp::cookie_keys());
    k1.rotate();   // derived keys: nothing changes
}

// §5: the request (UID, cookie, placeholders, Authenticator under C2S) read
// by the server, which answers with the UID echoed and 1 + placeholders
// cookies encrypted under S2C, never larger than the request; the client
// reads them back
TEST(Nts, PacketsBothWays) {
    tracked_ptr<nd::NtsCookieKeysState> k = make_tracked<nd::NtsCookieKeysState>();
    nd::NtpServerSettings s;
    s.stratum = 2;
    for (uint16_t aead : {uint16_t(15), uint16_t(30)}) {
        Keys keys;
        const size_t ks = nd::NtsAead::key_size(aead);
        std::string cookie = nd::nts_cookie_seal(*k, Now, aead, keys.c2s, keys.s2c, ks);
        nd::NtsAead c2s, s2c;
        ASSERT_TRUE(c2s.set(aead, keys.c2s, ks));
        ASSERT_TRUE(s2c.set(aead, keys.s2c, ks));
        for (size_t placeholders : {size_t(0), size_t(3), size_t(7)}) {
            uint8_t uid[32];
            for (int i = 0; i < 32; ++i) {
                uid[i] = uint8_t(i * 7 + placeholders);
            }
            std::vector<uint8_t> req(2048), out(2048);
            const uint64_t transmit = 0x0102030405060708ull;
            const size_t n = nd::nts_request(req.data(), req.size(), transmit, uid, cookie, placeholders, c2s);
            // 48 + UID 36 + (cookie field) x (1 + placeholders) + Authenticator (8 + nonce + 16)
            const size_t cookie_field = 4 + cookie.size();
            EXPECT_EQ(n, 48 + 36 + cookie_field * (1 + placeholders) + 8 + nd::NtsAead::nonce_size(aead) + 16);
            EXPECT_TRUE(nd::nts_request_has_nts(req.data(), n));
            const size_t m = nd::nts_answer(req.data(), n, out.data(), out.size(), s, *k, Now, Now + 1000);
            ASSERT_GT(m, 48u);
            EXPECT_LE(m, n);   // §5.7: never larger than the request
            EXPECT_EQ(out[1], 2);   // not a NAK
            auto reply = nd::nts_read_reply(out.data(), m, uid, s2c);
            ASSERT_TRUE(reply) << str(reply.error().message());
            EXPECT_FALSE(reply->nak);
            EXPECT_EQ(reply->cookies.size(), 1 + placeholders);
            // each new cookie opens to the same keys
            for (auto& c : reply->cookies) {
                uint16_t a = 0;
                uint8_t x[32], y[32];
                size_t z = 0;
                ASSERT_TRUE(nd::nts_cookie_open(*k, Now, reinterpret_cast<const uint8_t*>(c.data()), c.size(), a, x, y, z));
                EXPECT_EQ(a, aead);
                EXPECT_EQ(std::memcmp(x, keys.c2s, ks), 0);
            }
            // the client's checks: another UID, the S2C of other keys, a bit changed anywhere before the
            // Authenticator's end: not authenticated (waited past)
            uint8_t other[32];
            std::memcpy(other, uid, 32);
            other[5] ^= 1;
            EXPECT_FALSE(nd::nts_read_reply(out.data(), m, other, s2c));
            EXPECT_FALSE(nd::nts_read_reply(out.data(), m, uid, c2s));
            for (size_t i = 0; i < m; i += 7) {
                std::vector<uint8_t> bad(out.begin(), out.begin() + long(m));
                bad[i] ^= 0x10;
                auto r = nd::nts_read_reply(bad.data(), m, uid, s2c);
                if (r) {
                    // only a change in the NTP header's own fields that the server did not authenticate? none: the
                    // whole header is in the AAD
                    ADD_FAILURE() << "a change at " << i << " still authenticated";
                }
            }
            // the request with a bit changed: NTS NAK echoing the UID (the cookie or the authentication failed),
            // which the client takes as a NAK
            for (size_t i : {size_t(48 + 36 + 10), n - 5}) {
                std::vector<uint8_t> bad(req.begin(), req.begin() + long(n));
                bad[i] ^= 0x01;
                const size_t nak = nd::nts_answer(bad.data(), n, out.data(), out.size(), s, *k, Now, Now + 1000);
                ASSERT_EQ(nak, 48u + 36u) << i;
                EXPECT_EQ(out[1], 0);
                EXPECT_EQ(std::memcmp(out.data() + 12, "NTSN", 4), 0);
                auto r = nd::nts_read_reply(out.data(), nak, uid, s2c);
                ASSERT_TRUE(r);
                EXPECT_TRUE(r->nak);
                EXPECT_FALSE(nd::nts_read_reply(out.data(), nak, other, s2c));   // a NAK of another request: ignored
            }
        }
    }
}

TEST(Nts, ServerDropsWhatItCannotAnswer) {
    tracked_ptr<nd::NtsCookieKeysState> k = make_tracked<nd::NtsCookieKeysState>();
    nd::NtpServerSettings s;
    Keys keys;
    std::string cookie = nd::nts_cookie_seal(*k, Now, 15, keys.c2s, keys.s2c, 32);
    nd::NtsAead c2s;
    c2s.set(15, keys.c2s, 32);
    uint8_t uid[32] = {1, 2, 3};
    std::vector<uint8_t> req(2048), out(2048);
    const size_t n = nd::nts_request(req.data(), req.size(), 1, uid, cookie, 0, c2s);
    // NTPv3 with NTS fields: NTS is NTPv4's
    std::vector<uint8_t> v3(req.begin(), req.begin() + long(n));
    v3[0] = uint8_t(3 << 3 | 3);
    EXPECT_EQ(nd::nts_answer(v3.data(), n, out.data(), out.size(), s, *k, Now, Now), 0u);
    // no UID: nothing to echo a NAK with
    std::vector<uint8_t> no_uid(req.begin(), req.begin() + long(n));
    no_uid[48 + 1] = 0x05;   // the UID field's type changed to an unknown one
    EXPECT_EQ(nd::nts_answer(no_uid.data(), n, out.data(), out.size(), s, *k, Now, Now), 0u);
    // a field whose length runs past the packet, or is not a multiple of 4
    std::vector<uint8_t> bad_len(req.begin(), req.begin() + long(n));
    bad_len[48 + 3] = 0xFF;
    EXPECT_EQ(nd::nts_answer(bad_len.data(), n, out.data(), out.size(), s, *k, Now, Now), 0u);
    bad_len[48 + 2] = 0;
    bad_len[48 + 3] = 38;
    EXPECT_EQ(nd::nts_answer(bad_len.data(), n, out.data(), out.size(), s, *k, Now, Now), 0u);
    // a nonce below N_REQ (16 for AES-SIV-CMAC-256) without additional padding: dropped (§5.6)
    std::vector<uint8_t> short_nonce(req.begin(), req.begin() + long(n));
    const size_t auth = n - (8 + 16 + 16);
    short_nonce[auth + 5] = 8;   // a nonce of 8: N_LEN 8 < 16 and no padding after the ciphertext
    // the ciphertext now starts 8 bytes earlier and is 16: the field's room after it is 8 (< N_REQ - N_LEN = 8? equal)
    // N_LEN 8 + extra 8 = 16: allowed by §5.6 — the authentication then fails: NAK
    EXPECT_EQ(nd::nts_answer(short_nonce.data(), n, out.data(), out.size(), s, *k, Now, Now), 48u + 36u);
    short_nonce[auth + 5] = 4;   // N_LEN 4, extra 12: 16, allowed; NAK again
    EXPECT_EQ(nd::nts_answer(short_nonce.data(), n, out.data(), out.size(), s, *k, Now, Now), 48u + 36u);
    // truncated packets: never an answer past the input, no crash
    for (size_t cut = 0; cut < n; ++cut) {
        const size_t m = nd::nts_answer(req.data(), cut, out.data(), out.size(), s, *k, Now, Now);
        EXPECT_LE(m, cut < 48 ? 0 : cut + 48) << cut;
    }
    // a placeholder of another length than the cookie's is not counted
    const size_t p = nd::nts_request(req.data(), req.size(), 1, uid, cookie, 2, c2s);
    std::vector<uint8_t> r(req.begin(), req.begin() + long(p));
    const size_t m = nd::nts_answer(r.data(), p, out.data(), out.size(), s, *k, Now, Now);
    nd::NtsAead s2c;
    s2c.set(15, keys.s2c, 32);
    EXPECT_EQ(nd::nts_read_reply(out.data(), m, uid, s2c)->cookies.size(), 3u);
}

// The client and the server on the loopback: three queries, each answered
// authenticated, the jar back at eight after each; one key exchange
TEST(Nts, ClientAndServer) {
    net::ntp::server srv;
    srv.stratum = 3;
    Served served(srv);
    net::ntp::client c(served.ke_address(), nts_options());
    EXPECT_EQ(c.cookies(), 0u);   // no I/O in the constructor
    for (int i = 0; i < 3; ++i) {
        auto r = c.query();
        ASSERT_TRUE(r) << str(r.error().message()) << " " << str(r.error().path());
        EXPECT_TRUE(r->authenticated);
        EXPECT_EQ(r->stratum, 3);
        EXPECT_EQ(c.cookies(), 8u);
    }
    EXPECT_EQ(reaches([&] { return served.srv.key_exchanges(); }, 1), 1u);
    EXPECT_GE(reaches([&] { return served.srv.answered(); }, 3), 3u);
    // a copy shares the jar
    net::ntp::client copy = c;
    EXPECT_TRUE(copy == c);
    ASSERT_TRUE(copy.query());
    EXPECT_EQ(reaches([&] { return served.srv.key_exchanges(); }, 1), 1u);
    // the one-line form: an exchange of its own
    auto once = net::ntp::query(served.ke_address(), nts_options());
    ASSERT_TRUE(once) << str(once.error().message());
    EXPECT_TRUE(once->authenticated);
    EXPECT_EQ(reaches([&] { return served.srv.key_exchanges(); }, 2), 2u);
    // plain SNTP to the same server still answered, not authenticated
    net::ntp::options plain;
    plain.timeout = 30 * second;
    auto p = net::ntp::query(served.sock.local_endpoint().to_string(), plain);
    ASSERT_TRUE(p);
    EXPECT_FALSE(p->authenticated);
}

// Queries of one client in flight at once take a cookie each
TEST(Nts, ConcurrentQueriesShareTheJar) {
    Served served{net::ntp::server()};
    net::ntp::client c(served.ke_address(), nts_options());
    ASSERT_TRUE(c.query());
    std::vector<async::task<expected<net::ntp::response, io::error>>> qs;
    for (int i = 0; i < 6; ++i) {
        qs.push_back(async::spawn(c.async_query()));
    }
    for (auto& q : qs) {
        auto r = q.wait();
        ASSERT_TRUE(r) << str(r.error().message());
        EXPECT_TRUE(r->authenticated);
    }
    EXPECT_EQ(c.cookies(), 8u);
    EXPECT_LE(served.srv.key_exchanges(), 2u);
}

// The server's cookie keys rotated past the client's cookies: NTS NAK, the
// cookies dropped, one new exchange, then answered
TEST(Nts, NakThenOneNewExchange) {
    net::ntp::server srv;
    Served served(srv);
    net::ntp::client c(served.ke_address(), nts_options());
    ASSERT_TRUE(c.query());
    EXPECT_EQ(reaches([&] { return served.srv.key_exchanges(); }, 1), 1u);
    served.srv.cookie_keys.rotate();
    served.srv.cookie_keys.rotate();
    served.srv.cookie_keys.rotate();   // three periods on: the old key gone
    auto r = c.query();
    ASSERT_TRUE(r) << str(r.error().message());
    EXPECT_TRUE(r->authenticated);
    EXPECT_EQ(reaches([&] { return served.srv.key_exchanges(); }, 2), 2u);
}

// The NTP server's keys replaced under a client holding good cookies: NTS
// NAK, the cookies dropped, one new exchange, NAK again: nts_refused. And
// cookies fresh from an exchange this query made refused at once: refused
// without another exchange (the server takes none of the exchange's cookies)
TEST(Nts, RefusedAfterTheNewExchange) {
    net::ntp::server ke_side;
    auto ntp_socket = net::udp::bind(sgcl::string("127.0.0.1:0")).value();
    const uint16_t port = ntp_socket.local_endpoint().port();
    ke_side.nts_port = port;
    Served ke_served(ke_side, false);
    net::ntp::client c(ke_served.ke_address(), nts_options());
    {
        net::ntp::server ntp_side;
        ntp_side.cookie_keys = ke_side.cookie_keys;   // the same keys: the cookies taken
        auto serving = async::spawn(ntp_side.async_serve(ntp_socket));
        auto r = c.query();
        ASSERT_TRUE(r) << str(r.error().message());
        EXPECT_EQ(c.cookies(), 8u);
        ntp_side.close();
        (void)serving.wait();
    }
    net::ntp::server other;   // keys of its own, on the same port
    auto again = net::udp::bind(sgcl::string("127.0.0.1:" + std::to_string(port))).value();
    auto serving = async::spawn(other.async_serve(again));
    auto r = c.query();
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), net::ntp::errc::nts_refused);
    EXPECT_EQ(reaches([&] { return ke_served.srv.key_exchanges(); }, 2), 2u);
    EXPECT_EQ(c.cookies(), 0u);
    // a new client: its first exchange's cookies refused at once
    net::ntp::client fresh(ke_served.ke_address(), nts_options());
    auto f = fresh.query();
    ASSERT_FALSE(f);
    EXPECT_EQ(f.error().code(), net::ntp::errc::nts_refused);
    EXPECT_EQ(reaches([&] { return ke_served.srv.key_exchanges(); }, 3), 3u);
    other.close();
    (void)serving.wait();
}

// A pool of two servers from one secret: the exchange with one, the queries
// to the other
TEST(Nts, PoolFromOneSecret) {
    const char secret[] = "a secret the pool's servers share";
    auto keys = [&] {
        return net::ntp::cookie_keys::from_secret(span<const byte>(reinterpret_cast<const byte*>(secret), sizeof secret - 1));
    };
    net::ntp::server a;
    a.cookie_keys = keys();
    Served ntp_a(a);
    net::ntp::server b;
    b.cookie_keys = keys();
    b.nts_server = "127.0.0.1";
    b.nts_port = ntp_a.sock.local_endpoint().port();
    Served ke_b(b, false);
    net::ntp::client c(ke_b.ke_address(), nts_options());
    auto r = c.query();
    ASSERT_TRUE(r) << str(r.error().message());
    EXPECT_TRUE(r->authenticated);
    EXPECT_EQ(reaches([&] { return ntp_a.srv.answered(); }, 1), 1u);
    EXPECT_EQ(ke_b.srv.answered(), 0u);
}

// require_nts: a plain request is not answered
TEST(Nts, RequireNts) {
    net::ntp::server srv;
    srv.require_nts = true;
    Served served(srv);
    net::ntp::options plain;
    plain.timeout = 500 * millisecond;   // the outcome is that nothing comes: the wait only ends the test
    auto p = net::ntp::query(served.sock.local_endpoint().to_string(), plain);
    ASSERT_FALSE(p);
    EXPECT_TRUE(p.error().is_timeout());
    net::ntp::client c(served.ke_address(), nts_options());
    ASSERT_TRUE(c.query());
}

// Spoofed answers (another UID, no Authenticator, a bad tag) arrive first and
// are waited past: the query ends at its timeout, never on them
TEST(Nts, SpoofedAnswersWaitedPast) {
    net::ntp::server srv;
    auto fake = net::udp::bind(sgcl::string("127.0.0.1:0")).value();
    srv.nts_port = fake.local_endpoint().port();
    Served served(srv, false);
    std::atomic<int> spoofed{0};
    std::thread t([&] {
        std::vector<uint8_t> in(2048);
        fake.set_read_deadline(sgcl::clock::now() + 60 * second);
        auto d = fake.receive_from(span<byte>(reinterpret_cast<byte*>(in.data()), in.size()));
        if (!d) {
            return;
        }
        // answers echoing the transmit: a plain one, one with a UID of zeros, one with the right UID and a
        // garbage Authenticator
        std::vector<uint8_t> a(in.begin(), in.begin() + 48);
        a[0] = 0x24;
        a[1] = 2;
        std::memcpy(a.data() + 24, in.data() + 40, 8);
        a[40] = 1;
        (void)fake.send_to(span<const byte>(reinterpret_cast<const byte*>(a.data()), a.size()), d->from);
        std::vector<uint8_t> b = a;
        b.insert(b.end(), {0x01, 0x04, 0x00, 0x24});
        b.insert(b.end(), 32, 0);
        (void)fake.send_to(span<const byte>(reinterpret_cast<const byte*>(b.data()), b.size()), d->from);
        std::vector<uint8_t> c = a;
        c.insert(c.end(), in.begin() + 48, in.begin() + 48 + 36);   // the UID echoed
        c.insert(c.end(), {0x04, 0x04, 0x00, 0x28, 0x00, 0x10, 0x00, 0x10});
        c.insert(c.end(), 32, 0x42);
        (void)fake.send_to(span<const byte>(reinterpret_cast<const byte*>(c.data()), c.size()), d->from);
        spoofed = 3;
    });
    auto o = nts_options();
    o.timeout = 2 * second;   // the exchange and the wait: the outcome is the timeout itself
    net::ntp::client c(served.ke_address(), o);
    auto r = c.query();
    t.join();
    EXPECT_EQ(spoofed.load(), 3);
    ASSERT_FALSE(r);
    EXPECT_TRUE(r.error().is_timeout()) << str(r.error().message());
    (void)fake.close();
}

// RFC 8915 §4.2: a key exchange retried after an error waits t = min(10 * 1.5^(n-1), 432000) s after the one
// before (n: the retries since an exchange whose keys were last used with success). A key-exchange server that
// accepts and closes at once: the first query connects; the next at once is refused without connecting; 10 s on
// (the manual clock) the second retry connects; the third waits 15 s, not 14
TEST(Nts, KeyExchangeRetriesBackOff) {
    auto l = net::tcp::listen(sgcl::string("127.0.0.1:0")).value();
    const int port = l.local_endpoint().port();
    std::atomic<int> accepted{0};
    auto acceptor = async::spawn([](net::listener l, std::atomic<int>* n) -> async::task<> {
        for (;;) {
            auto c = co_await l.async_accept();
            if (!c) {
                co_return;
            }
            n->fetch_add(1);
            (void)c->close();
        }
    }(l, &accepted));
    sgcl::async::manual_clock clock;
    clock.install();
    {
        net::ntp::client c(sgcl::string("127.0.0.1:" + std::to_string(port)), nts_options(5));
        // a query: it fails; `connections` the server's accepts after it (an exchange ends after its accept);
        // `refused`: it was refused by the backoff (errc::nts_key_exchange), else the exchange's own error
        auto query = [&](int connections, bool refused) {
            auto r = c.query();
            ASSERT_FALSE(r);
            EXPECT_EQ(accepted.load(), connections);
            if (refused) {
                EXPECT_EQ(r.error().code(), net::ntp::errc::nts_key_exchange) << str(r.error().message());
            }
        };
        query(1, false);
        query(1, true);   // at once: no new connection
        clock.advance(std::chrono::seconds(10));
        query(2, false);
        query(2, true);
        clock.advance(std::chrono::seconds(14));
        query(2, true);
        clock.advance(std::chrono::seconds(1));
        query(3, false);
    }
    clock.uninstall();
    (void)l.close();
    acceptor.wait();
}

// The key exchange's server on raw requests: an unknown critical record
// (Error 0), a bad request (Error 1), no NTPv4 (an empty Next Protocol), no
// AEAD in common (an empty AEAD record); AES-128-GCM-SIV when it is all the
// client offers, with eight cookies of 72 bytes
TEST(Nts, KeServerAnswers) {
    Served served{net::ntp::server()};
    std::string end, next, unknown, aead30;
    nd::nts_ke_put(end, true, 0, nullptr, 0);
    nd::nts_ke_put16(next, true, 1, 0);
    nd::nts_ke_put16(unknown, true, 777, 0);
    nd::nts_ke_put16(aead30, true, 4, 30);
    auto recs = records(raw_exchange(served.ke_address(), next + unknown + aead30 + end));
    ASSERT_EQ(recs.size(), 2u);
    EXPECT_EQ(recs[0].type, 2);
    EXPECT_EQ(recs[0].body, std::string("\x00\x00", 2));
    recs = records(raw_exchange(served.ke_address(), next + end));
    ASSERT_EQ(recs.size(), 2u);
    EXPECT_EQ(recs[0].type, 2);
    EXPECT_EQ(recs[0].body, std::string("\x00\x01", 2));
    std::string other;
    nd::nts_ke_put16(other, true, 1, 0x8001);
    recs = records(raw_exchange(served.ke_address(), other + end));
    ASSERT_EQ(recs.size(), 2u);
    EXPECT_EQ(recs[0].type, 1);
    EXPECT_TRUE(recs[0].body.empty());
    std::string none;
    nd::nts_ke_put16(none, true, 4, 99);
    recs = records(raw_exchange(served.ke_address(), next + none + end));
    ASSERT_EQ(recs.size(), 3u);
    EXPECT_EQ(recs[1].type, 4);
    EXPECT_TRUE(recs[1].body.empty());
    recs = records(raw_exchange(served.ke_address(), next + aead30 + end));
    size_t cookies = 0;
    for (auto& r : recs) {
        if (r.type == 5) {
            ++cookies;
            EXPECT_EQ(r.body.size(), 72u);
            EXPECT_FALSE(r.critical);
        }
        if (r.type == 4) {
            EXPECT_EQ(r.body, std::string("\x00\x1e", 2));
        }
        if (r.type == 7) {
            EXPECT_EQ(uint16_t(uint8_t(r.body[0]) << 8 | uint8_t(r.body[1])), served.sock.local_endpoint().port());
        }
    }
    EXPECT_EQ(cookies, 8u);
    EXPECT_EQ(recs.back().type, 0);
    EXPECT_EQ(reaches([&] { return served.srv.key_exchanges(); }, 1), 1u);
    // a request that never ends: Error 1 when the server's wait ends (10 s); not waited for here
}

// The client against a TLS server without ntske/1: the exchange fails
TEST(Nts, NoAlpnNoExchange) {
    auto l = net::tls::listen(sgcl::string("127.0.0.1:0"), server_tls()).value();   // no ALPN of its own
    auto serving = async::spawn([](net::listener l) -> async::task<> {
        auto c = co_await l.async_accept();
        if (c) {
            sgcl::vector<byte> buf(64);   // an async read keeps its buffer: a managed one
            (void)co_await c->async_read(buf.as_slice());
            (void)c->close();
        }
    }(l));
    net::ntp::client c(sgcl_test::target_of(l), nts_options());
    auto r = c.query();
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), net::ntp::errc::nts_key_exchange);
    (void)l.close();
    serving.wait();
}

// A stop during the key exchange (a TCP peer that never answers the TLS
// handshake): ECANCELED, at once
TEST(Nts, StopDuringTheExchange) {
    Served served{net::ntp::server()};
    async::stop_source stop;
    auto o = nts_options(60);
    o.stop = stop.token();
    net::ntp::client c(served.ke_address(), o);
    stop.request_stop();
    auto r = c.query();
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), std::errc::operation_canceled);
}

TEST(Nts, Boundaries) {
    // a default client: pool.ntp.org, no NTS, nothing asked
    net::ntp::client d;
    EXPECT_TRUE(bool(d));
    EXPECT_EQ(d.cookies(), 0u);
    net::ntp::client e(sgcl::string("127.0.0.1:1"));
    EXPECT_FALSE(d == e);
    // a server address that does not read
    net::ntp::client bad(sgcl::string("[::1"), nts_options(5));
    auto r = bad.query();
    ASSERT_FALSE(r);
    // a key exchange's serve without an identity: EINVAL, nothing bound
    net::ntp::server srv;
    auto s = srv.serve_key_exchange(sgcl::string("127.0.0.1:0"));
    ASSERT_FALSE(s);
    EXPECT_EQ(s.error().code(), std::errc::invalid_argument);
    EXPECT_EQ(srv.key_exchanges(), 0u);
    // a closed server's key exchange ends with server_closed
    net::ntp::server closed;
    closed.nts_tls = server_tls();
    closed.close();
    auto l = net::tcp::listen(sgcl::string("127.0.0.1:0")).value();
    auto k = closed.serve_key_exchange(l);
    ASSERT_FALSE(k);
    EXPECT_EQ(k.error().code(), net::errc::server_closed);
    // NtsAead keys of the wrong length, an AEAD not offered
    nd::NtsAead a;
    uint8_t key[32] = {};
    EXPECT_FALSE(a.set(15, key, 16));
    EXPECT_FALSE(a.set(30, key, 32));
    EXPECT_FALSE(a.set(99, key, 0));
    EXPECT_FALSE(a.ready());
    std::vector<uint8_t> buf(64);
    EXPECT_EQ(nd::nts_request(buf.data(), buf.size(), 1, key, std::string(16, 'c'), 0, a), 0u);   // not keyed
    ASSERT_TRUE(a.set(15, key, 32));
    EXPECT_EQ(nd::nts_request(buf.data(), buf.size(), 1, key, std::string(16, 'c'), 0, a), 0u);   // no room
}

// chrony 4.9 as the NTS server (chronyd -U: unprivileged, the clock not
// touched): our client's key exchange and authenticated query
TEST(NtsInterop, ChronyServerOurClient) {
    if (!have_chronyd()) {
        GTEST_SKIP() << "no chronyd";
    }
    sgcl_test::TempDir dir("nts-chrony");
    const int ntp_port = free_port(false), ke_port = free_port(true);
    {
        std::ofstream conf(dir.path() / "server.conf");
        conf << "port " << ntp_port << "\nntsport " << ke_port << "\nntsservercert " << testdata("ecdsa.pem") << "\nntsserverkey " << testdata("ecdsa.key")
             << "\nlocal stratum 3\nallow 127.0.0.1\nbindaddress 127.0.0.1\nbindaddress ::1\ncmdport 0\npidfile " << (dir.path() / "chronyd.pid").string()
             << "\nntsdumpdir " << dir.path().string() << "\n";
    }
    test_helpers::helper_process chronyd("chronyd -U -x -d -f '" + (dir.path() / "server.conf").string() + "' 2>&1", test_helpers::ServeCap);
    ASSERT_TRUE(chronyd);
    // its key exchange's port open: waited for, a minute at most. The probe
    // is half-closed and read until chronyd closes it before the key
    // exchange starts (a wait on that condition, 30 s at most): chronyd
    // 4.9's NTS-KE helper process sometimes drops a second connection that
    // comes right behind the first, with a reset or an end of stream before
    // its ServerHello, and the key exchange is that second connection. Run
    // alone with the probe closed at once, 25 of 400 failed ("unexpected end
    // of stream", "Connection reset by peer"); with this wait 0 of 400
    // (probe report probe-nts-load, 2026-10-30).
    bool up = false;
    for (int i = 0; i < 600 && !up; ++i) {
        auto t = net::tcp::connect(sgcl::string("127.0.0.1:" + std::to_string(ke_port)));
        up = bool(t);
        if (t) {
            t->set_deadline(sgcl::clock::now() + 30 * second);
            (void)t->close_write();
            byte buf[64];
            for (;;) {
                auto r = t->read(buf);
                if (!r || *r == 0) {
                    break;   // chronyd's end of the probe
                }
            }
            (void)t->close();
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }
    ASSERT_TRUE(up) << chronyd.note();
    // chronyd listens on the addresses it is bound to alone. A limit of the
    // oracle: chronyd ends every NTS-KE session 2.0 s after its accept,
    // whatever the client does, so a stall of our client's exchange near 2 s
    // (extreme load) would fail here too; the exchange takes 3.3-6 ms.
    net::ntp::client c(sgcl::string("127.0.0.1:" + std::to_string(ke_port)), nts_options());
    for (int i = 0; i < 3; ++i) {
        auto r = c.query();
        ASSERT_TRUE(r) << str(r.error().message()) << " " << str(r.error().path());
        EXPECT_TRUE(r->authenticated);
        EXPECT_EQ(r->stratum, 3);
        EXPECT_EQ(c.cookies(), 8u);
    }
}

// chronyd -Q (a client that prints the offset and ends) of our server: its
// key exchange, AEAD and cookies taken, its query answered and accepted
TEST(NtsInterop, OurServerChronyClient) {
    if (!have_chronyd()) {
        GTEST_SKIP() << "no chronyd";
    }
    net::ntp::server srv;
    srv.stratum = 2;
    Served served(srv);
    sgcl_test::TempDir dir("nts-chrony-client");
    {
        std::ofstream conf(dir.path() / "client.conf");
        conf << "server 127.0.0.1 port " << served.sock.local_endpoint().port() << " nts ntsport " << served.ke.local_endpoint().port()
             << " iburst maxsamples 1\nntstrustedcerts " << testdata("ca.pem") << "\ncmdport 0\npidfile " << (dir.path() / "client.pid").string() << "\n";
    }
    // chronyd checks the certificate's name against the server's: 127.0.0.1 is
    // in the test certificate's SANs. Its own -t 60 ends it; the query's cap
    // of 120 s is the net behind it
    test_helpers::helper_process chronyd("chronyd -Q -t 60 -f '" + (dir.path() / "client.conf").string() + "' 2>&1", test_helpers::QueryCap);
    ASSERT_TRUE(chronyd);
    std::string line, all;
    bool ok = false;
    while (chronyd.read_line(line)) {
        all += line + "\n";
        ok = ok || line.find("System clock wrong by") != std::string::npos;
    }
    EXPECT_TRUE(ok) << all << chronyd.note();
    EXPECT_GE(reaches([&] { return served.srv.key_exchanges(); }, 1), 1u);
    EXPECT_GE(reaches([&] { return served.srv.answered(); }, 1), 1u);
}

namespace {
    std::atomic<int> ke_clock_calls = {0};
}

// The program's clock that throws while a key exchange's cookies are sealed,
// both kinds: that exchange is answered an Error record, Internal Server
// Error (RFC 8915 §4.1.3, code 2), and End, then closed; on_error is told
// once an exchange, nothing is counted in key_exchanges, and the next
// exchange gets its cookies; on_unhandled hears nothing. Before, the
// connection was closed without an answer and the exception went on to
// on_unhandled (DESIGN 1144), whose default handler ends the process (DESIGN
// 1244)
TEST(Nts, AThrowingClockAnswersInternalServerError) {
    hook_throw::CountUnhandled unhandled;
    tracked_ptr log = make_tracked<hook_throw::Log>();
    ke_clock_calls.store(0);
    net::ntp::server srv;
    srv.clock = []() -> int64_t {
        const int n = ke_clock_calls.fetch_add(1);
        if (n < 2) {
            hook_throw::raise(hook_throw::kinds[n]);
        }
        return int64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::system_clock::now().time_since_epoch()).count());
    };
    srv.nts_tls = server_tls();
    hook_throw::tell_into(srv, log);
    auto ke = net::tcp::listen(sgcl::string("127.0.0.1:0")).value();
    auto exchanging = async::spawn(srv.async_serve_key_exchange(ke));
    struct Stop {   // the server closed however the test ends
        net::ntp::server& srv;
        async::task<expected<void, io::error>>& exchanging;
        ~Stop() {
            srv.close();
            (void)exchanging.wait();
        }
    } stop{srv, exchanging};
    const sgcl::string address = sgcl_test::target_of(ke);
    std::string end, next, aead30, internal;
    nd::nts_ke_put(end, true, 0, nullptr, 0);
    nd::nts_ke_put16(next, true, 1, 0);
    nd::nts_ke_put16(aead30, true, 4, 30);
    nd::nts_ke_put16(internal, true, 2, 2);   // Error (type 2), critical: Internal Server Error (code 2)
    const std::string request = next + aead30 + end;
    auto cfg = client_tls();
    cfg.alpn = {sgcl::string("ntske/1")};
    cfg.min_version = net::tls::version::tls13;
    // The exchange's whole answer, read to the server's end (30 s a net:
    // RULES tests under load)
    auto exchange = [&]() -> std::string {
        auto c = net::tls::connect(address, cfg);
        EXPECT_TRUE(c) << str(c.error().message());
        if (!c) {
            return "";
        }
        c->set_deadline(sgcl::clock::now() + 30 * second);
        EXPECT_TRUE(c->write(span<const byte>(reinterpret_cast<const byte*>(request.data()), request.size())));
        std::string got;
        char buf[4096];
        for (;;) {
            auto r = c->read(span<byte>(reinterpret_cast<byte*>(buf), sizeof buf));
            if (!r || *r == 0) {
                EXPECT_TRUE(r || !r.error().is_timeout()) << str(r.error().message());
                break;
            }
            got.append(buf, *r);
        }
        (void)c->close();
        return got;
    };
    for (size_t i = 0; i < 2; ++i) {
        EXPECT_EQ(exchange(), internal + end) << i;
        ASSERT_TRUE(test_wait::eventually([&] { return log->size() == i + 1; })) << i;
        EXPECT_TRUE(hook_throw::told(log->at(i), hook_throw::kinds[i])) << log->at(i);
        EXPECT_NE(log->at(i).find("the clock, for a key exchange of 127.0.0.1:"), std::string::npos) << log->at(i);
    }
    EXPECT_EQ(srv.key_exchanges(), 0u);
    const std::string good = exchange();
    EXPECT_EQ(good.substr(0, next.size()), next);   // the answer's records, cookies among them
    EXPECT_TRUE(test_wait::eventually([&] { return srv.key_exchanges() == 1; }));
    EXPECT_EQ(log->size(), 2u);
    EXPECT_EQ(hook_throw::unhandled.load(), 0);
}
