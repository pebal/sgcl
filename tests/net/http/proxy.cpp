//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// http: the client's proxies. NO_PROXY's matcher and the proxy's URL by
// table; the environment (each variable set and unset per test, restored
// after it); requests through a forward proxy written here
// (proxy_server.h): absolute-form for http://, CONNECT's tunnel for
// https:// with HTTP/1.1 and HTTP/2 to the origin over it, Basic
// credentials from the URL, 407 and other refusals as errors, answers that
// are not responses, the pool keyed by proxy and origin, an https:// proxy
// (TLS to the proxy, and TLS in TLS to an https:// origin), SOCKS5 proxies
// (socks5:// resolving here, socks5h:// at the proxy), redirects across
// both, the dial function given the proxy's URL, a timeout; and the client
// through a proxy written in Go (go_proxy/main.go; skipped without go).
#include <tests/types.h>
#include <tests/common/memory_meter_internal.h>
#include <tests/net/helper_process.h>
#include <tests/net/loopback_target.h>
#include <tests/common/temp_dir.h>
#include <tests/source_root.h>
#include <tests/net/socks5_server.h>
#include <tests/net/http/head_search_count.h>
#include <tests/net/http/proxy_server.h>
#include <sgcl/net/http/http.h>
// the library's own states the test reads (DESIGN 571 point 2: src/, never installed)
#include <src/net/http/client_state.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <algorithm>
#include <array>
#include <atomic>
#include <fstream>
#include <mutex>
#include <optional>
#include <sstream>
#include <unistd.h>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

using namespace sgcl;
using namespace std::chrono_literals;
using sgcl_test::HttpProxyServer;
using sgcl_test::Socks5TestServer;

namespace {
    std::string text(const sgcl::string& s) {
        return std::string(s.data(), s.size());
    }

    std::string body_of(const expected<net::http::response, io::error>& r) {
        if (!r) {
            return "<" + text(r.error().message()) + ">";
        }
        auto t = r->text();
        return t ? text(*t) : "<" + text(t.error().message()) + ">";
    }

    std::string testdata(const std::string& name) {
        return (source_root() / "tests/net/tls_testdata" / name).string();
    }

    std::string slurp(const std::string& path) {
        std::ifstream in(path);
        std::stringstream s;
        s << in.rdbuf();
        return s.str();
    }

    net::tls::config server_tls(bool h2) {
        net::tls::config c;
        c.identities = {net::tls::identity(sgcl::string(slurp(testdata("ecdsa.pem"))), sgcl::string(slurp(testdata("ecdsa.key"))).as_span())};
        c.alpn = h2 ? vector<sgcl::string>{sgcl::string("h2"), sgcl::string("http/1.1")} : vector<sgcl::string>{sgcl::string("http/1.1")};
        return c;
    }

    crypto::x509::certificate_pool test_roots() {
        return crypto::x509::certificate_pool::from_pem(sgcl::string(slurp(testdata("ca.pem"))));
    }

    // The environment's proxy variables, all unset for the test and put
    // back as they were after it
    class ProxyEnvironment {
    public:
        ProxyEnvironment() {
            for (const char* n : Names) {
                const char* v = std::getenv(n);
                _saved.emplace_back(n, v ? std::optional<std::string>(v) : std::nullopt);
                ::unsetenv(n);
            }
        }

        ~ProxyEnvironment() {
            for (auto& [n, v] : _saved) {
                if (v) {
                    ::setenv(n.c_str(), v->c_str(), 1);
                } else {
                    ::unsetenv(n.c_str());
                }
            }
        }

        void set(const char* name, const std::string& value) {
            ::setenv(name, value.c_str(), 1);
        }

        static constexpr const char* Names[] = {"http_proxy", "HTTP_PROXY", "https_proxy", "HTTPS_PROXY", "all_proxy", "ALL_PROXY", "no_proxy", "NO_PROXY"};

    private:
        std::vector<std::pair<std::string, std::optional<std::string>>> _saved;
    };

    // An origin of the program's: GET /hi, a POST echo, the request's
    // target and Host told back, a redirect to a URL given in the query
    // An origin on 127.0.0.1, dialled by that address (DESIGN 1482); with
    // `both_loopbacks` on [::1] at the same port too, for a test whose proxy
    // or client resolves the name localhost, whichever address the race
    // takes (`both` false when no port held both: the test skips)
    struct Origin {
        net::http::server srv;
        net::listener listener;
        net::listener listener6;
        async::task<expected<void, io::error>> serving;
        async::task<expected<void, io::error>> serving6;
        bool both = false;

        explicit Origin(const optional<net::tls::config>& tls = nullopt, bool both_loopbacks = false) {
            srv.route("GET /hi", [](net::http::request req, net::http::response_writer w) {
                w.write("hi over " + req.proto() + "\n");
            });
            srv.route("POST /echo", [](net::http::request req, net::http::response_writer w) -> async::task<> {
                auto b = co_await req.async_text();
                w.write(b ? *b : sgcl::string("<no body>"));
            });
            srv.route("GET /who", [](net::http::request req, net::http::response_writer w) {
                w.write(req.header("Host") + " " + req.header("Proxy-Authorization") + "|");
            });
            srv.route("GET /go", [](net::http::request req, net::http::response_writer w) { w.redirect(req.query("to")); });
            if (both_loopbacks) {
                auto pair = tls ? sgcl_test::listen_both_loopbacks([&tls](const sgcl::string& at) { return net::tls::listen(at, *tls); })
                                : sgcl_test::listen_both_loopbacks();
                both = pair.ok;
                listener = pair.v4;
                listener6 = pair.v6;
            } else {
                listener = tls ? *net::tls::listen("127.0.0.1:0", *tls) : *net::tcp::listen("127.0.0.1:0");
            }
            if (listener) {
                serving = async::spawn(srv.async_serve(listener));
            }
            if (listener6) {
                serving6 = async::spawn(srv.async_serve(listener6));
            }
        }

        ~Origin() {
            srv.close();
            if (listener) {
                (void)serving.wait();
            }
            if (listener6) {
                (void)serving6.wait();
            }
        }

        uint16_t port() const {
            return listener.local_endpoint().port();
        }

        sgcl::string url(const std::string& path, const char* scheme = "http", const char* host = "127.0.0.1") const {
            return sgcl::string(std::string(scheme) + "://" + host + ":" + std::to_string(port()) + path);
        }
    };

    bool matches(const char* list, const char* host, uint16_t port = 80) {
        return net::http::detail::no_proxy_matches(list, host, port);
    }

    bool have(const char* tool) {
        return test_helpers::have_tool(tool);
    }

    const std::string& go_proxy() {
        static std::string path = [] {
            if (!have("go")) {
                return std::string();
            }
            return test_helpers::go_helper("tests/net/go_proxy/main.go", "sgcl_go_proxy_http");
        }();
        return path;
    }
}

