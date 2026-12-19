//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <tests/types.h>
#include <tests/common/temp_dir.h>

#include <chrono>
#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

namespace {
    using namespace sgcl::io;
    namespace io = sgcl::io;

    // A type of the program's with a text form: env reads it by its parse
    struct Level {
        int n = 0;

        static sgcl::expected<Level, sgcl::number_error> parse(const sgcl::string& text) {
            auto v = sgcl::parse<int>(text.as_string_view());
            if (!v) {
                return sgcl::unexpected(v.error());
            }
            return Level{*v};
        }

        friend bool operator==(const Level&, const Level&) = default;
    };

    // Whether env takes a fallback of type F at overload resolution
    template<class F>
    concept EnvTakes = requires(const F& f) { io::env("SGCL_ENV_X", f); };
}

TEST(IoOs_Tests, Environment) {
    ASSERT_TRUE(io::setenv("SGCL_IO_TEST", "value"));
    auto v = io::getenv("SGCL_IO_TEST");
    ASSERT_TRUE(v);
    EXPECT_EQ(std::string_view(*v), "value");
    ASSERT_TRUE(io::setenv("SGCL_IO_EMPTY", ""));
    ASSERT_TRUE(io::getenv("SGCL_IO_EMPTY"));   // set, empty
    EXPECT_EQ(std::string_view(expand_env("a $SGCL_IO_TEST b ${SGCL_IO_TEST}c $SGCL_IO_UNSET d $ e ${x")), "a value b valuec  d $ e ${x");
    bool found = false;
    for (auto& [k, val] : io::environ()) {
        if (std::string_view(k) == "SGCL_IO_TEST") {
            found = std::string_view(val) == "value";
        }
    }
    EXPECT_TRUE(found);
    ASSERT_TRUE(io::unsetenv("SGCL_IO_TEST"));
    EXPECT_FALSE(io::getenv("SGCL_IO_TEST"));
    io::unsetenv("SGCL_IO_EMPTY");
}

namespace {
    // A variable of the process, read and written by the C library itself,
    // so that what the tests below check of io stands apart from io
    std::optional<std::string> raw(const char* name) {
        const char* v = ::getenv(name);
        return v ? std::optional<std::string>(v) : std::nullopt;
    }

    // The test's variables removed on every way out of it, a failed ASSERT
    // included (pitfall 17)
    struct Unset {
        const char* names[3];
        ~Unset() {
            for (const char* n : names) {
                ::unsetenv(n);
            }
        }
    };
}

