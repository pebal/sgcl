//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// encoding::json_schema on any schema and any instance. The input is the
// schema's text, a zero byte, the instance's text; the first byte picks the
// options. What must hold: a schema compiled answers valid exactly when
// validate gives nothing, unless the work budget stopped validate (its last
// violation, the only one of limit_exceeded naming the budget: validate
// walks a failing branch to its end where valid leaves it at its first
// failure, so it may spend more); max_violations' stop comes only past the
// violations no applicator can drop any more (DESIGN 955), on a value valid
// refuses too. Every violation's locations are a JSON Pointer (empty or
// starting with '/') and an absolute URI with a fragment, and nothing
// faults; a schema refused is refused with an error. The depth is kept
// small: nested applicators multiply the work. The violations are the
// library's output (a subschema each that fails, its paths and message tens
// of bytes; 100 at most and the stop): their texts' bytes are reported as
// the output (sgcl_fuzz::output; the row encoding/json_schema of
// tests/fuzz/memory_bounds.txt). Built with libFuzzer (tests/fuzz/run.sh
// tests/encoding/fuzz/json_schema_fuzz.cpp) or replayed by the library's own
// driver (tests/fuzz/driver.cpp).
// fuzz timeout: 90 (a validation's work budget, 16 steps a unit of the schema and the instance and 65 536 (DESIGN 955), is spent in full by a fan-out; a step is at most about 140 ns in Release (a $ref entered; a keyword's step up to about 58, a regex run's 32 machine steps about 76), and this build in memory mode takes about 50 times Release's time on the regex steps, so an input past 256 KiB runs under about half the budget (below): a 1 MiB fan-out of pattern takes 21 s that way (37 s under the whole budget), of dependentSchemas 24 s, of a resource of 18 000 $dynamicAnchors entered 20 000 times 25 s, uniqueItems 6 s, patternProperties over one member 6 s, maxLength 5 s, one run each under a load of 13 to 17 (fix round 5); 250 KB of country codes against an alternation of 249, under the whole budget, 10 s; 190, 113, 102, 84, 63 and 53 s at 64 steps a unit)
#include <sgcl/encoding/encoding.h>
#include <tests/fuzz/memory.h>

#include <cstdint>
#include <cstdio>
#include <string>

namespace {
    using namespace sgcl;
    using namespace sgcl::encoding;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1 || size > (size_t(1) << 20)) {   // inputs up to 1 MiB (DESIGN 566 point 3: SGCL_FUZZ_MAX_LEN reaches them)
        return 0;
    }
    std::string text(reinterpret_cast<const char*>(data + 1), size - 1);
    size_t zero = text.find('\0');
    std::string schema_text = zero == std::string::npos ? text : text.substr(0, zero);
    std::string instance_text = zero == std::string::npos ? std::string("null") : text.substr(zero + 1);
    auto schema = json::parse(string(schema_text));
    auto instance = json::parse(string(instance_text));
    if (!schema || !instance) {
        return 0;
    }
    json_schema::options o;
    o.format_assertion = data[0] & 1;
    o.max_depth = 12;
    // an input past 256 KiB runs under about half the default work budget, 8
    // steps a byte of the input and 65 536, given as the option: the default
    // (16 a unit, a unit about a byte of compact text) is spent in full by a
    // fan-out, and this build takes about 50 times Release's time on its
    // regex steps (see the timeout below); the derived bound, its count of
    // the instance's units and the count a long pattern's run asks for
    // early, run on every smaller input
    if (size > (size_t(1) << 18)) {
        o.work_budget = 8 * uint64_t(size) + 65536;
    }
    auto s = json_schema::compile(*schema, o);
    if (!s) {
        check(!s.error().message().empty());
        return 0;
    }
    bool ok = s->valid(*instance);
    auto errors = s->validate(*instance);
    // the work budget's stop: validate may spend more than valid, which
    // leaves a failing branch at its first failure; max_violations' stop
    // comes only past the cap of what no applicator can drop, on a value
    // valid() refuses too
    const bool stopped = !errors.empty() && errors.back().code == errc::limit_exceeded &&
                         errors.back().message.as_string_view().find(" steps against a work budget of ") != std::string_view::npos;
    if (!stopped && ok != errors.empty()) {
        std::fprintf(stderr, "valid %d, %zu violations\n", int(ok), errors.size());
    }
    check(stopped || ok == errors.empty());
    size_t produced = 0;
    for (size_t i = 0; i < errors.size(); ++i) {
        const auto& v = errors[i];
        check(v.code != errc::limit_exceeded || i + 1 == errors.size());
        produced += v.instance_location.size() + v.keyword_location.size() + v.absolute_location.size() + v.message.size();
        check(v.instance_location.empty() || v.instance_location.as_string_view()[0] == '/');
        check(v.keyword_location.empty() || v.keyword_location.as_string_view()[0] == '/');
        check(v.absolute_location.as_string_view().find('#') != std::string_view::npos);
    }
    sgcl_fuzz::output(produced);
    return 0;
}
