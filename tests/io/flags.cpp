//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// io::flags: the command line as Go's flag package takes it. Go itself is
// the oracle (tests/io/go_flags/main.go): the same flags, the same command
// lines, and the usage, the error of every case, the value of every flag
// after it and the arguments left compared byte for byte. Then what Go
// has no counterpart of: the positional list's absence, the description
// as a value, the program's own types, the rules at add, and parse(argc,
// argv) ending the process with 0 and 2.
#include <tests/types.h>
#if !defined(_WIN32)
#include <tests/common/capped_run.h>   // POSIX only
#endif
#include <tests/common/temp_dir.h>
#include <tests/source_root.h>

#include <algorithm>
#include <bit>
#include <clocale>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace {
    namespace io = sgcl::io;
    using sgcl::string;
    using sgcl::vector;

    // The variables of the flags Go's program defines, with its defaults
    struct Vars {
        int port = 8080;
        string host = "localhost";
        bool v = false;
        bool tls = true;
        sgcl::duration timeout = 5 * sgcl::second;
        double ratio = 0.5;
        int64_t n = 0;
        uint64_t size = 0;
        string name;
        string note = "a \"quoted\"\ttab";
        double big = 1e6;
        vector<string> rest;

        io::flags described(bool positional) {
            io::flags f;
            f.add("port", port, "the `port` to listen on");
            f.add("host", host, "the host");
            f.add("v", v, "verbose");
            f.add("tls", tls, "serve over TLS");
            f.add("timeout", timeout, "how long to wait");
            f.add("ratio", ratio, "a ratio");
            f.add("n", n, "a count");
            f.add("size", size, "a size");
            f.add("name", name, "a name");
            f.add("note", note, "a note\non two lines");
            f.add("big", big, "a large number");
            if (positional) {
                f.positional("args", rest, "the rest");
            }
            return f;
        }

        // Go's output of a case: the flags by name, Value.String() quoted
        std::string values() const {
            std::vector<std::pair<std::string, std::string>> all = {
                {"big", io::detail::flag_text(big)},
                {"host", io::detail::flag_text(host)},
                {"n", io::detail::flag_text(n)},
                {"name", io::detail::flag_text(name)},
                {"note", io::detail::flag_text(note)},
                {"port", io::detail::flag_text(port)},
                {"ratio", io::detail::flag_text(ratio)},
                {"size", io::detail::flag_text(size)},
                {"timeout", io::detail::flag_text(timeout)},
                {"tls", io::detail::flag_text(tls)},
                {"v", io::detail::flag_text(v)},
            };
            std::string out;
            for (auto& [k, val] : all) {
                out += k + "=";
                io::detail::go_quote(out, val);
                out += '\n';
            }
            for (auto& a : rest) {
                out += "arg ";
                io::detail::go_quote(out, a.as_string_view());
                out += '\n';
            }
            return out;
        }
    };

    std::vector<std::vector<std::string>> cases() {
        return {
            {},
            {"-port", "9090"},
            {"--port=0x1F"},
            {"-port=1_000"},
            {"-port", "0b101"},
            {"-port", "017"},
            {"-port", "0o17"},
            {"-port", "0"},
            {"-port", "+5"},
            {"-port", "-5"},
            {"-port", "0x"},
            {"-port", "_1"},
            {"-port", "1__0"},
            {"-port", "1_"},
            {"-port", "0x_1F"},
            {"-port", "0_17"},
            {"-port="},
            {"-port", "a\xff"},
            {"-port", "\"q\"\\"},
            {"-port", "1", "-port", "2"},
            {"-n", "9223372036854775807"},
            {"-n", "9223372036854775808"},
            {"-n", "-9223372036854775808"},
            {"-n", "-9223372036854775809"},
            {"-n", "99999999999999999999x"},
            {"-size", "-1"},
            {"-size", "18446744073709551615"},
            {"-size", "18446744073709551616"},
            {"-size", "0xFFFF_FFFF"},
            {"-v"},
            {"--v"},
            {"-v=false"},
            {"-v=yes"},
            {"-v=TRUE"},
            {"-v="},
            {"-v", "false"},
            {"-tls=0"},
            {"-tls=F"},
            {"-timeout", "1m30s"},
            {"-timeout", "1.5h"},
            {"-timeout", "5"},
            {"-timeout", "-1.5ms"},
            {"-timeout", "1h2m3.5s4ms"},
            {"-ratio", "1e6"},
            {"-ratio", "123456"},
            {"-ratio", "1234567"},
            {"-ratio", "0.0001"},
            {"-ratio", "0.00001"},
            {"-ratio", "0x1p-2"},
            {"-ratio", "0x1.8p1"},
            {"-ratio", "inf"},
            {"-ratio", "+Inf"},
            {"-ratio", "-Infinity"},
            {"-ratio", "infinit"},
            {"-ratio", "nan"},
            {"-ratio", "NaN"},
            {"-ratio", "+nan"},
            {"-ratio", "1e400"},
            {"-ratio", "-1e400"},
            {"-ratio", "1e-400"},
            {"-ratio", "1_000.5"},
            {"-ratio", "1__0.5"},
            {"-ratio", "1e1_0"},
            {"-ratio", ".5"},
            {"-ratio", "5."},
            {"-ratio", "."},
            {"-ratio", "0x1.8"},
            {"-ratio", "0x"},
            {"-ratio", "1e"},
            {"-ratio", "-0"},
            {"-ratio", "abc"},
            {"-name", "\xc5\xbc\xc3\xb3\xc5\x82\xc4\x87\xc2\xa0\x01\x7f\a\v"},
            {"-name", "\xe2\x80\xa8\xef\xbf\xbd\xf0\x9f\x98\x80\xf4\x8f\xbf\xbf"},
            {"-name", "\xed\xa0\x80\xc0\xaf"},
            {"-name", ""},
            {"-name"},
            {"-x"},
            {"-x=1"},
            {"---x"},
            {"-=x"},
            {"--=x"},
            {"-h"},
            {"--help"},
            {"-help=1"},
            {"file", "-v"},
            {"-v", "--", "-port", "1"},
            {"-", "x"},
            {"--"},
            {"-v", "-", "-port", "1"},
        };
    }

    // The input of Go's program: a case a line, the arguments separated by
    // 0x1f
    std::string cases_text() {
        std::string out;
        for (auto& c : cases()) {
            for (size_t i = 0; i < c.size(); ++i) {
                if (i) {
                    out += '\x1f';
                }
                out += c[i];
            }
            out += '\n';
        }
        return out;
    }

