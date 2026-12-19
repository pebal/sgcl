//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// encoding::plist on any bytes, read from a buffer of exactly their size
// (ASan sees a read past it; the binary form is read where it lies). What
// must hold: a property list read is written in the binary form to bytes that
// read back and write again the same bytes; its XML form, unless to_xml
// refuses a string XML cannot hold, when it reads back, writes again the same
// text; a value refused is refused at an offset within the input. The binary
// form of a fuzzer's input exercises the trailer, the offset table, the
// references and the cycles; the XML one the DOCTYPE, the keys and the values
// of every kind.
// Built with libFuzzer (tests/fuzz/run.sh tests/encoding/fuzz/plist_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <tests/encoding/fuzz/document_invariants.h>
#include <sgcl/encoding/encoding.h>
#include <tests/fuzz/input.h>

#include <cstdint>

namespace {
    using namespace sgcl;
    using namespace sgcl::encoding;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    bool same(const vector<byte>& a, const vector<byte>& b) {
        if (a.size() != b.size()) {
            return false;
        }
        for (size_t i = 0; i < a.size(); ++i) {
            if (a[i] != b[i]) {
                return false;
            }
        }
        return true;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size > (size_t(1) << 20)) {   // inputs up to 1 MiB (DESIGN 566 point 3: SGCL_FUZZ_MAX_LEN reaches them)
        return 0;
    }
    // libFuzzer's buffer is the input's size: read where it lies
    auto p = plist::parse(span<const byte>(reinterpret_cast<const byte*>(data), size));
    if (!p) {
        check(p.error().offset() <= size);
        return 0;
    }
    sgcl_fuzz_documents::document_conversions(*p, size + 16);   // DESIGN 785: the family's invariants on every node
    // the binary form: read back, written again byte for byte
    const vector<byte> b = p->to_binary();
    sgcl_fuzz::exact copy(b.data(), b.size());
    auto again = plist::parse(copy.bytes());
    check(bool(again));
    check(same(again->to_binary(), b));
    // == walks both (a loop over their containers): the same bytes read
    // twice are equal (two NaN reals are)
    auto twice = plist::parse(copy.bytes());
    check(bool(twice) && *twice == *again);
    // the XML form: refused (invalid_argument, as plistlib refuses it) for
    // a string a binary property list may hold and XML 1.0 cannot (a control
    // character); when it reads back, the same text again
    string x;
    try {
        x = p->to_xml();
    } catch (const invalid_argument&) {
        return 0;
    }
    auto back = plist::parse(x);
    if (back) {
        check(back->to_xml() == x);
    }
    // the values read without a fault
    (void)p->size();
    (void)(*p)[size_t(0)];
    (void)(*p)[string("a")];
    return 0;
}
