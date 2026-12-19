//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// io::shell_quote and io::shell_split against their oracles: Python's
// shlex.quote and shlex.join for the quoting, /bin/sh itself for the
// splitting (shlex.split differs from sh on a backslash before a new line
// and on \$ and \` in double quotes; sh is the specification's), and a
// round trip of random arguments through both.
#if !defined(_WIN32)

#include <tests/types.h>
#include <tests/io/capped_command.h>

#include <random>
#include <string>
#include <vector>

namespace {
    namespace io = sgcl::io;
    using sgcl::string;

    // A reference's output (sh, python's shlex: a command of
    // io_capped::command, under the query's cap)
    std::string run(io::command c) {
        auto out = c.output();
        io_capped::dropped(c, io_capped::query_cap);
        EXPECT_TRUE(out) << out.error().message();
        return out ? std::string(out->as_string_view()) : std::string();
    }

    // The words sh makes of the text: eval'd as the arguments of set,
    // printed with a NUL after each
    std::vector<std::string> sh_split(const std::string& text) {
        std::string out = run(io_capped::command(io_capped::query_cap, "/bin/sh", "-c", "eval \"set -- $1\" && [ $# -gt 0 ] && printf '%s\\0' \"$@\"; exit 0", "sh", string(text)));
        std::vector<std::string> words;
        size_t from = 0;
        for (size_t nul = out.find('\0'); nul != std::string::npos; nul = out.find('\0', from)) {
            words.push_back(out.substr(from, nul - from));
            from = nul + 1;
        }
        return words;
    }

    std::vector<std::string> split(const std::string& text) {
        auto r = io::shell_split(string(text));
        EXPECT_TRUE(r) << text << ": " << (r ? "" : std::string(r.error().message().as_string_view()));
        std::vector<std::string> out;
        if (r) {
            for (auto& w : *r) {
                out.push_back(std::string(w.as_string_view()));
            }
        }
        return out;
    }
}

TEST(IoShell_Tests, QuoteAsShlexQuotes) {
    std::vector<std::string> cases = {"", "abc", "a b", "it's", "'", "''", "a'b'c", "$HOME", "`x`", "\"q\"", "a\\b", "*.txt",
                                      "-rf", "--opt=value", "x@y%z+=:,./_-", "tab\tnl\n", "é", "a;b|c&d", "~user", "!", "#x"};
    std::string script = "import shlex, sys\nfor a in sys.argv[1:]: sys.stdout.write(shlex.quote(a) + '\\0')\n";
    io::command c = io_capped::command(io_capped::query_cap, "python3", "-c", string(script));
    for (auto& a : cases) {
        c.args.push_back(string(a));
    }
    std::string expected = run(std::move(c));
    std::string got;
    for (auto& a : cases) {
        got += std::string(io::shell_quote(string(a)).as_string_view()) + '\0';
    }
    EXPECT_EQ(got, expected);
}

TEST(IoShell_Tests, JoinAsShlexJoins) {
    sgcl::vector<string> args = {"ls", "-l", "my file", "it's", ""};
    EXPECT_EQ(io::shell_quote(args), "ls -l 'my file' 'it'\"'\"'s' ''");
    EXPECT_EQ(io::shell_quote(sgcl::vector<string>{}), "");
    EXPECT_EQ(io::shell_quote(sgcl::vector<string>{"one"}), "one");
    std::string expected = run(io_capped::command(io_capped::query_cap, "python3", "-c", "import shlex; print(shlex.join(['ls', '-l', 'my file', \"it's\", '']), end='')"));
    EXPECT_EQ(std::string(io::shell_quote(args).as_string_view()), expected);
}

TEST(IoShell_Tests, SplitAsShSplits) {
    for (const char* text : {"", "   ", "a", "a b  c", " lead trail ", "a\tb c", "'a b' c", "\"a b\" c", "a'b'c", "a\"b\"c",
                             "''", "\"\"", "'' ''", "a '' b", "\\ ", "a\\ b", "\\'", "\\\"", "\\\\", "'\\'", "\"\\\"\"",
                             "\"\\$x\"", "\"\\`x\"", "\"\\a\"", "\"\\\\\"", "a\\\nb", "\"a\\\nb\"", "'a\\\nb'", "\"'\"", "'\"'",
                             "x=\"1 2\"", "--opt='a b'", "é 'ñ'", "a\"'\"b", "\"a\"'b'\\c"}) {
        EXPECT_EQ(split(text), sh_split(text)) << "[" << text << "]";
    }
}

