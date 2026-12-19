//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// io::copy_dir: a tree copied with its links, modes and times, both ways it
// is made on macOS (clonefile into a path that is free, the walk into one
// that exists), checked against the source by a walk of both and against
// cp -R's oracle where it applies.
#if !defined(_WIN32)

#include <tests/types.h>
#include <tests/io/capped_command.h>
#include <tests/common/temp_dir.h>
#include <tests/helper_path.h>

#include <chrono>
#include <cstdio>
#include <fcntl.h>
#include <iterator>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include <vector>

#include <src/io/detail/sys_fs.h>   // set_mode_and_times_refused called (the library's, DESIGN 571)

namespace {
    namespace io = sgcl::io;
    namespace async = sgcl::async;
    using sgcl::string;
    using namespace std::chrono_literals;

    struct IoCopyDir_Tests : testing::Test {
        std::string _dir;

        void SetUp() override {
            _dir = io::make_temp_dir(sgcl_test::temp_root_str(), "sgcl-copydir-*").value().str();
        }

        void TearDown() override {
            // a read-only directory of a copy made writable to be removed
            (void)io::walk_dir(dir(), [](const io::directory_entry& e, const sgcl::optional<io::error>&) {
                if (e.is_directory()) {
                    (void)io::chmod(e.path, io::permissions(0755));
                }
                return io::walk_action::next;
            });
            io::remove_all(dir());
        }

        string dir() const {
            return string(_dir);
        }

        string at(const std::string& name) const {
            return io::path::join(dir(), string(name));
        }

        // a tree of everything copy_dir keeps: files of modes, an empty and
        // a read-only directory, links relative, absolute and dangling,
        // times in the past
        void make_tree(const std::string& root) {
            ASSERT_TRUE(io::mkdir_all(at(root + "/sub/deeper")));
            ASSERT_TRUE(io::mkdir(at(root + "/empty")));
            ASSERT_TRUE(io::write_file(at(root + "/a.txt"), "alpha", io::permissions(0644)));
            ASSERT_TRUE(io::write_file(at(root + "/run.sh"), "#!/bin/sh\n", io::permissions(0755)));
            ASSERT_TRUE(io::write_file(at(root + "/sub/b.bin"), std::string(100000, 'b').c_str(), io::permissions(0600)));
            ASSERT_TRUE(io::write_file(at(root + "/sub/deeper/c"), "", io::permissions(0640)));
            ASSERT_TRUE(io::symlink("a.txt", at(root + "/link")));
            ASSERT_TRUE(io::symlink("/etc/hosts", at(root + "/absolute")));
            ASSERT_TRUE(io::symlink("no-such-target", at(root + "/dangling")));
            ASSERT_TRUE(io::symlink("sub", at(root + "/dirlink")));
            ASSERT_TRUE(io::mkdir(at(root + "/readonly")));
            ASSERT_TRUE(io::write_file(at(root + "/readonly/r"), "r"));
            ASSERT_TRUE(io::chmod(at(root + "/readonly"), io::permissions(0555)));
            const auto past = io::file_time(std::chrono::seconds(1500000000)) + std::chrono::nanoseconds(123456789);
            for (const char* p : {"/a.txt", "/sub/b.bin", "/sub/deeper/c", "/sub/deeper", "/sub", "/empty", "/readonly"}) {
                ASSERT_TRUE(io::set_modified(at(root + p), past)) << p;
            }
        }

        // what a path is: its type, mode, size, time, the bytes or the
        // link's text, recursively, as text to compare
        std::string describe(const string& p, bool times = true) {
            std::string out;
            describe_into(p, "", out, times);
            return out;
        }

