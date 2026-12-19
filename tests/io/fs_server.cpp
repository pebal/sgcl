//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// io::fs for file servers (DESIGN 625): resolve (the chroot rule), lstat,
// read_link, symlink, link, open_file and fs_file, set_info, rename without
// replacing, space, mkdir with permissions, memory_fs's limits, mapped_fs —
// each at its boundaries (DESIGN 408), on dir_fs and memory_fs where both
// have it, and the fallbacks of sub, overlay and embedded_fs. The expected
// values are POSIX's (open(2), link(2), rename(2), symlink(7)'s resolution)
// and the chroot rule of the sketch (1c-g1-fs.md §1).
#if !defined(_WIN32)

#include <tests/types.h>
#include <tests/common/temp_dir.h>
#include <tests/common/memory_meter.h>
#include <src/io/detail/dir_walk.h>
#include <src/io/detail/fs_server.h>
#include <sgcl/core/collector.h>
#include <sgcl/core/detail/os.h>

#include <cerrno>
#include <filesystem>
#include <fcntl.h>
#include <fstream>
#include <stdexcept>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

namespace {
    namespace io = sgcl::io;
    namespace async = sgcl::async;
    using sgcl::string;
    using sgcl::vector;
    using sgcl::byte;
    using sgcl::slice;
    using sgcl::decision;

    // A call's errno value, 0 when it succeeded
    template<class T>
    int code(const sgcl::expected<T, io::error>& r) {
        if (r) {
            return 0;
        }
        const auto c = r.error().code();
        if (c == io::make_error_code(io::errc::invalid_path)) {
            return -1;
        }
        if (c == io::make_error_code(io::errc::insecure_path)) {
            return -2;
        }
        return c.value();
    }

    std::string resolved(const io::fs& f, std::string_view p, bool follow = true) {
        auto r = f.resolve(string(p), follow);
        return r ? std::string(r->as_string_view()) : "errno " + std::to_string(code(r));
    }

    span<const byte> bytes(std::string_view s) {
        return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
    }

    std::string read_all(const io::fs_file& f) {
        std::string out;
        char buf[256];
        for (uint64_t at = 0;;) {
            auto r = f.read_at(span<byte>(reinterpret_cast<byte*>(buf), sizeof buf), at);
            if (!r || *r == 0) {
                return out;
            }
            out.append(buf, *r);
            at += *r;
        }
    }

    // A tree with links of every kind, made in f (memory or disk):
    //   home/ann/file, top, etc/ (empty), home/ann/abs -> /home,
    //   home/ann/up -> ../../.., home/ann/loop1 <-> loop2,
    //   home/ann/dangling -> /nothing/here, home/ann/out -> /etc
    void links_tree(const io::fs& f) {
        ASSERT_TRUE(f.mkdir_all("home/ann"));
        ASSERT_TRUE(f.write_file("home/ann/file", "x"));
        ASSERT_TRUE(f.write_file("top", "t"));
        ASSERT_TRUE(f.mkdir("etc"));
        ASSERT_TRUE(f.symlink("/home", "home/ann/abs"));
        ASSERT_TRUE(f.symlink("../../..", "home/ann/up"));
        ASSERT_TRUE(f.symlink("loop2", "home/ann/loop1"));
        ASSERT_TRUE(f.symlink("loop1", "home/ann/loop2"));
        ASSERT_TRUE(f.symlink("/nothing/here", "home/ann/dangling"));
        ASSERT_TRUE(f.symlink("/etc", "home/ann/out"));
    }

    // resolve's cases, the same on every tree that has links
    void resolve_cases(const io::fs& f) {
        links_tree(f);
        EXPECT_EQ(resolved(f, "/"), ".");
        EXPECT_EQ(resolved(f, ""), ".");
        EXPECT_EQ(resolved(f, "."), ".");
        EXPECT_EQ(resolved(f, ".."), ".");
        EXPECT_EQ(resolved(f, "../../x"), "x");                   // a name to make
        EXPECT_EQ(resolved(f, "//home///ann/./file"), "home/ann/file");
        EXPECT_EQ(resolved(f, "home/ann/abs/ann/file"), "home/ann/file");   // an absolute target from the tree's root
        EXPECT_EQ(resolved(f, "home/ann/up"), ".");               // past the root: stays there
        EXPECT_EQ(resolved(f, "home/ann/up/top"), "top");
        EXPECT_EQ(resolved(f, "home/ann/out"), "etc");             // "/etc" is the tree's
        EXPECT_EQ(resolved(f, "home/ann/loop1"), "errno " + std::to_string(ELOOP));
        EXPECT_EQ(resolved(f, "home/ann/loop1", false), "home/ann/loop1");
        EXPECT_EQ(resolved(f, "home/ann/dangling"), "errno " + std::to_string(ENOENT));   // its directory not there
        EXPECT_EQ(resolved(f, "home/ann/dangling", false), "home/ann/dangling");
        EXPECT_EQ(resolved(f, "nothing/file"), "errno " + std::to_string(ENOENT));
        EXPECT_EQ(resolved(f, "top/below"), "errno " + std::to_string(ENOTDIR));
        // an element before "." is no last one (fuzz fs_resolve: dir_fs's
        // one-call answer took "..c/." for the name "..c" to make)
        EXPECT_EQ(resolved(f, "/..c/."), "errno " + std::to_string(ENOENT));
        EXPECT_EQ(resolved(f, "top/."), "errno " + std::to_string(ENOTDIR));
        EXPECT_EQ(resolved(f, "home/./ann/file"), "home/ann/file");
        EXPECT_EQ(resolved(f, "...x"), "...x");
        EXPECT_EQ(resolved(f, std::string_view("a\0b", 3)), "errno " + std::to_string(EINVAL));
        // a path of FsMaxResolved bytes (PATH_MAX less its NUL) taken, one
        // more not; an element of 255 bytes (NAME_MAX) taken, 256 not
        const size_t limit = io::detail::FsMaxResolved;
        std::string at_limit = "/";
        while (at_limit.size() < limit - 1) {
            at_limit += "./";
        }
        at_limit.resize(limit - 1);
        at_limit.back() = '/';
        at_limit += "x";
        ASSERT_EQ(at_limit.size(), limit);
        EXPECT_EQ(resolved(f, at_limit), "x");
        EXPECT_EQ(resolved(f, at_limit + "y"), "errno " + std::to_string(ENAMETOOLONG));
        EXPECT_EQ(resolved(f, std::string(255, 'n')), std::string(255, 'n'));
        EXPECT_EQ(resolved(f, std::string(256, 'n')), "errno " + std::to_string(ENAMETOOLONG));
        EXPECT_EQ(resolved(f, "top/" + std::string(256, 'n')), "errno " + std::to_string(ENAMETOOLONG));   // before the look at top
        // 40 links followed, the 41st not: a chain c0 -> c1 -> ... -> c40 -> top
        for (int i = 0; i < 41; ++i) {
            ASSERT_TRUE(f.symlink(string(i == 40 ? std::string("top") : "c" + std::to_string(i + 1)), string("c" + std::to_string(i))));
        }
        EXPECT_EQ(resolved(f, "c1"), "top");                       // 40 links
        EXPECT_EQ(resolved(f, "c0"), "errno " + std::to_string(ELOOP));   // 41
        // a link whose expansion lengthens what is left past FsMaxResolved bytes
        std::string longer = "grow";
        while (longer.size() < 900) {   // a target of the disk's: under 1024 bytes (macOS)
            longer += "/etc/..";
        }
        ASSERT_TRUE(f.symlink(string(longer), "grow"));
        EXPECT_EQ(resolved(f, "grow"), "errno " + std::to_string(ENAMETOOLONG));
        // whatever a path resolves to is a valid name inside the tree
        for (std::string_view p : {"..", "/..", "../x", "home/ann/up/home/ann/up/..", "home/ann/abs/../..", "./../home/ann/up/home"}) {
            auto r = f.resolve(string(p));
            if (r) {
                EXPECT_TRUE(io::detail::valid_fs_name(r->as_string_view())) << p;
            }
        }
    }
}

