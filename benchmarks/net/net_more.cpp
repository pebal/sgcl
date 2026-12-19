//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The net module's additions of phase 1b (DESIGN 520): the PROXY protocol,
// the forward proxy, ip_set and prefix_map, SASL SCRAM, the binding of
// requests and the middlewares of the second batch. One case per run;
// prints one line, ns per operation, for compare.sh (CASES=net_more;
// benchmarks/go/net_more/main.go has the Go side, the same cases).
//
//   net_more proxy_header sgcl [n]  a PROXY v2 header (TCP over IPv4, an ALPN and an authority TLV, CRC32C) and a
//                           v1 line (TCP6) read in turn: per header (Go: a reader by hand, the standard
//                           library having none)
//   net_more srv_routes sgcl [n]  a server made, 40 routes "GET /r<i>/{name}" registered on it, the server dropped:
//                           per route (DESIGN 1233: the registrations' own lock; Go: http.NewServeMux and
//                           HandleFunc of the same patterns)
//   net_more srv_serve_close sgcl [n]  a server serving a listener of a unix socket, one GET of a 13-byte body
//                           over a new connection, the server closed and its serve awaited: per cycle (DESIGN
//                           1233: the listeners' list grown outside the lock, close's copies; a unix socket, not
//                           TCP, since DESIGN 1479: no ports left in TIME_WAIT; Go: http.Server Serve of a unix
//                           listener, a GET of a client without keep-alive dialling it, Close)
//   net_more fwd_proxy_get sgcl [n]  GET of a 13-byte body as http_hello, through the module's http::forward_proxy
//                           on the loopback (absolute-form, one kept connection each way): per request (Go:
//                           httputil.ReverseProxy as a forward proxy, the absolute-form URL kept)
//   net_more put_stream_64k sgcl [n]  PUT of 64 KiB from an io::reader of that length (the stream's body, sent in
//                           blocks as it is read) to the module's server on the loopback, which reads it to
//                           io::discard and answers "ok", one kept connection: per request (DESIGN 1057; Go: an
//                           http.Client PUT of a bytes.Reader, the server io.Copy to io.Discard)
//   net_more put_stream_16m sgcl [n]  the same of 16 MiB
//   net_more put_mem_16m sgcl [n]  the same of 16 MiB of a string in memory, one string set as the body of
//                           each request (no copy; written by the connection in pieces of 256 KB once its write
//                           waited, DESIGN 1057; Go: the same bytes.Reader)
//   net_more ip_set_contains sgcl [n]  ip_set::contains over a set of 1000 IPv4 and 1000 IPv6 networks, a mix of
//                           addresses in and out: per lookup (Go: a binary trie by hand over netip.Addr, the
//                           standard library having no set of prefixes)
//   net_more ip_set_equal sgcl [n]  == of two equal sets of the same 2000 networks (whole walk): per comparison;
//                           A/B only (no Go side, not in compare.sh)
//   net_more ip_set_text sgcl [n]  to_string of that set: per text; A/B only
//   net_more prefix_map_lookup sgcl [n]  prefix_map<int>::lookup (the longest prefix) over the same networks: per
//                           lookup (Go: the same trie with values)
//   net_more scram_derive sgcl [n]  scram_credentials::derive of a password, SCRAM-SHA-256, 4096 iterations, a
//                           salt of 16 bytes: StoredKey and ServerKey, per derivation (Go: crypto/pbkdf2,
//                           crypto/hmac and crypto/sha256 by hand)
//   net_more scram_exchange sgcl [n]  a whole SCRAM-SHA-256 exchange of 4096 iterations, client and server, the
//                           server's credentials derived once: per exchange (Go: crypto/pbkdf2, crypto/hmac and
//                           the messages by hand)
//   net_more bind_json sgcl [n]  request::json<order> of a body of 200 bytes, into a struct of 7 fields: per request
//                           (Go: json.NewDecoder(r.Body).Decode into a struct of the same fields, httptest)
//   net_more bind_form sgcl [n]  request::form<order> of the same fields urlencoded: per request (Go: r.ParseForm
//                           and strconv into the struct by hand)
//   net_more bind_query sgcl [n] request::query<order> of the same fields in the URL: per request (Go: r.URL.Query()
//                           and strconv)
//   net_more resp_json sgcl [n]  response_writer::json of the struct into a recorder: per response (Go:
//                           json.NewEncoder(w).Encode with Content-Type set)
//   net_more mw_security sgcl [n]  mw_none through security_headers' defaults: per request (Go: the same eight
//                           headers set by a func(http.Handler) http.Handler)
//   net_more mw_real_ip sgcl [n]  mw_none through real_ip, X-Forwarded-For of three addresses from a trusted peer:
//                           per request (Go: the field split and read from the right, netip.Prefix.Contains)
//   net_more mw_timeout sgcl [n]  mw_none through timeout(5 s): per request (Go: http.TimeoutHandler)
//   net_more bearer_jwt sgcl [n]  a GET with an ES256 at+jwt access token let in by oidc::bearer_auth into a
//                           recorder: per request (Go: the compact JWS split, ecdsa.Verify, the claims of
//                           encoding/json checked by hand)
//   net_more hdr_get_ctext sgcl [n]  headers::get of four names (three there, one not) in a head of ten fields, each
//                           name C text: per lookup (DESIGN 973; Go: http.Header.Get)
//   net_more hdr_get_kept sgcl [n]   the same, each name a kept string
//   net_more req_ctext sgcl [n]  http::request(method, url) of "GET" and a short absolute URL given as C text: per
//                           request (Go: http.NewRequest)
//   net_more req_kept sgcl [n]   the same of kept strings
//   net_more req_cookie_ctext sgcl [n]  request::cookie of four names (three there, one not) in a Cookie field of
//                           four cookies, each name C text: per lookup (Go: Request.Cookie)
//   net_more req_cookie_kept sgcl [n]   the same, each name a kept string
//   net_more jar_remove_ctext sgcl [n]  cookie_jar::remove(domain, path, name) of a name the jar of 20 cookies does
//                           not hold, each text C text: per call; A/B only (Go's jar has no remove)
//   net_more jar_remove_kept sgcl [n]   the same of kept strings
//   net_more session_memory sgcl [n]  a GET with a session cookie through sessions::in_memory into a recorder
//                           (response_recorder::serve: the head's save and the end's hooks run): the store's
//                           lookup by the id (DESIGN 973: HMAC-SHA-256 of its 22 bytes), a value read, the
//                           id zeroed as the request ends: per request (no reference: Go's standard library
//                           has no sessions)
//   net_more session_save sgcl [n]  a GET with a session cookie whose handler sets a value, through
//                           sessions::in_memory into a recorder: the load, the save (written back only while the
//                           store holds the session, moved to the newest end of the order of use, the store
//                           trimmed: DESIGN 1002): per request (no reference: Go's standard library has no sessions)
//   net_more upload_create sgcl [n]  a tus creation of an empty upload (Upload-Length: 0, complete at once) through
//                           http::uploads over a memory_fs into a recorder: the client's share counted and given
//                           back (DESIGN 1002): per creation (no reference: Go's standard library has no tus)
//   net_more ws_send_ctext64 sgcl [n]  websocket::send of a text message of 64 B from the program's thread (the
//                           thread's form) to the module's server on the loopback, which counts what it receives;
//                           the message a char array, a literal's type: per message (DESIGN 973; no reference:
//                           Go's standard library has no WebSocket)
//   net_more ws_send_kept64 sgcl [n]   the same, the message a kept string
//   net_more ws_send_ctext4k sgcl [n]  ws_send_ctext64 of a message of 4 KiB
//   net_more ws_send_kept4k sgcl [n]   ws_send_kept64 of a message of 4 KiB
//   net_more serve_file_kept sgcl [n]  serve_file of a path held as a kept string, a range of 1000 bytes of a file
//                           of 1 MB in $TMPDIR answered into a recorder, no network: per request (DESIGN 973;
//                           Go: http.ServeFile under httptest with the same Range)
//   net_more basic_encode sgcl [n]  a client's Basic credentials (http::detail::basic_credentials): "Basic " and the
//                           base64 of a user:password of 32 bytes, a secret's text (DESIGN 1582): per field (Go:
//                           base64.StdEncoding.EncodeToString, as SetBasicAuth writes it)
//   net_more basic_decode sgcl [n]  the same field read back on a server (http::detail::read_basic): per field (Go:
//                           Request.BasicAuth)
//   net_more auth_line sgcl [n]  an AUTH PLAIN line of smtp, pop3 and imap (net::detail::base64_secret_line) of a
//                           response of 42 bytes: per line (Go: the base64 of the response into a line sized once)
//   net_more auth_decode sgcl [n]  a mail server's read of the same response (net::detail::decode_base64_secret):
//                           per response (Go: base64.StdEncoding.DecodeString)
//   net_more auth_decode_2k sgcl [n]  the same of a response of 2 KiB (a bearer token's size): per response
//   net_more scram_parse sgcl [n]  scram_credentials::parse of SCRAM-SHA-256's verifier, salt and both keys in base64,
//                           read at an authentication: per parse (Go: the fields split and decoded by hand)
//   net_more sse_c_key sgcl [n]  the SSE-C key of an s3 request (s3::detail::customer_key): the key's base64 read
//                           into a secret, its MD5's base64 read and compared: per request (Go: two DecodeString
//                           and md5.Sum)
//   net_more digest_md5 sgcl [n]  Digest's response of RFC 2617's example (http::detail::digest_response, MD5, qop
//                           auth): HA1, HA2 and KD in hex: per response (Go: crypto/md5 and encoding/hex by hand)
//   net_more digest_sha256 sgcl [n]  the same with SHA-256 (Go: crypto/sha256)
//   net_more jar_save_hex sgcl [n]  cookie_jar::to_json(true) of 20 cookies whose values of 64 bytes are not UTF-8,
//                           each written as hex: per save; no reference (Go's jar has no file)
//   net_more jar_load_hex sgcl [n]  cookie_jar::load_json of that text: per load; no reference
#include <benchmarks/common.h>
#include <src/net/http/request_state.h>
#include <src/net/http/detail/server_state.h>
#include <src/net/detail/secret_base64.h>
#include <src/net/http/detail/auth.h>
#include <src/net/s3/server_state.h>
#include <sgcl/core.h>
#include <sgcl/async.h>
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/net.h>
#include <sgcl/time.h>
#include <sgcl/net/net.h>
#include <sgcl/net/http/http.h>
#include <sgcl/io.h>
#include <sgcl/net/oidc.h>
#include <sgcl/net/proxy_protocol.h>
#include <sgcl/net/sasl.h>
#include <sgcl/crypto/jose.h>

