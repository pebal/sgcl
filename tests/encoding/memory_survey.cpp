//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The memory survey, part 2 (DESIGN 558): each suspicion of part 1 in the
// encoding module (D1-D10, D12-D16; D11 is slog's, tests/slog) shown on
// today's code. A test states the bound the fixed code must meet, derived
// in its comment, and fails until the fix comes; DISABLED_ keeps the suite
// green. Each prints its numbers on one line, "memory-survey <ID>: ...",
// before its assertions. The cost per unit of input is measured with
// memory_linearity (both bounds); what a reader keeps after a long token is
// measured with the reader alive and after it is gone: the thread's
// unmanaged bytes live (the meter's own counters) and the managed bytes
// live after a full cycle (collector::get_type_statistics).
#include <tests/encoding/common.h>
#include <tests/common/memory_meter.h>
#include <tests/types.h>

#include <cstdio>
#include <string>
#include <vector>

using namespace sgcl::encoding;

namespace {
    // The linearity's numbers on one line
    void survey_print(const char* id, const char* what, const memory_linearity::Result& r) {
        std::printf("memory-survey %s: case=%s input_n=%zu input_kn=%zu peak_n=%zu peak_kn=%zu allocated_n=%zu allocated_kn=%zu "
                    "peak_per_unit=%.1f allocated_per_unit=%.1f peak_ratio=%.2f allocated_ratio=%.2f\n",
                    id, what, r.n, r.n * r.o.factor, r.at_n.peak_bytes, r.at_kn.peak_bytes, r.at_n.allocated_bytes,
                    r.at_kn.allocated_bytes, r.peak_per_unit, r.allocated_per_unit, r.peak_ratio, r.allocated_ratio);
    }

    // This thread's unmanaged bytes live now (operator new; the meter's
    // counters, tests/common/memory_meter_internal.h)
    int64_t survey_unmanaged_live() {
        return memory_meter_detail::start_thread().live;
    }

    // The managed bytes live after a full cycle, every type's. The caller
    // clears its dead frames first (collector::clear_stack)
    size_t survey_managed_live() {
        size_t bytes = 0;
        for (auto& s : collector::get_type_statistics()) {
            bytes += s.live_bytes;
        }
        return bytes;
    }

    // The engine's own tables of this thread for objects of a kind it has
    // not made here yet (about 64 KiB of plain memory the first time a large
    // managed object of a type is made, 132 KB the first time a reader of a
    // stream is: not the reader's, and never given back) are counted by
    // the thread's meter as live: a measure of what a reader keeps runs
    // its case once before, and measures the second run
    template<class F>
    void survey_warm(F&& f) {
        f();
        f();
    }

    // n units of UTF-16LE with its byte order mark
    std::string survey_utf16le(std::string_view ascii) {
        std::string out = "\xFF\xFE";
        for (char c : ascii) {
            out += c;
            out += '\0';
        }
        return out;
    }
}

// The cost per unit measured, printed, then checked
#define SURVEY_LINEAR(id, what, ...)                                                                     \
    do {                                                                                                 \
        const ::memory_linearity::Result survey_r_ = ::memory_linearity::measure(__VA_ARGS__);           \
        if (survey_r_.skipped) {                                                                         \
            std::printf("memory-survey %s: case=%s skipped=1\n", id, what);                              \
            GTEST_SKIP() << survey_r_.reason;                                                            \
        }                                                                                                \
        survey_print(id, what, survey_r_);                                                               \
        EXPECT_TRUE(survey_r_.ok) << survey_r_.describe();                                               \
    } while (0)

// memory survey D1: measured 7 B -> 16.8 MiB managed (CBOR and MessagePack, 16 MiB claims) on 675b0e0e2; fixed in close-encio
// cbor::parse and msgpack::parse from a stream: a head that declares a
// byte string of 16 MiB (CBOR 5A 01 00 00 00, MessagePack bin32 C6 01 00
// 00 00), two bytes of it, then the end. read_item resizes its managed
// buffer to the declared length before a byte of the data came
// (detail/item_stream.h:292), zero-filled: 16 MiB held for 7 bytes, 64 MiB
// at the default max_size. The fix reads the declared length in pieces as
// they arrive, as asn1's stream does (asn1_stream_piece): 64 KiB first, then
// doubling up to what has come; two bytes arrived, so the call holds one
// piece of 64 KiB and the scan's own few words: under 256 KiB (the bound of
// EncodingMemory.Asn1StreamClaimsAreNotTakenAtTheirWord, the same shape).
// The buffer is managed: counted in Debug only. The async path
// (async_read_item:316) is the same code and is not measured here.
//
// Each parse runs once before it is measured: the first of the process
// (the suite run alone, under TSan, Debug, 2026-10-16) held 263 968 B of
// unmanaged memory more, 395 140 B in all, made once (the same parse again:
// 131 172 B, all of it the managed piece and the scan's words).
TEST(EncodingMemorySurvey, D1_StreamClaimsAreNotTakenAtTheirWord) {
    if (!memory_meter::managed_counted) {
        GTEST_SKIP() << "the buffer is managed memory, counted in Debug builds only";
    }
    const std::string cbor_claim("\x5a\x01\x00\x00\x00\x00\x00", 7);
    const std::string msgpack_claim("\xc6\x01\x00\x00\x00\x00\x00", 7);
    {   // the warm-up (above)
        sgcl::io::reader c_warm(sgcl::make_tracked<enc_test::dribble>(cbor_claim, 4096));
        (void)cbor::parse(c_warm);
        sgcl::io::reader m_warm(sgcl::make_tracked<enc_test::dribble>(msgpack_claim, 4096));
        (void)msgpack::parse(m_warm);
    }
    sgcl::io::reader c_in(sgcl::make_tracked<enc_test::dribble>(cbor_claim, 4096));
    memory_meter mc;
    auto c = cbor::parse(c_in);
    mc.stop();
    sgcl::io::reader m_in(sgcl::make_tracked<enc_test::dribble>(msgpack_claim, 4096));
    memory_meter mm;
    auto m = msgpack::parse(m_in);
    mm.stop();
    std::printf("memory-survey D1: case=cbor input=%zu peak=%zu allocated=%zu managed=%zu unmanaged_peak=%zu\n", cbor_claim.size(),
                mc.peak_bytes(), mc.allocated_bytes(), mc.managed().allocated_bytes, mc.unmanaged().peak_bytes);
    std::printf("memory-survey D1: case=msgpack input=%zu peak=%zu allocated=%zu managed=%zu unmanaged_peak=%zu\n", msgpack_claim.size(),
                mm.peak_bytes(), mm.allocated_bytes(), mm.managed().allocated_bytes, mm.unmanaged().peak_bytes);
    ASSERT_FALSE(c);
    EXPECT_EQ(c.error().code(), errc::unexpected_end);
    ASSERT_FALSE(m);
    EXPECT_EQ(m.error().code(), errc::unexpected_end);
    EXPECT_LT(mc.peak_bytes(), size_t(256) << 10);
    EXPECT_LT(mm.peak_bytes(), size_t(256) << 10);
}