#if !defined(_WIN32)
    // Whether go is on the path: a probe under the tests' time cap of 30 s
    // (DESIGN 1604); a probe the cap ended fails the test
    bool have_go() {
        const sgcl_test::capped_run r = sgcl_test::run_capped("/bin/sh -c 'command -v go'", 30);
        if (r.capped) {
            ADD_FAILURE() << "a dropped query: the probe for go past its cap of 30 s";
        }
        return r.status == 0;
    }

    // The build and the run of the Go program under the tests' time cap
    // (tests/common/capped_run.h; DESIGN 1604): 300 s for go build, 120 s
    // for the run; a run the cap ended is a dropped query, which fails the
    // test, its output never read as Go's
    std::string go_output() {
        const auto dir = source_root() / "tests/io/go_flags";
        const auto tmp = sgcl_test::temp_root() / ("sgcl_io_go_flags_" + std::to_string(::getpid()));
        std::filesystem::create_directories(tmp);
        const auto bin = tmp / "go_flags";
        {
            std::ofstream mod(tmp / "go.mod");
            mod << "module goflags\n\ngo 1.22\n";
        }
        std::filesystem::copy_file(dir / "main.go", tmp / "main.go", std::filesystem::copy_options::overwrite_existing);
        const sgcl_test::capped_run build = sgcl_test::run_capped("go build -C '" + tmp.string() + "' -o '" + bin.string() + "' .", 300, {.merge_err = true});
        if (build.capped) {
            ADD_FAILURE() << "a dropped query: go build past its cap of 300 s";
        }
        if (build.status != 0) {
            std::filesystem::remove_all(tmp);
            return {};
        }
        {
            std::ofstream in(tmp / "cases.txt", std::ios::binary);
            in << cases_text();
        }
        const sgcl_test::capped_run run = sgcl_test::run_capped("'" + bin.string() + "' < '" + (tmp / "cases.txt").string() + "' > '" + (tmp / "out.txt").string() + "'", 120);
        if (run.capped) {
            ADD_FAILURE() << "a dropped query: the Go program past its cap of 120 s";
        }
        if (run.status != 0) {
            std::filesystem::remove_all(tmp);
            return {};
        }
        std::ifstream out(tmp / "out.txt", std::ios::binary);
        std::stringstream ss;
        ss << out.rdbuf();
        std::filesystem::remove_all(tmp);
        return ss.str();
    }
#endif

    std::string after_header(std::string_view usage) {
        return std::string(usage.substr(usage.find('\n') + 1));
    }
}

TEST(IoFlags_Tests, AsGoTakesThem) {
#if defined(_WIN32)
    GTEST_SKIP() << "the capped run of a reference program is POSIX-only (tests/common/capped_run.h)";
#else
    if (!have_go()) {
        GTEST_SKIP() << "no go on the PATH";
    }
    std::string go = go_output();
    ASSERT_FALSE(go.empty()) << "the Go program did not build or run";
    // the usage: PrintDefaults byte for byte
    auto u0 = go.find("=== usage\n") + 10;
    auto u1 = go.find("=== end\n");
    Vars defaults;
    EXPECT_EQ(after_header(defaults.described(false).usage().as_string_view()), go.substr(u0, u1 - u0));
    // every case
    std::string_view rest(go);
    rest.remove_prefix(u1 + 8);
    auto all = cases();
    for (size_t k = 0; k < all.size(); ++k) {
        ASSERT_TRUE(rest.starts_with("=== case\n")) << k;
        rest.remove_prefix(9);
        size_t next = rest.find("=== case\n");
        std::string_view want = rest.substr(0, next);
        rest = next == std::string_view::npos ? std::string_view() : rest.substr(next);

        Vars vars;
        vector<string> args;
        for (auto& a : all[k]) {
            args.push_back(string(std::string_view(a)));
        }
        auto r = vars.described(true).parse(args);
        std::string got = "err ";
        if (r) {
            got += "nil";
        } else if (r.error().code() == io::errc::help_requested) {
            got += std::string(r.error().message().as_string_view());   // "flag: help requested", Go's ErrHelp
        } else {
            EXPECT_EQ(r.error().code(), io::make_error_code(io::errc::invalid_argument));
            got += std::string(r.error().path().as_string_view());
        }
        got += '\n';
        if (r) {
            got += vars.values();
        }
        std::string text;
        for (auto& a : all[k]) {
            io::detail::go_quote(text, a);
            text += ' ';
        }
        EXPECT_EQ(got, want) << "case " << k << ": " << text;
    }
    EXPECT_TRUE(rest.empty());
#endif
}

