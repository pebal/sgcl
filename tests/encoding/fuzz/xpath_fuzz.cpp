//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// encoding::xpath on any expression and any document: the input is the
// expression, a NUL, and the XML (a document of its own when there is no
// NUL). The expression is compiled from a buffer of exactly its size (ASan
// sees a read past it), with the prefixes p and q bound. What must hold: an
// expression refused is refused at a place within it, and parse agrees with
// the parser; one compiled gives its own text back and runs over the
// document without a fault in every form: select gives no more nodes than
// nodes, both nothing for an expression of another type than a node-set,
// and every tree node select gives is a node of the document; the boolean
// of a node-set is whether it has nodes; the run's fast steps (a union of
// overlapping axes or the axes gathered, filtered once by predicates of
// the node alone, an axis taken only to a position or, for a path a
// predicate tests, to its first node, by a walk or an index), comparisons of
// node-sets and id()'s index give what the plain ones give, node by node
// and pair by pair.
// Built with libFuzzer (tests/fuzz/run.sh tests/encoding/fuzz/xpath_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/encoding/encoding.h>
#include <tests/fuzz/input.h>

#include <cstdint>
#include <cstring>
#include <string_view>

namespace {
    using namespace sgcl;
    using namespace sgcl::encoding;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    // Whether n is t or a node under it
    bool inside(const xml& t, const xml& n, int depth = 0) {
        if (t == n) {
            return true;
        }
        if (depth > 600) {
            return false;
        }
        for (const xml& c : t.children()) {
            if (inside(c, n, depth + 1)) {
                return true;
            }
        }
        return false;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size > (size_t(1) << 20)) {   // inputs up to 1 MiB (DESIGN 566 point 3: SGCL_FUZZ_MAX_LEN reaches them)
        return 0;
    }
    const std::string_view in(reinterpret_cast<const char*>(data), size);
    const size_t nul = in.find('\0');
    sgcl_fuzz::exact expression(in.substr(0, nul));
    if (expression.size() > 512) {
        return 0;   // the expression's own cost, not the parser's, past this
    }
    const std::string_view text = nul == std::string_view::npos
                                      ? std::string_view("<r xmlns:p='urn:p' id='0'><p:a x='1' xml:id='i1'>t<!--c--><?pi d?></p:a><b xmlns='urn:q'>2<c/>3</b><a>4.5</a></r>")
                                      : in.substr(nul + 1);
    map<string, string> ns;
    ns.insert_or_assign(string("p"), string("urn:p"));
    ns.insert_or_assign(string("q"), string("urn:q"));
    // the parser over the exact buffer
    auto d = make_tracked<encoding::detail::XPathData>();
    encoding::detail::XPathParser parser(expression.view(), &ns, *d);
    error failed;
    const bool ok = parser.parse(failed);
    if (!ok) {
        check(failed.offset() <= expression.size());
    }
    const string source(expression.view());
    auto x = xpath::parse(source, ns);
    check(bool(x) == ok);
    if (!x) {
        return 0;
    }
    check(x->to_string() == source);
    xml::options o;
    o.keep_comments = true;
    o.max_depth = 64;
    auto doc = xml::parse(string(text), o);
    if (!doc) {
        return 0;
    }
    // the run within a bound first (DESIGN 560): past it, limit_exceeded
    // from every bounded form and none of the unbounded runs (an
    // expression of nested predicates over descendant axes runs for
    // hours); within it, the values of the unbounded forms
    const xpath::options bound{.max_nodes = size_t(1) << 16};
    auto bounded_text = x->string_of(*doc, bound);   // a run of every type (nodes and select run none for a value of another)
    if (!bounded_text) {
        check(bounded_text.error().code() == errc::limit_exceeded);
        check(!x->number_of(*doc, bound) && !x->boolean_of(*doc, bound));
        check(x->type() != xpath::result_type::node_set || (!x->select(*doc, bound) && !x->nodes(*doc, bound)));
        return 0;
    }
    auto bounded = x->nodes(*doc, bound);
    check(bool(bounded));
    auto picked = x->select(*doc);
    auto all = x->nodes(*doc);
    check(bounded->size() == all.size());
    for (size_t i = 0; i < all.size(); ++i) {
        check((*bounded)[i].kind == all[i].kind && (*bounded)[i].value == all[i].value && (*bounded)[i].text == all[i].text);
    }
    auto bounded_picked = x->select(*doc, bound);
    check(bounded_picked && *bounded_picked == picked);
    check(*bounded_text == x->string_of(*doc));
    check(picked.size() <= all.size());
    if (x->type() != xpath::result_type::node_set) {
        check(picked.empty() && all.empty());
    } else {
        check(x->boolean_of(*doc) == !all.empty());
    }
    for (size_t i = 0; i < picked.size() && i < 32; ++i) {
        check(inside(*doc, picked[i]));
    }
    (void)x->string_of(*doc);
    (void)x->number_of(*doc);
    // the fast run against the plain one
    encoding::detail::XPathRun fast(*d, *doc);
    encoding::detail::XPathRun plain(*d, *doc);
    plain.plain(true);
    const auto a = fast.evaluate();
    const auto b = plain.evaluate();
    check(a.type == b.type);
    check(a.nodes == b.nodes);
    check(fast.to_string(a) == plain.to_string(b));
    return 0;
}
