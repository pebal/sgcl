//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// io's files made or written where somebody else may have put something
// first (DESIGN 540, P12): dir_fs::write_file and a link as the last
// element, a dangling one above all (audit io-slog 1); copy_dir without the
// set-id bits and with a link back to an ancestor (io-slog 3, 18); the
// atomic write of a name near NAME_MAX (io-slog 23); the helpers of
// io/detail/beneath.h that make a temporary beside a path (TempBeside,
// create_exclusive_temp), open a known name only as a regular file of the
// user's (open_own_regular) and make one anew (create_fresh); lock and map
// of a closed file, which hold the descriptor now (io-slog 19);
// shared_memory::open of one's own object.
#if !defined(_WIN32)

#include <tests/types.h>
#include <tests/common/eventually.h>
#include <tests/common/temp_dir.h>

#include <sgcl/io/detail/beneath.h>

#include <chrono>
#include <fcntl.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

namespace {
    namespace io = sgcl::io;
    using sgcl::string;
    using namespace std::chrono_literals;

    struct IoFilesSafety_Tests : testing::Test {
        std::string _dir;

        void SetUp() override {
            _dir = io::make_temp_dir(sgcl_test::temp_root_str(), "sgcl-files-safety-*").value().str();
        }

        void TearDown() override {
            io::remove_all(dir());
        }

        string dir() const {
            return string(_dir);
        }

        string at(const std::string& name) const {
            return io::path::join(dir(), string(name));
        }

        // the names in a directory that hold ".tmp-": a temporary left behind
        int temporaries(const std::string& d) const {
            auto list = io::read_dir(at(d));
            int n = 0;
            if (list) {
                for (const io::directory_entry& e : *list) {
                    n += e.name.as_string_view().find(".tmp-") != std::string_view::npos;
                }
            }
            return n;
        }

        mode_t mode_of(const std::string& name) const {
            struct ::stat st;
            EXPECT_EQ(::lstat(at(name).c_str(), &st), 0) << name;
            return st.st_mode;
        }
    };
}

// The audit's case: a dangling link under the root whose target is outside.
// realpath of the whole name failed, its parent resolved inside, and the
// open made the target outside the root. Fails before: the file is made
TEST_F(IoFilesSafety_Tests, DirFsWriteThroughADanglingLink) {
    ASSERT_TRUE(io::mkdir(at("root")));
    ASSERT_TRUE(io::mkdir(at("outside")));
    ASSERT_TRUE(io::symlink(at("outside/new.txt"), at("root/link")));
    io::fs f = io::dir_fs(at("root")).value();
    auto w = f.write_file("link", "x");
    ASSERT_FALSE(w);
    EXPECT_EQ(w.error().code(), io::errc::insecure_path);
    EXPECT_EQ(w.error().op(), "write_file");
    EXPECT_EQ(w.error().path(), "link");
    EXPECT_FALSE(io::exists(at("outside/new.txt")));
    // a dangling link whose target would be inside: refused too (not there to resolve)
    ASSERT_TRUE(io::symlink("inner-new", at("root/inner-link")));
    EXPECT_EQ(f.write_file("inner-link", "x").error().code(), io::errc::insecure_path);
    EXPECT_FALSE(io::exists(at("root/inner-new")));
    // relative and one level down, through a directory inside
    ASSERT_TRUE(io::mkdir(at("root/d")));
    ASSERT_TRUE(io::symlink("../../outside/deep.txt", at("root/d/link")));
    EXPECT_EQ(f.write_file("d/link", "x").error().code(), io::errc::insecure_path);
    EXPECT_FALSE(io::exists(at("outside/deep.txt")));
}