// Go's strconv at its boundaries: ParseInt and ParseUint with base 0 for 8,
// 16, 32 and 64 bits, ParseFloat's special values and its underscores.
// The expected rows were printed by Go 1.27's strconv (the public
// functions run as a black box, not read): every base prefix in both
// cases, a bare leading 0, misplaced underscores, signs, each type's exact
// limits and one past them, and a digit past an overflow (Go reports the
// range first: "256x" is a range error for 8 bits and a syntax error for
// 16)
TEST(IoFlags_Tests, GoIntegersAtTheirBoundaries) {
    using N = io::detail::GoNumber;
    struct Bits {
        N int_result;
        int64_t int_value;
        N uint_result;
        uint64_t uint_value;
    };
    struct Row {
        const char* text;
        Bits bits[4];   // 8, 16, 32, 64
    };
    static const Row rows[] = {
            {"", {{N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}}},
            {"0", {{N::ok, 0ll, N::ok, 0ull}, {N::ok, 0ll, N::ok, 0ull}, {N::ok, 0ll, N::ok, 0ull}, {N::ok, 0ll, N::ok, 0ull}}},
            {"00", {{N::ok, 0ll, N::ok, 0ull}, {N::ok, 0ll, N::ok, 0ull}, {N::ok, 0ll, N::ok, 0ull}, {N::ok, 0ll, N::ok, 0ull}}},
            {"07", {{N::ok, 7ll, N::ok, 7ull}, {N::ok, 7ll, N::ok, 7ull}, {N::ok, 7ll, N::ok, 7ull}, {N::ok, 7ll, N::ok, 7ull}}},
            {"08", {{N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}}},
            {"0_7", {{N::ok, 7ll, N::ok, 7ull}, {N::ok, 7ll, N::ok, 7ull}, {N::ok, 7ll, N::ok, 7ull}, {N::ok, 7ll, N::ok, 7ull}}},
            {"0_8", {{N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}}},
            {"0b101", {{N::ok, 5ll, N::ok, 5ull}, {N::ok, 5ll, N::ok, 5ull}, {N::ok, 5ll, N::ok, 5ull}, {N::ok, 5ll, N::ok, 5ull}}},
            {"0B1", {{N::ok, 1ll, N::ok, 1ull}, {N::ok, 1ll, N::ok, 1ull}, {N::ok, 1ll, N::ok, 1ull}, {N::ok, 1ll, N::ok, 1ull}}},
            {"0b", {{N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}}},
            {"0b2", {{N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}}},
            {"0b_1", {{N::ok, 1ll, N::ok, 1ull}, {N::ok, 1ll, N::ok, 1ull}, {N::ok, 1ll, N::ok, 1ull}, {N::ok, 1ll, N::ok, 1ull}}},
            {"0b1_", {{N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}}},
            {"0o17", {{N::ok, 15ll, N::ok, 15ull}, {N::ok, 15ll, N::ok, 15ull}, {N::ok, 15ll, N::ok, 15ull}, {N::ok, 15ll, N::ok, 15ull}}},
            {"0O7", {{N::ok, 7ll, N::ok, 7ull}, {N::ok, 7ll, N::ok, 7ull}, {N::ok, 7ll, N::ok, 7ull}, {N::ok, 7ll, N::ok, 7ull}}},
            {"0o", {{N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}}},
            {"0o8", {{N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}}},
            {"0o_7", {{N::ok, 7ll, N::ok, 7ull}, {N::ok, 7ll, N::ok, 7ull}, {N::ok, 7ll, N::ok, 7ull}, {N::ok, 7ll, N::ok, 7ull}}},
            {"0x1f", {{N::ok, 31ll, N::ok, 31ull}, {N::ok, 31ll, N::ok, 31ull}, {N::ok, 31ll, N::ok, 31ull}, {N::ok, 31ll, N::ok, 31ull}}},
            {"0X1F", {{N::ok, 31ll, N::ok, 31ull}, {N::ok, 31ll, N::ok, 31ull}, {N::ok, 31ll, N::ok, 31ull}, {N::ok, 31ll, N::ok, 31ull}}},
            {"0xabcDEF", {{N::range, 127ll, N::range, 255ull}, {N::range, 32767ll, N::range, 65535ull}, {N::ok, 11259375ll, N::ok, 11259375ull}, {N::ok, 11259375ll, N::ok, 11259375ull}}},
            {"0x", {{N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}}},
            {"0x_1F", {{N::ok, 31ll, N::ok, 31ull}, {N::ok, 31ll, N::ok, 31ull}, {N::ok, 31ll, N::ok, 31ull}, {N::ok, 31ll, N::ok, 31ull}}},
            {"0x1__F", {{N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}}},
            {"0x_", {{N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}}},
            {"0_x1", {{N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}}},
            {"0xg", {{N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}}},
            {"_1", {{N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}}},
            {"1_", {{N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}}},
            {"1__0", {{N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}}},
            {"1_0", {{N::ok, 10ll, N::ok, 10ull}, {N::ok, 10ll, N::ok, 10ull}, {N::ok, 10ll, N::ok, 10ull}, {N::ok, 10ll, N::ok, 10ull}}},
            {"1_000_000", {{N::range, 127ll, N::range, 255ull}, {N::range, 32767ll, N::range, 65535ull}, {N::ok, 1000000ll, N::ok, 1000000ull}, {N::ok, 1000000ll, N::ok, 1000000ull}}},
            {"+5", {{N::ok, 5ll, N::syntax, 0ull}, {N::ok, 5ll, N::syntax, 0ull}, {N::ok, 5ll, N::syntax, 0ull}, {N::ok, 5ll, N::syntax, 0ull}}},
            {"-5", {{N::ok, -5ll, N::syntax, 0ull}, {N::ok, -5ll, N::syntax, 0ull}, {N::ok, -5ll, N::syntax, 0ull}, {N::ok, -5ll, N::syntax, 0ull}}},
            {"+-5", {{N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}}},
            {"-+5", {{N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}}},
            {"+", {{N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}}},
            {"-", {{N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}}},
            {"-0", {{N::ok, 0ll, N::syntax, 0ull}, {N::ok, 0ll, N::syntax, 0ull}, {N::ok, 0ll, N::syntax, 0ull}, {N::ok, 0ll, N::syntax, 0ull}}},
            {"+0", {{N::ok, 0ll, N::syntax, 0ull}, {N::ok, 0ll, N::syntax, 0ull}, {N::ok, 0ll, N::syntax, 0ull}, {N::ok, 0ll, N::syntax, 0ull}}},
            {"+_1", {{N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}}},
            {"-_1", {{N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}}},
            {"1x", {{N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}}},
            {"x1", {{N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}}},
            {" 1", {{N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}}},
            {"1 ", {{N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}}},
            {"0x80", {{N::range, 127ll, N::ok, 128ull}, {N::ok, 128ll, N::ok, 128ull}, {N::ok, 128ll, N::ok, 128ull}, {N::ok, 128ll, N::ok, 128ull}}},
            {"-0x80", {{N::ok, -128ll, N::syntax, 0ull}, {N::ok, -128ll, N::syntax, 0ull}, {N::ok, -128ll, N::syntax, 0ull}, {N::ok, -128ll, N::syntax, 0ull}}},
            {"-0x81", {{N::range, -128ll, N::syntax, 0ull}, {N::ok, -129ll, N::syntax, 0ull}, {N::ok, -129ll, N::syntax, 0ull}, {N::ok, -129ll, N::syntax, 0ull}}},
            {"127", {{N::ok, 127ll, N::ok, 127ull}, {N::ok, 127ll, N::ok, 127ull}, {N::ok, 127ll, N::ok, 127ull}, {N::ok, 127ll, N::ok, 127ull}}},
            {"128", {{N::range, 127ll, N::ok, 128ull}, {N::ok, 128ll, N::ok, 128ull}, {N::ok, 128ll, N::ok, 128ull}, {N::ok, 128ll, N::ok, 128ull}}},
            {"-128", {{N::ok, -128ll, N::syntax, 0ull}, {N::ok, -128ll, N::syntax, 0ull}, {N::ok, -128ll, N::syntax, 0ull}, {N::ok, -128ll, N::syntax, 0ull}}},
            {"-129", {{N::range, -128ll, N::syntax, 0ull}, {N::ok, -129ll, N::syntax, 0ull}, {N::ok, -129ll, N::syntax, 0ull}, {N::ok, -129ll, N::syntax, 0ull}}},
            {"255", {{N::range, 127ll, N::ok, 255ull}, {N::ok, 255ll, N::ok, 255ull}, {N::ok, 255ll, N::ok, 255ull}, {N::ok, 255ll, N::ok, 255ull}}},
            {"256", {{N::range, 127ll, N::range, 255ull}, {N::ok, 256ll, N::ok, 256ull}, {N::ok, 256ll, N::ok, 256ull}, {N::ok, 256ll, N::ok, 256ull}}},
            {"32767", {{N::range, 127ll, N::range, 255ull}, {N::ok, 32767ll, N::ok, 32767ull}, {N::ok, 32767ll, N::ok, 32767ull}, {N::ok, 32767ll, N::ok, 32767ull}}},
            {"32768", {{N::range, 127ll, N::range, 255ull}, {N::range, 32767ll, N::ok, 32768ull}, {N::ok, 32768ll, N::ok, 32768ull}, {N::ok, 32768ll, N::ok, 32768ull}}},
            {"-32768", {{N::range, -128ll, N::syntax, 0ull}, {N::ok, -32768ll, N::syntax, 0ull}, {N::ok, -32768ll, N::syntax, 0ull}, {N::ok, -32768ll, N::syntax, 0ull}}},
            {"-32769", {{N::range, -128ll, N::syntax, 0ull}, {N::range, -32768ll, N::syntax, 0ull}, {N::ok, -32769ll, N::syntax, 0ull}, {N::ok, -32769ll, N::syntax, 0ull}}},
            {"65535", {{N::range, 127ll, N::range, 255ull}, {N::range, 32767ll, N::ok, 65535ull}, {N::ok, 65535ll, N::ok, 65535ull}, {N::ok, 65535ll, N::ok, 65535ull}}},
            {"65536", {{N::range, 127ll, N::range, 255ull}, {N::range, 32767ll, N::range, 65535ull}, {N::ok, 65536ll, N::ok, 65536ull}, {N::ok, 65536ll, N::ok, 65536ull}}},
            {"2147483647", {{N::range, 127ll, N::range, 255ull}, {N::range, 32767ll, N::range, 65535ull}, {N::ok, 2147483647ll, N::ok, 2147483647ull}, {N::ok, 2147483647ll, N::ok, 2147483647ull}}},
            {"2147483648", {{N::range, 127ll, N::range, 255ull}, {N::range, 32767ll, N::range, 65535ull}, {N::range, 2147483647ll, N::ok, 2147483648ull}, {N::ok, 2147483648ll, N::ok, 2147483648ull}}},
            {"-2147483648", {{N::range, -128ll, N::syntax, 0ull}, {N::range, -32768ll, N::syntax, 0ull}, {N::ok, -2147483648ll, N::syntax, 0ull}, {N::ok, -2147483648ll, N::syntax, 0ull}}},
            {"-2147483649", {{N::range, -128ll, N::syntax, 0ull}, {N::range, -32768ll, N::syntax, 0ull}, {N::range, -2147483648ll, N::syntax, 0ull}, {N::ok, -2147483649ll, N::syntax, 0ull}}},
            {"4294967295", {{N::range, 127ll, N::range, 255ull}, {N::range, 32767ll, N::range, 65535ull}, {N::range, 2147483647ll, N::ok, 4294967295ull}, {N::ok, 4294967295ll, N::ok, 4294967295ull}}},
            {"4294967296", {{N::range, 127ll, N::range, 255ull}, {N::range, 32767ll, N::range, 65535ull}, {N::range, 2147483647ll, N::range, 4294967295ull}, {N::ok, 4294967296ll, N::ok, 4294967296ull}}},
            {"9223372036854775807", {{N::range, 127ll, N::range, 255ull}, {N::range, 32767ll, N::range, 65535ull}, {N::range, 2147483647ll, N::range, 4294967295ull}, {N::ok, 9223372036854775807ll, N::ok, 9223372036854775807ull}}},
            {"9223372036854775808", {{N::range, 127ll, N::range, 255ull}, {N::range, 32767ll, N::range, 65535ull}, {N::range, 2147483647ll, N::range, 4294967295ull}, {N::range, 9223372036854775807ll, N::ok, 9223372036854775808ull}}},
            {"-9223372036854775808", {{N::range, -128ll, N::syntax, 0ull}, {N::range, -32768ll, N::syntax, 0ull}, {N::range, -2147483648ll, N::syntax, 0ull}, {N::ok, INT64_MIN, N::syntax, 0ull}}},
            {"-9223372036854775809", {{N::range, -128ll, N::syntax, 0ull}, {N::range, -32768ll, N::syntax, 0ull}, {N::range, -2147483648ll, N::syntax, 0ull}, {N::range, INT64_MIN, N::syntax, 0ull}}},
            {"18446744073709551615", {{N::range, 127ll, N::range, 255ull}, {N::range, 32767ll, N::range, 65535ull}, {N::range, 2147483647ll, N::range, 4294967295ull}, {N::range, 9223372036854775807ll, N::ok, 18446744073709551615ull}}},
            {"18446744073709551616", {{N::range, 127ll, N::range, 255ull}, {N::range, 32767ll, N::range, 65535ull}, {N::range, 2147483647ll, N::range, 4294967295ull}, {N::range, 9223372036854775807ll, N::range, 18446744073709551615ull}}},
            {"0xFFFFFFFFFFFFFFFF", {{N::range, 127ll, N::range, 255ull}, {N::range, 32767ll, N::range, 65535ull}, {N::range, 2147483647ll, N::range, 4294967295ull}, {N::range, 9223372036854775807ll, N::ok, 18446744073709551615ull}}},
            {"0x1_0000_0000_0000_0000", {{N::range, 127ll, N::range, 255ull}, {N::range, 32767ll, N::range, 65535ull}, {N::range, 2147483647ll, N::range, 4294967295ull}, {N::range, 9223372036854775807ll, N::range, 18446744073709551615ull}}},
            {"0o1777777777777777777777", {{N::range, 127ll, N::range, 255ull}, {N::range, 32767ll, N::range, 65535ull}, {N::range, 2147483647ll, N::range, 4294967295ull}, {N::range, 9223372036854775807ll, N::ok, 18446744073709551615ull}}},
            {"0o2000000000000000000000", {{N::range, 127ll, N::range, 255ull}, {N::range, 32767ll, N::range, 65535ull}, {N::range, 2147483647ll, N::range, 4294967295ull}, {N::range, 9223372036854775807ll, N::range, 18446744073709551615ull}}},
            {"01777777777777777777777", {{N::range, 127ll, N::range, 255ull}, {N::range, 32767ll, N::range, 65535ull}, {N::range, 2147483647ll, N::range, 4294967295ull}, {N::range, 9223372036854775807ll, N::ok, 18446744073709551615ull}}},
            {"0b1111111111111111111111111111111111111111111111111111111111111111", {{N::range, 127ll, N::range, 255ull}, {N::range, 32767ll, N::range, 65535ull}, {N::range, 2147483647ll, N::range, 4294967295ull}, {N::range, 9223372036854775807ll, N::ok, 18446744073709551615ull}}},
            {"0b10000000000000000000000000000000000000000000000000000000000000000", {{N::range, 127ll, N::range, 255ull}, {N::range, 32767ll, N::range, 65535ull}, {N::range, 2147483647ll, N::range, 4294967295ull}, {N::range, 9223372036854775807ll, N::range, 18446744073709551615ull}}},
            {"255x", {{N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}}},
            {"256x", {{N::range, 127ll, N::range, 255ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}}},
            {"-256x", {{N::range, -128ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}}},
            {"1__256", {{N::range, 127ll, N::range, 255ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}, {N::syntax, 0ll, N::syntax, 0ull}}},
            {"99999999999999999999x", {{N::range, 127ll, N::range, 255ull}, {N::range, 32767ll, N::range, 65535ull}, {N::range, 2147483647ll, N::range, 4294967295ull}, {N::range, 9223372036854775807ll, N::range, 18446744073709551615ull}}},
            {"99999999999999999999_", {{N::range, 127ll, N::range, 255ull}, {N::range, 32767ll, N::range, 65535ull}, {N::range, 2147483647ll, N::range, 4294967295ull}, {N::range, 9223372036854775807ll, N::range, 18446744073709551615ull}}},
    };
    for (const Row& row : rows) {
        for (unsigned b = 0; b < 4; ++b) {
            const unsigned bits = 8u << b;
            int64_t i = 42;
            uint64_t u = 42;
            EXPECT_EQ(io::detail::go_parse_int(row.text, bits, i), row.bits[b].int_result) << row.text << " int" << bits;
            EXPECT_EQ(i, row.bits[b].int_value) << row.text << " int" << bits;
            EXPECT_EQ(io::detail::go_parse_uint(row.text, bits, u), row.bits[b].uint_result) << row.text << " uint" << bits;
            EXPECT_EQ(u, row.bits[b].uint_value) << row.text << " uint" << bits;
        }
    }
    // a size of 0 is 64, as Go's
    int64_t i = 0;
    EXPECT_EQ(io::detail::go_parse_int("-9223372036854775808", 0, i), N::ok);
    EXPECT_EQ(i, INT64_MIN);
    // the text is a view: no terminator read past its end
    const std::string_view cut = std::string_view("12345").substr(0, 2);
    uint64_t u = 0;
    EXPECT_EQ(io::detail::go_parse_uint(cut, 64, u), N::ok);
    EXPECT_EQ(u, 12u);
}

