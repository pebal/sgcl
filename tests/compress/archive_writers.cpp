//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The three archive writers in one shape (family::archive_writer, DESIGN
// 1023) at the boundaries of RULES §7, and the `from` pair of zip's and 7z's
// archives.
//
// The writers: an entry of no bytes, of one byte, a directory by its
// name's trailing '/' (a behaviour change of 7z, whose add made a file of
// such a name before), data that is the name's own bytes; every entry read
// back by the format's reader and by an oracle run with a time cap (python's
// zipfile and tarfile, 7-Zip's 7zz). Every operation after close() answers
// io::errc::closed and writes nothing (zip answered invalid_argument
// before). An output that fails half-way: the error kept, given by every
// later call, nothing written after it. The task forms keep their
// arguments: a slice of a temporary and a name made for the call, a
// collection forced before the task runs. An empty and a moved-from
// writer. The 7z async_close of a writer moved before the task's first
// resumption closes the archive the writer moved to (on a7ea9f0b1 the task
// read the moved-from writer through `this`: the archive was never ended).
// tar's add writes no pax record for its time (review round 1, D2).
//
// The archives' entries (zip, 7z): the slice entries() gives reads every
// entry after the archive is dropped and collected (review round 1, D1).
//
// from: a member of family::bytes is kept with its owner (a string the
// program drops, a piece of one), an array<byte, N> copied once, a span
// copied once; an empty span and one of one byte refused as data that is
// no archive; text without an owner does not compile (both directions).

#include <tests/compress/common.h>

#include <sgcl/core/array.h>
#include <sgcl/core/collector.h>

#include <csignal>
#include <cstdio>
#include <sys/resource.h>
#include <filesystem>
#include <fstream>
#include <map>
#include <random>
#include <string>
#include <string_view>
#include <vector>

using namespace compress_test;

namespace {
    namespace io = sgcl::io;
    namespace fs = std::filesystem;
    namespace zip = sgcl::compress::zip;
    namespace sevenzip = sgcl::compress::sevenzip;
    namespace tar = sgcl::compress::tar;
    using sgcl::compress::errc;

    std::string hex(std::string_view s) {
        static const char* digits = "0123456789abcdef";
        std::string out;
        for (unsigned char c : s) {
            out += digits[c >> 4];
            out += digits[c & 15];
        }
        return out;
    }

    // A view of text for a call that keeps nothing of it
    sgcl::span<const std::byte> bytes_of(std::string_view s) {
        return sgcl::span<const std::byte>(reinterpret_cast<const std::byte*>(s.data()), s.size());
    }

    // Bytes no coder shrinks: a fixed seed's random bytes
    std::string incompressible(size_t n) {
        std::mt19937 rng(1023);
        std::string s(n, '\0');
        for (auto& c : s) {
            c = char(rng());
        }
        return s;
    }

    // A name without its trailing '/': the formats' readers differ there
    // (zip keeps it, 7z and python's tarfile drop it); the kind says it
    std::string bare(std::string n) {
        while (n.size() > 1 && n.back() == '/') {
            n.pop_back();
        }
        return n;
    }

    // name -> "d" or "f:" + the data in hex
    using listing = std::map<std::string, std::string>;

    // A command's standard output, with a time cap (RULES §7;
    // tests/common/capped_run.h); empty when it failed. A run the cap ended
    // is a dropped query, which fails the test, never read as the oracle's
    // answer
    std::string output_of(const std::string& command, unsigned seconds = 60) {
        const capped_run r = run_capped(command, seconds);
        if (r.capped) {
            ADD_FAILURE() << "a dropped query, past its cap of " << seconds << " s: " << command;
        }
        return r.status == 0 ? r.out : std::string();
    }

    listing lines_to_listing(const std::string& out) {
        listing l;
        size_t at = 0;
        while (at < out.size()) {
            size_t end = out.find('\n', at);
            std::string line = out.substr(at, end - at);
            at = end == std::string::npos ? out.size() : end + 1;
            const size_t bar = line.find('|');
            if (bar != std::string::npos) {
                l[bare(line.substr(0, bar))] = line.substr(bar + 1);
            }
        }
        return l;
    }

    // python's zipfile and tarfile (the standard library on this machine)
    listing python_listing(const fs::path& dir, const std::string& file, bool zip_format) {
        const fs::path script = dir / "list.py";
        std::ofstream(script) << (zip_format ? "import sys, zipfile\n"
                                               "z = zipfile.ZipFile(sys.argv[1])\n"
                                               "for i in z.infolist():\n"
                                               "    print(i.filename + '|' + ('d' if i.is_dir() else 'f:' + z.read(i).hex()))\n"
                                             : "import sys, tarfile\n"
                                               "t = tarfile.open(sys.argv[1])\n"
                                               "for m in t.getmembers():\n"
                                               "    print(m.name + '|' + ('d' if m.isdir() else 'f:' + t.extractfile(m).read().hex()))\n");
        return lines_to_listing(output_of("python3 -I '" + script.string() + "' '" + (dir / file).string() + "'"));
    }

