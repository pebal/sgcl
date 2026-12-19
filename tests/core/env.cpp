//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// detail/env.h: the settings of the environment (SGCL_MEMORY_LIMIT,
// SGCL_WORKERS, ...) read as numbers. A value that does not begin with a
// digit is ignored with its line on stderr: strtoull skips white space and
// takes a sign, so " -1" read as 2^64 - 1, a memory limit of everything,
// with no line (audit core-cont 5). Each case sets the variable, reads it
// and puts back what the environment had; the heap read its limit when it
// was first used, before any test, so nothing here changes it.
#include <tests/types.h>
#include <sgcl/core/detail/env.h>

#include <cstdlib>
#include <string>

namespace {
    // The variable set to `value` while the object lives, then as it was
    struct EnvSet {
        const char* name;
        std::string old;
        bool had;

        EnvSet(const char* n, const char* value) : name(n) {
            const char* v = std::getenv(n);
            had = v != nullptr;
            old = v ? v : "";
            ::setenv(n, value, 1);
        }

        ~EnvSet() {
            if (had) {
                ::setenv(name, old.c_str(), 1);
            } else {
                ::unsetenv(name);
            }
        }
    };

    // What env_size_or_percent read, and what it printed
    struct SizeRead {
        sgcl::detail::EnvSize size;
        std::string printed;
    };

    SizeRead read_size(const char* name, const char* value) {
        EnvSet set(name, value);
        ::testing::internal::CaptureStderr();
        SizeRead r;
        r.size = sgcl::detail::env_size_or_percent(name);
        r.printed = ::testing::internal::GetCapturedStderr();
        return r;
    }

    struct UnsignedRead {
        unsigned value;
        std::string printed;
    };

    UnsignedRead read_unsigned(const char* name, const char* value) {
        EnvSet set(name, value);
        ::testing::internal::CaptureStderr();
        UnsignedRead r;
        r.value = sgcl::detail::env_unsigned(name, 7);
        r.printed = ::testing::internal::GetCapturedStderr();
        return r;
    }
}

// " -1" is refused with the line on stderr, not read as a limit of 2^64 - 1
TEST(Env_Tests, AMemoryLimitThatDoesNotBeginWithADigit) {
    for (const char* text : {" -1", "-1", " 1", "\t512M", "+5", "+50%", " 0", "-0", "\n1G"}) {
        SizeRead r = read_size("SGCL_MEMORY_LIMIT", text);
        EXPECT_FALSE(r.size.set) << "[" << text << "] " << r.size.value;
        EXPECT_EQ(r.size.value, 0u) << "[" << text << "]";
        EXPECT_NE(r.printed.find("SGCL_MEMORY_LIMIT"), std::string::npos) << "[" << text << "]";
        EXPECT_NE(r.printed.find("ignored"), std::string::npos) << "[" << text << "]";
    }
}

// What reads stays read, at its edges
TEST(Env_Tests, AMemoryLimitThatReads) {
    SizeRead bytes = read_size("SGCL_MEMORY_LIMIT", "536870912");
    EXPECT_TRUE(bytes.size.set);
    EXPECT_FALSE(bytes.size.percent);
    EXPECT_EQ(bytes.size.value, 536870912u);
    EXPECT_TRUE(bytes.printed.empty());
    SizeRead giga = read_size("SGCL_MEMORY_LIMIT", "2G");
    EXPECT_TRUE(giga.size.set);
    EXPECT_EQ(giga.size.value, uint64_t(2) << 30);
    SizeRead percent = read_size("SGCL_MEMORY_LIMIT", "100%");
    EXPECT_TRUE(percent.size.set);
    EXPECT_TRUE(percent.size.percent);
    EXPECT_EQ(percent.size.value, 100u);
    SizeRead largest = read_size("SGCL_MEMORY_LIMIT", "18446744073709551615");
    EXPECT_TRUE(largest.size.set);
    EXPECT_EQ(largest.size.value, ~uint64_t(0));
    for (const char* text : {"0", "101%", "18446744073709551616", "17179869184G", "12Q", "1KB", "1 "}) {
        SizeRead r = read_size("SGCL_MEMORY_LIMIT", text);
        EXPECT_FALSE(r.size.set) << "[" << text << "]";
        EXPECT_FALSE(r.printed.empty()) << "[" << text << "]";
    }
    SizeRead empty = read_size("SGCL_MEMORY_LIMIT", "");
    EXPECT_FALSE(empty.size.set);
    EXPECT_TRUE(empty.printed.empty());   // not set: nothing to say
}

// The unsigned settings (SGCL_WORKERS) the same: a digit first
TEST(Env_Tests, AnUnsignedThatDoesNotBeginWithADigit) {
    for (const char* text : {" 4", "+4", " -1", "-1", "\t8"}) {
        UnsignedRead r = read_unsigned("SGCL_TEST_ENV_UNSIGNED", text);
        EXPECT_EQ(r.value, 7u) << "[" << text << "]";
        EXPECT_NE(r.printed.find("ignored"), std::string::npos) << "[" << text << "]";
    }
    UnsignedRead four = read_unsigned("SGCL_TEST_ENV_UNSIGNED", "4");
    EXPECT_EQ(four.value, 4u);
    EXPECT_TRUE(four.printed.empty());
    UnsignedRead largest = read_unsigned("SGCL_TEST_ENV_UNSIGNED", "4294967295");
    EXPECT_EQ(largest.value, 4294967295u);
    UnsignedRead past = read_unsigned("SGCL_TEST_ENV_UNSIGNED", "4294967296");
    EXPECT_EQ(past.value, 7u);
}
