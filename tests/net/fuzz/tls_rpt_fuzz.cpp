//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// SMTP TLS Reporting (RFC 8460) on any bytes; the first byte picks what the
// rest is:
//   0  a TXT record of _smtp._tls: one that parses writes itself back to
//      the same record; a failure is malformed_tls_report
//   1  a report's JSON: one that parses writes JSON that parses again to
//      the same report, and to_json of that is the same text (a fixed point)
//   2  a body as a receiver takes it (gzip when it starts 1F 8B, else
//      JSON): a report or malformed_tls_report, never anything else
// The parsers read a malloc'd block of exactly the input's bytes: a read
// past the end is ASan's to see. Built with libFuzzer
// (tests/fuzz/run.sh tests/net/fuzz/tls_rpt_fuzz.cpp) or replayed by the
// library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/net/tls_rpt.h>
#include <tests/fuzz/input.h>

#include <cstdint>
#include <string>
#include <string_view>

namespace {
    using namespace sgcl;
    namespace tr = sgcl::net::tls_rpt;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    void record(std::string_view text) {
        sgcl_fuzz::exact in(text);
        auto r = tr::record::parse(in.view());   // the public form reads the text where it lies (DESIGN 975)
        if (!r) {
            check(r.error().code() == net::errc::malformed_tls_report);
            return;
        }
        auto again = tr::record::parse(r->to_string());
        check(again && *again == *r);
    }

    void report(std::string_view text) {
        sgcl_fuzz::exact in(text);
        auto r = tr::report::parse(in.view());
        if (!r) {
            check(r.error().code() == net::errc::malformed_tls_report);
            return;
        }
        string json = r->to_json();
        auto again = tr::report::parse(json);
        check(again.has_value());
        check(again->to_json() == json);
        auto third = tr::report::parse(again->to_json());
        check(third && *third == *again);
    }

    void body(std::string_view text) {
        sgcl_fuzz::exact in(text);
        auto r = tr::report::parse(in.bytes());
        check(r || r.error().code() == net::errc::malformed_tls_report);
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1) {
        return 0;
    }
    std::string_view text(reinterpret_cast<const char*>(data + 1), size - 1);
    switch (data[0] % 3) {
        case 0: record(text); break;
        case 1: report(text); break;
        case 2: body(text); break;
    }
    return 0;
}
