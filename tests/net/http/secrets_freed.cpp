//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The Authorization a client sends, as a secret (RULES 3.17, DESIGN 1033):
// request::set_authorization, set_bearer_token and set_basic_auth keep the
// value apart from the fields; the client's own credentials (after a 401,
// a URL's user:password@), an oauth2 token source and a proxy's
// credentials (a forwarded request's Proxy-Authorization, a tunnel's
// CONNECT) go the same way. The bytes that carry it on the wire (the
// HTTP/1.1 head, the HTTP/2 HEADERS block, the CONNECT) are built at their
// size in wiping storage, or encoded with no growth and sent in place, and
// zeroed once written. The freed-block watch (tests/net/ssh/freed_watch.h,
// every thread's operator delete) looks for the secret's forms: the token
// or the password, the base64 of user:password, and the HPACK Huffman code
// of the whole value; the managed pages are scanned after (but where the
// program's own URL or proxy URL holds the password, as the url page
// says). The peers are the test's own on this thread, raw sockets reading
// into buffers zeroed after (an sgcl server would keep the value in its
// head). On 2a30b3ac8 every case left the value in freed blocks: the head's
// std::string grown by appends, the HPACK scratch and the machine's output,
// the CONNECT's string, set_basic_auth's and the hook's managed strings.
#include <sgcl/async/async.h>
#include <sgcl/async/blocking.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/reverse_proxy.h>
#include <sgcl/net/http/server.h>
#include <sgcl/net/http/test.h>
#include <sgcl/net/oauth2/oauth2.h>
#include <sgcl/net/oidc/oidc.h>
#include <sgcl/net/webdav/client.h>
#include <sgcl/net/socket.h>
#include <src/net/http/detail/h2/hpack.h>
#include <src/net/http/detail/h2/transport.h>
#include <tests/common/eventually.h>
#include <tests/managed_scan.h>
#include <tests/net/ssh/freed_watch.h>
#include <tests/types.h>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstring>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

using namespace sgcl;
using sgcl_ssh_test::FreedPatterns;
using sgcl_ssh_test::FreedWatch;
using sgcl_ssh_test::freed_watch_works;

namespace {
    // A secret of n characters of letters and digits, distinctive in every
    // 32-byte window
    std::string secret_of(size_t n, size_t seed) {
        std::string p;
        p.reserve(n + 4);   // once: no growth leaves a piece of it in a freed block a later allocation reuses
        for (size_t i = 0; p.size() < n; ++i) {
            p += char('A' + (i * 7 + 3 + seed) % 26);
            p += char('a' + (i * 11 + 5 + seed) % 26);
            p += char('0' + (i * 3 + 1 + seed) % 10);
            p += char('a' + (i * 5 + 2 + seed + i / 26) % 26);
        }
        p.resize(n);
        return p;
    }