        void describe_into(const string& root, const std::string& rel, std::string& out, bool times) {
            const string p = rel.empty() ? root : io::path::join(root, string(rel));
            struct ::stat st;
            ASSERT_EQ(::lstat(p.c_str(), &st), 0) << p.str();
            out += rel + " mode=" + std::to_string(st.st_mode);
#if defined(__APPLE__)
            if (times && !S_ISLNK(st.st_mode)) {
                out += " mtime=" + std::to_string(st.st_mtimespec.tv_sec) + "." + std::to_string(st.st_mtimespec.tv_nsec);
            }
#else
            if (times && !S_ISLNK(st.st_mode)) {
                out += " mtime=" + std::to_string(st.st_mtim.tv_sec) + "." + std::to_string(st.st_mtim.tv_nsec);
            }
#endif
            if (S_ISLNK(st.st_mode)) {
                out += " -> " + std::string(io::read_link(p).value().as_string_view());
            } else if (S_ISREG(st.st_mode)) {
                std::string text(io::read_text(p).value().as_string_view());
                out += " size=" + std::to_string(text.size()) + " " + (text.size() <= 32 ? text : text.substr(0, 8) + "..." + text.substr(text.size() - 8));
            }
            out += "\n";
            if (S_ISDIR(st.st_mode)) {
                sgcl::vector<io::directory_entry> entries = io::read_dir(p).value();   // held: a range over value() of a temporary would dangle
                for (auto& e : entries) {
                    describe_into(root, rel.empty() ? std::string(e.name.as_string_view()) : rel + "/" + std::string(e.name.as_string_view()), out, times);
                }
            }
        }
    };
}

TEST_F(IoCopyDir_Tests, ATreeAsItWas) {
    make_tree("src");
    ASSERT_TRUE(io::copy_dir(at("src"), at("dst")));
    EXPECT_EQ(describe(at("dst")), describe(at("src")));
}

TEST_F(IoCopyDir_Tests, ATreeAsItWasByTheWalk) {
    // a destination that exists: the walk, not clonefile
    make_tree("src");
    ASSERT_TRUE(io::mkdir(at("dst")));
    ASSERT_TRUE(io::copy_dir(at("src"), at("dst")));
    EXPECT_EQ(describe(at("dst")), describe(at("src")));
}

TEST_F(IoCopyDir_Tests, IntoATreeThatHasFiles) {
    make_tree("src");
    ASSERT_TRUE(io::mkdir_all(at("dst/sub")));
    ASSERT_TRUE(io::write_file(at("dst/other"), "stays"));
    ASSERT_TRUE(io::write_file(at("dst/a.txt"), "in the way"));
    auto r = io::copy_dir(at("src"), at("dst"));
    ASSERT_FALSE(r);
    EXPECT_TRUE(r.error().is_exists()) << r.error().message();
    EXPECT_EQ(io::read_text(at("dst/a.txt")).value(), "in the way");
    ASSERT_TRUE(io::copy_dir(at("src"), at("dst"), {.overwrite = true}));
    EXPECT_EQ(io::read_text(at("dst/a.txt")).value(), "alpha");
    EXPECT_EQ(io::read_text(at("dst/other")).value(), "stays");
    ASSERT_TRUE(io::remove(at("dst/other")));
    ASSERT_TRUE(io::set_modified(at("dst"), io::stat(at("src")).value().modified));   // the remove just now changed it
    EXPECT_EQ(describe(at("dst")), describe(at("src")));
}

TEST_F(IoCopyDir_Tests, ADirectoryInTheWayOfAFile) {
    ASSERT_TRUE(io::mkdir(at("src")));
    ASSERT_TRUE(io::write_file(at("src/x"), "file"));
    ASSERT_TRUE(io::mkdir_all(at("dst/x")));
    auto r = io::copy_dir(at("src"), at("dst"), {.overwrite = true});
    ASSERT_FALSE(r);
    EXPECT_TRUE(r.error().is_exists());
}

TEST_F(IoCopyDir_Tests, LinksFollowed) {
    make_tree("src");
    ASSERT_TRUE(io::remove(at("src/dangling")));
    ASSERT_TRUE(io::copy_dir(at("src"), at("dst"), {.follow_links = true}));
    EXPECT_TRUE(io::lstat(at("dst/link")).value().is_regular());
    EXPECT_EQ(io::read_text(at("dst/link")).value(), "alpha");
    EXPECT_TRUE(io::lstat(at("dst/dirlink")).value().is_directory());
    EXPECT_EQ(io::read_text(at("dst/dirlink/deeper/c")).value(), "");
    EXPECT_TRUE(io::lstat(at("dst/absolute")).value().is_regular());
    // a dangling link has nothing to follow
    ASSERT_TRUE(io::symlink("nowhere", at("src/dangling")));
    auto r = io::copy_dir(at("src"), at("dst2"), {.follow_links = true});
    ASSERT_FALSE(r);
    EXPECT_TRUE(r.error().is_not_found());
}