TEST(HttpProxyMatch_Tests, NoProxyByTable) {
    struct Case {
        const char* list;
        const char* host;
        uint16_t port;
        bool direct;
    };
    const Case cases[] = {
        {"", "example.com", 80, false},
        {"*", "example.com", 80, true},
        {"*", "10.0.0.1", 443, true},
        {"example.com", "example.com", 80, true},
        {"example.com", "www.example.com", 80, true},       // a name and every name under it
        {"example.com", "a.b.example.com", 80, true},
        {"example.com", "notexample.com", 80, false},
        {"example.com", "example.com.au", 80, false},
        {".example.com", "example.com", 80, true},          // curl: the leading dot changes nothing
        {".example.com", "www.example.com", 80, true},
        {"*.example.com", "www.example.com", 80, true},
        {"*.example.com", "example.com", 80, true},
        {"EXAMPLE.com", "www.Example.COM", 80, true},       // without regard to case
        {"example.com.", "example.com", 80, true},          // a trailing dot on either side
        {"example.com", "example.com.", 80, true},
        {"example.com:8080", "example.com", 8080, true},    // a port
        {"example.com:8080", "example.com", 80, false},
        {"localhost, 127.0.0.1", "127.0.0.1", 80, true},    // commas and spaces
        {"a.com b.com\tc.com", "c.com", 80, true},
        {",,a.com,,", "a.com", 80, true},
        {"10.0.0.1", "10.0.0.1", 80, true},                 // an address
        {"10.0.0.1", "10.0.0.2", 80, false},
        {"10.0.0.1:443", "10.0.0.1", 443, true},
        {"10.0.0.1:443", "10.0.0.1", 80, false},
        {"10.0.0.0/8", "10.200.1.1", 80, true},             // a network
        {"10.0.0.0/8", "11.0.0.1", 80, false},
        {"10.0.0.0/8", "ten.example", 80, false},           // nothing is resolved
        {"::1", "[::1]", 80, true},
        {"[::1]", "::1", 80, true},
        {"[::1]:8080", "[::1]", 8080, true},
        {"[::1]:8080", "[::1]", 80, false},
        {"2001:db8::/32", "[2001:db8::5]", 80, true},
        {"2001:db8::/32", "[2001:db9::5]", 80, false},
        {"::ffff:10.0.0.1", "10.0.0.1", 80, true},          // the same address mapped
        {"127.0.0.1", "localhost", 80, false},              // an address never matches a name
        {"localhost", "127.0.0.1", 80, false},
        {"example.com:http", "example.com", 80, false},     // a port that is not a number
        {"[::1", "::1", 80, false},
        {".", "example.com", 80, false},
        {"*.", "example.com", 80, false},
    };
    for (auto& k : cases) {
        EXPECT_EQ(matches(k.list, k.host, k.port), k.direct) << "'" << k.list << "' " << k.host << ":" << k.port;
    }
}

TEST(HttpProxyMatch_Tests, TheProxysUrl) {
    using net::http::detail::parse_proxy_url;
    using net::http::detail::ProxyKind;
    auto p = parse_proxy_url("http://proxy.example:3128");
    ASSERT_TRUE(p);
    EXPECT_EQ(p->kind, ProxyKind::http);
    EXPECT_EQ(text(p->address()), "proxy.example:3128");
    EXPECT_FALSE(p->has_credentials());
    auto bare = parse_proxy_url("proxy.example:3128");   // http:// when no scheme is written
    ASSERT_TRUE(bare);
    EXPECT_EQ(bare->kind, ProxyKind::http);
    EXPECT_EQ(text(bare->shown), "http://proxy.example:3128");
    EXPECT_EQ(parse_proxy_url("http://p")->port, 80);   // the scheme's ports
    EXPECT_EQ(parse_proxy_url("https://p")->port, 443);
    EXPECT_EQ(parse_proxy_url("socks5://p")->port, 1080);
    EXPECT_EQ(parse_proxy_url("socks5h://p")->port, 1080);
    EXPECT_EQ(parse_proxy_url("SOCKS5H://p")->kind, ProxyKind::socks5h);
    auto creds = parse_proxy_url("http://us%40er:p%3Ass@[::1]:8080/ignored?x#y");
    ASSERT_TRUE(creds);
    EXPECT_EQ(text(creds->username), "us@er");
    static_assert(std::is_same_v<decltype(creds->password), crypto::secret_text>);   // DESIGN 769
    EXPECT_TRUE(creds->password.equals("p:ss"));
    EXPECT_EQ(text(creds->host), "[::1]");
    EXPECT_EQ(text(creds->address()), "[::1]:8080");
    EXPECT_EQ(text(creds->shown), "http://[::1]:8080");   // no credentials where an error shows it
    EXPECT_EQ(text(creds->named), "http://us%40er@[::1]:8080");   // the pool key's text: the user as written, no password
    EXPECT_TRUE(creds->basic().equals("Basic dXNAZXI6cDpzcw=="));   // a secret_text (DESIGN 1033)
    EXPECT_EQ(parse_proxy_url("ftp://p:21").error().code(), net::errc::unsupported_scheme);
    EXPECT_EQ(parse_proxy_url("socks4://p").error().code(), net::errc::unsupported_scheme);
    EXPECT_EQ(parse_proxy_url("http://").error().code(), net::errc::invalid_url);
    EXPECT_EQ(parse_proxy_url("http://p:99999").error().code(), net::errc::invalid_url);
    EXPECT_EQ(parse_proxy_url("http://p:0").error().code(), net::errc::invalid_url);
    EXPECT_EQ(parse_proxy_url("").error().code(), net::errc::invalid_url);
    EXPECT_EQ(parse_proxy_url("socks5://").error().code(), net::errc::invalid_url);
}

namespace {
    // The blocks the program's operator delete frees while armed, on every
    // thread, that hold the needle (the probe runs inside operator delete:
    // static storage, nothing allocated, no lock). A store of armed and a
    // load of inside on one side, the other way round on the probe's
    // (seq_cst both): after stop() no probe reads the needle (RULES 14,
    // pitfall 23)
    struct FreedNeedle {
        std::atomic<bool> armed{false};
        std::atomic<size_t> inside{0};
        std::atomic<size_t> blocks{0};
        char needle[64];
        size_t length = 0;
    };

    FreedNeedle freed_needle;

    void record_needle(const void* p, size_t n) noexcept {
        FreedNeedle& f = freed_needle;
        f.inside.fetch_add(1, std::memory_order_seq_cst);
        if (f.armed.load(std::memory_order_seq_cst) && f.length != 0 && n >= f.length) {
            const auto* b = static_cast<const char*>(p);
            for (size_t i = 0; i + f.length <= n; ++i) {
                size_t k = 0;
                while (k < f.length && b[i + k] == f.needle[k]) {
                    ++k;
                }
                if (k == f.length) {
                    f.blocks.fetch_add(1, std::memory_order_relaxed);
                    break;
                }
            }
        }
        f.inside.fetch_sub(1, std::memory_order_seq_cst);
    }

    struct FreedNeedleWatch {
        explicit FreedNeedleWatch(std::string_view needle) {
            FreedNeedle& f = freed_needle;
            f.length = std::min(needle.size(), sizeof(f.needle));
            for (size_t i = 0; i < f.length; ++i) {
                f.needle[i] = needle[i];
            }
            f.blocks.store(0);
            memory_meter_detail::free_probe().store(record_needle, std::memory_order_release);
            f.armed.store(true, std::memory_order_seq_cst);
        }

        FreedNeedleWatch(const FreedNeedleWatch&) = delete;
        FreedNeedleWatch& operator=(const FreedNeedleWatch&) = delete;

        ~FreedNeedleWatch() {
            stop();
            memory_meter_detail::free_probe().store(nullptr, std::memory_order_release);
        }

        void stop() noexcept {
            freed_needle.armed.store(false, std::memory_order_seq_cst);
            while (freed_needle.inside.load(std::memory_order_seq_cst) != 0) {
                std::this_thread::yield();
            }
        }

        static size_t blocks() noexcept {
            return freed_needle.blocks.load();
        }
    };
}

// DESIGN 778: the password of a proxy's URL is percent-decoded straight
// into the target's secret_text, the decoding's own string zeroed before it
// is freed (RULES 3.17): no block freed while the URL is parsed holds the
// decoded password. The password is longer than a std::string's inline
// buffer (22 bytes in libc++), so its decoding allocates, and it has escapes
// (%21 is '!'), so the decoded text is never the URL's own. On 64964f204
// parse_proxy_url decoded it with url_unescape into a temporary std::string
// freed unzeroed: the count of the failure message
TEST(HttpProxyMatch_Tests, NoFreedBlockHoldsTheDecodedPassword) {
    {
        // the probe sees a block of the test's own, or this program's operator delete is not the meter's
        FreedNeedleWatch canary("canary-0123456789");
        void* block = ::operator new(64);
        auto* volatile p = static_cast<volatile char*>(block);
        const char* const c = "canary-0123456789";
        for (size_t i = 0; i < 17; ++i) {
            p[i] = c[i];
        }
        ::operator delete(block);
        canary.stop();
        if (FreedNeedleWatch::blocks() != 1) {
            GTEST_SKIP() << "operator delete is not memory_meter_new.cpp's in this build (a sanitizer, Windows)";
        }
    }
    using net::http::detail::parse_proxy_url;
    const sgcl::string url("http://user:proxy%21pass%21word-longer-than-the-sso-0123@proxy.example:3128");
    const char* const decoded = "proxy!pass!word-longer-than-the-sso-0123";
    size_t freed = 0;
    {
        FreedNeedleWatch watch(decoded);
        auto p = parse_proxy_url(url);
        ASSERT_TRUE(p);
        EXPECT_TRUE(p->password.equals(decoded));
        EXPECT_EQ(text(p->username), "user");
        p = parse_proxy_url(url);   // the target before it freed too
        ASSERT_TRUE(p);
        watch.stop();
        freed = FreedNeedleWatch::blocks();
    }
    EXPECT_EQ(freed, 0u) << "blocks freed with the decoded password";
}