    // 7-Zip: the archive tested (every CRC), then extracted entry by entry
    // to its standard output, the kinds from its technical listing (a
    // directory's attributes start with 'D')
    listing seven_zip_listing(const fs::path& dir, const std::string& file) {
        const std::string tool = seven_zip();
        const std::string path = "'" + (dir / file).string() + "'";
        listing l;
        if (output_of(tool + " t " + path).empty()) {
            return l;
        }
        const std::string slt = output_of(tool + " l -slt " + path);
        size_t at = slt.find("----------");
        std::string name;
        while (at != std::string::npos && at < slt.size()) {
            size_t end = slt.find('\n', at);
            std::string line = slt.substr(at, end - at);
            at = end == std::string::npos ? slt.size() : end + 1;
            if (line.rfind("Path = ", 0) == 0) {
                name = line.substr(7);
            } else if (line.rfind("Attributes = ", 0) == 0 && !name.empty()) {
                if (line.rfind("Attributes = D", 0) == 0) {
                    l[bare(name)] = "d";
                } else {
                    l[bare(name)] = "f:" + hex(output_of(tool + " x -so " + path + " '" + name + "'"));
                }
                name.clear();
            }
        }
        return l;
    }

    // The format's own reader
    listing zip_read(const io::buffer& out) {
        listing l;
        auto a = zip::archive::from(out.data());
        EXPECT_TRUE(a);
        if (a) {
            for (const auto& e : a->entries()) {
                auto d = a->read(e);
                EXPECT_TRUE(d);
                l[bare(std::string(e.name.as_string_view()))] = e.is_directory() ? "d" : "f:" + hex(d ? text(*d) : "");
            }
        }
        return l;
    }

    listing seven_zip_read(const io::buffer& out) {
        listing l;
        auto a = sevenzip::archive::from(out.data());
        EXPECT_TRUE(a);
        if (a) {
            for (const auto& e : a->entries()) {
                auto d = a->read(e);
                EXPECT_TRUE(d);
                l[bare(std::string(e.name.as_string_view()))] = e.is_directory ? "d" : "f:" + hex(d ? text(*d) : "");
            }
        }
        return l;
    }

    listing tar_read(const io::buffer& out) {
        listing l;
        tar::reader r{io::reader(out)};
        for (;;) {
            auto h = r.next();
            EXPECT_TRUE(h);
            if (!h || !*h) {
                break;
            }
            auto d = r.read_all();
            EXPECT_TRUE(d);
            l[bare(std::string((*h)->name.as_string_view()))] = (*h)->type == tar::kind::directory ? "d" : "f:" + hex(d ? text(*d) : "");
        }
        return l;
    }

    void save(const fs::path& to, const io::buffer& out) {
        auto d = out.data();
        std::ofstream(to, std::ios::binary).write(reinterpret_cast<const char*>(d.data()), std::streamsize(d.size()));
    }

    // The entries every writer gets: no bytes, one byte, a directory by its
    // '/', and data that is the name's own bytes (aliasing)
    template<class W>
    void add_boundary_entries(W& w) {
        EXPECT_TRUE(w.add(sgcl::string("empty.txt"), sgcl::span<const std::byte>()));
        const std::byte one[1] = {std::byte{0x7f}};
        EXPECT_TRUE(w.add(sgcl::string("one.bin"), sgcl::span<const std::byte>(one)));
        EXPECT_TRUE(w.add(sgcl::string("d/"), sgcl::span<const std::byte>()));
        const sgcl::string self("sub/self.txt");
        EXPECT_TRUE(w.add(self, self.as_span()));
        EXPECT_FALSE(w.last_error());
    }

    const listing& boundary_listing() {
        static const listing l{{"empty.txt", "f:"}, {"one.bin", "f:7f"}, {"d", "d"}, {"sub/self.txt", "f:" + hex("sub/self.txt")}};
        return l;
    }

    bool closed_error(const sgcl::compress::error& e) {
        return e.code() == errc::io && e.io_error() && e.io_error()->is_closed();
    }
}

// Zero bytes, one byte, a directory by its '/', data aliasing the name:
// read back by each format's reader and by its oracle
TEST(ArchiveWriters_Tests, AddsAtTheBoundariesReadBackByTheOracles) {
    scratch_dir dir("archive-writers");
    {
        io::buffer out;
        zip::writer w{io::writer(out)};
        add_boundary_entries(w);
        ASSERT_TRUE(w.close());
        EXPECT_EQ(zip_read(out), boundary_listing());
        save(dir.path() / "a.zip", out);
        EXPECT_EQ(python_listing(dir.path(), "a.zip", true), boundary_listing());
    }
    {
        io::buffer out;
        sevenzip::writer w(out);
        add_boundary_entries(w);
        ASSERT_TRUE(w.close());
        EXPECT_EQ(seven_zip_read(out), boundary_listing());
        if (seven_zip().empty()) {
            ADD_FAILURE() << "7zz, the oracle of the 7z tests, is not on this machine";
        } else {
            save(dir.path() / "a.7z", out);
            EXPECT_EQ(seven_zip_listing(dir.path(), "a.7z"), boundary_listing());
        }
    }
    {
        io::buffer out;
        tar::writer w{io::writer(out)};
        add_boundary_entries(w);
        ASSERT_TRUE(w.close());
        save(dir.path() / "a.tar", out);   // before the reader, which takes the buffer's bytes
        EXPECT_EQ(tar_read(out), boundary_listing());
        EXPECT_EQ(python_listing(dir.path(), "a.tar", false), boundary_listing());
    }
}

