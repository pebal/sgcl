//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A DTLS client's engine (src/net/tls/detail/dtls.h) fed any datagrams
// after its first flight; the first byte picks 1.3 alone or 1.3 with 1.2,
// the rest is datagrams (a 2-byte length each), the time moved past the
// retransmission timer between some. What must hold:
//
// - every datagram it writes is within the MTU and its records frame;
// - it never counts itself established without a server's Finished: an
//   engine fed bytes nobody signed stays handshaking or failed;
// - the timer's deadline is in the future of the time given, or none.
//
// Built with libFuzzer (tests/fuzz/run.sh tests/net/dtls/fuzz/dtls_client_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <src/net/tls/detail/dtls_record.h>
#include <tests/net/dtls/fuzz/dtls_fuzz_common.h>

using namespace dtls_fuzz;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1) {
        return 0;
    }
    const td::ClientSettings settings13 = client(false);
    const td::ClientSettings settings12 = client(true);
    td::DtlsParams params;
    params.mtu = 400 + (data[0] >> 1) * 4;
    td::DtlsEngine e(data[0] & 1 ? settings12 : settings13, params);
    int64_t now = 1000000000;
    e.start(now);
    check_out(e, params.mtu);
    e.out.clear();
    size_t i = 0;
    for (const auto& d : datagrams(data + 1, size - 1)) {
        e.datagram(d.data(), d.size(), now);
        check_out(e, params.mtu);
        e.out.clear();
        check(e.status() != td::DtlsStatus::established && e.status() != td::DtlsStatus::closed);
        if (++i % 3 == 0 && e.deadline()) {
            now = e.deadline();
            e.timer(now);
            check_out(e, params.mtu);
            e.out.clear();
        }
        check(e.deadline() == 0 || e.deadline() > now);
    }
    return 0;
}
