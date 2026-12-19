//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// io::write_file with write_options: the mode, and the atomic replacement
// (a temporary file in the directory, synced, renamed over the path, the
// directory synced) whose readers see the old file or the new one whole.
#if !defined(_WIN32)

#include <tests/types.h>
#include <tests/common/temp_dir.h>

#include <atomic>
#include <string>
#include <thread>
#include <vector>

namespace {
    namespace io = sgcl::io;
    namespace async = sgcl::async;
    using sgcl::string;

    struct IoWriteAtomic_Tests : testing::Test {
        std::string _dir;

        void SetUp() override {
            _dir = io::make_temp_dir(sgcl_test::temp_root_str(), "sgcl-atomic-*").value().str();
        }

        void TearDown() override {
            (void)io::chmod(dir(), io::permissions(0755));
            io::remove_all(dir());
        }

        string dir() const {
            return string(_dir);
        }

        string at(const char* name) const {
            return io::path::join(dir(), name);
        }

        // the entries of the directory but the ones named
        size_t entries() const {
            return io::read_dir(dir()).value().size();
        }
    };
}

TEST_F(IoWriteAtomic_Tests, ANewFile) {
    ASSERT_TRUE(io::write_file(at("a.txt"), "first", {.atomic = true}));
    EXPECT_EQ(io::read_text(at("a.txt")).value(), "first");
    EXPECT_EQ(entries(), 1u);   // no temporary file left
}

TEST_F(IoWriteAtomic_Tests, ReplacesTheOldOne) {
    ASSERT_TRUE(io::write_file(at("a.txt"), "an old and longer text"));
    ASSERT_TRUE(io::write_file(at("a.txt"), "new", {.atomic = true}));
    EXPECT_EQ(io::read_text(at("a.txt")).value(), "new");
    EXPECT_EQ(entries(), 1u);
}

TEST_F(IoWriteAtomic_Tests, TheModeUnderTheMask) {
    auto old = io::umask(io::permissions(022));
    ASSERT_TRUE(io::write_file(at("a"), "x", {.mode = io::permissions(0640), .atomic = true}));
    ASSERT_TRUE(io::write_file(at("b"), "x", {.mode = io::permissions(0666), .atomic = true}));
    ASSERT_TRUE(io::write_file(at("c"), "x", {.mode = io::permissions(0600)}));
    io::umask(old);
    EXPECT_EQ(io::stat(at("a")).value().mode & io::permissions::all, io::permissions(0640));
    EXPECT_EQ(io::stat(at("b")).value().mode & io::permissions::all, io::permissions(0644));
    EXPECT_EQ(io::stat(at("c")).value().mode & io::permissions::all, io::permissions(0600));
}

TEST_F(IoWriteAtomic_Tests, BytesAndEmpty) {
    sgcl::vector<sgcl::byte> bytes;
    for (int i = 0; i < 70000; ++i) {
        bytes.push_back(sgcl::byte(i * 7));
    }
    ASSERT_TRUE(io::write_file(at("bin"), bytes, {.atomic = true}));
    EXPECT_EQ(io::read_file(at("bin")).value(), bytes);
    ASSERT_TRUE(io::write_file(at("bin"), "", {.atomic = true}));
    EXPECT_EQ(io::stat(at("bin")).value().size, 0u);
}

TEST_F(IoWriteAtomic_Tests, AFailureLeavesTheOldFile) {
    ASSERT_TRUE(io::write_file(at("keep"), "kept"));
    // a directory in the way: the rename fails, the temporary goes
    ASSERT_TRUE(io::mkdir(at("dir")));
    ASSERT_TRUE(io::write_file(at("dir/inside"), "x"));
    auto r = io::write_file(at("dir"), "y", {.atomic = true});
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().op(), "rename");
    EXPECT_EQ(entries(), 2u);
    EXPECT_EQ(io::read_text(at("keep")).value(), "kept");
    // a directory that does not exist: the temporary cannot be made
    auto missing = io::write_file(at("no/such/file"), "x", {.atomic = true});
    ASSERT_FALSE(missing);
    EXPECT_TRUE(missing.error().is_not_found());
    EXPECT_EQ(missing.error().op(), "open");
    // a directory without the right to write: the old file as it was
    if (io::euid() != 0) {
        ASSERT_TRUE(io::chmod(dir(), io::permissions(0555)));
        auto denied = io::write_file(at("keep"), "lost", {.atomic = true});
        ASSERT_TRUE(io::chmod(dir(), io::permissions(0755)));
        ASSERT_FALSE(denied);
        EXPECT_TRUE(denied.error().is_permission());
        EXPECT_EQ(io::read_text(at("keep")).value(), "kept");
    }
}

TEST_F(IoWriteAtomic_Tests, ALinkIsReplacedNotItsTarget) {
    ASSERT_TRUE(io::write_file(at("target"), "target"));
    ASSERT_TRUE(io::symlink("target", at("link")));
    ASSERT_TRUE(io::write_file(at("link"), "new", {.atomic = true}));
    EXPECT_EQ(io::read_text(at("target")).value(), "target");
    EXPECT_TRUE(io::lstat(at("link")).value().is_regular());
    EXPECT_EQ(io::read_text(at("link")).value(), "new");
}

TEST_F(IoWriteAtomic_Tests, ARelativePath) {
    auto cwd = io::working_dir().value();
    ASSERT_TRUE(io::chdir(dir()));
    auto r = io::write_file("plain", "in the working directory", {.atomic = true});
    ASSERT_TRUE(io::chdir(cwd));
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_EQ(io::read_text(at("plain")).value(), "in the working directory");
}

TEST_F(IoWriteAtomic_Tests, ReadersSeeTheOldOrTheNew) {
    const std::string a(100000, 'a');
    const std::string b(50000, 'b');
    ASSERT_TRUE(io::write_file(at("f"), string(a)));
    std::atomic<bool> done = false;
    std::atomic<int> torn = 0;
    std::thread reader([&] {
        while (!done.load()) {
            auto t = io::read_text(at("f"));
            if (t && t->as_string_view() != a && t->as_string_view() != b) {
                ++torn;
            }
        }
    });
    for (int i = 0; i < 50; ++i) {
        ASSERT_TRUE(io::write_file(at("f"), string(i % 2 ? a : b), {.atomic = true}));
    }
    done = true;
    reader.join();
    EXPECT_EQ(torn.load(), 0);
    EXPECT_EQ(entries(), 1u);
}

TEST_F(IoWriteAtomic_Tests, TheTaskForm) {
    auto t = [](string path) -> async::task<bool> {
        auto r = co_await io::async_write_file(path, "from a task", {.atomic = true});
        sgcl::vector<sgcl::byte> data = {sgcl::byte(1), sgcl::byte(2)};
        auto s = co_await io::async_write_file(path + ".bin", data, io::write_options{.atomic = true});
        co_return r && s;
    };
    EXPECT_TRUE(async::spawn(t(at("t"))).wait());
    EXPECT_EQ(io::read_text(at("t")).value(), "from a task");
    EXPECT_EQ(io::read_file(at("t.bin")).value().size(), 2u);
    EXPECT_EQ(entries(), 2u);
}

TEST_F(IoWriteAtomic_Tests, TheOptionsWithoutAtomic) {
    ASSERT_TRUE(io::write_file(at("plain"), "x", io::write_options{}));
    EXPECT_EQ(io::read_text(at("plain")).value(), "x");
    io::write_options o;
    EXPECT_EQ(o.mode, io::permissions(0666));
    EXPECT_FALSE(o.atomic);
}

#endif