// memory survey D2: measured 205 B peak, 286 B allocated per key byte on 675b0e0e2; fixed in close-encio
// json_path nodes() over {"<n bytes of k>": [0, 0, ... 64 zeros]} with
// $..[?@==1], which selects nothing. The descendant walk pushes a node's
// children onto _todo each with its own path (_children, _child_path:
// the parent's std::string copied, then "[i]" appended, which fits in the
// copy's capacity rounded up to 16, or else grows it to twice): the 64
// elements wait on _todo at once, each with "$['k...k'][i]", so the walk
// holds and allocates about 64 bytes per byte of the key (up to 3 times
// that where the step outgrows the copy; the json is the input, parsed
// outside the measure). The fix (part 1): the
// pending nodes hold (parent, step) over one shared path buffer, a path
// made into a string only for a node selected (none here). The buffer
// holds the key's path once and doubles: at most 2 bytes held, 3 at its
// last growth (old and new), and the growths add up to at most 4 bytes
// allocated per key byte. Bounds: peak 4, allocated 8 bytes per key byte.
TEST(EncodingMemorySurvey, D2_PendingNodesCopyTheLongKey) {
    auto q = json_path::parse(string("$..[?@==1]")).value();
    auto gen = [](size_t n) {
        std::string text = "{\"" + std::string(n, 'k') + "\": [0";
        for (int i = 1; i < 64; ++i) {
            text += ",0";
        }
        text += "]}";
        return json::parse(string(text)).value();
    };
    SURVEY_LINEAR("D2", "wide_long_key", gen, [&](const json& doc) { return q.nodes(doc).size(); },
                  memory_linearity::Options{.n = 4096, .peak_per_unit = 4, .allocated_per_unit = 8});
}

// memory survey D2: measured allocated ratio 15.4 for 4x the levels (quadratic), 1.45 KB a level at 400 on 675b0e0e2; fixed in close-encio
// json_path nodes() over n arrays nested ([[[...[]...]]]) with
// $..[?@==1]: a node at level L has the path "$" + "[0]" x L, 3L + 1
// bytes, copied from its parent's and grown by its step (3L to 9L bytes
// allocated at level L, as the step fits the copy's rounded capacity or
// not): the walk allocates about 1.5 to 4.5 n^2 bytes, which the growth
// check sees (16 for the factor 4, at most 6 allowed). The fix
// keeps a level's step in one shared buffer (3 bytes a level, doubling:
// 6 held, 12 allocated) and a pending node as its value (a json, 24 B) and
// an offset (8 B) on _todo, doubling: 64 held and 128 allocated at most.
// Bounds a level: peak 128, allocated 256 bytes (about 1.8 times that). n
// = 100 and 400 levels: under json's max_depth of 512.
TEST(EncodingMemorySurvey, D2_DeepPathsCopiedPerLevel) {
    auto q = json_path::parse(string("$..[?@==1]")).value();
    auto gen = [](size_t n) {
        std::string text(n, '[');
        text.append(n, ']');
        return json::parse(string(text)).value();
    };
    SURVEY_LINEAR("D2", "deep_arrays", gen, [&](const json& doc) { return q.nodes(doc).size(); },
                  memory_linearity::Options{.n = 100, .peak_per_unit = 128, .allocated_per_unit = 256});
}