TEST(IoShell_Tests, ANewLineIsABlank) {
    // where sh would end the command, a line of a configuration file goes on (shlex's way)
    EXPECT_EQ(split("a\tb\nc"), (std::vector<std::string>{"a", "b", "c"}));
    EXPECT_EQ(split("a\n\n'b\nc'"), (std::vector<std::string>{"a", "b\nc"}));
}

TEST(IoShell_Tests, NothingIsExpanded) {
    EXPECT_EQ(split("$HOME ~ *.txt a;b c|d e&f #g"), (std::vector<std::string>{"$HOME", "~", "*.txt", "a;b", "c|d", "e&f", "#g"}));
    EXPECT_EQ(split("\"$HOME\" '$HOME'"), (std::vector<std::string>{"$HOME", "$HOME"}));
}

TEST(IoShell_Tests, WhatShlexSplitsAlike) {
    // where shlex and sh agree, shlex too
    std::vector<std::string> cases = {"a b", "'a b' c", "\"x y\" z", "a\\ b", "''", "a'b'\"c\""};
    std::string script = "import shlex, sys\nfor a in sys.argv[1:]: sys.stdout.write('\\1'.join(shlex.split(a)) + '\\0')\n";
    io::command c = io_capped::command(io_capped::query_cap, "python3", "-c", string(script));
    for (auto& a : cases) {
        c.args.push_back(string(a));
    }
    std::string expected = run(std::move(c));
    std::string got;
    for (auto& a : cases) {
        auto w = split(a);
        for (size_t i = 0; i < w.size(); ++i) {
            got += (i ? "\1" : "") + w[i];
        }
        got += '\0';
    }
    EXPECT_EQ(got, expected);
}

TEST(IoShell_Tests, Malformed) {
    struct Case {
        const char* text;
        const char* reason;
        size_t offset;
    };
    for (Case c : {Case{"'open", "no closing quotation", 0}, Case{"a \"open", "no closing quotation", 2},
                   Case{"a\\", "no escaped character", 1}, Case{"\"a\\\"", "no closing quotation", 0},
                   Case{"ok 'x' \"", "no closing quotation", 7}, Case{"\\", "no escaped character", 0}}) {
        auto r = io::shell_split(string(c.text));
        ASSERT_FALSE(r) << c.text;
        EXPECT_EQ(r.error().code(), io::errc::invalid_argument);
        EXPECT_EQ(r.error().op(), "shell_split");
        EXPECT_EQ(r.error().path(), c.reason);
        EXPECT_EQ(r.error().count(), c.offset) << c.text;
    }
    EXPECT_EQ(io::shell_split(string("'x")).error().message(), "shell_split no closing quotation: invalid command line");
}

TEST(IoShell_Tests, RandomArgumentsBackAsTheyWere) {
    std::mt19937 rng(7);
    const std::string alphabet = "ab ' \"\\$`\t\n;|&*?#~\xc3\xa9";   // no NUL: an argument of a command has none
    for (int round = 0; round < 2000; ++round) {
        sgcl::vector<string> args;
        const int n = int(rng() % 5);
        for (int i = 0; i < n; ++i) {
            std::string a;
            const int len = int(rng() % 8);
            for (int k = 0; k < len; ++k) {
                char c = alphabet[rng() % alphabet.size()];
                a += c;
            }
            args.push_back(string(a));
        }
        auto back = io::shell_split(io::shell_quote(args));
        ASSERT_TRUE(back);
        ASSERT_EQ(back->size(), args.size());
        for (size_t i = 0; i < args.size(); ++i) {
            EXPECT_EQ((*back)[i], args[i]);
        }
    }
}

TEST(IoShell_Tests, QuotedForTheShellItself) {
    sgcl::vector<string> args = {"printf", "%s|", "a b", "it's", "$HOME", "`id`", "*", "", "\\", "\"", "new\nline"};
    std::string expected;
    for (size_t i = 2; i < args.size(); ++i) {
        expected += std::string(args[i].as_string_view()) + "|";
    }
    EXPECT_EQ(run(io_capped::command(io_capped::query_cap, "/bin/sh", "-c", io::shell_quote(args))), expected);
}

#endif
