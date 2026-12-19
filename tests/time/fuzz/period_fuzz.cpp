//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// ISO 8601's periods and intervals (sgcl/time/period.h) on any bytes. The
// first byte picks the path and seeds the dates. What must hold:
//   - a period read is written as a text that reads back to the same
//     fields, and that text is written the same again; an error's byte is
//     inside the text;
//   - a date plus a period read, and the period between two dates drawn from
//     the input, lead where they say: d + between(d, e) == e, the fields of
//     one sign; the same for datetimes in Europe/Warsaw;
//   - an interval read starts no later than it ends, and its text reads back
//     to the same instants.
// Built with libFuzzer (tests/fuzz/run.sh tests/time/fuzz/period_fuzz.cpp) or
// replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/time/time.h>
#include <tests/fuzz/input.h>

#include <cstdint>
#include <cstring>
#include <string_view>

namespace {
    using namespace sgcl;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    void period_path(std::string_view in, uint64_t seed) {
        auto p = time::detail::PeriodReader(in, 0).read();
        if (!p) {
            check(p.error().offset() <= in.size());
            return;
        }
        string once = p->to_string();
        auto back = time::period::parse(once);
        check(back.has_value());
        check(*back == *p);
        check(back->to_string() == once);
        // arithmetic leads where it says
        time::date d = time::date(1970, 1, 1).add_days(int(int64_t(seed % 2000000) - 1000000));
        time::date e = d + *p;
        time::period q = time::between(d, e);
        check(d + q == e);
        check(q.normalized() == q);
        (void)(*p * 3);
        (void)(-*p);
        (void)p->normalized();
        if (p->years() > -3000 && p->years() < 3000) {
            time::zone warsaw("Europe/Warsaw");
            time::datetime t = time::datetime::from_unix(int64_t(seed % 4000000000) - 1000000000, warsaw);
            time::datetime u = t + *p;
            time::period r = time::between(t, u);
            check(t + r == u);
        }
    }

    void interval_path(std::string_view in) {
        auto i = time::detail::read_interval(in);
        if (!i) {
            check(i.error().offset() <= in.size());
            return;
        }
        check(!(i->end() < i->start()));
        auto back = time::interval::parse(i->to_string());
        check(back.has_value());
        check(*back == *i);
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size == 0) {
        return 0;
    }
    sgcl_fuzz::exact part(data + 1, size - 1);
    std::string_view in(part.data(), size - 1);
    uint64_t seed = uint64_t(data[0]) * 0x9e3779b97f4a7c15ull;
    if (data[0] & 1) {
        interval_path(in);
    } else {
        period_path(in, seed);
    }
    return 0;
}