    // RFC 4648 §4 by the table of its §4, written here: the form Basic's
    // value takes (RFC 7617 §2)
    std::string base64_of(std::string_view s) {
        static constexpr char A[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        std::string out;
        size_t i = 0;
        for (; i + 3 <= s.size(); i += 3) {
            const uint32_t v = uint32_t(uint8_t(s[i])) << 16 | uint32_t(uint8_t(s[i + 1])) << 8 | uint8_t(s[i + 2]);
            out += A[v >> 18];
            out += A[(v >> 12) & 63];
            out += A[(v >> 6) & 63];
            out += A[v & 63];
        }
        if (s.size() - i == 1) {
            const uint32_t v = uint32_t(uint8_t(s[i])) << 16;
            out += A[v >> 18];
            out += A[(v >> 12) & 63];
            out += "==";
        } else if (s.size() - i == 2) {
            const uint32_t v = uint32_t(uint8_t(s[i])) << 16 | uint32_t(uint8_t(s[i + 1])) << 8;
            out += A[v >> 18];
            out += A[(v >> 12) & 63];
            out += A[(v >> 6) & 63];
            out += '=';
        }
        return out;
    }

    // The value as HPACK's Huffman code writes it (RFC 7541 §5.2,
    // Appendix B; the table of the library's, held to the RFC's by
    // tests/net/http/hpack.cpp): what the HEADERS block carries when it is
    // shorter than the text, as it is for these values
    std::string huffman_of(std::string_view v) {
        std::string out;
        net::http::detail::h2::huffman_encode(out, v);
        return out;
    }

    void add_windows(FreedPatterns& p, const std::string& s) {
        p.add_windows(s.data(), s.size(), 32, 16);
    }

    std::vector<managed_scan::bytes_t> managed_windows(const std::vector<std::string>& forms) {
        std::vector<managed_scan::bytes_t> w;
        for (const std::string& s : forms) {
            for (size_t at = 0; at + 32 <= s.size(); at += 16) {
                w.emplace_back(s.begin() + std::ptrdiff_t(at), s.begin() + std::ptrdiff_t(at + 32));
            }
        }
        return w;
    }

    span<byte> room(uint8_t* p, size_t n) {
        return span<byte>(reinterpret_cast<byte*>(p), n);
    }

    span<const byte> span_of(std::string_view s) {
        return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
    }

    bool holds(const uint8_t* in, size_t n, std::string_view text) {
        return std::string_view(reinterpret_cast<const char*>(in), n).find(text) != std::string_view::npos;
    }

    // The bytes of one HTTP/1.1 head, to its blank line, appended at n
    bool read_head(const net::connection& c, uint8_t* in, size_t cap, size_t& n) {
        const size_t from = n;
        while (n < cap) {
            if (std::string_view(reinterpret_cast<const char*>(in) + from, n - from).find("\r\n\r\n") != std::string_view::npos) {
                return true;
            }
            auto r = c.read(room(in + n, cap - n));
            if (!r || *r == 0) {
                return false;
            }
            n += *r;
        }
        return false;
    }

    // An HTTP/2 server by prior knowledge, by hand (RFC 9113 §3.4, §6):
    // the client's preface and frames read until the HEADERS of stream 1
    // end (END_HEADERS, on it or a CONTINUATION), our SETTINGS and its ACK
    // written, then a HEADERS of :status 200 ending the stream (0x88: the
    // static table's 8th entry, RFC 7541 Appendix A). The bytes read stay
    // in `in`, n of them
    bool h2_answer(const net::connection& c, uint8_t* in, size_t cap, size_t& n) {
        const uint8_t settings[] = {0, 0, 0, 4, 0, 0, 0, 0, 0};
        if (!c.write(span<const byte>(reinterpret_cast<const byte*>(settings), sizeof settings))) {
            return false;
        }
        size_t at = 24;   // past the preface
        bool acked = false;
        for (;;) {
            while (n < at + 9 || n < at + 9 + (size_t(in[at]) << 16 | size_t(in[at + 1]) << 8 | in[at + 2])) {
                if (n == cap) {
                    return false;
                }
                auto r = c.read(room(in + n, cap - n));
                if (!r || *r == 0) {
                    return false;
                }
                n += *r;
            }
            const size_t len = size_t(in[at]) << 16 | size_t(in[at + 1]) << 8 | in[at + 2];
            const uint8_t type = in[at + 3];
            const uint8_t flags = in[at + 4];
            if (type == 4 && !(flags & 1) && !acked) {
                const uint8_t ack[] = {0, 0, 0, 4, 1, 0, 0, 0, 0};
                (void)c.write(span<const byte>(reinterpret_cast<const byte*>(ack), sizeof ack));
                acked = true;
            }
            at += 9 + len;
            if ((type == 1 || type == 9) && (flags & 4)) {
                break;
            }
        }
        const uint8_t ok[] = {0, 0, 1, 1, 5, 0, 0, 0, 1, 0x88};   // HEADERS, END_STREAM | END_HEADERS, stream 1
        return bool(c.write(span<const byte>(reinterpret_cast<const byte*>(ok), sizeof ok)));
    }

    struct Outcome {
        bool heard = false;   // the peer read the secret in one of its forms
        bool ok = false;      // the client's result as the case wants it
        size_t blocks = 0;
        size_t seen = 0;
        std::string last;
        size_t managed = 0;
    };

    // One exchange: `send` started (a task the client runs), `serve` the
    // peer's side on this thread, given the accepted connection, its bytes
    // in `in`; the watch over all of it and, where `scan`, the managed
    // pages after
    template<class Send, class Serve>
    Outcome exchange(const net::listener& l, const FreedPatterns& p, std::vector<managed_scan::bytes_t> managed, bool scan, Send send, Serve serve) {
        Outcome out;
        std::vector<uint8_t> in(1 << 20);
        auto run = [&] {
            FreedWatch w(p);
            {
                auto sent = async::spawn(send());
                auto c = l.accept();
                if (c) {
                    c->set_read_deadline(sgcl::clock::now() + std::chrono::seconds(30));
                    size_t n = 0;
                    out.heard = serve(*c, in.data(), in.size(), n);
                    crypto::detail::secure_zero(in.data(), in.size());
                }
                out.ok = sent.wait();
                if (c) {
                    (void)c->close();
                }
            }
            w.stop();
            out.blocks = FreedWatch::blocks();
            out.seen = FreedWatch::seen();
            out.last = FreedWatch::last();
        };
        if (scan) {
            out.managed = managed_scan::found_after(managed, run);
        } else {
            run();
        }
        return out;
    }

    sgcl::string url_of(const net::listener& l, std::string_view userinfo = "", std::string_view scheme = "http") {
        return sgcl::string(std::string(scheme) + "://" + std::string(userinfo) + "127.0.0.1:" + std::to_string(l.local_endpoint().port()) + "/me");
    }

    // The peer of a request: over HTTP/1.1 its head read, then 200 "ok";
    // over HTTP/2 h2_answer; true when what it read held one of the forms
    struct Peer {
        bool h2;
        std::vector<std::string> forms;

        bool operator()(const net::connection& c, uint8_t* in, size_t cap, size_t& n) const {
            if (h2 ? !h2_answer(c, in, cap, n) : !read_head(c, in, cap, n)) {
                return false;
            }
            bool heard = false;
            for (const std::string& f : forms) {
                heard = heard || holds(in, n, f);
            }
            if (!h2) {
                (void)c.write(span_of("HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok"));
            }
            return heard;
        }
    };

    Peer h1_peer(std::vector<std::string> forms) {
        return Peer{false, std::move(forms)};
    }

    Peer h2_peer(std::vector<std::string> forms) {
        return Peer{true, std::move(forms)};
    }

    // The client's task: the request sent, its body read; true for a 200
    // "ok". The request's own Authorization set empty once sent: the
    // page's way to zero it now, not when the request is collected
    async::task<bool> fetch(net::http::client c, net::http::request r) {
        auto res = co_await c.async_send(r);
        r.set_authorization(string_view());
        if (!res) {
            co_return false;
        }
        const bool ok = res->status() == 200;
        (void)co_await res->async_text();
        co_return ok;
    }

    net::http::client client_of(bool h2) {
        net::http::client c;
        c.proxy = net::http::proxy();
        c.h2c = h2;
        c.timeout = std::chrono::seconds(30);
        return c;
    }

    void expect_clean(const Outcome& o, const char* what, bool scan = true) {
        EXPECT_TRUE(o.heard) << what << ": the peer did not read the credential";
        EXPECT_TRUE(o.ok) << what << ": the request failed";
        EXPECT_GT(o.seen, 0u) << what;
        EXPECT_EQ(o.blocks, 0u) << what << ": a plain block freed with the credential in a form: " << o.last;
        if (scan) {
            EXPECT_EQ(o.managed, 0u) << what << ": the credential in managed memory after the exchange";
        }
    }
}

// set_authorization, set_bearer_token and set_basic_auth over HTTP/1.1 and
// HTTP/2: the head or the HEADERS block zeroed once written, the request's
// own copy set empty before the scan (the page's way to zero it now)
TEST(HttpSecretsFreed, TheRequestsOwnAuthorizationLeavesNothingBehind) {
    if (!freed_watch_works()) {
        GTEST_SKIP() << "operator delete is not memory_meter_new.cpp's in this build (a sanitizer, Windows)";
    }
    const std::string token = secret_of(96, 1);
    const std::string password = secret_of(96, 2);
    const std::string bearer = "Bearer " + token;
    const std::string pair_b64 = base64_of("ann:" + password);
    const std::string basic = "Basic " + pair_b64;
    FreedPatterns p;
    add_windows(p, token);
    add_windows(p, password);
    add_windows(p, pair_b64);
    add_windows(p, huffman_of(bearer));
    add_windows(p, huffman_of(basic));
    ASSERT_FALSE(p.full());
    const auto managed = managed_windows({token, password, pair_b64, huffman_of(bearer), huffman_of(basic)});
    ASSERT_EQ(managed_scan::patterns_found(managed), 0u) << "a credential in managed memory before the exchanges";
    auto l = net::tcp::listen("127.0.0.1:0");
    ASSERT_TRUE(l);
    for (const bool h2 : {false, true}) {
        const char* proto = h2 ? "HTTP/2" : "HTTP/1.1";
        for (int form = 0; form < 3; ++form) {
            const char* what[] = {"set_authorization", "set_bearer_token", "set_basic_auth"};
            const std::vector<std::string> heard = form == 2 ? std::vector<std::string>{pair_b64, huffman_of(basic)}
                                                             : std::vector<std::string>{token, huffman_of(bearer)};
            Outcome o = exchange(*l, p, managed, true,
                                 [&] {
                                     net::http::request r("GET", url_of(*l));
                                     if (form == 0) {
                                         r.set_authorization(crypto::secret_text(std::string_view(bearer)));
                                     } else if (form == 1) {
                                         r.set_bearer_token(crypto::secret_text(std::string_view(token)));
                                     } else {
                                         r.set_basic_auth("ann", password);
                                     }
                                     return fetch(client_of(h2), r);
                                 },
                                 h2 ? h2_peer(heard) : h1_peer(heard));
            expect_clean(o, (std::string(proto) + " " + what[form]).c_str());
        }
    }
    (void)l->close();
}

namespace {
    // The client's task for a send that must fail (a proxy that answers
    // CONNECT 407): true when it failed
    async::task<bool> fetch_refused(net::http::client c, net::http::request r) {
        auto res = co_await c.async_send(r);
        co_return !res.has_value();
    }
}

// The client's credentials answering a 401 (HTTP/1.1, the challenge and the
// answer on one connection), a URL's user:password@ sent at once (both
// protocols; the URL keeps its text, so no managed scan), and an oauth2
// token source's bearer (both protocols)
TEST(HttpSecretsFreed, TheClientsCredentialsLeaveNothingBehind) {
    if (!freed_watch_works()) {
        GTEST_SKIP() << "operator delete is not memory_meter_new.cpp's in this build (a sanitizer, Windows)";
    }
    const std::string token = secret_of(96, 3);
    const std::string password = secret_of(96, 4);
    const std::string bearer = "Bearer " + token;
    const std::string pair_b64 = base64_of("ann:" + password);
    const std::string basic = "Basic " + pair_b64;
    FreedPatterns p;
    add_windows(p, token);
    add_windows(p, password);
    add_windows(p, pair_b64);
    add_windows(p, huffman_of(bearer));
    add_windows(p, huffman_of(basic));
    ASSERT_FALSE(p.full());
    const auto managed = managed_windows({token, password, pair_b64, huffman_of(bearer), huffman_of(basic)});
    ASSERT_EQ(managed_scan::patterns_found(managed), 0u) << "a credential in managed memory before the exchanges";
    // A token source keeps its token for its life, zeroed when its state
    // dies in the sweep (oauth2.h), which the parked scan does not reach:
    // there the scan looks for what the exchange alone makes, the value
    // with its "Bearer " and its HPACK code
    const auto managed_bearer = managed_windows({bearer.substr(0, 32), huffman_of(bearer)});
    auto l = net::tcp::listen("127.0.0.1:0");
    ASSERT_TRUE(l);
    {
        // the 401 first, then the request again with Basic
        net::http::client c = client_of(false);
        c.credentials = net::http::credentials{sgcl::string("ann"), crypto::secret_text(std::string_view(password))};
        auto second = h1_peer({pair_b64});   // made before the watch: its copy of the pattern is the test's
        Outcome o = exchange(*l, p, managed, true, [&] { return fetch(c, net::http::request("GET", url_of(*l))); },
                             [&](const net::connection& conn, uint8_t* in, size_t cap, size_t& n) {
                                 if (!read_head(conn, in, cap, n) || holds(in, n, pair_b64)) {
                                     return false;   // the first request asks without credentials
                                 }
                                 (void)conn.write(span_of("HTTP/1.1 401 Unauthorized\r\nWWW-Authenticate: Basic realm=\"r\"\r\nContent-Length: 0\r\n\r\n"));
                                 n = 0;
                                 return second(conn, in, cap, n);
                             });
        c.credentials = nullopt;
        expect_clean(o, "HTTP/1.1 credentials after a 401");
    }
    for (const bool h2 : {false, true}) {
        const char* proto = h2 ? "HTTP/2" : "HTTP/1.1";
        const sgcl::string with_userinfo = url_of(*l, "ann:" + password + "@");   // made before the watch: the test's text
        Outcome o = exchange(*l, p, managed, false,
                             [&] { return fetch(client_of(h2), net::http::request("GET", with_userinfo)); },
                             h2 ? h2_peer({pair_b64, huffman_of(basic)}) : h1_peer({pair_b64}));
        expect_clean(o, (std::string(proto) + " a URL's user:password@").c_str(), false);
        net::oauth2::config cfg;
        cfg.client_id = sgcl::string("c");
        net::oauth2::token t;
        t.access_token = crypto::secret_text(std::string_view(token));
        Outcome b = exchange(*l, p, managed_bearer, true,
                             [&] { return fetch(cfg.source(t).client(client_of(h2)), net::http::request("GET", url_of(*l))); },
                             h2 ? h2_peer({token, huffman_of(bearer)}) : h1_peer({token}));
        t.access_token.clear();
        expect_clean(b, (std::string(proto) + " an oauth2 token source").c_str());
    }
    (void)l->close();
}

// A proxy's credentials (proxy.h): a forwarded http:// request's
// Proxy-Authorization and a tunnel's CONNECT (the proxy answers 407: the
// CONNECT went, the send fails). The proxy's URL is the program's text and
// keeps the password: no managed scan
TEST(HttpSecretsFreed, AProxysCredentialsLeaveNothingBehind) {
    if (!freed_watch_works()) {
        GTEST_SKIP() << "operator delete is not memory_meter_new.cpp's in this build (a sanitizer, Windows)";
    }
    const std::string password = secret_of(96, 5);
    const std::string pair_b64 = base64_of("pu:" + password);
    FreedPatterns p;
    add_windows(p, password);
    add_windows(p, pair_b64);
    ASSERT_FALSE(p.full());
    auto l = net::tcp::listen("127.0.0.1:0");
    ASSERT_TRUE(l);
    const sgcl::string proxy_url("http://pu:" + password + "@127.0.0.1:" + std::to_string(l->local_endpoint().port()));
    auto through = [&] {
        net::http::client c = client_of(false);
        c.proxy = net::http::proxy(proxy_url);
        return c;
    };
    Outcome forwarded = exchange(*l, p, {}, false, [&] { return fetch(through(), net::http::request("GET", "http://198.51.100.7/x")); },
                                 h1_peer({pair_b64}));
    expect_clean(forwarded, "a forwarded request's Proxy-Authorization", false);
    Outcome tunnel = exchange(*l, p, {}, false, [&] { return fetch_refused(through(), net::http::request("GET", "https://198.51.100.7/x")); },
                              [&](const net::connection& conn, uint8_t* in, size_t cap, size_t& n) {
                                  const bool heard = read_head(conn, in, cap, n) && holds(in, n, "CONNECT ") && holds(in, n, pair_b64);
                                  (void)conn.write(span_of("HTTP/1.1 407 Proxy Authentication Required\r\nContent-Length: 0\r\n\r\n"));
                                  return heard;
                              });
    expect_clean(tunnel, "a tunnel's CONNECT", false);
    (void)l->close();
}

// --- the library's own requests (DESIGN 1033, review round 1, D3) -----------------------------

namespace {
    // A raw HTTP/1.1 peer answering one request with `body` as JSON: true
    // when the head held one of the forms
    auto json_peer(std::vector<std::string> forms, std::string body) {
        return [forms, body](const net::connection& c, uint8_t* in, size_t cap, size_t& n) {
            if (!read_head(c, in, cap, n)) {
                return false;
            }
            bool heard = false;
            for (const std::string& f : forms) {
                heard = heard || holds(in, n, f);
            }
            const std::string answer = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
            (void)c.write(span_of(answer));
            return heard;
        };
    }

