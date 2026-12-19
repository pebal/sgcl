//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A program compiled WITHOUT -fvisibility=hidden, linked with the library
// built with it (tests/CMakeLists.txt gives this source -fvisibility=default
// after every other flag; DESIGN 986). Apple arm64's libc++ marks a hidden
// type's typeinfo unique and a default-visibility one non-unique (bit 63 of
// its name word); a static link keeps one copy of the weak typeinfo of
// sgcl::string, the program's when this object defines one (the
// make_tracked<string> below), and the library's test of the type an object
// was made with (request::authenticated_user: as<string>() of the attachment
// basic_auth made) must still answer that it is a string. tests_http cannot
// show it: CMake builds it with the library's -fvisibility=hidden in Release.
// Each line is checked here; the program fails (1) on any other answer.
#include <sgcl/core/string.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/txt/format.h>

using namespace sgcl;

static int failures = 0;

static void expect(const char* name, const string& got, std::string_view want) {
    println("{}: {}", name, got);
    if (got != want) {
        println("FAILED {}: expected [{}]", name, want);
        ++failures;
    }
}

static string serve(net::http::server& srv) {
    auto req = net::http::test_request("POST", "/pay", "10");
    req.set_basic_auth("ann", "pw");
    net::http::response_recorder rec;
    rec.serve(srv, req);
    return txt::format("{} {}", rec.status(), rec.body());
}

int main() {
    // the program's own managed string: its object defines the typeinfo of
    // sgcl::string (detail::PageInfo<string>), with its own uniqueness bit
    tracked_ptr<string> own = make_tracked<string>("own");
    tracked_ptr<void> any = own;
    expect("program is<string>", any.is<string>() ? string("true") : string("false"), "true");

    auto pay = [](net::http::request req, net::http::response_writer w) {
        w.write("paid by " + req.authenticated_user());
    };
    net::http::basic_auth auth("shop", [](const string& user, string_view password) {
        return user == "ann" && password == "pw";
    });
    {
        net::http::server srv;
        srv.route("POST /pay", auth.wrap(pay));
        expect("auth(pay)", serve(srv), "200 paid by ann");
    }
    {
        net::http::server srv;
        net::http::idempotency once;
        srv.route("POST /pay", auth.wrap(once.wrap(pay)));
        expect("auth(once(pay))", serve(srv), "200 paid by ann");
    }
    {
        net::http::server srv;
        srv.use(auth);
        srv.route("POST /pay", pay);
        expect("use(auth) pay", serve(srv), "200 paid by ann");
    }
    return failures == 0 ? 0 : 1;
}