// A name no variable can have: a NUL inside (the system would cut the name
// there), '=' inside (the system splits there: macOS's getenv of "A=B"
// gives A's value), empty. getenv answers nullopt, every form of env its
// fallback, setenv and unsetenv invalid_argument with the variable of the
// cut name left as it was; a value with a NUL is refused by setenv. On the
// old code the cut name's variable was read, set and removed, and a value
// was set cut at its NUL, with success (DESIGN 1512)
TEST(IoOs_Tests, ANameNoVariableCanHave) {
    using namespace std::chrono_literals;
    const Unset unset{{"SGCL_IO_CUT", "SGCL_IO_CUTD", "SGCL_IO_EQ"}};
    ASSERT_EQ(::setenv("SGCL_IO_CUT", "9090", 1), 0);
    ASSERT_EQ(::setenv("SGCL_IO_CUTD", "1m", 1), 0);
    ASSERT_EQ(::setenv("SGCL_IO_EQ", "B=7", 1), 0);
    const std::string_view cut("SGCL_IO_CUT\0SECRET", 18);
    const std::string_view cut_d("SGCL_IO_CUTD\0", 13);
    const std::string_view eq("SGCL_IO_EQ=B");
    for (std::string_view name : {cut, cut_d, eq, std::string_view(), std::string_view("\0SGCL_IO_CUT", 12)}) {
        const std::string shown = std::string(name).replace(0, 0, "name ");
        EXPECT_FALSE(io::getenv(name)) << shown;
        EXPECT_EQ(std::string_view(io::env(name, sgcl::string("fallback"))), "fallback") << shown;
        EXPECT_EQ(std::string_view(io::env(name, "fallback")), "fallback") << shown;
        EXPECT_EQ(io::env(name, 8080), 8080) << shown;
        EXPECT_EQ(io::env(name, Level{3}), Level{3}) << shown;
        EXPECT_EQ(io::env(name, 5s), sgcl::duration(5s)) << shown;
        for (const char* op : {"setenv", "unsetenv"}) {
            auto r = std::string_view(op) == "setenv" ? io::setenv(name, "set") : io::unsetenv(name);
            ASSERT_FALSE(r) << op << " " << shown;
            EXPECT_EQ(r.error().code(), std::errc::invalid_argument) << shown;
            EXPECT_EQ(r.error().op(), op);
            EXPECT_EQ(r.error().path().as_string_view(), name);
        }
    }
    // the variables of the cut names as they were
    EXPECT_EQ(raw("SGCL_IO_CUT"), "9090");
    EXPECT_EQ(raw("SGCL_IO_CUTD"), "1m");
    EXPECT_EQ(raw("SGCL_IO_EQ"), "B=7");
    // the error names the function and the name, its NUL escaped
    EXPECT_EQ(std::string_view(io::setenv(cut, "x").error().message()), "setenv SGCL_IO_CUT\\x00SECRET: Invalid argument");
    // a value with a NUL: refused, nothing set
    auto v = io::setenv("SGCL_IO_CUT", std::string_view("12\0" "34", 5));
    ASSERT_FALSE(v);
    EXPECT_EQ(v.error().code(), std::errc::invalid_argument);
    EXPECT_EQ(v.error().op(), "setenv");
    EXPECT_EQ(v.error().path(), "SGCL_IO_CUT");
    EXPECT_EQ(raw("SGCL_IO_CUT"), "9090");
    // an empty value is a value: getenv gives it, env the fallback
    ASSERT_TRUE(io::setenv("SGCL_IO_CUT", ""));
    EXPECT_EQ(raw("SGCL_IO_CUT"), "");
    ASSERT_TRUE(io::getenv("SGCL_IO_CUT"));
    EXPECT_EQ(std::string_view(*io::getenv("SGCL_IO_CUT")), "");
    EXPECT_EQ(io::env("SGCL_IO_CUT", 8080), 8080);
    EXPECT_EQ(std::string_view(io::env("SGCL_IO_CUT", "fallback")), "fallback");
    ASSERT_TRUE(io::setenv("SGCL_IO_CUT", "9090"));
    // expand_env: a braced name with a NUL, an '=' or none expands to
    // nothing; the whole names still expand
    const std::string braced = std::string("a${SGCL_IO_CUT") + '\0' + "X}b${SGCL_IO_EQ=B}c${}d";
    EXPECT_EQ(std::string_view(expand_env(braced)), "abcd");
    EXPECT_EQ(std::string_view(expand_env("$SGCL_IO_CUT ${SGCL_IO_EQ}")), "9090 B=7");
}

