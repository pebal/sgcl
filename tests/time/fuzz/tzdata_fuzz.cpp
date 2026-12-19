//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The tz database built in (sgcl/time/tzdata.h) and the rule of a Windows
// zone on any bytes. The first byte picks the path. What must hold:
//   - a name looked up in the built-in database is an error, or a zone of
//     that name whose state at any instant has an offset within 26 hours;
//     the lookup finds exactly the names of the table;
//   - the TZ string made of any DYNAMIC_TIME_ZONE_INFORMATION (the bytes
//     are its fields) is either refused by from_posix or a zone whose
//     offsets are within 26 hours and whose transitions ascend.
// Built with libFuzzer (tests/fuzz/run.sh tests/time/fuzz/tzdata_fuzz.cpp) or
// replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <src/time/detail/win_zone.h>
#include <sgcl/time/time.h>
#include <sgcl/time/tzdata.h>
#include <tests/fuzz/input.h>

#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

namespace {
    using namespace sgcl;
    using access = time::detail::ZoneAccess;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    void zone_ok(const time::zone& z, int64_t from) {
        const auto& d = access::data(z);
        int64_t t = from;
        for (int i = 0; i < 64; ++i) {
            auto s = access::state_at(d, t);
            check(s.offset > -26 * 3600 && s.offset < 26 * 3600);
            auto next = access::next_change(d, t);
            if (!next) {
                break;
            }
            check(*next > t);
            t = *next;
        }
    }

    void name(std::string_view in, int64_t at) {
        sgcl_fuzz::exact part(in);
        std::string_view n(part.data(), in.size());
        const auto* found = time::detail::tzdata::find(n);
        bool listed = false;
        for (const auto& e : time::detail::tzdata::Names) {
            listed |= std::string_view(e.name) == n;
        }
        check((found != nullptr) == listed);
        auto z = time::detail::tzdata::load(string(n));
        check(z.has_value() == listed);
        if (z) {
            check(std::string_view((*z)->name) == n);
            zone_ok(access::make(**z), at);
        }
    }

    void windows(const uint8_t* p, size_t n) {
        time::detail::win::DynamicZoneInformation info{};
        size_t take = n < sizeof(info) ? n : sizeof(info);
        std::memcpy(&info, p, take);
        // biases of the registry are minutes within a day
        info.bias %= 1440;
        info.standard_bias %= 1440;
        info.daylight_bias %= 1440;
        std::string rule = time::detail::win::rule_of(info);
        std::string key = time::detail::win::key_of(info);
        check(key.size() <= 128);
        auto z = time::zone::from_posix(string(rule));
        if (z) {
            zone_ok(*z, 0);
        }
        (void)time::detail::iana_of_windows(key);
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size == 0) {
        return 0;
    }
    std::string_view in(reinterpret_cast<const char*>(data) + 1, size - 1);
    if (data[0] & 1) {
        windows(data + 1, size - 1);
    } else {
        int64_t at = (int64_t(data[0]) - 128) * 40000000;
        name(in, at);
    }
    return 0;
}
