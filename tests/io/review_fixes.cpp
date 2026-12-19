//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The defects of io's module review (DESIGN 997) whose tests compile on the
// code before the fixes and fail there (each its OLDCODE line): the read
// buffer of read_text_files at max_bytes' maximum (C1), a NUL inside a path
// (C2), the control bytes of an error's message (C3), glob and dir_fs on a
// simulated disk (C4), the descriptors of a follower and a watch let go of
// (C5), fs::space's link out of a dir_fs (D5). Every wait is on a condition
// with the hang net (RULES §7 "Under load"), never on a time.
#if !defined(_WIN32)

#include <tests/types.h>
#include <tests/common/eventually.h>
#include <tests/common/temp_dir.h>
#include <sgcl/async.h>
#include <sgcl/io.h>

#include <dirent.h>
#include <string>
#include <string_view>
#include <unistd.h>

namespace {
    namespace io = sgcl::io;
    namespace async = sgcl::async;
    using sgcl::string;
    using test_wait::eventually;

    // The descriptors the process holds: the entries of /dev/fd (the
    // listing's own among them, the same in every count)
    int descriptors() {
        int n = 0;
        DIR* d = ::opendir("/dev/fd");
        if (!d) {
            return -1;
        }
        while (::readdir(d)) {
            ++n;
        }
        ::closedir(d);
        return n;
    }

    // A path with a NUL inside: "<dir>/x" and "\0y" after it, which the
    // system would read as "<dir>/x"
    std::string with_nul(const std::string& path) {
        return path + std::string("\0y", 2);
    }
}

// C1: with max_bytes at the type's maximum, `room + 1` wrapped to 0, the
// buffer shrank to nothing and the read's span ran past it (SIGSEGV) for a
// file holding more than its stat said (a /proc file, a log appended to)
TEST(IoReviewFixes_Tests, AFileLargerThanItsStatAtTheLargestMaxBytes) {
    struct Grown {
        using families = sgcl::families<io::family::file_system>;

        sgcl::expected<io::file_info, io::error> stat(sgcl::string_view name) const {
            io::file_info i;
            i.name = string(name);
            i.type = name == "." ? io::file_type::directory : io::file_type::regular;
            i.size = 0;   // as /proc says
            return i;
        }

        sgcl::expected<sgcl::vector<io::directory_entry>, io::error> read_dir(sgcl::string_view name) const {
            sgcl::vector<io::directory_entry> v;
            if (name == ".") {
                io::directory_entry e;
                e.name = string("a.txt");
                e.path = string("a.txt");
                e.type = io::file_type::regular;
                v.push_back(e);
            }
            return v;
        }

        sgcl::expected<sgcl::vector<sgcl::byte>, io::error> read_file(sgcl::string_view) const {
            return sgcl::vector<sgcl::byte>(300, sgcl::byte('x'));
        }
    };
    io::fs tree(Grown{});
    for (uint64_t max : {UINT64_MAX, UINT64_MAX - 1, uint64_t(1) << 63}) {
        auto r = io::read_text_files(tree, "*.txt", {.max_files = 10, .max_bytes = max});
        ASSERT_TRUE(r) << r.error().message();
        ASSERT_EQ(r->size(), 1u);
        EXPECT_EQ(r->begin()->second.size(), 300u);
    }
    // the limit itself still holds for a file grown past it
    auto small = io::read_text_files(tree, "*.txt", {.max_files = 10, .max_bytes = 299});
    ASSERT_FALSE(small);
    EXPECT_EQ(small.error().code(), io::errc::limit_exceeded);
}

