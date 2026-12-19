//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A secondary's reader of a zone transfer (src/net/dns_server/detail/transfer.h's
// NsTransferReader) on any stream: the first byte the mode (AXFR, IXFR from
// serial 5), the rest messages framed by their 2-byte length as over TCP,
// read where they lie in libFuzzer's own buffer. What must hold: each
// message read whole or refused, never past its end; a transfer done is
// either up to date, a whole zone that builds or is refused with a reason,
// or diffs each bracketed by its SOAs. Built with libFuzzer
// (tests/fuzz/run.sh tests/net/dns_server/fuzz/dns_transfer_fuzz.cpp) or replayed by
// the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/net/dns_server.h>
#include <src/net/dns_server/detail/transfer.h>

#include <cstdint>

namespace {
    using namespace sgcl;
    namespace nd = sgcl::net::detail;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 3) {
        return 0;
    }
    nd::NsTransferReader r;
    nd::dns_name_from_text("z.test.", r.origin);
    r.ixfr = data[0] & 1;
    r.current_serial = 5;
    r.id = uint16_t(data[1] << 8 | data[2]);
    size_t at = 3;
    auto state = nd::NsTransferReader::State::more;
    while (state == nd::NsTransferReader::State::more && size - at >= 2) {
        size_t len = size_t(data[at]) << 8 | data[at + 1];
        at += 2;
        if (size - at < len) {
            return 0;
        }
        state = r.feed(data + at, len);
        at += len;
    }
    if (state != nd::NsTransferReader::State::done) {
        return 0;
    }
    if (r.up_to_date) {
        return 0;
    }
    if (r.full) {
        tracked_ptr<nd::ZoneData> z = make_tracked<nd::ZoneData>();
        std::string why;
        nd::DnsName origin;
        nd::dns_name_from_text("z.test.", origin);
        if (nd::dns_build_zone(origin, r.records, *z, why, true)) {
            check(z->soa() != nullptr);
        } else {
            check(!why.empty());
        }
        return 0;
    }
    for (auto& [removed, added] : r.diffs) {
        check(!removed.empty() && removed.front().type == 6);
        check(!added.empty() && added.front().type == 6);
    }
    return 0;
}