    async::task<bool> token_of(net::oauth2::config c) {
        auto t = co_await c.async_client_credentials();
        co_return t.has_value();
    }

    async::task<bool> userinfo_of(net::oidc::provider p, net::oauth2::token t) {
        auto v = co_await p.async_userinfo(std::move(t), sgcl::string("alice"));
        co_return v.has_value();
    }

    async::task<bool> read_of(net::webdav::client d) {
        auto r = co_await d.async_read(sgcl::string("/a.txt"));
        co_return r.has_value();
    }
}

// The requests the library builds, sends and drops set their secret empty
// once sent (RULES 3.17: held no longer than its use, never left to the
// sweep): short credentials, whose value lies inline in the request's
// managed state, so a request left holding it shows to the managed scan
// with the collector parked. oauth2's client_credentials with
// client_secret_basic (a 20-character secret: "Basic " and 32 base64
// characters), oidc's userinfo (a 40-character token: "Bearer " and it),
// webdav's client (its state keeps the Basic value for the client's life
// by its page: exactly that one copy left). On 788b07b44 each request kept
// its copy until collected.
TEST(HttpSecretsFreed, TheLibrarysOwnRequestsLeaveNothingBehind) {
    if (!freed_watch_works()) {
        GTEST_SKIP() << "operator delete is not memory_meter_new.cpp's in this build (a sanitizer, Windows)";
    }
    auto l = net::tcp::listen("127.0.0.1:0");
    ASSERT_TRUE(l);
    const std::string at = "http://127.0.0.1:" + std::to_string(l->local_endpoint().port());
    {
        const std::string secret = secret_of(20, 7);
        const std::string b64 = base64_of("cid:" + secret);
        FreedPatterns p;
        add_windows(p, b64);
        ASSERT_FALSE(p.full());
        const auto managed = managed_windows({b64, "Basic " + b64});
        ASSERT_EQ(managed_scan::patterns_found(managed), 0u) << "the credential in managed memory before the request";
        net::oauth2::config cfg;
        cfg.client_id = sgcl::string("cid");
        cfg.client_secret = crypto::secret_text(std::string_view(secret));
        cfg.auth = net::oauth2::client_auth::basic;
        cfg.endpoints.token = sgcl::string(at + "/token");
        cfg.http = client_of(false);
        Outcome o = exchange(*l, p, managed, true, [&] { return token_of(cfg); },
                             json_peer({b64}, R"({"access_token":"at-1","token_type":"Bearer","expires_in":3600})"));
        expect_clean(o, "oauth2 client_credentials, client_secret_basic");
    }
    {
        // the discovery document from a server of the library's, before the
        // watch; the userinfo endpoint the raw peer
        net::http::server disc;
        tracked_ptr<sgcl::string> issuer = make_tracked<sgcl::string>();
        const std::string userinfo = at + "/userinfo";
        disc.route("GET /.well-known/openid-configuration", [issuer, userinfo](net::http::request, net::http::response_writer w) {
            w.set_header("Content-Type", "application/json");
            w.write(sgcl::string("{\"issuer\":\"" + std::string(issuer->as_string_view()) + "\",\"jwks_uri\":\"" + std::string(issuer->as_string_view())
                                 + "/jwks\",\"userinfo_endpoint\":\"" + userinfo + "\"}"));
        });
        net::http::test_server ts(disc);
        *issuer = ts.url();
        auto prov = net::oidc::provider::discover(ts.url(), client_of(false));
        ASSERT_TRUE(prov) << prov.error().message();
        const std::string token = secret_of(40, 8);
        const std::string bearer = "Bearer " + token;
        FreedPatterns p;
        add_windows(p, bearer);
        ASSERT_FALSE(p.full());
        const auto managed = managed_windows({bearer.substr(0, 32)});   // the request's form ("Bearer " first): the token's own copies are the test's
        ASSERT_EQ(managed_scan::patterns_found(managed), 0u);
        Outcome o = exchange(*l, p, managed, true,
                             [&] {
                                 net::oauth2::token t;
                                 t.access_token = crypto::secret_text(std::string_view(token));
                                 return userinfo_of(*prov, std::move(t));
                             },
                             json_peer({bearer}, R"({"sub":"alice"})"));
        expect_clean(o, "oidc userinfo");
        ts.close();
    }
    {
        const std::string password = secret_of(20, 9);
        const std::string basic = "Basic " + base64_of("alice:" + password);
        const managed_scan::bytes_t value(basic.begin(), basic.end());
        FreedPatterns p;
        add_windows(p, basic);
        ASSERT_FALSE(p.full());
        net::webdav::client dav(at + "/dav/", client_of(false), {.user = sgcl::string("alice"), .password = crypto::secret_text(std::string_view(password))});
        Outcome o;
        const size_t copies = managed_scan::occurrences_after(value, [&] {
            o = exchange(*l, p, {}, false, [&] { return read_of(dav); },
                         [&](const net::connection& c, uint8_t* in, size_t cap, size_t& n) {
                             const bool heard = read_head(c, in, cap, n) && holds(in, n, basic);
                             (void)c.write(span_of("HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok"));
                             return heard;
                         });
        });
        expect_clean(o, "webdav", false);
        EXPECT_EQ(copies, 1u) << "webdav: the client's own copy and no other (the request's set empty once sent)";
    }
    (void)l->close();
}

// --- the HTTP/2 pump's last drain (DESIGN 1033, review round 1, D4) ---------------------------

namespace {
    namespace h2 = net::http::detail::h2;