// The links write_file still follows, and what it makes: a link inside to
// a file that exists is written through; a link to a file outside is
// refused and the file untouched; a new name is made; the root itself is
// a directory
TEST_F(IoFilesSafety_Tests, DirFsWriteFileAtItsEdges) {
    ASSERT_TRUE(io::mkdir_all(at("root/inner")));
    ASSERT_TRUE(io::write_file(at("root/inner/target"), "old"));
    ASSERT_TRUE(io::write_file(at("secret"), "secret"));
    ASSERT_TRUE(io::symlink("inner/target", at("root/in-link")));
    ASSERT_TRUE(io::symlink(at("secret"), at("root/out-link")));
    ASSERT_TRUE(io::symlink("inner", at("root/in-dir")));
    io::fs f = io::dir_fs(at("root")).value();
    ASSERT_TRUE(f.write_file("in-link", "new"));
    EXPECT_EQ(io::read_text(at("root/inner/target")).value(), "new");
    EXPECT_TRUE(io::lstat(at("root/in-link")).value().is_symlink());   // still the link
    auto out = f.write_file("out-link", "x");
    ASSERT_FALSE(out);
    EXPECT_EQ(out.error().code(), io::errc::insecure_path);
    EXPECT_EQ(io::read_text(at("secret")).value(), "secret");
    // through a directory link inside: made in the directory it names
    ASSERT_TRUE(f.write_file("in-dir/made", "m"));
    EXPECT_EQ(io::read_text(at("root/inner/made")).value(), "m");
    // a new name, then the same name again (truncated)
    ASSERT_TRUE(f.write_file("plain", "first, longer"));
    ASSERT_TRUE(f.write_file("plain", "second"));
    EXPECT_EQ(io::read_text(at("root/plain")).value(), "second");
    // the root: no name to write (io::fs refuses "." before the file
    // system sees it); a missing parent: not found
    auto root = f.write_file(".", "x");
    ASSERT_FALSE(root);
    EXPECT_EQ(root.error().code(), io::errc::invalid_path);
    auto missing = f.write_file("no/such", "x");
    ASSERT_FALSE(missing);
    EXPECT_TRUE(missing.error().is_not_found());
    EXPECT_EQ(missing.error().path(), "no/such");
    // a name that is a directory
    EXPECT_FALSE(f.write_file("inner", "x"));
}

// The audit's case: a file 04755 copied keeps no S_ISUID (the copy is the
// caller's, and would run as the caller). Fails before: the bits are copied.
// Both ways of the walk (a small file by its descriptors, one over 1 MiB),
// set-gid too, a directory's set-gid dropped and its sticky bit kept, and
// the clone of macOS into a path that is free
TEST_F(IoFilesSafety_Tests, CopyDirDropsTheSetIdBits) {
    ASSERT_TRUE(io::mkdir_all(at("src/d")));
    ASSERT_TRUE(io::write_file(at("src/small"), "#!/bin/sh\n"));
    ASSERT_TRUE(io::write_file(at("src/large"), string(std::string(2 << 20, 'l'))));
    ASSERT_TRUE(io::write_file(at("src/gid"), "g"));
    ASSERT_TRUE(io::write_file(at("src/plain"), "p"));
    ASSERT_EQ(::chmod(at("src/small").c_str(), 04755), 0);
    ASSERT_EQ(::chmod(at("src/large").c_str(), 04755), 0);
    ASSERT_EQ(::chmod(at("src/plain").c_str(), 0640), 0);
    // set-gid on a file needs the file's group among the caller's: the test's own
    const bool gid_set = ::chmod(at("src/gid").c_str(), 02750) == 0 && (mode_of("src/gid") & S_ISGID);
    ASSERT_EQ(::chmod(at("src/d").c_str(), 03755), 0);
    const bool dir_gid = (mode_of("src/d") & S_ISGID) != 0;
    ASSERT_TRUE(mode_of("src/small") & S_ISUID);
    // the walk: into a destination that exists
    ASSERT_TRUE(io::mkdir(at("walked")));
    ASSERT_TRUE(io::copy_dir(at("src"), at("walked")));
    EXPECT_EQ(mode_of("walked/small") & 07777, 0755u);
    EXPECT_EQ(mode_of("walked/large") & 07777, 0755u);
    EXPECT_EQ(io::read_file(at("walked/large")).value().size(), size_t(2) << 20);
    EXPECT_EQ(mode_of("walked/plain") & 07777, 0640u);   // the permission bits as they are
    if (gid_set) {
        EXPECT_EQ(mode_of("walked/gid") & 07777, 0750u);
    }
    (void)dir_gid;   // set or refused by the system: either way none in the copy
    EXPECT_EQ(mode_of("walked/d") & 07777, 01755u);   // sticky kept, set-gid dropped
    // into a path that is free (macOS: clonefile, its directories' modes after it)
    ASSERT_TRUE(io::copy_dir(at("src"), at("cloned")));
    EXPECT_EQ(mode_of("cloned/small") & 07777, 0755u);
    EXPECT_EQ(mode_of("cloned/large") & 07777, 0755u);
    if (gid_set) {
        EXPECT_EQ(mode_of("cloned/gid") & 07777, 0750u);
    }
    EXPECT_EQ(mode_of("cloned/d") & (S_ISUID | S_ISGID), 0u);
    // following links: a link to a set-uid file copied as a file without the bit
    ASSERT_TRUE(io::mkdir(at("links")));
    ASSERT_TRUE(io::symlink(at("src/small"), at("links/to-small")));
    ASSERT_TRUE(io::copy_dir(at("links"), at("followed"), {.follow_links = true}));
    EXPECT_TRUE(S_ISREG(mode_of("followed/to-small")));
    EXPECT_EQ(mode_of("followed/to-small") & 07777, 0755u);
}