// C2: a NUL inside a path ended it for the system: io::remove("x\0y")
// removed "x", write_file and copy_file overwrote it. Refused before any
// call of the system, with the error io::fs answers such a name
TEST(IoReviewFixes_Tests, APathWithANulInsideIsRefused) {
    sgcl_test::TempDir dir("sgcl-nul");
    const std::string x = dir.str() + "/x";
    const std::string other = dir.str() + "/other";
    ASSERT_TRUE(io::write_file(x, "keep"));
    ASSERT_TRUE(io::write_file(other, "other"));
    const std::string bad = with_nul(x);
    const std::string_view v(bad);
    auto refused = [&](const auto& r, const char* what) {
        EXPECT_FALSE(r) << what;
        if (!r) {
            EXPECT_EQ(r.error().code(), io::errc::invalid_path) << what << ": " << r.error().message();
        }
        auto kept = io::read_text(x);
        ASSERT_TRUE(kept) << what;
        EXPECT_EQ(*kept, "keep") << what;
    };
    refused(io::remove(v), "remove");
    refused(io::write_file(v, std::string_view("overwritten")), "write_file");
    refused(io::write_file(v, std::string_view("overwritten"), {.atomic = true}), "write_file atomic");
    refused(io::append_file(v, std::string_view("more")), "append_file");
    refused(io::open(string(v)), "open");
    refused(io::open(string(v), io::open_flags::write | io::open_flags::truncate), "open to write");
    refused(io::create(string(v)), "create");
    refused(io::stat(v), "stat");
    refused(io::lstat(v), "lstat");
    refused(io::read_file(v), "read_file");
    refused(io::read_text(v), "read_text");
    refused(io::rename(v, other + "2"), "rename from");
    refused(io::rename(other, v), "rename to");
    refused(io::copy_file(v, other + "3"), "copy_file from");
    refused(io::copy_file(other, v), "copy_file to");
    refused(io::chmod(v, io::permissions(0600)), "chmod");
    refused(io::symlink(other, v), "symlink");
    refused(io::link(other, v), "link");
    refused(io::read_link(v), "read_link");
    refused(io::mkdir(v), "mkdir");
    refused(io::remove_all(v), "remove_all");
    refused(io::read_dir(v), "read_dir");
    refused(io::dir_fs(v), "dir_fs");
    EXPECT_FALSE(io::exists(v));
    EXPECT_TRUE(io::exists(x));
    // the other file too stayed as it was
    auto o = io::read_text(other);
    ASSERT_TRUE(o);
    EXPECT_EQ(*o, "other");
}

// C3: message() wrote the path's bytes raw: CR, LF and ESC reached a log or
// a terminal. Now \xHH, in the message alone; path() stays the bytes given.
// What is escaped is core's escape_controls' set (DESIGN 1036)
TEST(IoReviewFixes_Tests, AnErrorMessageEscapesWhatIsNotPrintable) {
    const std::string_view raw("a\nb\x1b[31m\xff\x7f~");
    io::error e(io::errc::closed, "read", string(raw));
    const std::string text = io::make_error_code(io::errc::closed).message();
    EXPECT_EQ(e.message(), "read a\\x0Ab\\x1B[31m\\xFF\\x7F~: " + text);
    EXPECT_EQ(e.path(), raw);
    // an operation's text too, and a printable path kept as it is
    EXPECT_EQ(io::error(io::errc::closed, "op\t", string("p q")).message(), "op\\x09 p q: " + text);
    // valid UTF-8 kept, readable: "zolw" with its Polish letters (RULES 4
    // "Errors" as DESIGN 1050 has it, core's escape_controls, DESIGN 1036).
    // The form of DESIGN 1034, every byte outside printable ASCII as \xHH
    // ("read \xC5\xBC\xC3\xB3\xC5\x82w"), is replaced; what a terminal or
    // a log acts on is escaped still: a C1 control (CSI, U+009B), U+2028,
    // U+2029, the bidirectional controls U+202E and U+2066, each byte of its
    // UTF-8 as \xHH; DEL too
    EXPECT_EQ(io::error(io::errc::closed, "read", string("\xC5\xBC\xC3\xB3\xC5\x82w")).message(), "read \xC5\xBC\xC3\xB3\xC5\x82w: " + text);
    EXPECT_EQ(io::error(io::errc::closed, "read", string("a\xC2\x9B" "b\xE2\x80\xA8" "c\xE2\x80\xA9" "d\xE2\x80\xAE" "e\xE2\x81\xA6" "f\x7F")).message(),
              "read a\\xC2\\x9Bb\\xE2\\x80\\xA8c\\xE2\\x80\\xA9d\\xE2\\x80\\xAEe\\xE2\\x81\\xA6f\\x7F: " + text);
    // the system's errors and those of io::fs alike
    auto s = io::stat("no\nsuch\x1b file");
    ASSERT_FALSE(s);
    EXPECT_EQ(s.error().message().as_string_view().find('\n'), std::string_view::npos);
    EXPECT_NE(s.error().message().as_string_view().find("no\\x0Asuch\\x1B file"), std::string_view::npos);
    io::fs t = io::memory_fs();
    auto r = t.read_file("a\nb");
    ASSERT_FALSE(r);
    EXPECT_NE(r.error().message().as_string_view().find("a\\x0Ab"), std::string_view::npos);
}