// close-jsonpath (the 60 s fuzz over inputs up to 1 MiB, close-encio
// BLOCKED, DESIGN 581 point 9): json_path nodes() and select() over {"k":
// [0, 0, ... n zeros]} with $..[?@==1], which selects nothing (the json is
// the input, parsed outside the measure). The descendant walk pushed every
// child of the array onto _todo at once, each a pending node (its value,
// a name, an index, a level: 48 B, in a managed vector grown by doubling
// whose old buffers wait for a collection): about 196 B per element
// (the fuzz input of 5000 elements peaked at 2.66 MB, 697 KB now). The
// walk now holds a level per entry (the array and the place of its next
// child), so an element costs the walk nothing it keeps: a filter's run
// over it reuses the run's stacks. Bounds: 8 B per element held and
// allocated (the meter's noise over 4096 to 16384 elements; a sixth of
// one pending node).
TEST(EncodingMemorySurvey, D2_JsonPathWalkHoldsALevelNotEveryElement) {
    auto q = json_path::parse(string("$..[?@==1]")).value();
    auto gen = [](size_t n) {
        std::string text = "{\"k\": [0";
        for (size_t i = 1; i < n; ++i) {
            text += ",0";
        }
        text += "]}";
        return json::parse(string(text)).value();
    };
    SURVEY_LINEAR("D2", "wide_array_nodes", gen, [&](const json& doc) { return q.nodes(doc).size(); },
                  memory_linearity::Options{.n = 4096, .peak_per_unit = 8, .allocated_per_unit = 8});
    SURVEY_LINEAR("D2", "wide_array_select", gen, [&](const json& doc) { return q.select(doc).size(); },
                  memory_linearity::Options{.n = 4096, .peak_per_unit = 8, .allocated_per_unit = 8});
}

// memory survey D3: measured 264 B peak, 276 B allocated per $id byte on 675b0e0e2; fixed in close-encio
// json_schema::compile of {"$id": "https://x/<n bytes>", "items": {"items":
// ... 64 levels ... {}}}. Each schema object met copies the base URI and
// the resource URI (_enter: base, resource) into its ScanFrame, and the
// frames of all 64 open levels are live at once: about 2 x 64 = 128 bytes
// held and allocated per byte of the $id. The fix (part 1): frames hold an
// index into a stack of the distinct (base, resource) pairs, pushed where
// an $id changes them. What a byte of the $id still costs then: its
// resolution (uri_resolve over the fallback base: the split parts, the
// merge, the result, at most about 6 copies allocated and 3 live), the
// resource's entry in the compiled schema (the key and the place's base
// and resource, 3 managed copies kept) and the one pair on the stack (2):
// peak about 8, allocated about 11 bytes per byte. Bounds: peak 16,
// allocated 32 bytes per byte of the $id. Managed and unmanaged together:
// Debug only.
TEST(EncodingMemorySurvey, D3_ScanFramesCopyTheBase) {
    auto gen = [](size_t n) {
        std::string text = "{\"$id\": \"https://x/" + std::string(n, 'a') + "\"";
        for (int i = 0; i < 64; ++i) {
            text += ", \"items\": {\"type\": \"array\"";
        }
        text.append(65, '}');
        return json::parse(string(text)).value();
    };
    SURVEY_LINEAR("D3", "deep_long_id", gen, [](const json& s) { return json_schema::compile(s).has_value(); },
                  memory_linearity::Options{.n = 4096, .peak_per_unit = 16, .allocated_per_unit = 32});
}

// memory survey D3: measured 49.6 KB peak, 101 KB allocated per $ref of a 4 KiB base on 675b0e0e2; fixed in close-encio
// json_schema::compile of an $id of 4 KiB and n {"$ref": "#/$defs/a"} in
// allOf. Each $ref copies the 4 KiB base about 20 times on the way
// (_enter's frame copies, uri_resolve, _refs, _ref_nodes' base and URI,
// check_refs' copies and schema_lookup's twice, ref_places' managed base,
// ref_cache's RefTarget), and keeps 4 to 5 of them to the end of the
// compile (2 for the schema's life): tens of KiB a $ref. The fix: the
// $ref's places keep the index of their base (or one shared string), and
// a resolution is made once a $ref and dropped; since DESIGN 955 a $ref of a
// fragment alone is looked up in its base's resource by the base's place,
// no resolution made. What a $ref still costs: its object's SchemaNode (40
// bytes and the $ref's value, 24, in lists grown by doubling; a node of 41
// keyword slots, about 1 KB, before) and its bookkeeping (_refs' where,
// RefNode, ref_places' SchemaPlace, ref_cache and node_index entries: under
// 1 KB). Measured (DESIGN 955's code, Debug) 671.8 B of peak and 879.8 B
// allocated a $ref (2091.8 and 7361.2 on eeeb2bc11). Bounds: peak 12 KiB,
// allocated 24 KiB a $ref. Unsure: how many copies a minimal resolution
// makes; the
// coordinator's numbers decide. Debug only (managed).
TEST(EncodingMemorySurvey, D3_RefsCopyTheBase) {
    auto gen = [](size_t n) {
        std::string text = "{\"$id\": \"https://x/" + std::string(4096, 'a') + "\", \"$defs\": {\"a\": true}, \"allOf\": [";
        for (size_t i = 0; i < n; ++i) {
            text += i ? ", {\"$ref\": \"#/$defs/a\"}" : "{\"$ref\": \"#/$defs/a\"}";
        }
        text += "]}";
        return json::parse(string(text)).value();
    };
    SURVEY_LINEAR("D3", "many_refs", gen, [](const json& s) { return json_schema::compile(s).has_value(); },
                  memory_linearity::Options{.n = 64, .peak_per_unit = 12 * 1024, .allocated_per_unit = 24 * 1024});
}

