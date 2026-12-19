//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The record data codecs (src/net/dns_server/detail/rdata.h) on any bytes: the
// first two the type, the rest a record's data in wire form, from
// libFuzzer's own buffer. What must hold: data that fits its type's layout
// is written in presentation form and read back to the same bytes
// (byte-exact); data that does not is refused by the check and by the
// writer alike; the presentation text of the generic form (\#) reads back
// too; the canonical form keeps the length. Built with libFuzzer
// (tests/fuzz/run.sh tests/net/dns_server/fuzz/dns_rdata_fuzz.cpp) or replayed by the
// library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/net/dns_server.h>
#include <src/net/dns_server/detail/master_file.h>

#include <cstdint>
#include <string>
#include <vector>

namespace {
    namespace nd = sgcl::net::detail;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    // A known type from the input's first bytes most of the time, any type else
    uint16_t type_of(const uint8_t* d) {
        const uint16_t known[] = {1, 2, 5, 6, 12, 13, 15, 16, 17, 28, 29, 33, 35, 37, 39, 43, 44, 45, 46, 47, 48, 49, 50, 51, 52, 53, 59, 60, 61, 62, 63, 64, 65, 99, 108, 109, 256, 257};
        if (d[0] & 0x80) {
            return uint16_t(d[0] << 8 | d[1]);
        }
        return known[d[1] % (sizeof known / sizeof known[0])];
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 2 || size > 65535 + 2) {
        return 0;
    }
    const uint16_t type = type_of(data);
    const uint8_t* p = data + 2;
    const size_t n = size - 2;
    const bool fits = nd::dns_rdata_check(type, p, n);
    std::string text;
    const bool written = nd::dns_rdata_to_text(type, p, n, text);
    if (type == 29) {
        check(!written || fits);   // LOC: its own writer checks its own layout
    } else {
        check(written == fits || !nd::dns_layout(type));
    }
    if (!written) {
        return 0;
    }
    // read back
    std::vector<nd::DnsToken> tokens;
    std::string error;
    nd::DnsLexer lex(text);
    nd::DnsLine line;
    while (lex.next(line, error)) {
        tokens.insert(tokens.end(), line.tokens.begin(), line.tokens.end());
    }
    check(error.empty());
    nd::DnsBytes back;
    nd::DnsName root;
    bool read = nd::dns_rdata_from_text(type, tokens.data(), tokens.size(), root, back, error);
    if (type == 29) {
        // LOC's text rounds sizes to their mantissa and exponent: read, not byte-exact
        check(read);
        return 0;
    }
    check(read);
    check(back.size() == n && std::equal(back.begin(), back.end(), p));
    nd::DnsBytes canonical;
    nd::dns_rdata_canonical(type, p, n, canonical);
    check(canonical.size() == n);
    return 0;
}
