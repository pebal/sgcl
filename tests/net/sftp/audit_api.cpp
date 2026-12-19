//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// What the audit's repairs of net::sftp added (DESIGN 540, P8), at its
// boundaries: server_options::keep_special_bits and allow_chown (their
// defaults, each on), the handles' numbers wrapping past INT_MAX on the disk
// and in memory, and no descriptor of a walk kept past its call (DESIGN 625:
// the tree is an io::fs, each call opens its directory without following a
// link and closes it).
#include <tests/net/sftp/audit_helpers.h>
#include <src/io/detail/dir_walk.h>

#include <climits>
#include <fstream>
#include <sstream>

using namespace sgcl;
using namespace sgcl_sftp_audit;
namespace d = sgcl::net::sftp::detail;

namespace {
    std::string file_text(const fsys::path& p) {
        std::ifstream f(p);
        std::stringstream text;
        text << f.rdbuf();
        return text.str();
    }
}

TEST(SftpAuditApi, TheOptionsDefaults) {
    net::sftp::server_options o;
    EXPECT_FALSE(o.allow_chown);
    EXPECT_FALSE(o.keep_special_bits);
}

TEST(SftpAuditApi, KeepSpecialBits) {
    auto root = temp_root("keep_special");
    std::ofstream(root / "g") << "x";
    net::sftp::server_options o;
    o.keep_special_bits = true;
    DiskSession s(root, o);
    EXPECT_EQ(s.status(d::FxpSetstat, with_attrs("g", mode(04755))), uint32_t(d::FxOk));
    EXPECT_EQ(mode_of(root / "g"), 04755u);
    fsys::create_directories(root / "dd");
    EXPECT_EQ(s.status(d::FxpSetstat, with_attrs("dd", mode(01755))), uint32_t(d::FxOk));   // a file's sticky bit is root's alone (macOS)
    EXPECT_EQ(mode_of(root / "dd"), 01755u);
    // the type bits a client sends are never more than the mode's
    EXPECT_EQ(s.status(d::FxpSetstat, with_attrs("g", mode(S_IFDIR | 0600))), uint32_t(d::FxOk));
    EXPECT_EQ(mode_of(root / "g"), 0600u);
    EXPECT_TRUE(fsys::is_regular_file(root / "g"));
    // chown still refused (but to the owner it has): the options are apart
    EXPECT_EQ(s.status(d::FxpSetstat, with_attrs("g", owner(0, 0))), uint32_t(::getuid() == 0 ? d::FxOk : d::FxPermissionDenied));
    fsys::remove_all(root);
}

TEST(SftpAuditApi, AllowChown) {
    auto root = temp_root("allow_chown");
    std::ofstream(root / "g") << "x";
    net::sftp::server_options o;
    o.allow_chown = true;
    DiskSession s(root, o);
    EXPECT_EQ(s.status(d::FxpSetstat, with_attrs("g", owner(::getuid(), ::getgid()))), uint32_t(d::FxOk));
    auto h = s.open("g", d::FxfRead);
    ASSERT_FALSE(h.empty());
    EXPECT_EQ(s.status(d::FxpFsetstat, with_attrs(h, owner(::getuid(), ::getgid()))), uint32_t(d::FxOk));
    // to root: the system refuses it (the test does not run as root)
    if (::getuid() != 0) {
        EXPECT_EQ(s.status(d::FxpSetstat, with_attrs("g", owner(0, 0))), uint32_t(d::FxPermissionDenied));
    }
    // the modes still masked
    EXPECT_EQ(s.status(d::FxpSetstat, with_attrs("g", mode(04755))), uint32_t(d::FxOk));
    EXPECT_EQ(mode_of(root / "g"), 0755u);
    fsys::remove_all(root);
}

// The handles' numbers: from INT_MAX on to 1 again, a number in use passed
// over; next_handle of zero or below is 1
TEST(SftpAuditApi, HandleNumbersWrapOnTheDisk) {
    auto root = temp_root("handles");
    for (const char* name : {"f1", "f2", "f3", "f4"}) {
        std::ofstream(root / name) << name;
    }
    sftp_test::DiskTree disk(root.string());
    d::Tree fs(disk.fs);
    fs.next_handle(INT_MAX);
    int h1 = 0, h2 = 0, h3 = 0, h4 = 0;
    ASSERT_EQ(fs.open("f1", d::FxfRead, 0, h1), 0);
    EXPECT_EQ(h1, INT_MAX);
    ASSERT_EQ(fs.open("f2", d::FxfRead, 0, h2), 0);
    EXPECT_EQ(h2, 1);
    fs.next_handle(1);   // 1 is in use
    ASSERT_EQ(fs.open("f3", d::FxfRead, 0, h3), 0);
    EXPECT_EQ(h3, 2);
    fs.next_handle(0);
    ASSERT_EQ(fs.open("f4", d::FxfRead, 0, h4), 0);
    EXPECT_EQ(h4, 3);   // from 1: 1 and 2 in use
    // each handle reads its own file
    uint8_t buf[8];
    size_t got = 0;
    ASSERT_EQ(fs.read(h1, 0, buf, sizeof buf, got), 0);
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(buf), got), "f1");
    ASSERT_EQ(fs.read(h2, 0, buf, sizeof buf, got), 0);
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(buf), got), "f2");
    for (int h : {h1, h2, h3, h4}) {
        fs.close(h);
    }
    fsys::remove_all(root);
}