// ParseFloat's special values in every case and sign, near misses of them,
// and underscores around the point, the exponent and the 0x prefix (rows
// printed by Go 1.27's strconv.ParseFloat(s, 64), FormatFloat 'g' -1)
TEST(IoFlags_Tests, GoFloatSpecialsAndUnderscores) {
    using N = io::detail::GoNumber;
    struct Row {
        const char* text;
        N result;
        const char* value;
    };
    static const Row rows[] = {
            {"", N::syntax, "0"},
            {"+", N::syntax, "0"},
            {"-", N::syntax, "0"},
            {"inf", N::ok, "+Inf"},
            {"INF", N::ok, "+Inf"},
            {"Inf", N::ok, "+Inf"},
            {"iNf", N::ok, "+Inf"},
            {"+inf", N::ok, "+Inf"},
            {"-inf", N::ok, "-Inf"},
            {"infinity", N::ok, "+Inf"},
            {"INFINITY", N::ok, "+Inf"},
            {"InFiNiTy", N::ok, "+Inf"},
            {"+Infinity", N::ok, "+Inf"},
            {"-infinity", N::ok, "-Inf"},
            {"infinit", N::syntax, "0"},
            {"infinityy", N::syntax, "0"},
            {"infx", N::syntax, "0"},
            {"in", N::syntax, "0"},
            {"i", N::syntax, "0"},
            {"+i", N::syntax, "0"},
            {"-i", N::syntax, "0"},
            {"nan", N::ok, "NaN"},
            {"NAN", N::ok, "NaN"},
            {"NaN", N::ok, "NaN"},
            {"nAn", N::ok, "NaN"},
            {"+nan", N::syntax, "0"},
            {"-nan", N::syntax, "0"},
            {"nan0", N::syntax, "0"},
            {"na", N::syntax, "0"},
            {"n", N::syntax, "0"},
            {"-n", N::syntax, "0"},
            {"1_000.5", N::ok, "1000.5"},
            {"1__0.5", N::syntax, "0"},
            {"1_.5", N::syntax, "0"},
            {"1._5", N::syntax, "0"},
            {"_1.5", N::syntax, "0"},
            {"1.5_", N::syntax, "0"},
            {"1e1_0", N::ok, "1e+10"},
            {"1e_10", N::syntax, "0"},
            {"1_e10", N::syntax, "0"},
            {"1e+_1", N::syntax, "0"},
            {"0x_1p0", N::ok, "1"},
            {"0x1_p0", N::syntax, "0"},
            {"0x1p_0", N::syntax, "0"},
            {"0x1p1_0", N::ok, "1024"},
            {"0x_1.8p1", N::ok, "3"},
            {"0x1_.8p1", N::syntax, "0"},
            {"0x1._8p1", N::syntax, "0"},
            {"0_1.5", N::ok, "1.5"},
            {"-0x_1p-1_0", N::ok, "-0.0009765625"},
            {"_.5", N::syntax, "0"},
            {"0x1p4", N::ok, "16"},
            {"-0x1p-2", N::ok, "-0.25"},
    };
    for (const Row& row : rows) {
        double d = 42;
        EXPECT_EQ(io::detail::go_parse_float(row.text, d), row.result) << row.text;
        EXPECT_EQ(io::detail::go_format_float(d), row.value) << row.text;
    }
    // the text is a view: "inf" cut from "infinity" is the infinity, "na"
    // cut from "nan" is no number
    double d = 0;
    EXPECT_EQ(io::detail::go_parse_float(std::string_view("infinity").substr(0, 3), d), N::ok);
    EXPECT_EQ(d, INFINITY);
    EXPECT_EQ(io::detail::go_parse_float(std::string_view("nan").substr(0, 2), d), N::syntax);
    // the underscore rule alone: between digits or after a base prefix
    for (const char* good : {"1_2", "-1_2", "0x_f", "0B_1", "0o_7", "0_7", "0x1_fp1_0", "1.2_3e4_5"}) {
        EXPECT_TRUE(io::detail::go_digit_separators_valid(good)) << good;
    }
    for (const char* bad : {"_1", "1_", "1__2", "+_1", "0_x1", "0x1_p1", "1_.5", "1._5", "1e_5", "0b_", "1_f"}) {
        EXPECT_FALSE(io::detail::go_digit_separators_valid(bad)) << bad;
    }
}

