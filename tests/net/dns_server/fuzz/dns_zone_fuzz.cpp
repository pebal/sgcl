//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::dns::zone::parse on any text (libFuzzer's own buffer as the text's
// bytes, nothing past them read). What must hold: a zone or an error, never
// a crash; a zone's master file (to_string) parses again into the same
// records, and its records() each read back by record::parse; a zone has
// one SOA at its apex. The texts the library writes (the zone's twice, each
// record's) are its output (sgcl_fuzz::output): a name of 255 bytes is
// written whole on every line, so the input does not bound them (a long
// origin, \DDD escapes; tests/fuzz/memory_bounds.txt, DESIGN 921). Built
// with libFuzzer (tests/fuzz/run.sh tests/net/dns_server/fuzz/dns_zone_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/net/dns_server.h>
#include <src/net/dns_server/detail/zone_index.h>
#include <tests/fuzz/memory.h>

#include <cstdint>
#include <string>
#include <string_view>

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
    // the parser reads a view of the input itself: the zone's own state is
    // made of what it read, the input never copied into a managed buffer first
    std::string_view text(reinterpret_cast<const char*>(data), size);
    nd::DnsMasterState st;
    nd::dns_name_from_text("fuzz.test.", st.origin);
    st.has_origin = true;
    st.max_generated = 16384;   // dns::zone::options::max_generated, lowered as for a text from outside (memory_bounds.txt)
    nd::DnsZoneRecords records;
    std::string why;
    if (!nd::dns_parse_master(text, st, records, why)) {
        return 0;
    }
    // every record built (the memory measured whole: memory_bounds.txt), the
    // parsed list handed over, not copied
    tracked_ptr<nd::ZoneData> z = make_tracked<nd::ZoneData>();
    nd::DnsName origin;
    nd::dns_name_from_text("fuzz.test.", origin);
    if (!nd::dns_build_zone(origin, std::move(records), *z, why)) {
        return 0;
    }
    check(z->soa() != nullptr);
    dns::zone zone = nd::ZoneAccess::make(z);
    string master = zone.to_string();
    sgcl_fuzz::output(master.size());
    {
        auto again = dns::zone::parse(master);
        check(bool(again));
        check(again->size() == zone.size());
        sgcl_fuzz::output(master.size());
        check(again->to_string() == master);
    }
    for (auto& r : zone.records()) {
        string text = r.to_string();
        sgcl_fuzz::output(text.size());
        auto line = dns::record::parse(text);
        check(bool(line));
        check(line->data == r.data);
    }
    return 0;
}