// DESIGN 769: the key a proxy's connections are pooled under names the
// scheme, the user, the host and the port, and for a target with a password
// a keyed hash of it under the client's own key: no byte of the password,
// in clear or percent-encoded, is in the key; two passwords give two keys
// (no shared connection); the same password gives the same key for one
// client (the pool finds its connection) and another key for another
// client (the hash key is drawn per client)
TEST(HttpProxyMatch_Tests, ThePoolKeyHoldsNoByteOfThePassword) {
    using net::http::detail::parse_proxy_url;
    using net::http::detail::proxy_pool_key;
    const crypto::secret_bytes client_a = crypto::random::secret(32);
    const crypto::secret_bytes client_b = crypto::random::secret(32);
    auto with = parse_proxy_url("http://us%40er:p%3Ass@[::1]:8080");
    auto other = parse_proxy_url("http://us%40er:other@[::1]:8080");
    auto none = parse_proxy_url("http://us%40er@[::1]:8080");
    auto bare = parse_proxy_url("http://[::1]:8080");
    ASSERT_TRUE(with && other && none && bare);
    const std::string key = text(proxy_pool_key(*with, client_a));
    const std::string prefix = "http://us%40er@[::1]:8080#";
    EXPECT_EQ(key.substr(0, prefix.size()), prefix);
    ASSERT_EQ(key.size(), prefix.size() + 32);   // 128 bits of the HMAC as hex
    for (char c : key.substr(prefix.size())) {
        EXPECT_TRUE((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')) << c;
    }
    EXPECT_EQ(key.find("p:ss"), std::string::npos);
    EXPECT_EQ(key.find("p%3Ass"), std::string::npos);
    EXPECT_EQ(key.find("ss"), std::string::npos);
    EXPECT_EQ(text(proxy_pool_key(*with, client_a)), key);                 // the same client: the same key
    EXPECT_NE(text(proxy_pool_key(*other, client_a)), key);                // another password: another key
    EXPECT_NE(text(proxy_pool_key(*with, client_b)), key);                 // another client: another key
    EXPECT_EQ(text(proxy_pool_key(*other, client_a)).substr(0, prefix.size()), prefix);
    EXPECT_EQ(text(proxy_pool_key(*none, client_a)), "http://us%40er@[::1]:8080");   // no password: the text alone
    EXPECT_EQ(text(proxy_pool_key(*bare, client_a)), "http://[::1]:8080");
    // an empty and a 1 KiB password hash as any other
    auto empty_pw = parse_proxy_url("http://u:@h:1");
    ASSERT_TRUE(empty_pw);
    EXPECT_TRUE(empty_pw->has_credentials());
    EXPECT_EQ(text(proxy_pool_key(*empty_pw, client_a)), "http://u@h:1");
    auto long_pw = parse_proxy_url(sgcl::string("http://u:" + std::string(1024, 'x') + "@h:1"));
    ASSERT_TRUE(long_pw);
    EXPECT_EQ(long_pw->password.size(), 1024u);
    EXPECT_EQ(text(proxy_pool_key(*long_pw, client_a)).size(), std::string("http://u@h:1#").size() + 32);
}

TEST(HttpProxyMatch_Tests, ForUrl) {
    net::http::proxy none;
    EXPECT_TRUE(none.http.empty() && none.https.empty() && none.no_proxy.empty());
    EXPECT_FALSE(*none.for_url(net::url("http://example.com/")));
    net::http::proxy one("socks5h://u:p@127.0.0.1:1080");
    EXPECT_EQ(text(one.http), "socks5h://u:p@127.0.0.1:1080");
    EXPECT_EQ(text(one.https), "socks5h://u:p@127.0.0.1:1080");
    EXPECT_EQ(text((*one.for_url(net::url("https://example.com/")))->to_string()), "socks5h://u:p@127.0.0.1:1080");
    net::http::proxy split;
    split.http = "proxy:3128";
    split.no_proxy = "internal.example";
    EXPECT_EQ(text((*split.for_url(net::url("http://example.com/")))->to_string()), "http://proxy:3128/");
    EXPECT_FALSE(*split.for_url(net::url("https://example.com/")));     // no https proxy: direct
    EXPECT_FALSE(*split.for_url(net::url("http://a.internal.example/")));
    EXPECT_FALSE(*split.for_url(net::url("ftp://example.com/")));       // neither scheme
    split.http = "gopher://x";
    EXPECT_EQ(split.for_url(net::url("http://example.com/")).error().code(), net::errc::unsupported_scheme);
    EXPECT_FALSE(*split.for_url(net::url("http://a.internal.example/")));   // a direct one never reads the URL
}

// A proxy's URL that fails names itself in the error: the message carried
// the whole URL, the password of its userinfo with it (RULES 4 "Errors": a
// message never holds a secret; on 00ffad52c "hunter2" was in message()).
// Now the URL is named without its userinfo, by parse_proxy_url and by
// proxy::for_url alike
TEST(HttpProxyMatch_Tests, AFailingUrlsErrorHoldsNoPassword) {
    using net::http::detail::parse_proxy_url;
    for (const char* url : {"ftp://ann:hunter2@p:21", "http://ann:hunter2@p:0", "http://ann:hunter2@p:99999/x?y#z", "gopher://ann:hunter2@x",
                            "ann:hunter2@p:0", "socks4://:hunter2@p"}) {
        auto p = parse_proxy_url(sgcl::string(std::string_view(url)));
        ASSERT_FALSE(p) << url;
        const std::string m = text(p.error().message());
        EXPECT_EQ(m.find("hunter2"), std::string::npos) << m;
        EXPECT_EQ(m.find("ann"), std::string::npos) << m;
        EXPECT_EQ(m.find('@'), std::string::npos) << m;
    }
    // A password holding an unescaped '/', '?' or '#' (the URL does not
    // parse, so the authority's end cannot be told), two '@', a password
    // that is only "@", a "://" inside a password without a scheme: no
    // piece of the user or the password in the message (the review's R1;
    // on 2e7b1df08 the first four printed the whole URL)
    struct Leaky {
        const char* url;
        std::vector<const char*> pieces;   // the user and every piece of the password
    };
    for (const Leaky& c : {Leaky{"http://ann:hun/ter2@p:8080", {"ann", "hun", "ter2"}}, Leaky{"http://ann:pa?ss@p:8080", {"ann", "pa?", "ss@"}},
                           Leaky{"http://ann:pa#ss@p:8080", {"ann", "pa#", "ss@"}}, Leaky{"ann:hun/ter2@p:0", {"ann", "hun", "ter2"}},
                           Leaky{"http://ann@x:hun@ter2@p:0", {"ann", "hun", "ter2"}}, Leaky{"http://ann:@@p:0", {"ann", ":@", "@@"}},
                           Leaky{"ann:x://hun@p:0", {"ann", "x:", "hun"}}}) {
        auto p = parse_proxy_url(sgcl::string(std::string_view(c.url)));
        ASSERT_FALSE(p) << c.url;
        const std::string m = text(p.error().message());
        for (const char* piece : c.pieces) {
            EXPECT_EQ(m.find(piece), std::string::npos) << c.url << ": " << m;
        }
        EXPECT_EQ(m.find('@'), std::string::npos) << m;
    }
    auto shown = parse_proxy_url("http://ann:hunter2@p:0/path");
    ASSERT_FALSE(shown);
    EXPECT_NE(text(shown.error().message()).find("http://p:0/path"), std::string::npos) << text(shown.error().message());
    net::http::proxy split;
    split.http = "gopher://ann:hunter2@x";
    auto e = split.for_url(net::url("http://example.com/"));
    ASSERT_FALSE(e);
    EXPECT_EQ(text(e.error().message()).find("hunter2"), std::string::npos) << text(e.error().message());
}

TEST(HttpProxyEnv_Tests, TheEnvironmentAsCurlReadsIt) {
    ProxyEnvironment env;
    auto p = net::http::proxy::from_environment();
    EXPECT_TRUE(p.http.empty() && p.https.empty() && p.no_proxy.empty());

    env.set("HTTP_PROXY", "http://upper:1");   // not read: a CGI program gets a request's Proxy field so
    EXPECT_TRUE(net::http::proxy::from_environment().http.empty());
    env.set("http_proxy", "http://lower:1");
    EXPECT_EQ(text(net::http::proxy::from_environment().http), "http://lower:1");

    env.set("HTTPS_PROXY", "http://upper-s:1");
    EXPECT_EQ(text(net::http::proxy::from_environment().https), "http://upper-s:1");
    env.set("https_proxy", "http://lower-s:1");   // the lower case first
    EXPECT_EQ(text(net::http::proxy::from_environment().https), "http://lower-s:1");
    env.set("https_proxy", "");                    // empty is none: the upper case then
    EXPECT_EQ(text(net::http::proxy::from_environment().https), "http://upper-s:1");

    ::unsetenv("http_proxy");
    ::unsetenv("HTTPS_PROXY");
    env.set("ALL_PROXY", "socks5h://all:1");       // for both when their own is not set
    p = net::http::proxy::from_environment();
    EXPECT_EQ(text(p.http), "socks5h://all:1");
    EXPECT_EQ(text(p.https), "socks5h://all:1");
    env.set("all_proxy", "socks5://lower-all:1");
    env.set("https_proxy", "http://own:1");
    p = net::http::proxy::from_environment();
    EXPECT_EQ(text(p.http), "socks5://lower-all:1");
    EXPECT_EQ(text(p.https), "http://own:1");

    env.set("NO_PROXY", "upper.example");
    EXPECT_EQ(text(net::http::proxy::from_environment().no_proxy), "upper.example");
    env.set("no_proxy", "lower.example");
    EXPECT_EQ(text(net::http::proxy::from_environment().no_proxy), "lower.example");
}

TEST(HttpProxyEnv_Tests, AClientTakesTheEnvironmentWhenItIsMade) {
    ProxyEnvironment env;
    Origin origin;
    auto proxy = HttpProxyServer::start();
    env.set("http_proxy", text(proxy->url()));
    net::http::client c;   // reads it now
    EXPECT_EQ(text(c.proxy.http), text(proxy->url()));
    ::unsetenv("http_proxy");
    EXPECT_EQ(body_of(c.get(origin.url("/hi"))), "hi over HTTP/1.1\n");
    EXPECT_EQ(proxy->forwarded.load(), 1);

    net::http::client later;   // made after the variable went: direct
    EXPECT_EQ(body_of(later.get(origin.url("/hi"))), "hi over HTTP/1.1\n");
    EXPECT_EQ(proxy->forwarded.load(), 1);

    env.set("http_proxy", text(proxy->url()));
    env.set("no_proxy", "127.0.0.1");
    net::http::client excepted;
    EXPECT_EQ(body_of(excepted.get(origin.url("/hi"))), "hi over HTTP/1.1\n");
    EXPECT_EQ(proxy->forwarded.load(), 1);

    // download honours it as every entry point does
    env.set("no_proxy", "");
    net::http::client fetching;
    auto dir = sgcl_test::temp_root() / ("sgcl_proxy_download_" + std::to_string(::getpid()));
    std::filesystem::create_directories(dir);
    auto file = (dir / "hi.txt").string();
    auto saved = fetching.download(origin.url("/hi"), sgcl::string(file));
    ASSERT_TRUE(saved) << text(saved.error().message());
    EXPECT_EQ(slurp(file), "hi over HTTP/1.1\n");
    EXPECT_EQ(proxy->forwarded.load(), 2);
    std::filesystem::remove_all(dir);
    proxy->close();
}

TEST(HttpProxy_Tests, AbsoluteFormThroughAForwardProxy) {
    Origin origin;
    Origin other;
    auto proxy = HttpProxyServer::start();
    net::http::client c;
    c.proxy = net::http::proxy(proxy->url());
    EXPECT_EQ(body_of(c.get(origin.url("/hi"))), "hi over HTTP/1.1\n");
    EXPECT_EQ(body_of(c.post(origin.url("/echo"), "text/plain", "posted")), "posted");
    EXPECT_EQ(body_of(c.get(other.url("/who?x=1#frag"))), "127.0.0.1:" + std::to_string(other.port()) + " |");
    auto lines = proxy->lines();
    ASSERT_EQ(lines.size(), 3u);
    EXPECT_EQ(lines[0], "GET http://127.0.0.1:" + std::to_string(origin.port()) + "/hi HTTP/1.1");
    EXPECT_EQ(lines[1], "POST http://127.0.0.1:" + std::to_string(origin.port()) + "/echo HTTP/1.1");
    EXPECT_EQ(lines[2], "GET http://127.0.0.1:" + std::to_string(other.port()) + "/who?x=1 HTTP/1.1");   // no fragment
    EXPECT_EQ(proxy->connections.load(), 1);   // one kept connection for every http:// origin
    EXPECT_EQ(proxy->connects.load(), 0);
    auto res = c.get(origin.url("/hi"));
    ASSERT_TRUE(res);
    EXPECT_EQ(res->header("X-Forwarded-By"), "test-proxy");
    (void)res->text();

    // the userinfo of a target never goes on the wire
    EXPECT_EQ(body_of(c.get(sgcl::string("http://user:pw@127.0.0.1:" + std::to_string(origin.port()) + "/hi"))), "hi over HTTP/1.1\n");
    EXPECT_EQ(proxy->lines().back(), "GET http://127.0.0.1:" + std::to_string(origin.port()) + "/hi HTTP/1.1");
    proxy->close();
}

TEST(HttpProxy_Tests, BasicCredentialsFromTheUrl) {
    Origin origin;
    HttpProxyServer::Behavior b;
    b.username = "us@er";
    b.password = "p:ss";
    auto proxy = HttpProxyServer::start(b);
    net::http::client c;
    c.proxy = net::http::proxy(sgcl::string("http://us%40er:p%3Ass@127.0.0.1:" + std::to_string(proxy->port())));
    EXPECT_EQ(body_of(c.get(origin.url("/who"))), "127.0.0.1:" + std::to_string(origin.port()) + " |");   // not passed on to the origin
    EXPECT_EQ(proxy->authorization(), "Basic dXNAZXI6cDpzcw==");

    // a forwarded request without them: the 407 is the response, as in Go
    net::http::client anonymous;
    anonymous.proxy = net::http::proxy(proxy->url());
    auto refused = anonymous.get(origin.url("/hi"));
    ASSERT_TRUE(refused);
    EXPECT_EQ(refused->status(), 407);
    EXPECT_EQ(refused->header("Proxy-Authenticate"), "Basic realm=\"test\"");
    (void)refused->text();

    // a request's own Proxy-Authorization wins
    net::http::request own("GET", origin.url("/hi"));
    own.set_header("Proxy-Authorization", "Basic b3duOm93bg==");
    auto mine = c.send(own);
    ASSERT_TRUE(mine);
    EXPECT_EQ(mine->status(), 407);
    EXPECT_EQ(proxy->authorization(), "Basic b3duOm93bg==");
    (void)mine->text();
    proxy->close();
}

TEST(HttpProxy_Tests, ATunnelForHttpsWithHttp1AndHttp2) {
    for (bool h2 : {false, true}) {
        Origin origin(server_tls(h2));
        auto proxy = HttpProxyServer::start();
        net::http::client c;
        c.tls.roots = test_roots();
        c.proxy = net::http::proxy(proxy->url());
        std::string want = h2 ? "hi over HTTP/2.0\n" : "hi over HTTP/1.1\n";
        EXPECT_EQ(body_of(c.get(origin.url("/hi", "https"))), want);
        EXPECT_EQ(body_of(c.get(origin.url("/hi", "https"))), want);
        EXPECT_EQ(body_of(c.post(origin.url("/echo", "https"), "text/plain", "tunnelled")), "tunnelled");
        auto lines = proxy->lines();
        ASSERT_EQ(lines.size(), 1u) << h2;   // one tunnel, kept by the pool
        EXPECT_EQ(lines[0], "CONNECT 127.0.0.1:" + std::to_string(origin.port()) + " HTTP/1.1");
        EXPECT_EQ(proxy->connects.load(), 1);
        proxy->close();
    }
}

TEST(HttpProxy_Tests, TheTunnelsCredentialsAndItsRefusals) {
    Origin origin(server_tls(false));
    auto https_url = origin.url("/hi", "https");
    HttpProxyServer::Behavior b;
    b.username = "alice";
    b.password = "pw";
    auto proxy = HttpProxyServer::start(b);
    net::http::client c;
    c.tls.roots = test_roots();
    c.proxy = net::http::proxy(sgcl::string("http://alice:pw@127.0.0.1:" + std::to_string(proxy->port())));
    EXPECT_EQ(body_of(c.get(https_url)), "hi over HTTP/1.1\n");
    EXPECT_EQ(proxy->authorization(), "Basic YWxpY2U6cHc=");

    c.proxy = net::http::proxy(sgcl::string("http://alice:wrong@127.0.0.1:" + std::to_string(proxy->port())));
    auto refused = c.get(https_url);
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().code(), net::errc::proxy_auth_required);
    EXPECT_EQ(text(refused.error().message()), "GET " + text(https_url) + " (through proxy http://127.0.0.1:" + std::to_string(proxy->port()) +
                                                   ", which answered 407 Proxy Authentication Required): proxy authentication required");
    proxy->close();

    auto failing = [&](HttpProxyServer::Behavior x) {
        auto p = HttpProxyServer::start(x);
        net::http::client k;
        k.tls.roots = test_roots();
        k.proxy = net::http::proxy(p->url());
        auto r = k.get(https_url);
        p->close();
        return r ? error_code() : r.error().code();
    };
    HttpProxyServer::Behavior forbidden;
    forbidden.connect_status = 403;
    EXPECT_EQ(failing(forbidden), net::errc::proxy_refused);
    HttpProxyServer::Behavior garbage;
    garbage.connect_answer = "not a response\r\n\r\n";
    EXPECT_EQ(failing(garbage), net::errc::malformed_proxy_response);
    HttpProxyServer::Behavior extra;
    extra.connect_answer = "HTTP/1.1 200 OK\r\n\r\nearly bytes";   // nothing may come before the client speaks
    EXPECT_EQ(failing(extra), net::errc::malformed_proxy_response);
    HttpProxyServer::Behavior informational;
    informational.connect_answer = "HTTP/1.1 100 Continue\r\n\r\n";
    EXPECT_EQ(failing(informational), net::errc::malformed_proxy_response);
    HttpProxyServer::Behavior cut;
    cut.connect_answer = "HTTP/1.1 200 Conn";
    EXPECT_EQ(failing(cut), io::errc::unexpected_eof);
    HttpProxyServer::Behavior other_2xx;
    other_2xx.connect_status = 299;   // any 2xx sets the tunnel up
    EXPECT_EQ(failing(other_2xx), error_code());

    // a proxy that answers nothing: the connect's timeout
    HttpProxyServer::Behavior silent;
    silent.silent = true;
    auto quiet = HttpProxyServer::start(silent);
    net::http::client k;
    k.connect_timeout = 200ms;
    k.proxy = net::http::proxy(quiet->url());
    auto t0 = std::chrono::steady_clock::now();
    auto timed = k.get(https_url);
    ASSERT_FALSE(timed);
    EXPECT_TRUE(timed.error().is_timeout()) << text(timed.error().message());
    EXPECT_LT(std::chrono::steady_clock::now() - t0, 30s);   // a net (RULES, tests under load), not a measure: the timeout is told by its error
    quiet->close();
}

TEST(HttpProxy_Tests, AnHttpsProxy) {
    Origin plain;
    Origin secure(server_tls(true));
    auto proxy = HttpProxyServer::start(HttpProxyServer::Behavior(), *net::tls::listen("127.0.0.1:0", server_tls(false)));
    net::http::client c;
    c.tls.roots = test_roots();
    c.proxy = net::http::proxy(proxy->url("https"));
    EXPECT_EQ(body_of(c.get(plain.url("/hi"))), "hi over HTTP/1.1\n");                           // forwarded over TLS to the proxy
    EXPECT_EQ(body_of(c.get(secure.url("/hi", "https"))), "hi over HTTP/2.0\n");                 // TLS in TLS
    EXPECT_EQ(proxy->forwarded.load(), 1);
    EXPECT_EQ(proxy->connects.load(), 1);

    // the proxy's certificate is verified as an origin's
    net::http::client strict;
    strict.proxy = net::http::proxy(proxy->url("https"));
    auto refused = strict.get(plain.url("/hi"));
    ASSERT_FALSE(refused);
    EXPECT_NE(text(refused.error().message()).find("(through proxy https://127.0.0.1:"), std::string::npos) << text(refused.error().message());
    proxy->close();
}

// The name localhost goes to the SOCKS5 proxy (socks5h) or is resolved by the
// client (socks5): the origins hold both loopbacks at their ports, so that
// either address the name leads to is theirs (DESIGN 1482)
TEST(HttpProxy_Tests, Socks5Proxies) {
    Origin origin(nullopt, true);
    Origin secure(server_tls(true), true);
    if (!origin.both || !secure.both) {
        GTEST_SKIP() << "no port held on 127.0.0.1 and [::1]";
    }
    auto socks = Socks5TestServer::start();
    net::http::client c;
    c.tls.roots = test_roots();
    c.proxy = net::http::proxy(sgcl::string("socks5h://" + text(socks->address())));
    // lint-rules-grep: ok the name to the SOCKS5 proxy is the point; the origins hold both loopbacks at their ports (DESIGN 1482)
    EXPECT_EQ(body_of(c.get(origin.url("/hi", "http", "localhost"))), "hi over HTTP/1.1\n");
    {
        std::lock_guard g(socks->lock);
        EXPECT_EQ(socks->last_atyp, 3);   // the name, for the proxy to resolve
        EXPECT_EQ(socks->last_host, "localhost");
    }
    c.proxy = net::http::proxy(sgcl::string("socks5://" + text(socks->address())));
    // lint-rules-grep: ok the name to the SOCKS5 proxy is the point; the origins hold both loopbacks at their ports (DESIGN 1482)
    EXPECT_EQ(body_of(c.get(origin.url("/hi", "http", "localhost"))), "hi over HTTP/1.1\n");
    {
        std::lock_guard g(socks->lock);
        EXPECT_NE(socks->last_atyp, 3);   // resolved here: an address sent
    }
    // lint-rules-grep: ok the name to the SOCKS5 proxy is the point; the origins hold both loopbacks at their ports (DESIGN 1482)
    EXPECT_EQ(body_of(c.get(secure.url("/hi", "https", "localhost"))), "hi over HTTP/2.0\n");
    // lint-rules-grep: ok the name to the SOCKS5 proxy is the point; the origins hold both loopbacks at their ports (DESIGN 1482)
    EXPECT_EQ(body_of(c.get(secure.url("/hi", "https", "localhost"))), "hi over HTTP/2.0\n");
    EXPECT_EQ(socks->tunnels.load(), 3);   // the HTTP/2 connection shared
    socks->close();

    Socks5TestServer::Behavior b;
    b.username = "sam";
    b.password = "pw";
    auto authed = Socks5TestServer::start(b);
    c.proxy = net::http::proxy(sgcl::string("socks5h://sam:pw@" + text(authed->address())));
    EXPECT_EQ(body_of(c.get(origin.url("/hi"))), "hi over HTTP/1.1\n");
    c.proxy = net::http::proxy(sgcl::string("socks5h://sam:no@" + text(authed->address())));
    auto refused = c.get(origin.url("/hi"));
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().code(), net::errc::proxy_auth_required);
    EXPECT_NE(text(refused.error().message()).find("(through proxy socks5h://" + text(authed->address()) + ")"), std::string::npos);
    authed->close();
}