TEST_F(IoCopyDir_Tests, NotADirectory) {
    ASSERT_TRUE(io::write_file(at("file"), "x"));
    auto r = io::copy_dir(at("file"), at("dst"));
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), std::errc::not_a_directory);
    auto missing = io::copy_dir(at("missing"), at("dst"));
    ASSERT_FALSE(missing);
    EXPECT_TRUE(missing.error().is_not_found());
    EXPECT_EQ(missing.error().op(), "copy_dir");
    // a link to a directory is copied only when links are followed
    ASSERT_TRUE(io::mkdir(at("real")));
    ASSERT_TRUE(io::symlink("real", at("alias")));
    EXPECT_FALSE(io::copy_dir(at("alias"), at("dst")));
    EXPECT_TRUE(io::copy_dir(at("alias"), at("dst"), {.follow_links = true}));
}

TEST_F(IoCopyDir_Tests, IntoItself) {
    make_tree("src");
    for (const char* to : {"src", "src/inner", "src/sub/new", "src/./x", "src/../src/y"}) {
        auto r = io::copy_dir(at("src"), at(to));
        ASSERT_FALSE(r) << to;
        EXPECT_EQ(r.error().code(), std::errc::invalid_argument) << to;
    }
    // a sibling whose name begins with the source's is no copy into it
    EXPECT_TRUE(io::copy_dir(at("src"), at("src2")));
}

TEST_F(IoCopyDir_Tests, ASpecialFileStopsTheCopy) {
    ASSERT_TRUE(io::mkdir(at("src")));
    ASSERT_EQ(::mkfifo(at("src/fifo").c_str(), 0600), 0);
    for (bool exists : {false, true}) {
        if (exists) {
            ASSERT_TRUE(io::mkdir(at("dst")));
        }
        auto r = io::copy_dir(at("src"), at("dst"));
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code(), std::errc::not_supported) << exists;
        EXPECT_EQ(r.error().path(), at("src/fifo"));
        ASSERT_TRUE(io::remove_all(at("dst")));
    }
}

TEST_F(IoCopyDir_Tests, AnEmptyDirectory) {
    ASSERT_TRUE(io::mkdir(at("src"), io::permissions(0700)));
    ASSERT_TRUE(io::copy_dir(at("src"), at("dst")));
    EXPECT_TRUE(io::read_dir(at("dst")).value().empty());
    EXPECT_EQ(io::stat(at("dst")).value().mode & io::permissions::all, io::permissions(0700));
}

TEST_F(IoCopyDir_Tests, AsCpCopies) {
    // cp -Rp keeps modes, times and links as copy_dir does
    make_tree("src");
    ASSERT_TRUE(io::copy_dir(at("src"), at("ours")));
    io::command cp = io_capped::command(io_capped::query_cap, "cp", "-Rp", at("src"), at("theirs"));
    const auto copied = cp.run();
    ASSERT_FALSE(io_capped::dropped(cp, io_capped::query_cap));
    ASSERT_TRUE(copied);
    EXPECT_EQ(describe(at("ours")), describe(at("theirs")));
}

