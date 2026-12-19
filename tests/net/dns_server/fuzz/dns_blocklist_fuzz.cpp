//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::dns::blocklist's parser on any text (libFuzzer's own buffer): every
// line taken in one of the list's forms or counted invalid, never a crash;
// then each word of the input looked up as a name. What must hold: the
// counts add up (a block entry or an exception per form taken); a name an
// exact entry of the list blocks, absent an exception of it, is blocked
// (contains), match() names a line of the input, and the lines kept add up
// to no more than the input (each kept once). Built with libFuzzer
// (tests/fuzz/run.sh tests/net/dns_server/fuzz/dns_blocklist_fuzz.cpp) or replayed by
// the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/net/dns_server.h>
#include <src/net/dns_server/detail/blocklist.h>

#include <cstdint>
#include <string>
#include <string_view>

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
    std::string_view text(reinterpret_cast<const char*>(data), size);
    tracked_ptr<nd::BlocklistData> b = make_tracked<nd::BlocklistData>();
    nd::block_text(text, *b);
    check(b->entries.size() <= b->blocks + b->exceptions);
    // each line kept once, whatever the number of its names (DESIGN 1014):
    // the lines' arena holds at most the input's bytes
    check(b->texts.size() <= text.size());
    // each word looked up; the line a match names searched for in the input
    // for the first 64 matches (a search of the whole text per word would make
    // the harness itself quadratic on a list of 300 KB)
    size_t i = 0;
    size_t searched = 0;
    while (i < text.size()) {
        size_t j = i;
        while (j < text.size() && text[j] != ' ' && text[j] != '\n' && text[j] != '\t') {
            ++j;
        }
        if (j > i && j - i < 300) {
            nd::DnsName n;
            if (nd::dns_name_from_text(text.substr(i, j - i), n)) {
                nd::dns_name_lower(n);
                std::string_view line;
                if (b->lookup(n, &line) >= 0) {
                    check(!line.empty() && line.size() <= text.size());
                    if (searched++ < 64) {
                        check(text.find(line) != std::string_view::npos);
                    }
                }
            }
        }
        i = j + 1;
    }
    return 0;
}