    // The value of the secret block the hook opens; a block of its own
    // that writes the value as it is (never sent: the stream is refused)
    std::string drained_value;
    std::atomic<int> drained_runs{0};
    std::atomic<int> drained_opened{0};

    struct SecretBlock final : h2::FieldBlock {
        void encode(h2::Encoder&, h2::Bytes& out) const noexcept override {
            out.append(drained_value);
        }
    };

    // The pump's last drain done (its write failed): a secret stream opened
    // now would queue a room nobody takes or zeroes
    void open_after_drain(h2::ClientH2& h) {
        SecretBlock block;
        block.secret = true;
        block.bound = drained_value.size();
        tracked_ptr<h2::ClientStream> st = make_tracked<h2::ClientStream>(tracked_ptr<h2::StreamOwner>(&h));
        if (h.open(st, block, true)) {
            ++drained_opened;
        }
        ++drained_runs;
    }
}

// After the pump's last drain no stream opens: the drain and the refusal
// under one lock. A connection whose write side is closed: the pump's
// first write fails, it closes the connection and drains, and the test's
// hook opens a secret stream at once, racing the reader's leave (which
// the close wakes); refused every time, and no copy of the block left in
// managed memory. Without the refusal (788b07b44) an open there queued its
// room for nobody whenever the reader came later.
TEST(HttpSecretsFreed, NoSecretStreamOpensAfterThePumpsLastDrain) {
    drained_value = "x-secret: " + secret_of(64, 11);
    const auto managed = managed_windows({drained_value});
    drained_runs = 0;
    drained_opened = 0;
    h2::pump_drained_test_hook.store(&open_after_drain);
    constexpr int Rounds = 50;
    const size_t found = managed_scan::found_after(const_cast<std::vector<managed_scan::bytes_t>&>(managed), [&] {
        for (int i = 0; i < Rounds; ++i) {
            auto ends = net::connection::in_memory();
            (void)ends.first.close_write();   // the first write fails; the reader still waits on the peer, woken by the pump's close
            tracked_ptr<h2::ClientH2> h = make_tracked<h2::ClientH2>(ends.first, h2::TransportSettings{});
            h2::ClientH2::start(h);
            const auto until = sgcl::clock::now() + std::chrono::seconds(30);   // a net (RULES 7, tests under load), not a measure
            while (drained_runs.load() < i + 1 && sgcl::clock::now() < until) {
                std::this_thread::yield();
            }
            (void)ends.second.close();
        }
    });
    h2::pump_drained_test_hook.store(nullptr);
    EXPECT_EQ(drained_runs.load(), Rounds);
    EXPECT_EQ(drained_opened.load(), 0) << "a stream opened after the pump's last drain";
    EXPECT_EQ(found, 0u) << "a secret block queued after the drain left in managed memory";
}

// --- the secret fields of a request (DESIGN 1347) -----------------------------------------------

namespace {
    // A secret field set on a request, or on the old code (which had none)
    // the plain field of the name, whose text stays in managed memory: the
    // form the old-code check compiles (RULES §14, pitfall 15)
    template<class R>
    void secret_field(R& r, std::string_view name, std::string_view value) {
        if constexpr (requires { r.set_secret_header(sgcl::string(name), value); }) {
            r.set_secret_header(sgcl::string(name), value);
        } else {
            r.set_header(sgcl::string(name), sgcl::string(value));
        }
    }

