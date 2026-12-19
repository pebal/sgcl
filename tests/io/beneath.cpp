//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// io/detail/beneath.h (DESIGN 540, P2): names from outside opened and made
// under a directory's descriptor with no link followed below it, the
// resolution of a link's target against the links on disk, the mode
// without set-id bits. The archives' extraction (compress) is their user;
// the cases here are the helpers' own edges.
#include <tests/types.h>
#include <tests/common/temp_dir.h>

#include <sgcl/io/detail/beneath.h>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {
    namespace io = sgcl::io;
    namespace fs = std::filesystem;
    using io::detail::UniqueFd;

    struct Root {
        std::string dir;
        UniqueFd fd;

        Root() {
            static std::atomic<int> n{0};
            dir = (sgcl_test::temp_root() / ("sgcl_beneath_" + std::to_string(::getpid()) + "_" + std::to_string(n++))).string();
            fs::remove_all(dir);
            fs::create_directories(dir + "/root/sub");
            dir = fs::canonical(dir).string();
            fd = UniqueFd(::open((dir + "/root").c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
            EXPECT_TRUE(fd);
        }

        ~Root() {
            std::error_code ec;
            fs::remove_all(dir, ec);
        }

        std::string operator/(const std::string& name) const {
            return dir + "/root/" + name;
        }
    };

    std::vector<std::string> parts_of(std::string_view rel, bool& ok) {
        std::vector<std::string_view> parts;
        ok = io::detail::beneath_parts(rel, parts);
        return std::vector<std::string>(parts.begin(), parts.end());
    }

    int open_errno(int fd) {
        const int e = errno;
        if (fd >= 0) {
            ::close(fd);
            return 0;
        }
        return e;
    }

    // The directory at a local name under root (open_parts_beneath of its parts)
    int open_dir(int root, std::string_view rel, bool make = false, mode_t mode = 0777) {
        std::vector<std::string_view> parts;
        EXPECT_TRUE(io::detail::beneath_parts(rel, parts)) << rel;
        return io::detail::open_parts_beneath(root, parts, parts.size(), make, mode);
    }

    bool same_directory(int a, int b) {
        struct ::stat x, y;
        return ::fstat(a, &x) == 0 && ::fstat(b, &y) == 0 && x.st_dev == y.st_dev && x.st_ino == y.st_ino;
    }
}

TEST(IoBeneath_Tests, Parts) {
    bool ok = false;
    EXPECT_EQ(parts_of("a/b/c", ok), (std::vector<std::string>{"a", "b", "c"}));
    EXPECT_TRUE(ok);
    EXPECT_EQ(parts_of("a//./b/", ok), (std::vector<std::string>{"a", "b"}));
    EXPECT_TRUE(ok);
    EXPECT_EQ(parts_of("a/../b", ok), (std::vector<std::string>{"b"}));
    EXPECT_TRUE(ok);
    EXPECT_TRUE(parts_of("", ok).empty());
    EXPECT_TRUE(ok);
    EXPECT_TRUE(parts_of(".", ok).empty());
    EXPECT_TRUE(ok);
    EXPECT_TRUE(parts_of("a/..", ok).empty());
    EXPECT_TRUE(ok);
    for (const char* bad : {"..", "../x", "a/../..", "/abs", "a\\b", "a/b/../../../c"}) {
        EXPECT_TRUE(parts_of(bad, ok).empty()) << bad;
        EXPECT_FALSE(ok) << bad;
    }
    EXPECT_TRUE(parts_of(std::string_view("a\0b", 3), ok).empty());
    EXPECT_FALSE(ok);
}

TEST(IoBeneath_Tests, OpenPartsRefusesLinks) {
    Root r;
    fs::create_directory_symlink(r / "sub", r / "l");
    fs::create_directory_symlink(r.dir, r / "out");
    std::ofstream(r / "sub/f") << "x";
    // real directories: opened
    EXPECT_EQ(open_errno(open_dir(r.fd.get(), "sub")), 0);
    EXPECT_EQ(open_errno(open_dir(r.fd.get(), "sub/../sub")), 0);
    // a link last, on the way, to outside: ELOOP, and nothing made through one
    EXPECT_EQ(open_errno(open_dir(r.fd.get(), "l")), ELOOP);
    EXPECT_EQ(open_errno(open_dir(r.fd.get(), "out/root/sub")), ELOOP);
    EXPECT_EQ(open_errno(open_dir(r.fd.get(), "l/made", true)), ELOOP);
    EXPECT_FALSE(fs::exists(r / "sub/made"));
    // missing, and a file taken for a directory: the system's codes
    EXPECT_EQ(open_errno(open_dir(r.fd.get(), "none")), ENOENT);
    EXPECT_EQ(open_errno(open_dir(r.fd.get(), "sub/f")), ENOTDIR);
    // no parts: a descriptor of the root of its own
    int fd = open_dir(r.fd.get(), "");
    ASSERT_GE(fd, 0);
    EXPECT_NE(fd, r.fd.get());
    EXPECT_TRUE(same_directory(fd, r.fd.get()));
    ::close(fd);
}

// open_parts_from walks the parts [first, count) from the directory given:
// what open_parts_beneath walks from the root, from a directory on the way
TEST(IoBeneath_Tests, OpenPartsFromAPartOn) {
    Root r;
    fs::create_directories(r / "sub/deeper");
    UniqueFd sub(open_dir(r.fd.get(), "sub"));
    ASSERT_TRUE(sub);
    UniqueFd deeper(open_dir(r.fd.get(), "sub/deeper"));
    ASSERT_TRUE(deeper);
    const std::vector<std::string_view> parts{"sub", "deeper", "made"};
    UniqueFd from(io::detail::open_parts_from(sub.get(), parts, 1, 2, false));
    ASSERT_TRUE(from);
    EXPECT_TRUE(same_directory(from.get(), deeper.get()));
    // first == count: a descriptor of the directory given, of its own
    UniqueFd same(io::detail::open_parts_from(sub.get(), parts, 1, 1, false));
    ASSERT_TRUE(same);
    EXPECT_NE(same.get(), sub.get());
    EXPECT_TRUE(same_directory(same.get(), sub.get()));
    // made from there when missing; the first part never looked at
    UniqueFd made(io::detail::open_parts_from(sub.get(), parts, 1, 3, true));
    EXPECT_TRUE(made);
    EXPECT_TRUE(fs::is_directory(r / "sub/deeper/made"));
    EXPECT_FALSE(fs::exists(r / "sub/sub"));
    EXPECT_NE(::fcntl(sub.get(), F_GETFD), -1) << "the directory given is not closed";
}

TEST(IoBeneath_Tests, OpenPartsMakes) {
    Root r;
    int fd = open_dir(r.fd.get(), "a/b/c", true, 0700);
    EXPECT_EQ(open_errno(fd), 0);
    EXPECT_TRUE(fs::is_directory(r / "a/b/c"));
    // there already: opened again; not made without make
    EXPECT_EQ(open_errno(open_dir(r.fd.get(), "a/b/c", true)), 0);
    EXPECT_EQ(open_errno(open_dir(r.fd.get(), "x/y")), ENOENT);
    EXPECT_FALSE(fs::exists(r / "x"));
    // a link on the way is not made through
    fs::create_directory_symlink(r.dir, r / "up");
    EXPECT_EQ(open_errno(open_dir(r.fd.get(), "up/planted", true)), ELOOP);
    EXPECT_FALSE(fs::exists(r.dir + "/planted"));
    // a file where a directory is wanted
    std::ofstream(r / "file") << "x";
    EXPECT_EQ(open_errno(open_dir(r.fd.get(), "file/d", true)), ENOTDIR);
}

TEST(IoBeneath_Tests, LinkResolvesBeneath) {
    Root r;
    const int root = r.fd.get();
    // text only: no link on disk
    EXPECT_TRUE(io::detail::link_resolves_beneath(root, "", "sub"));
    EXPECT_TRUE(io::detail::link_resolves_beneath(root, "sub", ".."));
    EXPECT_TRUE(io::detail::link_resolves_beneath(root, "sub", "../sub/x"));
    EXPECT_FALSE(io::detail::link_resolves_beneath(root, "", ".."));
    EXPECT_FALSE(io::detail::link_resolves_beneath(root, "sub", "../.."));
    EXPECT_FALSE(io::detail::link_resolves_beneath(root, "", "/etc"));
    EXPECT_FALSE(io::detail::link_resolves_beneath(root, "", ""));
    EXPECT_FALSE(io::detail::link_resolves_beneath(root, "../x", "a"));
    // missing parts: the rest as text, and no ".." in it (a link made there later would decide where it goes)
    EXPECT_TRUE(io::detail::link_resolves_beneath(root, "", "none/x/y"));
    EXPECT_TRUE(io::detail::link_resolves_beneath(root, "sub", "none"));
    EXPECT_FALSE(io::detail::link_resolves_beneath(root, "", "none/../x"));
    EXPECT_FALSE(io::detail::link_resolves_beneath(root, "", "none/../../x"));
    // a file taken for a directory: the same (it may be replaced by a link)
    std::ofstream(r / "sub/file") << "x";
    EXPECT_TRUE(io::detail::link_resolves_beneath(root, "", "sub/file"));
    EXPECT_FALSE(io::detail::link_resolves_beneath(root, "", "sub/file/../x"));
    EXPECT_TRUE(io::detail::link_resolves_beneath(root, "", "sub/file/x"));
    // the links on disk followed: a -> "." makes a/.. the root's parent
    fs::create_directory_symlink(".", r / "a");
    EXPECT_FALSE(io::detail::link_resolves_beneath(root, "", "a/.."));
    EXPECT_FALSE(io::detail::link_resolves_beneath(root, "sub", "../a/.."));
    EXPECT_TRUE(io::detail::link_resolves_beneath(root, "", "a/a/sub"));
    EXPECT_TRUE(io::detail::link_resolves_beneath(root, "", "a"));
    fs::create_directory_symlink("..", r / "sub/up");
    EXPECT_TRUE(io::detail::link_resolves_beneath(root, "", "sub/up/sub"));
    EXPECT_FALSE(io::detail::link_resolves_beneath(root, "", "sub/up/.."));
    // a link to an absolute path, a loop
    fs::create_directory_symlink("/tmp", r / "abs");
    EXPECT_FALSE(io::detail::link_resolves_beneath(root, "", "abs"));
    fs::create_symlink("l2", r / "l1");
    fs::create_symlink("l1", r / "l2");
    EXPECT_FALSE(io::detail::link_resolves_beneath(root, "", "l1"));
}

// From a directory's descriptor and its depth under the root: a ".." is the
// directory's own "..", at most depth of them
TEST(IoBeneath_Tests, LinkResolvesBeneathAt) {
    Root r;
    fs::create_directories(r / "sub/deeper");
    UniqueFd sub(open_dir(r.fd.get(), "sub"));
    ASSERT_TRUE(sub);
    EXPECT_TRUE(io::detail::link_resolves_beneath_at(sub.get(), 1, ".."));
    EXPECT_TRUE(io::detail::link_resolves_beneath_at(sub.get(), 1, "../sub/deeper/../.."));
    EXPECT_FALSE(io::detail::link_resolves_beneath_at(sub.get(), 1, "../.."));
    EXPECT_FALSE(io::detail::link_resolves_beneath_at(sub.get(), 1, ""));
    EXPECT_FALSE(io::detail::link_resolves_beneath_at(sub.get(), 1, "/etc"));
    // the depth says where the root is: sub taken for the root, its ".." is out
    EXPECT_FALSE(io::detail::link_resolves_beneath_at(sub.get(), 0, ".."));
    EXPECT_TRUE(io::detail::link_resolves_beneath_at(sub.get(), 0, "deeper/.."));
    // a link on disk: deeper/a -> "../.." is the root from sub/deeper; one ".." more is out
    fs::create_directory_symlink("../..", r / "sub/deeper/a");
    EXPECT_TRUE(io::detail::link_resolves_beneath_at(sub.get(), 1, "deeper/a/sub"));
    EXPECT_FALSE(io::detail::link_resolves_beneath_at(sub.get(), 1, "deeper/a/.."));
    EXPECT_NE(::fcntl(sub.get(), F_GETFD), -1) << "the directory given is not closed";
}

// A target that goes n directories down and n up costs a few lookups a part:
// each ".." the directory's own, where it reopened the directory from the
// root by name before (n²/2 openat, a CPU DoS with a tar's long targets).
// Time alone is not linear in a deep tree even for a linear walk: the
// kernel's own cost of a lookup grows with the directory's depth (macOS's,
// measured: 3.7 µs at 512 levels, 18 µs at 2048). So the walk is timed
// against a plain descent to the same depth (open_parts_beneath: lookups of
// the same kind at the same depths), and that ratio must not grow with the
// depth: about 1 for the walk, 4 when n grows 4 times for the old one.
TEST(IoBeneath_Tests, LinkResolvesBeneathIsLinearInTheTarget) {
    Root r;
    constexpr size_t Small = 128;
    constexpr size_t Deep = 4 * Small;
    const std::vector<std::string_view> parts(Deep, "a");
    UniqueFd deepest(io::detail::open_parts_beneath(r.fd.get(), parts, parts.size(), true));
    ASSERT_TRUE(deepest);
    auto down_and_up = [](size_t n) {
        std::string target;
        for (size_t i = 0; i < n; ++i) {
            target += "a/";
        }
        for (size_t i = 0; i < n; ++i) {
            target += "../";
        }
        return target + "x";
    };
    EXPECT_TRUE(io::detail::link_resolves_beneath(r.fd.get(), "", down_and_up(100)));
    EXPECT_FALSE(io::detail::link_resolves_beneath(r.fd.get(), "", "../" + down_and_up(100)));
    EXPECT_FALSE(io::detail::link_resolves_beneath(r.fd.get(), "", "a/" + down_and_up(100).substr(0, 500) + "../../x"));
    // the least of 5 times: the noise of a shared machine only adds
    auto least = [](auto&& f) {
        double t = 1e300;
        for (int i = 0; i < 5; ++i) {
            const auto start = std::chrono::steady_clock::now();
            f();
            t = std::min(t, std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
        }
        return std::max(t, 1e-6);
    };
    auto ratio_at = [&](size_t n) {
        const std::string target = down_and_up(n);
        bool resolved = false;
        const double walk = least([&] { resolved = io::detail::link_resolves_beneath(r.fd.get(), "", target); });
        EXPECT_TRUE(resolved) << n;
        const double descent = least([&] { UniqueFd d(io::detail::open_parts_beneath(r.fd.get(), parts, n, false)); EXPECT_TRUE(d); });
        return walk / descent;
    };
    double growth = 1e300;
    for (int attempt = 0; attempt < 3 && growth > 2; ++attempt) {   // one good measurement passes: a burst of load fails none
        growth = std::min(growth, ratio_at(Deep) / ratio_at(Small));
    }
    EXPECT_LE(growth, 2) << "the walk against a descent grew " << growth << " times from depth " << Small << " to " << Deep;
    // the tree removed from its deepest directory up: each ".." from the one below
    int fd = deepest.release();
    for (size_t i = 0; i < Deep; ++i) {
        const int up = ::openat(fd, "..", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        ::close(fd);
        ASSERT_GE(up, 0);
        EXPECT_EQ(::unlinkat(up, "a", AT_REMOVEDIR), 0);
        fd = up;
    }
    ::close(fd);
}

TEST(IoBeneath_Tests, SafeMode) {
    EXPECT_EQ(io::detail::safe_mode(06755, false), 0755u);
    EXPECT_EQ(io::detail::safe_mode(07777, false), 0777u);
    EXPECT_EQ(io::detail::safe_mode(07755, true), 01755u);
    EXPECT_EQ(io::detail::safe_mode(02755, true), 0755u);
    EXPECT_EQ(io::detail::safe_mode(0644, false), 0644u);
    EXPECT_EQ(io::detail::safe_mode(0, false), 0u);
    EXPECT_EQ(io::detail::safe_mode(06755, false, true), 06755u);
    EXPECT_EQ(io::detail::safe_mode(0170755, false, true), 0755u);   // the type bits never
    EXPECT_EQ(io::detail::safe_mode(0170755, true), 0755u);
}

TEST(IoBeneath_Tests, TheDescriptorOwned) {
    int fds[2];
    ASSERT_EQ(::pipe(fds), 0);
    {
        UniqueFd a(fds[0]);
        UniqueFd b(std::move(a));
        EXPECT_FALSE(a);
        EXPECT_EQ(b.get(), fds[0]);
        UniqueFd c;
        c = std::move(b);
        EXPECT_EQ(c.get(), fds[0]);
        UniqueFd d(fds[1]);
        EXPECT_EQ(d.release(), fds[1]);
        EXPECT_FALSE(d);
    }
    EXPECT_NE(::fcntl(fds[1], F_GETFD), -1) << "released: not closed";
    ::close(fds[1]);   // (fds[0] closed with its owner: its number may be another thread's by now, not looked at)
    // errno kept across the close of a reset
    UniqueFd e(::open("/dev/null", O_RDONLY | O_CLOEXEC));
    ASSERT_TRUE(e);
    errno = ENOSPC;
    e.reset();
    EXPECT_EQ(errno, ENOSPC);
}

// A deep tree, its whole path past PATH_MAX: each part is looked up in the
// descriptor of its directory, so a link deep in it is still found
TEST(IoBeneath_Tests, LinkResolvesBeneathPastPathMax) {
    Root r;
#if defined(__APPLE__)
    const int depth = 6;
#else
    const int depth = 22;
#endif
    std::vector<std::string> names;
    for (int i = 0; i < depth; ++i) {
        names.push_back(std::string(200, char('a' + i)));
    }
    std::vector<std::string_view> views(names.begin(), names.end());
    UniqueFd deepest(io::detail::open_parts_beneath(r.fd.get(), views, views.size(), true));
    ASSERT_TRUE(deepest);
    ASSERT_EQ(::symlinkat(".", deepest.get(), "a"), 0);
    std::string deep;
    for (const auto& n : names) {
        deep += n + "/";
    }
    std::string target = deep + "a/";
    for (int i = 0; i <= depth; ++i) {
        target += "../";
    }
    EXPECT_FALSE(io::detail::link_resolves_beneath(r.fd.get(), "", target + "x"));
    // one ".." fewer: the root itself
    EXPECT_TRUE(io::detail::link_resolves_beneath(r.fd.get(), "", deep + "a/" + target.substr(deep.size() + 5)));
    // from the deepest directory, the link's own directory past PATH_MAX too
    EXPECT_TRUE(io::detail::link_resolves_beneath(r.fd.get(), deep, "a/x"));
    // the tree removed part by part (its path is past PATH_MAX): from the deepest up
    ASSERT_EQ(::unlinkat(deepest.get(), "a", 0), 0);
    for (int i = depth - 1; i >= 0; --i) {
        UniqueFd parent(io::detail::open_parts_beneath(r.fd.get(), views, size_t(i), false));
        ASSERT_TRUE(parent);
        EXPECT_EQ(::unlinkat(parent.get(), names[size_t(i)].c_str(), AT_REMOVEDIR), 0);
    }
}

// A directory one may search but not list (0311) is walked
TEST(IoBeneath_Tests, SearchOnlyDirectory) {
    Root r;
    fs::create_directories(r / "locked");
    std::ofstream(r / "locked/f") << "x";
    fs::permissions(r / "locked", fs::perms(0311));
    UniqueFd dir(open_dir(r.fd.get(), "locked"));
    const int fd = dir ? ::openat(dir.get(), "f", O_RDONLY | O_NOFOLLOW | O_CLOEXEC) : -1;
    const int e = errno;
    fs::permissions(r / "locked", fs::perms(0755));
    EXPECT_GE(fd, 0) << std::strerror(e);
    if (fd >= 0) {
        ::close(fd);
    }
}
