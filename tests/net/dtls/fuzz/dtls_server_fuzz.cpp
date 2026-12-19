//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A DTLS server's engine (src/net/tls/detail/dtls.h) fed a first datagram
// and then any datagrams; the first byte picks the server's settings (the
// TLS harnesses' modes: P-256 alone, tickets, a client certificate
// required, 1.2 beside 1.3), the rest is datagrams (a 2-byte length each).
// The cookie jar is the tests' (a tag and the info): the fuzzer can make a
// cookie the server takes, so the second hello's restored transcript is
// reached. What must hold:
//
// - a first datagram answered statelessly writes its reply (a
//   HelloVerifyRequest or HelloRetryRequest in one plaintext record of epoch
//   0, of the hello's record number) and nothing else; one refused writes
//   nothing (no alert to an address not proven), but for DTLS 1.3's invalid
//   cookie: its illegal_parameter alert alone, one plaintext record of epoch
//   0 and of the hello's record number (RFC 9147 §5.1; DESIGN 1085 E1);
// - every datagram written is within the MTU and its records frame;
// - it never counts itself established without a client's Finished.
//
// Built with libFuzzer (tests/fuzz/run.sh tests/net/dtls/fuzz/dtls_server_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <src/net/tls/detail/dtls_record.h>
#include <tests/net/dtls/fuzz/dtls_fuzz_common.h>

using namespace dtls_fuzz;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1) {
        return 0;
    }
    const td::ServerSettings settings = server(uint8_t(data[0] & 15));
    td::DtlsParams params;
    auto all = datagrams(data + 1, size - 1);
    if (all.empty()) {
        return 0;
    }
    td::DtlsEngine e(settings, params);
    const bool ok = e.first_datagram(all[0].data(), all[0].size(), 1000000000);
    if (!ok) {
        if (!e.out.empty()) {   // the alert of an invalid cookie: fatal illegal_parameter, nothing else
            check(e.out.size() == 1);
            size_t at = 0, first_at = 0;
            td::DtlsRecord r, first;
            check(td::dtls_next_record(e.out[0].data(), e.out[0].size(), at, 0, r) && r.form == td::DtlsRecord::Form::plain && r.epoch == 0 && r.type == 21);
            check(at == e.out[0].size() && r.body_size == 2 && r.body[0] == 2 && r.body[1] == 47);
            check(td::dtls_next_record(all[0].data(), all[0].size(), first_at, 0, first) && first.seq == r.seq);
        }
        return 0;
    }
    check_out(e, params.mtu);
    if (e.stateless()) {
        check(e.out.size() == 1);
        size_t at = 0;
        td::DtlsRecord r, first;
        size_t first_at = 0;
        check(td::dtls_next_record(e.out[0].data(), e.out[0].size(), at, 0, r) && r.form == td::DtlsRecord::Form::plain && r.epoch == 0 && r.type == 22);
        check(td::dtls_next_record(all[0].data(), all[0].size(), first_at, 0, first) && first.seq == r.seq);
        check(at == e.out[0].size());
        return 0;
    }
    e.out.clear();
    for (size_t i = 1; i < all.size(); ++i) {
        e.datagram(all[i].data(), all[i].size(), 1000000000 + int64_t(i));
        check_out(e, params.mtu);
        e.out.clear();
        check(e.status() != td::DtlsStatus::established && e.status() != td::DtlsStatus::closed);
    }
    return 0;
}