TEST(HttpProxy_Tests, ThePoolKeepsRoutesApart) {
    Origin origin;
    auto first = HttpProxyServer::start();
    auto second = HttpProxyServer::start();
    net::http::client c;
    c.proxy = net::http::proxy();
    EXPECT_EQ(body_of(c.get(origin.url("/hi"))), "hi over HTTP/1.1\n");   // direct: pooled under the origin
    c.proxy = net::http::proxy(first->url());
    EXPECT_EQ(body_of(c.get(origin.url("/hi"))), "hi over HTTP/1.1\n");   // not the direct connection
    EXPECT_EQ(first->forwarded.load(), 1);
    c.proxy = net::http::proxy(second->url());
    EXPECT_EQ(body_of(c.get(origin.url("/hi"))), "hi over HTTP/1.1\n");
    EXPECT_EQ(second->forwarded.load(), 1);
    c.proxy = net::http::proxy(first->url());
    EXPECT_EQ(body_of(c.get(origin.url("/hi"))), "hi over HTTP/1.1\n");
    EXPECT_EQ(first->connections.load(), 1);   // its own kept connection again
    c.proxy = net::http::proxy(sgcl::string("http://other:creds@127.0.0.1:" + std::to_string(first->port())));
    EXPECT_EQ(body_of(c.get(origin.url("/hi"))), "hi over HTTP/1.1\n");
    EXPECT_EQ(first->connections.load(), 2);   // other credentials, other connections
    first->close();
    second->close();
}