// Q5 of DESIGN 1023, a behaviour change of 7z: add("d/", no data) is a
// directory, as zip's and tar's add make it (a7ea9f0b1 wrote a file entry
// named "d/", which 7-Zip lists as a file)
TEST(ArchiveWriters_Tests, A7zNameEndingInASlashIsADirectory) {
    io::buffer out;
    sevenzip::writer w(out);
    ASSERT_TRUE(w.add("d/", sgcl::span<const std::byte>()));
    ASSERT_TRUE(w.add("d/f.txt", bytes_of("x")));
    ASSERT_TRUE(w.close());
    auto a = sevenzip::archive::from(out.data());
    ASSERT_TRUE(a);
    ASSERT_EQ(a->entries().size(), 2u);
    EXPECT_EQ(std::string(a->entries()[0].name.as_string_view()), "d");
    EXPECT_TRUE(a->entries()[0].is_directory);
    EXPECT_FALSE(a->entries()[1].is_directory);
}

// Data for a directory: refused by add and by async_add, the caller's
// mistake kept, as every error (Q5 of DESIGN 1023: zip's add wrote the
// data into the directory's entry before)
TEST(ArchiveWriters_Tests, DataForADirectoryIsRefusedAndKept) {
    const sgcl::vector<std::byte> kept = bytes("data");
    for (bool task : {false, true}) {
        SCOPED_TRACE(task ? "async_add" : "add");
        auto check = [&](auto& w) {
            auto r = task ? w.async_add(sgcl::string("d/"), kept.as_slice()).wait() : w.add(sgcl::string("d/"), bytes_of("data"));
            ASSERT_FALSE(r);
            EXPECT_EQ(r.error().code(), errc::invalid_argument);
            ASSERT_TRUE(w.last_error());
            EXPECT_EQ(*w.last_error(), r.error());
            auto again = w.add(sgcl::string("f.txt"), bytes_of("f"));
            ASSERT_FALSE(again);
            EXPECT_EQ(again.error(), r.error());
            auto c = w.close();
            ASSERT_FALSE(c);
            EXPECT_EQ(c.error(), r.error());
        };
        {
            io::buffer out;
            zip::writer w{io::writer(out)};
            SCOPED_TRACE("zip");
            check(w);
        }
        {
            io::buffer out;
            sevenzip::writer w(out);
            SCOPED_TRACE("7z");
            check(w);
        }
        {
            io::buffer out;
            tar::writer w{io::writer(out)};
            SCOPED_TRACE("tar");
            check(w);
        }
    }
    sgcl::async::scheduler::stop();
}

// Names the formats refuse: empty, a NUL inside. The caller's mistake,
// kept as every error, nothing of the entry written
TEST(ArchiveWriters_Tests, NamesTheFormatsRefuse) {
    const std::string nul("a\0b", 3);
    for (const std::string& name : {std::string(), nul}) {
        SCOPED_TRACE(hex(name));
        auto check = [&](auto& w, const io::buffer& out) {
            const size_t before = out.size();
            auto r = w.add(sgcl::string(name), bytes_of("x"));
            ASSERT_FALSE(r);
            EXPECT_EQ(r.error().code(), errc::invalid_argument);
            ASSERT_TRUE(w.last_error());
            EXPECT_EQ(*w.last_error(), r.error());
            EXPECT_EQ(out.size(), before);
            auto c = w.close();
            ASSERT_FALSE(c);
            EXPECT_EQ(c.error(), r.error());
        };
        {
            io::buffer out;
            zip::writer w{io::writer(out)};
            check(w, out);
        }
        {
            io::buffer out;
            sevenzip::writer w(out);
            check(w, out);
        }
        {
            io::buffer out;
            tar::writer w{io::writer(out)};
            check(w, out);
        }
    }
}

// add_file of a path with a NUL, and of a file's path with a separator
// after it: the error of that call alone (the system's), nothing kept, the
// archive going on; the task form the same
TEST(ArchiveWriters_Tests, AddFileOfAPathWithANulOrASeparator) {
    sgcl_test::TempDir dir("archive-writers");
    const std::string file = (dir.path() / "in.txt").string();
    std::ofstream(file, std::ios::binary) << "in";
    const std::string nul = file.substr(0, file.size() - 3) + std::string("\0in.txt", 7);
    auto check = [&](auto& w) {
        for (const std::string& path : {nul, file + "/"}) {
            auto r = w.add_file(path);
            ASSERT_FALSE(r);
            EXPECT_EQ(r.error().code(), errc::io);
            auto t = w.async_add_file(sgcl::string(path)).wait();
            ASSERT_FALSE(t);
            EXPECT_EQ(t.error().code(), errc::io);
            EXPECT_FALSE(w.last_error());
        }
        EXPECT_TRUE(w.add_file(file));
        EXPECT_TRUE(w.close());
    };
    {
        io::buffer out;
        zip::writer w{io::writer(out)};
        check(w);
        EXPECT_EQ(zip_read(out), (listing{{"in.txt", "f:" + hex("in")}}));
    }
    {
        io::buffer out;
        sevenzip::writer w(out);
        check(w);
        EXPECT_EQ(seven_zip_read(out), (listing{{"in.txt", "f:" + hex("in")}}));
    }
    {
        io::buffer out;
        tar::writer w{io::writer(out)};
        check(w);
        EXPECT_EQ(tar_read(out), (listing{{"in.txt", "f:" + hex("in")}}));
    }
    sgcl::async::scheduler::stop();
}

