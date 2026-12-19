//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A volume that refuses fsetattrlist(2), for a child process of tests_io
// (tests/io/copy_dir.cpp): inserted by DYLD_INSERT_LIBRARIES, it interposes
// the system's fsetattrlist with a function that sets nothing and fails with
// the errno SGCL_TEST_REFUSE_ERRNO names (ENOTSUP when unset), as a volume
// whose format does not take the call answers (setattrlist(2)). It counts
// the calls; the child reads the count through
// sgcl_test_refused_setattr_calls (dlsym). macOS only: dyld's __interpose
// section.
#include <cerrno>
#include <cstddef>
#include <cstdlib>
#include <unistd.h>

namespace {
    unsigned long refused_calls = 0;

    int refused_fsetattrlist(int, void*, void*, size_t, unsigned int) {
        ++refused_calls;
        const char* e = std::getenv("SGCL_TEST_REFUSE_ERRNO");
        errno = e && *e ? std::atoi(e) : ENOTSUP;
        return -1;
    }

    struct Interpose {
        const void* replacement;
        const void* replaced;
    };

    __attribute__((used)) const Interpose interposers[] __attribute__((section("__DATA,__interpose"))) = {
        {reinterpret_cast<const void*>(&refused_fsetattrlist), reinterpret_cast<const void*>(&::fsetattrlist)},
    };
}

extern "C" __attribute__((visibility("default"))) unsigned long sgcl_test_refused_setattr_calls() {
    return refused_calls;
}
