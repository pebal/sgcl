//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// xml::canonical on any document. The first byte picks the method (1.0,
// 1.1, exclusive), the comments, an InclusiveNamespaces list, and which
// element of the document is the subtree or the part left out; the rest is
// the document, read with its comments and white space. What must hold: the
// canonical form of the whole document, of an element's subtree, and of
// the document without an element is made without a fault, and each is a
// document that reads, whose canonical form by the same method is itself;
// the same of canonicalize over the text, which writes the comments and
// instructions around the root too.
// Built with libFuzzer (tests/fuzz/run.sh tests/encoding/fuzz/c14n_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/encoding/encoding.h>

#include <cstdint>
#include <string_view>

namespace {
    using namespace sgcl;
    using namespace sgcl::encoding;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    // A canonical form reads and is its own canonical form
    void fixed_point(const string& c, const xml::canonical_options& o) {
        if (c.empty()) {
            return;
        }
        xml::canonical_options again;
        again.method = o.method;
        again.comments = o.comments;
        again.inclusive_prefixes = o.inclusive_prefixes;
        auto r = xml::canonicalize(c, again);
        check(bool(r));
        check(*r == c);
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1 || size > (size_t(1) << 20)) {   // inputs up to 1 MiB (DESIGN 566 point 3: SGCL_FUZZ_MAX_LEN reaches them)
        return 0;
    }
    const uint8_t mode = data[0];
    const std::string_view text(reinterpret_cast<const char*>(data) + 1, size - 1);
    xml::options read;
    read.keep_comments = true;
    read.keep_whitespace = true;
    read.max_depth = 128;
    auto doc = xml::parse(string(text), read);
    if (!doc) {
        return 0;
    }
    xml::canonical_options o;
    o.method = mode % 3 == 0 ? xml::canonical_method::c14n_1_0 : mode % 3 == 1 ? xml::canonical_method::c14n_1_1 : xml::canonical_method::exclusive;
    o.comments = (mode & 4) != 0;
    if (mode & 8) {
        o.inclusive_prefixes.push_back(string("p"));
        o.inclusive_prefixes.push_back(string("#default"));
    }
    // the whole document
    fixed_point(doc->canonical(o), o);
    // the text, with what lies around its root
    auto text_form = xml::canonicalize(string(text), o);
    check(bool(text_form));
    fixed_point(*text_form, o);
    // an element's subtree, and the document without it
    auto elements = doc->select("//*");
    if (!elements || elements->empty()) {
        return 0;
    }
    const xml& e = (*elements)[size_t(mode >> 4) % elements->size()];
    xml::canonical_options s = o;
    s.subtree = e;
    fixed_point(doc->canonical(s), s);
    xml::canonical_options x = o;
    x.exclude = e;
    fixed_point(doc->canonical(x), x);
    return 0;
}