// Q8 of DESIGN 1023: after close(), every operation answers
// io::errc::closed, kept, and writes nothing (zip answered
// invalid_argument before; 7z and tar answered closed)
TEST(ArchiveWriters_Tests, EveryOperationAfterCloseAnswersClosed) {
    sgcl_test::TempDir dir("archive-writers");
    const std::string file = (dir.path() / "in.txt").string();
    std::ofstream(file, std::ios::binary) << "in";
    auto check = [&](auto& w, const io::buffer& out) {
        ASSERT_TRUE(w.add(sgcl::string("a.txt"), bytes_of("a")));
        ASSERT_TRUE(w.close());
        EXPECT_TRUE(w.is_closed());
        const size_t size = out.size();
        const sgcl::vector<std::byte> kept = bytes("b");
        auto add = w.add(sgcl::string("b.txt"), bytes_of("b"));
        ASSERT_FALSE(add);
        EXPECT_TRUE(closed_error(add.error())) << add.error().message().as_string_view();
        auto task_add = w.async_add(sgcl::string("b.txt"), kept.as_slice()).wait();
        ASSERT_FALSE(task_add);
        EXPECT_TRUE(closed_error(task_add.error()));
        auto add_file = w.add_file(file);
        ASSERT_FALSE(add_file);
        EXPECT_TRUE(closed_error(add_file.error()));
        auto task_add_file = w.async_add_file(sgcl::string(file)).wait();
        ASSERT_FALSE(task_add_file);
        EXPECT_TRUE(closed_error(task_add_file.error()));
        ASSERT_TRUE(w.last_error());
        EXPECT_TRUE(closed_error(*w.last_error()));
        auto again = w.close();
        ASSERT_FALSE(again);
        EXPECT_TRUE(closed_error(again.error()));
        auto task_close = w.async_close().wait();
        ASSERT_FALSE(task_close);
        EXPECT_TRUE(closed_error(task_close.error()));
        EXPECT_EQ(out.size(), size);
    };
    {
        io::buffer out;
        zip::writer w{io::writer(out)};
        check(w, out);
        // with an error kept, zip's create gives a stream whose writes give
        // it (its page; the first create after the close answers as add)
        auto c = w.create(sgcl::string("c.txt"));
        ASSERT_TRUE(c);
        auto written = c->write(bytes_of("c"));
        ASSERT_FALSE(written);
        EXPECT_TRUE(written.error().is_closed());
    }
    {
        // zip's set_comment, the first call after the close: closed too,
        // kept (review round 1, D3: it answered invalid_argument, "zip:
        // set_comment after close")
        io::buffer out;
        zip::writer w{io::writer(out)};
        ASSERT_TRUE(w.add(sgcl::string("a.txt"), bytes_of("a")));
        ASSERT_TRUE(w.close());
        const size_t size = out.size();
        auto comment = w.set_comment(sgcl::string("late"));
        ASSERT_FALSE(comment);
        EXPECT_TRUE(closed_error(comment.error())) << comment.error().message().as_string_view();
        ASSERT_TRUE(w.last_error());
        EXPECT_TRUE(closed_error(*w.last_error()));
        auto again = w.set_comment(sgcl::string("later"));
        ASSERT_FALSE(again);
        EXPECT_TRUE(closed_error(again.error()));
        EXPECT_EQ(out.size(), size);
    }
    {
        io::buffer out;
        sevenzip::writer w(out);
        check(w, out);
        // with an error kept, 7z's create too gives a stream whose writes
        // give it
        auto c = w.create("c.txt");
        ASSERT_TRUE(c);
        auto written = c->write(bytes_of("c"));
        ASSERT_FALSE(written);
        EXPECT_TRUE(written.error().is_closed());
        auto d = w.add_directory("d");
        ASSERT_FALSE(d);
        EXPECT_TRUE(closed_error(d.error()));
    }
    {
        io::buffer out;
        tar::writer w{io::writer(out)};
        check(w, out);
        auto h = w.write_header(tar::entry{.name = sgcl::string("c.txt")});
        ASSERT_FALSE(h);
        EXPECT_TRUE(closed_error(h.error()));
    }
    sgcl::async::scheduler::stop();
}