TEST_F(IoCopyDir_Tests, SmallAndLargeFilesByTheWalk) {
    // the walk copies a file of up to 1 MiB by its descriptors and a larger
    // one by the system's copy: both whole, their modes and times kept,
    // read-only ones too; a link in the way replaced, not its target
    ASSERT_TRUE(io::mkdir(at("src")));
    std::string big(3 * 1024 * 1024 + 7, '\0');
    for (size_t i = 0; i < big.size(); ++i) {
        big[i] = char('a' + i % 26);
    }
    std::string edge(1024 * 1024, 'e');
    ASSERT_TRUE(io::write_file(at("src/big"), big.c_str(), io::permissions(0640)));
    ASSERT_TRUE(io::write_file(at("src/edge"), edge.c_str(), io::permissions(0600)));
    ASSERT_TRUE(io::write_file(at("src/edge1"), (edge + "1").c_str(), io::permissions(0600)));
    ASSERT_TRUE(io::write_file(at("src/ro"), "read only", io::permissions(0400)));
    const auto past = io::file_time(std::chrono::seconds(1400000000)) + std::chrono::nanoseconds(5000);
    for (const char* p : {"src/big", "src/edge", "src/edge1", "src/ro"}) {
        ASSERT_TRUE(io::set_modified(at(p), past));
    }
    ASSERT_TRUE(io::mkdir(at("dst")));
    ASSERT_TRUE(io::write_file(at("target"), "untouched"));
    ASSERT_TRUE(io::symlink(at("target"), at("dst/ro")));
    auto refused = io::copy_dir(at("src"), at("dst"));
    ASSERT_FALSE(refused);
    EXPECT_TRUE(refused.error().is_exists());
    ASSERT_TRUE(io::copy_dir(at("src"), at("dst"), {.overwrite = true}));
    EXPECT_EQ(io::read_text(at("target")).value(), "untouched");
    EXPECT_TRUE(io::lstat(at("dst/ro")).value().is_regular());
    EXPECT_EQ(describe(at("dst")), describe(at("src")));
    // and again over the copy: every file replaced
    ASSERT_TRUE(io::copy_dir(at("src"), at("dst"), {.overwrite = true}));
    EXPECT_EQ(describe(at("dst")), describe(at("src")));
}

TEST_F(IoCopyDir_Tests, EveryModeAndBothTimesByTheWalk) {
    // the walk sets a small file's mode and both its times on the new
    // descriptor (one fsetattrlist on macOS): every permission the owner
    // can read the source under (the 256 modes with 0400), each with an
    // access time apart from its modification time, as the source had them
    // before the copy read it (a read may move the source's access time) and
    // as cp -Rp copies the mode and the modification time; a directory that
    // exists merged into, given the source's mode and time
    struct Times {
        long long accessed_sec, accessed_nsec, modified_sec, modified_nsec;
        bool operator==(const Times&) const = default;
    };
    auto times_of = [](const struct ::stat& st) {
#if defined(__APPLE__)
        return Times{st.st_atimespec.tv_sec, st.st_atimespec.tv_nsec, st.st_mtimespec.tv_sec, st.st_mtimespec.tv_nsec};
#else
        return Times{st.st_atim.tv_sec, st.st_atim.tv_nsec, st.st_mtim.tv_sec, st.st_mtim.tv_nsec};
#endif
    };
    ASSERT_TRUE(io::mkdir(at("src")));
    std::vector<std::pair<mode_t, Times>> before;
    for (unsigned m = 0400; m <= 0777; ++m) {
        char name[16];
        std::snprintf(name, sizeof name, "src/m%03o", m);
        ASSERT_TRUE(io::write_file(at(name), name));
        ASSERT_EQ(::chmod(at(name).c_str(), mode_t(m)), 0);
        struct timespec times[2] = {{1400000000 + time_t(m), 111111111}, {1500000000 + time_t(m), long(m) * 1000 + 7}};
        ASSERT_EQ(::utimensat(AT_FDCWD, at(name).c_str(), times, 0), 0);
        struct ::stat st;
        ASSERT_EQ(::lstat(at(name).c_str(), &st), 0);
        ASSERT_EQ(st.st_mode & 07777, m);
        before.emplace_back(st.st_mode, times_of(st));
    }
    ASSERT_TRUE(io::set_modified(at("src"), io::file_time(std::chrono::seconds(1300000000))));
    ASSERT_TRUE(io::mkdir(at("ours"), io::permissions(0700)));
    ASSERT_TRUE(io::copy_dir(at("src"), at("ours")));
    io::command cp = io_capped::command(io_capped::query_cap, "cp", "-Rp", at("src"), at("theirs"));
    const auto copied = cp.run();
    ASSERT_FALSE(io_capped::dropped(cp, io_capped::query_cap));
    ASSERT_TRUE(copied);
    for (unsigned m = 0400; m <= 0777; ++m) {
        char name[16];
        std::snprintf(name, sizeof name, "m%03o", m);
        struct ::stat ours, theirs;
        ASSERT_EQ(::lstat(io::path::join(at("ours"), string(name)).c_str(), &ours), 0);
        ASSERT_EQ(::lstat(io::path::join(at("theirs"), string(name)).c_str(), &theirs), 0);
        EXPECT_EQ(ours.st_mode, before[m - 0400].first) << name;
        EXPECT_EQ(ours.st_mode, theirs.st_mode) << name;
        EXPECT_EQ(times_of(ours), before[m - 0400].second) << name;
        EXPECT_EQ(times_of(ours).modified_sec, times_of(theirs).modified_sec) << name;
        EXPECT_EQ(io::read_text(io::path::join(at("ours"), string(name))).value(), "src/" + std::string(name)) << name;
    }
    EXPECT_EQ(describe(at("ours")), describe(at("src")));
}