// The audit's case: a link back to the directory, followed, copied the tree
// into itself until the path grew too long. Fails before: the copy runs on,
// level after level, before it ends with ENAMETOOLONG
TEST_F(IoFilesSafety_Tests, CopyDirFollowingALinkToAnAncestor) {
    ASSERT_TRUE(io::mkdir_all(at("a/b")));
    ASSERT_TRUE(io::write_file(at("a/b/f"), "f"));
    ASSERT_TRUE(io::symlink(".", at("a/loop")));
    const auto started = std::chrono::steady_clock::now();
    auto r = io::copy_dir(at("a"), at("copy"), {.follow_links = true});
    const auto took = std::chrono::steady_clock::now() - started;
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), std::errc::too_many_symbolic_link_levels);
    EXPECT_EQ(r.error().op(), "copy_dir");
    EXPECT_LT(took, 30s);   // a net (RULES, tests under load): the levels below are the signal
    EXPECT_FALSE(io::exists(at("copy/loop/loop")));   // nothing past one level
    // a link in a subdirectory back to the root, and one to a sibling (no loop: copied)
    ASSERT_TRUE(io::remove(at("a/loop")));
    ASSERT_TRUE(io::symlink("..", at("a/b/up")));   // a/b/up is a
    auto deep = io::copy_dir(at("a"), at("copy2"), {.follow_links = true});
    ASSERT_FALSE(deep);
    EXPECT_EQ(deep.error().code(), std::errc::too_many_symbolic_link_levels);
    ASSERT_TRUE(io::remove(at("a/b/up")));
    ASSERT_TRUE(io::mkdir(at("a/c")));
    ASSERT_TRUE(io::symlink("../b", at("a/c/sibling")));
    ASSERT_TRUE(io::copy_dir(at("a"), at("copy3"), {.follow_links = true}));
    EXPECT_EQ(io::read_text(at("copy3/c/sibling/f")).value(), "f");
    // without follow_links the link is a link: no loop
    ASSERT_TRUE(io::symlink(".", at("a/loop")));
    ASSERT_TRUE(io::copy_dir(at("a"), at("copy4")));
    EXPECT_TRUE(io::lstat(at("copy4/loop")).value().is_symlink());
}

// The audit's case: "." + name + ".tmp-" + 10 characters passed NAME_MAX for
// a name of 240..255 bytes, which a plain write_file takes. Fails before:
// ENAMETOOLONG. The name cut at the start of a UTF-8 sequence (APFS takes
// UTF-8 names only), nothing left behind
TEST_F(IoFilesSafety_Tests, AtomicWriteOfALongName) {
    for (size_t n : {size_t(239), size_t(240), size_t(250), size_t(255)}) {
        const std::string name(n, 'x');
        ASSERT_TRUE(io::write_file(at(name), "plain")) << n;
        auto w = io::write_file(at(name), "atomic", io::write_options{.atomic = true});
        ASSERT_TRUE(w) << n << ": " << w.error().message();
        EXPECT_EQ(io::read_text(at(name)).value(), "atomic") << n;
    }
    // a name of two-byte characters (127 x "é" = 254 bytes): the cut never splits one
    std::string accented;
    for (int i = 0; i < 127; ++i) {
        accented += "\xC3\xA9";
    }
    auto w = io::write_file(at(accented), "é", io::write_options{.atomic = true});
    ASSERT_TRUE(w) << w.error().message();
    EXPECT_EQ(io::read_text(at(accented)).value(), "é");
    EXPECT_EQ(temporaries(""), 0);
    // one byte past NAME_MAX: the system's ENAMETOOLONG, as the plain form's
    auto too_long = io::write_file(at(std::string(256, 'y')), "x", io::write_options{.atomic = true});
    ASSERT_FALSE(too_long);
    EXPECT_EQ(too_long.error().code(), std::errc::filename_too_long);
}