namespace {
    // The made texts of GoStrconvAgreesOnMadeTexts: every text of up to
    // five characters over the characters of the grammar's decisions
    // (digits, the separator, the point, the exponents' letters, the
    // signs, the prefix's letter), the mantissas after 0x, the integer
    // prefixes in both cases, the special values in every case and sign
    // with their near misses, the specification's own examples, and the
    // range's edges
    std::vector<std::string> made_number_texts() {
        std::vector<std::string> out;
        auto all_over = [&](std::string_view head, std::string_view alphabet, size_t longest) {
            std::vector<std::string> level = {std::string(head)};
            for (size_t n = 0; n <= longest; ++n) {
                std::vector<std::string> next;
                for (auto& t : level) {
                    if (!t.empty()) {
                        out.push_back(t);
                    }
                    if (n < longest) {
                        for (char c : alphabet) {
                            next.push_back(t + c);
                        }
                    }
                }
                level = std::move(next);
            }
        };
        all_over("", "01_.ep+-x", 5);
        all_over("0x", "1fF_.pP+-", 5);
        all_over("-0X", "1a_.p-", 3);
        all_over("0", "179_bBoOxX", 4);
        all_over("+", "0_bx1.e", 4);
        for (std::string_view word : {"inf", "infinity", "nan", "infinit", "infinityy", "infx", "in", "i", "na", "n", "nan0", "nann"}) {
            for (unsigned mask = 0; mask < (1u << word.size()); ++mask) {
                std::string w(word);
                for (size_t k = 0; k < w.size(); ++k) {
                    if (mask & (1u << k)) {
                        w[k] = char(w[k] - 'a' + 'A');
                    }
                }
                for (std::string_view sign : {"", "+", "-"}) {
                    out.push_back(std::string(sign) + w);
                }
            }
        }
        for (const char* t : {
                     // the specification's floating-point examples, valid and not
                     "0.", "72.40", "072.40", "2.71828", "1.e+0", "6.67428e-11", "1E6", ".25", ".12345E+5", "1_5.", "0.15e+0_2",
                     "0x1p-2", "0x2.p10", "0x1.Fp+0", "0X.8p-0", "0X_1FFFP-16", "0x15e-2", "0x.p1", "1p-2", "0x1.5e-2", "1_.5", "1._5",
                     "1.5_e1", "1.5e_1", "1.5e1_",
                     // its integer examples
                     "42", "4_2", "0600", "0_600", "0o600", "0O600", "0xBadFace", "0xBad_Face", "0x_67_7a_2f_cc_40_c6",
                     "170141183460469231731687303715884105727", "170_141183_460469_231731_687303_715884_105727", "_42", "42_", "4__2",
                     "0_xBadFace",
                     // separators around the hexadecimal point and prefix
                     "0x_.8p1", "0x_1.8p1", "0x1_.8p1", "0x1._8p1", "0x.8_8p1", "0x._8p1", "0x_p1", "0x1p+_1", "0x1p-1_0", "0X_A_bp0",
                     // the range's edges: the largest double, half an ulp past it, the smallest subnormal and below
                     "1.7976931348623157e308", "1.7976931348623158e308", "1.797693134862315807e308", "1.7976931348623159e308", "1e308",
                     "1e309", "-1e309", "4.9e-324", "2.4703282292062328e-324", "2.4703282292062327e-324", "1e-324", "-1e-400",
                     "0x1.fffffffffffffp1023", "0x1.fffffffffffff7p1023", "0x1.fffffffffffff8p1023", "0x1p1024", "-0x1p1024",
                     "0x1p-1074", "0x1p-1075", "0x1.8p-1075", "0x1p-1076", "1e99999999999999999999", "1e-99999999999999999999",
                     "0x1p99999999999999999999", "0x1p-99999999999999999999", "1_000e3_00", "-0", "-0.0", "0x0p0", "-0x0p0",
                     "2.5e400", "-1e999", "1.5e-400", "-1.5e-400", "0x1.8p2000", "-0x1.8p2000", "0x1.8p-1100", "-0x1.8p-1100",
                     "123456789e300", "0.0000001e-317", "0.000001e-99999999999999999999", "1_0e-4_00", "0x1_8p-1_100", "0x1_8p2_000",
                     // the integers' range edges
                     "9223372036854775807", "9223372036854775808", "-9223372036854775808", "-9223372036854775809",
                     "18446744073709551615", "18446744073709551616", "0xffff_ffff_ffff_ffff", "0x1_0000_0000_0000_0000",
                     // neither number nor special
                     " 1", "1 ", "+-1", "-+1", "1e+", "1e-", "0x1p+", "0x1p", "0x", "0X", "0b", "0o", "0b1", "0o7", "0b1.1", "0o7e1",
                     "1.2.3", "1e2e3", "1ee2", ".", "e1", "p1", "1d", "1f", "0x1g", "0x1pa", "1e0x1", "\xd9\xa1"}) {
            out.push_back(t);
        }
        // long mantissas, decimal and hexadecimal, with separators
        std::string digits(800, '7');
        out.push_back(digits);
        out.push_back("0." + digits + "e-5");
        out.push_back("0x" + std::string(300, 'f') + "p0");
        std::string separated;
        for (int k = 0; k < 300; ++k) {
            separated += k ? "_9" : "9";
        }
        out.push_back(separated + ".5");
        out.push_back("0x1." + std::string(40, '0') + "1p0");
        return out;
    }