TEST(IoFsServer_Tests, ResolveInMemory) {
    resolve_cases(io::memory_fs());
}

TEST(IoFsServer_Tests, ResolveOnTheDisk) {
    sgcl_test::TempDir dir("sgcl-fs-resolve");
    resolve_cases(io::dir_fs(string(dir.path().string())).value());
}

TEST(IoFsServer_Tests, ResolveThroughSubAndOverlay) {
    io::fs base = io::memory_fs();
    ASSERT_TRUE(base.mkdir_all("part/d"));
    ASSERT_TRUE(base.write_file("outside", "o"));
    ASSERT_TRUE(base.symlink("/d", "part/to_root_d"));
    ASSERT_TRUE(base.symlink("../../outside", "part/up"));
    io::fs part = base.sub("part");
    EXPECT_EQ(resolved(part, "to_root_d"), "d");     // "/" is the part's root
    EXPECT_EQ(resolved(part, "up"), "outside");      // ".." stops at the part's root: a name to make there
    EXPECT_FALSE(part.stat("outside"));
    io::fs over = io::overlay(io::memory_fs(), base);
    EXPECT_EQ(resolved(over, "part/to_root_d"), "d");   // the overlay's root
    // a tree without links: the names' text, each directory looked at
    io::fs empty;
    EXPECT_THROW((void)empty.resolve("x"), std::logic_error);   // an empty value (DESIGN 781)
}

TEST(IoFsServer_Tests, LstatAndReadLink) {
    for (int disk = 0; disk < 2; ++disk) {
        sgcl_test::TempDir dir("sgcl-fs-lstat");
        io::fs f = disk ? io::dir_fs(string(dir.path().string())).value() : io::memory_fs();
        ASSERT_TRUE(f.write_file("file", "abc"));
        ASSERT_TRUE(f.symlink("file", "link"));
        auto l = f.lstat("link");
        ASSERT_TRUE(l) << disk;
        EXPECT_TRUE(l->is_symlink());
        EXPECT_EQ(l->size, 4u);                        // the target's text
        EXPECT_EQ(std::string(l->name.as_string_view()), "link");
        EXPECT_TRUE(f.stat("link").value().is_regular());   // stat follows
        EXPECT_EQ(f.stat("link").value().size, 3u);
        auto root = f.lstat(".");
        ASSERT_TRUE(root);
        EXPECT_TRUE(root->is_directory());
        EXPECT_EQ(std::string(root->name.as_string_view()), ".");
        EXPECT_EQ(code(f.lstat("none")), ENOENT);
        EXPECT_EQ(code(f.lstat("/abs")), -1);           // no valid name
        EXPECT_EQ(std::string(f.read_link("link").value().as_string_view()), "file");
        EXPECT_EQ(code(f.read_link("file")), EINVAL);    // no link
        EXPECT_EQ(code(f.read_link("none")), ENOENT);
        EXPECT_EQ(code(f.read_link("../x")), -1);
    }
}

TEST(IoFsServer_Tests, SymlinkAndLink) {
    for (int disk = 0; disk < 2; ++disk) {
        sgcl_test::TempDir dir("sgcl-fs-links");
        io::fs f = disk ? io::dir_fs(string(dir.path().string())).value() : io::memory_fs();
        ASSERT_TRUE(f.write_file("file", "abc"));
        ASSERT_TRUE(f.mkdir("d"));
        // symlink: the target stored as given
        ASSERT_TRUE(f.symlink("/anything/../at all", "s"));
        EXPECT_EQ(std::string(f.read_link("s").value().as_string_view()), "/anything/../at all");
        EXPECT_EQ(code(f.symlink("x", "s")), EEXIST);
        EXPECT_EQ(code(f.symlink("x", "file")), EEXIST);
        EXPECT_EQ(code(f.symlink("x", ".")), -1);
        EXPECT_EQ(code(f.symlink("", "e")), EINVAL);
        EXPECT_EQ(code(f.symlink("x", "missing/s")), ENOENT);
        // link: a second name of the same file
        ASSERT_TRUE(f.link("file", "hard"));
        EXPECT_EQ(f.stat("file").value().links, 2u) << disk;
        auto w = f.open_file("hard", {.read = true, .write = true});
        ASSERT_TRUE(w);
        ASSERT_TRUE(w->write_at(bytes("XY"), 0));
        ASSERT_TRUE(w->close());
        EXPECT_EQ(std::string(f.read_text("file").value().as_string_view()), "XYc");   // one file
        EXPECT_EQ(code(f.link("d", "d2")), EPERM);           // no directory
        EXPECT_EQ(code(f.link("s", "s2")), EPERM);           // no link
        EXPECT_EQ(code(f.link("file", "hard")), EEXIST);
        EXPECT_EQ(code(f.link("none", "n2")), ENOENT);
        EXPECT_EQ(code(f.link(".", "x")), -1);
        ASSERT_TRUE(f.remove("file"));
        EXPECT_EQ(std::string(f.read_text("hard").value().as_string_view()), "XYc");   // the other name keeps it
        EXPECT_EQ(f.stat("hard").value().links, 1u);
    }
}

// A link to the root written through or opened: the root is a directory,
// never a name made in itself (fuzz: memory_fs made an entry "." there,
// which read_dir then listed as a directory without end)
TEST(IoFsServer_Tests, LinkToTheRootWrittenThrough) {
    for (int disk = 0; disk < 2; ++disk) {
        sgcl_test::TempDir dir("sgcl-fs-rootlink");
        io::fs f = disk ? io::dir_fs(string(dir.path().string())).value() : io::memory_fs();
        ASSERT_TRUE(f.symlink(".", "here"));
        // the disk's write_file refuses a link at the end (insecure_path), the memory's follows it
        EXPECT_EQ(code(f.write_file("here", "x")), disk ? -2 : EISDIR);
        EXPECT_EQ(code(f.open_file("here", {.write = true, .create = true})), EISDIR) << disk;
        if (!disk) {
            ASSERT_TRUE(f.symlink("/", "top"));   // absolute: the tree's own root (outside it on the disk)
            EXPECT_EQ(code(f.write_file("top", "x")), EISDIR);
            EXPECT_EQ(code(f.open_file("top", {.write = true, .create = true})), EISDIR);
        }
        auto entries = f.read_dir(".");
        ASSERT_TRUE(entries);
        for (const auto& e : *entries) {
            EXPECT_NE(std::string(e.name.as_string_view()), ".") << disk;
        }
    }
}

