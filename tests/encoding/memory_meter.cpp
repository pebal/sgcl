//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The memory meter on real calls (DESIGN 556, 560): a JSON Schema validation
// as deep as its instance, an XPath expression parsed, an ASN.1 stream, a
// media type's parameters, the tables of deep_hash and deep_equal. The bounds
// hold what the calls cost when the meter came (Debug, 2026-10-11, the numbers
// in the comments) with about half again of room: they catch a cost per unit
// that grows, they do not judge the present one.
#include <tests/encoding/common.h>
#include <tests/common/memory_meter.h>
#include <tests/types.h>
#include <sgcl/core/sorted_set.h>

#include <string>

namespace {
    using namespace sgcl::encoding;

    // {"child": {"child": ... {} ...}}, n levels
    std::string nested_objects(size_t n) {
        std::string text;
        for (size_t i = 0; i < n; ++i) {
            text += "{\"child\": ";
        }
        text += "{}";
        text.append(n, '}');
        return text;
    }
}

// A recursive schema over an instance n levels deep: the validation alone
// is measured (the instance parsed and the schema compiled before). A level
// is two frames of the walk's stack (the level's schema and the $ref of
// "child"), 232 B each (224 until DESIGN 955 added the places of the
// level's base and resource in the schema's list of URIs, 2 x 4 B), and an
// entry of the open references (OpenRef, 24 B).
// Before DESIGN 560 a frame was 456 B (two Results with their sets, oneOf's
// annotations, two strings of URIs: fields of a few keywords, made now when
// one needs them) and each level filled two sets of the property names
// matched, read only by additionalProperties and the unevaluated keywords:
// 1479 B of peak a level; then 248 B, until the fields of oneOf (the first
// two matches), prefixItems (the items it took) and patternProperties (the
// pattern under way) came to share 16 B, the one keyword at a time a level
// evaluates.
//
// The bound from those sizes. The frames' blocks (detail/frame_stack.h)
// double and are never moved: past the 8 inline frames block k holds
// 8·2^k (and a header of 16 B), so a walk of 2n + 1 frames has its blocks
// full when 2n + 1 is one less than a power of two: n = 511 (1 023 frames,
// blocks of 8 to 512) and 2 044 at 4n (4 089 of 4 095), where the frames cost
// 3 072 frames over the 3n levels, 464.9 B a level (the 224 B frame 448.9,
// the 248 B one 497.0).
// The two blocks that come at 4n (1 024 and 2 048 frames) are past 127 KB,
// whole 16 KB pages: 16 KB each at most (21.4 B a level). The open
// references are a std::vector doubling from 1 (512 and 2 048 entries at the
// end): 48.1 B a level allocated (every block before the last as many bytes
// again), 36.1 at the peak (the last two blocks, the old one copied into the
// new). The allocator's rounding (the meter counts malloc_size) is the
// one allowance, a block's worst each, whatever the allocator's cache held
// before: a large block (past 127 KB on macOS) is its request rounded up to
// whole 16 KB pages, + 16 368 B at most (probed 2026-10-14: a block freed
// before, 200 KB to 512 KB, was never handed out for a smaller request;
// glibc maps such blocks in 4 KB pages); a small one (the references'
// blocks of 1 024 and 2 048 entries, the two 4n has past n's, at the peak
// and allocated) is rounded to 512 B at most (glibc adds a word); a block
// both sizes make rounds alike in both and cancels. The vector's blocks
// are multiples of 512 B, so they round by nothing on macOS today; the
// allowance is 0.7 B a level, in place of the byte of slack the bound had
// (a reviewer's note, 2026-10-12): peak 523.0 B and allocated 535.0 B a
// level at most (507.0 and 519.0 with the 224 B frame).
// Measured at n = 511 and 2 044 (Debug, macOS, 2026-11-02, DESIGN 955's
// 232 B frame): peak 517.1 B, allocated 529.1 B a level (506.4 and 518.4
// with the 224 B frame, 2026-10-12); with the 248 B frame (the base's
// json_schema.h then) 549.1 and 561.2, past both bounds.
TEST(EncodingMemory, DeepJsonSchemaValidation) {
    constexpr size_t n = 511;
    constexpr double Frames = 232.0 * (4096 - 1024) / (3 * n);
    constexpr double Rounding = 2 * 16384.0 / (3 * n);         // the frames' two large blocks
    constexpr double Small = 2 * 512.0 / (3 * n);              // the references' two blocks past n's
    constexpr double Peak = Frames + Rounding + Small + 24.0 * ((2048 + 1024) - (512 + 256)) / (3 * n);
    constexpr double Allocated = Frames + Rounding + Small + 24.0 * ((4096 - 1) - (1024 - 1)) / (3 * n);
    json_schema::options o;
    o.max_depth = 5000;   // the walk's levels: two a level of the instance and the root's
    auto schema = json_schema::compile(json::parse(string(R"({"type": "object", "properties": {"child": {"$ref": "#"}}})")).value(), o).value();
    auto gen = [](size_t k) {
        json::options p;
        p.max_depth = 5000;
        return json::parse(string(nested_objects(k)), p).value();
    };
    EXPECT_MEMORY_LINEAR(gen, [&](const json& instance) { return schema.valid(instance); },
                         memory_linearity::Options{.n = n, .peak_per_unit = Peak, .allocated_per_unit = Allocated});
}

// The compile scan at the depth batch A opened (DESIGN 545/546, 585 pt 4):
// its limit of 10 000 levels went when it became iterative (frames on the
// heap, the pointers of the live levels in one buffer), so a schema as deep
// as its JSON parses is scanned whole. What the limit hid is memory a level;
// here a chain of "not" k levels deep ({"not": {"not": ... true}}, 8 bytes of
// text a level) is compiled at k = 2 000 and 8 000, the unmanaged bytes
// (Release counts them; the compiled schema's managed strings are counted in
// Debug by the validation tests above) per level of the difference bounded.
// Measured at k = 2 000 and 8 000 (Release, macOS, 2026-10-14, two runs
// alike): peak 112.1 B and allocated 131.7 B a level, about one allocation a
// level (the compiled schema's node and the scan's frame and pointer bytes,
// against 8 bytes of text); the bounds are half again of that, as this file's
// other bounds: 168 B peak, 200 B allocated. A copy of the pointer ("/not/...")
// per frame (pitfall 10) grows with k, thousands of bytes a level here: it fails them.
TEST(EncodingMemory, DeepJsonSchemaCompile) {
    auto gen = [](size_t k) {
        std::string text;
        for (size_t i = 0; i < k; ++i) {
            text += "{\"not\": ";
        }
        text += "true";
        text.append(k, '}');
        json::options p;
        p.max_depth = 100000;
        return json::parse(string(text), p).value();
    };
    EXPECT_MEMORY_LINEAR(gen, [](const json& schema) { return json_schema::compile(schema).has_value(); },
                         memory_linearity::Options{.n = 2000, .peak_per_unit = 168, .allocated_per_unit = 200,
                                                   .which = memory_linearity::memory::unmanaged});
}

// validate() where each level's anyOf has a branch that fails and one that
// matches: a violation a level made and dropped. Its paths are as deep as
// its level, and a copy of them for each violation allocated O(n^2): peak
// 345 296 and 3 459 456 B, allocated 742 736 and 9 407 808 B at n = 100 and
// 400. Kept as places of the levels in a shared buffer, a level's made
// once, the strings made only for the violations reported (none here), a
// level costs what valid() costs, its anyOf's frame and the places of its
// two frames (72 B and their steps' few characters each). At n = 100 and
// 400 (Debug, 2026-10-12): peak 111 212 and 449 900 B, allocated 154 028
// and 629 740 B: 1129 B of peak and 1586 B allocated a level; the bounds
// about 1.5 times that.
TEST(EncodingMemory, DeepJsonSchemaDroppedViolations) {
    json_schema::options o;
    o.max_depth = 2000;
    auto schema = json_schema::compile(json::parse(string(R"({"anyOf": [{"required": ["x"]}, true], "properties": {"child": {"$ref": "#"}}})")).value(), o).value();
    auto gen = [](size_t n) { return json::parse(string(nested_objects(n))).value(); };
    EXPECT_MEMORY_LINEAR(gen, [&](const json& instance) { return schema.validate(instance).size(); },
                         memory_linearity::Options{.n = 100, .peak_per_unit = 1700, .allocated_per_unit = 2400});
}

// validate() over an array of n empty objects whose items' anyOf drops a
// violation each: the places of the levels a drop keeps go when their level
// ends (the item's, then nothing is left of it), so the walk holds the same
// few places whatever the width; kept to the end they were about 90 B an
// item (the review of DESIGN 560). At n = 1000 and 4000 (Debug,
// 2026-10-12): peak 860 B both, allocated 49 244 and 193 244 B: 0 B of
// peak and 48 B allocated an item, the message of its violation made and
// dropped at once (the bounds 8 and 72)
TEST(EncodingMemory, WideJsonSchemaDroppedViolations) {
    auto schema = json_schema::compile(json::parse(string(R"({"items": {"anyOf": [{"required": ["x"]}, true]}})")).value()).value();
    auto gen = [](size_t n) {
        std::string text = "[";
        for (size_t i = 0; i < n; ++i) {
            text += i ? ", {}" : "{}";
        }
        text += "]";
        return json::parse(string(text)).value();
    };
    EXPECT_MEMORY_LINEAR(gen, [&](const json& instance) { return schema.validate(instance).size(); },
                         memory_linearity::Options{.n = 1000, .peak_per_unit = 8, .allocated_per_unit = 72});
}

// An XPath of n steps, a/a/.../a, parsed. At n = 250 and 1000: peak 61 480
// and 245 800 B, allocated 98 312 and 393 224 B (21 and 25 allocations):
// 245.8 B of peak and 393.2 B allocated a step of two characters.
TEST(EncodingMemory, XPathParse) {
    auto gen = [](size_t n) {
        std::string e = "a";
        for (size_t i = 1; i < n; ++i) {
            e += "/a";
        }
        return string(e);
    };
    EXPECT_MEMORY_LINEAR(gen, [](const string& e) { return xpath::parse(e).has_value(); },
                         memory_linearity::Options{.n = 250, .peak_per_unit = 384, .allocated_per_unit = 600});
}

// asn1::parse from a stream: a header claiming 16 MB of content (a SEQUENCE
// of length 0xf9bff3, then two bytes) held 16 MB before the stream ended
// (the fuzzer's input of 6 bytes). The content is read in pieces as it
// comes, 64 KiB first: the call holds about that much.
TEST(EncodingMemory, Asn1StreamClaimsAreNotTakenAtTheirWord) {
    if (!memory_meter::managed_counted) {
        GTEST_SKIP() << "the buffer is managed memory, counted in Debug builds only";
    }
    const std::string claim("\x30\x83\xf9\xbf\xf3\x00\x00", 7);
    // what a process makes once, first: under TSan the meter counts malloc
    // too (the sanitizer's hooks), and the first parse held 264 KB in 28
    // blocks it never gave back (made once: none after a parse before it),
    // which elsewhere come from malloc directly, uncounted
    (void)asn1::parse(sgcl::io::reader(sgcl::make_tracked<enc_test::dribble>(claim, 4096)));
    sgcl::io::reader in(sgcl::make_tracked<enc_test::dribble>(claim, 4096));
    memory_meter m;
    auto r = asn1::parse(in);
    m.stop();
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), errc::unexpected_end);
    EXPECT_LT(m.peak_bytes(), size_t(256) << 10) << m.describe();
}

// mime::parse of n parameters, ";a0=1;a1=1;...": the parameters' pieces in
// one vector, sorted into their names' order to be joined, no table over
// them. With a table (DESIGN 540 to 04ef7e900: a node with a key string of
// name, section and form for each piece, and an index of the names) a
// parameter was two allocations of its own: 557 and 2043 unmanaged
// allocations at n = 250 and 1000, and 4 (176 B) for one parameter. Sorted
// (Debug, 2026-10-12): 23 and 22, and 2 (112 B) for one, the vectors' growth
// alone; at n = 250 and 1000 peak 89 096 and 183 360 B, allocated 134 040
// and 273 360 B: 126 B of peak and 186 B allocated a parameter of 6 to 8
// characters (a piece of 64 B, the vectors' doubling, the parameter made).
TEST(EncodingMemory, MimeParameters) {
    auto gen = [](size_t n) {
        std::string s = "text/plain";
        for (size_t i = 0; i < n; ++i) {
            s += ";a" + std::to_string(i) + "=1";
        }
        return string(s);
    };
    // the allocations first: unmanaged memory is counted in Release too,
    // where the linearity below is skipped; under TSan through the
    // sanitizer's malloc hooks (tests/common/memory_meter.cpp)
    ASSERT_TRUE(memory_meter::unmanaged_counted());
    const string many = gen(1000);
    const string one = "text/html; charset=utf-8";
    (void)mime::parse(one);   // what a process makes once
    memory_meter m;
    auto r = mime::parse(many);
    m.stop();
    ASSERT_TRUE(r);
    EXPECT_LT(m.unmanaged().allocations, 64u);   // not an allocation a parameter
    memory_meter m1;
    auto r1 = mime::parse(one);
    m1.stop();
    ASSERT_TRUE(r1);
    EXPECT_LE(m1.unmanaged().allocations, 2u);   // the list of pieces and the list of parameters
    EXPECT_MEMORY_LINEAR(gen, [](const string& s) { return mime::parse(s).has_value(); },
                         memory_linearity::Options{.n = 250, .peak_per_unit = 192, .allocated_per_unit = 288});
}

// ---------------------------------------------------------------- the tools over describe

namespace {
    struct cell {
        int32_t v = 0;
        tracked_ptr<cell> next;

        void describe(field_list& f) {
            f.add("v", v);
            f.add("next", next);
        }
    };

    struct cells {
        sgcl::vector<tracked_ptr<cell>> all;

        void describe(field_list& f) {
            f.add("all", all);
        }
    };

    // n objects, each its own (paired: n two-cycles, each a pair of objects
    // pointing to each other, the vector holding the first of each)
    tracked_ptr<cells> distinct_cells(size_t n, bool paired) {
        tracked_ptr<cells> c = make_tracked<cells>();
        for (size_t i = 0; i < n; ++i) {
            tracked_ptr<cell> x = make_tracked<cell>();
            x->v = int32_t(i);
            if (paired) {
                tracked_ptr<cell> y = make_tracked<cell>();
                y->v = -int32_t(i);
                x->next = y;
                y->next = x;
            }
            c->all.push_back(x);
        }
        return c;
    }

    struct two_cells {
        tracked_ptr<cells> a;
        tracked_ptr<cells> b;
    };

    // An element of a set kept in the order of a number the description
    // leaves out: two sets of the same names in another order of it make a
    // tentative match fail on its first candidate
    struct tagged {
        int32_t order = 0;
        string name;

        void describe(field_list& f) {
            f.add("name", name);
        }
    };

    struct by_order {
        bool operator()(const tracked_ptr<tagged>& a, const tracked_ptr<tagged>& b) const noexcept {
            return a->order < b->order;
        }
    };

    struct tagged_sets {
        sgcl::vector<sgcl::sorted_set<tracked_ptr<tagged>, by_order>> all;

        void describe(field_list& f) {
            f.add("all", all);
        }
    };

    struct two_sets {
        tracked_ptr<tagged_sets> a;
        tracked_ptr<tagged_sets> b;
    };

    tracked_ptr<tagged> tag(int32_t order, const char* name) {
        tracked_ptr<tagged> t = make_tracked<tagged>();
        t->order = order;
        t->name = string(name);
        return t;
    }
}

// deep_hash of n objects, each reached once: the memo of the objects (a
// slot of 24 bytes each, at most three quarters full: 32 to 64 bytes an
// object, 96 while it doubles) and the vector's parts waiting in the
// walk's side buffer (24 bytes each, doubling: up to 48), the memo's
// doubling after the parts are all there: at most 144 bytes of peak an
// object. Allocated: each doubling of the memo allocates the table again
// (24 x 2 x 8/3 = 128 bytes an object at most), of the parts (24 x 2 x 2 =
// 96): 224. At n = 1000 and 4000 (Debug, 2026-10-12): peak 98 304 and
// 393 216 B, allocated 145 536 and 587 904 B: 98.3 B of peak and 147.5 B
// allocated an object (the memo's 2048 and 8192 slots, the parts' 1024
// and 4096). The old tables (a set and a map of nodes) took a node of 32
// bytes twice an object, one kept, and a bucket each
TEST(EncodingMemory, DeepHashOfDistinctObjects) {
    auto gen = [](size_t n) { return distinct_cells(n, false); };
    EXPECT_MEMORY_LINEAR(gen, [](const tracked_ptr<cells>& c) { return deep_hash(c); },
                         memory_linearity::Options{.n = 1000, .peak_per_unit = 144, .allocated_per_unit = 224});
}

// deep_hash of n two-cycles (unit: a two-cycle, two objects): the walk's
// memo (two slots: 64 to 128 bytes, 192 while it doubles) and the vector's
// parts (24, up to 48), then the second pass the cycles call for: its
// objects reserved exactly (64 bytes each: 128), its edges (the vector's
// pointer and the two of the cycle, 8 bytes each, doubling: up to 48, 72
// while it doubles), Tarjan's stacks as deep as a component (two). At
// most 128 + 128 + 48 + 72 = 376 bytes of peak a unit; allocated: the
// memo's doublings 256, the parts' 96, the objects 128, the edges' 96: 576.
// At n = 1000 and 4000 (Debug, 2026-10-12): peak 303 200 and 1 212 512 B,
// allocated 440 624 and 1 767 728 B: 303.1 B of peak and 442.4 B allocated
// a unit
TEST(EncodingMemory, DeepHashSecondPassOfCycles) {
    auto gen = [](size_t n) { return distinct_cells(n, true); };
    EXPECT_MEMORY_LINEAR(gen, [](const tracked_ptr<cells>& c) { return deep_hash(c); },
                         memory_linearity::Options{.n = 1000, .peak_per_unit = 376, .allocated_per_unit = 576});
}

// deep_equal of two values of n objects each, every pair met once: the
// pairs assumed (a slot of 24 bytes each: 32 to 64 bytes, 96 while the
// table doubles), their log (16 bytes each, doubling: up to 32, 48 while
// it doubles) and the list of pairs put off (24, doubling: up to 48, 72
// while it doubles), all three filled while the vector is walked: at most
// 96 + 32 + 72 = 200 bytes of peak a pair. Allocated: 128 + 64 + 96 = 288.
// At n = 1000 and 4000 (Debug, 2026-10-12): peak 114 688 and 458 752 B,
// allocated 179 808 and 720 480 B: 114.7 B of peak and 180.2 B allocated a
// pair
TEST(EncodingMemory, DeepEqualOfDistinctObjects) {
    auto gen = [](size_t n) { return two_cells{distinct_cells(n, false), distinct_cells(n, false)}; };
    EXPECT_MEMORY_LINEAR(gen, [](const two_cells& t) { return deep_equal(t.a, t.b); },
                         memory_linearity::Options{.n = 1000, .peak_per_unit = 200, .allocated_per_unit = 288});
}

// deep_equal of n sets of two each side, each set's first element tried
// against a candidate that fails first (unit: a set, two pairs): the pairs
// assumed (two slots: 64 to 128 bytes, 192 while the table doubles), the
// pairs refuted (one slot: 32 to 64, 96 while it doubles) and the log of
// the assumed ones (two of 16 bytes, doubling: up to 64, 96 while it
// doubles): at most 192 + 64 + 64 = 320 bytes of peak a unit. Allocated:
// 256 + 128 + 128 = 512. At n = 1000 and 4000 (Debug, 2026-10-12): peak
// 204 832 and 819 232 B, allocated 359 696 and 1 441 040 B: 204.8 B of peak
// and 360.4 B allocated a unit
TEST(EncodingMemory, DeepEqualRefutedCandidates) {
    auto gen = [](size_t n) {
        two_sets t{make_tracked<tagged_sets>(), make_tracked<tagged_sets>()};
        for (size_t i = 0; i < n; ++i) {
            sgcl::sorted_set<tracked_ptr<tagged>, by_order> x, y;
            x.insert(tag(0, "x"));
            x.insert(tag(1, "y"));
            y.insert(tag(0, "y"));
            y.insert(tag(1, "x"));
            t.a->all.push_back(x);
            t.b->all.push_back(y);
        }
        return t;
    };
    EXPECT_MEMORY_LINEAR(gen, [](const two_sets& t) { return deep_equal(t.a, t.b); },
                         memory_linearity::Options{.n = 1000, .peak_per_unit = 320, .allocated_per_unit = 512});
}

namespace {
    // n names as short as XML's names go, all different: a letter or '_',
    // then letters, digits, '_', '.', '-' (the fuzz seed large-attributes,
    // tests/fuzz/large_seeds.py)
    std::vector<std::string> short_names(size_t n) {
        const std::string first = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_";
        const std::string rest = first + "0123456789.-";
        std::vector<std::string> names;
        for (size_t k = 0; names.size() < n; ++k) {
            std::string s(1, first[k % first.size()]);
            for (size_t m = k / first.size(); m; m = (m - 1) / rest.size()) {
                s += rest[(m - 1) % rest.size()];
            }
            names.push_back(s);
        }
        return names;
    }

    size_t xml_attributes_read(const string& doc) {
        xml::reader r(doc);
        size_t n = 0;
        while (auto t = r.next()) {
            n += t->attributes().size();
        }
        return r.last_error() ? 0 : n;
    }
}

// One start tag of n attributes, <a b='' c='' ...>, read by xml::reader
// (Q1, fix-remarks: the fuzz harness xml_stream reported 46.6 B per input
// byte a reader on such tags). An attribute holds its name (a managed
// string) and its entry in the reader's list (24 bytes, doubling) and in
// the token's (24, exact); the check that no two names are alike puts the
// attributes' indexes into a table of its own (4 bytes a slot, 1.5 to 3
// slots an attribute, unmanaged) that compares their names in place.
// Before, it put a copy of every name into a set: a managed string and the
// set's slots per attribute. Measured with the library built
// without NDEBUG (-O1, the managed counter on, as in Debug) at n = 1000 and
// 4000: peak 129 420 and 509 484 B, allocated 137 612 and 542 252 B in 1027
// and 4031 allocations: 126.7 B of peak and 134.9 B allocated an attribute
// of 6 or 7 characters (the name's string about 32, the list's doubling
// 48, the token's copy 24, the table and the offsets 20). The old set: peak
// 183 148 and 746 300 B, allocated 187 244 and 762 684 B in 3035 and 12 041
// allocations, 187.7 and 191.8 B an attribute. The bounds, 160 and 168,
// leave a quarter of room and stay below the old cost
TEST(EncodingMemory, XmlStartTagAttributes) {
    auto gen = [](size_t n) {
        std::string doc = "<a";
        for (const auto& name : short_names(n)) {
            doc += " " + name + "=''";
        }
        return string(doc + "/>");
    };
    EXPECT_MEMORY_LINEAR(gen, xml_attributes_read,
                         memory_linearity::Options{.n = 1000, .peak_per_unit = 160, .allocated_per_unit = 168});
}

// One start tag of n namespace declarations and n attributes in them
// (unit: a declaration and its attribute), <a xmlns:b='ub' ... b:x=''
// ...>: a declaration is also a binding (its prefix, a managed string, and
// its URI, the attribute's value, shared; 24 bytes in the bindings,
// doubling) and an entry of the prefixes' table; an attribute in it is
// looked up there by the view of its prefix, and the check of the
// namespaces and local names takes the indexes into a table as above. Before, the
// lookup made a managed string of the prefix and the two checks a copy of
// every key into a set. Measured as above: peak 450 996 and 1 755 580 B,
// allocated 483 764 and 1 886 652 B in 6050 and 24 058 allocations: 434.9 B
// of peak and 467.6 B allocated a unit. The old lookup and sets: peak
// 733 340 and 3 018 708 B, allocated 834 140 and 3 432 084 B in 17 002 and
// 68 026 allocations, 761.8 and 866.0 B a unit. The bounds, 560 and 600,
// leave more than a quarter of room and stay well below the old cost
TEST(EncodingMemory, XmlStartTagNamespacedAttributes) {
    auto gen = [](size_t n) {
        const auto names = short_names(n);
        std::string doc = "<a";
        for (const auto& name : names) {
            doc += " xmlns:" + name + "='u" + name + "'";
        }
        for (const auto& name : names) {
            doc += " " + name + ":x=''";
        }
        return string(doc + "/>");
    };
    EXPECT_MEMORY_LINEAR(gen, xml_attributes_read,
                         memory_linearity::Options{.n = 1000, .peak_per_unit = 560, .allocated_per_unit = 600});
}
