//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// encoding::json_path on any query and any document: the input is the query,
// a NUL, and the JSON (a document of its own when there is no NUL). The
// query is compiled from a buffer of exactly its size (ASan sees a read past
// it). What must hold: a query refused is refused at a place within it; a
// query compiled runs over the document without a fault, select gives the
// values nodes gives, and each node's normalized path, compiled again,
// selects exactly that node's value. The run is bounded first
// (options::max_nodes, a node per 16 bytes of the input and 1024 more:
// a node held costs about 130 bytes at its list's doubling, twice, beside a
// document of up to 47 bytes a byte, within the parser's 64): past
// it limit_exceeded, the forms without options not run (they have no bound:
// $..*..* over 500 arrays one in another with 4 000 zeros at their bottom,
// 9 KB, made 2^20 nodes with paths of 1.5 KB, 4.5 GB, fix-fuzz-five 1);
// within it they give the same. Its memory is bounded per byte of the input
// and of what the measured run gave (memory_bounds.txt), measured over what
// one parse and one run hold (fix-jsonpath-reserve, the coordinator's
// decision and the review's): the query compiled by json_path::parse and
// run once under the bound, by select() for an input of an odd length (its
// values) and by nodes() for an even one (values and paths), so that both
// branches of the run are measured over the corpus. The rest — the parse
// over the exact buffer, the other bounded run, the forms without options
// (run only when the bounded ones succeeded, with the same result), the
// paths compiled again — runs unmetered (sgcl_fuzz::unmetered): the memory
// mode counts managed memory as allocated, never freed within an input, so
// four runs counted as four times one (a nest of 5 000 filters, 20 KB,
// 4.47 MB, each run's frames 1.07 MB).
// Built with libFuzzer (tests/fuzz/run.sh tests/encoding/fuzz/json_path_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/encoding/encoding.h>
#include <tests/fuzz/input.h>
#include <tests/fuzz/memory.h>

#include <cstdint>
#include <cstring>
#include <optional>
#include <string_view>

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
    if (size > (size_t(1) << 20)) {   // inputs up to 1 MiB (DESIGN 566 point 3: SGCL_FUZZ_MAX_LEN reaches them)
        return 0;
    }
    const std::string_view in(reinterpret_cast<const char*>(data), size);
    const size_t nul = in.find('\0');
    sgcl_fuzz::exact query(in.substr(0, nul));
    const std::string_view text = nul == std::string_view::npos ? std::string_view(R"({"a": [1, {"b": "x"}, [2, 3]], "c": {"d": null, "e": "ż"}, "f": 1.5})") : in.substr(nul + 1);
    // the parser over the exact buffer (ASan sees a read past it), the
    // same parse json_path::parse makes below: unmetered
    error failed;
    bool ok = false;
    {
        sgcl_fuzz::unmetered off;
        auto d = make_tracked<encoding::detail::JsonPathData>();
        encoding::detail::JsonPathParser p(query.view(), *d);
        ok = p.parse(failed);
    }
    if (!ok) {
        check(failed.offset() <= query.size());
    }
    auto q = json_path::parse(string(query.view()));
    check(bool(q) == ok);
    if (!q) {
        return 0;
    }
    auto doc = json::parse(string(text));
    if (!doc) {
        return 0;
    }
    // the run measured under the bound: select() for an odd length, nodes()
    // (values and paths) for an even one; the other one unmetered
    const bool measure_select = size & 1;
    const json_path::options bound{.max_nodes = 1024 + size / 16};
    auto within_nodes = [&] {
        std::optional<sgcl_fuzz::unmetered> off;
        if (measure_select) {
            off.emplace();
        }
        return q->nodes(*doc, bound);
    }();
    auto within = [&] {
        std::optional<sgcl_fuzz::unmetered> off;
        if (!measure_select) {
            off.emplace();
        }
        return q->select(*doc, bound);
    }();
    // What the measured run gave, which its memory follows (the memory
    // mode's unit, tests/fuzz/memory_bounds.txt): a value a match, and for
    // nodes() its normalized path. The matches are not bounded by the text:
    // $..*..* over n arrays one in another gives n²/2 nodes with paths of up
    // to 3n characters
    size_t produced = 0;
    if (measure_select && within) {
        produced = within->size() * sizeof(json);
    } else if (!measure_select && within_nodes) {
        for (const auto& node : *within_nodes) {
            produced += sizeof(node) + node.path.size();
        }
    }
    sgcl_fuzz::output(produced);
    // nodes() counts what select() does and its long paths too
    check(within || !within_nodes);
    if (!within_nodes) {
        check(within_nodes.error().code() == errc::limit_exceeded);
        if (!within) {
            check(within.error().code() == errc::limit_exceeded);
        }
        return 0;
    }
    sgcl_fuzz::unmetered off;   // the cross-checks, each the same code again
    auto values = q->select(*doc);
    auto nodes = q->nodes(*doc);
    check(values.size() == nodes.size());
    check(values.size() == within->size() && nodes.size() == within_nodes->size());
    for (size_t i = 0; i < nodes.size(); ++i) {
        check(values[i] == (*within)[i] && nodes[i].path == (*within_nodes)[i].path);
    }
    for (size_t i = 0; i < nodes.size() && i < 64; ++i) {
        check(values[i] == nodes[i].value);
        auto again = json_path::parse(nodes[i].path);
        check(bool(again));
        auto one = again->select(*doc);
        check(one.size() == 1 && one[0] == nodes[i].value);
        check(again->singular());
    }
    return 0;
}
