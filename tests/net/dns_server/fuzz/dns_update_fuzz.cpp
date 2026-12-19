//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// DNS UPDATE (RFC 2136) of a name_server on any message (forced to opcode
// 5, the zone section's question as it comes): the prerequisites, the
// prescan and the updates of src/net/dns_server/detail/update.h over a primary
// zone, from a copy of libFuzzer's buffer the size of the input. What must
// hold: a response always, the zone afterwards a zone (one SOA at its apex,
// the serial raised when a new version was made and only then), never a
// crash. Built with
// libFuzzer (tests/fuzz/run.sh tests/net/dns_server/fuzz/dns_update_fuzz.cpp) or
// replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/net/dns_server.h>
#include <src/net/dns_server/detail/faces.h>
#include <src/net/dns_server/detail/transfer.h>
#include <src/net/dns_server/detail/update.h>

#include <cstdint>
#include <cstdlib>
#include <algorithm>

namespace {
    using namespace sgcl;
    namespace nd = sgcl::net::detail;
    using dns = sgcl::net::dns;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 12 || size > 65535) {   // a DNS message's most (over TCP)
        return 0;
    }
    // the message in a malloc'd buffer of exactly its size, its opcode set to UPDATE
    uint8_t* m = static_cast<uint8_t*>(std::malloc(size));
    std::copy(data, data + size, m);
    m[2] = uint8_t((m[2] & 0x87) | (5 << 3));
    m[2] &= 0x7F;   // a query, not a response
    tracked_ptr<nd::NsState> st = make_tracked<nd::NsState>();
    dns::zone z = dns::zone::parse("$ORIGIN dyn.test.\n@ 60 SOA ns h 10 1 1 600 60\n@ 60 NS ns\nns 60 A 192.0.2.1\nold 60 A 192.0.2.5\nold 60 TXT \"x\"\n").value();
    nd::DnsName lower;
    nd::dns_name_from_text("dyn.test.", lower);
    {
        std::lock_guard g(st->m);
        nd::ns_publish_view(*st, lower, net::ip_set(), true, z, make_tracked<nd::NsZoneMeta>());
    }
    tracked_ptr<nd::NsSettings> cfg = make_tracked<nd::NsSettings>();
    cfg->update_clients = net::ip_set(string("0.0.0.0/0"));
    nd::NsFaceInfo face;
    face.transport = 1;
    face.client = net::endpoint(net::ip_address::v4(127, 0, 0, 1), 5353);
    uint8_t out[1024];
    size_t got = 0;
    nd::NsQueryContext qc;
    nd::DnsRequest q;
    auto next = nd::ns_handle(st, cfg, face, m, size, out, sizeof out, got, qc, q);
    if (next == nd::NsNext::update) {
        tracked_ptr<nd::NsJob> j = nd::ns_job(st, cfg, q, qc);
        size_t n = nd::ns_update(j).wait();
        check(n >= 12 || n == 0);
        tracked_ptr<nd::NsZoneSet> zones = st->zones.load();
        const nd::NsView* v = zones->exact(lower);
        check(v && v->zone);
        const nd::ZoneData& after = *nd::ZoneAccess::data(v->zone);
        check(after.soa() != nullptr);
        const bool replaced = !(v->zone == z);
        check(replaced ? nd::ns_serial_after(after.serial, 10) : after.serial == 10);
    }
    std::free(m);
    return 0;
}