TEST(HttpProxy_Tests, RedirectsAcrossSchemes) {
    Origin secure(server_tls(false));
    Origin plain;
    auto proxy = HttpProxyServer::start();
    net::http::client c;
    c.tls.roots = test_roots();
    c.proxy = net::http::proxy(proxy->url());
    auto to = secure.url("/hi", "https");
    auto res = c.get(sgcl::string(text(plain.url("/go")) + "?to=" + text(to)));
    EXPECT_EQ(body_of(res), "hi over HTTP/1.1\n");
    auto lines = proxy->lines();
    ASSERT_EQ(lines.size(), 2u);
    EXPECT_EQ(lines[0].substr(0, 11), "GET http://");   // forwarded
    EXPECT_EQ(lines[1].substr(0, 8), "CONNECT ");        // then a tunnel
    proxy->close();
}

namespace {
    // The program's Proxy-Authorization, plain or secret; on the old code
    // (no secret field) the plain one, the form the old-code check compiles
    template<class R>
    void proxy_authorization(R& r, bool secret, std::string_view v) {
        if constexpr (requires { r.set_secret_header(sgcl::string("x"), v); }) {
            if (secret) {
                r.set_secret_header(sgcl::string("Proxy-Authorization"), v);
                return;
            }
        }
        r.set_header("Proxy-Authorization", sgcl::string(v));
    }