// C4: on a simulated disk glob listed the real disk (0 of the files
// read_dir saw) and dir_fs resolved its root on the real disk and looked
// on the simulated one (ENOENT for /tmp, which both have). glob now lists
// through read_dir's path; dir_fs, a tree by descriptors of the real disk,
// is refused (ENOTSUP), never half of it on each
TEST(IoReviewFixes_Tests, GlobAndDirFsOnASimulatedDisk) {
    io::simulated_disk disk;
    disk.install();
    ASSERT_TRUE(io::mkdir_all("/tmp/sgcl-sim-probe/sub"));
    ASSERT_TRUE(io::write_file("/tmp/sgcl-sim-probe/x.txt", "simulated"));
    ASSERT_TRUE(io::write_file("/tmp/sgcl-sim-probe/y.txt", "simulated"));
    ASSERT_TRUE(io::write_file("/tmp/sgcl-sim-probe/sub/z.txt", "simulated"));
    auto listed = io::read_dir("/tmp/sgcl-sim-probe");
    ASSERT_TRUE(listed);
    EXPECT_EQ(listed->size(), 3u);
    auto g = io::glob("/tmp/sgcl-sim-probe/*.txt");
    ASSERT_TRUE(g) << g.error().message();
    ASSERT_EQ(g->size(), 2u);
    EXPECT_EQ((*g)[0], "/tmp/sgcl-sim-probe/x.txt");
    EXPECT_EQ((*g)[1], "/tmp/sgcl-sim-probe/y.txt");
    auto deep = io::glob("/tmp/sgcl-sim-probe/**/*.txt");
    ASSERT_TRUE(deep) << deep.error().message();
    EXPECT_EQ(deep->size(), 3u);
    auto literal = io::glob("/tmp/sgcl-sim-probe/sub");
    ASSERT_TRUE(literal);
    EXPECT_EQ(literal->size(), 1u);
    auto p = io::path::glob("/tmp/sgcl-sim-probe/*.txt");
    ASSERT_TRUE(p) << p.error().message();
    EXPECT_EQ(p->size(), 2u);
    auto p2 = io::path::glob("/tmp/sgcl-sim-probe/s*/z.txt");
    ASSERT_TRUE(p2);
    EXPECT_EQ(p2->size(), 1u);
    for (const char* root : {"/tmp/sgcl-sim-probe", "/tmp"}) {
        auto t = io::dir_fs(root);
        ASSERT_FALSE(t) << root;
        EXPECT_EQ(t.error().code(), std::errc::not_supported) << root << ": " << t.error().message();
    }
    disk.uninstall();
}

// C2 in exec (review round 1, R2): command::start answered a NUL in the
// program's path, its directory or argv0 with invalid_argument, look_path a
// NUL in the name with not_found; both now answer invalid_path, as every io
// function that hands a path to the system. A NUL in an argument or the
// environment is text, not a path: invalid_argument as before
TEST(IoReviewFixes_Tests, ExecRefusesANulInAPathAsInvalidPath) {
    auto looked = io::look_path(string(std::string("sh\0x", 4)));
    ASSERT_FALSE(looked);
    EXPECT_EQ(looked.error().code(), io::errc::invalid_path);
    auto start = [](io::command& c) -> std::error_code {
        auto r = c.run();
        EXPECT_FALSE(c.process);
        return r ? std::error_code() : r.error().code();
    };
    io::command named(string(std::string("/bin/sh\0x", 9)), "-c", "true");
    EXPECT_EQ(start(named), io::errc::invalid_path) << "path";
    io::command in_dir("/bin/sh", "-c", "true");
    in_dir.dir = string(std::string("/tmp\0x", 6));
    EXPECT_EQ(start(in_dir), io::errc::invalid_path) << "dir";
    io::command zero("/bin/sh", "-c", "true");
    zero.argv0 = string(std::string("a\0", 2));
    EXPECT_EQ(start(zero), io::errc::invalid_path) << "argv0";
    io::command arg("/bin/echo", string(std::string("a\0b", 3)));
    EXPECT_EQ(start(arg), std::errc::invalid_argument) << "argument";
}

