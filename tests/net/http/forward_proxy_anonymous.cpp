//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Who an http::forward_proxy relays for (DESIGN 1465): with no authenticate
// it relays for no one unless the options' allow_anonymous says so; a
// refusal is 407 with Proxy-Authenticate (RFC 9110 §15.5.8, §11.7.1), before
// allow, allow_address, a dial or a request sent on; a request that is not
// the proxy's still goes to the routes. Written so that it builds on the
// code before the change too, where it fails (the old-code check): the field
// is set and read through requires expressions.
#include <tests/types.h>
#include <sgcl/net/http/http.h>

#include <atomic>
#include <string>

using namespace sgcl;
using namespace std::chrono_literals;

namespace {
    using options = net::http::forward_proxy::options;

    std::string text(const sgcl::string& s) {
        return std::string(s.data(), s.size());
    }

    template<class O>
    void set_anonymous(O& o, bool v) {
        if constexpr (requires { o.allow_anonymous = v; }) {
            o.allow_anonymous = v;
        }
    }

    template<class O>
    bool anonymous_of(const O& o) {
        if constexpr (requires { bool(o.allow_anonymous); }) {
            return o.allow_anonymous;
        } else {
            return true;   // before the change every proxy without authenticate relayed for anyone
        }
    }

    // An origin counting the requests that reach it
    struct Origin {
        std::atomic<int> reached{0};
        net::http::server srv;
        net::listener listener;
        async::task<expected<void, io::error>> serving;

        Origin() {
            srv.route("GET /hi", [this](net::http::request, net::http::response_writer w) {
                reached.fetch_add(1);
                w.write("hi\n");
            });
            listener = *net::tcp::listen("127.0.0.1:0");
            serving = async::spawn(srv.async_serve(listener));
        }

        ~Origin() {
            srv.close();
            (void)serving.wait();
        }

        std::string address() const {
            return "127.0.0.1:" + std::to_string(listener.local_endpoint().port());
        }
    };

    // The proxy around a server's own route, or as the whole handler; every
    // hook it may ask before a connection out counted
    struct Proxy {
        std::atomic<int> allowed{0}, addresses{0}, dials{0};
        net::http::server srv;
        net::listener listener;
        async::task<expected<void, io::error>> serving;
        net::http::forward_proxy proxy;

        explicit Proxy(options o, bool as_handler = false) {
            o.allow = [this](const net::endpoint&, const sgcl::string&) {
                allowed.fetch_add(1);
                return true;
            };
            o.allow_address = [this](const net::endpoint&) {
                addresses.fetch_add(1);
                return true;
            };
            o.dial = [this](sgcl::string target, async::stop_token) -> async::task<expected<net::connection, io::error>> {
                dials.fetch_add(1);
                co_return co_await net::tcp::async_connect(target);
            };
            proxy = net::http::forward_proxy(o);
            if (as_handler) {
                srv.route("/", proxy);
            } else {
                srv.use(proxy);
                srv.route("GET /healthz", [](net::http::request, net::http::response_writer w) {
                    w.write("the proxy's own\n");
                });
            }
            listener = *net::tcp::listen("127.0.0.1:0");
            serving = async::spawn(srv.async_serve(listener));
        }

        ~Proxy() {
            proxy.close();
            srv.close();
            (void)serving.wait();
        }

        int asked() const {
            return allowed.load() + addresses.load() + dials.load();
        }
    };

    // One request written by hand to the proxy: the head of its answer
    std::string head_of(const Proxy& p, const std::string& request) {
        auto c = net::tcp::connect(p.listener.local_endpoint()).value();
        if (!c.write(sgcl::string(request))) {
            return "<not written>";
        }
        c.set_read_deadline(sgcl::clock::now() + 30s);   // a net for an answer that comes (RULES)
        std::string head;
        for (;;) {
            auto line = c.read_line();
            if (!line || !*line || (*line)->empty()) {
                break;
            }
            head += text(**line) + "\n";
        }
        (void)c.close();
        return head;
    }