// The atomic write replaces a link at the path, never writes through it;
// the mode given; a path that is a directory refused with no temporary left
TEST_F(IoFilesSafety_Tests, AtomicWriteOverALink) {
    ASSERT_TRUE(io::write_file(at("victim"), "victim"));
    ASSERT_TRUE(io::symlink(at("victim"), at("out")));
    ASSERT_TRUE(io::write_file(at("out"), "new", io::write_options{.mode = io::permissions(0600), .atomic = true}));
    EXPECT_EQ(io::read_text(at("victim")).value(), "victim");
    EXPECT_TRUE(io::lstat(at("out")).value().is_regular());
    EXPECT_EQ(mode_of("out") & 0777, 0600u);
    ASSERT_TRUE(io::mkdir_all(at("taken/inside")));
    EXPECT_FALSE(io::write_file(at("taken"), "x", io::write_options{.atomic = true}));
    EXPECT_EQ(temporaries(""), 0);
    // a path ending in '/' names no file
    EXPECT_FALSE(io::write_file(string(at("dir").str() + "/"), "x", io::write_options{.atomic = true}));
}

// TempBeside and create_exclusive_temp: a name of its own beside the path,
// never a file there already; commit renames it over the path's last
// element (a link there replaced), discard and the destructor remove it
TEST_F(IoFilesSafety_Tests, TempBeside) {
    namespace d = io::detail;
    const std::string target = at("t.txt").str();
    {
        d::TempBeside temp;
        EXPECT_EQ(temp.directory(), -1);
        EXPECT_FALSE(temp.commit());   // nothing made yet
        EXPECT_EQ(errno, EBADF);
        const int fd = temp.open(target);
        ASSERT_GE(fd, 0);
        EXPECT_TRUE(temp.temp_name().starts_with(".t.txt.tmp-"));
        EXPECT_EQ(temp.temp_name().size(), std::string(".t.txt.tmp-").size() + 10);
        EXPECT_EQ(::write(fd, "abc", 3), 3);
        ::close(fd);
        EXPECT_EQ(temporaries(""), 1);
        ASSERT_TRUE(temp.commit());
        EXPECT_TRUE(temp.temp_name().empty());
        EXPECT_FALSE(temp.commit());   // once
    }
    EXPECT_EQ(io::read_text(at("t.txt")).value(), "abc");
    EXPECT_EQ(temporaries(""), 0);
    {
        // not committed: removed when it goes; the path as it was
        d::TempBeside temp;
        const int fd = temp.open(target);
        ASSERT_GE(fd, 0);
        ::close(fd);
    }
    EXPECT_EQ(io::read_text(at("t.txt")).value(), "abc");
    EXPECT_EQ(temporaries(""), 0);
    {
        // discard, then a second open in the same object
        d::TempBeside temp;
        int fd = temp.open(target);
        ASSERT_GE(fd, 0);
        ::close(fd);
        temp.discard();
        EXPECT_EQ(temporaries(""), 0);
        fd = temp.open(target);
        ASSERT_GE(fd, 0);
        ::close(fd);
        EXPECT_EQ(temporaries(""), 1);
    }
    EXPECT_EQ(temporaries(""), 0);
    // names that are no file: EISDIR; a directory that is not there: ENOENT
    for (const char* bad : {"", ".", "..", "x/", "/"}) {
        d::TempBeside temp;
        EXPECT_EQ(temp.open(bad), -1) << bad;
        EXPECT_EQ(errno, EISDIR) << bad;
    }
    {
        d::TempBeside temp;
        EXPECT_EQ(temp.open(at("no/such/file").str()), -1);
        EXPECT_EQ(errno, ENOENT);
    }
    // a link at the path: replaced by the commit, its target untouched
    ASSERT_TRUE(io::write_file(at("victim"), "victim"));
    ASSERT_TRUE(io::symlink(at("victim"), at("l")));
    {
        d::TempBeside temp;
        const int fd = temp.open(at("l").str(), 0600);
        ASSERT_GE(fd, 0);
        EXPECT_EQ(::write(fd, "mine", 4), 4);
        ::close(fd);
        ASSERT_TRUE(temp.commit());
    }
    EXPECT_EQ(io::read_text(at("victim")).value(), "victim");
    EXPECT_EQ(io::read_text(at("l")).value(), "mine");
    EXPECT_EQ(mode_of("l") & 077, 0u);   // 0600 less the umask: nothing for the group or the others
}