// env(name, fallback): the value as the fallback's type; the fallback for
// an unset or empty variable; a value that is no such type throws with
// the name, the value and the type
TEST(IoOs_Tests, EnvAsTheFallbacksType) {
    using namespace std::chrono_literals;
    ASSERT_TRUE(io::unsetenv("SGCL_ENV_X"));
    EXPECT_EQ(io::env("SGCL_ENV_X", 8080), 8080);
    EXPECT_EQ(std::string_view(io::env("SGCL_ENV_X", "localhost")), "localhost");
    EXPECT_EQ(io::env("SGCL_ENV_X", 5s), 5 * sgcl::second);
    ASSERT_TRUE(io::setenv("SGCL_ENV_X", ""));
    EXPECT_EQ(io::env("SGCL_ENV_X", 7), 7);   // empty: unset
    EXPECT_EQ(std::string_view(io::env("SGCL_ENV_X", sgcl::string("d"))), "d");

    ASSERT_TRUE(io::setenv("SGCL_ENV_X", "9090"));
    EXPECT_EQ(io::env("SGCL_ENV_X", 8080), 9090);
    EXPECT_EQ(io::env("SGCL_ENV_X", uint16_t(1)), 9090);
    EXPECT_EQ(io::env("SGCL_ENV_X", 0.5), 9090.0);
    EXPECT_EQ(std::string_view(io::env("SGCL_ENV_X", "localhost")), "9090");
    ASSERT_TRUE(io::setenv("SGCL_ENV_X", "true"));
    EXPECT_TRUE(io::env("SGCL_ENV_X", false));
    ASSERT_TRUE(io::setenv("SGCL_ENV_X", "1m30s"));
    EXPECT_EQ(io::env("SGCL_ENV_X", 5s), 90 * sgcl::second);
    EXPECT_EQ(io::env("SGCL_ENV_X", sgcl::duration(5s)), 90 * sgcl::second);
    ASSERT_TRUE(io::setenv("SGCL_ENV_X", "3"));
    EXPECT_EQ(io::env("SGCL_ENV_X", Level{1}), Level{3});   // T::parse

    ASSERT_TRUE(io::setenv("SGCL_ENV_X", "abc"));
    try {
        (void)io::env("SGCL_ENV_X", 8080);
        ADD_FAILURE() << "no exception";
    } catch (const std::invalid_argument& e) {
        EXPECT_EQ(std::string_view(e.what()), "sgcl::io::env: SGCL_ENV_X=\"abc\" is not an integer: not a number");
    }
    ASSERT_TRUE(io::setenv("SGCL_ENV_X", "70000"));
    EXPECT_THROW((void)io::env("SGCL_ENV_X", uint16_t(1)), std::invalid_argument);   // out of the type's range
    ASSERT_TRUE(io::setenv("SGCL_ENV_X", "yes"));
    EXPECT_THROW((void)io::env("SGCL_ENV_X", false), std::invalid_argument);
    ASSERT_TRUE(io::setenv("SGCL_ENV_X", "5 s"));
    try {
        (void)io::env("SGCL_ENV_X", 5s);
        ADD_FAILURE() << "no exception";
    } catch (const std::invalid_argument& e) {
        EXPECT_TRUE(std::string_view(e.what()).starts_with("sgcl::io::env: SGCL_ENV_X=\"5 s\" is not a duration: "));
    }
    ASSERT_TRUE(io::setenv("SGCL_ENV_X", "high"));
    try {
        (void)io::env("SGCL_ENV_X", Level{1});
        ADD_FAILURE() << "no exception";
    } catch (const std::invalid_argument& e) {
        EXPECT_EQ(std::string_view(e.what()), "sgcl::io::env: SGCL_ENV_X=\"high\" is not a value of its type: not a number");
    }
    ASSERT_TRUE(io::unsetenv("SGCL_ENV_X"));
}

