//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The keyring's D-Bus reader (crypto/detail/dbus.h, the client of Linux's
// Secret Service) on any bytes: the input's first byte the length of a
// signature that follows, the rest a body read by it — every type skipped,
// nested, aligned — never past the end; the signature checked as one; and
// a body written by the writer of the same values read back.
//
//   sh tests/fuzz/run.sh tests/crypto/fuzz/dbus_fuzz.cpp 300
#if !defined(_WIN32)
#include <sgcl/crypto/crypto.h>
#include <src/crypto/detail/dbus.h>   // the D-Bus reader (the library's, DESIGN 571)

#include <cstdint>
#include <cstdlib>
#include <string_view>

namespace {
    namespace dbus = sgcl::crypto::detail::dbus;

    void check(bool ok, const char* what) {
        if (!ok) {
            std::fprintf(stderr, "dbus_fuzz: %s\n", what);
            std::abort();
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* p, size_t size) {
    if (size < 1) {
        return 0;
    }
    const size_t sl = std::min<size_t>(p[0], size - 1);
    std::string_view sig(reinterpret_cast<const char*>(p + 1), sl);
    dbus::Reader r;
    r.p = p + 1 + sl;
    r.size = size - 1 - sl;
    std::string_view rest = sig;
    for (int i = 0; i < 64 && !rest.empty() && r.ok; ++i) {
        r.skip(rest);
        check(r.at <= r.size, "the reader went past the end");
    }
    std::string_view probe = sig;
    (void)dbus::Reader::skip_signature(probe);
    // the writer's bytes read back
    dbus::Writer w;
    w.string(std::string_view(reinterpret_cast<const char*>(p), size));
    w.signature(sig.substr(0, std::min<size_t>(sig.size(), 255)));
    const size_t a = w.begin_array(8);
    w.begin_struct();
    w.bytes(p, size);
    w.end_array(a);
    dbus::Reader back;
    back.p = w.b.data();
    back.size = w.b.size();
    std::string_view s, g;
    check(back.string(s) && s.size() == size, "a string written and read back");
    check(back.signature(g), "a signature written and read back");
    size_t end;
    check(back.array(8, end) && back.struct_start(), "an array written and read back");
    return 0;
}
#else
extern "C" int LLVMFuzzerTestOneInput(const uint8_t*, size_t) {
    return 0;
}
#endif