// C5 (a): a follower dropped without close() kept its io::watch (its
// directory's descriptors) for the life of the process: 32 followers took
// 4 -> 453 descriptors in this test's run on the old code (the count
// depends on the path's depth). The state now requests its stop when the collector
// finds it unreachable, and the watch's task ends with it
TEST(IoReviewFixes_Tests, AFollowerDroppedWithoutCloseLetsGoOfItsWatch) {
    sgcl_test::TempDir dir("sgcl-follow-drop");
    const string p = io::path::join(string(dir.str()), "app.log");
    ASSERT_TRUE(io::write_file(p, "x\n"));
    const int before = descriptors();
    off_frame([&] {
        for (int i = 0; i < 32; ++i) {
            off_frame([&] {
                auto f = io::follow(p);
                ASSERT_TRUE(f) << f.error().message();
            });
        }
    });
    // each watch holds several descriptors (FSEvents': one a directory
    // above the watched one): 32 dropped and kept would be hundreds
    EXPECT_TRUE(eventually([&] {
        sgcl::collector::force_collect(true);
        return descriptors() <= before + 4;
    })) << "descriptors " << before << " -> " << descriptors();
}

// C5 (b): close() only requested the stop: the followed file's descriptor
// stayed until the state was collected (20 closed followers: 4 -> 25 in this test's run on the old code).
// Now the file is closed under the lock, at once
TEST(IoReviewFixes_Tests, ACloseLetsGoOfTheFollowedFileAtOnce) {
    sgcl_test::TempDir dir("sgcl-follow-close");
    const string p = io::path::join(string(dir.str()), "app.log");
    ASSERT_TRUE(io::write_file(p, "x\n"));
    sgcl::vector<io::follower> kept;   // held: only the close lets go
    const int before = descriptors();
    for (int i = 0; i < 20; ++i) {
        auto f = io::follow(p);
        ASSERT_TRUE(f) << f.error().message();
        f->close();
        kept.push_back(*f);
    }
    EXPECT_TRUE(eventually([&] { return descriptors() <= before + 4; })) << "descriptors " << before << " -> " << descriptors();
    // a read after the close is the end, and reads no file
    sgcl::byte b[8];
    auto r = kept[0].read(b);
    ASSERT_TRUE(r);
    EXPECT_EQ(*r, 0u);
}

// C5 (c): a watch whose channel the program closed kept its source (its
// descriptors) until the next change in the directory. The count depends
// on the depth of the watched path (on macOS about one descriptor a
// directory of it): this test's run on the old code printed 4 -> 75 for
// its 32 watches, the review's probe in another directory 4 -> 159. A
// close by the receiver ends the source at once
TEST(IoReviewFixes_Tests, AWatchClosedByItsReceiverLetsGoAtOnce) {
    sgcl_test::TempDir dir("sgcl-watch-close");
    const string d(dir.str());
    const int before = descriptors();
    off_frame([&] {
        for (int i = 0; i < 32; ++i) {
            off_frame([&] {
                async::stop_source s;   // never requested: the close alone ends it
                auto w = io::watch(d, {}, s.token());
                ASSERT_TRUE(w) << w.error().message();
                w->close();
            });
        }
    });
    // nothing changes in the directory: the old watches waited for that
    EXPECT_TRUE(eventually([&] {
        sgcl::collector::force_collect(true);
        return descriptors() <= before + 4;
    })) << "descriptors " << before << " -> " << descriptors();
}

// D5: fs::space on a dir_fs followed a link out of the root (another
// volume's space), where the other methods answer insecure_path. It follows
// the name's last link as stat does: within the root, else refused
TEST(IoReviewFixes_Tests, SpaceOfALinkOutOfADirFsIsRefused) {
    sgcl_test::TempDir dir("sgcl-space-link");
    const std::string root = dir.str() + "/root";
    const std::string out = dir.str() + "/outside";
    ASSERT_TRUE(io::mkdir_all(root + "/in"));
    ASSERT_TRUE(io::mkdir_all(out));
    ASSERT_EQ(::symlink(out.c_str(), (root + "/l").c_str()), 0);
    ASSERT_EQ(::symlink("in", (root + "/inside").c_str()), 0);
    auto t = io::dir_fs(root);
    ASSERT_TRUE(t);
    auto escaped = t->space("l");
    ASSERT_FALSE(escaped);
    EXPECT_EQ(escaped.error().code(), io::errc::insecure_path) << escaped.error().message();
    auto under = t->space("l/x");
    ASSERT_FALSE(under);
    EXPECT_EQ(under.error().code(), io::errc::insecure_path) << under.error().message();
    auto within = t->space("inside");
    ASSERT_TRUE(within) << within.error().message();
    auto own = t->space(".");
    ASSERT_TRUE(own) << own.error().message();
    EXPECT_EQ(within->total, own->total);
    EXPECT_FALSE(t->space("missing"));
}

#endif
