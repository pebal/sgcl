//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The tests' own temporary directories (tests/common/temp_dir.h): what a
// test makes is gone on every way out of its scope (the end, an early
// return, an exception), also a tree it left without permissions, and all
// of it lies in this process's directory, removed when the program ends
// (2026-10-16: runs had left ~62 000 entries, ~12 GB, in $TMPDIR).
#if !defined(_WIN32)

#include <tests/types.h>
#include <tests/common/temp_dir.h>

#include <filesystem>
#include <fstream>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

namespace {
    namespace fs = std::filesystem;

    // A tree of files with a directory nobody may enter or write and one
    // only read: what a test of permissions leaves behind. In the locked
    // directory, where the removal's second pass opens what it finds, a
    // link to `outside`, a directory of the user's with a file: never
    // followed, so the file stays
    void fill(const fs::path& dir, const fs::path& outside) {
        fs::create_directories(dir / "a/b");
        std::ofstream(dir / "a/b/file") << "x";
        fs::create_directories(dir / "locked/inner");
        std::ofstream(dir / "locked/inner/file") << "y";
        fs::create_directory_symlink(outside, dir / "locked/inner/outside");
        fs::create_directories(dir / "readonly");
        std::ofstream(dir / "readonly/file") << "z";
        ASSERT_EQ(::chmod((dir / "locked/inner").c_str(), 0), 0);
        ASSERT_EQ(::chmod((dir / "locked").c_str(), 0), 0);
        ASSERT_EQ(::chmod((dir / "readonly").c_str(), 0555), 0);
    }

    fs::path made_and_left_early(bool leave) {
        sgcl_test::TempDir dir("sgcl-helper");
        fs::path path = dir.path();
        if (leave) {
            return path;
        }
        std::ofstream(dir / "late") << "never reached";
        return path;
    }
}

TEST(TestTempDir_Tests, TheProcessDirectoryHoldsEverything) {
    const fs::path root = sgcl_test::temp_root();
    EXPECT_TRUE(fs::is_directory(root));
    EXPECT_EQ(std::string(sgcl_test::temp_root_str()), root.string());
    // named to the children, so that a child test program works in it
    ASSERT_NE(std::getenv("SGCL_TEST_TEMP_ROOT"), nullptr);
    EXPECT_EQ(std::string(std::getenv("SGCL_TEST_TEMP_ROOT")), root.string());
    if (sgcl_test::process_temp_dir().owned()) {   // not run as another test program's child
        EXPECT_EQ(fs::canonical(root.parent_path()), fs::canonical(sgcl_test::temp_detail::system_temp_parent()));
        // sgcl-t<pid>-<6 random>
        const std::string name = root.filename().string(), prefix = "sgcl-t" + std::to_string(::getpid()) + "-";
        EXPECT_EQ(name.rfind(prefix, 0), 0u) << root;
        EXPECT_EQ(name.size(), prefix.size() + 6) << root;
        EXPECT_EQ(fs::status(root).permissions() & fs::perms::all, fs::perms::owner_all);
    }
    sgcl_test::TempDir dir("x");
    EXPECT_EQ(dir.path().parent_path(), root);
    auto a = sgcl_test::scratch_dir("s"), b = sgcl_test::scratch_dir("s");
    EXPECT_NE(a, b);
    EXPECT_EQ(a.parent_path(), root);
    EXPECT_TRUE(fs::is_directory(a) && fs::is_directory(b));
}

// A unix socket's path in a program's directory: the longest a test makes
// (tests/net/ssh: sgcl_ssh_agent_asked/agent.sock) fits sun_path for this
// process id and for the longest ones a system gives (Linux's pid_max
// 4 194 304: 7 digits), the directory's name as process_temp_dir() makes
// it. A $TMPDIR too long for it fails here first, by name
TEST(TestTempDir_Tests, ASocketPathFitsForAnyProcessId) {
    const fs::path parent = sgcl_test::temp_detail::system_temp_parent();
    for (long pid : {long(::getpid()), 99999L, 4194304L}) {
        const std::string name = sgcl_test::temp_detail::root_prefix(pid) + "-abcdef";
        EXPECT_EQ(name, "sgcl-t" + std::to_string(pid) + "-abcdef");
        const std::string socket = (parent / name / "sgcl_ssh_agent_asked" / "agent.sock").string();
        EXPECT_LT(socket.size(), sizeof(sockaddr_un::sun_path)) << socket;
    }
}

