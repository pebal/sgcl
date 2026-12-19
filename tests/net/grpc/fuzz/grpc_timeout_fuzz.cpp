//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::grpc's grpc-timeout both ways on any bytes: what parse_timeout takes
// is 1 to 8 digits and a unit of H M S m u n, and is not negative; written
// again (encode_timeout) it is at most 9 characters, parses, and is never
// shorter than what was read (rounded up only); and a span made of the input's
// first eight bytes (any nanoseconds) written and read back is at least itself.
#include <sgcl/net/grpc.h>

#include <cstdint>
#include <cstring>
#include <string_view>

namespace {
    using namespace sgcl;
    namespace gd = sgcl::net::grpc::detail;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    bool valid(std::string_view s) {
        if (s.size() < 2 || s.size() > 9) {
            return false;
        }
        for (size_t i = 0; i + 1 < s.size(); ++i) {
            if (s[i] < '0' || s[i] > '9') {
                return false;
            }
        }
        return std::string_view("HMSmun").find(s.back()) != std::string_view::npos;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    const std::string_view s(reinterpret_cast<const char*>(data), size);   // libFuzzer's bytes, read where they lie
    auto d = gd::parse_timeout(s);
    check(bool(d) == valid(s));
    if (d) {
        check(*d >= duration::zero());
        auto text = gd::encode_timeout(*d);
        check(text.size() >= 2 && text.size() <= 9 && valid(text.as_string_view()));
        auto back = gd::parse_timeout(text.as_string_view());
        check(back && *back >= *d);
    }
    if (size >= 8) {
        int64_t ns;
        std::memcpy(&ns, data, 8);
        if (ns > 0) {
            duration span{std::chrono::nanoseconds(ns)};
            auto text = gd::encode_timeout(span);
            auto back = gd::parse_timeout(text.as_string_view());
            check(back && *back >= span);
        }
    }
    return 0;
}
