//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The seven handles new in the stage (uploads, live_reload, assets,
// idempotency, webhook::verifier, csp, load_shed) in the handle protocol
// (RULES 4 "Shape of types": the word for the atomics, == by the state),
// and each on a cycle of the program's that the collector takes (RULES
// 11.10; the module review's D3, DESIGN 1002)
#include <tests/types.h>
#include <sgcl/core/weak_ptr.h>
#include <sgcl/io/virtual_fs.h>
#include <sgcl/net/http/http.h>
#include <sgcl/net/http/assets.h>
#include <sgcl/net/http/csp.h>
#include <sgcl/net/http/idempotency.h>
#include <sgcl/net/http/live_reload.h>
#include <sgcl/net/http/load_shed.h>
#include <sgcl/net/http/uploads.h>
#include <sgcl/net/http/webhook.h>
#include <sgcl/net/net.h>

#include <gtest/gtest.h>

#include <stdexcept>
#include <string>

using namespace sgcl;

namespace {
    namespace http = sgcl::net::http;

    static_assert(req::handle<http::uploads>);
    static_assert(req::handle<http::live_reload>);
    static_assert(req::handle<http::assets>);
    static_assert(req::handle<http::idempotency>);
    static_assert(req::handle<http::webhook::verifier>);
    static_assert(req::handle<http::csp>);
    static_assert(req::handle<http::load_shed>);

    // Copies are one handle; another made apart is not; the word an atomic
    // keeps gives the same handle back
    template<class H>
    void one_handle(const H& a, const H& other) {
        const H b = a;
        EXPECT_TRUE(a == b);
        EXPECT_FALSE(a == other);
        const H again = sgcl::detail::HandleWord::make<H>(sgcl::detail::HandleWord::word(a));
        EXPECT_TRUE(again == a);
    }

    io::fs one_file_tree() {
        io::fs t = io::memory_fs();
        (void)t.write_file("app.js", as_bytes(string("console.log(1)").as_slice()));
        return t;
    }

    http::webhook::verify_options secrets() {
        http::webhook::verify_options o;
        o.secrets.push_back(crypto::secret_text("whsec_MfKQ9r8GKYqrTwjUPD8ILPZIo2LaLaSw"));
        return o;
    }

    // A program's object holding a handle (and the server that uses it)
    // that its own callable, kept by the handle's state or by the server's
    // routes, reaches back to
    template<class H>
    struct Holder {
        optional<H> handle;
        http::server server;
        int served = 0;
    };

    // The cycle let go of and collected: nothing of the holder survives,
    // nor what its callable holds (a counter the state reaches through it)
    template<class H, class Make>
    void collected(Make make) {
        weak_ptr<Holder<H>> holder_gone;
        weak_ptr<int> callable_gone;
        off_frame([&] {
            tracked_ptr<Holder<H>> holder = make_tracked<Holder<H>>();
            tracked_ptr<int> mark = make_tracked<int>(0);
            make(holder, mark);
            holder->server.route("GET /me", [holder](http::request, http::response_writer w) {
                ++holder->served;
                w.write("me");
            });
            http::response_recorder rec;
            rec.serve(holder->server, http::test_request("GET", "/me"));
            EXPECT_EQ(rec.status(), 200);
            holder_gone = holder;
            callable_gone = mark;
        });
        collector::force_collect(true);
        EXPECT_TRUE(holder_gone.expired());
        EXPECT_TRUE(callable_gone.expired());
    }
}

TEST(HttpHandles_Tests, TheSevenAreHandles) {
    one_handle(http::uploads(io::memory_fs()), http::uploads(io::memory_fs()));
    {
        http::live_reload a({.watch = {}});
        http::live_reload b({.watch = {}});
        one_handle(a, b);
        a.close();
        b.close();
    }
    auto a = http::assets::load(one_file_tree());
    auto b = http::assets::load(one_file_tree());
    ASSERT_TRUE(a && b);
    one_handle(*a, *b);
    EXPECT_TRUE(http::assets() == http::assets());   // two empty ones: the same (no state)
    one_handle(http::idempotency(), http::idempotency());
    one_handle(http::webhook::verifier(secrets()), http::webhook::verifier(secrets()));
    one_handle(http::csp(), http::csp());
    one_handle(http::load_shed(), http::load_shed());
}

// The state reaches back through the program's callable it keeps:
// uploads' on_complete, idempotency's scope, load_shed's priority
TEST(HttpHandles_Tests, ACycleThroughTheStatesCallableIsCollected) {
    collected<http::uploads>([](const tracked_ptr<Holder<http::uploads>>& holder, const tracked_ptr<int>& mark) {
        holder->handle.emplace(io::memory_fs(), http::upload_options{.on_complete = [holder, mark](const string&, const string&, uint64_t) {
                                                                        ++holder->served;
                                                                        ++*mark;
                                                                    }});
        holder->server.route("/uploads/", holder->handle->serve());
    });
    collected<http::idempotency>([](const tracked_ptr<Holder<http::idempotency>>& holder, const tracked_ptr<int>& mark) {
        holder->handle.emplace(http::idempotency_options{.scope = [holder, mark](const http::request&) {
            ++*mark;
            return string("one");
        }});
        holder->server.use(*holder->handle);
    });
    collected<http::load_shed>([](const tracked_ptr<Holder<http::load_shed>>& holder, const tracked_ptr<int>& mark) {
        holder->handle.emplace(http::load_shed_options{.priority = [holder, mark](const http::request&) {
            ++*mark;
            return http::priority::normal;
        }});
        holder->server.use(*holder->handle);
    });
}