TEST(IoFsServer_Tests, OpenFileModes) {
    for (int disk = 0; disk < 2; ++disk) {
        sgcl_test::TempDir dir("sgcl-fs-open");
        io::fs f = disk ? io::dir_fs(string(dir.path().string())).value() : io::memory_fs();
        ASSERT_TRUE(f.write_file("file", "hello"));
        ASSERT_TRUE(f.mkdir("d"));
        // read, the default
        auto r = f.open_file("file");
        ASSERT_TRUE(r);
        EXPECT_EQ(read_all(*r), "hello");
        EXPECT_EQ(code(r->write_at(bytes("x"), 0)), EBADF) << disk;   // opened to read
        char b[4];
        EXPECT_EQ(r->read_at(span<byte>(reinterpret_cast<byte*>(b), 4), 99).value(), 0u);   // past the end
        EXPECT_EQ(r->stat().value().size, 5u);
        // missing, a directory
        EXPECT_EQ(code(f.open_file("none")), ENOENT);
        EXPECT_EQ(code(f.open_file("d")), EISDIR);
        EXPECT_EQ(code(f.open_file(".")), EISDIR);
        // create, exclusive
        auto c = f.open_file("new", {.read = false, .write = true, .create = true, .exclusive = true});
        ASSERT_TRUE(c);
        ASSERT_TRUE(c->write_at(bytes("abc"), 2));        // a gap before: zeros
        ASSERT_TRUE(c->close());
        EXPECT_EQ(f.read_file("new").value().size(), 5u);
        EXPECT_EQ(int(f.read_file("new").value()[0]), 0);
        EXPECT_EQ(code(f.open_file("new", {.write = true, .create = true, .exclusive = true})), EEXIST);
        // truncate
        auto t = f.open_file("new", {.write = true, .truncate = true});
        ASSERT_TRUE(t);
        EXPECT_EQ(t->stat().value().size, 0u);
        ASSERT_TRUE(t->close());
        // append: at the end, the offset aside
        auto a = f.open_file("file", {.read = true, .write = true, .append = true});
        ASSERT_TRUE(a);
        ASSERT_TRUE(a->write_at(bytes("!"), 0));
        ASSERT_TRUE(a->write_at(bytes("?"), 1));
        EXPECT_EQ(read_all(*a), "hello!?");
        // set_info and sync of an open file
        ASSERT_TRUE(a->set_info({.size = uint64_t(2)}));
        EXPECT_EQ(a->stat().value().size, 2u);
        ASSERT_TRUE(a->sync());
        // closed: every call EBADF, a second close a no-op
        ASSERT_TRUE(a->close());
        ASSERT_TRUE(a->close());
        EXPECT_EQ(code(a->read_at(span<byte>(reinterpret_cast<byte*>(b), 4), 0)), EBADF);
        EXPECT_EQ(code(a->write_at(bytes("x"), 0)), EBADF);
        EXPECT_EQ(code(a->stat()), EBADF);
        EXPECT_EQ(code(a->sync()), EBADF);
        // through a link at the end: its target, within the tree
        ASSERT_TRUE(f.symlink("file", "link"));
        auto l = f.open_file("link");
        ASSERT_TRUE(l);
        EXPECT_EQ(read_all(*l), "he");
        // an exclusive create never follows a link
        EXPECT_EQ(code(f.open_file("link", {.write = true, .create = true, .exclusive = true})), disk ? EEXIST : EEXIST);
    }
    // no file: the logic_error of an empty handle, as io::file's (DESIGN 1100)
    io::fs_file none;
    EXPECT_FALSE(none);
    char b[1];
    EXPECT_THROW((void)none.read_at(span<byte>(reinterpret_cast<byte*>(b), 1), 0), std::logic_error);
    EXPECT_THROW((void)none.write_at(bytes("x"), 0), std::logic_error);
    EXPECT_THROW((void)none.stat(), std::logic_error);
    EXPECT_THROW((void)none.set_info({}), std::logic_error);
    EXPECT_THROW((void)none.sync(), std::logic_error);
    EXPECT_THROW((void)none.close(), std::logic_error);
    EXPECT_THROW((void)io::fs().open_file("x"), std::logic_error);   // an empty fs: DESIGN 781
}

TEST(IoFsServer_Tests, AFileFromATask) {
    io::fs f = io::memory_fs();
    sgcl_test::TempDir dir("sgcl-fs-task");
    io::fs disk = io::dir_fs(string(dir.path().string())).value();
    for (const io::fs& t : {f, disk}) {
        auto h = t.open_file("a", {.read = true, .write = true, .create = true});
        ASSERT_TRUE(h);
        auto run = [](io::fs_file file) -> async::task<std::string> {
            // the async forms keep their buffers until they complete: managed ones
            const string text("async");
            auto w = co_await file.async_write_at(slice<const byte>(text), 0);
            if (!w || *w != 5) {
                co_return "write failed";
            }
            vector<byte> buf(8);
            auto r = co_await file.async_read_at(buf.as_slice(), 1);
            co_return r ? std::string(reinterpret_cast<const char*>(buf.data()), *r) : "read failed";
        };
        EXPECT_EQ(run(*h).wait(), "sync");
        ASSERT_TRUE(h->close());
    }
    io::fs_file none;
    vector<byte> buf(1);
    EXPECT_THROW((void)none.async_read_at(buf.as_slice(), 0), std::logic_error);   // at the call (DESIGN 1100)
}

TEST(IoFsServer_Tests, SetInfoByName) {
    for (int disk = 0; disk < 2; ++disk) {
        sgcl_test::TempDir dir("sgcl-fs-setinfo");
        io::fs f = disk ? io::dir_fs(string(dir.path().string())).value() : io::memory_fs();
        ASSERT_TRUE(f.write_file("file", "hello"));
        ASSERT_TRUE(f.symlink("file", "link"));
        const io::file_time when(std::chrono::seconds(1600000000));
        ASSERT_TRUE(f.set_info("link", {.size = uint64_t(8), .mode = io::permissions(0600), .accessed = when, .modified = when}));
        auto s = f.stat("file").value();
        EXPECT_EQ(s.size, 8u);                           // the target's, through the link
        EXPECT_EQ(unsigned(s.mode), 0600u);
        EXPECT_EQ(s.modified, when);
        EXPECT_EQ(f.lstat("link").value().is_symlink(), true);
        EXPECT_EQ(code(f.set_info("link", {.size = uint64_t(1)}, false)), EINVAL);   // a link has no size
        EXPECT_EQ(code(f.set_info(".", {.size = uint64_t(1)})), EISDIR);
        EXPECT_EQ(code(f.set_info("none", {.mode = io::permissions(0600)})), ENOENT);
        EXPECT_EQ(code(f.set_info("../x", {})), -1);
        ASSERT_TRUE(f.set_info("file", {}));            // nothing to change
    }
}

TEST(IoFsServer_Tests, RenameWithoutReplacing) {
    for (int disk = 0; disk < 2; ++disk) {
        sgcl_test::TempDir dir("sgcl-fs-rename");
        io::fs f = disk ? io::dir_fs(string(dir.path().string())).value() : io::memory_fs();
        ASSERT_TRUE(f.write_file("a", "A"));
        ASSERT_TRUE(f.write_file("b", "B"));
        EXPECT_EQ(code(f.rename("a", "b", false)), EEXIST);
        EXPECT_EQ(std::string(f.read_text("b").value().as_string_view()), "B");
        ASSERT_TRUE(f.rename("a", "c", false));
        ASSERT_TRUE(f.rename("c", "b", true));
        EXPECT_EQ(std::string(f.read_text("b").value().as_string_view()), "A");
        EXPECT_EQ(code(f.rename("none", "x", false)), ENOENT);
        EXPECT_EQ(code(f.rename(".", "x", false)), -1);
        EXPECT_EQ(code(f.rename("b", ".", true)), -1);
    }
}

TEST(IoFsServer_Tests, SpaceAndMkdirWithPermissions) {
    sgcl_test::TempDir dir("sgcl-fs-space");
    io::fs disk = io::dir_fs(string(dir.path().string())).value();
    auto d = disk.space(".");
    ASSERT_TRUE(d);
    EXPECT_GT(d->total, 0u);
    EXPECT_LE(d->available, d->total);
    EXPECT_EQ(code(disk.space("none")), ENOENT);
    const mode_t mask = ::umask(022);
    ::umask(mask);
    ASSERT_TRUE(disk.mkdir("p", io::permissions(0750)));
    EXPECT_EQ(unsigned(disk.stat("p").value().mode), 0750u & ~unsigned(mask));
    EXPECT_EQ(code(disk.mkdir("p", io::permissions(0700))), EEXIST);
    EXPECT_EQ(code(disk.mkdir(".", io::permissions(0700))), -1);
    io::fs m = io::memory_fs({.max_bytes = 1000});
    ASSERT_TRUE(m.write_file("x", "12345"));
    auto ms = m.space(".");
    ASSERT_TRUE(ms);
    EXPECT_EQ(ms->total, 1000u);
    EXPECT_EQ(ms->used, 5u);
    EXPECT_EQ(ms->available, 995u);
    ASSERT_TRUE(m.mkdir("p", io::permissions(0711)));
    EXPECT_EQ(unsigned(m.stat("p").value().mode), 0711u);   // no umask in memory
    EXPECT_EQ(code(io::embedded_fs(nullptr, 0).space(".")), ENOTSUP);
}