    // The same with the value as a crypto::secret_text, the pair's other
    // form (the plain field on the old code)
    template<class R>
    void secret_field_as_text(R& r, std::string_view name, std::string_view value) {
        if constexpr (requires { r.set_secret_header(sgcl::string(name), crypto::secret_text(value)); }) {
            r.set_secret_header(sgcl::string(name), crypto::secret_text(value));
        } else {
            r.set_header(sgcl::string(name), sgcl::string(value));
        }
    }

    // Whether the request still holds a secret field of the name (on the old
    // code its plain field)
    template<class R>
    bool holds_field(const R& r, std::string_view name) {
        if constexpr (requires { r.secret_header(name); }) {
            return !r.secret_header(name).empty();
        } else {
            return !r.header(name).empty();
        }
    }

    // The client's task: the request sent, the secret field of the name set
    // empty once answered (the page's way to zero it now), the body read
    async::task<bool> fetch_secret(net::http::client c, net::http::request r, sgcl::string name) {
        auto res = co_await c.async_send(r);
        if (!holds_field(r, name.as_string_view())) {
            co_return false;   // the request's own copy is the program's until it takes it away
        }
        secret_field(r, name.as_string_view(), std::string_view());
        if (!res) {
            co_return false;
        }
        const bool ok = res->status() == 200;
        (void)co_await res->async_text();
        co_return ok;
    }
}

// set_secret_header over HTTP/1.1 and HTTP/2 to raw peers: the head or the
// HEADERS block (a literal never indexed: no HPACK table keeps it) zeroed
// once written, the exchange's copy zeroed with its frame, the request's
// own set empty once answered; a value past a secret_text's inline bytes
// (96) and one inside them (40). On c6dd81041 (no secret field: the plain
// field) the field's text stayed in managed memory and its HTTP/2 entry in
// the HPACK table
TEST(HttpSecretsFreed, TheRequestsSecretFieldsLeaveNothingBehind) {
    if (!freed_watch_works()) {
        GTEST_SKIP() << "operator delete is not memory_meter_new.cpp's in this build (a sanitizer, Windows)";
    }
    const std::string long_value = secret_of(96, 21);
    const std::string short_value = secret_of(40, 22);
    FreedPatterns p;
    add_windows(p, long_value);
    add_windows(p, short_value);
    add_windows(p, huffman_of(long_value));
    add_windows(p, huffman_of(short_value));
    ASSERT_FALSE(p.full());
    const auto managed = managed_windows({long_value, short_value, huffman_of(long_value), huffman_of(short_value)});
    ASSERT_EQ(managed_scan::patterns_found(managed), 0u) << "a secret in managed memory before the exchanges";
    auto l = net::tcp::listen("127.0.0.1:0");
    ASSERT_TRUE(l);
    for (const bool h2 : {false, true}) {
        for (const std::string* v : {&long_value, &short_value}) {
            const std::string what = std::string(h2 ? "HTTP/2" : "HTTP/1.1") + " a value of " + std::to_string(v->size());
            Outcome o = exchange(*l, p, managed, true,
                                 [&] {
                                     net::http::request r("GET", url_of(*l));
                                     if (v == &short_value) {
                                         secret_field_as_text(r, "X-Api-Token", *v);   // the secret_text form
                                     } else {
                                         secret_field(r, "X-Api-Token", *v);           // the view form
                                     }
                                     return fetch_secret(client_of(h2), r, sgcl::string("X-Api-Token"));
                                 },
                                 h2 ? h2_peer({huffman_of(*v)}) : h1_peer({*v}));
            expect_clean(o, what.c_str());
        }
    }
    (void)l->close();
}

namespace {
    // The client's task: the request sent, its secret field set empty once
    // the send ends (as the page says), `stage` 1 then; the body read, its
    // text checked, `stage` 2. Each way the exchange's frame ends: an
    // answer, a peer gone after the head, the client's close() while it
    // waits
    async::task<bool> fetch_then_read(net::http::client c, net::http::request r, tracked_ptr<std::atomic<int>> stage) {
        auto res = co_await c.async_send(r);
        secret_field(r, "X-Api-Token", std::string_view());
        stage->store(1);
        bool ok = false;
        if (res) {
            auto body = co_await res->async_text();
            ok = body && body->as_string_view() == "0123456789";
        }
        stage->store(2);
        co_return ok;
    }