#include <cstdio>
#include <cstdlib>
#include <unistd.h>
#include <random>
#include <string>

using namespace sgcl::net;
using namespace sgcl::async;

namespace {
    using sgcl::byte;
    using sgcl::slice;

    // The head of hdr_get_ctext/hdr_get_kept, its names looked up (one missing), and the cookies' names of
    // req_cookie_ctext/req_cookie_kept (DESIGN 973): the cost of the text parameter, C text against a kept string
    const char* const HeadFields[][2] = {{"Host", "api.example.com"}, {"User-Agent", "bench/1.0"}, {"Accept", "application/json"},
                                         {"Accept-Encoding", "gzip, br"}, {"Accept-Language", "en-GB,en;q=0.9"}, {"Content-Type", "application/json"},
                                         {"Content-Length", "128"}, {"Cookie", "session=abc123; theme=dark"}, {"X-Request-Id", "7f3e2a10"},
                                         {"Connection", "keep-alive"}};

    const char* const HeadNames[] = {"Content-Type", "Accept", "X-Request-Id", "If-None-Match"};

    const char* const CookieNames[] = {"session", "theme", "lang", "zz"};

    void report(const char* what, double wall, double ops, const char* extra = "") {
        std::printf("net %s ns/op=%.1f ops/s=%.0f wall=%.2fs cpu=%.2fs%s\n", what, wall * 1e9 / ops, ops / wall, wall, bench::cpu_seconds(), extra);
    }

    enum class size_kind { small, large };

    struct order {
        sgcl::string item;
        int quantity = 0;
        double price = 0;
        sgcl::vector<sgcl::string> tags;
        bool gift = false;
        size_kind size = size_kind::small;
        int64_t customer = 0;

        void describe(sgcl::field_list& f) {
            f.add("item", item).required();
            f.add("quantity", quantity);
            f.add("price", price);
            f.add("tags", tags);
            f.add("gift", gift);
            f.add("size", size).names({"small", "large"});
            f.add("customer", customer);
        }
    };

    const char* const OrderJson = R"({"item":"fountain pen, blue ink","quantity":3,"price":129.95,"tags":["gift","office","pen"],"gift":true,"size":"large","customer":918273645512})";
    const char* const OrderForm = "item=fountain+pen%2C+blue+ink&quantity=3&price=129.95&tags=gift&tags=office&tags=pen&gift=true&size=large&customer=918273645512";

