//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// MTA-STS (RFC 8461) on any bytes; the first byte picks what the rest is:
//   0  a TXT record of _mta-sts: one that parses writes itself back to the
//      same record; a failure is malformed_mta_sts
//   1  a policy file: one that parses writes itself back to the same
//      policy, its mx patterns each match a host built from them, an
//      empty host never matches
// The parsers read a malloc'd block of exactly the input's bytes: a read
// past the end is ASan's to see. Built with libFuzzer
// (tests/fuzz/run.sh tests/net/fuzz/mta_sts_fuzz.cpp) or replayed by the
// library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/net/mta_sts.h>
#include <tests/fuzz/input.h>

#include <cstdint>
#include <string>
#include <string_view>

namespace {
    using namespace sgcl;
    namespace ms = sgcl::net::mta_sts;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    void record(std::string_view text) {
        sgcl_fuzz::exact in(text);
        auto r = ms::detail::sts_record_parse(in.view());
        if (!r) {
            check(r.error().code() == net::errc::malformed_mta_sts);
            return;
        }
        auto again = ms::record::parse(r->to_string());
        check(again && *again == *r);
    }

    void policy(std::string_view text) {
        sgcl_fuzz::exact in(text);
        auto p = ms::detail::sts_policy_parse(in.view());
        if (!p) {
            check(p.error().code() == net::errc::malformed_mta_sts);
            return;
        }
        auto again = ms::policy::parse(p->to_string());
        check(again && *again == *p);
        for (auto& m : p->mx) {
            std::string host(m.as_string_view());
            if (host.starts_with("*.")) {
                host = "a" + host.substr(1);
            }
            check(p->matches(string(host)));
        }
        check(!p->matches("") && !p->matches("."));
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1) {
        return 0;
    }
    std::string_view text(reinterpret_cast<const char*>(data + 1), size - 1);
    switch (data[0] % 2) {
        case 0: record(text); break;
        case 1: policy(text); break;
    }
    return 0;
}
