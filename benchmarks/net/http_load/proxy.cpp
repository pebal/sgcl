//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The proxy of the reverse proxy load test (run_proxy.sh here): the
// module's http::reverse_proxy at its defaults on every path, in front of
// one backend (bench_http_hello, whose routes the load asks for).
// goproxy/main.go is the Go side (httputil.NewSingleHostReverseProxy in
// front of gosrv). The number of workers is the scheduler's, from the
// environment (SGCL_WORKERS=4 bench_http_proxy), as Go's is from GOMAXPROCS.
// With "hash" after the backend, the backends are a comma-separated list
// balanced by balancing::consistent_hash of the client's address (160
// points a backend), as goproxy's hand-written ring with the same word.
//
//   SGCL_WORKERS=N bench_http_proxy [address=:18080 [backend=http://127.0.0.1:18081[,...] [hash]]]
#include <sgcl/net/http/http.h>
#include <sgcl/io/print.h>

#include <string_view>

using namespace sgcl;

int main(int argc, char** argv) {
    string address = argc > 1 ? argv[1] : ":18080";
    string backend = argc > 2 ? argv[2] : "http://127.0.0.1:18081";
    net::http::server srv;
    srv.max_body_bytes = 0;
    if (argc > 3 && std::string_view(argv[3]) == "hash") {
        net::http::reverse_proxy::options o;
        o.policy = net::http::reverse_proxy::balancing::consistent_hash;
        vector<string> backends;
        for (auto& b : backend.split(',')) {
            backends.push_back(string(b));
        }
        srv.route("/", net::http::reverse_proxy(backends, o));
    } else {
        srv.route("/", net::http::reverse_proxy(backend));
    }
    auto r = srv.serve(address);
    if (!r) {
        println("serve: {}", r.error().message());
        return 1;
    }
}