    // One answer in the oracle's form (tests/io/go_strconv/main.go)
    std::string number_answer(io::detail::GoNumber r, uint64_t bits, bool nan) {
        char hex[24];
        std::snprintf(hex, sizeof hex, "%016llx", static_cast<unsigned long long>(bits));
        const std::string value = nan ? "nan" : hex;
        switch (r) {
            case io::detail::GoNumber::ok: return "o " + value;
            case io::detail::GoNumber::range: return "r " + value;
            default: return "s";
        }
    }
}

// The readers of go_text.h against Go's strconv RUN as the oracle
// (tests/io/go_strconv/main.go): ParseFloat(s, 64), ParseInt(s, 0, 64)
// and ParseUint(s, 0, 64) over the made texts, the answer and the value's
// bits compared for each. The build and the run each have a time cap; a
// text the run left unanswered is counted as dropped, and none may be
TEST(IoFlags_Tests, GoStrconvAgreesOnMadeTexts) {
#if defined(_WIN32)
    GTEST_SKIP() << "the capped run of a reference program is POSIX-only (tests/common/capped_run.h)";
#else
    if (!have_go()) {
        GTEST_SKIP() << "no go on the PATH";
    }
    const auto texts = made_number_texts();
    const auto tmp = sgcl_test::temp_root() / ("sgcl_io_go_strconv_" + std::to_string(::getpid()));
    std::filesystem::create_directories(tmp);
    {
        std::ofstream mod(tmp / "go.mod");
        mod << "module gostrconv\n\ngo 1.22\n";
    }
    std::filesystem::copy_file(source_root() / "tests/io/go_strconv/main.go", tmp / "main.go", std::filesystem::copy_options::overwrite_existing);
    {
        std::ofstream in(tmp / "texts.txt", std::ios::binary);
        for (auto& t : texts) {
            in << t << '\n';
        }
    }
    const std::string bin = (tmp / "go_strconv").string();
    // go and the program under a time cap (RULES §7; tests/common/capped_run.h:
    // at the cap the group is killed, go's compilers and a Go program that
    // takes SIGALRM included); the program reads its texts from a file and
    // writes its answers into one. A run the cap ended is a dropped query:
    // what it wrote is not read as Go's answers, every text counts as dropped
    const sgcl_test::capped_run build = sgcl_test::run_capped("go build -C '" + tmp.string() + "' -o '" + bin + "' .", 300, {.merge_err = true});
    const sgcl_test::capped_run run = build.status == 0 ? sgcl_test::run_capped("'" + bin + "' < '" + (tmp / "texts.txt").string() + "' > '" + (tmp / "answers.txt").string() + "'", 120)
                                                        : sgcl_test::capped_run{};
    const int built = build.status;
    const int ran = run.status;
    std::vector<std::string> answers;
    if (!run.capped) {
        std::ifstream in(tmp / "answers.txt", std::ios::binary);
        for (std::string line; std::getline(in, line);) {
            answers.push_back(line);
        }
    }
    std::filesystem::remove_all(tmp);
    ASSERT_FALSE(build.capped) << "a dropped query: go build past its cap of 300 s";
    ASSERT_EQ(built, 0) << "the Go program did not build: " << build.out;
    EXPECT_FALSE(run.capped) << "a dropped query: the Go program past its cap of 120 s";
    EXPECT_EQ(ran, 0) << run.err;
    const size_t dropped = texts.size() - std::min(texts.size(), answers.size());
    EXPECT_EQ(dropped, 0u) << "texts the oracle left unanswered within its cap";

    size_t differ = 0;
    size_t floats_taken = 0, hexadecimal_taken = 0, separated_taken = 0, float_ranges = 0, integers_taken = 0, integer_ranges = 0;
    for (size_t k = 0; k < answers.size(); ++k) {
        const std::string& t = texts[k];
        double d = 0;
        const auto fr = io::detail::go_parse_float(t, d);
        const uint64_t fbits = std::bit_cast<uint64_t>(d);
        int64_t i = 0;
        const auto ir = io::detail::go_parse_int(t, 64, i);
        uint64_t u = 0;
        const auto ur = io::detail::go_parse_uint(t, 64, u);
        const std::string ours = number_answer(fr, fbits, std::isnan(d)) + "|" + number_answer(ir, uint64_t(i), false) + "|" + number_answer(ur, u, false);
        if (ours != answers[k]) {
            if (++differ <= 40) {
                std::string quoted;
                io::detail::go_quote(quoted, t);
                ADD_FAILURE() << quoted << ": ours " << ours << ", Go's " << answers[k];
            }
        }
        const bool float_ok = answers[k].starts_with("o ");
        floats_taken += float_ok;
        hexadecimal_taken += float_ok && (t.find('x') != std::string::npos || t.find('X') != std::string::npos);
        separated_taken += float_ok && t.find('_') != std::string::npos;
        float_ranges += answers[k].starts_with("r ");
        const auto second = answers[k].substr(answers[k].find('|') + 1);
        integers_taken += second.starts_with("o ");
        integer_ranges += second.starts_with("r ");
    }
    EXPECT_EQ(differ, 0u) << "of " << answers.size() << " texts";
    // the made texts reach every kind of answer
    EXPECT_GT(floats_taken, 1000u);
    EXPECT_GT(hexadecimal_taken, 100u);
    EXPECT_GT(separated_taken, 100u);
    EXPECT_GT(float_ranges, 5u);
    EXPECT_GT(integers_taken, 1000u);
    EXPECT_GT(integer_ranges, 5u);
    std::printf("[ texts %zu, floats taken %zu (hexadecimal %zu, with separators %zu), float range errors %zu, integers taken %zu, integer range errors %zu, dropped %zu ]\n",
                answers.size(), floats_taken, hexadecimal_taken, separated_taken, float_ranges, integers_taken, integer_ranges, dropped);
#endif
}

