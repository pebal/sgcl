//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// io_capped (tests/io/capped_command.h): the name a dropped start is
// reported under, in the plain list form and in the variables form of
// capped_arguments, whose `--set NAME=value` pairs stand before the cap
// (the review of package 1604, D2: the name was the word after the
// wrapper, a variable's under that form)
#if !defined(_WIN32)

#include <tests/types.h>
#include <tests/io/capped_command.h>

#include <gtest/gtest-spi.h>

#include <string>
#include <vector>

namespace {
    namespace io = sgcl::io;
    using sgcl::string;

    // /bin/sleep 30 under a cap of 1 s, its words those of `arguments`
    io::command sleeping(const std::vector<std::string>& arguments) {
        sgcl::vector<string> words;
        for (const std::string& w : arguments) {
            words.push_back(string(w));
        }
        words.push_back(string("/bin/sleep"));
        words.push_back(string("30"));
        return io::command(string(sgcl_test::capped_perl()), std::move(words));
    }
}

TEST(IoCappedCommand_Tests, ADroppedStartIsNamedByItsProgram) {
    io::command plain = sleeping(sgcl_test::capped_arguments(1));
    EXPECT_EQ(io_capped::program_of(plain), "/bin/sleep");
    io::command with = sleeping(sgcl_test::capped_arguments(1, {"DYLD_SGCL_PROBE=/a/library.dylib", "SGCL_PROBE_QUOTED=x"}));
    EXPECT_EQ(io_capped::program_of(with), "/bin/sleep");
    // the cap ends it: dropped() fails the test under the program's name
    (void)with.run();
    bool capped = false;
    EXPECT_NONFATAL_FAILURE(capped = io_capped::dropped(with, 1), "a dropped query: /bin/sleep past its cap of 1 s");
    EXPECT_TRUE(capped);
    // no words past the wrapper: no program to name
    io::command none(string(sgcl_test::capped_perl()), sgcl::vector<string>{});
    EXPECT_EQ(io_capped::program_of(none), "?");
}

#endif