    bool order_ok(const order& o) {
        return o.quantity == 3 && o.tags.size() == 3 && o.gift && o.size == size_kind::large && o.customer == 918273645512;
    }

    // One request through a server's chain into a recorder, no network
    template<class Prepare>
    long through_chain(const http::server& srv, long n, Prepare prepare) {
        auto& impl = http::detail::ServerAccess::impl(srv);
        auto chain = http::detail::compose_chain(impl);
        long check = 0;
        const sgcl::string dispatch_host("example.com"), dispatch_path("/hello");   // the router's host and path, owned slices of them (DESIGN 1002)
        auto run = [&]() -> task<> {
            for (long i = 0; i < n; ++i) {
                auto req = http::test_request("GET", "/hello");
                prepare(req);
                http::response_recorder rec;
                auto w = rec.writer();
                auto& ri = http::detail::RequestAccess::impl(req);
                ri->dispatch_host = dispatch_host.as_slice();
                ri->dispatch_path = dispatch_path.as_slice();
                if (auto t = chain ? chain(req, w) : http::detail::dispatch(*impl, ri, req, w, ri->method.as_string_view(), "example.com", "/hello")) {
                    co_await *t;
                }
                check += rec.status() == 200;
            }
        };
        spawn(run()).wait();
        return check;
    }

    // The networks of the set cases: 1000 IPv4 of /8../32 and 1000 IPv6 of /16../64, from a fixed seed;
    // the addresses looked up: half inside a network, half random
    struct Networks {
        std::vector<std::pair<std::array<uint8_t, 16>, int>> v4, v6;
        std::vector<ip_address> probes;

        Networks() {
            std::mt19937_64 rng(1520);
            for (int i = 0; i < 1000; ++i) {
                std::array<uint8_t, 16> b{};
                uint64_t r = rng();
                for (int k = 0; k < 4; ++k) {
                    b[size_t(k)] = uint8_t(r >> (8 * k));
                }
                v4.push_back({b, 8 + int(rng() % 25)});
                std::array<uint8_t, 16> c{};
                c[0] = 0x20;
                c[1] = 0x01;
                uint64_t s = rng();
                for (int k = 2; k < 8; ++k) {
                    c[size_t(k)] = uint8_t(s >> (8 * k));
                }
                v6.push_back({c, 16 + int(rng() % 49)});
            }
            for (int i = 0; i < 4096; ++i) {
                const bool four = i & 1;
                const bool inside = i & 2;
                uint64_t r = rng();
                if (four) {
                    auto b = inside ? v4[size_t(r % 1000)].first : std::array<uint8_t, 16>{};
                    if (!inside) {
                        for (int k = 0; k < 4; ++k) {
                            b[size_t(k)] = uint8_t(r >> (8 * k + 16));
                        }
                    } else {
                        b[3] ^= uint8_t(r >> 32) & 1;
                    }
                    probes.push_back(ip_address::v4(b[0], b[1], b[2], b[3]));
                } else {
                    auto b = inside ? v6[size_t(r % 1000)].first : std::array<uint8_t, 16>{0x20, 0x01};
                    for (int k = 8; k < 16; ++k) {
                        b[size_t(k)] = uint8_t(r >> (8 * (k - 8)));
                    }
                    if (!inside) {
                        b[5] ^= uint8_t(r >> 40);
                    }
                    sgcl::array<uint8_t, 16> a;
                    for (size_t k = 0; k < 16; ++k) {
                        a[k] = b[k];
                    }
                    probes.push_back(ip_address::v6(a));
                }
            }
        }

        template<class F>
        void each(F f) const {
            for (auto& [b, bits] : v4) {
                f(ip_network(ip_address::v4(b[0], b[1], b[2], b[3]), bits).masked());
            }
            for (auto& [b, bits] : v6) {
                sgcl::array<uint8_t, 16> a;
                for (size_t k = 0; k < 16; ++k) {
                    a[k] = b[k];
                }
                f(ip_network(ip_address::v6(a), bits).masked());
            }
        }
    };
}

namespace {
    // The ws_send cases' messages as char arrays in static storage, the type a literal has
    struct WsLiterals {
        char m64[65];
        char m4k[4097];
    };

    constexpr WsLiterals ws_literals() {
        WsLiterals l{};
        for (size_t i = 0; i < 64; ++i) {
            l.m64[i] = 'm';
        }
        for (size_t i = 0; i < 4096; ++i) {
            l.m4k[i] = 'm';
        }
        return l;
    }

    constexpr WsLiterals ws_text = ws_literals();

    // The ws_send cases' server: counts the bytes of the text messages it receives, answers a binary one with the count
    http::server ws_sink() {
        http::server s;
        s.route("/ws", [](http::request req, http::response_writer w) -> task<> {
            auto c = co_await http::websocket::async_accept(req, w);
            if (!c) {
                co_return;
            }
            uint64_t total = 0;
            for (;;) {
                auto m = co_await c->async_receive();
                if (!m) {
                    co_return;
                }
                if (m->binary) {
                    (void)co_await c->async_send(sgcl::string(std::to_string(total)));
                    continue;
                }
                total += m->data.size();
            }
        });
        return s;
    }
}