// memory_fs's limits: a growth past them is refused with nothing changed
TEST(IoFsServer_Tests, MemoryLimits) {
    io::fs m = io::memory_fs({.max_bytes = 100, .max_file = 60, .max_nodes = 4});
    ASSERT_TRUE(m.write_file("a", string(std::string(60, 'a'))));
    EXPECT_EQ(code(m.write_file("b", string(std::string(61, 'b')))), EFBIG);     // one file past max_file
    EXPECT_EQ(code(m.write_file("b", string(std::string(41, 'b')))), ENOSPC);    // the bytes together past max_bytes
    ASSERT_TRUE(m.write_file("b", string(std::string(40, 'b'))));                // exactly at it
    auto f = m.open_file("b", {.write = true});
    ASSERT_TRUE(f);
    EXPECT_EQ(code(f->write_at(bytes("x"), 40)), ENOSPC);
    EXPECT_EQ(code(f->set_info({.size = uint64_t(41)})), ENOSPC);
    EXPECT_EQ(code(f->write_at(bytes("x"), uint64_t(1) << 40)), EFBIG);   // a far offset: nothing made
    ASSERT_TRUE(f->set_info({.size = uint64_t(0)}));                     // the bytes back
    ASSERT_TRUE(f->close());
    EXPECT_EQ(m.space(".").value().used, 60u);
    ASSERT_TRUE(m.mkdir("d"));                                          // the 3rd node (root, a, b, d: 4)
    EXPECT_EQ(code(m.mkdir("e")), ENOSPC);
    EXPECT_EQ(code(m.symlink("a", "l")), ENOSPC);
    EXPECT_EQ(code(m.link("a", "h")), ENOSPC);
    EXPECT_EQ(code(m.open_file("n", {.write = true, .create = true})), ENOSPC);
    ASSERT_TRUE(m.remove("d"));
    // a link's target is bytes the tree keeps (review c1-g1 R1): counted
    // with the files', refused past them, given back with the link
    EXPECT_EQ(code(m.symlink(string(std::string(41, 't')), "l")), ENOSPC);   // 60 + 41 past 100
    EXPECT_EQ(m.space(".").value().used, 60u);
    ASSERT_TRUE(m.symlink(string(std::string(40, 't')), "l"));               // exactly at it
    EXPECT_EQ(m.space(".").value().used, 100u);
    EXPECT_EQ(code(m.write_file("b", "x")), ENOSPC);
    ASSERT_TRUE(m.remove("l"));
    EXPECT_EQ(m.space(".").value().used, 60u);
    ASSERT_TRUE(m.symlink("a", "l"));
    EXPECT_EQ(m.space(".").value().used, 61u);
    ASSERT_TRUE(m.rename("b", "l", true));                                  // the link replaced: its target's byte back
    EXPECT_EQ(m.space(".").value().used, 60u);
}

// A reader of open() keeps the bytes it opened: a write by handle after it
// copies them once (the node's buffer then written in place)
TEST(IoFsServer_Tests, MemoryAReaderKeepsWhatItOpened) {
    io::fs m = io::memory_fs();
    ASSERT_TRUE(m.write_file("f", "old"));
    auto reader = m.open("f").value();
    auto w = m.open_file("f", {.read = true, .write = true});
    ASSERT_TRUE(w);
    ASSERT_TRUE(w->write_at(bytes("new"), 0));
    char buf[8];
    auto r = reader.read(span<byte>(reinterpret_cast<byte*>(buf), sizeof buf));
    ASSERT_TRUE(r);
    EXPECT_EQ(std::string(buf, *r), "old");
    EXPECT_EQ(read_all(*w), "new");
    ASSERT_TRUE(w->write_at(bytes("!"), 3));
    EXPECT_EQ(std::string(m.read_text("f").value().as_string_view()), "new!");
}

// A file written by handle in sequence costs its bytes, never their square:
// the node's buffer grows by doubling
TEST(IoFsServer_Tests, MemoryWritesInSequenceMemoryLinear) {
    const std::string block(4096, 'w');
    EXPECT_MEMORY_LINEAR([](size_t n) { return n; },
                         [&block](size_t n) {
                             io::fs m = io::memory_fs();
                             auto f = m.open_file("f", {.write = true, .create = true}).value();
                             for (size_t i = 0; i < n; ++i) {
                                 (void)f.write_at(bytes(block), uint64_t(i) * block.size());
                             }
                             return f.stat().value().size;
                         },
                         // a unit is one 4 KiB write: the node's buffer grows by doubling (a size class
                         // rounding each up: 5440 for 4096, 65520 for 43648), so it holds at most twice
                         // the bytes, and the buffers it went through as many again, all counted until
                         // the collector frees them (the meter counts managed allocations): 4 bytes a
                         // byte (measured 16384 a unit, Debug), never the square of the writes
                         memory_linearity::Options{.n = 64, .peak_per_unit = 4 * 4096 + 1024, .allocated_per_unit = 4 * 4096 + 1024});
}

// What a tree keeps of a link counts against its limits (review c1-g1 R1:
// a link's target and a name, up to 4 KB each, were counted nowhere, so
// 25 000 SFTP SYMLINKs of 4000-byte targets took a served memory_fs() past
// a 128 MiB heap). A unit is 1 KiB of max_bytes (the nodes not limited);
// links with the longest name (255 bytes) and target (FsMaxResolved) are
// made until ENOSPC, at most 8 a unit: about one a unit. A link costs its
// node with its entry and name (~560 bytes live, Debug), its target
// (FsMaxResolved bytes in a size class ~1.3 times it) and the call's
// strings (the name and the target made for it): measured 2643 B peak and
// 3204 B allocated a unit (Debug, 2026-10-18), bound 4 KiB. With the
// targets uncounted the 8 a unit were made: the old head 45824 B peak a
// unit (its targets 4096 bytes). Managed memory is counted in Debug only
TEST(IoFsServer_Tests, MemoryLinksCountTheirTargetsMemoryLinear) {
    const std::string target(io::detail::FsMaxResolved, 't');
    EXPECT_MEMORY_LINEAR([](size_t n) { return n; },
                         [&target](size_t n) {
                             io::fs m = io::memory_fs({.max_bytes = n * 1024, .max_nodes = uint64_t(1) << 40});
                             std::string name(255, 'n');
                             size_t made = 0;
                             for (; made < 8 * n; ++made) {
                                 for (size_t k = 0, v = made; k < 8; ++k, v /= 10) {
                                     name[k] = char('0' + v % 10);
                                 }
                                 if (!m.symlink(string(target), string(name))) {
                                     break;
                                 }
                             }
                             return made;
                         },
                         memory_linearity::Options{.n = 256, .peak_per_unit = 4096, .allocated_per_unit = 4096});
}

namespace {
    // A chain of directories "a" n deep under dir, made by descriptors (a
    // path past PATH_MAX cannot be made by name), and taken apart the same
    // way, from the bottom: what io::fs refuses past PATH_MAX, the test
    // does by itself
    bool make_disk_chain(const std::filesystem::path& dir, int n) {
        int fd = ::open(dir.c_str(), O_RDONLY | O_DIRECTORY);
        for (int i = 0; i < n && fd >= 0; ++i) {
            if (::mkdirat(fd, "a", 0755) != 0) {
                ::close(fd);
                return false;
            }
            const int next = ::openat(fd, "a", O_RDONLY | O_DIRECTORY);
            ::close(fd);
            fd = next;
        }
        if (fd < 0) {
            return false;
        }
        ::close(fd);
        return true;
    }

