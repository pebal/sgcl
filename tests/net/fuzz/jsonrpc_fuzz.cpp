//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::jsonrpc on any bytes; the first byte picks the framing (even:
// Content-Length, odd: lines) and the rest is a stream: each message cut
// out of it (on libFuzzer's own bytes, their end the input's) and handled by
// a table of methods; every answer is JSON of the specification's shape,
// and a response read back gives a result or an error object. The same
// stream read by the link (RpcStreamLink) from a connection whose reads
// come in pieces of 1 + (first byte >> 1) * 61 bytes (at least a 512th of
// the input; the feed reads the frameless way, as a socket does:
// tests/net/feed_connection.h) gives the same
// messages and the same refusal as the bytes cut whole (streaming ==
// one-shot: the resumed search, the body read into its own string, the
// limits holding however the bytes came).
// Built with libFuzzer (tests/fuzz/run.sh tests/net/fuzz/jsonrpc_fuzz.cpp) or
// replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/async.h>
#include <sgcl/net/jsonrpc.h>
#include <tests/net/feed_connection.h>
// the library's own states the test reads (DESIGN 571 point 2: src/, never installed)
#include <src/net/connection_state.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace {
    using namespace sgcl;
    namespace rpc = sgcl::net::jsonrpc;
    namespace rd = sgcl::net::jsonrpc::detail;
    using encoding::json;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    rpc::methods table() {
        rpc::methods m;
        m.add("echo", [](const json& p) -> expected<json, rpc::error> { return p; });
        m.add("fail", [](const json& p) -> expected<json, rpc::error> { return unexpected(rpc::error(-32000, "fail", p)); });
        m.add_notification("note", [](const json&) {});
        return m;
    }

    // A response object: jsonrpc 2.0, an id, a result or an error of a code and a message
    void check_response(const json& r) {
        check(r.is_object() && r["jsonrpc"].as_string() == "2.0" && r.contains(string("id")));
        check(r.contains(string("result")) != r.contains(string("error")));
        if (r.contains(string("error"))) {
            check(r["error"]["code"].is_integer() && r["error"]["message"].is_string());
        }
        (void)rd::rpc_outcome(r, string("x"));
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1) {
        return 0;
    }
    rpc::framing f = data[0] % 2 ? rpc::framing::line : rpc::framing::content_length;
    const std::string_view all(reinterpret_cast<const char*>(data + 1), size - 1);
    std::string_view bytes = all;
    rpc::methods m = table();
    // the messages cut from the whole bytes, and whether a refusal ended them
    std::vector<std::string> whole;
    bool refused = false;
    for (;;) {
        size_t from = 0, length = 0, used = 0;
        const char* why = nullptr;
        int r = rd::rpc_frame(bytes, f, 1 << 20, from, length, used, why);
        if (r <= 0) {
            check(r == 0 || why != nullptr);
            refused = r < 0;
            break;
        }
        check(used <= bytes.size() && from + length <= used);
        if (length) {
            whole.emplace_back(bytes.substr(from, length));   // an empty line between messages is passed over
        }
        bytes.remove_prefix(used);
    }
    // the same bytes read by the link in pieces
    {
        const size_t piece = std::max<size_t>(1 + size_t(data[0] >> 1) * 61, size / 512);   // a large input in at most ~512 reads
        tracked_ptr<rd::RpcStreamLink> link = make_tracked<rd::RpcStreamLink>(
            net::detail::ConnectionAccess::make(tracked_ptr<net::detail::ConnImpl>(make_tracked<sgcl_test::FeedConnection>(std::string(all), piece))), f, size_t(1) << 20);
        size_t k = 0;
        bool link_refused = false;
        for (;;) {
            auto r = link->read().wait();
            if (!r) {
                link_refused = true;
                break;
            }
            if (!*r) {
                break;
            }
            check(k < whole.size() && (*r)->as_string_view() == whole[k]);
            ++k;
        }
        check(k == whole.size() && link_refused == refused);
    }
    bytes = all;
    for (int i = 0; i < 16; ++i) {
        size_t from = 0, length = 0, used = 0;
        const char* why = nullptr;
        int r = rd::rpc_frame(bytes, f, 1 << 20, from, length, used, why);
        if (r <= 0) {
            check(r == 0 || why != nullptr);
            break;
        }
        check(used <= bytes.size() && from + length <= used);
        std::string_view text = bytes.substr(from, length);
        bytes.remove_prefix(used);
        auto answer = m.handle(string(text));
        if (!answer) {
            continue;
        }
        auto j = json::parse(*answer);
        check(bool(j));
        if (j->is_array()) {
            check(!j->empty());
            for (auto& e : j->elements()) {
                check_response(e);
            }
        } else {
            check_response(*j);
        }
    }
    return 0;
}