// tar's add dates its entry now, to the whole second (review round 1, D2):
// the header's mtime field holds it, so no pax record goes before the
// entry. A 64-byte entry is its header, one block of its data and the two
// zero blocks of the end, 512 + 512 + 1024 bytes (POSIX ustar), as Go's
// archive/tar writes the same entry (2048 bytes, a scratch program over
// archive/tar with ModTime time.Now()). Before, now()'s nanoseconds cost a
// pax header and its data first: 1024 bytes more, 3072
TEST(ArchiveWriters_Tests, ATarAddWritesNoPaxRecordForItsTime) {
    for (bool task : {false, true}) {
        SCOPED_TRACE(task);
        io::buffer out;
        tar::writer w{io::writer(out)};
        const std::string data(64, 'x');
        const sgcl::vector<std::byte> kept = bytes(data);
        auto r = task ? w.async_add(sgcl::string("e.bin"), kept.as_slice()).wait() : w.add(sgcl::string("e.bin"), bytes_of(data));
        ASSERT_TRUE(r);
        ASSERT_TRUE(w.close());
        EXPECT_EQ(out.size(), 512u + 512u + 1024u);
        ASSERT_GE(out.size(), 512u);
        EXPECT_EQ(char(out.data()[156]), '0') << "the entry's own header first, a regular file's typeflag, no pax 'x'";
        tar::reader rd{io::reader(out)};
        auto e = rd.next();
        ASSERT_TRUE(e);
        ASSERT_TRUE(*e);
        EXPECT_EQ((*e)->modified.nanosecond(), 0);
        EXPECT_EQ((*e)->size, 64u);
    }
    sgcl::async::scheduler::stop();
}

namespace {
    // The entries of an archive dropped as soon as they are taken, in a
    // frame of their own (no word of the archive left in the test's)
    SGCL_NOINLINE sgcl::slice<const zip::entry> zip_entries_of_a_dropped_archive() {
        io::buffer b;
        zip::writer w{io::writer(b)};
        EXPECT_TRUE(w.add(sgcl::string("docs/a.txt"), bytes_of("a")));
        EXPECT_TRUE(w.add(sgcl::string("docs/b.txt"), bytes_of("bb")));
        EXPECT_TRUE(w.close());
        auto a = zip::archive::from(b.data());
        EXPECT_TRUE(a);
        return a ? a->entries() : sgcl::slice<const zip::entry>();
    }

    SGCL_NOINLINE sgcl::slice<const sevenzip::entry> sevenzip_entries_of_a_dropped_archive() {
        io::buffer b;
        sevenzip::writer w(b);
        EXPECT_TRUE(w.add(sgcl::string("docs/a.txt"), bytes_of("a")));
        EXPECT_TRUE(w.add(sgcl::string("docs/b.txt"), bytes_of("bb")));
        EXPECT_TRUE(w.close());
        auto a = sevenzip::archive::from(b.data());
        EXPECT_TRUE(a);
        return a ? a->entries() : sgcl::slice<const sevenzip::entry>();
    }
}

// The slice of entries() keeps the entries themselves (review round 1, D1):
// taken from an archive the program drops at once, it reads every name
// after the archive's state is collected. Before, it held only the buffer of
// a vector in the state, whose destructor, run by the sweep of the dropped
// archive, destroyed the entries under the slice: blank names on
// a7ea9f0b1, a race with the sweep's thread besides
TEST(ZipArchive_Tests, EntriesOutliveTheArchive) {
    auto s = zip_entries_of_a_dropped_archive();
    sgcl::collector::clear_stack();
    sgcl::collector::force_collect(true);
    sgcl::collector::force_collect(true);
    ASSERT_EQ(s.size(), 2u);
    EXPECT_EQ(std::string(s[0].name.as_string_view()), "docs/a.txt");
    EXPECT_EQ(std::string(s[1].name.as_string_view()), "docs/b.txt");
    EXPECT_EQ(s[0].size, 1u);
    EXPECT_EQ(s[1].size, 2u);
}

TEST(SevenZipArchive_Tests, EntriesOutliveTheArchive) {
    auto s = sevenzip_entries_of_a_dropped_archive();
    sgcl::collector::clear_stack();
    sgcl::collector::force_collect(true);
    sgcl::collector::force_collect(true);
    ASSERT_EQ(s.size(), 2u);
    EXPECT_EQ(std::string(s[0].name.as_string_view()), "docs/a.txt");
    EXPECT_EQ(std::string(s[1].name.as_string_view()), "docs/b.txt");
    EXPECT_EQ(s[0].size, 1u);
    EXPECT_EQ(s[1].size, 2u);
}