int main(int argc, char** argv) {
    if (argc < 3 || std::string(argv[2]) != "sgcl") {
        std::fprintf(stderr, "usage: net_more <proxy_header|srv_routes|srv_serve_close|fwd_proxy_get|put_stream_64k|put_stream_16m|put_mem_16m|ip_set_contains|ip_set_equal|ip_set_text|prefix_map_lookup|scram_derive|scram_exchange|bind_json|bind_form|bind_query|resp_json|mw_security|mw_real_ip|mw_timeout|bearer_jwt|hdr_get_ctext|hdr_get_kept|req_ctext|req_kept|req_cookie_ctext|req_cookie_kept|jar_remove_ctext|jar_remove_kept|session_memory|session_save|upload_create|ws_send_ctext64|ws_send_kept64|ws_send_ctext4k|ws_send_kept4k|serve_file_kept|basic_encode|basic_decode|auth_line|auth_decode|auth_decode_2k|scram_parse|sse_c_key|digest_md5|digest_sha256|jar_save_hex|jar_load_hex> sgcl [n]\n");
        return 2;
    }
    std::string what = argv[1];
    bench::Deadline deadline(what);   // a case that waits for an event ends with a FAILED line past its deadline (DESIGN 808)
    long n = argc > 3 ? std::atol(argv[3]) : 0;
    bool ok = true;
    if (what == "proxy_header") {
        n = n ? n : 5000000;
        proxy_protocol::header h;
        h.source = endpoint::parse("198.51.100.22:35646").value();
        h.destination = endpoint::parse("203.0.113.7:443").value();
        h.tlvs.push_back(proxy_protocol::tlv(proxy_protocol::tlv_type::alpn, sgcl::string("h2")));
        h.tlvs.push_back(proxy_protocol::tlv(proxy_protocol::tlv_type::authority, sgcl::string("api.example.com")));
        auto v2 = h.to_bytes(true);
        proxy_protocol::header h1 = h;
        h1.version = proxy_protocol::version::v1;
        h1.tlvs.clear();
        h1.source = endpoint::parse("[2001:db8::22]:35646").value();
        h1.destination = endpoint::parse("[2001:db8::7]:443").value();
        auto v1 = h1.to_bytes();
        long check = 0;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            const auto& b = (i & 1) ? v1 : v2;
            auto r = proxy_protocol::header::parse(sgcl::span<const sgcl::byte>(b.data(), b.size()));
            check += r && r->second == b.size() && r->first.source.port() == 35646;
        }
        report("proxy_header", bench::seconds_since(t0), double(n));
        ok = check == n;
    } else if (what == "srv_routes") {
        n = n ? n : 600000;   // about 0.35 s (at 20000 it ran 0.01 s: a measurement of nothing; DESIGN 1479)
        n -= n % 40;
        auto make = [](long servers) {
            size_t made = 0;
            for (long i = 0; i < servers; ++i) {
                http::server s;
                for (int r = 0; r < 40; ++r) {
                    char pattern[32];
                    std::snprintf(pattern, sizeof pattern, "GET /r%d/{name}", r);
                    s.route(std::string_view(pattern), [](http::request, http::response_writer w) { w.write("hello, world\n"); });
                    ++made;
                }
            }
            return made;
        };
        make(100);   // warm
        auto t0 = bench::Clock::now();
        ok = make(n / 40) == size_t(n);
        report("srv_routes", bench::seconds_since(t0), double(n));
    } else if (what == "srv_serve_close") {
        // Over a unix socket, not TCP: a cycle's connection over the
        // loopback leaves its ports in TIME_WAIT for 30 s (macOS: twice an
        // MSL of 15 s), and a run of 2100 cycles left about 3800 of them,
        // both ends of most connections (measured: 1100 cycles, 1970 new
        // TIME_WAIT tuples, 1740 mirrored), so that runs back to back used
        // up the 16384 ephemeral ports with the machine's other connections
        // and a GET failed with EADDRNOTAVAIL ("Can't assign requested
        // address"; DESIGN 1479). A unix socket takes no port; the Go side
        // serves one too. Each failed cycle is named on stderr
        n = n ? n : 2000;
        const char* tmp = std::getenv("TMPDIR");
        const std::string dir = std::string(tmp ? tmp : "/tmp") + "/sgcl_bench_srvc_" + std::to_string(::getpid());
        (void)sgcl::io::mkdir_all(sgcl::string(dir));
        const sgcl::string path(dir + "/s");   // at most 103 bytes on macOS
        auto cycle = [](long count, sgcl::string path) -> task<size_t> {
            size_t got = 0;
            for (long i = 0; i < count; ++i) {
                http::server s;
                s.route("GET /hello", [](http::request, http::response_writer w) { w.write("hello, world\n"); });
                auto l = unix_domain::listen(path);
                if (!l) {
                    std::fprintf(stderr, "SRVFAIL cycle %ld listen: %s\n", i, std::string(l.error().message().as_string_view()).c_str());
                    co_return 0;
                }
                auto serving = spawn(s.async_serve(*l));
                http::client client;
                client.dial = [path](const url&, stop_token) -> task<sgcl::expected<connection, sgcl::io::error>> {
                    co_return co_await unix_domain::async_connect(path);
                };
                auto res = co_await client.async_get(sgcl::string("http://localhost/hello"));
                if (res) {
                    auto body = co_await res->async_text();
                    if (body) {
                        got += body->size();
                    } else {
                        std::fprintf(stderr, "SRVFAIL cycle %ld body: %s\n", i, std::string(body.error().message().as_string_view()).c_str());
                    }
                } else {
                    std::fprintf(stderr, "SRVFAIL cycle %ld get: %s\n", i, std::string(res.error().message().as_string_view()).c_str());
                }
                client.close_idle_connections();
                s.close();
                (void)co_await serving;
                (void)l->close();   // the socket's file removed: the next cycle listens at the same path
            }
            co_return got;
        };
        (void)spawn(cycle(100, path)).wait();   // warm
        auto t0 = bench::Clock::now();
        ok = spawn(cycle(n, path)).wait() == size_t(n) * 13;
        report("srv_serve_close", bench::seconds_since(t0), double(n));
        (void)sgcl::io::remove_all(sgcl::string(dir));
    } else if (what == "fwd_proxy_get") {
        n = n ? n : 50000;
        http::server origin;
        origin.route("GET /hello", [](http::request, http::response_writer w) { w.write("hello, world\n"); });
        auto l = tcp::listen("127.0.0.1:0");
        auto serving = spawn(origin.async_serve(*l));
        http::forward_proxy proxy({.allow_anonymous = true});   // open, as the Go side's httputil.ReverseProxy (no Proxy-Authorization) (DESIGN 1465)
        http::server ps;
        ps.route("/", proxy);
        auto pl = tcp::listen("127.0.0.1:0");
        auto proxying = spawn(ps.async_serve(*pl));
        http::client client;
        client.proxy = http::proxy(sgcl::string("http://" + std::string(pl->local_endpoint().to_string().as_string_view())));
        auto url = sgcl::string("http://127.0.0.1:" + std::to_string(l->local_endpoint().port()) + "/hello");
        size_t check = 0;
        auto run = [&](long count) -> task<> {
            for (long i = 0; i < count; ++i) {
                auto res = co_await client.async_get(url);
                if (res) {
                    check += (co_await res->async_text())->size();
                }
            }
        };
        spawn(run(1000)).wait();   // warm, the connections made
        check = 0;
        auto t0 = bench::Clock::now();
        spawn(run(n)).wait();
        report("fwd_proxy_get", bench::seconds_since(t0), double(n));
        client.close_idle_connections();
        proxy.close();
        ps.close();
        (void)proxying.wait();
        origin.close();
        (void)serving.wait();
        ok = check == size_t(n) * 13;
    } else if (what == "put_stream_64k" || what == "put_stream_16m" || what == "put_mem_16m") {
        const size_t size = what == "put_stream_64k" ? size_t(64) << 10 : size_t(16) << 20;
        const bool in_memory = what == "put_mem_16m";
        n = n ? n : (size < (size_t(1) << 20) ? 20000 : 200);
        http::server origin;
        origin.route("PUT /up", [](http::request req, http::response_writer w) -> task<> {
            auto got = co_await req.body().async_copy_to(sgcl::io::discard);
            w.write(got ? "ok" : "no");
        });
        auto l = tcp::listen("127.0.0.1:0");
        auto serving = spawn(origin.async_serve(*l));
        http::client client;
        auto url = sgcl::string("http://127.0.0.1:" + std::to_string(l->local_endpoint().port()) + "/up");
        // the body's bytes, read by a stream of the program's own from the start for each request (Go: a
        // bytes.Reader over the same slice): each read copies from them, no copy of the whole body first
        static std::string fill;
        fill.assign(size, 'p');
        struct FromStart {
            using families = sgcl::families<sgcl::io::family::reader>;
            size_t at = 0;
            sgcl::expected<size_t, sgcl::io::error> read(sgcl::span<byte> b) {
                const size_t k = std::min(b.size(), fill.size() - at);
                std::copy_n(reinterpret_cast<const byte*>(fill.data()) + at, k, b.data());
                at += k;
                return k;
            }
        };
        const sgcl::string whole(fill);   // put_mem_16m: one string, set as each request's body (shared, no copy)
        size_t check = 0;
        auto run = [&](long count) -> task<> {
            for (long i = 0; i < count; ++i) {
                http::request req("PUT", url);
                if (in_memory) {
                    req.set_body(whole);
                } else {
                    req.set_body(sgcl::io::reader(sgcl::make_tracked<FromStart>()), uint64_t(size));
                }
                auto res = co_await client.async_send(req);
                if (res) {
                    auto t = co_await res->async_text();
                    check += t && *t == "ok";
                }
            }
        };
        spawn(run(n / 10 + 1)).wait();   // warm, the connection made
        check = 0;
        auto t0 = bench::Clock::now();
        spawn(run(n)).wait();
        report(what.c_str(), bench::seconds_since(t0), double(n));
        client.close_idle_connections();
        origin.close();
        (void)serving.wait();
        ok = check == size_t(n);
    } else if (what == "ip_set_contains" || what == "prefix_map_lookup") {
        n = n ? n : 20000000;
        Networks nets;
        ip_set s;
        prefix_map<int> m;
        int value = 0;
        nets.each([&](const ip_network& x) {
            s.add(x);
            m.insert_or_assign(x, ++value);
        });
        const bool set = what == "ip_set_contains";
        long hits = 0;
        const size_t mask = nets.probes.size() - 1;
        auto t0 = bench::Clock::now();
        if (set) {
            for (long i = 0; i < n; ++i) {
                hits += s.contains(nets.probes[size_t(i) & mask]);
            }
        } else {
            for (long i = 0; i < n; ++i) {
                const int* v = m.lookup(nets.probes[size_t(i) & mask]);
                hits += v ? (*v & 1) + 1 : 0;
            }
        }
        report(what.c_str(), bench::seconds_since(t0), double(n));
        std::printf("check %ld\n", hits);
        ok = hits > 0;
    } else if (what == "ip_set_equal" || what == "ip_set_text") {
        const bool equal = what == "ip_set_equal";
        n = n ? n : (equal ? 2000 : 1500);
        Networks nets;
        ip_set s;
        nets.each([&](const ip_network& x) { s.add(x); });
        const ip_set t = s;
        long check = 0;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            check += equal ? long(s == t) : long(s.to_string().size());
        }
        report(what.c_str(), bench::seconds_since(t0), double(n));
        std::printf("check %ld\n", check);
        ok = check > 0;
    } else if (what == "scram_derive") {
        n = n ? n : 2000;
        const sgcl::vector<sgcl::byte> salt(16, sgcl::byte(0x5A));
        size_t check = 0;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            auto c = sasl::scram_credentials::derive("pencil-of-a-length", sasl::scram_hash::sha256, salt, 4096);
            check += c.stored_key.size() + c.server_key.size();
        }
        report("scram_derive", bench::seconds_since(t0), double(n));
        ok = check == size_t(n) * 64;
    } else if (what == "scram_exchange") {
        n = n ? n : 2000;
        auto creds = sasl::scram_credentials::derive(sgcl::string("pencil-of-a-length"), sasl::scram_hash::sha256);
        long check = 0;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            sasl::scram_client c(sasl::scram_hash::sha256, sgcl::string("user"), sgcl::string("pencil-of-a-length"));
            sasl::scram_server s(sasl::scram_hash::sha256, [&creds](const sgcl::string&) -> sgcl::optional<sasl::scram_credentials> { return creds; });
            auto m1 = s.first(c.first());
            auto m2 = c.final(*m1);
            auto m3 = s.final(m2->as_string_view());   // the client-final, a crypto::secret_text (DESIGN 1006)
            check += m3 && c.verify(*m3) && s.authenticated();
        }
        report("scram_exchange", bench::seconds_since(t0), double(n));
        ok = check == n;
    } else if (what == "basic_encode") {
        n = n ? n : 5000000;
        size_t check = 0;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            auto v = http::detail::basic_credentials("aladdin", "open-sesame-of-24-chars!");
            check += v.as_string_view().size();
        }
        report(what.c_str(), bench::seconds_since(t0), double(n));
        ok = check == size_t(n) * 50;   // "Basic " and the 44 characters of 32 bytes
    } else if (what == "basic_decode") {
        n = n ? n : 5000000;
        const std::string field = "Basic YWxhZGRpbjpvcGVuLXNlc2FtZS1vZi0yNC1jaGFycyE=";
        size_t check = 0;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            auto c = http::detail::read_basic(field);
            check += c ? c->user.size() + c->password.as_string_view().size() : 0;
        }
        report(what.c_str(), bench::seconds_since(t0), double(n));
        ok = check == size_t(n) * 31;
    } else if (what == "auth_line") {
        n = n ? n : 5000000;
        static const char response[] = "\0user@example.com\0open-sesame-of-24-chars!";
        const sgcl::span<const sgcl::byte> secret(reinterpret_cast<const sgcl::byte*>(response), sizeof response - 1);
        size_t check = 0;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            auto line = sgcl::net::detail::base64_secret_line("AUTH PLAIN ", secret, "\r\n");
            check += line.size();
        }
        report(what.c_str(), bench::seconds_since(t0), double(n));
        ok = check == size_t(n) * 69;   // 11, the 56 characters of 42 bytes, 2
    } else if (what == "auth_decode" || what == "auth_decode_2k") {
        n = n ? n : (what == "auth_decode" ? 5000000 : 200000);
        std::string text = "AHVzZXJAZXhhbXBsZS5jb20Ab3Blbi1zZXNhbWUtb2YtMjQtY2hhcnMh";
        size_t want = 42;
        if (what == "auth_decode_2k") {
            sgcl::vector<sgcl::byte> raw(2048);
            for (size_t i = 0; i < raw.size(); ++i) {
                raw[i] = sgcl::byte((i * 131 + 7) & 0xFF);
            }
            text = std::string(sgcl::encoding::base64::standard.encode(raw).as_string_view());
            want = 2048;
        }
        size_t check = 0;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            sgcl::crypto::secret_bytes out;
            check += sgcl::net::detail::decode_base64_secret(text, out) ? out.size() : 0;
        }
        report(what.c_str(), bench::seconds_since(t0), double(n));
        ok = check == size_t(n) * want;
    } else if (what == "scram_parse") {
        n = n ? n : 2000000;
        const sgcl::vector<sgcl::byte> salt(16, sgcl::byte(0x5A));
        auto creds = sasl::scram_credentials::derive("pencil-of-a-length", sasl::scram_hash::sha256, salt, 4096);
        const sgcl::crypto::secret_text text = creds.to_string();
        size_t check = 0;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            auto c = sasl::scram_credentials::parse(text.as_string_view());
            check += c ? c->stored_key.size() + c->server_key.size() : 0;
        }
        report(what.c_str(), bench::seconds_since(t0), double(n));
        ok = check == size_t(n) * 64;
    } else if (what == "sse_c_key") {
        n = n ? n : 2000000;
        // the key of bytes 0 to 31 and its MD5 (python3: base64 of hashlib.md5(bytes(range(32))))
        auto req = http::test_request("PUT", "/bucket/key");
        req.set_header("x-amz-server-side-encryption-customer-algorithm", "AES256");
        req.set_header("x-amz-server-side-encryption-customer-key", "AAECAwQFBgcICQoLDA0ODxAREhMUFRYXGBkaGxwdHh8=");
        req.set_header("x-amz-server-side-encryption-customer-key-MD5", "tP/LI3N87DFaSk0aoqYgzg==");
        size_t check = 0;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            auto k = sgcl::net::s3::detail::customer_key(req);
            check += k && *k ? 1 : 0;
        }
        report(what.c_str(), bench::seconds_since(t0), double(n));
        ok = check == size_t(n);
    } else if (what == "digest_md5" || what == "digest_sha256") {
        n = n ? n : 2000000;
        http::detail::DigestInput in;
        in.algorithm.hash = what == "digest_md5" ? http::detail::DigestHash::md5 : http::detail::DigestHash::sha256;
        in.user = "Mufasa";
        in.realm = "testrealm@host.com";
        in.password = "Circle Of Life";
        in.method = "GET";
        in.uri = "/dir/index.html";
        in.nonce = "dcd98b7102dd2f0e8b11d0f600bfb0c093";
        in.cnonce = "0a4f113b";
        in.nc = "00000001";
        in.qop = "auth";
        const size_t want = what == "digest_md5" ? 32 : 64;
        size_t check = 0;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            check += http::detail::digest_response(in).size();
        }
        report(what.c_str(), bench::seconds_since(t0), double(n));
        // RFC 2617 section 3.5's response, the MD5 form's known answer
        ok = check == size_t(n) * want && (what != "digest_md5" || http::detail::digest_response(in) == "6629fae49393a05397450978507c4ef1");
    } else if (what == "jar_save_hex" || what == "jar_load_hex") {
        n = n ? n : 100000;
        http::cookie_jar jar;
        const sgcl::net::url origin("https://www.example.com/");
        sgcl::vector<http::cookie> set;
        for (int i = 0; i < 20; ++i) {
            std::string v(64, '\0');
            for (size_t j = 0; j < v.size(); ++j) {
                v[j] = char(0x80 + (i * 7 + j) % 64);   // continuation bytes alone: not UTF-8, no control
            }
            set.push_back(http::cookie(sgcl::string("c" + std::to_string(i)), sgcl::string(v)));
        }
        jar.set_cookies(origin, set);
        const sgcl::string text = jar.to_json(true);
        size_t check = 0;
        auto t0 = bench::Clock::now();
        if (what == "jar_save_hex") {
            for (long i = 0; i < n; ++i) {
                check += jar.to_json(true).size() == text.size();
            }
        } else {
            for (long i = 0; i < n; ++i) {
                check += jar.load_json(text).has_value();
            }
        }
        report(what.c_str(), bench::seconds_since(t0), double(n));
        ok = check == size_t(n) && text.as_string_view().find("value_hex") != std::string_view::npos;
    } else if (what == "bind_json" || what == "bind_form" || what == "bind_query") {
        n = n ? n : 500000;
        long check = 0;
        const std::string query = std::string("/orders?") + OrderForm;
        auto run = [&]() -> task<> {
            for (long i = 0; i < n; ++i) {
                if (what == "bind_json") {
                    auto r = http::test_request("POST", "/orders", OrderJson);
                    auto o = co_await r.async_json<order>();
                    check += o && order_ok(*o);
                } else if (what == "bind_form") {
                    auto r = http::test_request("POST", "/orders", OrderForm);
                    r.set_header("Content-Type", "application/x-www-form-urlencoded");
                    auto o = co_await r.async_form<order>();
                    check += o && order_ok(*o);
                } else {
                    auto r = http::test_request("GET", sgcl::string(query));
                    auto o = r.query<order>();
                    check += o && order_ok(*o);
                }
            }
        };
        auto t0 = bench::Clock::now();
        spawn(run()).wait();
        report(what.c_str(), bench::seconds_since(t0), double(n));
        ok = check == n;
    } else if (what == "resp_json") {
        n = n ? n : 1000000;
        auto o = sgcl::encoding::json::parse<order>(sgcl::string(OrderJson)).value();
        long check = 0;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            http::response_recorder rec;
            auto w = rec.writer();
            check += w.json(o) && rec.body().size() > 100;
        }
        report("resp_json", bench::seconds_since(t0), double(n));
        ok = check == n;
    } else if (what == "mw_security" || what == "mw_real_ip" || what == "mw_timeout") {
        n = n ? n : 1000000;
        http::server srv;
        if (what == "mw_security") {
            srv.use(http::security_headers());
        } else if (what == "mw_real_ip") {
            srv.use(http::real_ip(ip_set("192.0.2.0/24, 10.0.0.0/8")));
        } else {
            n = argc > 3 ? n : 300000;
            srv.use(http::timeout(std::chrono::seconds(5)));
        }
        const bool real = what == "mw_real_ip";
        srv.route("/hello", [real](http::request r, http::response_writer w) {
            if (real && r.remote_endpoint().port() != 0) {
                w.set_status(500);
            }
            w.write("hello");
        });
        auto t0 = bench::Clock::now();
        long check = through_chain(srv, n, [real](http::request& r) {
            if (real) {
                r.set_header("X-Forwarded-For", "198.51.100.17, 203.0.113.5, 10.1.2.3");
            }
        });
        report(what.c_str(), bench::seconds_since(t0), double(n));
        ok = check == n;
    } else if (what == "bearer_jwt") {
        n = n ? n : 20000;
        auto key = sgcl::crypto::jose::jwk::generate(sgcl::crypto::jose::algorithm::es256, {.kid = "k1"});
        auto claims = sgcl::encoding::json::object({{"iss", "https://login.example"}, {"sub", "ann"}, {"aud", "https://api.example"}, {"client_id", "web"},
                                                    {"scope", "orders:read orders:write"}, {"exp", sgcl::time::now().unix_seconds() + 3600},
                                                    {"iat", sgcl::time::now().unix_seconds()}, {"jti", "j-1"}});
        sgcl::crypto::jose::sign_options so;
        so.header = sgcl::encoding::json::object({{"typ", "at+jwt"}});
        const sgcl::string token = sgcl::string::concat("Bearer ", sgcl::crypto::jose::jwt::sign(claims, key, so));
        oidc::bearer_auth::options o;
        o.audience = "https://api.example";
        o.scopes = {sgcl::string("orders:read")};
        http::server srv;
        srv.use(oidc::bearer_auth(sgcl::crypto::jose::jwk_set{key.public_key()}, "https://login.example", o));
        srv.route("/hello", [](http::request, http::response_writer w) { w.write("hello"); });
        auto t0 = bench::Clock::now();
        long check = through_chain(srv, n, [&token](http::request& r) { r.set_header("Authorization", token); });
        report("bearer_jwt", bench::seconds_since(t0), double(n));
        ok = check == n;
    } else if (what == "hdr_get_ctext" || what == "hdr_get_kept") {
        // headers::get by name (DESIGN 973): the name from C text, which the parameter reads where it lies, and
        // from a kept string; the value found is a string made of the field's slice either way
        n = n ? n : 20000000;
        http::headers h;
        for (auto& f : HeadFields) {
            h.add(f[0], f[1]);
        }
        const size_t k = std::size(HeadNames);
        sgcl::string names[k];
        for (size_t i = 0; i < k; ++i) {
            names[i] = HeadNames[i];
        }
        size_t check = 0;
        auto t0 = bench::Clock::now();
        if (what == "hdr_get_ctext") {
            for (long i = 0; i < n; ++i) {
                check += h.get(HeadNames[size_t(i) % k]).size();
            }
        } else {
            for (long i = 0; i < n; ++i) {
                check += h.get(names[size_t(i) % k]).size();
            }
        }
        report(what.c_str(), bench::seconds_since(t0), double(n));
        ok = check == size_t(n / 4) * 40 + (n % 4 > 0 ? 16 : 0) + (n % 4 > 1 ? 16 : 0) + (n % 4 > 2 ? 8 : 0);
    } else if (what == "req_ctext" || what == "req_kept") {
        // a request to send made of its method and URL (DESIGN 973): both kept, so a C text makes a string at the
        // call, as before; the URL parsed by the constructor
        n = n ? n : 2000000;
        const char* const method = "GET";
        const char* const target = "https://api.example.com/v1/users?limit=50";
        const sgcl::string kept_method(method);
        const sgcl::string kept_target(target);
        size_t check = 0;
        auto t0 = bench::Clock::now();
        if (what == "req_ctext") {
            for (long i = 0; i < n; ++i) {
                http::request r(method, target);
                check += r.method().size();
            }
        } else {
            for (long i = 0; i < n; ++i) {
                http::request r(kept_method, kept_target);
                check += r.method().size();
            }
        }
        report(what.c_str(), bench::seconds_since(t0), double(n));
        ok = check == size_t(n) * 3;
    } else if (what == "req_cookie_ctext" || what == "req_cookie_kept") {
        // request::cookie by name in a Cookie field of four cookies (DESIGN 973): the name from C text and from a
        // kept string
        n = n ? n : 10000000;
        http::request r("GET", "https://example.com/");
        r.set_header("Cookie", "a=1; session=abc123; theme=dark; lang=en");
        const size_t k = std::size(CookieNames);
        sgcl::string names[k];
        for (size_t i = 0; i < k; ++i) {
            names[i] = CookieNames[i];
        }
        size_t check = 0;
        auto t0 = bench::Clock::now();
        if (what == "req_cookie_ctext") {
            for (long i = 0; i < n; ++i) {
                check += r.cookie(CookieNames[size_t(i) % k]).size();
            }
        } else {
            for (long i = 0; i < n; ++i) {
                check += r.cookie(names[size_t(i) % k]).size();
            }
        }
        report(what.c_str(), bench::seconds_since(t0), double(n));
        ok = check == size_t(n / 4) * 12 + (n % 4 > 0 ? 6 : 0) + (n % 4 > 1 ? 4 : 0) + (n % 4 > 2 ? 2 : 0);
    } else if (what == "session_memory") {
        n = n ? n : 300000;
        http::server srv;
        srv.use(http::sessions::in_memory());
        srv.route("POST /login", [](http::request r, http::response_writer w) {
            http::session(r).set("user", "bob");
            w.write("in");
        });
        srv.route("GET /me", [](http::request r, http::response_writer w) {
            w.write(http::session(r).get("user"));
        });
        sgcl::string cookie;   // "__Host-session=<id>", from the login's Set-Cookie
        {
            auto req = http::test_request("POST", "/login");
            http::response_recorder rec;
            rec.serve(srv, req);
            const sgcl::string set = rec.headers().get("Set-Cookie");
            const std::string_view v = set.as_string_view();
            cookie = sgcl::string(v.substr(0, v.find(';')));
        }
        long check = 0;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            auto req = http::test_request("GET", "/me");
            req.set_header("Cookie", cookie);
            http::response_recorder rec;
            rec.serve(srv, req);
            check += rec.status() == 200 && rec.body() == "bob";   // the session found: its value read
        }
        report("session_memory", bench::seconds_since(t0), double(n));
        ok = check == n && cookie.size() == 15 + 22;
    } else if (what == "session_save") {
        n = n ? n : 200000;
        http::server srv;
        srv.use(http::sessions::in_memory());
        srv.route("POST /login", [](http::request r, http::response_writer w) {
            http::session(r).set("user", "bob");
            w.write("in");
        });
        srv.route("GET /count", [](http::request r, http::response_writer w) {
            http::session ses(r);
            ses.set("n", ses.get("n").size() < 8 ? sgcl::string("12345678") : sgcl::string("1234567"));   // changed: saved each time
            w.write(ses.get("user"));
        });
        sgcl::string cookie;
        {
            auto req = http::test_request("POST", "/login");
            http::response_recorder rec;
            rec.serve(srv, req);
            const sgcl::string set = rec.headers().get("Set-Cookie");
            const std::string_view v = set.as_string_view();
            cookie = sgcl::string(v.substr(0, v.find(';')));
        }
        long check = 0;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            auto req = http::test_request("GET", "/count");
            req.set_header("Cookie", cookie);
            http::response_recorder rec;
            rec.serve(srv, req);
            check += rec.status() == 200 && rec.body() == "bob" && !rec.headers().contains("Set-Cookie");   // found, saved, no new id
        }
        report("session_save", bench::seconds_since(t0), double(n));
        ok = check == n;
    } else if (what == "upload_create") {
        n = n ? n : 100000;
        http::uploads up(sgcl::io::memory_fs(), {.sync = false});
        http::server srv;
        srv.route("/uploads/", up.serve());
        long check = 0;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            auto req = http::test_request("POST", "/uploads/");
            req.set_header("Tus-Resumable", "1.0.0");
            req.set_header("Upload-Length", "0");
            http::response_recorder rec;
            rec.serve(srv, req);
            check += rec.status() == 201;
        }
        report("upload_create", bench::seconds_since(t0), double(n));
        ok = check == n && up.unfinished() == 0;
    } else if (what == "jar_remove_ctext" || what == "jar_remove_kept") {
        // cookie_jar::remove of a cookie the jar does not hold (DESIGN 973): the domain lowered and the 20 cookies
        // of its bucket compared by path and name, nothing removed; three texts from C text and from kept strings
        n = n ? n : 2000000;
        http::cookie_jar jar;
        const sgcl::net::url origin("https://www.example.com/");
        sgcl::vector<http::cookie> set;
        for (int i = 0; i < 20; ++i) {
            set.push_back(http::cookie(sgcl::string("c" + std::to_string(i)), sgcl::string("v")));
        }
        jar.set_cookies(origin, set);
        const char* const domain = "www.example.com";
        const char* const path = "/";
        const char* const name = "missing";
        const sgcl::string kept_domain(domain), kept_path(path), kept_name(name);
        size_t check = 0;
        auto t0 = bench::Clock::now();
        if (what == "jar_remove_ctext") {
            for (long i = 0; i < n; ++i) {
                check += jar.remove(domain, path, name) ? 0 : 1;
            }
        } else {
            for (long i = 0; i < n; ++i) {
                check += jar.remove(kept_domain, kept_path, kept_name) ? 0 : 1;
            }
        }
        report(what.c_str(), bench::seconds_since(t0), double(n));
        ok = check == size_t(n) && jar.size() == 20;
    } else if (what == "ws_send_ctext64" || what == "ws_send_kept64" || what == "ws_send_ctext4k" || what == "ws_send_kept4k") {
        // websocket::send(text) on the program's thread (DESIGN 973: a string_view, lent to the frame's writer until
        // its wait ends): the server counts the bytes, and the closing binary message's answer checks them
        const bool big = what.ends_with("4k");
        const bool kept = what.find("kept") != std::string::npos;
        const size_t size = big ? 4096 : 64;
        n = n ? n : 30000;
        http::server server = ws_sink();
        auto l = tcp::listen("127.0.0.1:0");
        auto serving = spawn(server.async_serve(*l));
        auto c = http::websocket::connect(sgcl::string("ws://127.0.0.1:" + std::to_string(l->local_endpoint().port()) + "/ws"));
        if (!c) {
            std::fprintf(stderr, "connect: %s\n", std::string(c.error().message().as_string_view()).c_str());
            return 1;
        }
        const sgcl::string message(std::string(size, 'm'));
        long sent = 0;
        auto t0 = bench::Clock::now();
        if (kept) {
            for (long i = 0; i < n; ++i) {
                sent += c->send(message) ? 1 : 0;
            }
        } else if (big) {
            for (long i = 0; i < n; ++i) {
                sent += c->send(ws_text.m4k) ? 1 : 0;
            }
        } else {
            for (long i = 0; i < n; ++i) {
                sent += c->send(ws_text.m64) ? 1 : 0;
            }
        }
        const byte end[1] = {byte(0)};
        uint64_t check = 0;
        if (c->send(sgcl::span<const byte>(end, 1))) {
            if (auto m = c->receive()) {
                check = std::stoull(std::string(m->text().as_string_view()));
            }
        }
        report(what.c_str(), bench::seconds_since(t0), double(n));
        (void)c->close();
        server.close();
        (void)serving.wait();
        ok = sent == n && check == uint64_t(n) * size;
    } else if (what == "serve_file_kept") {
        n = n ? n : 30000;
        const char* tmp = std::getenv("TMPDIR");
        const std::string dir = std::string(tmp ? tmp : "/tmp") + "/sgcl_bench_servef_" + std::to_string(::getpid());
        (void)sgcl::io::mkdir_all(sgcl::string(dir));
        {
            std::string data(1 << 20, '\0');
            for (size_t i = 0; i < data.size(); ++i) {
                data[i] = char('a' + i % 26);
            }
            (void)sgcl::io::write_file(sgcl::string(dir + "/f.bin"), sgcl::string(data));
        }
        const sgcl::string path(dir + "/f.bin");   // the kept string: the file's name, no copy
        size_t check = 0;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            auto req = http::test_request("GET", "/f.bin");
            req.set_header("Range", "bytes=1000-1999");
            http::response_recorder rec;
            http::serve_file(req, rec.writer(), path);
            check += rec.status() == 206 && rec.body().size() == 1000;
        }
        report(what.c_str(), bench::seconds_since(t0), double(n));
        (void)sgcl::io::remove_all(sgcl::string(dir));
        ok = check == size_t(n);
    } else {
        std::fprintf(stderr, "unknown case %s\n", what.c_str());
        return 2;
    }
    sgcl::async::scheduler::stop();
    return ok ? 0 : 1;
}
