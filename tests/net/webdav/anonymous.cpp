//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Who a webdav::server serves (DESIGN 1465): with no authorize it serves no
// one unless the options' allow_anonymous says so; a refusal is 401 with a
// Basic challenge (RFC 9110 §11.6.1: a 401 carries WWW-Authenticate), before
// the body is read or the tree touched. Written so that it builds on the
// code before the change too, where it fails (the old-code check): the field
// is set and read through requires expressions.
#include <tests/types.h>
#include <tests/common/temp_dir.h>
#include <sgcl/net/http.h>
#include <sgcl/net/webdav.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <unistd.h>

namespace {
    namespace dav = sgcl::net::webdav;
    namespace http = sgcl::net::http;

    std::string str(const sgcl::string& s) {
        return std::string(s.as_string_view());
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
            return true;   // before the change every server without authorize served anyone
        }
    }

    // A directory with hello.txt, served under /dav
    struct Site {
        sgcl_test::TempDir dir{"sgcl-webdav-anonymous"};
        std::filesystem::path root;
        http::server srv;
        net::listener listener;
        async::task<expected<void, io::error>> serving;

        explicit Site(dav::server_options o) {
            root = std::filesystem::path(dir.path()) / "root";
            std::filesystem::create_directories(root);
            std::ofstream(root / "hello.txt") << "hello, world";
            o.prefix = "/dav";
            dav::server d(sgcl::string(root.string()), o);
            srv.route("/dav/", [d](http::request r, http::response_writer w) { return d.async_serve(r, w); });
            listener = net::tcp::listen("127.0.0.1:0").value();
            serving = async::spawn(srv.async_serve(listener));
        }

        ~Site() {
            srv.close();
            (void)serving.wait();
        }

        std::string url(const std::string& path) const {
            return "http://127.0.0.1:" + std::to_string(listener.local_endpoint().port()) + "/dav" + path;
        }
    };

    struct Answer {
        int status = 0;
        std::string challenge;   // WWW-Authenticate
        std::string body;
    };

    Answer ask(const Site& s, const char* method, const std::string& path, const std::string& body = "", const char* authorization = nullptr) {
        http::request r{sgcl::string(method), sgcl::string(s.url(path))};
        if (authorization) {
            r.set_header(sgcl::string("Authorization"), sgcl::string(authorization));
        }
        if (method == std::string("LOCK")) {
            r.set_header(sgcl::string("Content-Type"), sgcl::string("application/xml"));
        }
        if (!body.empty()) {
            r.set_body(sgcl::string(body));
        }
        auto res = http::client().send(r);
        if (!res) {
            return {0, "", str(res.error().message())};
        }
        Answer a{res->status(), str(res->header("WWW-Authenticate")), ""};
        a.body = str(res->text().value_or(sgcl::string()));
        return a;
    }

    const char* const LockBody =
        "<?xml version=\"1.0\"?><D:lockinfo xmlns:D=\"DAV:\"><D:lockscope><D:exclusive/></D:lockscope>"
        "<D:locktype><D:write/></D:locktype></D:lockinfo>";

    // Every method of a closed server: 401 with the challenge; the tree as it was
    void expect_closed(const Site& s) {
        for (const char* m : {"GET", "HEAD", "OPTIONS", "PROPFIND", "PUT", "DELETE", "MKCOL", "LOCK", "PROPPATCH", "COPY", "MOVE"}) {
            const std::string path = std::string(m) == "PUT" || std::string(m) == "MKCOL" ? "/new" : "/hello.txt";
            const std::string body = std::string(m) == "PUT" ? "written" : std::string(m) == "LOCK" ? LockBody : "";
            Answer a = ask(s, m, path, body);
            EXPECT_EQ(a.status, 401) << m;
            EXPECT_EQ(a.challenge, "Basic realm=\"WebDAV\"") << m;
            EXPECT_EQ(a.body.find("hello, world"), std::string::npos) << m;
        }
        // nothing written, removed or locked: the tree holds hello.txt alone, as it was
        size_t entries = 0;
        for (const auto& e : std::filesystem::directory_iterator(s.root)) {
            (void)e;
            ++entries;
        }
        EXPECT_EQ(entries, 1u);
        std::ifstream in(s.root / "hello.txt");
        std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        EXPECT_EQ(text, "hello, world");
    }
}

// The default: no authorize, the field false. Every request refused, a read
// one too, a read-only server's too; nothing of the tree touched
TEST(WebDavAnonymous, TheDefaultServesNoOne) {
    dav::server_options o;
    EXPECT_FALSE(anonymous_of(o));
    {
        Site s(o);
        expect_closed(s);
    }
    o.read_only = true;
    Site s(o);
    expect_closed(s);
}

// The field true: every request served, as before the change
TEST(WebDavAnonymous, TheFieldServesAnyone) {
    dav::server_options o;
    set_anonymous(o, true);
    EXPECT_TRUE(anonymous_of(o));
    dav::server_options copy = o;   // a copy of the options keeps it
    EXPECT_TRUE(anonymous_of(copy));
    Site s(copy);
    EXPECT_EQ(ask(s, "GET", "/hello.txt").body, "hello, world");
    EXPECT_EQ(ask(s, "PUT", "/new.txt", "written").status, 201);
    EXPECT_TRUE(std::filesystem::exists(s.root / "new.txt"));
    EXPECT_EQ(ask(s, "MKCOL", "/c").status, 201);
    EXPECT_EQ(ask(s, "DELETE", "/c").status, 204);
    Answer locked = ask(s, "LOCK", "/hello.txt", LockBody);
    EXPECT_EQ(locked.status, 200);
    EXPECT_EQ(locked.challenge, "");
}

// authorize set: it alone decides, the field at either value; a refusal of
// it 401 with the same challenge
TEST(WebDavAnonymous, AnAuthorizeDecidesWhateverTheField) {
    for (bool field : {false, true}) {
        dav::server_options o;
        set_anonymous(o, field);
        o.authorize = [](const http::request& r) { return str(r.header("Authorization")) == "Basic YWxpY2U6c2VjcmV0"; };   // alice:secret
        Site s(o);
        Answer refused = ask(s, "GET", "/hello.txt");
        EXPECT_EQ(refused.status, 401) << field;
        EXPECT_EQ(refused.challenge, "Basic realm=\"WebDAV\"") << field;
        EXPECT_EQ(ask(s, "PUT", "/x.txt", "x").status, 401) << field;
        EXPECT_FALSE(std::filesystem::exists(s.root / "x.txt")) << field;
        EXPECT_EQ(ask(s, "GET", "/hello.txt", "", "Basic YWxpY2U6c2VjcmV0").body, "hello, world") << field;
        EXPECT_EQ(ask(s, "PUT", "/y.txt", "y", "Basic YWxpY2U6c2VjcmV0").status, 201) << field;
    }
    // an authorize that lets everyone in, the field false: everyone served
    dav::server_options o;
    o.authorize = [](const http::request&) { return true; };
    Site s(o);
    EXPECT_EQ(ask(s, "GET", "/hello.txt").body, "hello, world");
}
