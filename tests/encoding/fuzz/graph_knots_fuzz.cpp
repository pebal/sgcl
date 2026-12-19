//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The tools over describe where one address is several objects (DESIGN 1653):
// the input is a graph of tests/encoding/graph_knots.h, a base's pointer
// beside the derived one's, a first member's beside its owner's, sets of
// pointers inside the objects, and of values that hold pointers or such sets,
// cycles; and a second graph of the same bytes
// with one bit changed, which the first two bytes pick; and two values whose
// fields lead into one graph. What must hold, by
// calls and by kept places: deep_equal of each field alone answers as a model
// of the largest relation does; diff_fields' changes are the fields that
// differ so; the knots one deep_equal reads stay within its bound by the
// number of objects, and those of diff_fields' comparisons within one by the
// objects and links, through a getter that makes an object at each call too; a
// set changed while it is compared, its count kept, is refused or answered,
// and no value it no longer has is read; of small graphs the same answers
// where the hashes of classes are cut to a few bits; sets of values without an
// object in them, their elements' hashes cut too, their hash maps of another
// capacity and with two keys of one text, are equal where the values are
// (DESIGN 1656); diff_fields with its limits cut is empty exactly where the
// values are equal, and its paths, put together, are the whole ones (DESIGN
// 1657); through getters and a value form that make objects of what the
// objects hold by value, at each call, it is so too, its texts within the
// page's bound; maps of the program's own over the knots say the same whether
// their iterator gives the map's entries, makes them anew or holds one itself
// (DESIGN 1657, round 2); clone(x) == x; cbor there and back gives x; validate finds a derived field past its limit wherever the object is
// reached. A graph has at most MostObjects knots, what its first byte can
// say. How many graphs differed,
// and how many held an object met by two types, is printed at the run's end,
// and a run of 1000 graphs or more fails with none of either, or with no two
// equal. Not metered: the graphs' size is capped, not the input's, and an
// input is walked some hundred times.
// Built with libFuzzer (tests/fuzz/run.sh tests/encoding/fuzz/graph_knots_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/encoding/detail/graph.h>
#include <tests/encoding/diff_bound.h>
#include <tests/encoding/graph_knots.h>
#include <tests/fuzz/memory.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace {
    struct Reach {
        size_t graphs = 0, differ = 0, two_types = 0, refused = 0, plains_equal = 0, cut = 0, shortened = 0, anew = 0, maps = 0;
    };
    Reach reach;

    void report() {
        std::fprintf(stderr, "graph_knots_fuzz: %zu graphs, %zu of them two that differ, %zu with an object met by two types; the most work %.2f of the bound's 3; %zu comparisons refused as a set changed; %zu sets of values, %zu of them of two that are equal; %zu changes with the limits cut, %zu paths begun at an earlier one; %zu changes through objects made anew; %zu pairs of maps of the program's own with entries in them\n",
                     reach.graphs, reach.differ, reach.two_types, graph_knots::worst, reach.refused, 2 * reach.graphs, reach.plains_equal, reach.cut, reach.shortened, reach.anew, reach.maps);
        if (reach.graphs >= 1000 && (reach.differ == 0 || reach.differ == reach.graphs || reach.two_types == 0 || reach.plains_equal == 0 || reach.plains_equal == 2 * reach.graphs || reach.shortened == 0 || reach.anew == 0 || reach.maps == 0)) {
            __builtin_trap();
        }
    }

    // diff_fields with its limits cut (DESIGN 1657): empty exactly where the
    // values are equal; a path that begins at an earlier change the one the
    // uncut limit gives; both values the other way round as many changes
    std::string cut_is_wrong(const graph_knots::drawing& a, const graph_knots::drawing& b, uint8_t by) {
        using namespace sgcl::encoding;
        using sgcl::encoding::detail::graph_bounds;
        using sgcl::encoding::detail::GraphBounds;
        const bool same = deep_equal(a, b);
        const size_t met_again[] = {0, size_t(1) + by % 64, size_t(by) * 8, GraphBounds{}.met_again};
        graph_bounds = {.met_again = met_again[by & 3], .whole_path = SIZE_MAX / 4, .long_paths = SIZE_MAX / 4};
        const auto whole = diff_fields(a, b);
        const auto turned = diff_fields(b, a);
        graph_bounds.whole_path = by % 16;
        graph_bounds.long_paths = by % 100;
        const auto cut = diff_fields(a, b);
        graph_bounds = GraphBounds{};
        reach.cut += cut.size();
        if (whole.empty() != same || turned.empty() != same) {
            return "with the limit cut: deep_equal " + std::to_string(same) + ", " + std::to_string(whole.size()) + " and " + std::to_string(turned.size()) + " changes";
        }
        const std::vector<std::string> given = diff_bound::paths_of(cut), expected = diff_bound::paths_of(whole);
        for (const std::string& p : given) {
            reach.shortened += p.starts_with("#(");
        }
        return diff_bound::whole_paths(given) == expected ? "" : "paths cut are not the paths";
    }

    void none_wrong(const std::string& wrong) {
        if (!wrong.empty()) {
            std::fprintf(stderr, "graph_knots_fuzz: %s\n", wrong.c_str());
            __builtin_trap();
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    using namespace graph_knots;
    if (size < 3 || size > (size_t(1) << 20)) {
        return 0;
    }
    const sgcl_fuzz::unmetered off;
    static const bool reported = std::atexit(report) == 0;
    (void)reported;
    static const root_ptr<counted> view = make_tracked<counted>();
    static const root_ptr<made_anew> anew = make_tracked<made_anew>(noted::Long), bare = make_tracked<made_anew>(size_t(0));
    bytes in{data + 2, size - 2};
    const made a = build(in);
    in.changed = data[0];
    in.by = uint8_t(1u << (data[1] & 7));
    const made b = build(in);
    in.other_ids = true;
    const made apart = build(in);   // no object of it like one of a's: a change at every pair
    in.other_ids = false;
    ++reach.graphs;
    reach.two_types += two_types(a.d);
    none_wrong(work_is_wrong(a, b.d, *view));
    none_wrong(work_is_wrong(a, a.other, *view));
    none_wrong(work_is_wrong(a, clone(a.other), *view));   // its objects, so its sets' elements, in another order
    none_wrong(work_is_wrong(a, b.d, *view, true));   // a getter that makes its objects anew hides how often a pair is met
    none_wrong(work_is_wrong(a, a.other, *view, true));
    reach.differ += !deep_equal(a.d, b.d);
    for (unsigned i = 0; i < 6; ++i) {   // six moments and places of the change
        outcome what;
        none_wrong(change_is_wrong(a.d, a.other, uint8_t(data[0] + i * 43), data[1] + i, i % 3 != 0, what));
        reach.refused += what == outcome::refused;
    }
    unsigned& hash_bits = sgcl::encoding::detail::graph_class_hash_bits;
    const unsigned few[] = {64, 0, 2, 5};
    const unsigned bits = few[(data[1] >> 3) & 3];
    bytes one{data + 2, size - 2};
    const plains p = build_plains(one, false), q = build_plains(one, true);
    one.changed = in.changed;
    one.by = in.by;
    const plains other = build_plains(one, true);
    for (const bool places : {false, true}) {
        bool& by_places = sgcl::encoding::detail::graph_walks_by_places;
        by_places = places;
        hash_bits = a.objects <= 32 ? bits : 64;   // (a class of one hash costs its kinds times its objects)
        none_wrong(diff_is_wrong(a.d, b.d));
        none_wrong(diff_is_wrong(a.d, a.other));
        none_wrong(cut_is_wrong(a.d, b.d, data[0]));
        none_wrong(cut_is_wrong(a.d, a.other, uint8_t(data[0] * 5 + data[1])));
        none_wrong(anew_is_wrong(a, places ? a.other : b.d, *anew, *bare, reach.anew));
        none_wrong(anew_is_wrong(a, apart.d, *anew, *bare, reach.anew));
        none_wrong(maps_are_wrong(a.d, places ? a.other : b.d, !places));
        reach.maps += !a.d.knots.empty();
        hash_bits = bits;
        for (const plains* second : {&q, &other}) {
            bool equal = false;
            none_wrong(plains_are_wrong(p, *second, equal));
            reach.plains_equal += !places && equal;
        }
        hash_bits = 64;
        none_wrong(value_is_wrong(a.d));
        none_wrong(limit_is_wrong(a.d, a.d.one));
        by_places = false;
    }
    return 0;
}