    void remove_disk_chain(const std::filesystem::path& dir, int n) {
        std::vector<int> fds{::open(dir.c_str(), O_RDONLY | O_DIRECTORY)};
        for (int i = 0; i + 1 < n && fds.back() >= 0; ++i) {
            fds.push_back(::openat(fds.back(), "a", O_RDONLY | O_DIRECTORY));
        }
        for (size_t i = fds.size(); i-- > 0;) {
            if (fds[i] >= 0) {
                (void)::unlinkat(fds[i], "a", AT_REMOVEDIR);
                ::close(fds[i]);
            }
        }
    }

    std::string chain_of(int n) {
        std::string p;
        for (int i = 0; i < n; ++i) {
            p += i ? "/a" : "a";
        }
        return p;
    }
}

// The disk's walk costs O(the path's length): about two system calls a
// component (fstatat and openat), counted through the walk's counter, at
// the deepest name a call takes (FsMaxResolved bytes)
TEST(IoFsServer_Tests, TheDisksWalkIsLinear) {
    sgcl_test::TempDir dir("sgcl-fs-walk");
    const int levels = int(io::detail::FsMaxResolved - 1) / 2;   // "a/.../a/x": FsMaxResolved bytes
    ASSERT_TRUE(make_disk_chain(dir.path(), levels));
    io::fs f = io::dir_fs(string(dir.path().string())).value();
    const std::string deep = chain_of(levels);
    ASSERT_LE(deep.size() + 2, io::detail::FsMaxResolved);
    // the root's open, a fstatat and an openat a level, the last element's
    // fstatat (on macOS one fstatat, no walk, where no link and no ".."
    // lies on the way); a ".." is walked
    auto calls = [&](const std::string& p, const std::string& expected) {
        const uint64_t before = io::detail::dir_walk_calls.load();
        EXPECT_EQ(resolved(f, p), expected);
        return io::detail::dir_walk_calls.load() - before;
    };
    EXPECT_LE(calls(deep + "/x", deep + "/x"), 2u * levels + 4);
    const std::string shorter = chain_of(levels - 2);
    EXPECT_LE(calls(shorter + "/a/..", shorter), 2u * levels + 4);
    ASSERT_TRUE(f.open_file(string(deep + "/x"), {.write = true, .create = true}).value().close());
    auto entries = f.read_dir(string(deep));
    ASSERT_TRUE(entries) << entries.error().message().str();
    EXPECT_EQ(entries->size(), 1u);
    EXPECT_TRUE(f.lstat(string(deep + "/x")));
    ASSERT_TRUE(f.remove(string(deep + "/x")));
    remove_disk_chain(dir.path(), levels);
}

// Links leading back into a deep chain cost a few system calls, not a walk
// of the chain each (review c1-g1 R2: on macOS an open d levels deep costs
// O(d) in the kernel, and the walk opened every level: a STAT of a 500-level
// chain whose bottom links back to its top, followed 40 times, took 131 ms,
// ~40 000 calls). A run of directories is told in one fstatat (a link in it
// found by halving), and a walk takes at most FsWalkSteps components (ELOOP
// past them). Counted by the walk's system calls; the same through sub and
// mapped_fs (a walk below a root of its own). Where the system cannot refuse
// a link on a whole path (no AT_SYMLINK_NOFOLLOW_ANY) the walk looks a level
// at a time, its components bounded the same way
TEST(IoFsServer_Tests, LinksBackIntoADeepChainCostAFewCalls) {
    sgcl_test::TempDir dir("sgcl-fs-link-loop");
    const int levels = 500;
    ASSERT_TRUE(::mkdir((dir.path() / "top").c_str(), 0755) == 0);
    ASSERT_TRUE(make_disk_chain(dir.path() / "top", levels));
    const std::string deep = chain_of(levels);
    const std::string half = chain_of(levels / 2);
    io::fs disk = io::dir_fs(string(dir.path().string())).value();
    io::fs top = disk.sub("top");
    ASSERT_TRUE(top.symlink(string("/" + deep + "/u"), string(deep + "/u")));    // the bottom back to the top, again and again
    ASSERT_TRUE(top.symlink(string("/" + half + "/m"), string(half + "/m")));    // one in the middle of a run
    ASSERT_TRUE(top.symlink("a", string(deep + "/l")));                          // a link at the bottom
    io::fs mapped = io::mapped_fs(disk, [](io::fs_op, const string& n) { return decision<string>::replace(io::path::join({string("top"), n})); });
#if defined(AT_SYMLINK_NOFOLLOW_ANY)
    const uint64_t most = 96;   // measured 12, 57 (four halvings), 6 and 5 (2026-10-18)
#else
    const uint64_t most = 4 * io::detail::FsWalkSteps;   // a look and an open a level, the steps bounded
#endif
    for (const io::fs& f : {top, mapped}) {
        auto calls = [&](const std::string& p, const std::string& expected) {
            const uint64_t before = io::detail::dir_walk_calls.load();
            EXPECT_EQ(resolved(f, p), expected) << p.size();
            return io::detail::dir_walk_calls.load() - before;
        };
        EXPECT_LE(calls(deep + "/u", "errno " + std::to_string(ELOOP)), most);
        EXPECT_LE(calls(half + "/m/" + chain_of(100), "errno " + std::to_string(ELOOP)), most);
        EXPECT_LE(calls(deep + "/l", deep + "/a"), most);
        EXPECT_LE(calls(deep + "/../l", chain_of(levels - 1) + "/l"), most);
    }
    ASSERT_TRUE(top.remove(string(deep + "/u")));
    ASSERT_TRUE(top.remove(string(half + "/m")));
    ASSERT_TRUE(top.remove(string(deep + "/l")));
    remove_disk_chain(dir.path() / "top", levels);
}