    enum class End { answered, dropped, peer_gone, closed };
}

// The exchange's one copy of the secret fields (DESIGN 1347) lives as long
// as its frame, which ends with the head: on every way it ends (an answer
// whose body is read as a stream long after, a started task the program
// dropped, which runs to its end (RULES 3.10), the peer gone after reading
// the head, the client's close() while it waits) no plain block is freed
// with the value and, once the send ended and the request's own set is
// empty, no managed page holds it, scanned while an answered body is still
// unread
TEST(HttpSecretsFreed, ASecretFieldIsGoneWithItsExchangesFrame) {
    if (!freed_watch_works()) {
        GTEST_SKIP() << "operator delete is not memory_meter_new.cpp's in this build (a sanitizer, Windows)";
    }
    const std::string value = secret_of(96, 23);
    FreedPatterns p;
    add_windows(p, value);
    ASSERT_FALSE(p.full());
    const auto managed = managed_windows({value});
    ASSERT_EQ(managed_scan::patterns_found(managed), 0u);
    auto l = net::tcp::listen("127.0.0.1:0");
    ASSERT_TRUE(l);
    std::vector<uint8_t> in(1 << 16);
    for (const End end : {End::answered, End::dropped, End::peer_gone, End::closed}) {
        const char* what = end == End::answered ? "answered" : end == End::dropped ? "a dropped task" : end == End::peer_gone ? "the peer gone" : "the client's close()";
        tracked_ptr<std::atomic<int>> stage = make_tracked<std::atomic<int>>(0);
        size_t held_mid_body = 0;
        bool heard = false;
        bool ok = false;
        FreedWatch w(p);
        {
            net::http::client client = client_of(false);
            optional<async::task<bool>> sent;
            {
                net::http::request r("GET", url_of(*l));
                secret_field(r, "X-Api-Token", value);
                sent.emplace(async::spawn(fetch_then_read(client, r, stage)));
            }
            if (end == End::dropped) {
                sent.reset();   // started: it runs to its end
            }
            auto c = l->accept();
            ASSERT_TRUE(c);
            c->set_read_deadline(sgcl::clock::now() + std::chrono::seconds(30));
            size_t n = 0;
            heard = read_head(*c, in.data(), in.size(), n) && holds(in.data(), n, value);
            crypto::detail::secure_zero(in.data(), in.size());
            if (end == End::peer_gone) {
                (void)c->close();
            } else if (end == End::closed) {
                client.close();
            } else {
                ASSERT_TRUE(c->write(span_of("HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\n01234")));
                ASSERT_TRUE(test_wait::eventually([&] { return stage->load() >= 1; })) << what;
                held_mid_body = managed_scan::patterns_found(managed);
                ASSERT_TRUE(c->write(span_of("56789")));
            }
            ASSERT_TRUE(test_wait::eventually([&] { return stage->load() == 2; })) << what;
            if (sent) {
                ok = sent->wait();
            }
            (void)c->close();
            client.close();
        }
        w.stop();
        EXPECT_TRUE(heard) << what << ": the peer did not read the field";
        if (end == End::answered) {
            EXPECT_TRUE(ok) << what;
        }
        EXPECT_GT(FreedWatch::seen(), 0u) << what;
        EXPECT_EQ(FreedWatch::blocks(), 0u) << what << ": a plain block freed with the value: " << FreedWatch::last();
        EXPECT_EQ(held_mid_body, 0u) << what << ": the value in managed memory while the body is still read";
        EXPECT_EQ(managed_scan::patterns_found(managed), 0u) << what << ": the value in managed memory after the exchange";
    }
    (void)l->close();
}

namespace {
    // A front server routing everything to the reverse proxy
    net::http::test_server front_of(const net::http::reverse_proxy& proxy) {
        net::http::server s;
        s.route("/", proxy);
        return net::http::test_server(s);
    }

