//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The child of IoCopyDir_Tests.TheWalkOnAVolumeThatRefusesTheCombinedCall
// (tests/io/copy_dir.cpp): `copy_child <from> <to>` copies a tree into a
// directory that exists (io::copy_dir's walk) under the interposer of
// refuse.cpp, and prints one line: "copied calls=<n>" or "failed errno=<e>
// calls=<n>", n the fsetattrlist calls the interposer refused.
#include <sgcl/io.h>

#include <cstdio>
#include <dlfcn.h>

int main(int argc, char** argv) {
    if (argc != 3) {
        std::fprintf(stderr, "usage: copy_child <from> <to>\n");
        return 2;
    }
    using Count = unsigned long (*)();
    const auto calls = reinterpret_cast<Count>(::dlsym(RTLD_DEFAULT, "sgcl_test_refused_setattr_calls"));
    if (!calls) {
        std::fprintf(stderr, "copy_child: the interposer is not loaded\n");
        return 3;
    }
    auto r = sgcl::io::copy_dir(sgcl::string(argv[1]), sgcl::string(argv[2]));
    if (r) {
        std::printf("copied calls=%lu\n", calls());
    } else {
        std::printf("failed errno=%d calls=%lu\n", r.error().code().value(), calls());
    }
    return 0;
}
