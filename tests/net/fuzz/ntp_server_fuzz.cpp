//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::ntp::server's answer to any datagram (libFuzzer's own buffer, its end
// the input's): the first 4 bytes the server's settings (stratum,
// unsynchronized, root delay and dispersion in milliseconds), the rest the
// datagram. What must hold: an answer exactly for a client's request (48
// bytes or more, mode 3, version 1 to 4), of 48 bytes, the version echoed,
// mode 4; and the module's own client takes it as the answer to that
// request (its originate the request's transmit), with the stratum held to
// 1..15, or refuses it as unsynchronized when the settings say so. Built with libFuzzer (tests/fuzz/run.sh
// tests/net/fuzz/ntp_server_fuzz.cpp) or replayed by the library's own
// driver (tests/fuzz/driver.cpp).
#include <sgcl/net/ntp.h>

#include <cstdint>

namespace {
    using namespace sgcl;
    namespace nd = sgcl::net::ntp::detail;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 4) {
        return 0;
    }
    nd::NtpServerSettings s;
    s.stratum = int(int8_t(data[0]));
    s.unsynchronized = (data[1] & 1) != 0;
    s.root_delay = int64_t(data[2]) * millisecond;
    s.root_dispersion = int64_t(data[3]) * millisecond;
    s.reference_id = (data[1] & 2) ? string("192.0.2.1") : string("GPS");
    const uint8_t* in = data + 4;
    const size_t n = size - 4;
    const int64_t t2 = int64_t(1700000000) * 1000000000 + int64_t(data[2]) * 1000;
    uint8_t out[48];
    const size_t got = nd::ntp_answer(in, n, out, s, t2, t2 + 500);
    const bool request = n >= 48 && (in[0] & 7) == 3 && ((in[0] >> 3) & 7) >= 1 && ((in[0] >> 3) & 7) <= 4;
    check(got == (request ? 48u : 0u));
    if (!got) {
        return 0;
    }
    check(((out[0] >> 3) & 7) == ((in[0] >> 3) & 7) && (out[0] & 7) == 4);
    const uint64_t transmit = nd::ntp_u64(in + 40);
    auto r = nd::ntp_read(out, got, transmit, t2 - 1000, t2 + 2000, string("fuzz"));
    if (s.unsynchronized) {
        check(!r && r.error().code() == net::ntp::errc::unsynchronized);
        return 0;
    }
    check(bool(r));
    check(r->stratum >= 1 && r->stratum <= 15);
    check(r->version == ((in[0] >> 3) & 7));
    check(r->delay.nanoseconds() >= 0);
    return 0;
}