// The parent as io::temp_dir() takes it: TMPDIR when set and not empty, else
// /tmp; a relative TMPDIR made absolute. A program whose TMPDIR is empty or
// where no directory can be made starts all the same, in /tmp, with a line
// saying why (it ended before main with an uncaught filesystem_error)
TEST(TestTempDir_Tests, AnEmptyOrUnusableTmpdirFallsBackToTmp) {
    const char* old = std::getenv("TMPDIR");
    const std::string saved = old ? old : "";
    const std::string root = std::getenv("SGCL_TEST_TEMP_ROOT");
    ASSERT_EQ(::setenv("TMPDIR", "", 1), 0);
    EXPECT_EQ(sgcl_test::temp_detail::system_temp_parent(), fs::path("/tmp"));
    ASSERT_EQ(::setenv("TMPDIR", "relative-tmp", 1), 0);
    EXPECT_EQ(sgcl_test::temp_detail::system_temp_parent(), fs::current_path() / "relative-tmp");
    // children run the program again with no directory to inherit
    const std::string style = GTEST_FLAG_GET(death_test_style);
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    ASSERT_EQ(::unsetenv("SGCL_TEST_TEMP_ROOT"), 0);
    auto child = [] {
        std::fprintf(stderr, "root=%s\n", sgcl_test::temp_root_str());
        std::exit(sgcl_test::process_temp_dir().owned() ? 0 : 1);   // removes its directory
    };
    ASSERT_EQ(::setenv("TMPDIR", "", 1), 0);
    EXPECT_EXIT(child(), testing::ExitedWithCode(0), "root=/tmp/sgcl-t[0-9]+-");
    ASSERT_EQ(::setenv("TMPDIR", "/no/such/directory", 1), 0);
    EXPECT_EXIT(child(), testing::ExitedWithCode(0), "no directory can be made in /no/such/directory \\(TMPDIR\\)(.|\n)*root=/tmp/sgcl-t[0-9]+-");
    GTEST_FLAG_SET(death_test_style, style);
    if (old) {
        ::setenv("TMPDIR", saved.c_str(), 1);
    } else {
        ::unsetenv("TMPDIR");
    }
    ::setenv("SGCL_TEST_TEMP_ROOT", root.c_str(), 1);
    EXPECT_EQ(sgcl_test::temp_detail::system_temp_parent(), fs::absolute(old ? fs::path(saved) : fs::path("/tmp")));
}

// A death test's child (and any test program run by a test) works in the
// parent's directory: what it makes before it ends through _Exit is
// removed with the parent's
TEST(TestTempDir_Tests, AChildEndingThroughExitLeavesNothingOfItsOwn) {
    const std::string style = GTEST_FLAG_GET(death_test_style);
    GTEST_FLAG_SET(death_test_style, "threadsafe");   // the child runs the program again
    const fs::path root = sgcl_test::temp_root();
    const fs::path marker = root / ("child-" + std::to_string(::getpid()));
    EXPECT_EXIT({
        bool shared = sgcl_test::temp_root() == root && !sgcl_test::process_temp_dir().owned();
        std::ofstream(sgcl_test::temp_root() / ("child-" + std::to_string(::getppid()))) << "x";
        std::_Exit(shared ? 0 : 1);
    }, testing::ExitedWithCode(0), "");
    GTEST_FLAG_SET(death_test_style, style);
    EXPECT_TRUE(fs::exists(marker));   // in the parent's directory, removed at its exit
    fs::remove(marker);
}

TEST(TestTempDir_Tests, ATreeWithoutPermissionsIsRemoved) {
    fs::path path;
    sgcl_test::TempDir outside("sgcl-outside");
    std::ofstream(outside / "kept") << "k";
    {
        sgcl_test::TempDir dir("sgcl-helper");
        path = dir.path();
        fill(path, outside.path());
        ASSERT_FALSE(HasFatalFailure());
    }
    EXPECT_FALSE(fs::exists(fs::symlink_status(path))) << path;
    EXPECT_TRUE(fs::exists(outside / "kept"));
    EXPECT_EQ(fs::status(outside.path()).permissions() & fs::perms::all, fs::perms::owner_all);
}

TEST(TestTempDir_Tests, RemovedOnAnEarlyReturnAndAnException) {
    const fs::path early = made_and_left_early(true), late = made_and_left_early(false);
    EXPECT_FALSE(fs::exists(early));
    EXPECT_FALSE(fs::exists(late));
    fs::path thrown;
    try {
        sgcl_test::TempDir dir("sgcl-helper");
        thrown = dir.path();
        std::ofstream(dir / "f") << "x";
        throw std::runtime_error("out");
    } catch (const std::runtime_error&) {
    }
    ASSERT_FALSE(thrown.empty());
    EXPECT_FALSE(fs::exists(thrown));
}

TEST(TestTempDir_Tests, MovedAdoptedAndAssigned) {
    fs::path first, second;
    {
        sgcl_test::TempDir a("sgcl-helper");
        first = a.path();
        sgcl_test::TempDir b(std::move(a));
        EXPECT_TRUE(a.path().empty());
        EXPECT_EQ(b.path(), first);
        EXPECT_TRUE(fs::exists(first));   // the moved-from one removed nothing
        sgcl_test::TempDir c("sgcl-helper");
        second = c.path();
        c = std::move(b);                  // c's own directory goes now
        EXPECT_FALSE(fs::exists(second));
        EXPECT_TRUE(fs::exists(first));
    }
    EXPECT_FALSE(fs::exists(first));
    // a directory made elsewhere (io::make_temp_dir under test)
    auto made = sgcl::io::make_temp_dir(sgcl_test::temp_root_str(), "adopted-*");
    ASSERT_TRUE(made);
    const fs::path adopted = made->str();
    sgcl_test::TempDir outside("sgcl-outside");
    {
        auto guard = sgcl_test::TempDir::adopt(adopted);
        EXPECT_EQ(guard.str(), adopted.string());
        EXPECT_EQ(std::string(guard.c_str()), adopted.string());
        fill(adopted, outside.path());
        ASSERT_FALSE(HasFatalFailure());
    }
    EXPECT_FALSE(fs::exists(adopted));
    EXPECT_TRUE(fs::is_directory(outside.path()));
}

#endif