// A name longer than the system takes (review c1-g1 R2: on macOS a lookup
// d levels deep costs O(d) in the kernel, so a descriptor walk of a chain
// past PATH_MAX cost O(d^2): one SFTP STAT of 2000 levels ~107 ms) is
// ENAMETOOLONG before any system call: on the disk with a chain past
// PATH_MAX there (the old walk opened it a level at a time), in memory,
// below sub, overlay and mapped_fs — every call, and resolve
TEST(IoFsServer_Tests, ANameLongerThanTheSystemTakesIsRefusedFirst) {
    sgcl_test::TempDir dir("sgcl-fs-too-long");
    const int levels = int(io::detail::FsMaxResolved) / 2 + 40;   // past FsMaxResolved bytes
    ASSERT_TRUE(make_disk_chain(dir.path(), levels));
    const std::string deeper = chain_of(levels);
    const std::string long_part = std::string(256, 'n');
    io::fs disk = io::dir_fs(string(dir.path().string())).value();
    io::fs mem = io::memory_fs();
    ASSERT_TRUE(mem.mkdir("a"));
    io::fs trees[] = {disk, mem, disk.sub("a"), io::overlay(io::memory_fs(), disk),
                      io::mapped_fs(disk, [](io::fs_op, const string& n) { return decision<string>::replace(n); })};
    for (const io::fs& f : trees) {
        for (const std::string& name : {deeper, deeper + "/x", "a/" + long_part, long_part}) {
            const string n(name);
            const uint64_t before = io::detail::dir_walk_calls.load();
            EXPECT_EQ(code(f.stat(n)), ENAMETOOLONG);
            EXPECT_EQ(code(f.lstat(n)), ENAMETOOLONG);
            EXPECT_EQ(code(f.read_dir(n)), ENAMETOOLONG);
            EXPECT_EQ(code(f.read_file(n)), ENAMETOOLONG);
            EXPECT_EQ(code(f.open(n)), ENAMETOOLONG);
            EXPECT_EQ(code(f.open_file(n, {.write = true, .create = true})), ENAMETOOLONG);
            EXPECT_EQ(code(f.write_file(n, "x")), ENAMETOOLONG);
            EXPECT_EQ(code(f.mkdir(n)), ENAMETOOLONG);
            EXPECT_EQ(code(f.mkdir_all(n)), ENAMETOOLONG);
            EXPECT_EQ(code(f.remove(n)), ENAMETOOLONG);
            EXPECT_EQ(code(f.rename(n, "z")), ENAMETOOLONG);
            EXPECT_EQ(code(f.rename("z", n, false)), ENAMETOOLONG);
            EXPECT_EQ(code(f.symlink("z", n)), ENAMETOOLONG);
            EXPECT_EQ(code(f.link("z", n)), ENAMETOOLONG);
            EXPECT_EQ(code(f.read_link(n)), ENAMETOOLONG);
            EXPECT_EQ(code(f.set_info(n, {.mode = io::permissions(0700)})), ENAMETOOLONG);
            EXPECT_EQ(code(f.space(n)), ENAMETOOLONG);
            EXPECT_EQ(resolved(f, name), "errno " + std::to_string(ENAMETOOLONG));
            EXPECT_EQ(resolved(f, "/" + name, false), "errno " + std::to_string(ENAMETOOLONG));
            EXPECT_EQ(io::detail::dir_walk_calls.load(), before) << name.size();   // no system call of a walk
        }
        // a target longer than a name may be: refused (symlink(2) would)
        EXPECT_EQ(code(f.symlink(string(std::string(io::detail::FsMaxResolved + 1, 't')), "l")), ENAMETOOLONG);
        // an invalid name stays errc::invalid_path, whatever its length
        EXPECT_EQ(code(f.stat(string(deeper + "/../x"))), -1);
    }
    // at the bounds: a name of 255-byte elements and FsMaxResolved bytes is a name
    std::string at = std::string(255, 'n');
    while (at.size() + 258 <= io::detail::FsMaxResolved) {
        at += "/" + std::string(255, 'n');
    }
    ASSERT_LE(io::detail::FsMaxResolved - at.size() - 1, 255u);
    at += "/" + std::string(io::detail::FsMaxResolved - at.size() - 1, 'm');
    ASSERT_EQ(at.size(), io::detail::FsMaxResolved);
    EXPECT_EQ(code(mem.stat(string(at))), ENOENT);
    ASSERT_TRUE(mem.mkdir_all(string(at.substr(0, at.rfind('/')))));
    ASSERT_TRUE(mem.write_file(string(at), "x"));
    EXPECT_EQ(mem.stat(string(at)).value().size, 1u);
    EXPECT_EQ(code(disk.stat(string(at))), ENOENT);
    remove_disk_chain(dir.path(), levels);
}

// dir_fs: a link put in place of a directory between resolve and the call
// (another process) is never followed out of the root
TEST(IoFsServer_Tests, TheDiskRefusesALinkComeMeanwhile) {
    sgcl_test::TempDir dir("sgcl-fs-swap");
    namespace fsys = std::filesystem;
    fsys::create_directories(dir.path() / "root" / "d");
    fsys::create_directories(dir.path() / "outside");
    std::ofstream(dir.path() / "root" / "d" / "x") << "inside";
    std::ofstream(dir.path() / "outside" / "x") << "secret";
    io::fs f = io::dir_fs(string((dir.path() / "root").string())).value();
    const auto name = f.resolve("d/x").value();
    fsys::remove_all(dir.path() / "root" / "d");
    fsys::create_directory_symlink(dir.path() / "outside", dir.path() / "root" / "d");
    EXPECT_EQ(code(f.open_file(name)), -2);
    EXPECT_EQ(code(f.open_file(name, {.write = true, .create = true})), -2);
    EXPECT_EQ(code(f.lstat(name)), -2);
    EXPECT_EQ(code(f.set_info(name, {.mode = io::permissions(0777)})), -2);
    EXPECT_EQ(code(f.symlink("/", "d/l")), -2);
    EXPECT_EQ(code(f.rename(name, "taken", true)), -2);
    EXPECT_EQ(code(f.remove(name)), -2);
    EXPECT_EQ(code(f.read_dir("d")), -2);
    EXPECT_EQ(fsys::file_size(dir.path() / "outside" / "x"), 6u);
    EXPECT_FALSE(fsys::exists(dir.path() / "outside" / "l"));
    EXPECT_FALSE(fsys::exists(dir.path() / "root" / "taken"));
}

// The fallbacks of a file system without the methods: embedded_fs reads by
// handle (the bytes of read_file), refuses every change (EROFS), has no links
TEST(IoFsServer_Tests, FallbacksOfAReadOnlyTree) {
    static const unsigned char hello[] = {'h', 'i'};
    static const io::embedded_file files[] = {{"dir/a.txt", hello, 2}};
    io::fs e = io::embedded_fs(files);
    EXPECT_EQ(resolved(e, "/dir/../dir/a.txt"), "dir/a.txt");
    EXPECT_EQ(resolved(e, "dir/missing/x"), "errno " + std::to_string(ENOENT));
    EXPECT_EQ(resolved(e, "dir/a.txt/x"), "errno " + std::to_string(ENOTDIR));
    EXPECT_TRUE(e.lstat("dir/a.txt").value().is_regular());
    EXPECT_EQ(code(e.read_link("dir/a.txt")), EINVAL);
    auto f = e.open_file("dir/a.txt");
    ASSERT_TRUE(f);
    EXPECT_EQ(read_all(*f), "hi");
    EXPECT_EQ(code(f->write_at(bytes("x"), 0)), EBADF);
    EXPECT_EQ(code(f->set_info({.size = uint64_t(0)})), EROFS);
    EXPECT_EQ(code(e.open_file("dir/a.txt", {.write = true})), EROFS);
    EXPECT_EQ(code(e.symlink("a", "b")), EROFS);
    EXPECT_EQ(code(e.link("dir/a.txt", "b")), EROFS);
    EXPECT_EQ(code(e.set_info("dir/a.txt", {})), EROFS);
    EXPECT_EQ(code(e.rename("dir/a.txt", "b", false)), EROFS);
    EXPECT_EQ(code(e.mkdir("n", io::permissions(0700))), EROFS);
    // an overlay: a change to a name only the lower one has is EROFS
    io::fs upper = io::memory_fs();
    io::fs over = io::overlay(upper, e);
    EXPECT_EQ(read_all(over.open_file("dir/a.txt").value()), "hi");
    EXPECT_EQ(code(over.open_file("dir/a.txt", {.write = true})), EROFS);
    EXPECT_EQ(code(over.set_info("dir/a.txt", {.mode = io::permissions(0600)})), EROFS);
    auto made = over.open_file("dir/new.txt", {.write = true, .create = true});   // the upper's, its directory made there
    ASSERT_TRUE(made);
    ASSERT_TRUE(made->close());
    EXPECT_TRUE(upper.stat("dir/new.txt"));
    EXPECT_EQ(code(over.rename("dir/new.txt", "dir/a.txt", false)), EEXIST);
}