// An output that fails half-way through an entry: the error of the call
// that met it, kept; every later call gives it and writes nothing; close()
// gives it
TEST(ArchiveWriters_Tests, AnOutputThatFailsHalfWay) {
    const std::string big = incompressible(64 << 10);
    auto check = [&](auto& w, const sgcl::tracked_ptr<failing_after>& sink, bool task) {
        const sgcl::vector<std::byte> kept = bytes(big);
        auto r = task ? w.async_add(sgcl::string("big.bin"), kept.as_slice()).wait() : w.add(sgcl::string("big.bin"), bytes_of(big));
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code(), errc::io);
        ASSERT_TRUE(r.error().io_error());
        EXPECT_TRUE(is_eio(*r.error().io_error())) << "the first failure, not a later ENOSPC";
        ASSERT_TRUE(w.last_error());
        EXPECT_EQ(*w.last_error(), r.error());
        const int calls = sink->calls;
        auto later = w.add(sgcl::string("small.txt"), bytes_of("small"));
        ASSERT_FALSE(later);
        EXPECT_EQ(later.error(), r.error());
        auto c = w.close();
        ASSERT_FALSE(c);
        EXPECT_EQ(c.error(), r.error());
        EXPECT_EQ(sink->calls, calls) << "nothing written after the failure";
    };
    for (bool task : {false, true}) {
        SCOPED_TRACE(task ? "async_add" : "add");
        {
            sgcl::tracked_ptr<failing_after> sink = sgcl::make_tracked<failing_after>(1000);
            zip::writer w{io::writer(sink)};
            check(w, sink, task);
        }
        {
            // 7z writes to a path, a file or a buffer: a file the system
            // stops at 64 KiB (RLIMIT_FSIZE, SIGXFSZ ignored), its EFBIG
            // met by the add or, when the writer still holds the data, by
            // close()
            sgcl_test::TempDir dir("archive-writers");
            const std::string path = (dir.path() / "a.7z").string();
            const sgcl::vector<std::byte> kept = bytes(big + big + big + big);
            rlimit old{};
            ASSERT_EQ(getrlimit(RLIMIT_FSIZE, &old), 0);
            auto old_handler = std::signal(SIGXFSZ, SIG_IGN);
            rlimit small = old;
            small.rlim_cur = 64 << 10;
            ASSERT_EQ(setrlimit(RLIMIT_FSIZE, &small), 0);
            sevenzip::writer w(sgcl::string(path), sevenzip::options{.method = sevenzip::method::copy, .solid = false});
            auto r = task ? w.async_add(sgcl::string("big.bin"), kept.as_slice()).wait() : w.add("big.bin", kept.as_span());
            auto later = w.add("small.txt", bytes_of("small"));
            auto c = w.close();
            setrlimit(RLIMIT_FSIZE, &old);
            std::signal(SIGXFSZ, old_handler);
            ASSERT_FALSE(c);
            EXPECT_EQ(c.error().code(), errc::io);
            ASSERT_TRUE(c.error().io_error());
            EXPECT_EQ(c.error().io_error()->code(), sgcl::error_code(EFBIG, std::system_category()));
            if (!r) {
                EXPECT_EQ(r.error(), c.error());
                ASSERT_FALSE(later);
                EXPECT_EQ(later.error(), c.error());
            }
            ASSERT_TRUE(w.last_error());
            EXPECT_EQ(*w.last_error(), c.error());
            EXPECT_LE(fs::file_size(path), uintmax_t(64 << 10));
        }
        {
            sgcl::tracked_ptr<failing_after> sink = sgcl::make_tracked<failing_after>(1000);
            tar::writer w{io::writer(sink)};
            check(w, sink, task);
        }
    }
    sgcl::async::scheduler::stop();
}

// The task forms keep what they were given: a name made for the call and a
// slice of a vector nobody else holds, a full collection before the task
// runs
TEST(ArchiveWriters_Tests, TheTaskFormsKeepTheirArguments) {
    const std::string data = incompressible(5000);
    auto made = [&] { return bytes(data); };
    {
        io::buffer out;
        zip::writer w{io::writer(out)};
        auto t = w.async_add(sgcl::string(std::string("kept") + ".bin"), made().as_slice());
        sgcl::collector::force_collect(true);
        ASSERT_TRUE(t.wait());
        ASSERT_TRUE(w.close());
        EXPECT_EQ(zip_read(out), (listing{{"kept.bin", "f:" + hex(data)}}));
    }
    {
        io::buffer out;
        sevenzip::writer w(out);
        auto t = w.async_add(sgcl::string(std::string("kept") + ".bin"), made().as_slice());
        sgcl::collector::force_collect(true);
        ASSERT_TRUE(t.wait());
        ASSERT_TRUE(w.close());
        EXPECT_EQ(seven_zip_read(out), (listing{{"kept.bin", "f:" + hex(data)}}));
    }
    {
        io::buffer out;
        tar::writer w{io::writer(out)};
        auto t = w.async_add(sgcl::string(std::string("kept") + ".bin"), made().as_slice());
        sgcl::collector::force_collect(true);
        ASSERT_TRUE(t.wait());
        ASSERT_TRUE(w.close());
        EXPECT_EQ(tar_read(out), (listing{{"kept.bin", "f:" + hex(data)}}));
    }
    sgcl::async::scheduler::stop();
}