    std::string absolute_get(const Origin& o, const char* credentials = nullptr) {
        std::string r = "GET http://" + o.address() + "/hi HTTP/1.1\r\nHost: " + o.address() + "\r\nConnection: close\r\n";
        if (credentials) {
            r += std::string("Proxy-Authorization: Basic ") + credentials + "\r\n";
        }
        return r + "\r\n";
    }

    std::string connect_to(const Origin& o, const char* credentials = nullptr) {
        std::string r = "CONNECT " + o.address() + " HTTP/1.1\r\nHost: " + o.address() + "\r\n";
        if (credentials) {
            r += std::string("Proxy-Authorization: Basic ") + credentials + "\r\n";
        }
        return r + "\r\n";
    }

    bool refused(const std::string& head) {
        return head.rfind("HTTP/1.1 407", 0) == 0 && head.find("Proxy-Authenticate: Basic realm=\"proxy\"\n") != std::string::npos;
    }
}

// The default: no authenticate, the field false. Every proxy request, a
// CONNECT and one in absolute form, 407 with the challenge; no hook asked,
// nothing dialled, nothing reached the origin; the server's own route still
// answers, and the proxy as the whole handler refuses the same
TEST(HttpForwardProxyAnonymous, TheDefaultRelaysForNoOne) {
    EXPECT_FALSE(anonymous_of(options()));
    Origin origin;
    for (bool as_handler : {false, true}) {
        Proxy p(options(), as_handler);
        EXPECT_TRUE(refused(head_of(p, absolute_get(origin)))) << as_handler;
        EXPECT_TRUE(refused(head_of(p, connect_to(origin)))) << as_handler;
        EXPECT_EQ(p.asked(), 0) << as_handler;
        EXPECT_EQ(origin.reached.load(), 0) << as_handler;
        const std::string own = head_of(p, "GET /healthz HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n");
        EXPECT_EQ(own.substr(0, 12), as_handler ? "HTTP/1.1 400" : "HTTP/1.1 200") << as_handler;   // not a proxy request: the routes', or the handler's 400
    }
}

// The field true: the requests relayed, the hooks asked, as before the change
TEST(HttpForwardProxyAnonymous, TheFieldRelaysForAnyone) {
    options o;
    set_anonymous(o, true);
    EXPECT_TRUE(anonymous_of(o));
    Origin origin;
    Proxy p(o);
    EXPECT_EQ(head_of(p, absolute_get(origin)).substr(0, 12), "HTTP/1.1 200");
    EXPECT_EQ(origin.reached.load(), 1);
    EXPECT_GE(p.allowed.load(), 1);
    EXPECT_EQ(head_of(p, connect_to(origin)).substr(0, 12), "HTTP/1.1 200");
    EXPECT_EQ(p.dials.load(), 1);
}

// authenticate set: it alone decides, the field at either value
TEST(HttpForwardProxyAnonymous, AnAuthenticateDecidesWhateverTheField) {
    Origin origin;
    int reached = 0;
    for (bool field : {false, true}) {
        options o;
        set_anonymous(o, field);
        o.authenticate = [](const sgcl::string& u, string_view pw) { return u == "alice" && pw == "secret"; };
        Proxy p(o);
        EXPECT_TRUE(refused(head_of(p, absolute_get(origin)))) << field;
        EXPECT_TRUE(refused(head_of(p, connect_to(origin)))) << field;
        EXPECT_TRUE(refused(head_of(p, absolute_get(origin, "YWxpY2U6d3Jvbmc=")))) << field;   // alice:wrong
        EXPECT_EQ(p.asked(), 0) << field;
        EXPECT_EQ(origin.reached.load(), reached) << field;
        EXPECT_EQ(head_of(p, absolute_get(origin, "YWxpY2U6c2VjcmV0")).substr(0, 12), "HTTP/1.1 200") << field;   // alice:secret
        EXPECT_EQ(origin.reached.load(), ++reached) << field;
        EXPECT_EQ(head_of(p, connect_to(origin, "YWxpY2U6c2VjcmV0")).substr(0, 12), "HTTP/1.1 200") << field;
        EXPECT_EQ(p.dials.load(), 1) << field;
    }
}