// A value of the environment is text from outside: in env's exception the
// name and the value are written as an error message writes such text
// (RULES 4 "Errors", core's escape_controls): an ESC sequence, a control
// of bidirectional text (U+202E), the line separator (U+2028) and a byte
// that is not UTF-8 as \xHH, each byte; valid UTF-8 kept (DESIGN 1579)
TEST(IoOs_Tests, EnvsMessageEscapesTheNameAndTheValue) {
    const std::string name = "SGCL_ENV_\x1b[31m";
    const std::string value = "a\x1b[2Jb\xE2\x80\xAE" "c\xE2\x80\xA8" "d\xFF" "e\xC3\xA9";
    ASSERT_TRUE(io::setenv(name, value));
    try {
        (void)io::env(name, 8080);
        ADD_FAILURE() << "no exception";
    } catch (const std::invalid_argument& e) {
        EXPECT_EQ(std::string_view(e.what()),
                  R"(sgcl::io::env: SGCL_ENV_\x1B[31m="a\x1B[2Jb\xE2\x80\xAEc\xE2\x80\xA8d\xFFe)" "\xC3\xA9" R"(" is not an integer: not a number)");
    }
    ASSERT_TRUE(io::setenv(name, "\r\nlevel=forged"));
    try {
        (void)io::env(name, std::chrono::seconds(5));
        ADD_FAILURE() << "no exception";
    } catch (const std::invalid_argument& e) {
        EXPECT_TRUE(std::string_view(e.what()).starts_with(R"(sgcl::io::env: SGCL_ENV_\x1B[31m="\x0D\x0Alevel=forged" is not a duration: )")) << e.what();
    }
    ASSERT_TRUE(io::unsetenv(name));
}

// A std::string_view fallback converts to a string only explicitly
// (DESIGN 985): the template form refuses it at the call, not in its body,
// and the string form takes the copy the call spells
TEST(IoOs_Tests, EnvRefusesAViewFallbackAtTheCall) {
    static_assert(!EnvTakes<std::string_view>);
    static_assert(EnvTakes<sgcl::string> && EnvTakes<const char*> && EnvTakes<std::string> && EnvTakes<int>);
    ASSERT_TRUE(io::unsetenv("SGCL_ENV_X"));
    std::string_view fallback = "localhost";
    EXPECT_EQ(std::string_view(io::env("SGCL_ENV_X", sgcl::string(fallback))), "localhost");
}

TEST(IoOs_Tests, ProcessAndDirectories) {
    auto a = args();
    ASSERT_GE(a.size(), 1u);
    EXPECT_TRUE(a[0].contains("tests_io"));
    auto exe = executable();
    ASSERT_TRUE(exe);
    EXPECT_TRUE(path::is_abs(*exe));
    EXPECT_TRUE(is_regular(*exe));
    EXPECT_TRUE(exe->contains("tests_io"));
    EXPECT_GT(pid(), 0);
    auto host = hostname();
    ASSERT_TRUE(host);
    EXPECT_FALSE(host->empty());
    auto home = home_dir();
    ASSERT_TRUE(home);
    EXPECT_TRUE(is_directory(*home));
    ASSERT_TRUE(cache_dir());
    ASSERT_TRUE(config_dir());
    EXPECT_TRUE(is_directory(temp_dir()));
    auto wd = working_dir();
    ASSERT_TRUE(wd);
    auto tmp = make_temp_dir();
    ASSERT_TRUE(tmp);
    auto removed = sgcl_test::TempDir::adopt(tmp->str());   // on every outcome
    ASSERT_TRUE(io::chdir(*tmp));
    auto now = working_dir();
    ASSERT_TRUE(now);
    // the temporary directory may be reached through a symlink (/tmp on macOS)
    EXPECT_EQ(value_of(io::stat(*now)).modified, value_of(io::stat(*tmp)).modified);
    ASSERT_TRUE(io::chdir(*wd));
    io::remove_all(*tmp);
}

TEST(IoOs_Tests, StandardStreams) {
    EXPECT_EQ(io::stdout.fd(), 1);
    EXPECT_FALSE(io::stdout.file().is_closed());
    EXPECT_EQ(io::stdout.file(), io::stdout.file());   // one file, made once
    EXPECT_EQ(io::stderr.fd(), 2);
    EXPECT_EQ(io::stderr.file().path(), "stderr");
    EXPECT_EQ(io::stdin.fd(), 0);
    // the C streams under their names in the same unit
    EXPECT_EQ(fileno(::stderr), 2);
    EXPECT_EQ(fileno(::stdin), 0);
    EXPECT_GE(fprintf(::stderr, "%s", ""), 0);
    EXPECT_EQ(is_terminal(1), ::isatty(1) == 1);
}
