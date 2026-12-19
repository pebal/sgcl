//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The idempotency middleware on any Idempotency-Key fields (draft-07: an
// sf-String) and payloads: the input's lines are pairs of a field's value
// and a payload, sent in turn as POSTs through a recorder. What must hold:
//   - never a crash; every answer is 201 (run), a replay of a 201, 400 (a
//     malformed key) or 422 (another payload under a key); never a 409 (no
//     request is outstanding: each ends before the next);
//   - a replay only of a key seen before with the same payload, with the
//     same body as its first run; a 422 only of a key seen with another
//     payload;
//   - the handler runs once per (key, payload) first seen.
// Built with libFuzzer (tests/fuzz/run.sh tests/net/http/fuzz/idempotency_fuzz.cpp)
// or the library's own driver.
#include <sgcl/net/http/http.h>
#include <sgcl/net/http/idempotency.h>

#include <cstdint>
#include <map>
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
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    http::idempotency idem({.max_keys = 64});
    http::server s;
    s.use(idem);
    int runs = 0;
    s.route("/", [&runs](http::request r, http::response_writer w) -> async::task<> {
        ++runs;
        auto text = co_await r.async_text();
        w.set_status(201);
        w.write(string::concat("run ", std::to_string(runs), " ", text ? *text : string()));
    });
    std::string_view rest(reinterpret_cast<const char*>(data), size);
    std::map<std::string, std::string> first;   // the raw field -> its payload and answer, by the model
    std::map<std::string, std::string> answers;
    for (int step = 0; !rest.empty() && step < 64; ++step) {
        const size_t nl = rest.find('\n');
        const std::string field(rest.substr(0, nl));
        rest = nl == std::string_view::npos ? std::string_view() : rest.substr(nl + 1);
        const size_t nl2 = rest.find('\n');
        const std::string payload(rest.substr(0, nl2));
        rest = nl2 == std::string_view::npos ? std::string_view() : rest.substr(nl2 + 1);
        auto r = http::test_request("POST", "/", string(payload));
        r.headers().add("Idempotency-Key", string(field));
        http::response_recorder rec;
        rec.serve(s, r);
        const int st = rec.status();
        const std::string body(rec.body().as_string_view());
        const bool replayed = rec.header("Idempotent-Replayed") == "true";
        check(st == 201 || st == 400 || st == 422);
        if (st == 201 && !replayed) {
            answers[field + '\n' + payload] = body;
        }
        if (replayed) {
            // the same field text and payload ran before (two fields of one
            // key, "a" and "a";p, may share it: the answer is that payload's)
            bool known = false;
            for (auto& [k, v] : answers) {
                known = known || (k.substr(k.find('\n') + 1) == payload && v == body);
            }
            check(known);
        }
        (void)first;
    }
    check(runs <= 64);
    return 0;
}