    // What /who told of the Proxy-Authorization the origin received
    std::string received(const std::string& who) {
        auto sp = who.find(' ');
        return sp == std::string::npos ? "<" + who + ">" : who.substr(sp + 1);
    }
}

// A program's Proxy-Authorization is a field for the proxy (RFC 9110
// §11.7.2), plain or secret alike: written only on a route whose proxy
// forwards the request, in place of the proxy URL's credentials (one line);
// left out straight, through a tunnel (HTTP/1.1 and HTTP/2 to the origin)
// and through SOCKS5, where a tunnel's CONNECT carries the proxy URL's
// credentials alone; an http -> https redirect from a forwarded hop to a
// tunnelled one stops writing it. Each case reads what the peer received:
// the origin's /who, the proxy's record. On c6dd81041 the origin received
// the program's field on every route but the forwarded one (DESIGN 1347)
TEST(HttpProxy_Tests, AProxyAuthorizationGoesToAForwardingProxyAlone) {
    const std::string mine = "Basic bWluZTpwcm94eQ==";   // mine:proxy
    const std::string urls = "Basic YWxpY2U6cHc=";       // alice:pw, the proxy URL's
    for (bool secret : {false, true}) {
        const char* form = secret ? "secret" : "plain";
        auto who = [&](net::http::client& c, const sgcl::string& url) {
            net::http::request r("GET", url);
            proxy_authorization(r, secret, mine);
            return received(body_of(c.send(r)));
        };
        {
            Origin origin;
            net::http::client straight;
            EXPECT_EQ(who(straight, origin.url("/who")), "|") << form << " straight";
        }
        for (bool h2 : {false, true}) {
            Origin origin(server_tls(h2));
            HttpProxyServer::Behavior b;
            b.username = "alice";
            b.password = "pw";
            auto proxy = HttpProxyServer::start(b);
            net::http::client c;
            c.tls.roots = test_roots();
            c.proxy = net::http::proxy(sgcl::string("http://alice:pw@127.0.0.1:" + std::to_string(proxy->port())));
            EXPECT_EQ(who(c, origin.url("/who", "https")), "|") << form << " through a tunnel, HTTP/" << (h2 ? "2" : "1.1");
            auto seen = proxy->authorizations();
            ASSERT_EQ(seen.size(), 1u);
            EXPECT_EQ(seen[0], std::vector<std::string>{urls}) << form << ": the CONNECT carries the proxy URL's alone";
            proxy->close();
        }
        {
            Origin origin;
            auto socks = Socks5TestServer::start();
            net::http::client c;
            c.proxy = net::http::proxy(sgcl::string("socks5://" + text(socks->address())));
            EXPECT_EQ(who(c, origin.url("/who")), "|") << form << " through SOCKS5";
            socks->close();
        }
        {
            // forwarded: the program's in place of the URL's, one line, not
            // passed on by the proxy (a 407: the proxy wants the URL's)
            Origin origin;
            HttpProxyServer::Behavior b;
            b.username = "alice";
            b.password = "pw";
            auto proxy = HttpProxyServer::start(b);
            net::http::client c;
            c.proxy = net::http::proxy(sgcl::string("http://alice:pw@127.0.0.1:" + std::to_string(proxy->port())));
            net::http::request r("GET", origin.url("/who"));
            proxy_authorization(r, secret, mine);
            auto res = c.send(r);
            ASSERT_TRUE(res);
            EXPECT_EQ(res->status(), 407) << form;
            (void)res->text();
            auto seen = proxy->authorizations();
            ASSERT_EQ(seen.size(), 1u);
            EXPECT_EQ(seen[0], std::vector<std::string>{mine}) << form << " forwarded";
            proxy->close();
        }
        {
            // a forwarded hop, then an https redirect on the same host: a
            // tunnel, where it stops
            Origin plain;
            Origin secure(server_tls(false));
            auto proxy = HttpProxyServer::start();
            net::http::client c;
            c.tls.roots = test_roots();
            c.proxy = net::http::proxy(proxy->url());
            EXPECT_EQ(who(c, sgcl::string(text(plain.url("/go")) + "?to=" + text(secure.url("/who", "https")))), "|") << form << " redirected";
            auto lines = proxy->lines();
            auto seen = proxy->authorizations();
            ASSERT_EQ(lines.size(), 2u);
            ASSERT_EQ(seen.size(), 2u);
            EXPECT_EQ(lines[0].substr(0, 11), "GET http://");
            EXPECT_EQ(seen[0], std::vector<std::string>{mine}) << form << ": the forwarded hop";
            EXPECT_EQ(lines[1].substr(0, 8), "CONNECT ");
            EXPECT_TRUE(seen[1].empty()) << form << ": the tunnel's CONNECT";
            proxy->close();
        }
    }
}

namespace {
    // What the origin of a WebSocket handshake read: the Proxy-Authorization
    // of each request and how many came
    struct HandshakeSeen {
        std::mutex lock;
        std::vector<std::string> values;
    };
}