#if defined(__APPLE__)
// Where a volume refuses fsetattrlist(2) — ENOTSUP, the call not supported
// by its format, or EINVAL, an attribute it cannot set (setattrlist(2)) —
// the walk sets the mode and the times by fchmod and futimens; any other
// refusal stands, with its errno. No volume that refuses the call can be
// mounted here (APFS, HFS+, FAT and exFAT take it), so the refusal is
// handed to the walk's own answer to it, on a file of this volume, and the
// mode and the times read back by fstat
TEST_F(IoCopyDir_Tests, TheModeAndTimesWhereTheVolumeRefusesTheCombinedCall) {
    const string path = at("f");
    const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
    ASSERT_GE(fd, 0);
    struct ::stat want;
    ASSERT_EQ(::fstat(fd, &want), 0);
    struct ::stat got;
    auto check = [&](mode_t mode) {
        ASSERT_EQ(::fstat(fd, &got), 0);
        EXPECT_EQ(got.st_mode & 07777, mode);
        EXPECT_EQ(got.st_atimespec.tv_sec, want.st_atimespec.tv_sec);
        EXPECT_EQ(got.st_atimespec.tv_nsec, want.st_atimespec.tv_nsec);
        EXPECT_EQ(got.st_mtimespec.tv_sec, want.st_mtimespec.tv_sec);
        EXPECT_EQ(got.st_mtimespec.tv_nsec, want.st_mtimespec.tv_nsec);
    };
    want.st_atimespec = {1400000000, 111111111};
    want.st_mtimespec = {1500000000, 222222222};
    EXPECT_TRUE(io::detail::set_mode_and_times_refused(fd, 0751, want, ENOTSUP));
    check(0751);
    want.st_atimespec = {1400000001, 333333333};
    want.st_mtimespec = {1500000001, 444444444};
    EXPECT_TRUE(io::detail::set_mode_and_times_refused(fd, 0604, want, EINVAL));
    check(0604);
    struct ::stat other = want;   // another refusal stands: nothing set
    other.st_atimespec = {1, 0};
    other.st_mtimespec = {2, 0};
    for (int refused : {EIO, EPERM, EACCES}) {
        errno = 0;
        EXPECT_FALSE(io::detail::set_mode_and_times_refused(fd, 0777, other, refused)) << refused;
        EXPECT_EQ(errno, refused);
        check(0604);
    }
    ASSERT_EQ(::close(fd), 0);
    errno = 0;   // the two calls failing in their turn: false, their errno
    EXPECT_FALSE(io::detail::set_mode_and_times_refused(-1, 0644, want, ENOTSUP));
    EXPECT_EQ(errno, EBADF);
}

