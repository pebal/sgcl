//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// io: io::error in the family of the errors (DESIGN 655, 794: its
// `families` line, family::error), and the family of what a stat says about a file
// (io::mixin::file_status, io::family::file_status: io::file_info and
// net::sftp::file_info, tests/net/families_errors.cpp), whose questions of
// the type the mixin carries once: is_regular, is_directory, is_symlink, the
// same answers as the struct's own bodies gave, the struct an aggregate
// built with designators as before.
#include <tests/types.h>
#include <sgcl/core/req.h>
#include <sgcl/io/error.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/mixin/file_status.h>
#include <sgcl/io/virtual_fs.h>

#include <concepts>
#include <system_error>
#include <type_traits>

using namespace sgcl;

namespace {
    // A struct of the program's with the same fields and questions: no
    // member, the requirement is the declaration
    struct ProgramInfo {
        io::file_type type = io::file_type::unknown;

        bool is_regular() const noexcept {
            return type == io::file_type::regular;
        }
    };

    // The bodies the struct had, for the comparison
    bool old_regular(const io::file_info& f) {
        return f.type == io::file_type::regular;
    }

    bool old_directory(const io::file_info& f) {
        return f.type == io::file_type::directory;
    }

    bool old_symlink(const io::file_info& f) {
        return f.type == io::file_type::symlink;
    }
}

static_assert(req::declares<io::error, family::error>);
static_assert(!req::declares<io::errc, family::error>);
static_assert(!req::declares<io::file_info, family::error>);
static_assert(std::equality_comparable<io::error>);   // by the code, as before
static_assert(sizeof(io::error) == 32);   // four words, as before

static_assert(sgcl::req::declares<io::file_info, io::family::file_status>);
static_assert(sgcl::req::declares<const io::file_info&, io::family::file_status>);
static_assert(!sgcl::req::declares<io::directory_entry, io::family::file_status>);   // a listing's entry: is_directory alone, the type from the listing
static_assert(!sgcl::req::declares<ProgramInfo, io::family::file_status>);
static_assert(!sgcl::req::declares<io::error, io::family::file_status>);
static_assert(!sgcl::req::declares<int, io::family::file_status>);

// Still an aggregate, its size and its noexcept questions as before; no ==
// came with the base
static_assert(std::is_aggregate_v<io::file_info>);
static_assert(std::is_empty_v<io::mixin::file_status<io::file_info>>);
static_assert(noexcept(std::declval<const io::file_info&>().is_regular()));
static_assert(noexcept(std::declval<const io::file_info&>().is_directory()));
static_assert(noexcept(std::declval<const io::file_info&>().is_symlink()));
static_assert(!std::equality_comparable<io::file_info>);

TEST(IoFamiliesErrors_Tests, TheTypeQuestionsAreTheStructsBodies) {
    for (auto t : {io::file_type::unknown, io::file_type::regular, io::file_type::directory, io::file_type::symlink, io::file_type::block,
                   io::file_type::character, io::file_type::fifo, io::file_type::socket}) {
        io::file_info f{.name = "x", .type = t};
        EXPECT_EQ(f.is_regular(), old_regular(f));
        EXPECT_EQ(f.is_directory(), old_directory(f));
        EXPECT_EQ(f.is_symlink(), old_symlink(f));
    }
    // The value-initialized one: the unknown type, none of the three
    io::file_info none{};
    EXPECT_FALSE(none.is_regular() || none.is_directory() || none.is_symlink());
    // A copy and a moved-from one answer as the original: the fields are values
    io::file_info dir{.name = "d", .type = io::file_type::directory};
    io::file_info moved = std::move(dir);
    EXPECT_TRUE(moved.is_directory());
    EXPECT_TRUE(dir.is_directory());
}

// What a stat of the disk and of a file system gives answers through the mixin
TEST(IoFamiliesErrors_Tests, AStatAnswersThroughTheMixin) {
    auto here = io::stat(".");
    ASSERT_TRUE(here.has_value());
    EXPECT_TRUE(here->is_directory());
    EXPECT_FALSE(here->is_regular());
    io::fs tree = io::memory_fs();
    ASSERT_TRUE(tree.write_file("a.txt", "abc").has_value());
    auto f = tree.stat("a.txt");
    ASSERT_TRUE(f.has_value());
    EXPECT_TRUE(f->is_regular());
    EXPECT_FALSE(f->is_directory() || f->is_symlink());
    auto missing = io::stat("no such file, families_errors");
    ASSERT_FALSE(missing.has_value());
    EXPECT_TRUE(missing.error().is_not_found());
}