// An empty zip or tar writer (default-constructed): every operation of the
// family throws logic_error, a task form before its task is made (DESIGN
// 781, 872). A moved-from one is the same writer (a handle). A moved-from
// 7z writer is closed: its operations answer io::errc::closed
TEST(ArchiveWriters_Tests, AnEmptyAndAMovedFromWriter) {
    const sgcl::vector<std::byte> kept = bytes("x");
    auto empty = [&](auto w) {
        EXPECT_FALSE(bool(w));
        EXPECT_THROW((void)w.add(sgcl::string("a"), bytes_of("x")), std::logic_error);
        EXPECT_THROW((void)w.async_add(sgcl::string("a"), kept.as_slice()), std::logic_error);
        EXPECT_THROW((void)w.add_file("a"), std::logic_error);
        EXPECT_THROW((void)w.async_add_file(sgcl::string("a")), std::logic_error);
        EXPECT_THROW((void)w.close(), std::logic_error);
        EXPECT_THROW((void)w.async_close(), std::logic_error);
        EXPECT_THROW((void)w.is_closed(), std::logic_error);
    };
    empty(zip::writer());
    empty(tar::writer());
    {
        io::buffer out;
        zip::writer w{io::writer(out)};
        auto moved = std::move(w);
        EXPECT_TRUE(w == moved);
        EXPECT_TRUE(w.add(sgcl::string("a"), bytes_of("x")));
        EXPECT_TRUE(moved.close());
        EXPECT_TRUE(w.is_closed());
    }
    {
        io::buffer out;
        tar::writer w{io::writer(out)};
        auto moved = std::move(w);
        EXPECT_TRUE(w == moved);
        EXPECT_TRUE(w.add(sgcl::string("a"), bytes_of("x")));
        EXPECT_TRUE(moved.close());
        EXPECT_TRUE(w.is_closed());
    }
    {
        io::buffer out;
        sevenzip::writer w(out);
        auto moved = std::move(w);
        EXPECT_TRUE(w.is_closed());
        auto r = w.add("a", bytes_of("x"));
        ASSERT_FALSE(r);
        EXPECT_TRUE(closed_error(r.error()));
        auto t = w.async_add(sgcl::string("a"), kept.as_slice()).wait();
        ASSERT_FALSE(t);
        EXPECT_TRUE(closed_error(t.error()));
        EXPECT_TRUE(moved.add("a", bytes_of("x")));
        EXPECT_TRUE(moved.close());
    }
    sgcl::async::scheduler::stop();
}

// FIXES (DESIGN 1023): 7z's async_close() of a writer moved before the
// task's first resumption closes the archive the writer moved to. On
// a7ea9f0b1 the task was a member coroutine that read the writer through
// `this` when it ran: it found the moved-from writer's closed state and
// returned success, the archive never ended (and with the writer gone,
// `this` dangled)
// (Written to compile on a7ea9f0b1 too, where add returned nothing.)
TEST(ArchiveWriters_Tests, A7zAsyncCloseOfAWriterMovedBeforeItRuns) {
    io::buffer out;
    sevenzip::writer w(out);
    (void)w.add("a.txt", bytes_of("the data"));
    ASSERT_FALSE(w.last_error());
    auto t = w.async_close();
    sevenzip::writer moved = std::move(w);
    ASSERT_TRUE(t.wait());
    EXPECT_TRUE(moved.is_closed());
    auto a = sevenzip::archive::from(out.data());
    ASSERT_TRUE(a) << "the archive was ended by the task";
    auto d = a->read("a.txt");
    ASSERT_TRUE(d);
    EXPECT_EQ(text(*d), "the data");
    sgcl::async::scheduler::stop();
}

// The rows of rules_lint H3 at the 7z writer (package 1212/1348): no writer
// is empty. A program cannot make one with no state (no default
// constructor; async_create's writer is made by a constructor that makes
// it), and the one moved from holds a closed state of its own: every
// method answers as the page says, through the writer moved from and again
// after the one moved to was closed and dropped
TEST(ArchiveWriters_Tests, A7zWriterIsNeverEmptyAndOneMovedFromAnswersAsClosed) {
    static_assert(!std::is_default_constructible_v<sevenzip::writer>);
    io::buffer out;
    sevenzip::writer w(out);
    sevenzip::writer moved = std::move(w);
    EXPECT_TRUE(w.is_closed());
    EXPECT_FALSE(w.last_error());
    auto created = w.create("a.txt");
    ASSERT_FALSE(created);
    EXPECT_TRUE(closed_error(created.error()));   // io::errc::closed inside, kept
    ASSERT_TRUE(w.last_error());
    EXPECT_TRUE(closed_error(*w.last_error()));
    auto added = w.add("b.txt", bytes_of("data"));
    ASSERT_FALSE(added);
    EXPECT_TRUE(closed_error(added.error()));
    EXPECT_FALSE(w.add_directory("d/"));
    EXPECT_FALSE(w.add_file("/no/such/file"));
    EXPECT_FALSE(w.async_add(sgcl::string("c.txt"), sgcl::slice<const std::byte>()).wait());
    EXPECT_FALSE(w.async_add_file(sgcl::string("/no/such/file")).wait());
    auto closed = w.close();   // does nothing: the kept error
    ASSERT_FALSE(closed);
    EXPECT_TRUE(closed_error(closed.error()));
    EXPECT_FALSE(w.async_close().wait());
    EXPECT_TRUE(w.is_closed());
    // the archive moved to is whole, and the one moved from wrote nothing into it
    ASSERT_TRUE(moved.add("x.txt", bytes_of("the data")));
    ASSERT_TRUE(moved.close());
    {
        sevenzip::writer gone = std::move(moved);   // moved again, then dropped
        EXPECT_TRUE(gone.is_closed());
    }
    sgcl::collector::force_collect(true);
    EXPECT_TRUE(moved.is_closed());
    EXPECT_FALSE(moved.add("y.txt", bytes_of("more")));
    auto a = sevenzip::archive::from(out.data());
    ASSERT_TRUE(a);
    auto d = a->read("x.txt");
    ASSERT_TRUE(d);
    EXPECT_EQ(text(*d), "the data");
    EXPECT_FALSE(a->read("a.txt"));
    sgcl::async::scheduler::stop();
}

