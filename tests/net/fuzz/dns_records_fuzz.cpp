//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::dns's DNSSEC and DANE records read from any presentation text:
// dnskey::of, ds::of and tlsa::of of a record whose data is the input (the
// first byte picks the type). What must hold: a value that reads writes back
// (to_record) to a record that reads to the same value (read(write(x)) ==
// x); a DNSKEY's key tag is the same of both; a TLSA of a digest has its
// digest's length.
//
// Built with libFuzzer (tests/fuzz/run.sh tests/net/fuzz/dns_records_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/net/dns.h>
#include <sgcl/net/dns_server.h>

#include <cstdint>
#include <cstdlib>
#include <string>

namespace {
    using namespace sgcl;
    using net::dns;

    void check(bool ok) {
        if (!ok) {
            std::abort();
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1 || size > 65536) {
        return 0;
    }
    const string text(std::string_view(reinterpret_cast<const char*>(data + 1), size - 1));
    switch (data[0] % 3) {
        case 0: {
            auto k = dns::dnskey::of(dns::record{"example.", dns::type::dnskey, 60, text});
            if (k) {
                auto back = dns::dnskey::of(k->to_record("example.", 60));
                check(back && *back == *k && back->key_tag() == k->key_tag());
            }
            break;
        }
        case 1: {
            auto d = dns::ds::of(dns::record{"example.", dns::type::ds, 60, text});
            if (d && !d->digest.empty()) {
                auto back = dns::ds::of(d->to_record("example.", 60));
                check(back && *back == *d);
            }
            break;
        }
        default: {
            auto t = dns::tlsa::of(dns::record{"_443._tcp.example.", dns::type::tlsa, 60, text});
            if (t) {
                check(t->matching != dns::tlsa_matching::sha256 || t->data.size() == 32);
                check(t->matching != dns::tlsa_matching::sha512 || t->data.size() == 64);
                if (!t->data.empty()) {
                    auto back = dns::tlsa::of(t->to_record("_443._tcp.example.", 60));
                    check(back && *back == *t);
                }
            }
            break;
        }
    }
    return 0;
}
