//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Proactive negotiation on any fields: Accept, Accept-Language and
// Accept-Encoding of the input (split at newlines: the first byte chooses
// how many fields of each name), against fixed offers. What must hold:
//   - never a crash; every field's bytes read in place (malloc'd copies of
//     their exact sizes: ASan sees a read past one);
//   - request::accepts and accepts_language give one of the offers or "";
//     best_media/best_language an index of them or -1;
//   - a field past 8 KiB is as none: the first offer;
//   - accepts_languages (basic filtering) a subset of the offers, each once;
//   - the coding chosen is one the file has and the field takes with q > 0
//     (CodingWeights::acceptable), or identity;
//   - the result does not depend on the offers' storage (string and
//     string_view offers agree).
// Built with libFuzzer (tests/fuzz/run.sh tests/net/http/fuzz/accept_fuzz.cpp)
// or the library's own driver.
#include <sgcl/net/http/http.h>
#include <src/net/http/detail/negotiate.h>

#include <cstdint>
#include <string>
#include <string_view>

namespace {
    using namespace sgcl;
    namespace http = sgcl::net::http;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    using namespace http::detail;
    if (size < 1) {
        return 0;
    }
    const uint8_t choice = data[0];
    std::string_view rest(reinterpret_cast<const char*>(data + 1), size - 1);
    http::headers h;
    const char* names[3] = {"Accept", "Accept-Language", "Accept-Encoding"};
    int field = 0;
    size_t accept_bytes = 0;
    bool any_accept = false;
    while (!rest.empty()) {
        const size_t nl = rest.find('\n');
        const std::string_view line = rest.substr(0, nl);
        rest = nl == std::string_view::npos ? std::string_view() : rest.substr(nl + 1);
        const int which = (choice >> (2 * (field % 4))) % 3;
        if (which == 0) {
            accept_bytes += line.size();
            any_accept = true;
        }
        h.add(names[which], string(line));
        ++field;
    }
    static constexpr std::string_view views[5] = {"text/html", "application/json", "text/plain;format=flowed", "image/*", "*/*"};
    const string strings[5] = {string(views[0]), string(views[1]), string(views[2]), string(views[3]), string(views[4])};
    const int a = best_media(h, views, 5);
    const int b = best_media(h, strings, 5);
    check(a == b && a >= -1 && a < 5);
    if (!any_accept || accept_bytes > AcceptFieldMax) {
        check(a == 0);
    }
    const string langs[4] = {string("en"), string("en-GB"), string("pl"), string("zh-Hant-TW")};
    const int l = best_language(h, langs, 4);
    check(l >= -1 && l < 4);
    // basic filtering: a subset of the offers, each once, in no order the
    // offers' indices repeat
    int idx[256];
    const int nf = best_languages(h, langs, 4, idx);
    check(nf >= 0 && nf <= 4);
    bool seen[4] = {};
    for (int i = 0; i < nf; ++i) {
        check(idx[i] >= 0 && idx[i] < 4 && !seen[idx[i]]);
        seen[idx[i]] = true;
    }
    const CodingWeights w = coding_weights(h);
    for (unsigned avail = 0; avail < 8; ++avail) {
        const unsigned c = choose_coding(w, avail);
        check(c == 0 || ((c & avail) && (c & w.acceptable) && (c == CodingBr || c == CodingZstd || c == CodingGzip)));
        check(c == best_coding(h, avail));
    }
    auto r = http::test_request("GET", "/");
    for (auto [n, v] : h) {
        r.headers().add(n, v);
    }
    const string chosen = r.accepts(vector<string>(strings, strings + 5));
    check(chosen.empty() ? a < 0 : chosen == strings[a]);
    return 0;
}