// The states that keep no callable of the program's (assets, csp,
// webhook::verifier, live_reload): the cycle runs through the server the
// program's object holds, its routes reaching back to it, the handle used
// by that server
TEST(HttpHandles_Tests, ACycleThroughTheServerThatUsesTheHandleIsCollected) {
    collected<http::assets>([](const tracked_ptr<Holder<http::assets>>& holder, const tracked_ptr<int>& mark) {
        holder->handle = http::assets::load(one_file_tree()).value();
        holder->server.route("GET /assets/{path...}", holder->handle->serve());
        holder->server.route("GET /mark", [mark](http::request, http::response_writer w) {
            w.write(sgcl::string(std::to_string(*mark)));
        });
    });
    collected<http::csp>([](const tracked_ptr<Holder<http::csp>>& holder, const tracked_ptr<int>& mark) {
        holder->handle.emplace();
        holder->server.use(*holder->handle);
        holder->server.route("GET /mark", [mark](http::request, http::response_writer w) {
            w.write(sgcl::string(std::to_string(*mark)));
        });
    });
    collected<http::webhook::verifier>([](const tracked_ptr<Holder<http::webhook::verifier>>& holder, const tracked_ptr<int>& mark) {
        holder->handle.emplace(secrets());
        holder->server.route("POST /hook", holder->handle->wrap([holder, mark](http::request, http::response_writer w) {
            ++holder->served;
            ++*mark;
            w.write("ok");
        }));
    });
    collected<http::live_reload>([](const tracked_ptr<Holder<http::live_reload>>& holder, const tracked_ptr<int>& mark) {
        holder->handle.emplace(http::live_reload_options{.watch = {}});
        holder->server.use(*holder->handle);
        holder->server.route("GET /mark", [mark](http::request, http::response_writer w) {
            w.write(sgcl::string(std::to_string(*mark)));
        });
    });
}

namespace {
    // The text of the std::logic_error the call throws; "" for none
    template<class F>
    std::string logic_error_of(F f) {
        try {
            f();
        } catch (const std::logic_error& e) {
            return e.what();
        }
        return "";
    }

    void hello_handler(http::request, http::response_writer w) {
        w.write("hello\n");
    }
}

// route(), use() and not_found() are given before serve (DESIGN 1144, the
// coordinator's decision of 2026-11-10): after a serve of the server or of
// a copy began, each throws std::logic_error naming the operation, and the
// server serves what it was given before. Before, the registration went
// into the routes the serving tasks read without the server's lock (a data
// race the plain-reads probe found) and was taken
TEST(HttpServerRegistration_Tests, ARegistrationAfterServeThrowsLogicError) {
    const std::string after = ": called after a serve began (routes, middleware and not_found are given before serve)";
    http::server s;
    http::server copy = s;
    EXPECT_EQ(logic_error_of([&] { s.route("GET /a", hello_handler); }), "");   // before any serve: taken
    EXPECT_EQ(logic_error_of([&] { copy.use([](http::request, http::response_writer) { return true; }); }), "");
    EXPECT_EQ(logic_error_of([&] { copy.not_found([](http::request, http::response_writer w) { w.error(http::status::not_found); }); }), "");
    auto l = net::tcp::listen("127.0.0.1:0").value();
    auto serving = async::spawn(copy.async_serve(l));
    EXPECT_EQ(logic_error_of([&] { s.route("GET /b", hello_handler); }), "sgcl::net::http::server::route" + after);
    EXPECT_EQ(logic_error_of([&] { s.use([](http::request, http::response_writer) { return true; }); }), "sgcl::net::http::server::use" + after);
    EXPECT_EQ(logic_error_of([&] { copy.not_found([](http::request, http::response_writer) {}); }), "sgcl::net::http::server::not_found" + after);
    http::client c;
    const std::string base = "http://" + std::string(l.local_endpoint().to_string().as_string_view());
    auto a = c.get(sgcl::string(base + "/a"));
    ASSERT_TRUE(a) << a.error().message().as_string_view();
    EXPECT_EQ(a->status(), 200);
    auto b = c.get(sgcl::string(base + "/b"));
    ASSERT_TRUE(b) << b.error().message().as_string_view();
    EXPECT_EQ(b->status(), 404);   // never taken
    c.close_idle_connections();
    s.close();
    (void)serving.wait();
    EXPECT_FALSE(logic_error_of([&] { s.route("GET /c", hello_handler); }).empty());   // after the close too
    // a serve that fails at once (an address that does not read) has
    // begun all the same: its settings were read at the call
    http::server t;
    EXPECT_FALSE(t.serve("no address at all"));
    EXPECT_EQ(logic_error_of([&] { t.route("GET /a", hello_handler); }), "sgcl::net::http::server::route" + after);
    // a server never served takes them
    http::server u;
    EXPECT_EQ(logic_error_of([&] { u.route("GET /a", hello_handler); }), "");
}
