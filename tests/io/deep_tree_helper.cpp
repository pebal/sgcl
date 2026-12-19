//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// deep_tree::deepest (tests/common/deep_tree.h), on which the walks' tests
// past PATH_MAX build: the deepest level it names is one open() takes and
// the next one open() refuses with ENAMETOOLONG, the kernel itself the
// oracle. Roots reached through a link that lengthens them by an even and
// an odd count, and roots as they are of both lengths: the computed depth
// of before was one level short on macOS for a root through a link of one
// parity (its $TMPDIR is under /var, a link to /private/var), and every
// test past PATH_MAX then failed (2026-10-16).
#if !defined(_WIN32)

#include <tests/types.h>
#include <tests/common/deep_tree.h>
#include <tests/common/temp_dir.h>

#include <cerrno>
#include <filesystem>
#include <string>
#include <fcntl.h>
#include <unistd.h>

namespace {
    namespace fs = std::filesystem;

    // errno of open() on the directory `levels` deep, 0 when it opens
    int open_error(const std::string& root, size_t levels) {
        const std::string path = deep_tree::chain_path(root, levels, "d");
        const int fd = ::open(path.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (fd < 0) {
            return errno;
        }
        ::close(fd);
        return 0;
    }

    // deepest() of root against open(): the level it names opens, the next
    // one is too long
    void check_boundary(const std::string& root) {
        const size_t levels = deep_tree::deepest(root, "d");
        ASSERT_GT(levels, 100u) << root;
        ASSERT_TRUE(deep_tree::make_chain(root, levels + 2, "d"));
        EXPECT_EQ(open_error(root, levels), 0) << root << " at " << levels;
        EXPECT_EQ(open_error(root, levels + 1), ENAMETOOLONG) << root << " at " << levels + 1;
        EXPECT_TRUE(deep_tree::remove_chain(root, levels + 2, "d")) << root;
    }
}

TEST(DeepTree_Tests, DeepestThroughALinkOfEitherParity) {
    sgcl_test::TempDir dir("deep-link");
    for (const char* target : {"realdir", "realdir2"}) {   // targets one byte apart: either parity of the lengthening
        const fs::path real = dir / target;
        fs::create_directory(real);
        const fs::path link = dir / "l";
        fs::create_directory_symlink(real, link);           // absolute: the kernel restarts from it
        check_boundary(link.string());
        fs::remove(link);
        if (HasFatalFailure()) {
            return;
        }
    }
}

TEST(DeepTree_Tests, DeepestOfARootAsItIs) {
    sgcl_test::TempDir dir("deep-real");
    for (const char* name : {"a", "ab"}) {   // both parities of the root's length
        std::error_code ec;
        const fs::path root = fs::canonical(dir.path(), ec) / name;
        ASSERT_FALSE(ec);
        fs::create_directory(root);
        check_boundary(root.string());
        if (HasFatalFailure()) {
            return;
        }
    }
}

#endif
