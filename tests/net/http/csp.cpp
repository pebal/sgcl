//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The csp middleware (a nonce per request, the policy's header) and
// response_writer::html (the nonce on the template's own tags, never on
// the data's), through a recorder and a server.
#include <tests/types.h>
#include <sgcl/io/file.h>
#include <sgcl/net/http/http.h>
#include <sgcl/net/http/csp.h>
#include <sgcl/net/http/html.h>
#include <sgcl/encoding/base64.h>

#include <atomic>
#include <stdexcept>
#include <string>

using namespace sgcl;

namespace {
    namespace http = sgcl::net::http;

    std::string text(const sgcl::string& s) {
        return std::string(s.as_string_view());
    }

    // the nonce of a policy's script-src
    std::string nonce_of(const std::string& policy) {
        const size_t at = policy.find("'nonce-");
        if (at == std::string::npos) {
            return {};
        }
        const size_t end = policy.find('\'', at + 7);
        return policy.substr(at + 7, end - at - 7);
    }

    struct Page {
        sgcl::string title;
        int n = 0;

        void describe(field_list& f) {
            f.add("title", title);
            f.add("n", n);
        }
    };
}

TEST(HttpCsp_Tests, AFreshNonceEachRequest) {
    http::server s;
    s.use(http::csp());
    std::string seen;
    s.route("/", [&](http::request r, http::response_writer w) {
        seen = text(r.csp_nonce());
        w.write("ok");
    });
    http::response_recorder a, b;
    a.serve(s, http::test_request("GET", "/"));
    const std::string first = seen;
    b.serve(s, http::test_request("GET", "/"));
    const std::string pa = text(a.header("Content-Security-Policy"));
    const std::string pb = text(b.header("Content-Security-Policy"));
    EXPECT_EQ(nonce_of(pa), first);
    EXPECT_EQ(nonce_of(pb), seen);
    EXPECT_NE(first, seen);
    // 128 bits as base64: 24 characters, 16 bytes back
    ASSERT_EQ(first.size(), 24u);
    auto raw = encoding::base64::standard.decode(sgcl::string(first));
    ASSERT_TRUE(raw);
    EXPECT_EQ(raw->size(), 16u);
    // the default policy, the recipe's
    EXPECT_EQ(pa, "script-src 'nonce-" + first + "' 'strict-dynamic' https: 'unsafe-inline'; object-src 'none'; base-uri 'none'");
}

TEST(HttpCsp_Tests, PolicyOptions) {
    http::server s;
    s.use(http::csp({.policy = "style-src 'nonce-{nonce}'; script-src 'nonce-{nonce}'", .report_only = true, .report_to = "csp"}));
    s.route("/", [](http::request, http::response_writer w) {
        w.write("ok");
    });
    http::response_recorder rec;
    rec.serve(s, http::test_request("GET", "/"));
    EXPECT_EQ(rec.header("Content-Security-Policy"), "");
    const std::string p = text(rec.header("Content-Security-Policy-Report-Only"));
    const std::string n = nonce_of(p);
    EXPECT_EQ(p, "style-src 'nonce-" + n + "'; script-src 'nonce-" + n + "'; report-to csp");
    // a policy with no {nonce}: as it is
    http::server t;
    t.use(http::csp({.policy = "default-src 'self'"}));
    t.route("/", [](http::request, http::response_writer w) {
        w.write("ok");
    });
    http::response_recorder r2;
    r2.serve(t, http::test_request("GET", "/"));
    EXPECT_EQ(r2.header("Content-Security-Policy"), "default-src 'self'");
    // a handler's own header wins
    http::server u;
    u.use(http::csp());
    u.route("/", [](http::request, http::response_writer w) {
        w.set_header("Content-Security-Policy", "default-src 'none'");
    });
    http::response_recorder r3;
    r3.serve(u, http::test_request("GET", "/"));
    EXPECT_EQ(r3.header("Content-Security-Policy"), "default-src 'none'");
}