// The fuzz finding of close-encio (json_schema, memory mode, 2026-10-14:
// 1.58 MB from 8179 bytes, a $id of 3000 bytes and 250 $refs): each $ref
// kept its URI resolved against the base until check_refs, a std::string
// of the base's length, so the unmanaged memory held was the base's length
// times the references (quadratic in the schema's text). The fix: a $ref
// keeps its text and its base's index, resolved one at a time in
// check_refs. What a $ref still holds unmanaged: its entry (a view, the
// base's index, its keyword's pointer: tens of bytes), its RefNode and the
// lookup tables' entries, the std::vectors doubling: a few hundred bytes.
// Bound: 1 KiB of unmanaged peak a $ref (4 KiB and more before). Release
// and Debug (unmanaged memory is counted in both).
TEST(EncodingMemorySurvey, D3_RefsHoldNoResolvedUri) {
    if (!memory_meter::unmanaged_counted()) {
        GTEST_SKIP() << "unmanaged memory not counted in this build";
    }
    auto gen = [](size_t n) {
        std::string text = "{\"$id\": \"https://x/" + std::string(4096, 'a') + "\", \"$defs\": {\"a\": true}, \"allOf\": [";
        for (size_t i = 0; i < n; ++i) {
            text += i ? ", {\"$ref\": \"#/$defs/a\"}" : "{\"$ref\": \"#/$defs/a\"}";
        }
        text += "]}";
        return json::parse(string(text)).value();
    };
    auto peak = [&](size_t n) {
        const json s = gen(n);
        memory_meter m;
        const bool ok = json_schema::compile(s).has_value();
        m.stop();
        EXPECT_TRUE(ok);
        return m.unmanaged().peak_bytes;
    };
    (void)peak(64);   // the first compile's one-time tables
    const size_t a = peak(64);
    const size_t b = peak(256);
    const size_t per_ref = (b > a ? b - a : 0) / 192;
    std::printf("memory-survey D3: refs_unmanaged 64=%zu 256=%zu per_ref=%zu bound=%zu\n", a, b, per_ref, size_t(1024));
    EXPECT_LE(per_ref, 1024u);
}