// mapped_fs: the hook sees every name a call takes, with its operation
TEST(IoFsServer_Tests, MappedFs) {
    io::fs base = io::memory_fs();
    ASSERT_TRUE(base.mkdir_all("home/ann"));
    ASSERT_TRUE(base.mkdir_all("shared"));
    ASSERT_TRUE(base.write_file("shared/doc", "shared doc"));
    ASSERT_TRUE(base.write_file("secret", "s"));
    std::vector<std::pair<io::fs_op, std::string>> seen;
    io::fs ann = io::mapped_fs(base, [&seen](io::fs_op op, const string& n) {
        seen.emplace_back(op, n.str());
        if (n.as_string_view() == "boom") {
            throw std::runtime_error("the hook failed");
        }
        if (n.as_string_view() == "bad") {
            return decision<string>::replace(string("../escape"));
        }
        if (n.as_string_view().starts_with("shared")) {
            return op == io::fs_op::read || op == io::fs_op::stat || op == io::fs_op::read_dir ? decision<string>::allow()
                                                                                               : decision<string>::deny("read-only area");
        }
        return decision<string>::replace(n.as_string_view() == "." ? string("home/ann") : string("home/ann/" + n.str()));
    });
    ASSERT_TRUE(ann.write_file("mine", "m"));
    EXPECT_TRUE(base.stat("home/ann/mine"));                 // replaced: written under the home
    EXPECT_EQ(seen.back().first, io::fs_op::write);
    EXPECT_EQ(seen.back().second, "mine");
    EXPECT_EQ(std::string(ann.read_text("shared/doc").value().as_string_view()), "shared doc");
    auto denied = ann.write_file("shared/doc", "x");
    EXPECT_EQ(code(denied), EACCES);
    EXPECT_EQ(std::string(denied.error().path().as_string_view()), "read-only area");   // the reason in the error's path
    EXPECT_EQ(code(ann.write_file("bad", "x")), -1);          // a replacement that is no valid name: never used
    auto thrown = ann.stat("boom");
    EXPECT_EQ(code(thrown), EACCES);
    EXPECT_EQ(std::string(thrown.error().path().as_string_view()), "the hook failed");
    EXPECT_FALSE(ann.stat("secret"));                          // "secret" is home/ann/secret: not there
    // read_dir lists the directory the hook gave, its entries under the names asked
    auto entries = ann.read_dir(".");
    ASSERT_TRUE(entries);
    ASSERT_EQ(entries->size(), 1u);
    EXPECT_EQ(std::string((*entries)[0].path.as_string_view()), "mine");
    // resolve maps the path once and walks below the root it maps to: her
    // link stays in her area ("/shared/doc" is home/ann/shared/doc there)
    ASSERT_TRUE(ann.symlink("/shared/doc", "to_shared"));
    EXPECT_EQ(resolved(ann, "to_shared"), "errno " + std::to_string(ENOENT));
    ASSERT_TRUE(ann.symlink("mine", "alias"));
    EXPECT_EQ(resolved(ann, "/x/../alias"), "mine");
    EXPECT_EQ(resolved(ann, "alias", false), "alias");
    // a link of an allowed area leads where each call's own mapping decides
    ASSERT_TRUE(base.symlink("/secret", "shared/to_secret"));
    EXPECT_EQ(resolved(ann, "shared/to_secret"), "secret");
    EXPECT_FALSE(ann.read_file(ann.resolve("shared/to_secret").value()));   // home/ann/secret
    EXPECT_EQ(code(ann.read_file("shared/to_secret")), -2);                  // the base never follows it
    auto opened = ann.open_file("shared/doc", {.write = true});
    EXPECT_EQ(code(opened), EACCES);
    // each operation named
    seen.clear();
    (void)ann.rename("mine", "theirs", false);
    ASSERT_EQ(seen.size(), 2u);
    EXPECT_EQ(seen[0].first, io::fs_op::rename_from);
    EXPECT_EQ(seen[1].first, io::fs_op::rename_to);
    seen.clear();
    (void)ann.open_file("n", {.write = true, .create = true});
    EXPECT_EQ(seen.back().first, io::fs_op::create);
    (void)ann.mkdir("dd");
    EXPECT_EQ(seen.back().first, io::fs_op::mkdir);
    (void)ann.remove("dd");
    EXPECT_EQ(seen.back().first, io::fs_op::remove);
    (void)ann.set_info("n", {});
    EXPECT_EQ(seen.back().first, io::fs_op::set_info);
    (void)ann.read_link("to_shared");
    EXPECT_EQ(seen.back().first, io::fs_op::read_link);
    (void)ann.link("n", "n2");
    EXPECT_EQ(seen.back().first, io::fs_op::link);
    // an empty hook passes every name
    io::fs plain = io::mapped_fs(base, {});
    EXPECT_TRUE(plain.stat("secret"));
}

// A file server's view (strict_fs; review c1-g1 C2): a link put on a
// resolved name's way INSIDE the root (another session's SYMLINK, a local
// process) is refused by every call, on the disk and in memory — the
// program's own dir_fs follows it within the root (os.Root), the server's
// calls never: what resolve allowed (home/ann/...) cannot become bob's
TEST(IoFsServer_Tests, AStrictViewRefusesALinkSwappedInside) {
    for (int disk = 0; disk < 2; ++disk) {
        sgcl_test::TempDir dir("sgcl-fs-strict");
        io::fs f = disk ? io::dir_fs(string(dir.path().string())).value() : io::memory_fs();
        ASSERT_TRUE(f.mkdir_all("home/ann/a"));
        ASSERT_TRUE(f.mkdir_all("home/bob"));
        ASSERT_TRUE(f.write_file("home/ann/a/secret", "ann's"));
        ASSERT_TRUE(f.write_file("home/bob/secret", "bob's secret"));
        io::fs strict = io::detail::strict_fs(f);
        const string name = strict.resolve("home/ann/a/secret").value();
        ASSERT_TRUE(strict.read_file(name));
        ASSERT_TRUE(f.remove("home/ann/a/secret"));
        ASSERT_TRUE(f.remove("home/ann/a"));
        ASSERT_TRUE(f.symlink("../bob", "home/ann/a"));
        EXPECT_EQ(code(strict.open_file(name)), -2) << disk;
        EXPECT_EQ(code(strict.open_file(name, {.write = true, .create = true})), -2);
        EXPECT_EQ(code(strict.read_file(name)), -2);
        EXPECT_EQ(code(strict.open(name)), -2);
        EXPECT_EQ(code(strict.stat(name)), -2);
        EXPECT_EQ(code(strict.lstat(name)), -2);
        EXPECT_EQ(code(strict.write_file(name, "x")), -2);
        EXPECT_EQ(code(strict.set_info(name, {.mode = io::permissions(0600)})), -2);
        EXPECT_EQ(code(strict.rename(name, "taken", true)), -2);
        EXPECT_EQ(code(strict.remove(name)), -2);
        EXPECT_EQ(code(strict.read_dir("home/ann/a")), -2);
        EXPECT_EQ(code(strict.stat("home/ann/a")), -2);                 // a link at the end of a call that follows it
        EXPECT_TRUE(strict.lstat("home/ann/a").value().is_symlink());   // one that does not: the link itself
        EXPECT_EQ(code(strict.symlink("x", "home/ann/a/l")), -2);
        EXPECT_EQ(code(strict.mkdir("home/ann/a/d")), -2);
        EXPECT_EQ(std::string(f.read_text("home/bob/secret").value().as_string_view()), "bob's secret");
        EXPECT_FALSE(f.stat("home/bob/x"));
        // the program's own call follows it within the root
        EXPECT_EQ(std::string(f.read_text(name).value().as_string_view()), "bob's secret");
        // and a strict view of a sub and an overlay
        EXPECT_EQ(code(io::detail::strict_fs(f.sub("home")).read_file("ann/a/secret")), -2);
        EXPECT_EQ(code(io::detail::strict_fs(io::overlay(io::memory_fs(), f)).read_file(name)), -2);
    }
}

// mapped_fs calls its base with no link followed (review c1-g1 C2: dir_fs's
// own following took ann's "a" -> "../bob" past the mapping, read_file
// returned bob's secret with no race at all); resolve stays below the root
TEST(IoFsServer_Tests, MappedFsNeverFollowsALinkPastTheMapping) {
    for (int disk = 0; disk < 2; ++disk) {
        sgcl_test::TempDir dir("sgcl-fs-mapped-links");
        io::fs f = disk ? io::dir_fs(string(dir.path().string())).value() : io::memory_fs();
        ASSERT_TRUE(f.mkdir_all("home/ann"));
        ASSERT_TRUE(f.mkdir_all("home/bob"));
        ASSERT_TRUE(f.write_file("home/bob/secret", "bob's secret"));
        ASSERT_TRUE(f.symlink("../bob", "home/ann/a"));
        io::fs ann = io::mapped_fs(f, [](io::fs_op, const string& n) {
            return decision<string>::replace(io::path::join({string("home/ann"), n}));
        });
        EXPECT_EQ(code(ann.read_file("a/secret")), -2) << disk;
        EXPECT_EQ(code(ann.open_file("a/secret")), -2);
        EXPECT_EQ(code(ann.stat("a")), -2);
        EXPECT_EQ(resolved(ann, "a/secret"), "errno " + std::to_string(ENOENT));   // home/ann/bob: not there
        EXPECT_EQ(resolved(ann, "a/../../.."), ".");
    }
}