    async::task<bool> fetch_plain(net::http::client c, sgcl::string url) {
        auto res = co_await c.async_get(url);
        if (!res) {
            co_return false;
        }
        const bool ok = res->status() == 200;
        (void)co_await res->async_text();
        co_return ok;
    }

    // An upgrade asked of the front, by hand on a blocking thread: true for
    // its 101
    async::task<bool> upgrade_through(net::endpoint at) {
        co_return co_await async::spawn_blocking([at] {
            auto c = net::tcp::connect(at);
            if (!c) {
                return false;
            }
            c->set_deadline(sgcl::clock::now() + std::chrono::seconds(30));
            (void)c->write(span_of("GET /u HTTP/1.1\r\nHost: x\r\nUpgrade: shout\r\nConnection: Upgrade\r\n\r\n"));
            std::string out;
            char buf[512];
            while (out.find("\r\n\r\n") == std::string::npos) {
                auto n = c->read(span<byte>(reinterpret_cast<byte*>(buf), sizeof buf));
                if (!n || *n == 0) {
                    break;
                }
                out.append(buf, *n);
            }
            (void)c->close();
            return out.starts_with("HTTP/1.1 101");
        });
    }
}

// A reverse proxy whose rewrite sets a secret field and an Authorization on
// the outgoing request: both reach the backend, by the plain path and by an
// upgrade's head, and the proxy's own request lets them go once sent. On
// c6dd81041 the plain path left the outgoing request's Authorization to its
// sweep (entry 1033's miss), and an upgrade sent no secret field
TEST(HttpSecretsFreed, AReverseProxysRewriteLeavesNoSecretBehind) {
    if (!freed_watch_works()) {
        GTEST_SKIP() << "operator delete is not memory_meter_new.cpp's in this build (a sanitizer, Windows)";
    }
    const std::string token = secret_of(40, 24);
    const std::string field = secret_of(40, 25);
    const std::string bearer = "Bearer " + token;
    const std::string field_line = "X-Backend-Key: " + field;   // made before the watch: never a block freed in it
    FreedPatterns p;
    add_windows(p, bearer);
    add_windows(p, field);
    ASSERT_FALSE(p.full());
    const auto managed = managed_windows({bearer.substr(0, 32), field.substr(0, 32)});
    ASSERT_EQ(managed_scan::patterns_found(managed), 0u);
    auto l = net::tcp::listen("127.0.0.1:0");
    ASSERT_TRUE(l);
    net::http::reverse_proxy::options o;
    const std::string* t = &token;
    const std::string* f = &field;
    o.rewrite = [t, f](net::http::request& out, const net::http::request&) {
        out.set_bearer_token(std::string_view(*t));
        secret_field(out, "X-Backend-Key", *f);
    };
    const sgcl::string backend("http://127.0.0.1:" + std::to_string(l->local_endpoint().port()));
    {
        net::http::test_server front = front_of(net::http::reverse_proxy(backend, o));
        Outcome plain = exchange(*l, p, managed, true, [&] { return fetch_plain(client_of(false), sgcl::string(std::string(front.url().as_string_view()) + "/x")); },
                                 [&](const net::connection& c, uint8_t* in, size_t cap, size_t& n) {
                                     const bool heard = read_head(c, in, cap, n) && holds(in, n, bearer) && holds(in, n, field_line);
                                     (void)c.write(span_of("HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\nok"));
                                     return heard;
                                 });
        expect_clean(plain, "the proxy's plain path");
        Outcome up = exchange(*l, p, managed, true, [&] { return upgrade_through(front.endpoint()); },
                              [&](const net::connection& c, uint8_t* in, size_t cap, size_t& n) {
                                  const bool heard = read_head(c, in, cap, n) && holds(in, n, bearer) && holds(in, n, field_line);
                                  (void)c.write(span_of("HTTP/1.1 101 Switching Protocols\r\nUpgrade: shout\r\nConnection: Upgrade\r\n\r\n"));
                                  return heard;
                              });
        expect_clean(up, "the proxy's upgrade path");
        front.close();
    }
    (void)l->close();
}