TEST(SftpAuditApi, HandleNumbersWrapInMemory) {
    d::Tree fs(sftp_test::memory_tree());
    fs.next_handle(INT_MAX);
    int h1 = 0, h2 = 0, h3 = 0;
    ASSERT_EQ(fs.open("f1", d::FxfWrite | d::FxfCreat, 0644, h1), 0);
    EXPECT_EQ(h1, INT_MAX);
    ASSERT_EQ(fs.open("f2", d::FxfWrite | d::FxfCreat, 0644, h2), 0);
    EXPECT_EQ(h2, 1);
    fs.next_handle(-5);
    ASSERT_EQ(fs.open("f3", d::FxfWrite | d::FxfCreat, 0644, h3), 0);
    EXPECT_EQ(h3, 2);
    for (int h : {h1, h2, h3}) {
        fs.close(h);
    }
}

// Renames and hard links whose two paths lie in different directories,
// through the server (its walks kept during each request): the first path's
// directory stays open while the second is found, so each file lands where
// asked and no descriptor is left
TEST(SftpAuditApi, TwoPathRequestsWithTheWalksKept) {
    auto root = temp_root("two_paths");
    fsys::create_directories(root / "d1");
    fsys::create_directories(root / "d2");
    fsys::create_directories(root / "a" / "b");
    std::ofstream(root / "d1" / "f") << "f";
    std::ofstream(root / "d2" / "f") << "other";
    std::ofstream(root / "a" / "x") << "x";
    std::ofstream(root / "a" / "b" / "z") << "z";
    std::ofstream(root / "d1" / "h") << "h";
    DiskSession s(root);
    const int before = open_descriptors();
    // between siblings
    EXPECT_EQ(s.status(d::FxpRename, two("d1/f", "d2/g")), uint32_t(d::FxOk));
    EXPECT_FALSE(fsys::exists(root / "d1" / "f"));
    EXPECT_EQ(file_text(root / "d2" / "g"), "f");
    EXPECT_EQ(file_text(root / "d2" / "f"), "other");   // the sibling's file of the same name untouched
    // into a directory below, and up out of it
    EXPECT_EQ(s.status(d::FxpRename, two("a/x", "a/b/y")), uint32_t(d::FxOk));
    EXPECT_EQ(file_text(root / "a" / "b" / "y"), "x");
    EXPECT_EQ(s.status(d::FxpRename, two("a/b/z", "a/w")), uint32_t(d::FxOk));
    EXPECT_EQ(file_text(root / "a" / "w"), "z");
    // posix-rename and hardlink@openssh.com between siblings
    d::Bytes posix;
    d::Writer pw(posix);
    pw.string("posix-rename@openssh.com").string("d2/g").string("d1/g");
    EXPECT_EQ(s.status(d::FxpExtended, posix), uint32_t(d::FxOk));
    EXPECT_EQ(file_text(root / "d1" / "g"), "f");
    d::Bytes hard;
    d::Writer hw(hard);
    hw.string("hardlink@openssh.com").string("d1/h").string("d2/h");
    EXPECT_EQ(s.status(d::FxpExtended, hard), uint32_t(d::FxOk));
    EXPECT_EQ(file_text(root / "d2" / "h"), "h");
    EXPECT_TRUE(fsys::equivalent(root / "d1" / "h", root / "d2" / "h"));
    EXPECT_EQ(open_descriptors(), before);
    fsys::remove_all(root);
}

// Symlinks lengthen what is left to resolve: past FsMaxResolved bytes
// (PATH_MAX less its NUL) the resolver stops
// (ENAMETOOLONG) rather than walk without bound, before the 40 links' limit
TEST(SftpAuditApi, TheResolvedPathIsBounded) {
    d::Tree fs(sftp_test::memory_tree());
    ASSERT_EQ(fs.mkdir("y", 0755), 0);
    std::string target = "l";
    while (target.size() < 1000) {
        target += "/y/..";
    }
    ASSERT_EQ(fs.symlink(target, "l"), 0);   // each expansion leaves 1 KB more to resolve
    std::string rel;
    EXPECT_EQ(d::resolve(fs, "l", "/", true, rel), ENAMETOOLONG);
    // a link that resolves within the bound
    ASSERT_EQ(fs.symlink("y/../y", "short"), 0);
    EXPECT_EQ(d::resolve(fs, "short", "/", true, rel), 0);
    EXPECT_EQ(rel, "y");
    // a loop of short links still ends at the links' limit
    ASSERT_EQ(fs.symlink("loop", "loop"), 0);
    EXPECT_EQ(d::resolve(fs, "loop", "/", true, rel), ELOOP);
}