// The reading follows no locale: under a locale whose decimal point is a
// comma (de_DE.UTF-8, LC_NUMERIC set inside the test and restored by a
// guard), the texts out of range and the ordinary ones read as in the C
// locale. The expected answers were printed by Go 1.27's
// strconv.ParseFloat(s, 64), run (math.Float64bits of the value); the
// earlier fallback through strtod read "2.5e400" as 2 and "1.5e-400" as 1
// there
TEST(IoFlags_Tests, AFloatReadsTheSameUnderACommaDecimalLocale) {
    using N = io::detail::GoNumber;
    struct Restore {
        std::string old = std::setlocale(LC_NUMERIC, nullptr);
        ~Restore() {
            std::setlocale(LC_NUMERIC, old.c_str());
        }
    } restore;
    if (std::setlocale(LC_NUMERIC, "de_DE.UTF-8") == nullptr) {
        GTEST_SKIP() << "the locale de_DE.UTF-8 is not installed on this machine";
    }
    ASSERT_STREQ(std::localeconv()->decimal_point, ",");
    struct Row {
        const char* text;
        N result;
        uint64_t bits;
    };
    static const Row rows[] = {
            {"2.5e400", N::range, 0x7ff0000000000000ull},
            {"-1e999", N::range, 0xfff0000000000000ull},
            {"1.5e-400", N::ok, 0x0ull},
            {"-1.5e-400", N::ok, 0x8000000000000000ull},
            {"0x1.8p2000", N::range, 0x7ff0000000000000ull},
            {"-0x1.8p2000", N::range, 0xfff0000000000000ull},
            {"0x1.8p-1100", N::ok, 0x0ull},
            {"-0x1.8p-1100", N::ok, 0x8000000000000000ull},
            {"1e99999999999999999999", N::range, 0x7ff0000000000000ull},
            {"0.000001e-99999999999999999999", N::ok, 0x0ull},
            {"123456789e300", N::ok, 0x7fe5f9dd9ed1a813ull},
            {"2.5", N::ok, 0x4004000000000000ull},
            {"0x1.8p1", N::ok, 0x4008000000000000ull},
    };
    for (const Row& row : rows) {
        double d = 42;
        EXPECT_EQ(io::detail::go_parse_float(row.text, d), row.result) << row.text;
        EXPECT_EQ(std::bit_cast<uint64_t>(d), row.bits) << row.text;
    }
}