// create_exclusive_temp never opens a name that is there (a link, a FIFO,
// a file): each is passed over; the names cut to NAME_MAX at a character
TEST_F(IoFilesSafety_Tests, CreateExclusiveTemp) {
    namespace d = io::detail;
    d::UniqueFd dirfd(::open(dir().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    ASSERT_TRUE(dirfd);
    std::string name;
    d::temp_name_beside("x", name);
    EXPECT_TRUE(name.starts_with(".x.tmp-"));
    std::string other;
    d::temp_name_beside("x", other);
    EXPECT_NE(name, other);   // one step of the generator a name
    // a base too long: cut so that the whole is 255 bytes at most
    d::temp_name_beside(std::string(300, 'a'), name);
    EXPECT_EQ(name.size(), 255u);
    std::string wide;
    for (int i = 0; i < 100; ++i) {
        wide += "\xE2\x82\xAC";   // euro sign, three bytes
    }
    d::temp_name_beside(wide, name);
    EXPECT_LE(name.size(), 255u);
    const std::string kept = name.substr(1, name.size() - 1 - 15);   // the base's part
    EXPECT_EQ(kept.size() % 3, 0u);   // whole characters only
    // made in the directory, 0600 as asked (less the umask)
    const int fd = d::create_exclusive_temp(dirfd.get(), "base", name, 0600);
    ASSERT_GE(fd, 0);
    ::close(fd);
    EXPECT_TRUE(io::exists(at(name)));
}

// open_own_regular: a known name opened only as a regular file of the
// user's, never through a link, never waiting on a FIFO; create_fresh
// removes what is there (a link: the link) and makes the file with O_EXCL
TEST_F(IoFilesSafety_Tests, OpenOwnRegularAndCreateFresh) {
    namespace d = io::detail;
    ASSERT_TRUE(io::write_file(at("victim"), "victim"));
    ASSERT_TRUE(io::symlink(at("victim"), at("link")));
    ASSERT_EQ(::mkfifo(at("fifo").c_str(), 0600), 0);
    ASSERT_TRUE(io::write_file(at("own"), "own"));
    ASSERT_TRUE(io::mkdir(at("dir")));
    EXPECT_EQ(d::open_own_regular(at("link").c_str(), O_WRONLY | O_APPEND), -1);
    EXPECT_EQ(errno, ELOOP);
    const auto before = std::chrono::steady_clock::now();
    EXPECT_EQ(d::open_own_regular(at("fifo").c_str(), O_RDONLY), -1);   // no writer: no wait
    EXPECT_EQ(errno, EINVAL);
    EXPECT_EQ(d::open_own_regular(at("fifo").c_str(), O_WRONLY), -1);   // no reader: ENXIO, no wait
    EXPECT_LT(std::chrono::steady_clock::now() - before, test_wait::hang_net());   // a wait on the FIFO is for good: a net (1 s before)
    EXPECT_EQ(d::open_own_regular(at("dir").c_str(), O_RDONLY), -1);
    EXPECT_EQ(errno, EINVAL);
    EXPECT_EQ(d::open_own_regular(at("missing").c_str(), O_RDONLY), -1);
    EXPECT_EQ(errno, ENOENT);
    // a hard link to one of the user's own files: two names, refused (final
    // review of P12, finding 1: the rest of a download was appended to it)
    ASSERT_EQ(::link(at("victim").c_str(), at("hard").c_str()), 0);
    EXPECT_EQ(d::open_own_regular(at("hard").c_str(), O_WRONLY | O_APPEND), -1);
    EXPECT_EQ(errno, EPERM);
    EXPECT_EQ(d::open_own_regular(at("victim").c_str(), O_RDONLY), -1);   // either name
    EXPECT_EQ(errno, EPERM);
    ASSERT_EQ(::unlink(at("hard").c_str()), 0);
    int one = d::open_own_regular(at("victim").c_str(), O_RDONLY);   // one name again: taken
    ASSERT_GE(one, 0);
    ::close(one);
    EXPECT_EQ(io::read_text(at("victim")).value(), "victim");
    int fd = d::open_own_regular(at("own").c_str(), O_WRONLY | O_APPEND);
    ASSERT_GE(fd, 0);
    EXPECT_FALSE(::fcntl(fd, F_GETFL) & O_NONBLOCK);   // taken off again
    EXPECT_TRUE(::fcntl(fd, F_GETFD) & FD_CLOEXEC);
    EXPECT_EQ(::write(fd, "+", 1), 1);
    ::close(fd);
    EXPECT_EQ(io::read_text(at("own")).value(), "own+");
    // create_fresh over the link: the link removed, the victim untouched
    fd = d::create_fresh(at("link").c_str());
    ASSERT_GE(fd, 0);
    EXPECT_EQ(::write(fd, "fresh", 5), 5);
    ::close(fd);
    EXPECT_EQ(io::read_text(at("victim")).value(), "victim");
    EXPECT_TRUE(io::lstat(at("link")).value().is_regular());
    // over the FIFO: no wait, a regular file in its place
    fd = d::create_fresh(at("fifo").c_str(), 0600);
    ASSERT_GE(fd, 0);
    ::close(fd);
    EXPECT_TRUE(io::lstat(at("fifo")).value().is_regular());
    // over a file: emptied; a name that is missing: made; a directory: refused
    fd = d::create_fresh(at("own").c_str());
    ASSERT_GE(fd, 0);
    ::close(fd);
    EXPECT_EQ(io::read_text(at("own")).value(), "");
    fd = d::create_fresh(at("new").c_str());
    ASSERT_GE(fd, 0);
    ::close(fd);
    EXPECT_EQ(d::create_fresh(at("dir").c_str()), -1);
    EXPECT_TRUE(io::lstat(at("dir")).value().is_directory());
}

// lock_file, unlock and map hold the descriptor for their calls now: a
// closed file is errc::closed, an empty handle too; a lock taken and given
// back works as before. A regression test only: it passes on the old code
// too (its fd() < 0 path also said errc::closed); the race of io-slog 19
// (a close beside the call, the number reused) cannot be made to happen
// on demand
TEST_F(IoFilesSafety_Tests, LockAndMapOfAClosedFile) {
    ASSERT_TRUE(io::write_file(at("f"), "data"));
    io::file f = io::open(at("f"), io::open_flags::read | io::open_flags::write).value();
    {
        auto l = io::lock_file(f);
        ASSERT_TRUE(l) << l.error().message();
        auto m = io::map(f);
        ASSERT_TRUE(m) << m.error().message();
        EXPECT_EQ(m->size(), 4u);
        ASSERT_TRUE(f.close());
        auto u = l->unlock();   // the file closed under the guard: its lock went with it
        ASSERT_FALSE(u);
        EXPECT_EQ(u.error().code(), io::errc::closed);
        EXPECT_TRUE(l->unlock());   // once
    }
    auto locked = io::lock_file(f);
    ASSERT_FALSE(locked);
    EXPECT_EQ(locked.error().code(), io::errc::closed);
    auto mapped = io::map(f);
    ASSERT_FALSE(mapped);
    EXPECT_EQ(mapped.error().code(), io::errc::closed);
    auto spawned = sgcl::async::spawn(io::async_lock_file(f, {.timeout = 10ms}));
    auto& later = spawned.wait();   // a guard's result: referenced, not copied
    ASSERT_FALSE(later);
    EXPECT_EQ(later.error().code(), io::errc::closed);
}

// shared_memory::open of the user's own object maps it (another user's,
// refused with EACCES, cannot be made by one user: a code check). A
// regression test only: the own user's path passes on the old code too
TEST_F(IoFilesSafety_Tests, SharedMemoryOfOnesOwn) {
    const string name(std::string("sgcl-p12-") + std::to_string(::getpid()));
    (void)io::shared_memory::remove(name);
    auto made = io::shared_memory::create(name, 65536);   // whole pages of 4 and 16 KB: macOS rounds the object up to its page
    ASSERT_TRUE(made) << made.error().message();
    auto opened = io::shared_memory::open(name);
    ASSERT_TRUE(opened) << opened.error().message();
    EXPECT_EQ(opened->size(), 65536u);
    EXPECT_TRUE(io::shared_memory::remove(name));
}

#endif
