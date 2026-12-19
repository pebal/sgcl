//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Standard Webhooks' verify on any headers and body: the input's lines are
// webhook-id, webhook-timestamp, webhook-signature (any bytes), the rest the
// body. What must hold:
//   - never a crash, the field read within its bounds;
//   - nothing verifies under a secret that did not sign it: a signature of
//     the input is accepted only when it is the one sign() makes of the
//     same id, timestamp and body (the chance of a forgery is 2^-256);
//   - sign then verify: true at the timestamp signed, for an id without a
//     "." and a body of the input; the same with a signature of junk
//     before it (rotation's list); false one second past the tolerance;
//   - the timestamp's error kinds: expired before, not_yet_valid after.
// Built with libFuzzer (tests/fuzz/run.sh tests/net/http/fuzz/webhook_fuzz.cpp)
// or the library's own driver.
#include <sgcl/net/http/http.h>
#include <sgcl/net/http/webhook.h>

#include <cstdint>
#include <string>
#include <string_view>

namespace {
    using namespace sgcl;
    namespace http = sgcl::net::http;
    namespace webhook = sgcl::net::http::webhook;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    const char Secret[] = "whsec_MfKQ9r8GKYqrTwjUPD8ILPZIo2LaLaSw";   // an array: a crypto::secret_text is made of it implicitly
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    std::string_view rest(reinterpret_cast<const char*>(data), size);
    std::string_view lines[3];
    for (auto& l : lines) {
        const size_t nl = rest.find('\n');
        l = rest.substr(0, nl);
        rest = nl == std::string_view::npos ? std::string_view() : rest.substr(nl + 1);
    }
    const span<const byte> body(reinterpret_cast<const byte*>(rest.data()), rest.size());
    http::headers h;
    h.add("webhook-id", string(lines[0]));
    h.add("webhook-timestamp", string(lines[1]));
    h.add("webhook-signature", string(lines[2]));
    const auto at = time::datetime::from_unix(1700000000, time::zone::utc());
    webhook::verify_options o{.secrets = {Secret}, .at = at};
    auto r = webhook::verify(h, body, o);
    if (r) {
        // the input's own signature verified: it must be sign()'s
        int64_t ts = 0;
        for (char c : lines[1]) {
            if (c >= '0' && c <= '9') {
                ts = ts * 10 + (c - '0');
            }
        }
        auto made = webhook::sign(Secret, string(lines[0]), time::datetime::from_unix(ts, time::zone::utc()), body);
        check(std::string_view(lines[2]).find(made.get("webhook-signature").as_string_view()) != std::string_view::npos);
    }
    // a round trip with the input's id (no "." in it) and body
    std::string id(lines[0].substr(0, 64));
    for (char& c : id) {
        if (c == '.' || c == '\r' || c == '\n' || (unsigned char)c < 0x20 || c == 0x7f) {
            c = '_';
        }
    }
    if (id.empty()) {
        id = "msg";
    }
    const int64_t when = 1600000000 + int64_t(size % 1000000);
    auto signed_ = webhook::sign(Secret, string(id), time::datetime::from_unix(when, time::zone::utc()), body);
    webhook::verify_options now{.secrets = {Secret}, .at = time::datetime::from_unix(when, time::zone::utc())};
    check(bool(webhook::verify(signed_, body, now)));
    http::headers rotated = signed_;
    rotated.set("webhook-signature", string::concat("v1,", lines[2].substr(0, 100), " ", signed_.get("webhook-signature").as_string_view()));
    // a junk entry before it: still verified when the junk has no space (one entry)
    if (lines[2].substr(0, 100).find(' ') == std::string_view::npos) {
        check(bool(webhook::verify(rotated, body, now)));
    }
    webhook::verify_options late{.secrets = {Secret}, .at = time::datetime::from_unix(when + 301, time::zone::utc())};
    auto past = webhook::verify(signed_, body, late);
    check(!past && past.error().code() == crypto::errc::expired);
    webhook::verify_options early{.secrets = {Secret}, .at = time::datetime::from_unix(when - 301, time::zone::utc())};
    auto ahead = webhook::verify(signed_, body, early);
    check(!ahead && ahead.error().code() == crypto::errc::not_yet_valid);
    webhook::verify_options other{.secrets = {"whsec_C2FVsBQIhrscChlQIMV+b5sSYspob7oD"}, .at = now.at};
    check(!webhook::verify(signed_, body, other));
    return 0;
}
