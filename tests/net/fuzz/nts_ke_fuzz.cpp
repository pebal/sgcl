//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The NTS-KE record streams (RFC 8915 §4) of net::ntp: any bytes read as a
// server's response by the client's reader and as a client's request by the
// server's. What must hold:
//
// - the record walk stays inside the input, and nts_ke_end is 0 or the end
//   of a whole End of Message record, never past the input; the walk of
//   the input given in parts (cut where its first byte says, as a stream
//   read in small reads) finds the same end as the walk of it whole, its
//   resume point never moving back or past what was given;
// - a response read: an AEAD of those offered, one to eight cookies, each
//   1..NtsMaxCookie bytes; written back as records and read again, the same
//   result (read(write(x)) == x), and its end found at its last byte;
// - a request read: the AEAD 0, 15 or 30, an error code -1, 0 or 1; a
//   request the reader takes, written back by the client's writer with the
//   AEAD chosen, reads to the same choice.
//
// Built with libFuzzer (tests/fuzz/run.sh tests/net/fuzz/nts_ke_fuzz.cpp) or
// replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <src/net/detail/nts.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <string>

namespace {
    namespace nd = sgcl::net::ntp::detail;

    void check(bool ok) {
        if (!ok) {
            std::abort();
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    size_t at = 0;
    nd::NtsKeRecord r;
    size_t records = 0;
    while (nd::nts_ke_next(data, size, at, r)) {
        check(at <= size && r.body >= data && r.body + r.size <= data + size);
        ++records;
    }
    const size_t end = nd::nts_ke_end(data, size);
    check(end <= size);
    if (end) {
        check(end >= 4 && (data[end - 4] & 0x7F) == 0 && data[end - 3] == 0 && data[end - 2] == 0 && data[end - 1] == 0);
    }
    {
        const size_t step = size ? size_t(data[0] % 13) + 1 : 1;
        size_t from = 0, found = 0;
        for (size_t have = std::min(step, size);; have = std::min(have + step, size)) {
            const size_t before = from;
            found = nd::nts_ke_end(data, have, from);
            check(from >= before && from <= have);
            if (found || have == size) {
                break;
            }
        }
        check(found == end);
    }
    const std::vector<uint16_t> offered = {nd::NtsAeadSivCmac256, nd::NtsAeadGcmSiv128};
    auto res = nd::nts_ke_read_response(data, size, offered);
    if (res) {
        check(res->aead == 15 || res->aead == 30);
        check(!res->cookies.empty() && res->cookies.size() <= nd::NtsCookiesHeld);
        for (auto& c : res->cookies) {
            check(!c.empty() && c.size() <= nd::NtsMaxCookie);
        }
        std::string w;
        nd::nts_ke_put16(w, true, nd::NtsKeNextProtocol, nd::NtsProtocolNtpv4);
        nd::nts_ke_put16(w, true, nd::NtsKeAead, res->aead);
        if (!res->server.empty()) {
            nd::nts_ke_put(w, true, nd::NtsKeServer, res->server.data(), res->server.size());
        }
        if (res->port) {
            nd::nts_ke_put16(w, true, nd::NtsKePortRecord, res->port);
        }
        for (auto& c : res->cookies) {
            nd::nts_ke_put(w, false, nd::NtsKeCookie, c.data(), c.size());
        }
        nd::nts_ke_put(w, true, nd::NtsKeEnd, nullptr, 0);
        const auto* p = reinterpret_cast<const uint8_t*>(w.data());
        check(nd::nts_ke_end(p, w.size()) == w.size());
        auto again = nd::nts_ke_read_response(p, w.size(), offered);
        check(bool(again));
        check(again->aead == res->aead && again->cookies == res->cookies && again->server == res->server && again->port == res->port);
    }
    auto req = nd::nts_ke_read_request(data, size);
    check(req.aead == 0 || req.aead == 15 || req.aead == 30);
    check(req.error >= -1 && req.error <= 1);
    if (req.error < 0 && req.ntpv4 && req.aead) {
        std::string w = nd::nts_ke_request({req.aead});
        auto again = nd::nts_ke_read_request(reinterpret_cast<const uint8_t*>(w.data()), w.size());
        check(again.error < 0 && again.ntpv4 && again.aead == req.aead);
    }
    (void)records;
    return 0;
}