// No call keeps a descriptor past its end (DESIGN 625: the tree's walks
// held during a request are gone with DiskFs): every call starts from the
// root, so a directory swapped for a symlink between two calls is refused
// as before, deep paths at the names' bound included (one past it:
// ENAMETOOLONG, review c1-g1 R2)
TEST(SftpAuditApi, NoDescriptorKeptBetweenCalls) {
    auto root = temp_root("held");
    const auto outside = temp_root("held_outside");
    ASSERT_TRUE(make_chain(root, 600));   // a path past macOS's PATH_MAX (1024)
    fsys::create_directories(root / "d");
    std::ofstream(root / "d" / "x") << "inside";
    std::ofstream(outside / "x") << "secret";
    sftp_test::DiskTree disk(root.string());
    d::Tree fs(disk.fs);
    const int before = open_descriptors();
    d::Attrs a;
    const size_t deepest = (io::detail::FsMaxResolved + 1) / 2;   // "a/.../a": FsMaxResolved bytes
    EXPECT_EQ(fs.lstat(chain_path(600), a), ENAMETOOLONG);
    EXPECT_EQ(open_descriptors(), before);
    EXPECT_EQ(fs.lstat(chain_path(deepest), a), 0);
    EXPECT_EQ(open_descriptors(), before);
    EXPECT_EQ(fs.lstat(chain_path(deepest - 1), a), 0);
    EXPECT_EQ(fs.lstat(chain_path(300), a), 0);
    EXPECT_EQ(fs.lstat("d/x", a), 0);
    EXPECT_EQ(open_descriptors(), before);
    // the directory swapped for a symlink out of the root between calls
    fsys::remove_all(root / "d");
    fsys::create_directory_symlink(outside, root / "d");
    EXPECT_NE(fs.lstat("d/x", a), 0);
    int h = 0;
    EXPECT_NE(fs.open("d/x", d::FxfRead, 0, h), 0);
    EXPECT_EQ(open_descriptors(), before);
    remove_chain(root);
    fsys::remove_all(root);
    fsys::remove_all(outside);
}

// Requests a hundred directories deep, side by side with shallow ones (a
// rename from deep to the top): right, and no descriptor left open after
// them
TEST(SftpAuditApi, DeepRequestsAreRightAndLeaveNoDescriptor) {
    auto root = temp_root("deep_ops");
    ASSERT_TRUE(make_chain(root, 100));
    const std::string deep = chain_path(100);
    const fsys::path deep_dir = root / deep;
    DiskSession s(root);
    const int before = open_descriptors();
    EXPECT_EQ(s.status(d::FxpMkdir, with_attrs(deep + "/x", d::Attrs{})), uint32_t(d::FxOk));
    EXPECT_TRUE(fsys::is_directory(deep_dir / "x"));
    auto h = s.open(deep + "/x/f", d::FxfWrite | d::FxfCreat);
    ASSERT_FALSE(h.empty());
    d::Bytes wr;
    d::Writer w(wr);
    w.string(h).u64(0).string("deep");
    EXPECT_EQ(s.status(d::FxpWrite, wr), uint32_t(d::FxOk));
    EXPECT_EQ(s.status(d::FxpClose, str(h)), uint32_t(d::FxOk));
    EXPECT_EQ(fsys::file_size(deep_dir / "x" / "f"), 4u);
    EXPECT_EQ(s.call(d::FxpStat, str(deep + "/x/f"))[0], d::FxpAttrs);
    EXPECT_EQ(s.call(d::FxpLstat, str("a"))[0], d::FxpAttrs);   // shallow after deep
    EXPECT_EQ(s.status(d::FxpRename, two(deep + "/x/f", "top")), uint32_t(d::FxOk));
    EXPECT_TRUE(fsys::exists(root / "top"));
    EXPECT_FALSE(fsys::exists(deep_dir / "x" / "f"));
    EXPECT_EQ(s.status(d::FxpRename, two("top", deep + "/x/back")), uint32_t(d::FxOk));
    EXPECT_TRUE(fsys::exists(deep_dir / "x" / "back"));
    // a sibling of a deep directory, then its own child: each found where it is
    EXPECT_EQ(s.status(d::FxpMkdir, with_attrs(chain_path(50) + "/y", d::Attrs{})), uint32_t(d::FxOk));
    EXPECT_EQ(s.status(d::FxpMkdir, with_attrs(chain_path(50) + "/y/z", d::Attrs{})), uint32_t(d::FxOk));
    EXPECT_TRUE(fsys::is_directory(root / chain_path(50) / "y" / "z"));
    EXPECT_EQ(s.call(d::FxpStat, str(chain_path(50) + "/y/z"))[0], d::FxpAttrs);
    EXPECT_EQ(s.status(d::FxpStat, str(chain_path(50) + "/y/none")), uint32_t(d::FxNoSuchFile));
    EXPECT_EQ(s.status(d::FxpRemove, str(deep + "/x/back")), uint32_t(d::FxOk));
    EXPECT_EQ(s.status(d::FxpRmdir, str(deep + "/x")), uint32_t(d::FxOk));
    EXPECT_FALSE(fsys::exists(deep_dir / "x"));
    EXPECT_EQ(open_descriptors(), before);
    fsys::remove_all(root);
}