// The client's WebSocket handshake (client::websocket, websocket::connect)
// with a program's Proxy-Authorization among the options' fields: a
// handshake goes straight, through a tunnel (ws:// through an HTTP proxy
// too: an upgrade is never forwarded) or through SOCKS5, so the field is left
// out on every route, and a tunnel's CONNECT carries the proxy URL's
// credentials alone. Each case reads what the origin received (the review's
// probe of round 0; on fa8ed948f the origin read the field straight and
// through the tunnel; DESIGN 1347)
TEST(HttpProxy_Tests, AWebSocketHandshakeLeavesTheProxyAuthorizationOut) {
    const std::string mine = "Basic bWluZTpwcm94eQ==";   // mine:proxy
    const std::string urls = "Basic YWxpY2U6cHc=";       // alice:pw, the proxy URL's
    tracked_ptr<HandshakeSeen> seen = make_tracked<HandshakeSeen>();
    net::http::server s;
    s.route("GET /ws", [seen](net::http::request req, net::http::response_writer w) {
        {
            std::lock_guard g(seen->lock);
            seen->values.emplace_back(req.header("Proxy-Authorization").as_string_view());
        }
        w.write("no upgrade");   // the handshake fails after the origin read its head
    });
    net::listener l = *net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(s.async_serve(l));
    const sgcl::string url("ws://127.0.0.1:" + std::to_string(l.local_endpoint().port()) + "/ws");
    net::http::websocket::options o;
    o.headers.set("Proxy-Authorization", sgcl::string(mine));
    auto heard = [&seen](const char* route) {
        std::lock_guard g(seen->lock);
        EXPECT_EQ(seen->values, std::vector<std::string>{""}) << route;   // one handshake came, without the field
        seen->values.clear();
    };
    {
        net::http::client straight;
        EXPECT_FALSE(straight.websocket(url, o));
        heard("straight");
    }
    {
        HttpProxyServer::Behavior b;
        b.username = "alice";
        b.password = "pw";
        auto proxy = HttpProxyServer::start(b);
        net::http::client c;
        c.proxy = net::http::proxy(sgcl::string("http://alice:pw@127.0.0.1:" + std::to_string(proxy->port())));
        EXPECT_FALSE(c.websocket(url, o));
        heard("through an HTTP proxy");
        auto lines = proxy->lines();
        ASSERT_EQ(lines.size(), 1u);
        EXPECT_EQ(lines[0].substr(0, 8), "CONNECT ");
        auto auth = proxy->authorizations();
        ASSERT_EQ(auth.size(), 1u);
        EXPECT_EQ(auth[0], std::vector<std::string>{urls}) << "the CONNECT carries the proxy URL's alone";
        proxy->close();
    }
    {
        auto socks = Socks5TestServer::start();
        net::http::client c;
        c.proxy = net::http::proxy(sgcl::string("socks5://" + text(socks->address())));
        EXPECT_FALSE(c.websocket(url, o));
        heard("through SOCKS5");
        socks->close();
    }
    s.close();
    (void)serving.wait();
}

TEST(HttpProxy_Tests, TheDialFunctionIsGivenTheProxy) {
    Origin origin;
    auto proxy = HttpProxyServer::start();
    net::http::client c;
    c.proxy = net::http::proxy(sgcl::string("http://proxy.invalid:" + std::to_string(proxy->port())));
    tracked_ptr<std::string> asked = make_tracked<std::string>();
    uint16_t port = proxy->port();
    c.dial = [asked, port](const net::url& u, async::stop_token) -> async::task<expected<net::connection, io::error>> {
        *asked = std::string(u.to_string().as_string_view());
        co_return co_await net::tcp::async_connect(net::endpoint(net::ip_address::loopback_v4(), port));
    };
    EXPECT_EQ(body_of(c.get(origin.url("/hi"))), "hi over HTTP/1.1\n");
    EXPECT_EQ(*asked, "http://proxy.invalid:" + std::to_string(port) + "/");
    proxy->close();
}

TEST(HttpProxy_Tests, ErrorsOfTheProxyItself) {
    Origin origin;
    net::http::client c;
    auto gone = HttpProxyServer::start();
    auto port = gone->port();
    gone->close();
    c.proxy = net::http::proxy(sgcl::string("http://u:secret@127.0.0.1:" + std::to_string(port)));
    auto down = c.get(origin.url("/hi"));
    ASSERT_FALSE(down);
    EXPECT_EQ(down.error().code(), std::errc::connection_refused);
    EXPECT_EQ(text(down.error().message()), "GET " + text(origin.url("/hi")) + " (through proxy http://127.0.0.1:" + std::to_string(port) +
                                                "): Connection refused");   // never the password
    c.proxy = net::http::proxy("ftp://u:secret@proxy:21");
    auto scheme = c.get(origin.url("/hi"));
    ASSERT_FALSE(scheme);
    EXPECT_EQ(scheme.error().code(), net::errc::unsupported_scheme);
    EXPECT_EQ(text(scheme.error().message()), "GET " + text(origin.url("/hi")) + " (proxy ftp://***@proxy:21): unsupported protocol scheme");
    c.proxy = net::http::proxy("http://[bad");
    auto bad = c.get(origin.url("/hi"));
    ASSERT_FALSE(bad);
    EXPECT_EQ(bad.error().code(), net::errc::invalid_url);
    c.proxy.no_proxy = "*";   // a direct request never reads the proxy's URL
    EXPECT_EQ(body_of(c.get(origin.url("/hi"))), "hi over HTTP/1.1\n");
}

TEST(HttpProxy_Tests, TheTaskForms) {
    Origin origin;
    auto proxy = HttpProxyServer::start();
    net::http::client c;
    c.proxy = net::http::proxy(proxy->url());
    auto run = [](net::http::client c, sgcl::string url) -> async::task<std::string> {
        auto res = co_await c.async_get(url);
        if (!res) {
            co_return text(res.error().message());
        }
        auto t = co_await res->async_text();
        co_return t ? text(*t) : std::string("<read>");
    };
    EXPECT_EQ(async::spawn(run(c, origin.url("/hi"))).wait(), "hi over HTTP/1.1\n");
    EXPECT_EQ(proxy->forwarded.load(), 1);
    proxy->close();
}

namespace {
    // What a CONNECT came to through a proxy of the test's own on this
    // thread, which answers it with `answer` in pieces, each ending at an
    // offset of `ends` (the last the answer's size), and writes each piece
    // only once the client has searched every byte before it, so that a read
    // of the client takes one piece; once the answer is out, `hello` is
    // whether the client spoke first in the tunnel (a TLS handshake record,
    // 0x16), and the search's work is counted (DESIGN 1628)
    struct TunnelOutcome {
        error_code code;
        std::string message;
        bool hello = false;
        uint64_t searches = 0;
        uint64_t bytes = 0;
    };

    async::task<expected<net::http::response, io::error>> get_through(net::http::client c, sgcl::string url) {
        co_return co_await c.async_get(url);
    }