// resolve costs O(the path's length) through sub, overlay and mapped_fs
// too (review c1-g1 C5: each component was looked at by its whole name
// through the base, ~d^2/2 system calls past PATH_MAX and ~d^2 lookups in
// memory — 0.26 s for 2000 levels): counted by the disk walk's system
// calls and the hook's calls, 500 levels (about the deepest a name reaches
// on macOS: FsMaxResolved, 1023 bytes)
TEST(IoFsServer_Tests, ResolveThroughSubOverlayAndMappedIsLinear) {
    sgcl_test::TempDir dir("sgcl-fs-walk-wrapped");
    const int levels = 500;
    {
        int fd = ::open(dir.path().c_str(), O_RDONLY | O_DIRECTORY);
        ASSERT_EQ(::mkdirat(fd, "top", 0755), 0);
        const int top = ::openat(fd, "top", O_RDONLY | O_DIRECTORY);
        ::close(fd);
        fd = top;
        for (int i = 0; i < levels && fd >= 0; ++i) {
            ASSERT_EQ(::mkdirat(fd, "a", 0755), 0);
            const int next = ::openat(fd, "a", O_RDONLY | O_DIRECTORY);
            ::close(fd);
            fd = next;
        }
        ASSERT_GE(fd, 0);
        ::close(fd);
    }
    std::string deep;
    for (int i = 0; i < levels; ++i) {
        deep += i ? "/a" : "a";
    }
    io::fs disk = io::dir_fs(string(dir.path().string())).value();
    auto calls = [&](const io::fs& f, const std::string& p) {
        const uint64_t before = io::detail::dir_walk_calls.load();
        auto r = f.resolve(string(p));
        EXPECT_TRUE(r) << (r ? "" : r.error().message().str());
        return io::detail::dir_walk_calls.load() - before;
    };
    EXPECT_LE(calls(disk.sub("top"), deep + "/x"), 2u * levels + 8);
    EXPECT_LE(calls(io::overlay(io::memory_fs(), disk), "top/" + deep + "/x"), 2u * levels + 8);
    EXPECT_LE(calls(io::overlay(disk.sub("top"), disk.sub("top")), deep + "/x"), 4u * levels + 16);
    int hooks = 0;
    io::fs mapped = io::mapped_fs(disk, [&hooks](io::fs_op, const string& n) {
        ++hooks;
        return decision<string>::replace(io::path::join({string("top"), n}));
    });
    EXPECT_LE(calls(mapped, deep + "/x"), 2u * levels + 8);
    EXPECT_EQ(hooks, 1);
    // in memory: the hook once, whatever the depth
    io::fs mem = io::memory_fs();
    ASSERT_TRUE(mem.mkdir_all(string("top/" + deep)));
    hooks = 0;
    io::fs over_mem = io::mapped_fs(mem, [&hooks](io::fs_op, const string& n) {
        ++hooks;
        return decision<string>::replace(io::path::join({string("top"), n}));
    });
    EXPECT_EQ(resolved(over_mem, deep + "/x"), deep + "/x");
    EXPECT_EQ(hooks, 1);
    EXPECT_EQ(resolved(mem.sub("top"), deep + "/x"), deep + "/x");
    EXPECT_EQ(resolved(io::overlay(io::memory_fs(), mem), "top/" + deep + "/x"), "top/" + deep + "/x");
    for (int n = levels; n > 0; --n) {
        ASSERT_TRUE(disk.remove(string("top/" + deep.substr(0, size_t(2 * n - 1)))));
    }
}

namespace {
    // A file system of the program's with links: walked by names
    struct NamedLinks {
    public:
        using families = sgcl::families<io::family::file_system>;

        io::fs in;
        int* looks;

        sgcl::expected<io::file_info, io::error> stat(std::string_view n) const { return in.stat(n); }
        sgcl::expected<vector<io::directory_entry>, io::error> read_dir(std::string_view n) const { return in.read_dir(n); }
        sgcl::expected<vector<byte>, io::error> read_file(std::string_view n) const { return in.read_file(n); }
        sgcl::expected<io::file_info, io::error> lstat(std::string_view n) const {
            ++*looks;
            return in.lstat(n);
        }
        sgcl::expected<string, io::error> read_link(std::string_view n) const { return in.read_link(n); }
    };
}

// A file system of the program's is walked by the names of each prefix:
// at most 256 KiB of names joined a walk (ENAMETOOLONG past it), so a deep
// path costs a bounded amount, never d^2 without end: links walk a chain
// again (an absolute one at its bottom back to the top of it), so a path
// of a name's length can cost many walks of it
TEST(IoFsServer_Tests, AWalkByNamesIsBounded) {
    io::fs mem = io::memory_fs();
    const int levels = 300;
    std::string deep;
    for (int i = 0; i < levels; ++i) {
        deep += i ? "/a" : "a";
    }
    ASSERT_TRUE(mem.mkdir_all(string(deep)));
    ASSERT_TRUE(mem.symlink("a/a", "l"));
    ASSERT_TRUE(mem.symlink(string("/" + deep), string(deep + "/u")));   // the bottom back to itself
    int looks = 0;
    io::fs named = io::fs(NamedLinks{mem, &looks});
    const std::string shallow = deep.substr(0, 2 * 290 - 1);   // 292 levels: 85 KB joined
    EXPECT_EQ(resolved(named, "l/" + shallow), "a/a/" + shallow);
    EXPECT_LE(looks, 300);
    looks = 0;
    EXPECT_EQ(resolved(named, deep + "/u"), deep);   // two walks of 300 levels: 90 KB a walk
    EXPECT_LE(looks, 2 * levels + 2);
    looks = 0;
    EXPECT_EQ(resolved(named, deep + "/u/u"), "errno " + std::to_string(ENAMETOOLONG));   // three: 270 KB
    EXPECT_LE(looks, 3 * levels);
}

// memory_fs() has limits by default (review c1-g1 C4): a size of 2^44 is
// refused (EFBIG: past max_file, a quarter of the managed heap's limit),
// never a managed allocation the heap refuses (which ends the process)
TEST(IoFsServer_Tests, MemoryLimitsByDefault) {
    io::fs m = io::memory_fs();
    auto space = m.space(".");
    ASSERT_TRUE(space);
    uint64_t heap = sgcl::collector::get_memory_limit();
    if (!heap) {
        heap = sgcl::detail::os::memory_limit();
    }
    EXPECT_EQ(space->total, heap / 4);
    auto f = m.open_file("f", {.write = true, .create = true});
    ASSERT_TRUE(f);
    EXPECT_EQ(code(f->write_at(bytes("x"), uint64_t(1) << 44)), EFBIG);
    EXPECT_EQ(code(f->set_info({.size = uint64_t(1) << 44})), EFBIG);
    EXPECT_EQ(code(m.set_info("f", {.size = uint64_t(1) << 44})), EFBIG);
    EXPECT_EQ(m.stat("f").value().size, 0u);
    ASSERT_TRUE(f->write_at(bytes("ok"), 0));
    ASSERT_TRUE(f->close());
    // given limits stay as given; a zero is the default
    io::fs small = io::memory_fs({.max_bytes = 10});
    EXPECT_EQ(small.space(".").value().total, 10u);
    EXPECT_EQ(code(small.write_file("big", string(std::string(11, 'b')))), ENOSPC);
}

#endif
