//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The forward proxy's reading of a request, on any bytes (libFuzzer's own
// buffer): a request head as the server's parser takes it, then what
// forward_proxy decides of it. What must hold:
//   - a CONNECT is a tunnel, a target in absolute form (not "/", not "*")
//     a request sent on, anything else the server's own;
//   - a CONNECT target taken is "host:port" with a port of 1 to 65535, an
//     IPv6 host in brackets, and its host and port read back as they were;
//   - the "host:port" of an absolute target's URL (of a port other than 0,
//     which the proxy refuses) is a CONNECT target taken (the allow rule
//     sees one form for both);
//   - Proxy-Authorization's Basic credentials read without a fault.
// Built with libFuzzer (tests/fuzz/run.sh tests/net/http/fuzz/forward_proxy_fuzz.cpp).
#include <sgcl/net/http/http.h>
#include <src/net/http/detail/auth.h>
#include <src/net/http/forward_proxy_state.h>
// the library's own states the test reads (DESIGN 571 point 2: src/, never installed)
#include <src/net/http/request_state.h>

#include <cstdint>
#include <string>
#include <string_view>

namespace {
    using namespace sgcl;
    using namespace sgcl::net::http::detail;
    using sgcl::net::http::headers;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    std::string_view bytes(reinterpret_cast<const char*>(data), size);
    // the CONNECT target alone, on the whole input
    if (connect_target_valid(bytes)) {
        auto colon = bytes.rfind(':');
        check(colon != std::string_view::npos && colon > 0);
        unsigned port = 0;
        for (char c : bytes.substr(colon + 1)) {
            check(c >= '0' && c <= '9');
            port = port * 10 + unsigned(c - '0');
        }
        check(port >= 1 && port <= 65535);
        auto host = bytes.substr(0, colon);
        check(host.front() == '[' ? host.back() == ']' : host.find(':') == std::string_view::npos);
    }
    size_t end = find_head_end(bytes.data(), bytes.size());
    if (!end) {
        return 0;
    }
    string head(bytes.substr(0, end));
    RequestLine line;
    headers h;
    BodyFraming framing;
    if (check_request_head(head, line, h, framing)) {
        return 0;
    }
    tracked_ptr in = make_tracked<RequestImpl>();
    in->head = head;
    in->fields = h;
    in->minor = line.minor;
    in->method = string(head.as_string_view().substr(line.method_at, line.method_size));
    in->target = head.as_slice(line.target_at, line.target_size);
    auto kind = forward_kind(*in);
    std::string_view method = in->method.as_string_view();
    std::string_view target = in->target.as_string_view();
    if (method == "CONNECT") {
        check(kind == ForwardKind::connect);
    } else if (target.front() == '/' || target == "*") {
        check(kind == ForwardKind::none);
    } else {
        check(kind == ForwardKind::absolute);
        auto u = net::url::parse(string(target));
        if (u && !u->hostname().empty() && u->effective_port() != 0 && (u->scheme() == "http" || u->scheme() == "https")) {
            check(connect_target_valid(forward_target_of(*u).as_string_view()));
        }
    }
    if (auto field = HeadersAccess::find(h, "proxy-authorization")) {
        (void)read_basic(*field);
    }
    return 0;
}