    TunnelOutcome tunnel_answered(const std::string& answer, const std::vector<size_t>& ends, size_t max_head) {
        TunnelOutcome out;
        auto l = net::tcp::listen("127.0.0.1:0");
        EXPECT_TRUE(l);
        if (!l) {
            return out;
        }
        net::http::client c;
        c.proxy = net::http::proxy(sgcl::string("http://127.0.0.1:" + std::to_string(l->local_endpoint().port())));
        c.max_response_header_bytes = max_head;
        c.connect_timeout = 120s;   // a net: the pieces go in lockstep with the client's reads
        sgcl_test::HeadSearchCount count;
        auto request = async::spawn(get_through(c, sgcl::string("https://127.0.0.1:9/")));
        auto conn = l->accept();
        l->close();
        EXPECT_TRUE(conn);
        if (conn) {
            std::string asked;
            std::array<byte, 4096> buf;
            while (asked.find("\r\n\r\n") == std::string::npos) {
                auto n = conn->read(span<byte>(buf));
                if (!n || *n == 0) {
                    break;
                }
                asked.append(reinterpret_cast<const char*>(buf.data()), *n);
            }
            EXPECT_EQ(asked.rfind("CONNECT 127.0.0.1:9 HTTP/1.1\r\n", 0), 0u) << asked;
            size_t sent = 0;
            for (size_t i = 0; i < ends.size(); ++i) {
                auto w = conn->write(std::string_view(answer).substr(sent, ends[i] - sent));
                sent = ends[i];
                if (i + 1 == ends.size()) {
                    break;   // the last piece may find the client gone (an answer past its limit)
                }
                EXPECT_TRUE(w);
                // the client's search over every byte sent (a net of 60 s,
                // never the assertion: a hang is the defect it shows)
                auto until = std::chrono::steady_clock::now() + 60s;
                while (sgcl_test::HeadSearchCount::reached.load() < sent && std::chrono::steady_clock::now() < until) {
                    std::this_thread::sleep_for(20us);
                }
                EXPECT_GE(sgcl_test::HeadSearchCount::reached.load(), sent) << "the client never read the bytes sent";
            }
            auto n = conn->read(span<byte>(buf).first(1));
            out.hello = n && *n == 1 && uint8_t(buf[0]) == 0x16;
            (void)conn->close();
        }
        auto r = request.wait();
        EXPECT_FALSE(r);
        if (!r) {
            out.code = r.error().code();
            out.message = text(r.error().message());
        }
        out.searches = sgcl_test::HeadSearchCount::searches.load();
        out.bytes = sgcl_test::HeadSearchCount::bytes.load();
        return out;
    }

    // A proxy's refusal of `size` bytes: its status line, one field padded
    // to the size, the empty line
    std::string refusal_of(size_t size) {
        std::string head = "HTTP/1.1 403 Forbidden\r\nX-Pad: ";
        head.append(size - head.size() - 4, 'p');
        return head + "\r\n\r\n";
    }

    std::vector<size_t> bytewise(size_t size) {
        std::vector<size_t> ends(size);
        for (size_t i = 0; i < size; ++i) {
            ends[i] = i + 1;
        }
        return ends;
    }
}

// DESIGN 1628: the tunnel's search of the proxy's answer is linear in the
// head, whatever the sizes of the reads. A head at its limit, one byte a
// read, at n and 4n: the search is given at most three bytes a read (the
// two before a read's first byte, a line's end cut there), so its work is
// linear: 3 069 and 12 285 bytes for heads of 1024 and 4096; on 190f92aba
// the whole answer was searched again after every read, n(n + 1)/2 bytes
// (524 800 and 8 390 656, sixteen times for four)
TEST(HttpProxy_Tests, TheTunnelSearchesTheProxysHeadOnceWhateverItsReads) {
    uint64_t work[2] = {};
    int k = 0;
    for (size_t size : {size_t(1024), size_t(4096)}) {
        auto got = tunnel_answered(refusal_of(size), bytewise(size), size);
        std::printf("[ figures ] the tunnel's head of %zu bytes a byte a read: %llu searches, %llu bytes searched\n", size,
                    (unsigned long long)got.searches, (unsigned long long)got.bytes);
        EXPECT_EQ(got.code, net::errc::proxy_refused) << got.message;
        EXPECT_NE(got.message.find("which answered 403 Forbidden"), std::string::npos) << got.message;
        EXPECT_EQ(got.searches, size);   // a search a read, a byte a read
        EXPECT_LE(got.bytes, 3 * size) << size;
        work[k++] = got.bytes;
    }
    EXPECT_LT(double(work[1]), 4.5 * double(work[0])) << work[0] << " " << work[1];
    // a byte past the limit: refused as before, the search stopped at it
    auto over = tunnel_answered(refusal_of(1025), bytewise(1025), 1024);
    EXPECT_EQ(over.code, net::errc::malformed_proxy_response) << over.message;
    EXPECT_LE(over.bytes, 3 * 1024u);
}

// The end of the proxy's head cut across two reads at each place, CRLF CRLF
// and LF LF: found by the search that goes on from where the last one
// stopped; a 2xx so cut sets the tunnel up (the client's TLS speaks in it)
TEST(HttpProxy_Tests, TheEndOfTheProxysHeadCutAcrossTwoReads) {
    for (std::string answer : {std::string("HTTP/1.1 403 Forbidden\r\n\r\n"), std::string("HTTP/1.1 403 Forbidden\n\n"),
                               std::string("HTTP/1.1 403 Forbidden\r\n\n"), std::string("HTTP/1.1 403 Forbidden\n\r\n")}) {
        for (size_t cut = 1; cut <= 3 && cut < answer.size(); ++cut) {
            auto got = tunnel_answered(answer, {answer.size() - cut, answer.size()}, 1024);
            EXPECT_EQ(got.code, net::errc::proxy_refused) << cut << " " << got.message;
            EXPECT_EQ(got.searches, 2u) << cut;
            EXPECT_FALSE(got.hello);
        }
    }
    const std::string up = "HTTP/1.1 200 Connection established\r\n\r\n";
    for (size_t cut = 1; cut <= 4; ++cut) {
        auto got = tunnel_answered(up, {up.size() - cut, up.size()}, 1024);
        EXPECT_TRUE(got.hello) << cut << " " << got.message;   // the tunnel up: the client's handshake came through it
        EXPECT_EQ(got.searches, 2u) << cut;
    }
}

// The client through an HTTP proxy written in Go (go_proxy http): forwarded
// requests, CONNECT, Basic credentials; and Go's own client through the
// proxy of these tests
TEST(HttpProxyGo_Tests, TheClientThroughGosProxy) {
    if (go_proxy().empty()) {
        GTEST_SKIP() << "no go to build the helper with";
    }
    Origin origin;
    Origin secure(server_tls(true));
    test_helpers::helper_process p("'" + go_proxy() + "' http alice pw", test_helpers::ServeCap);   // stopped on every way out
    ASSERT_TRUE(p);
    const int port = p.read_port();
    ASSERT_GT(port, 0) << p.note();
    std::string at = "127.0.0.1:" + std::to_string(port);
    net::http::client c;
    c.tls.roots = test_roots();
    c.proxy = net::http::proxy(sgcl::string("http://alice:pw@" + at));
    auto res = c.get(origin.url("/hi"));
    ASSERT_TRUE(res) << text(res.error().message());
    EXPECT_EQ(res->header("X-Forwarded-By"), "go_proxy");
    EXPECT_EQ(body_of(res), "hi over HTTP/1.1\n");
    EXPECT_EQ(body_of(c.post(origin.url("/echo"), "text/plain", "through go")), "through go");
    EXPECT_EQ(body_of(c.get(secure.url("/hi", "https"))), "hi over HTTP/2.0\n");
    c.proxy = net::http::proxy(sgcl::string("http://alice:no@" + at));
    auto refused = c.get(secure.url("/hi", "https"));
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().code(), net::errc::proxy_auth_required);
    auto forwarded_407 = c.get(origin.url("/hi"));
    ASSERT_TRUE(forwarded_407);
    EXPECT_EQ(forwarded_407->status(), 407);
    (void)forwarded_407->text();
    net::http::client quit;
    quit.proxy = net::http::proxy(sgcl::string("http://" + at));
    (void)quit.get("http://quit.invalid/");   // the helper's way out
    p.stop();

    // Go's net/http through the proxy of these tests: forwarded and tunnelled
    auto proxy = HttpProxyServer::start();
    // each Go client under the query's cap (tests/net/capped_starts.h)
    EXPECT_EQ(test_helpers::output_of("'" + go_proxy() + "' get " + text(proxy->url()) + " " + text(origin.url("/hi"))), "200 hi over HTTP/1.1\n");
    EXPECT_EQ(proxy->lines().back(), "GET " + text(origin.url("/hi")) + " HTTP/1.1");
    EXPECT_EQ(test_helpers::output_of("'" + go_proxy() + "' get " + text(proxy->url()) + " " + text(secure.url("/hi", "https")) + " " + testdata("ca.pem")),
              "200 hi over HTTP/2.0\n");
    EXPECT_EQ(proxy->lines().back(), "CONNECT 127.0.0.1:" + std::to_string(secure.port()) + " HTTP/1.1");
    proxy->close();
}
