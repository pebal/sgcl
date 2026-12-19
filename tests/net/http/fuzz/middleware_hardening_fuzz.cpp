//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// real_ip, security_headers and oidc::bearer_auth on any request fields:
// the input is lines "name: value" (Forwarded, X-Forwarded-For, X-Real-IP,
// Authorization, or any). What must hold:
//   - the readers of a forwarding address on the input's own bytes (in a
//     malloc copy of exactly their size) never read past them;
//   - real_ip gives the handler an address the fields named, or the
//     peer's own; a peer not trusted always its own; X-Forwarded-For read
//     by default and Forwarded when the options name it (one field each);
//   - security_headers' fields on every answer;
//   - bearer_auth answers 200 only for a token signed by the test's key
//     (never one the input makes), else 400, 401 or 403 with a Bearer
//     challenge, and the handler never runs for a refusal.
// Built with libFuzzer (tests/fuzz/run.sh
// tests/net/http/fuzz/middleware_hardening_fuzz.cpp) or the library's own
// driver.
#include <sgcl/net/http/http.h>
#include <sgcl/net/oidc.h>
#include <sgcl/crypto/jose.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>

namespace {
    using namespace sgcl;
    namespace http = sgcl::net::http;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    // exactly the bytes in malloc memory
    struct Exact {
        char* p;
        size_t n;

        explicit Exact(std::string_view v)
        : p(static_cast<char*>(std::malloc(v.size() ? v.size() : 1))), n(v.size()) {
            std::copy(v.begin(), v.end(), p);
        }

        Exact(const Exact&) = delete;
        Exact& operator=(const Exact&) = delete;

        ~Exact() {
            std::free(p);
        }

        std::string_view view() const {
            return std::string_view(p, n);
        }
    };

    struct Fixture {
        http::server trusted;
        http::server forwarded;
        http::server untrusted;
        http::server guarded;

        Fixture() {
            auto key = crypto::jose::jwk::generate(crypto::jose::algorithm::es256, {.kid = "k"});
            auto addr = [](http::request r, http::response_writer w) {
                w.write(r.remote_endpoint().to_string());
            };
            trusted.use(http::real_ip(net::ip_set("192.0.2.0/24, 10.0.0.0/8, 2001:db8::/32")));
            trusted.use(http::security_headers());
            trusted.route("/", addr);
            forwarded.use(http::real_ip({.trusted = net::ip_set("192.0.2.0/24, 10.0.0.0/8, 2001:db8::/32"), .forwarded = true}));
            forwarded.route("/", addr);
            untrusted.use(http::real_ip(net::ip_set("10.0.0.0/8")));
            untrusted.route("/", addr);
            net::oidc::bearer_auth::options o;
            o.audience = "https://api.example";
            o.scopes = {string("read")};
            guarded.use(net::oidc::bearer_auth(crypto::jose::jwk_set{key.public_key()}, "https://login.example", o));
            guarded.route("/", [](http::request, http::response_writer w) {
                w.write("in");
            });
        }
    };
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size > 4096) {
        return 0;
    }
    static root_ptr<Fixture> f = make_tracked<Fixture>();   // managed, rooted: the servers' words in it are traced
    std::string_view in(reinterpret_cast<const char*>(data), size);
    {
        Exact e(in);
        (void)http::detail::forwarded_address(e.view());
    }
    auto req = [&]() {
        auto r = http::test_request("GET", "/");
        size_t at = 0;
        while (at < in.size()) {
            size_t nl = in.find('\n', at);
            std::string_view line = in.substr(at, nl == std::string_view::npos ? std::string_view::npos : nl - at);
            at = nl == std::string_view::npos ? in.size() : nl + 1;
            size_t colon = line.find(':');
            if (colon == std::string_view::npos || colon == 0) {
                continue;
            }
            std::string_view name = line.substr(0, colon);
            std::string_view value = line.substr(colon + 1);
            if (!value.empty() && value.front() == ' ') {
                value.remove_prefix(1);
            }
            bool token = true;
            for (char c : name) {
                token = token && c > 32 && c < 127;
            }
            bool clean = value.find_first_of(std::string_view("\r\n\0", 3)) == std::string_view::npos;
            if (token && clean) {
                r.headers().add(string(name), string(value));
            }
        }
        return r;
    };
    {
        http::response_recorder rec;
        auto r = req();
        (void)http::detail::forwarded_for(r.headers());
        rec.serve(f->trusted, r);
        check(rec.status() == 200);
        check(rec.header("X-Content-Type-Options") == "nosniff");
        auto e = net::endpoint::parse(rec.body());
        check(bool(e));
    }
    {
        http::response_recorder rec;
        rec.serve(f->forwarded, req());
        check(rec.status() == 200);
        check(bool(net::endpoint::parse(rec.body())));
    }
    {
        http::response_recorder rec;
        rec.serve(f->untrusted, req());
        check(rec.body() == "192.0.2.1:1234");   // the test request's peer: not trusted, never moved
    }
    {
        http::response_recorder rec;
        rec.serve(f->guarded, req());
        const int s = rec.status();
        check(s == 400 || s == 401 || s == 403);   // no token of the test's key in the input
        check(rec.body() != "in");
        check(rec.header("WWW-Authenticate").as_string_view().starts_with("Bearer"));
    }
    return 0;
}