TEST(IoFlags_Tests, NoPositionalListRefusesTheRest) {
    Vars vars;
    auto r = vars.described(false).parse(vector<string>{"-v", "file"});
    ASSERT_FALSE(r);
    EXPECT_EQ(std::string_view(r.error().path()), "unexpected argument: file");
    EXPECT_TRUE(vars.v);   // what came before it is set, as Go sets it
    EXPECT_EQ(std::string_view(r.error().message()), "flag unexpected argument: file: invalid command line");
    EXPECT_TRUE(vars.described(false).parse(vector<string>{"-v", "--"}));
}

// A value refused leaves its variable as it was (Go's Set stores what
// strconv returned, 0 or the type's limit, before it fails)
TEST(IoFlags_Tests, ARefusedValueLeavesTheVariable) {
    Vars vars;
    EXPECT_FALSE(vars.described(true).parse(vector<string>{"-port", "x"}));
    EXPECT_EQ(vars.port, 8080);
    EXPECT_FALSE(vars.described(true).parse(vector<string>{"-n", "9223372036854775808"}));
    EXPECT_EQ(vars.n, 0);
    EXPECT_FALSE(vars.described(true).parse(vector<string>{"-ratio", "1e400"}));
    EXPECT_EQ(vars.ratio, 0.5);
    EXPECT_FALSE(vars.described(true).parse(vector<string>{"-timeout", "5"}));
    EXPECT_EQ(vars.timeout, 5 * sgcl::second);
    EXPECT_FALSE(vars.described(true).parse(vector<string>{"-tls=maybe"}));
    EXPECT_TRUE(vars.tls);
}

TEST(IoFlags_Tests, TheUsage) {
    int port = 8080;
    bool v = false;
    vector<string> files;
    io::flags f("serves the files of a directory");
    f.add("port", port, "the port to listen on");
    f.add("v", v, "log every request");
    f.positional("files", files, "the files to serve");
    string usage = f.usage();
    EXPECT_EQ(after_header(usage.as_string_view()),
              "serves the files of a directory\n"
              "  -port int\n"
              "    \tthe port to listen on (default 8080)\n"
              "  -v\tlog every request\n"
              "  files...\n"
              "    \tthe files to serve\n");
    EXPECT_TRUE(std::string_view(usage).starts_with("Usage of "));
}

// A copy has the flags added so far: a common set copied and extended
// per command, the common one left as it was
TEST(IoFlags_Tests, ACommonSetCopiedPerCommand) {
    bool v = false;
    int port = 1;
    int workers = 1;
    io::flags common;
    common.add("v", v, "verbose");
    io::flags serve = common;
    serve.add("port", port, "the port");
    io::flags work = common;
    work.add("workers", workers, "the workers");
    EXPECT_TRUE(serve.parse(vector<string>{"-v", "-port", "80"}));
    EXPECT_EQ(port, 80);
    EXPECT_FALSE(common.parse(vector<string>{"-port", "80"}));   // not in the common set
    EXPECT_FALSE(work.parse(vector<string>{"-port", "80"}));
    EXPECT_TRUE(work.parse(vector<string>{"-workers=4"}));
    EXPECT_EQ(workers, 4);
}

namespace {
    // A type of the program's: read by its parse, shown by its to_string
    struct Level {
        int n = 0;

        static sgcl::expected<Level, sgcl::number_error> parse(const string& text) {
            auto v = sgcl::parse<int>(text.as_string_view());
            if (!v) {
                return sgcl::unexpected(v.error());
            }
            return Level{*v};
        }

        string to_string() const {
            return sgcl::to_string(n);
        }
    };
}

TEST(IoFlags_Tests, AProgramsOwnType) {
    Level level{3};
    io::flags f;
    f.add("level", level, "the level");
    EXPECT_TRUE(f.parse(vector<string>{"-level", "7"}));
    EXPECT_EQ(level.n, 7);
    auto r = f.parse(vector<string>{"-level=high"});
    ASSERT_FALSE(r);
    EXPECT_EQ(std::string_view(r.error().path()), "invalid value \"high\" for flag -level: not a number");
    EXPECT_NE(std::string_view(f.usage()).find("  -level value\n    \tthe level (default 3)\n"), std::string_view::npos);
}

TEST(IoFlags_Tests, TheRulesAtAdd) {
    int x = 0;
    io::flags f;
    EXPECT_THROW(f.add("-x", x, ""), std::invalid_argument);
    EXPECT_THROW(f.add("a=b", x, ""), std::invalid_argument);
    EXPECT_THROW(f.add("", x, ""), std::invalid_argument);
    f.add("x", x, "");
    EXPECT_THROW(f.add("x", x, ""), std::invalid_argument);   // Go: flag redefined
}

// parse(argc, argv): -h prints the usage and ends with 0, a command line
// refused prints Go's message and the usage and ends with 2
TEST(IoFlags_Tests, TheProgramsCommandLineEndsTheProcess) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    auto run = [](std::vector<const char*> args) {
        int port = 8080;
        std::vector<char*> argv;
        for (auto a : args) {
            argv.push_back(const_cast<char*>(a));
        }
        io::flags f;
        f.add("port", port, "the port");
        f.parse(int(argv.size()), argv.data());
        std::exit(port == 9090 ? 3 : 4);   // parsed: the value tells
    };
    EXPECT_EXIT(run({"prog", "-port", "9090"}), testing::ExitedWithCode(3), "");
    EXPECT_EXIT(run({"prog", "-h"}), testing::ExitedWithCode(0), "^Usage of prog:\n  -port int\n    \tthe port \\(default 8080\\)\n$");
    EXPECT_EXIT(run({"prog", "-port", "x"}), testing::ExitedWithCode(2), "^invalid value \"x\" for flag -port: parse error\nUsage of prog:\n");
    EXPECT_EXIT(run({"prog", "-y"}), testing::ExitedWithCode(2), "^flag provided but not defined: -y\n");
}
