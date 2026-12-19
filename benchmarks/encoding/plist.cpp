//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// encoding::plist, Apple's property lists. Go's standard library has no
// property lists; the reference is the system's own CoreFoundation
// (CFPropertyListCreateWithData and CFPropertyListCreateData over the same
// bytes), measured by a scratch C program, not kept in the tree.
//   plist sgcl [op=parse_binary] [records=2000] [count]
//
//   parse_xml     plist::parse of the XML form
//   parse_binary  plist::parse of the binary form
//   write_xml     to_xml() of the value parsed once
//   write_binary  to_binary() of the value parsed once
//   compare       == of the value and an equal one read from its binary form
//
// The document: an array of `records` dictionaries, each with an integer, a
// string, a real, a boolean, a date, 16 bytes of data and an array of three
// strings; records 0: 511 dictionaries one inside another holding a boolean.
// Prints nanoseconds per document and megabytes of it per second.
#include <benchmarks/common.h>
#include <sgcl/encoding/plist.h>

#include <cstdlib>
#include <cstring>
#include <string>

using namespace sgcl;
using encoding::plist;

namespace {
    volatile size_t sink = 0;

    template<class F>
    double timed(long count, F&& f) {
        for (long i = 0; i < std::min(count, 3L); ++i) {
            f();
        }
        auto t0 = bench::Clock::now();
        for (long i = 0; i < count; ++i) {
            f();
        }
        return bench::seconds_since(t0) / double(count) * 1e9;
    }

    // 511 dictionaries one inside another, each the value of the key "k" of
    // the one before, the innermost holding true (DESIGN 1456: its parse goes
    // by frames), asked for as records 0
    plist deep() {
        plist v = true;
        for (int i = 1; i < 512; ++i) {
            v = plist::dictionary({{"k", v}});
        }
        return v;
    }

    plist document(int records) {
        if (records == 0) {
            return deep();
        }
        vector<plist> rows;
        for (int i = 0; i < records; ++i) {
            byte blob[16];
            for (int k = 0; k < 16; ++k) {
                blob[k] = byte(uint8_t(i * 31 + k));
            }
            const std::string n = std::to_string(i);
            rows.push_back(plist::dictionary({{"id", int64_t(i)},
                                              {"name", string("record number " + n)},
                                              {"score", double(i) * 0.25 + 0.1},
                                              {"active", i % 3 == 0},
                                              {"created", time::datetime::from_unix(1700000000 + int64_t(i) * 60, time::zone::utc())},
                                              {"blob", plist::data(span<const byte>(blob, 16))},
                                              {"tags", plist::array({"alpha", string("tag" + n), "omega"})}}));
        }
        return plist::array(rows);
    }
}

int main(int argc, char** argv) {
    const char* variant = argc > 1 ? argv[1] : "sgcl";
    const char* op = argc > 2 ? argv[2] : "parse_binary";
    if (!bench::has_variant(variant, {"sgcl"}) || !bench::has_variant(op, {"parse_xml", "parse_binary", "write_xml", "write_binary", "compare"})) {
        std::fprintf(stderr, "usage: plist sgcl [parse_xml|parse_binary|write_xml|write_binary|compare] [records] [count]\n");
        return 2;
    }
    const int records = argc > 3 ? std::atoi(argv[3]) : 2000;
    const plist doc = document(records);
    const string xml = doc.to_xml();
    const vector<byte> binary = doc.to_binary();
    const bool is_xml = !std::strcmp(op, "parse_xml") || !std::strcmp(op, "write_xml");
    const size_t bytes = is_xml ? xml.size() : binary.size();
    long count = argc > 4 ? std::atol(argv[4]) : long(400'000'000 / (bytes ? bytes : 1)) + 1;
    double ns;
    if (!std::strcmp(op, "parse_xml")) {
        ns = timed(count, [&] { sink += plist::parse(xml)->size(); });
    } else if (!std::strcmp(op, "parse_binary")) {
        ns = timed(count, [&] { sink += plist::parse(binary)->size(); });
    } else if (!std::strcmp(op, "write_xml")) {
        ns = timed(count, [&] { sink += doc.to_xml().size(); });
    } else if (!std::strcmp(op, "compare")) {
        const plist other = *plist::parse(binary);   // equal, no part of it shared with doc
        ns = timed(count, [&] { sink += doc == other; });
    } else {
        ns = timed(count, [&] { sink += doc.to_binary().size(); });
    }
    std::printf("%s op=%s records=%d bytes=%zu count=%ld ns/op=%.0f MB/s=%.0f\n", variant, op, records, bytes, count, ns, double(bytes) / ns * 1e3);
    return 0;
}