// The whole walk on such a volume: a child (io/refused_setattr/copy_child.cpp)
// copies a tree into a directory that exists with fsetattrlist interposed
// by a function that sets nothing and fails (io/refused_setattr/refuse.cpp,
// DYLD_INSERT_LIBRARIES): with ENOTSUP or EINVAL every file gets its mode
// and both times by fchmod and futimens, and the call is asked once a walk,
// not again a file; with another errno the copy fails with it, after the
// one call
TEST_F(IoCopyDir_Tests, TheWalkOnAVolumeThatRefusesTheCombinedCall) {
    struct Times {
        long long accessed_sec, accessed_nsec, modified_sec, modified_nsec;
        bool operator==(const Times&) const = default;
    };
    auto times_of = [](const struct ::stat& st) {
        return Times{st.st_atimespec.tv_sec, st.st_atimespec.tv_nsec, st.st_mtimespec.tv_sec, st.st_mtimespec.tv_nsec};
    };
    constexpr unsigned Modes[] = {0400, 0444, 0600, 0604, 0640, 0644, 0700, 0711, 0751, 0755, 0777, 0500};
    ASSERT_TRUE(io::mkdir(at("src")));
    std::vector<std::pair<mode_t, Times>> before;
    // the sources' times set again before each copy: a copy's read may move a source's access time
    auto set_times = [&] {
        before.clear();
        for (unsigned m : Modes) {
            char name[16];
            std::snprintf(name, sizeof name, "src/m%03o", m);
            struct timespec times[2] = {{1400000000 + time_t(m), 111111111}, {1500000000 + time_t(m), long(m) * 1000 + 7}};
            ASSERT_EQ(::utimensat(AT_FDCWD, at(name).c_str(), times, 0), 0);
            struct ::stat st;
            ASSERT_EQ(::lstat(at(name).c_str(), &st), 0);
            before.emplace_back(st.st_mode, times_of(st));
        }
    };
    for (unsigned m : Modes) {
        char name[16];
        std::snprintf(name, sizeof name, "src/m%03o", m);
        ASSERT_TRUE(io::write_file(at(name), name));
        ASSERT_EQ(::chmod(at(name).c_str(), mode_t(m)), 0);
    }
    auto run = [&](const char* refused, const std::string& to) -> std::string {
        // under the tests' time cap (DESIGN 1604): the interposed library
        // set for the program by the wrapper (capped_arguments' variables),
        // since /usr/bin/perl's loader drops DYLD_* from its own
        // environment; the whole environment the two variables, as before
        sgcl::vector<string> words;
        for (const std::string& w : sgcl_test::capped_arguments(io_capped::query_cap, {"DYLD_INSERT_LIBRARIES=" + std::string(helper_path(SGCL_IO_REFUSE_SETATTR))})) {
            words.push_back(string(w));
        }
        words.push_back(string(helper_path(SGCL_IO_COPY_CHILD)));
        words.push_back(at("src"));
        words.push_back(at(to));
        io::command child(string(sgcl_test::capped_perl()), std::move(words));
        child.env = sgcl::vector<sgcl::pair<string, string>>{{string("SGCL_TEST_REFUSE_ERRNO"), string(refused)}};
        auto out = child.output();
        io_capped::dropped(child, io_capped::query_cap);
        EXPECT_TRUE(out) << (out ? "" : out.error().message().str()) << child.captured_err.str();
        return out ? std::string(out->as_string_view()) : std::string();
    };
    for (int refused : {ENOTSUP, EINVAL}) {
        const std::string to = "dst" + std::to_string(refused);
        ASSERT_TRUE(io::mkdir(at(to)));
        set_times();
        EXPECT_EQ(run(std::to_string(refused).c_str(), to), "copied calls=1\n") << refused;
        for (size_t k = 0; k < std::size(Modes); ++k) {
            char name[16];
            std::snprintf(name, sizeof name, "m%03o", Modes[k]);
            struct ::stat st;
            ASSERT_EQ(::lstat(io::path::join(at(to), string(name)).c_str(), &st), 0) << name;
            EXPECT_EQ(st.st_mode, before[k].first) << name << " " << refused;
            EXPECT_EQ(times_of(st), before[k].second) << name << " " << refused;
        }
    }
    ASSERT_TRUE(io::mkdir(at("dsteio")));   // any other refusal stands
    EXPECT_EQ(run(std::to_string(EIO).c_str(), "dsteio"), "failed errno=" + std::to_string(EIO) + " calls=1\n");
}
#endif

TEST_F(IoCopyDir_Tests, TheTaskForm) {
    make_tree("src");
    auto t = [](string from, string to) -> async::task<bool> {
        auto r = co_await io::async_copy_dir(from, to, {.overwrite = true});
        co_return bool(r);
    };
    EXPECT_TRUE(async::spawn(t(at("src"), at("dst"))).wait());
    EXPECT_EQ(describe(at("dst")), describe(at("src")));
}

#endif
