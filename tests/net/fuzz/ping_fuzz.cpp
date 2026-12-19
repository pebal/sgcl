//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::ping's reader of what an ICMP socket receives, on any bytes
// (libFuzzer's own): the first byte picks IPv4 or IPv6 and a datagram or a
// raw socket, the next two the sequence of the echo sent; its cookie and
// its target (192.0.2.1, 2001:db8::1) are the fixed ones below. What must
// hold: a reply taken has the sequence and the cookie, a size within the
// datagram; an error taken quotes an echo request of ours to the target (the
// quoted destination checked here on its own); nothing is read past the bytes.
// Built with libFuzzer (tests/fuzz/run.sh tests/net/fuzz/ping_fuzz.cpp) or
// replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/net/ping.h>

#include <cstdint>

namespace {
    namespace nd = sgcl::net::detail;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    const uint8_t Cookie[8] = {1, 2, 3, 4, 5, 6, 7, 8};
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 3) {
        return 0;
    }
    bool v4 = data[0] & 1;
    bool raw = data[0] & 2;
    uint16_t seq = uint16_t(data[1] << 8 | data[2]);
    const uint8_t* p = data + 3;
    size_t n = size - 3;
    const sgcl::net::ip_address target = v4 ? sgcl::net::ip_address::v4(192, 0, 2, 1) : sgcl::net::ip_address("2001:db8::1");
    auto seen = nd::ping_parse(p, n, v4, raw, 0x1234, seq, Cookie, target);
    check(seen.bytes <= n);
    if (seen.kind == nd::PingSeen::kind::unreachable || seen.kind == nd::PingSeen::kind::exceeded) {
        size_t head = n - seen.bytes;
        const uint8_t* orig = p + head + 8;   // the datagram quoted: its destination read here, not by the matcher
        const uint8_t* q = nd::ping_quoted_echo(orig, seen.bytes - 8, v4, raw, 0x1234, seq, Cookie, target);
        check(q != nullptr && q[0] == (v4 ? 8 : 128) && uint16_t(q[6] << 8 | q[7]) == seq);
        if (v4) {
            check(seen.bytes - 8 >= 20 && orig[16] == 192 && orig[17] == 0 && orig[18] == 2 && orig[19] == 1);
        } else {
            static const uint8_t Want[16] = {0x20, 0x01, 0x0d, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
            check(seen.bytes - 8 >= 40);
            for (int i = 0; i < 16; ++i) {
                check(orig[24 + i] == Want[i]);
            }
        }
    }
    if (seen.kind == nd::PingSeen::kind::reply) {
        size_t head = n - seen.bytes;
        const uint8_t* icmp = p + head;
        check(uint16_t(icmp[6] << 8 | icmp[7]) == seq);
        for (int i = 0; i < 8; ++i) {
            check(icmp[8 + i] == Cookie[i]);
        }
    }
    return 0;
}