// memory survey D4: measured 104 B peak, 110 B allocated per key byte on 675b0e0e2; bound re-derived in close-encio (DESIGN 564 point 1)
// validate() of {"<n bytes of k>": [[[ ... 64 levels ... []]]]} against a
// schema whose every level fails minItems 2: 65 violations, each with its
// instance location "/k...k/0/0/...". The owner's decision (DESIGN 564
// point 1): the paths of the violations kept as places of their levels in
// the run's shared texts, a string made only for a violation reported, and
// no max_errors. All 65 are reported, so the output itself holds the key 65
// times: 65 bytes per key byte, in managed strings whose size classes are
// spaced by half again (4384 for the 4.2 KB of a location at n = 4096,
// 22200 for the 16.5 KB at 4n: 1.45 bytes a byte), 94.2 bytes. What the run
// holds besides is a few working copies of the key: the paths of the live
// levels and the texts of the places (the key once each), the builder of a
// violation's paths, the key's step made and copied, each a std::string
// grown by doubling (2 held, 4 allocated at most): about 14 more. Bounds:
// peak and allocated 114 bytes per key byte (94.2 and 20). Debug only.
TEST(EncodingMemorySurvey, D4_ViolationsRepeatTheKey) {
    auto schema = json_schema::compile(json::parse(string(
                      R"({"additionalProperties": {"$ref": "#/$defs/a"}, "$defs": {"a": {"items": {"$ref": "#/$defs/a"}, "minItems": 2}}})")).value()).value();
    auto gen = [](size_t n) {
        std::string text = "{\"" + std::string(n, 'k') + "\": ";
        text.append(65, '[');
        text.append(65, ']');
        text += "}";
        return json::parse(string(text)).value();
    };
    SURVEY_LINEAR("D4", "deep_failing_levels", gen, [&](const json& instance) { return schema.validate(instance).size(); },
                  memory_linearity::Options{.n = 4096, .peak_per_unit = 114, .allocated_per_unit = 114});
}

// memory survey D5: measured 81 B per text byte, with and without options on 675b0e0e2; fixed in close-encio
// //a = //a over 64 nested <a>, each starting with a text "y" of its own,
// the innermost holding n bytes of text: every <a>'s string value holds
// the n bytes (and its distinct run of y's), and the comparison puts the
// string value of each node of the right side into a set
// (xpath.h:3610-3613), 64 std::strings of about n bytes held at once:
// about 64 bytes held and allocated per byte of text, with and without
// options (the default max_nodes charges size/64 per string, which 64 x
// 64 KiB stays under). The fix (part 1): the tree's text laid out once a
// run in document order, a node's string value a view of it: the buffer
// holds the text once (at most 2 bytes per byte with doubling, 1 with an
// exact reserve), 3 at its last growth, and the set holds views (64 x 16 B,
// constant). Bounds: peak 4, allocated 6 bytes per byte of text.
TEST(EncodingMemorySurvey, D5_NodeSetComparisonHoldsEveryStringValue) {
    auto x = xpath::parse(string("//a = //a")).value();
    auto gen = [](size_t n) {
        std::string text;
        for (int i = 0; i < 64; ++i) {
            text += "<a>y";
        }
        text.append(n, 't');
        for (int i = 0; i < 64; ++i) {
            text += "</a>";
        }
        return xml::parse(string(text)).value();
    };
    SURVEY_LINEAR("D5", "unbounded", gen, [&](const xml& tree) { return x.boolean_of(tree); },
                  memory_linearity::Options{.n = 16384, .peak_per_unit = 4, .allocated_per_unit = 6});
    const xpath::options o{};
    SURVEY_LINEAR("D5", "with_options", gen, [&](const xml& tree) { return x.boolean_of(tree, o).has_value(); },
                  memory_linearity::Options{.n = 16384, .peak_per_unit = 4, .allocated_per_unit = 6});
}

// memory survey D6: measured 27.5 B peak, 41 B allocated per byte on 675b0e0e2; fixed in close-encio
// substring(/a, 2) and translate(/a, 'x', 'y') over <a> of n bytes of
// ASCII: xp_points splits the string into one std::string_view (16 B) per
// code point, in a vector that doubles: about 32 bytes allocated and 24
// held at its last growth per byte, on top of the string value's copy, the
// result built and its managed copy (string_of). The fix (part 1): the
// code points walked in place (the lead byte's width, as xp_length), the
// selected bytes copied once. Then a byte costs the string value (1), the
// result built (up to 2 held with doubling, 4 allocated; 1 with the exact
// size known) and string_of's managed copy (1): peak about 4, allocated
// about 6. Bounds: peak 6, allocated 8 bytes per byte. Managed and
// unmanaged together: Debug only.
TEST(EncodingMemorySurvey, D6_CodePointsAsViews) {
    auto sub = xpath::parse(string("substring(/a, 2)")).value();
    auto tr = xpath::parse(string("translate(/a, 'x', 'y')")).value();
    auto gen = [](size_t n) { return xml::parse(string("<a>" + std::string(n, 'x') + "</a>")).value(); };
    SURVEY_LINEAR("D6", "substring", gen, [&](const xml& tree) { return sub.string_of(tree); },
                  memory_linearity::Options{.n = 16384, .peak_per_unit = 6, .allocated_per_unit = 8});
    SURVEY_LINEAR("D6", "translate", gen, [&](const xml& tree) { return tr.string_of(tree); },
                  memory_linearity::Options{.n = 16384, .peak_per_unit = 6, .allocated_per_unit = 8});
}

// memory survey D7: measured 246 KB peak, 330 KB allocated per positional step on 675b0e0e2; fixed in close-encio
// count(/r/x/y[1]/.. ... ) with k positional steps y[1], each run from the
// 10 000 <x> (more than IndexedFrom = 16 context nodes, so indexed) over a
// document of 20 002 nodes (<r>, 10 000 <x><y/></x>): each step makes its
// index sized to the whole tree (_siblings: next, previous and before, 4
// bytes a node each, kept in _matches for the run, 240 KB; last, 80 KB, and
// the pass bits made and dropped), so the run holds about 240 KB more per
// step. The fix (part 1): a step's index released when its frame ends (or
// one per distinct test, which shares it). Then a step adds to the peak
// only its frames (a few hundred bytes), and allocates at most one index
// made and dropped: 16 bytes a node, 320 KB. Bounds: peak 16 KiB,
// allocated 1 MiB a step (the second allows the release-per-frame fix,
// the first fails today). k = 4 and 16 steps.
TEST(EncodingMemorySurvey, D7_PositionalIndexPerStepKept) {
    std::string text = "<r>";
    for (int i = 0; i < 10000; ++i) {
        text += "<x><y/></x>";
    }
    text += "</r>";
    const xml tree = xml::parse(string(text)).value();
    auto gen = [](size_t k) {
        std::string e = "count(/r/x";
        for (size_t i = 0; i < k; ++i) {
            e += "/y[1]/..";
        }
        e += ")";
        return xpath::parse(string(e)).value();
    };
    EXPECT_EQ(gen(2).number_of(tree), 10000.0);
    SURVEY_LINEAR("D7", "positional_steps", gen, [&](const xpath& x) { return x.number_of(tree); },
                  memory_linearity::Options{.n = 4, .peak_per_unit = 16 * 1024, .allocated_per_unit = 1024 * 1024});
}

// memory survey D8: measured 16.8 MiB unmanaged retained after one 8 MiB record on 675b0e0e2; fixed in close-encio
// A csv::reader over a stream: one record of one field of 8 MiB, then
// 1000 records "a". The reader's block (managed TextBuffer) doubles to
// hold the long record, 16 MiB; the record's text (CsvChars, unmanaged
// then; managed from DESIGN 870, counted plain memory from DESIGN 1418) grows to 16 MiB (the 8 MiB text and the field's 12 bytes of place); nothing
// shrinks them, so the reader holds about 32 MiB to its end. Measured with
// the reader alive after the last record: the unmanaged bytes live on this
// thread above what they were before the reader was made, and the managed
// bytes live after a full cycle above what they are once the reader is
// gone (in a frame of its own, off_frame). The fix (part 1): after a
// record is returned, a block holding less than an io block (8 KiB) with a
// capacity past 4 io blocks goes back to an io block; the same for the
// text and the places. Then the reader holds an io block (8 KiB) managed
// and at most 4 io blocks (32 KiB) of text and the places of a short
// record, unmanaged (counted plain memory since DESIGN 1418, all of it
// given back at the end of the input). Bounds: each under 64 KiB.
TEST(EncodingMemorySurvey, D8_CsvReaderKeepsTheLongRecord) {
    ASSERT_TRUE(memory_meter::unmanaged_counted());
    size_t managed_with = 0;
    int64_t unmanaged_held = 0;
    size_t records = 0;
    survey_warm([&] { records = 0; off_frame([&] {
        std::string stream(size_t(8) << 20, 'x');
        stream += '\n';
        for (int i = 0; i < 1000; ++i) {
            stream += "a\n";
        }
        sgcl::io::reader in(sgcl::make_tracked<enc_test::dribble>(std::move(stream), 64 * 1024));
        const int64_t live0 = survey_unmanaged_live();
        csv::reader r(in);
        while (auto row = r.next()) {
            ++records;
        }
        unmanaged_held = survey_unmanaged_live() - live0;
        managed_with = survey_managed_live();
    }); });
    collector::clear_stack();
    const size_t managed_without = survey_managed_live();
    const size_t managed_held = managed_with > managed_without ? managed_with - managed_without : 0;
    std::printf("memory-survey D8: input=%zu records=%zu retained_unmanaged=%lld retained_managed=%zu\n", (size_t(8) << 20) + 1 + 2000,
                records, (long long)unmanaged_held, managed_held);
    EXPECT_EQ(records, 1001u);
    EXPECT_LT(unmanaged_held, int64_t(64) << 10);
    EXPECT_LT(managed_held, size_t(64) << 10);
}

// memory survey D9: measured 44 B peak, 60 B allocated per field on 675b0e0e2; fixed in close-encio
// One record of n commas (n + 1 empty fields), read from a text. Each field
// kept three numbers in the row (its end, line and column: 12 bytes,
// managed), gathered first in _meta and appended to the record's text
// before the row's copy of it. The fix: a field's line is the record's and
// the line breaks of the quoted fields before it, counted when position()
// asks; its column (which the text cannot give back: quotes and escapes
// change it) and its end stay, 8 bytes; the row made once from the text and
// the gathered places. What a field costs: its 8 bytes in the row (a
// managed string, its size class: 9864 for the 8 KiB at n = 1024, 33304
// for the 32 KiB at 4n, 7.6 bytes a field between them) and its 8 in the
// places gathered, a vector grown by doubling: n + 1 fields is just past a
// power of two, so it holds twice the places (16), and has allocated at most
// 32 by then. The places are counted plain memory since DESIGN 1418 (a
// reader let go of keeps nothing the collector does not count; managed from
// DESIGN 870, when the buffers the doubling left waited for a collection and
// the meter counted all 32 in the peak): a growth gives the old block back
// at once, 24 at the last growth. Bounds: peak
// and allocated 7.6 + 32 = 39.6, as 40 bytes a field (the survey's 20 and
// 28 assumed 4 bytes a field and no doubling past the count). Debug only
// (the row is managed).
TEST(EncodingMemorySurvey, D9_CsvRowPlacesPerField) {
    auto gen = [](size_t n) { return string(std::string(n, ',') + "\n"); };
    SURVEY_LINEAR("D9", "commas", gen,
                  [](const string& text) {
                      csv::reader r(text);
                      auto row = r.next();
                      return row ? row->size() : size_t(0);
                  },
                  memory_linearity::Options{.n = 1024, .peak_per_unit = 40, .allocated_per_unit = 40});
}

// memory survey D10: measured 8.5 MB retained after a 1 MiB write; 6.8 B peak, 7.9 B allocated per byte on 675b0e0e2; fixed in close-encio
// quoted_printable's encoder (binary) given n zero bytes in one write: the
// writer encodes the whole write into its std::string _buf (each byte "=00",
// a soft break every 25 bytes: about 3.1 n), reserved at n + n/8 and then
// doubling (1.125n, 2.25n, 4.5n: about 7.9 bytes allocated per byte and
// 6.75 held at the last growth), and keeps the buffer after the write
// (the next write clears it, the capacity stays). The fix (part 1): the
// write fed to the encoder in pieces of an io block, each written out
// before the next, as CodecWriter does (base64, hex): the writer holds one
// piece's output (3 x 8 KiB and the soft breaks) whatever the write.
// Bounds: peak and allocated 1 byte per byte (anything sized to the write
// is 3), and under 64 KiB held after a write of 1 MiB. Unmanaged:
// counted in Debug and Release.
TEST(EncodingMemorySurvey, D10_QpWriterEncodesTheWholeWrite) {
    ASSERT_TRUE(memory_meter::unmanaged_counted());
    {
        std::vector<byte> big(size_t(1) << 20, byte(0));
        int64_t held = 0;
        survey_warm([&] {
            const int64_t live0 = survey_unmanaged_live();
            auto enc = quoted_printable::standard.binary().encoder_to(sgcl::io::writer(sgcl::io::discard));
            ASSERT_TRUE(enc.write(enc_test::as_span(big)));
            held = survey_unmanaged_live() - live0;
            ASSERT_TRUE(enc.close());
        });
        std::printf("memory-survey D10: case=retained input=%zu retained_unmanaged=%lld\n", big.size(), (long long)held);
        EXPECT_LT(held, int64_t(64) << 10);
    }
    auto gen = [](size_t n) { return std::vector<byte>(n, byte(0)); };
    SURVEY_LINEAR("D10", "one_write", gen,
                  [](const std::vector<byte>& d) {
                      auto enc = quoted_printable::standard.binary().encoder_to(sgcl::io::writer(sgcl::io::discard));
                      bool ok = bool(enc.write(enc_test::as_span(d)));
                      ok = bool(enc.close()) && ok;
                      return ok;
                  },
                  memory_linearity::Options{.n = 65536, .peak_per_unit = 1, .allocated_per_unit = 1, .which = memory_linearity::memory::unmanaged});
}

// memory survey D12: measured 240 B peak, 303 B allocated per line on 675b0e0e2; fixed in close-encio
// ini::parse of n lines "k<i>=v". A member is staged three ways before its
// managed form: a pair of std::strings in the section's vector (48 bytes,
// doubling: about 96 allocated), a node of the section's index with a copy
// of the key (48 bytes, and about 16 of buckets as it rehashes), then the
// managed member's two strings (16 bytes each), the vector of members
// (16 bytes, doubling: 32 allocated) and the final buffer (16): about 240
// bytes allocated and 190 held a line. The fix (part 1): the index keyed by
// views into the text (which outlives the parse) holding member indexes,
// the members staged once. What a line still costs: the output (the final
// buffer's 16 and the two strings' 32), the members staged (16, doubling:
// 32 allocated, 24 at the last growth) and the index (a slot of 16 bytes
// at a load of at most 1/2, doubling: 32 held, 32 allocated): peak about
// 48 + 24 + 32 = 104, allocated about 48 + 32 + 32 = 112. Bounds: peak 112,
// allocated 128 bytes a line. Debug only (managed).
TEST(EncodingMemorySurvey, D12_IniKeysCopiedThrice) {
    auto gen = [](size_t n) {
        std::string text;
        for (size_t i = 0; i < n; ++i) {
            text += "k" + std::to_string(i) + "=v\n";
        }
        return string(text);
    };
    SURVEY_LINEAR("D12", "ini", gen, [](const string& text) { return ini::parse(text).has_value(); },
                  memory_linearity::Options{.n = 1024, .peak_per_unit = 112, .allocated_per_unit = 128});
}

// memory survey D12: measured 192 B peak, 206 B allocated per line on 675b0e0e2; fixed in close-encio
// dotenv::parse of n lines "K<i>=v": the members are made managed at once
// (16 bytes, doubling: 32 allocated; two strings of 16), the index is a
// std::unordered_map with a copy of the key in each node (48 bytes and
// about 16 of buckets): about 144 bytes allocated a line. The fix: the
// index a flat table of member indexes keyed by views (16 bytes a slot at
// a load of at most 1/2: 32 held and allocated). Then: members 32
// allocated (24 held), strings 32, the final copy 16, the index 32: peak
// about 104, allocated about 112. Bounds: peak 104, allocated 120 bytes a
// line. Borderline: the gain here is the hash node alone (about 30 bytes a
// line); the coordinator's numbers decide whether it is real.
TEST(EncodingMemorySurvey, D12_DotenvIndexCopiesTheKey) {
    auto gen = [](size_t n) {
        std::string text;
        for (size_t i = 0; i < n; ++i) {
            text += "K" + std::to_string(i) + "=v\n";
        }
        return string(text);
    };
    SURVEY_LINEAR("D12", "dotenv", gen, [](const string& text) { return dotenv::parse(text).has_value(); },
                  memory_linearity::Options{.n = 1024, .peak_per_unit = 104, .allocated_per_unit = 120});
}

// memory survey D13: measured 145 B per line on 675b0e0e2; fixed in close-encio
// icalendar::parse of a VCALENDAR with n lines "X-A:1": each line makes
// its name anew as a managed string (cl_parse: "X-A", a slot of 16 bytes,
// the same name n times), its value (16), its ContentLineData (3 strings
// and a vector of parameters: 48 bytes), its place in the node's lines
// (8 bytes, doubling: 16 allocated) and the copy of the lines into the
// component (8): about 104 bytes a line. The fix (part 1): the names
// interned through a small cache (as the XML scanner's names), so a
// repeated name costs no allocation: about 88 a line. Bounds: peak and
// allocated 96 bytes a line. Unsure: the slot sizes are read from the
// structures, not measured (a ContentLineData of 48 bytes may take a slot
// of 64); the gain is one string a line, small. Debug only (managed).
TEST(EncodingMemorySurvey, D13_ContentLineNamesPerLine) {
    auto gen = [](size_t n) {
        std::string text = "BEGIN:VCALENDAR\r\nVERSION:2.0\r\nPRODID:-//survey//survey//EN\r\n";
        for (size_t i = 0; i < n; ++i) {
            text += "X-A:1\r\n";
        }
        text += "END:VCALENDAR\r\n";
        return string(text);
    };
    SURVEY_LINEAR("D13", "icalendar_lines", gen, [](const string& text) { return icalendar::parse(text).has_value(); },
                  memory_linearity::Options{.n = 1000, .peak_per_unit = 96, .allocated_per_unit = 96});
}

// memory survey D14: measured 9.0 B per character on 675b0e0e2; fixed in close-encio
// xml::parse of a UTF-16LE document in memory, <a> and n characters of
// text: the scanner copies the bytes it still has (std::string raw, 2
// bytes a character), sizes its managed buffer at 3 bytes per byte of
// input (6 a character, zero-filled), decodes into it, and the tree's text
// is 1 more: about 9 bytes a character held. The fix (part 1): decode
// straight from the text in memory (no raw copy) into a buffer sized by
// the encoding (UTF-16: 3 bytes of UTF-8 at most for 2 bytes, 3 a
// character), and the text's string (1): about 4 bytes a character.
// Bounds: peak 5, allocated 6 bytes a character (2 bytes of input). Debug
// only (the buffer and the tree are managed).
TEST(EncodingMemorySurvey, D14_Utf16InMemoryCopiedWithTripleRoom) {
    auto gen = [](size_t n) { return string(survey_utf16le("<a>" + std::string(n, 'x') + "</a>")); };
    SURVEY_LINEAR("D14", "utf16le", gen, [](const string& text) { return xml::parse(text).has_value(); },
                  memory_linearity::Options{.n = 65536, .peak_per_unit = 5, .allocated_per_unit = 6});
}

// memory survey D15: measured 8.5 MB unmanaged and 33.6 MB managed retained after an 8 MiB text on 675b0e0e2; fixed in close-encio
// An xml::reader over a stream: <r><t>, a text of 8 MiB starting with &amp;
// (so the whole text goes through _scratch), </t>, then 10 000 <e/>, </r>.
// The scanner's buffer (managed vector<char>) doubles to hold the text
// token, 16 MiB, and _scratch (a std::string then; managed from DESIGN 870,
// counted plain memory from DESIGN 1418) keeps its 8 MiB capacity: the
// reader holds about 24 MiB to its end. Measured as for D8: the reader
// alive after the last token, the unmanaged bytes live on this thread above
// what they were before it was made, the managed bytes live after a full
// cycle above what they are once it is gone. The fix (part 1): after a
// token past 64 KiB, the buffer and the scratch go back to an io block.
// Then the reader holds an io block (8 KiB) managed and a small token's
// scratch: Bounds: each under 64 KiB.
TEST(EncodingMemorySurvey, D15_XmlReaderKeepsTheLargestToken) {
    ASSERT_TRUE(memory_meter::unmanaged_counted());
    size_t managed_with = 0;
    int64_t unmanaged_held = 0;
    size_t tokens = 0;
    bool failed = false;
    size_t input = 0;
    survey_warm([&] { tokens = 0; off_frame([&] {
        std::string doc = "<r><t>&amp;" + std::string(size_t(8) << 20, 'x') + "</t>";
        for (int i = 0; i < 10000; ++i) {
            doc += "<e/>";
        }
        doc += "</r>";
        input = doc.size();
        sgcl::io::reader in(sgcl::make_tracked<enc_test::dribble>(std::move(doc), 64 * 1024));
        const int64_t live0 = survey_unmanaged_live();
        xml::reader r(in);
        while (auto t = r.next()) {
            ++tokens;
        }
        failed = bool(r.last_error());
        unmanaged_held = survey_unmanaged_live() - live0;
        managed_with = survey_managed_live();
    }); });
    collector::clear_stack();
    const size_t managed_without = survey_managed_live();
    const size_t managed_held = managed_with > managed_without ? managed_with - managed_without : 0;
    std::printf("memory-survey D15: input=%zu tokens=%zu retained_unmanaged=%lld retained_managed=%zu\n", input, tokens,
                (long long)unmanaged_held, managed_held);
    EXPECT_FALSE(failed);
    EXPECT_EQ(tokens, 4u + 20000u + 1u);   // <r>, <t>, the text, </t>; an empty element's start and end each; </r>
    EXPECT_LT(unmanaged_held, int64_t(64) << 10);
    EXPECT_LT(managed_held, size_t(64) << 10);
}

// memory survey D16: measured 2.9 B per body byte on 675b0e0e2; fixed in close-encio
// email::text() of a text/plain body (UTF-8) of n bytes in lines of 76 and
// CRLF: the content copied to a std::string (mail_charset_to_utf8's
// assign), its line breaks turned to LF into a second std::string (reserved
// exact), then a managed string of that: 3 bytes held and allocated per
// byte of body. The fix (part 1): for UTF-8 and ASCII, the CRLF to LF pass
// straight from the content's view, into the result (1) or a std::string
// and its managed copy (2). Bounds: peak and allocated 2.5 bytes per byte
// (both fixes pass, today's 3 fails). Debug only (the result is managed).
TEST(EncodingMemorySurvey, D16_EmailTextCopiedThrice) {
    auto gen = [](size_t n) {
        std::string text = "From: a@example.com\r\nTo: b@example.com\r\nSubject: s\r\nMIME-Version: 1.0\r\n"
                           "Content-Type: text/plain; charset=utf-8\r\nContent-Transfer-Encoding: 8bit\r\n\r\n";
        for (size_t i = 0; i < n; i += 76) {
            text += std::string(76, 'b') + "\r\n";
        }
        return email::parse(string(text)).value();
    };
    SURVEY_LINEAR("D16", "text_body", gen, [](const email& e) { return e.text(); },
                  memory_linearity::Options{.n = 76 * 1024, .peak_per_unit = 2.5, .allocated_per_unit = 2.5});
}
