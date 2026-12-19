//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// slog: the members of io's family of the streams that close (DESIGN 661,
// RULES §4 "Shared interfaces"; io's side: tests/io/closers.cpp). The two
// files a logger writes to, rotating_file and audit_file, declare
// io::family::closer and meet its contract; neither has an async_close.
#include <tests/types.h>
#include <tests/common/temp_dir.h>
#include <sgcl/io/file.h>
#include <sgcl/io/family.h>
#include <sgcl/slog/audit.h>
#include <sgcl/slog/rotating_file.h>

#include <string>


// The structural questions the families' contracts answer (io/family.h): a
// type with the method, declared or not; the async half is no family
template<class T>
constexpr bool has_close = sgcl::io::family::closer::contract<std::remove_cvref_t<T>>;

template<class T>
concept has_async_close = requires(std::remove_cvref_t<T>& t) { { t.async_close() } -> std::same_as<sgcl::async::task<sgcl::expected<void, sgcl::io::error>>>; };

template<class T>
concept has_async_read = requires(std::remove_cvref_t<T>& t, const sgcl::slice<sgcl::byte>& b) { { t.async_read(b) } -> std::same_as<sgcl::async::task<sgcl::expected<size_t, sgcl::io::error>>>; };

template<class T>
concept has_async_write = requires(std::remove_cvref_t<T>& t, const sgcl::slice<const sgcl::byte>& b) { { t.async_write(b) } -> std::same_as<sgcl::async::task<sgcl::expected<size_t, sgcl::io::error>>>; };

using namespace sgcl;

namespace {
    expected<void, io::error> close_it(sgcl::req::declares<io::family::closer> auto& c) {
        return c.close();
    }
}

static_assert(sgcl::req::declares<slog::rotating_file, io::family::closer> && !has_async_close<slog::rotating_file>);
static_assert(sgcl::req::declares<slog::audit_file, io::family::closer> && !has_async_close<slog::audit_file>);
static_assert(sizeof(slog::rotating_file) == sizeof(void*) && sizeof(slog::audit_file) == sizeof(void*));

// A rotating file closed through the requirement: what was written is in the
// file
TEST(SlogClosers_Tests, ARotatingFileClosedThroughTheRequirement) {
    sgcl_test::TempDir dir("sgcl-closers");
    std::string path = dir.str() + "/log";
    auto f = slog::rotating_file::open(path);
    ASSERT_TRUE(f);
    ASSERT_TRUE(f->write("a line\n"));
    ASSERT_TRUE(close_it(*f));
    auto text = io::read_text(path);
    ASSERT_TRUE(text);
    EXPECT_EQ(*text, "a line\n");
}