// from: what compiles (a member of family::bytes, a span) and what does
// not (text without an owner), both directions
namespace {
    template<class A, class X>
    concept from_takes = requires(const X& x) { A::from(x); };

    template<class A>
    constexpr bool from_shape() {
        return from_takes<A, sgcl::string> && from_takes<A, sgcl::string_slice> && from_takes<A, sgcl::slice<const std::byte>> &&
               from_takes<A, sgcl::vector<std::byte>> && from_takes<A, sgcl::array<std::byte, 4>> && from_takes<A, sgcl::span<const std::byte>> &&
               !from_takes<A, std::string_view> && !from_takes<A, sgcl::string_view> && !from_takes<A, std::string> && !from_takes<A, char[4]> &&
               !from_takes<A, const char*>;
    }
}

static_assert(from_shape<zip::archive>());
static_assert(from_shape<sevenzip::archive>());

// An empty span and a span of one byte: data that is no archive, refused
// (zip: no end of central directory record, a header that cannot be read,
// APPNOTE 4.3.16; 7z: the 32-byte signature header cut short)
TEST(ArchiveFrom_Tests, AnEmptySpanAndOneByte) {
    const std::byte one[1] = {std::byte{'P'}};
    for (auto s : {sgcl::span<const std::byte>(), sgcl::span<const std::byte>(one)}) {
        auto z = zip::archive::from(s);
        ASSERT_FALSE(z);
        EXPECT_EQ(z.error().code(), errc::invalid_header);
        auto s7 = sevenzip::archive::from(s);
        ASSERT_FALSE(s7);
        EXPECT_EQ(s7.error().code(), errc::unexpected_end);
    }
}

// A string of the program, dropped: the archive keeps it alive (a slice
// with its owner, no copy); a piece of a longer string keeps the whole
// string; an array<byte, N> and a span are copied once
TEST(ArchiveFrom_Tests, TheBytesKeptPastTheirHolder) {
    io::buffer zb;
    {
        zip::writer w{io::writer(zb)};
        ASSERT_TRUE(w.add(sgcl::string("a.txt"), bytes_of("the zip's data")));
        ASSERT_TRUE(w.close());
    }
    io::buffer sb;
    {
        sevenzip::writer w(sb);
        ASSERT_TRUE(w.add("a.txt", bytes_of("the 7z's data")));
        ASSERT_TRUE(w.close());
    }
    const std::string zs(reinterpret_cast<const char*>(zb.data().data()), zb.size());
    const std::string ss(reinterpret_cast<const char*>(sb.data().data()), sb.size());
    auto check_zip = [](const sgcl::expected<zip::archive, sgcl::compress::error>& a) {
        ASSERT_TRUE(a);
        auto d = a->read("a.txt");
        ASSERT_TRUE(d);
        EXPECT_EQ(text(*d), "the zip's data");
    };
    auto check_7z = [](const sgcl::expected<sevenzip::archive, sgcl::compress::error>& a) {
        ASSERT_TRUE(a);
        auto d = a->read("a.txt");
        ASSERT_TRUE(d);
        EXPECT_EQ(text(*d), "the 7z's data");
    };
    {
        auto z = zip::archive::from(sgcl::string(zs));   // the string a temporary: kept by the archive
        auto s = sevenzip::archive::from(sgcl::string(ss));
        sgcl::collector::force_collect(true);
        check_zip(z);
        check_7z(s);
    }
    {
        const sgcl::string around("<<" + zs + ">>");
        const sgcl::string_slice piece = around.as_slice().substr(2, zs.size());
        auto z = zip::archive::from(piece);
        check_zip(z);
    }
    {
        auto z = [&] {
            const sgcl::string around("<<" + zs + ">>");
            return zip::archive::from(around.as_slice().substr(2, zs.size()));   // the piece of a temporary, the whole kept
        }();
        sgcl::collector::force_collect(true);
        check_zip(z);
    }
    {
        std::vector<std::byte> plain(zb.data().begin(), zb.data().end());
        auto z = zip::archive::from(sgcl::span<const std::byte>(plain));   // copied once
        std::fill(plain.begin(), plain.end(), std::byte{0});
        plain.clear();
        plain.shrink_to_fit();
        check_zip(z);
    }
    {
        sgcl::array<std::byte, 2048> fixed{};
        ASSERT_LE(sb.size(), fixed.size());
        std::copy(sb.data().begin(), sb.data().end(), fixed.begin());
        auto s = sevenzip::archive::from(sgcl::span<const std::byte>(fixed.data(), sb.size()));
        check_7z(s);
    }
}
