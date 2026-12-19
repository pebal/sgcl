//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// slog::syslog over an empty io::writer: std::invalid_argument("sgcl::slog::
// syslog: an empty writer") at the call, before the state is made (DESIGN
// 782); on b593a7d4d it took the writer. A logger of an empty writer keeps
// the answer its page gives (every record lost, counted by dropped():
// boundary.cpp, ALoggerOfAnEmptyWriterCountsItsRecordsAsLost).
#include <tests/types.h>
#include <sgcl/io/stream.h>
#include <sgcl/slog/syslog.h>

#include <stdexcept>
#include <string>

using namespace sgcl;

TEST(SlogEmptyValues_Tests, ASyslogOfAnEmptyWriterIsRefused) {
    std::string what;
    try {
        slog::syslog s(io::writer{});
    } catch (const std::invalid_argument& e) {
        what = e.what();
    }
    EXPECT_EQ(what, "sgcl::slog::syslog: an empty writer");
    EXPECT_THROW(slog::syslog(io::writer{}, slog::syslog::options()), std::invalid_argument);
    io::buffer out;
    slog::syslog s{io::writer(out)};   // a writer there is: taken (braces: the parenthesised form declares a function)
    EXPECT_EQ(s.dropped(), 0u);        // a handler that works, nothing dropped yet
}