TEST(HttpCsp_Tests, HtmlCarriesTheNonceOnTheTemplatesTagsOnly) {
    auto page = txt::html_stencil(R"(<script>go()</script><style>p{}</style><p>{{ x }}</p><script nonce="own">k()</script>)");
    http::server s;
    s.use(http::csp());
    std::string nonce;
    s.route("/", [&](http::request r, http::response_writer w) {
        nonce = text(r.csp_nonce());
        auto ok = w.html(page, txt::object{{"x", "<script>evil()</script>"}}, 201);
        EXPECT_TRUE(ok);
    });
    http::response_recorder rec;
    rec.serve(s, http::test_request("GET", "/"));
    EXPECT_EQ(rec.status(), 201);
    EXPECT_EQ(rec.header("Content-Type"), "text/html; charset=utf-8");
    EXPECT_EQ(text(rec.body()), "<script nonce=\"" + nonce + "\">go()</script><style nonce=\"" + nonce + "\">p{}</style><p>&lt;script&gt;evil()&lt;/script&gt;</p>"
                                "<script nonce=\"own\">k()</script>");
    // without the middleware: no nonce, the request's is ""
    http::server plain;
    plain.route("/", [&](http::request r, http::response_writer w) {
        EXPECT_EQ(r.csp_nonce(), "");
        (void)w.html(page, txt::object{{"x", "y"}});
    });
    http::response_recorder r2;
    r2.serve(plain, http::test_request("GET", "/"));
    EXPECT_EQ(text(r2.body()), "<script>go()</script><style>p{}</style><p>y</p><script nonce=\"own\">k()</script>");
}

TEST(HttpCsp_Tests, HtmlOfASetAndAValueOfTheProgram) {
    auto set = txt::html_stencil_set::parse({{"page.html", "<title>{{ title }}</title><script>n = {{ n }}</script>"}});
    ASSERT_TRUE(set);
    http::server s;
    s.use(http::csp());
    std::string nonce;
    s.route("/", [&](http::request r, http::response_writer w) {
        nonce = text(r.csp_nonce());
        Page p{sgcl::string("Hi & bye"), 3};
        EXPECT_TRUE(w.html(*set, "page.html", p));
    });
    s.route("/missing", [&](http::request, http::response_writer w) {
        // DESIGN 665: the render's error as the module's: render_failed, the
        // stencil's reason in the path (no place: the name is not in the set)
        auto bad = w.html(*set, "nope.html", txt::value(1));
        ASSERT_FALSE(bad);
        EXPECT_EQ(bad.error().code(), net::errc::render_failed);
        EXPECT_EQ(text(bad.error().path()), "no template of that name in the set");
        EXPECT_EQ(text(bad.error().op()), "render html");
    });
    http::response_recorder rec;
    rec.serve(s, http::test_request("GET", "/"));
    EXPECT_EQ(text(rec.body()), "<title>Hi &amp; bye</title><script nonce=\"" + nonce + "\">n =  3 </script>");
    http::response_recorder r2;
    r2.serve(s, http::test_request("GET", "/missing"));
    EXPECT_EQ(r2.status(), 500);
}

TEST(HttpCsp_Tests, OverAServer) {
    http::server s;
    s.use(http::csp());
    auto page = txt::html_stencil("<script>a()</script>");
    s.route("/", [page](http::request, http::response_writer w) {
        (void)w.html(page, txt::value());
    });
    http::test_server ts(s);
    auto c = ts.client();
    auto r1 = c.get(ts.url() + "/");
    auto r2 = c.get(ts.url() + "/");
    ASSERT_TRUE(r1 && r2);
    const std::string n1 = nonce_of(text(r1->header("Content-Security-Policy")));
    const std::string n2 = nonce_of(text(r2->header("Content-Security-Policy")));
    EXPECT_NE(n1, n2);
    EXPECT_EQ(text(*r1->text()), "<script nonce=\"" + n1 + "\">a()</script>");
    EXPECT_EQ(text(*r2->text()), "<script nonce=\"" + n2 + "\">a()</script>");
}

// DESIGN 665: html is a write of the page, and returns what that write
// returned, as write does: after a write(file) that failed (a directory is
// no file to read) the writer's first error, nothing taken; on a writer kept
// past its response io::errc::closed. The three forms; the writer's error
// first, before the page is rendered (FIX 1)
TEST(HttpCsp_Tests, HtmlReturnsTheWritersError) {
    auto page = txt::html_stencil("<p>{{ x }}</p>");
    auto set = txt::html_stencil_set::parse({{"page.html", "<b>{{ title }}</b>"}});
    ASSERT_TRUE(set);
    Page p{sgcl::string("t"), 1};
    http::response_recorder rec;
    auto w = rec.writer();
    ASSERT_TRUE(w.write("abc"));
    auto dir = io::open(".");
    ASSERT_TRUE(dir);
    auto failed = w.write(*dir);
    ASSERT_FALSE(failed);
    auto one = w.html(page, txt::object{{"x", "y"}});
    ASSERT_FALSE(one);
    EXPECT_EQ(one.error().code(), failed.error().code());
    auto two = w.html(*set, "page.html", txt::object{{"title", "t"}});
    ASSERT_FALSE(two);
    EXPECT_EQ(two.error().code(), failed.error().code());
    auto three = w.html(*set, "page.html", p);
    ASSERT_FALSE(three);
    EXPECT_EQ(three.error().code(), failed.error().code());
    // the writer's error comes before the render's: a page that does not
    // render returns it too, and nothing of the response changes (no 500)
    auto unrendered = w.html(*set, "nope.html", txt::object{});
    ASSERT_FALSE(unrendered);
    EXPECT_EQ(unrendered.error().code(), failed.error().code());
    EXPECT_EQ(text(rec.body()), "abc");                         // nothing taken, nothing dropped
    EXPECT_EQ(rec.status(), 200);
    EXPECT_EQ(rec.header("Content-Type"), "");
    // a status out of range is the program's mistake, whatever the writer's state
    EXPECT_THROW((void)w.html(page, txt::object{}, 99), std::invalid_argument);
    EXPECT_THROW((void)w.html(*set, "page.html", txt::object{}, 1000), std::invalid_argument);

    // a writer kept past its response: a task the handler started holds it,
    // and writes once the client has the response
    async::event go, done;
    static std::atomic<int> late{0};
    late = 0;                                                   // each --gtest_repeat iteration counts its own
    http::server s;
    s.route("/", [go, done, page, set = *set](http::request, http::response_writer w) {
        (void)w.write("first");
        async::go([](http::response_writer w, async::event go, async::event done, txt::html_stencil page,
                     txt::html_stencil_set set) -> async::task<> {
            co_await go;
            auto one = w.html(page, txt::object{{"x", "y"}});
            auto two = w.html(set, "page.html", txt::object{{"title", "t"}});
            auto three = w.html(set, "page.html", Page{sgcl::string("t"), 1});
            auto unrendered = w.html(set, "nope.html", txt::object{});
            late = int(!one && one.error().code() == io::errc::closed) + int(!two && two.error().code() == io::errc::closed) +
                   int(!three && three.error().code() == io::errc::closed) + int(!unrendered && unrendered.error().code() == io::errc::closed);
            done.set();
        }(w, go, done, page, set));
    });
    http::test_server ts(s);
    auto c = ts.client();
    auto r = c.get(ts.url() + "/");
    ASSERT_TRUE(r);
    auto body = r->text();
    ASSERT_TRUE(body);
    EXPECT_EQ(text(*body), "first");
    go.set();
    done.wait();
    EXPECT_EQ(late.load(), 4);

    // a render that fails with a place (a call of a template that only
    // another file defines): the reason and the place, as the set's own
    // render reports them
    auto calls = txt::html_stencil_set::parse({{"page.html", "<p>{{ template \"part\" }}</p>"},
                                               {"other.html", "{{ define \"part\" }}x{{ end }}"}});
    ASSERT_TRUE(calls);
    auto own = calls->render("page.html", txt::object{});
    ASSERT_FALSE(own);
    ASSERT_EQ(text(own.error().file()), "page.html");
    http::response_recorder broken;
    auto placed = broken.writer().html(*calls, "page.html", txt::object{});
    ASSERT_FALSE(placed);
    EXPECT_EQ(placed.error().code(), net::errc::render_failed);
    EXPECT_EQ(text(placed.error().path()), text(own.error().message()) + " (page.html:" + std::to_string(own.error().line()) + ":" +
                                               std::to_string(own.error().column()) + ")");
    EXPECT_EQ(broken.status(), 500);
}
