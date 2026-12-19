//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// io::simulated_disk (DESIGN 531 addendum, 609), in any build: io's files
// and paths routed to it while it is installed (or for the tasks of run());
// the semantics of the calls as POSIX gives them (open's flags, rename's
// rules, ENOTEMPTY, EEXIST, ELOOP, nlink); what a crash keeps: a process
// crash every completed write, a power loss what sync made durable and a
// subset of the rest closed under the barriers, a write of several sectors
// kept in whole sectors only; fsync(2)'s write-back error ("fsyncgate");
// ENOSPC at the capacity; the rates of the faults; the locks of open file
// descriptions. The expected values are the POSIX texts' (open(2), rename(2),
// rmdir(2), link(2), symlink(2), fsync(2)), worked out by hand in each test.
#include <tests/types.h>
#include <tests/common/memory_meter.h>
#include <tests/common/temp_dir.h>
#include <sgcl/io/desktop.h>
#include <sgcl/io/simulated_disk.h>
#include <src/io/simulated_disk_state.h>   // the disk's count of the entries its scans looked at

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace {
    using disk_t = io::simulated_disk;

    int code_of(const io::error& e) {
        return e.code().category() == std::system_category() ? e.code().value() : -1;
    }

    template<class T>
    int code_of(const expected<T, io::error>& r) {
        return r ? 0 : code_of(r.error());
    }

    std::string text_at(const string& path) {
        auto t = io::read_text(path);
        return t ? std::string(t->as_string_view()) : std::string("<") + t.error().message().str() + ">";
    }

    std::string durable_text(const disk_t& d, const string& path) {
        auto b = d.durable(path);
        if (!b) {
            return "<none>";
        }
        return std::string(reinterpret_cast<const char*>(b->data()), b->size());
    }

    // A file written without a sync: its bytes in the log only
    expected<void, io::error> write_unsynced(const string& path, const std::string& text) {
        auto f = io::open(path, io::open_flags::write | io::open_flags::create | io::open_flags::truncate);
        if (!f) {
            return unexpected<io::error>(f.error());
        }
        auto w = f->write(span<const byte>(reinterpret_cast<const byte*>(text.data()), text.size()));
        (void)f->close();
        if (!w) {
            return unexpected<io::error>(w.error());
        }
        return {};
    }
}

TEST(SimulatedDisk_Tests, FreshDiskHasRootAndTmpAndRoutesIo) {
    disk_t d;
    EXPECT_FALSE(d.installed());
    d.install();
    EXPECT_TRUE(d.installed());
    auto root = io::stat("/");
    ASSERT_TRUE(root);
    EXPECT_TRUE(root->is_directory());
    EXPECT_TRUE(io::is_directory("/tmp"));
    EXPECT_EQ(io::temp_dir(), string("/tmp"));
    // a path the real file system does not have: made on the disk alone
    ASSERT_TRUE(io::mkdir("/sgcl-simulated-only"));
    ASSERT_TRUE(io::write_file("/sgcl-simulated-only/a.txt", string("hello")));
    EXPECT_EQ(text_at("/sgcl-simulated-only/a.txt"), "hello");
    d.uninstall();
    EXPECT_FALSE(d.installed());
    struct ::stat st;
    EXPECT_NE(::stat("/sgcl-simulated-only", &st), 0);   // never on the real disk
    EXPECT_FALSE(io::exists("/sgcl-simulated-only/a.txt"));
}

TEST(SimulatedDisk_Tests, DestructorUninstalls) {
    {
        disk_t d;
        d.install();
        ASSERT_TRUE(io::write_file("/only-here", string("x")));
    }
    EXPECT_FALSE(io::exists("/only-here"));
}

TEST(SimulatedDisk_Tests, OpenFlagsAsOpen2) {
    disk_t d;
    d.install();
    // no create: ENOENT
    EXPECT_EQ(code_of(io::open("/f")), ENOENT);
    ASSERT_TRUE(io::write_file("/f", string("abcdef")));
    // create | exclusive on an existing file: EEXIST
    EXPECT_EQ(code_of(io::open("/f", io::open_flags::write | io::open_flags::create | io::open_flags::exclusive)), EEXIST);
    // append: every write at the end, whatever the position
    {
        auto f = io::open("/f", io::open_flags::write | io::open_flags::append);
        ASSERT_TRUE(f);
        ASSERT_TRUE(f->seek(0));
        ASSERT_TRUE(f->write(string("gh")));
        ASSERT_TRUE(f->close());
    }
    EXPECT_EQ(text_at("/f"), "abcdefgh");
    // write alone neither truncates nor appends: bytes over the start
    {
        auto f = io::open("/f", io::open_flags::write);
        ASSERT_TRUE(f);
        ASSERT_TRUE(f->write(string("XY")));
        ASSERT_TRUE(f->close());
    }
    EXPECT_EQ(text_at("/f"), "XYcdefgh");
    // truncate: empty first
    {
        auto f = io::open("/f", io::open_flags::write | io::open_flags::truncate);
        ASSERT_TRUE(f);
        ASSERT_TRUE(f->close());
    }
    EXPECT_EQ(io::stat("/f")->size, 0u);
    // a directory opened for writing: EISDIR; for reading: a file of it
    EXPECT_EQ(code_of(io::open("/tmp", io::open_flags::write)), EISDIR);
    EXPECT_TRUE(io::open("/tmp"));
    // a read of a file opened for writing alone: EBADF
    auto w = io::open("/f", io::open_flags::write);
    ASSERT_TRUE(w);
    byte one[1];
    EXPECT_EQ(code_of(w->read(one)), EBADF);
}

TEST(SimulatedDisk_Tests, ReadWriteSeekPositionedAndStat) {
    disk_t d;
    d.install();
    auto f = io::open("/g", io::open_flags::read | io::open_flags::write | io::open_flags::create, io::permissions(0640));
    ASSERT_TRUE(f);
    ASSERT_TRUE(f->write(string("0123456789")));
    EXPECT_EQ(*f->seek(2), 2u);
    byte buf[4];
    auto n = f->read(buf);
    ASSERT_TRUE(n);
    EXPECT_EQ(*n, 4u);
    EXPECT_EQ(std::string(reinterpret_cast<char*>(buf), 4), "2345");
    EXPECT_EQ(*f->seek(0, io::seek_from::current), 6u);
    EXPECT_EQ(*f->seek(-1, io::seek_from::end), 9u);
    EXPECT_EQ(code_of(f->seek(-20, io::seek_from::end)), EINVAL);
    // pread and pwrite: the position untouched
    ASSERT_TRUE(f->write_at(span<const byte>(reinterpret_cast<const byte*>("ab"), 2), 12));   // past the end: a hole of zeros
    EXPECT_EQ(*f->seek(0, io::seek_from::current), 9u);
    byte at[3];
    ASSERT_EQ(*f->read_at(at, 9), 3u);
    EXPECT_EQ(at[0], byte('9'));
    EXPECT_EQ(at[1], byte(0));
    EXPECT_EQ(at[2], byte(0));
    auto st = f->stat();
    ASSERT_TRUE(st);
    EXPECT_EQ(st->size, 14u);
    EXPECT_TRUE(st->is_regular());
    EXPECT_EQ(unsigned(st->mode), 0640u);
    EXPECT_EQ(st->links, 1u);
    EXPECT_EQ(st->name, string("g"));
    ASSERT_TRUE(f->truncate(3));
    EXPECT_EQ(f->stat()->size, 3u);
    ASSERT_TRUE(f->chmod(io::permissions(0600)));
    EXPECT_EQ(unsigned(io::stat("/g")->mode), 0600u);
    // a read at the end: 0
    byte end[2];
    EXPECT_EQ(*f->read_at(end, 3), 0u);
    ASSERT_TRUE(f->close());
    EXPECT_TRUE(f->is_closed());
    EXPECT_EQ(f->fd(), -1);
    EXPECT_EQ(code_of(f->read(buf)), EBADF);
    EXPECT_TRUE(f->close());   // a second close succeeds, as io::file's does
}

TEST(SimulatedDisk_Tests, DirectoriesAsRmdirAndRename) {
    disk_t d;
    d.install();
    ASSERT_TRUE(io::mkdir("/a"));
    EXPECT_EQ(code_of(io::mkdir("/a")), EEXIST);
    EXPECT_EQ(code_of(io::mkdir("/missing/b")), ENOENT);
    ASSERT_TRUE(io::write_file("/a/x", string("1")));
    EXPECT_EQ(code_of(io::remove("/a")), ENOTEMPTY);
    EXPECT_EQ(code_of(io::remove("/")), EBUSY);
    // a file over a file: replaced (rename(2))
    ASSERT_TRUE(io::write_file("/a/y", string("2")));
    ASSERT_TRUE(io::rename("/a/x", "/a/y"));
    EXPECT_EQ(text_at("/a/y"), "1");
    EXPECT_FALSE(io::exists("/a/x"));
    // a directory into its own subtree: EINVAL
    ASSERT_TRUE(io::mkdir("/a/sub"));
    EXPECT_EQ(code_of(io::rename("/a", "/a/sub/moved")), EINVAL);
    // a file over a directory: EISDIR; a directory over a file: ENOTDIR
    EXPECT_EQ(code_of(io::rename("/a/y", "/a/sub")), EISDIR);
    EXPECT_EQ(code_of(io::rename("/a/sub", "/a/y")), ENOTDIR);
    // a directory over an empty directory: replaced; over one with entries: ENOTEMPTY
    ASSERT_TRUE(io::mkdir("/e"));
    ASSERT_TRUE(io::rename("/a/sub", "/e"));
    EXPECT_FALSE(io::exists("/a/sub"));
    EXPECT_TRUE(io::is_directory("/e"));
    ASSERT_TRUE(io::mkdir("/f"));
    ASSERT_TRUE(io::rename("/f", "/a/f"));
    EXPECT_EQ(code_of(io::rename("/e", "/a")), ENOTEMPTY);
    // the listing in the order of the names
    auto list = io::read_dir("/a");
    ASSERT_TRUE(list);
    ASSERT_EQ(list->size(), 2u);
    EXPECT_EQ((*list)[0].name, string("f"));
    EXPECT_TRUE((*list)[0].is_directory());
    EXPECT_EQ((*list)[1].name, string("y"));
    EXPECT_EQ((*list)[1].path, string("/a/y"));
    EXPECT_EQ(code_of(io::read_dir("/a/y")), ENOTDIR);
    // relative paths and dot-dots against "/"
    EXPECT_EQ(text_at("a/f/../y"), "1");
    // mkdir_all, remove_all
    ASSERT_TRUE(io::mkdir_all("/p/q/r"));
    ASSERT_TRUE(io::write_file("/p/q/r/z", string("z")));
    ASSERT_TRUE(io::remove_all("/p"));
    EXPECT_FALSE(io::exists("/p"));
    EXPECT_TRUE(io::remove_all("/p"));   // nothing there: no error
}

TEST(SimulatedDisk_Tests, LinksAsLinkAndSymlink) {
    disk_t d;
    d.install();
    ASSERT_TRUE(io::write_file("/t", string("target")));
    ASSERT_TRUE(io::link("/t", "/h"));
    EXPECT_EQ(io::stat("/t")->links, 2u);
    ASSERT_TRUE(io::remove("/t"));
    EXPECT_EQ(text_at("/h"), "target");
    EXPECT_EQ(io::stat("/h")->links, 1u);
    EXPECT_EQ(code_of(io::link("/tmp", "/dirlink")), EPERM);   // a hard link to a directory
    ASSERT_TRUE(io::symlink("/h", "/s"));
    EXPECT_EQ(*io::read_link("/s"), string("/h"));
    EXPECT_TRUE(io::lstat("/s")->is_symlink());
    EXPECT_TRUE(io::stat("/s")->is_regular());
    EXPECT_EQ(text_at("/s"), "target");
    EXPECT_EQ(code_of(io::read_link("/h")), EINVAL);
    EXPECT_EQ(code_of(io::symlink("/x", "/s")), EEXIST);
    // a loop: ELOOP (40 links, as Linux)
    ASSERT_TRUE(io::symlink("/l2", "/l1"));
    ASSERT_TRUE(io::symlink("/l1", "/l2"));
    EXPECT_EQ(code_of(io::stat("/l1")), ELOOP);
    // a dangling link: lstat finds it, stat does not
    ASSERT_TRUE(io::symlink("/nowhere", "/dangling"));
    EXPECT_TRUE(io::lstat("/dangling"));
    EXPECT_EQ(code_of(io::stat("/dangling")), ENOENT);
    // an unlinked file stays readable while it is open, and goes with its last close
    auto f = io::open("/h");
    ASSERT_TRUE(f);
    ASSERT_TRUE(io::remove("/h"));
    byte buf[6];
    EXPECT_EQ(*f->read(buf), 6u);
    ASSERT_TRUE(f->close());
    EXPECT_EQ(d.get_statistics().files, 0u);
}

TEST(SimulatedDisk_Tests, PathLimits) {
    disk_t d;
    d.install();
    EXPECT_EQ(code_of(io::stat("")), ENOENT);
    EXPECT_EQ(code_of(io::stat(string(std::string(5000, 'a')))), ENAMETOOLONG);
    EXPECT_EQ(code_of(io::stat(string("/" + std::string(300, 'n')))), ENAMETOOLONG);
    ASSERT_TRUE(io::write_file("/file", string("x")));
    EXPECT_EQ(code_of(io::stat("/file/below")), ENOTDIR);
    EXPECT_EQ(code_of(io::stat("/file/")), ENOTDIR);
}

TEST(SimulatedDisk_Tests, CopiesAndUsage) {
    disk_t d(disk_t::options{.capacity = 1 << 20});
    d.install();
    ASSERT_TRUE(io::mkdir_all("/src/deep"));
    ASSERT_TRUE(io::write_file("/src/deep/f", string("payload"), io::permissions(0604)));
    ASSERT_TRUE(io::symlink("deep/f", "/src/link"));
    ASSERT_TRUE(io::copy_file("/src/deep/f", "/copy"));
    EXPECT_EQ(text_at("/copy"), "payload");
    EXPECT_EQ(unsigned(io::stat("/copy")->mode), 0604u);
    ASSERT_TRUE(io::copy_dir("/src", "/dst"));
    EXPECT_EQ(text_at("/dst/deep/f"), "payload");
    EXPECT_EQ(*io::read_link("/dst/link"), string("deep/f"));
    EXPECT_EQ(code_of(io::copy_dir("/src", "/dst")), EEXIST);
    EXPECT_TRUE(io::copy_dir("/src", "/dst", {.overwrite = true}));
    auto u = io::disk_usage("/");
    ASSERT_TRUE(u);
    EXPECT_EQ(u->total, uint64_t(1) << 20);
    EXPECT_EQ(u->used, 3u * 7u);   // three files of 7 bytes
    EXPECT_EQ(u->available, u->total - u->used);
}

TEST(SimulatedDisk_Tests, ProcessCrashKeepsEveryCompletedWrite) {
    disk_t d;
    d.install();
    ASSERT_TRUE(write_unsynced("/w", "kept"));
    auto open_before = io::open("/w");
    ASSERT_TRUE(open_before);
    d.crash(io::crash_kind::process);
    EXPECT_EQ(text_at("/w"), "kept");
    byte b[4];
    EXPECT_EQ(code_of(open_before->read(b)), EIO);   // opened before the crash
    EXPECT_EQ(d.get_statistics().crashes, 1u);
}

TEST(SimulatedDisk_Tests, PowerLossKeepsWhatSyncMadeDurable) {
    disk_t d;
    d.install();
    ASSERT_TRUE(io::mkdir("/data"));
    auto dir = io::open("/data");
    ASSERT_TRUE(dir);
    ASSERT_TRUE(dir->sync());   // the directory's name of /data durable
    auto f = io::open("/data/log", io::open_flags::write | io::open_flags::create);
    ASSERT_TRUE(f);
    ASSERT_TRUE(f->write(string("synced")));
    ASSERT_TRUE(f->sync());    // the file's data and metadata durable...
    ASSERT_TRUE(dir->sync());  // ...and its name, by the directory's sync
    EXPECT_EQ(durable_text(d, "/data/log"), "synced");
    ASSERT_TRUE(f->write(string("+lost?")));
    d.crash(io::crash_kind::power);
    const std::string after = text_at("/data/log");
    // the durable part always, the unsynced tail whole or not at all (one sector)
    EXPECT_TRUE(after == "synced" || after == "synced+lost?") << after;
    EXPECT_EQ(code_of(f->write(string("x"))), EIO);
}

TEST(SimulatedDisk_Tests, NameNotDurableWithoutTheDirectorysSync) {
    // fsync(2): the file's sync does not make its directory entry durable.
    // Over seeds the entry is lost in some power losses; with the
    // directory's sync never
    int lost = 0;
    for (uint64_t seed = 1; seed <= 64; ++seed) {
        disk_t d(disk_t::options{.seed = seed});
        d.install();
        auto f = io::open("/n", io::open_flags::write | io::open_flags::create);
        ASSERT_TRUE(f);
        ASSERT_TRUE(f->write(string("data")));
        ASSERT_TRUE(f->sync());
        d.crash(io::crash_kind::power);
        if (!io::exists("/n")) {
            ++lost;
        } else {
            EXPECT_EQ(text_at("/n"), "data");   // there: its data, synced
        }
    }
    EXPECT_GT(lost, 0);
    EXPECT_LT(lost, 64);
    for (uint64_t seed = 1; seed <= 64; ++seed) {
        disk_t d(disk_t::options{.seed = seed});
        d.install();
        auto f = io::open("/n", io::open_flags::write | io::open_flags::create);
        ASSERT_TRUE(f);
        ASSERT_TRUE(f->write(string("data")));
        ASSERT_TRUE(f->sync());
        ASSERT_TRUE(io::open("/")->sync());
        d.crash(io::crash_kind::power);
        EXPECT_EQ(text_at("/n"), "data") << "seed " << seed;
    }
}

TEST(SimulatedDisk_Tests, BarrierOrdersWhatPersists) {
    // writes before a barrier persist before any after it: B kept means A kept
    int b_kept = 0;
    for (uint64_t seed = 1; seed <= 200; ++seed) {
        disk_t d(disk_t::options{.seed = seed});
        ASSERT_TRUE(d.add_file("/a", string("....")));
        ASSERT_TRUE(d.add_file("/b", string("....")));
        d.install();
        auto a = io::open("/a", io::open_flags::write);
        auto b = io::open("/b", io::open_flags::write);
        ASSERT_TRUE(a && b);
        ASSERT_TRUE(a->write(string("AAAA")));
        ASSERT_TRUE(a->barrier());
        ASSERT_TRUE(b->write(string("BBBB")));
        d.crash(io::crash_kind::power);
        const bool ak = text_at("/a") == "AAAA";
        const bool bk = text_at("/b") == "BBBB";
        EXPECT_TRUE(!bk || ak) << "seed " << seed;
        b_kept += bk;
    }
    EXPECT_GT(b_kept, 0);
}

TEST(SimulatedDisk_Tests, SyncDataMakesTheDataDurable) {
    // io's sync_data: the data durable on every system (fdatasync, macOS's
    // F_FULLFSYNC); barrier() alone orders without making anything durable
    {
        disk_t d;
        ASSERT_TRUE(d.add_file("/f", string("old")));
        d.install();
        auto f = io::open("/f", io::open_flags::write);
        ASSERT_TRUE(f->write(string("new")));
        ASSERT_TRUE(f->sync_data());
        EXPECT_EQ(durable_text(d, "/f"), "new");
    }
    {
        disk_t d;
        ASSERT_TRUE(d.add_file("/f", string("old")));
        d.install();
        auto f = io::open("/f", io::open_flags::write);
        ASSERT_TRUE(f->write(string("new")));
        ASSERT_TRUE(f->barrier());
        EXPECT_EQ(durable_text(d, "/f"), "old");
    }
    // O_SYNC: each write durable when it returns
    {
        disk_t d;
        ASSERT_TRUE(d.add_file("/f", string("old")));
        d.install();
        auto f = io::open("/f", io::open_flags::write | io::open_flags::sync);
        ASSERT_TRUE(f->write(string("now")));
        EXPECT_EQ(durable_text(d, "/f"), "now");
    }
}

TEST(SimulatedDisk_Tests, TornWritesOnlyAtSectorBoundaries) {
    // a write of 8 sectors over 8 sectors of zeros, never synced: after a
    // power loss each sector is all old or all new, and some losses keep a
    // part of the write (torn)
    uint64_t torn = 0;
    for (uint64_t seed = 1; seed <= 100; ++seed) {
        disk_t d(disk_t::options{.seed = seed, .sector = 512, .torn = 1.0});
        ASSERT_TRUE(d.add_file("/s", span<const byte>(std::vector<byte>(4096, byte(0)))));
        d.install();
        auto f = io::open("/s", io::open_flags::write);
        std::vector<byte> ones(4096, byte(1));
        ASSERT_TRUE(f->write(span<const byte>(ones.data(), ones.size())));
        d.crash(io::crash_kind::power);
        auto after = io::read_file("/s");
        ASSERT_TRUE(after);
        ASSERT_EQ(after->size(), 4096u);
        for (size_t s = 0; s < 8; ++s) {
            const byte first = (*after)[s * 512];
            for (size_t i = 1; i < 512; ++i) {
                ASSERT_EQ((*after)[s * 512 + i], first) << "seed " << seed << " sector " << s;
            }
        }
        torn += d.get_statistics().torn_writes;
    }
    EXPECT_GT(torn, 0u);
}

TEST(SimulatedDisk_Tests, AtomicWriteFileIsOldOrNewAfterPowerLoss) {
    for (uint64_t seed = 1; seed <= 100; ++seed) {
        disk_t d(disk_t::options{.seed = seed, .sector = 4});
        ASSERT_TRUE(d.add_file("/cfg", string("old-version")));
        d.install();
        ASSERT_TRUE(io::write_file("/cfg", string("the-new-version"), io::write_options{.atomic = true}));
        d.crash(io::crash_kind::power);
        EXPECT_EQ(text_at("/cfg"), "the-new-version") << "seed " << seed;   // synced and renamed, the directory synced: durable
    }
    // a plain write, torn at 4-byte sectors: some loss keeps neither whole
    int mixed = 0;
    for (uint64_t seed = 1; seed <= 100; ++seed) {
        disk_t d(disk_t::options{.seed = seed, .sector = 4, .torn = 1.0});
        ASSERT_TRUE(d.add_file("/cfg", string("old-version")));
        d.install();
        ASSERT_TRUE(io::write_file("/cfg", string("the-new-version")));
        d.crash(io::crash_kind::power);
        const auto t = text_at("/cfg");
        mixed += t != "old-version" && t != "the-new-version";
    }
    EXPECT_GT(mixed, 0);
}

TEST(SimulatedDisk_Tests, FailedSyncLosesTheWritesForGood) {
    // fsync(2) after a write-back error: the failed writes are not written
    // again by a later sync. A seed whose first sync fails and second
    // succeeds (sync_error 0.5, the draws keyed by the file and its count)
    bool seen = false;
    for (uint64_t seed = 1; seed <= 200 && !seen; ++seed) {
        disk_t d(disk_t::options{.seed = seed, .sync_error = 0.5});
        ASSERT_TRUE(d.add_file("/j", string("")));
        d.install();
        auto f = io::open("/j", io::open_flags::write);
        ASSERT_TRUE(f->write(string("first")));
        auto s1 = f->sync();
        if (s1) {
            continue;
        }
        EXPECT_EQ(code_of(s1), EIO);
        EXPECT_EQ(text_at("/j"), "first");   // still what reads see
        auto s2 = f->sync();
        if (!s2) {
            continue;
        }
        seen = true;
        EXPECT_EQ(durable_text(d, "/j"), "");   // the second sync made nothing durable of the first write
        d.crash(io::crash_kind::power);
        EXPECT_EQ(text_at("/j"), "");
        EXPECT_GE(d.get_statistics().lost_writes, 1u);
    }
    EXPECT_TRUE(seen);
}

TEST(SimulatedDisk_Tests, CapacityShortWriteThenNoSpace) {
    disk_t d(disk_t::options{.capacity = 1000});
    d.install();
    auto f = io::open("/big", io::open_flags::write | io::open_flags::create);
    ASSERT_TRUE(f);
    std::vector<byte> data(1500, byte('z'));
    auto w = f->write(span<const byte>(data.data(), data.size()));
    EXPECT_EQ(code_of(w), ENOSPC);   // 1000 written by the first call, the loop's second refused
    EXPECT_EQ(f->stat()->size, 1000u);
    EXPECT_EQ(code_of(f->allocate(2000)), ENOSPC);
    ASSERT_TRUE(f->truncate(100));
    ASSERT_TRUE(f->allocate(500));   // within the capacity now
    EXPECT_EQ(f->stat()->size, 500u);
}

TEST(SimulatedDisk_Tests, FaultRates) {
    {
        disk_t d(disk_t::options{.read_error = 1.0});
        ASSERT_TRUE(d.add_file("/r", string("abc")));
        d.install();
        EXPECT_EQ(code_of(io::read_file("/r")), EIO);
        EXPECT_GE(d.get_statistics().faults, 1u);
    }
    {
        disk_t d(disk_t::options{.write_error = 1.0});
        d.install();
        EXPECT_EQ(code_of(io::write_file("/w", string("abc"))), EIO);
    }
    {
        // corruption: one bit flipped in each sector read, in what is given only
        disk_t d(disk_t::options{.sector = 8, .corruption = 1.0});
        ASSERT_TRUE(d.add_file("/c", string("AAAAAAAABBBBBBBB")));
        d.install();
        auto got = io::read_file("/c");
        ASSERT_TRUE(got);
        ASSERT_EQ(got->size(), 16u);
        const std::string want = "AAAAAAAABBBBBBBB";
        for (int s = 0; s < 2; ++s) {
            int bits = 0;
            for (int i = 0; i < 8; ++i) {
                bits += std::popcount(unsigned(std::to_integer<unsigned char>((*got)[size_t(s * 8 + i)]) ^ (unsigned char)want[size_t(s * 8 + i)]));
            }
            EXPECT_EQ(bits, 1) << "sector " << s;
        }
        EXPECT_EQ(durable_text(d, "/c"), want);   // the medium unchanged
    }
}

TEST(SimulatedDisk_Tests, LocksOfOpenFileDescriptions) {
    disk_t d;
    d.install();
    auto a = io::open("/lock", io::open_flags::read | io::open_flags::write | io::open_flags::create);
    auto b = io::open("/lock", io::open_flags::read | io::open_flags::write);
    ASSERT_TRUE(a && b);
    auto la = io::lock_file(*a);
    ASSERT_TRUE(la);
    auto lb = io::lock_file(*b, {.timeout = duration::zero()});
    ASSERT_FALSE(lb);
    EXPECT_TRUE(lb.error().is_timeout());   // EWOULDBLOCK
    // shared locks share; a range is another family
    auto range = io::lock_file(*b, {.offset = 10, .length = 5, .timeout = duration::zero()});
    EXPECT_TRUE(range);
    ASSERT_TRUE(la->unlock());
    auto again = io::lock_file(*b, {.timeout = duration::zero()});
    EXPECT_TRUE(again);
    // a close gives the lock back
    ASSERT_TRUE(b->close());
    EXPECT_TRUE(io::lock_file(*a, {.timeout = duration::zero()}));
    // a crash gives every lock back
    auto c = io::open("/lock", io::open_flags::read | io::open_flags::write);
    auto held = io::lock_file(*c);
    ASSERT_TRUE(held);
    d.crash(io::crash_kind::process);
    auto e = io::open("/lock", io::open_flags::read | io::open_flags::write);
    EXPECT_TRUE(io::lock_file(*e, {.timeout = duration::zero()}));
}

TEST(SimulatedDisk_Tests, RunRoutesATaskWithoutInstall) {
    disk_t d;
    disk_t other;
    ASSERT_TRUE(d.add_file("/where", string("disk one")));
    ASSERT_TRUE(other.add_file("/where", string("disk two")));
    other.install();
    auto read_where = []() -> async::task<string> {
        auto t = co_await io::async_read_text("/where");
        co_return t ? *t : string("none");
    };
    EXPECT_EQ(d.run(read_where()).wait(), string("disk one"));
    EXPECT_EQ(read_where().wait(), string("disk two"));   // a task of no disk: the installed one
    // a task started by a task of the disk is the disk's too
    auto nested = [read_where]() -> async::task<string> {
        auto t = async::spawn(read_where());
        co_return co_await t;
    };
    EXPECT_EQ(d.run(nested()).wait(), string("disk one"));
}

TEST(SimulatedDisk_Tests, SetupImportAndDurable) {
    sgcl_test::TempDir real("simdisk");
    const std::string root = real.path().string();
    ASSERT_EQ(::mkdir((root + "/sub").c_str(), 0755), 0);
    {
        int fd = ::open((root + "/sub/file.txt").c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
        ASSERT_GE(fd, 0);
        ASSERT_EQ(::write(fd, "imported", 8), 8);
        ::close(fd);
        ASSERT_EQ(::symlink("sub/file.txt", (root + "/ln").c_str()), 0);
    }
    disk_t d;
    ASSERT_TRUE(d.import(string(root), "/fixtures"));
    EXPECT_EQ(durable_text(d, "/fixtures/sub/file.txt"), "imported");
    d.install();
    EXPECT_EQ(text_at("/fixtures/ln"), "imported");
    EXPECT_TRUE(io::lstat("/fixtures/ln")->is_symlink());
    // add_file: its directories made, durable; over a directory: EEXIST
    ASSERT_TRUE(d.add_file("/x/y/z.txt", string("deep")));
    EXPECT_EQ(durable_text(d, "/x/y/z.txt"), "deep");
    EXPECT_EQ(code_of(d.add_file("/x/y", string("not a dir"))), EEXIST);
    EXPECT_EQ(code_of(d.durable("/x")), EISDIR);
    EXPECT_EQ(code_of(d.durable("/none")), ENOENT);
    EXPECT_EQ(code_of(d.import("/sgcl-no-such-real-dir", "/i")), ENOENT);
    auto st = d.get_statistics();
    EXPECT_EQ(st.files, 2u);
    EXPECT_EQ(st.bytes, 12u);
}

// A real directory's path with a NUL inside is refused before the system
// (errc::invalid_path, as every io path): opendir would read the directory
// cut at the NUL. On the old code "<empty>\0x" imported the empty directory
// <empty>, and "<real>\0x" of a directory holding an entry never ended: each
// entry's path "<real>\0x/<entry>" was cut back to <real>, a directory,
// walked again (the first ASSERT stops the old code before it) (DESIGN 1512)
TEST(SimulatedDisk_Tests, ImportRefusesARealPathWithANul) {
    sgcl_test::TempDir real("simdisk-nul");
    const std::string root = real.path().string();
    ASSERT_EQ(::mkdir((root + "/empty").c_str(), 0755), 0);
    {
        int fd = ::open((root + "/file.txt").c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
        ASSERT_GE(fd, 0);
        ASSERT_EQ(::write(fd, "cut", 3), 3);
        ::close(fd);
    }
    disk_t d;
    auto empty = d.import(string(root + "/empty" + std::string("\0x", 2)), "/e");
    ASSERT_FALSE(empty) << "the cut directory imported";
    EXPECT_EQ(empty.error().code(), io::errc::invalid_path);
    EXPECT_EQ(code_of(d.durable("/e")), ENOENT);   // not even the place it would go made
    auto r = d.import(string(root + std::string("\0x", 2)), "/i");
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), io::errc::invalid_path);
    EXPECT_EQ(r.error().op(), "import");
    EXPECT_EQ(code_of(d.durable("/i/file.txt")), ENOENT);   // nothing of the cut directory imported
    EXPECT_EQ(d.get_statistics().files, 0u);
    // a separator after the NUL too: refused alike
    EXPECT_EQ(d.import(string(root + std::string("\0/..", 4)), "/j").error().code(), io::errc::invalid_path);
    ASSERT_TRUE(d.import(string(root), "/i"));   // the whole path imports
    EXPECT_EQ(durable_text(d, "/i/file.txt"), "cut");
}

TEST(SimulatedDisk_Tests, TheSameSeedTheSameSurvivors) {
    auto survivors = [](uint64_t seed) {
        disk_t d(disk_t::options{.seed = seed, .sector = 16});
        d.install();
        for (int i = 0; i < 20; ++i) {
            (void)write_unsynced(string("/f" + std::to_string(i)), std::string(40, char('a' + i)));
        }
        d.crash(io::crash_kind::power);
        std::string seen;
        for (int i = 0; i < 20; ++i) {
            seen += text_at(string("/f" + std::to_string(i)));
            seen += '|';
        }
        return seen;
    };
    EXPECT_EQ(survivors(7), survivors(7));
    EXPECT_NE(survivors(7), survivors(8));
}

TEST(SimulatedDisk_Tests, MemoryOfThePendingLogIsLinear) {
    // n appended writes of 4 KiB, none persisted: each write's bytes are held
    // twice (the log's entry, made first, and the file's buffer in the
    // volatile tree, a std::vector), and the buffer grows as std::vector
    // grows (libc++ and libstdc++ double it, MSVC adds half): up to twice the
    // file's size, and for the moment of a growth the old buffer and the new
    // one at once. The peak is at the last growth: the log's bytes, the old
    // buffer and the new one, 4 x the file's size with doubling at most (a
    // growth from 128 KiB at n = 50, from 512 KiB at 4n: 10486 B a write
    // between them). growth() replays that sequence on a vector of its own;
    // the bounds are its figures per write plus an entry's own words (232 B
    // of SimPending in the log's deque, the pending set's 32 B node and its
    // buckets: about 300 B; 512 allowed). A third copy of the bytes (4 KiB a
    // write) is beyond them. Measured on libc++ (macOS, Debug): peak
    // 10679.8 B a write against growth()'s 10485.8 (194 B of words),
    // allocated 14869.3 B against 14581.8 (288 B of words)
    struct Growth {
        size_t peak = 0;
        size_t allocated = 0;
    };
    auto growth = [](size_t n) {
        constexpr size_t w = 4096;
        std::vector<std::byte> file;
        Growth g;
        for (size_t i = 0; i < n; ++i) {
            const size_t log = (i + 1) * w;   // the log's copies, this write's included
            const size_t before = file.capacity();
            file.resize((i + 1) * w);
            const size_t after = file.capacity();
            const size_t moved = after != before ? after : 0;   // the new buffer beside the old one
            g.peak = std::max(g.peak, log + before + moved);
            g.allocated += w + moved;
        }
        return g;
    };
    constexpr size_t first = 50;
    constexpr size_t factor = 4;
    constexpr double words = 512;
    const Growth g1 = growth(first);
    const Growth g4 = growth(factor * first);
    const double per_write = double((factor - 1) * first);
    const double peak_per_unit = double(g4.peak - g1.peak) / per_write + words;
    const double allocated_per_unit = double(g4.allocated - g1.allocated) / per_write + words;
    EXPECT_MEMORY_LINEAR([](size_t n) { return n; },
                         [](size_t n) {
                             disk_t d;
                             d.install();
                             auto f = io::open("/m", io::open_flags::write | io::open_flags::create);
                             std::vector<byte> block(4096, byte(7));
                             for (size_t i = 0; i < n; ++i) {
                                 (void)f->write(span<const byte>(block.data(), block.size()));
                             }
                             return f->stat()->size;
                         },
                         memory_linearity::Options{.n = first,
                                                   .factor = factor,
                                                   .peak_per_unit = peak_per_unit,
                                                   .allocated_per_unit = allocated_per_unit});
}

TEST(SimulatedDisk_Tests, OffsetsAtTheEdgeOfOffT) {
    // pwrite(2), pread(2), ftruncate(2) on offsets past off_t's range:
    // EINVAL; a write that would end past it short, then EFBIG; nothing
    // written out of the file's bytes, the file as it was
    disk_t d;
    d.install();
    auto f = io::open("/edge", io::open_flags::read | io::open_flags::write | io::open_flags::create);
    ASSERT_TRUE(f);
    ASSERT_TRUE(f->write(string("0123")));
    const std::vector<byte> data(100, byte('x'));
    const span<const byte> bytes(data.data(), data.size());
    constexpr uint64_t max = uint64_t(INT64_MAX);
    EXPECT_EQ(code_of(f->write_at(bytes, UINT64_MAX - 10)), EINVAL);
    EXPECT_EQ(code_of(f->write_at(bytes, max + 1)), EINVAL);
    EXPECT_EQ(code_of(f->write_at(bytes, max)), EFBIG);
    EXPECT_EQ(*f->write_at(slice<const byte>(), UINT64_MAX), 0u);   // nothing to write: no call, as io's own loop
    // 10 bytes fit before the end of off_t: more than the disk holds
    EXPECT_EQ(code_of(f->write_at(bytes, max - 10)), ENOSPC);
    byte room[8];
    EXPECT_EQ(code_of(f->read_at(room, max + 1)), EINVAL);
    EXPECT_EQ(*f->read_at(room, max), 0u);
    EXPECT_EQ(code_of(f->truncate(max + 1)), EINVAL);
    // the position at the edge, then a write: EFBIG
    EXPECT_EQ(*f->seek(int64_t(max)), max);
    EXPECT_EQ(code_of(f->write(bytes)), EFBIG);
    EXPECT_EQ(f->stat()->size, 4u);
    EXPECT_EQ(text_at("/edge"), "0123");
    ASSERT_TRUE(f->close());
}

TEST(SimulatedDisk_Tests, SeekPastTheEndOfOffT) {
    // lseek(2): a position before the beginning EINVAL, one that off_t
    // cannot hold EOVERFLOW (never a wrapped sum)
    disk_t d;
    d.install();
    auto f = io::open("/s", io::open_flags::read | io::open_flags::write | io::open_flags::create);
    ASSERT_TRUE(f);
    ASSERT_TRUE(f->write(string("0123456789")));
    EXPECT_EQ(*f->seek(INT64_MAX), uint64_t(INT64_MAX));
    EXPECT_EQ(code_of(f->seek(1, io::seek_from::current)), EOVERFLOW);
    EXPECT_EQ(code_of(f->seek(INT64_MAX, io::seek_from::current)), EOVERFLOW);
    EXPECT_EQ(*f->seek(0, io::seek_from::current), uint64_t(INT64_MAX));   // a failed seek moves nothing
    EXPECT_EQ(code_of(f->seek(INT64_MAX, io::seek_from::end)), EOVERFLOW);
    EXPECT_EQ(*f->seek(INT64_MAX - 10, io::seek_from::end), uint64_t(INT64_MAX));
    EXPECT_EQ(code_of(f->seek(INT64_MIN, io::seek_from::current)), EINVAL);
    EXPECT_EQ(code_of(f->seek(INT64_MIN)), EINVAL);
    EXPECT_EQ(*f->seek(INT64_MIN + 1, io::seek_from::current), 0u);
    ASSERT_TRUE(f->close());
}

TEST(SimulatedDisk_Tests, PermissionsAndOwnerSurviveAPowerLoss) {
    // the data of a new file persisted before its name (the temporary file
    // of an atomic write is synced before its rename): the file made with
    // its own mode, not a default one
    for (uint64_t seed = 1; seed <= 20; ++seed) {
        disk_t d(disk_t::options{.seed = seed});
        d.install();
        ASSERT_TRUE(io::write_file("/secret", string("key"), io::write_options{.mode = io::permissions(0600), .atomic = true}));
        d.crash(io::crash_kind::power);
        auto st = io::stat("/secret");
        ASSERT_TRUE(st);
        EXPECT_EQ(unsigned(st->mode), 0600u) << "seed " << seed;
        EXPECT_EQ(text_at("/secret"), "key");
    }
    // a chmod and a chown of a new file, synced before the directory: the
    // inode's metadata never dropped for an inode not yet durable (it
    // persists with, or after, the link that made the inode)
    disk_t d;
    d.install();
    auto f = io::open("/n", io::open_flags::write | io::open_flags::create, io::permissions(0640));
    ASSERT_TRUE(f);
    ASSERT_TRUE(f->chmod(io::permissions(0604)));
    ASSERT_TRUE(io::chown("/n", 7, 8));
    ASSERT_TRUE(f->sync());
    ASSERT_TRUE(f->close());
    auto dir = io::open("/");
    ASSERT_TRUE(dir->sync());
    d.crash(io::crash_kind::power);
    auto st = io::stat("/n");
    ASSERT_TRUE(st);
    EXPECT_EQ(unsigned(st->mode), 0604u);
    EXPECT_EQ(st->uid, 7u);
    EXPECT_EQ(st->gid, 8u);
}

TEST(SimulatedDisk_Tests, ThePendingLogIsBoundedByItsEntriesNotOnlyTheirBytes) {
    // the writeback starts at min(capacity, 64 MiB) of pending entries, each
    // counted with its own words: one-byte writes and metadata alone (a
    // chmod loop) hold the log at that bound, not one entry per call
    constexpr uint64_t capacity = uint64_t(1) << 20;
    constexpr size_t calls = 100000;
    {
        disk_t d(disk_t::options{.capacity = capacity});
        d.install();
        auto f = io::open("/one", io::open_flags::write | io::open_flags::create);
        ASSERT_TRUE(f);
        const byte b{1};
        memory_meter m;
        for (size_t i = 0; i < calls; ++i) {
            ASSERT_TRUE(f->write_at(span<const byte>(&b, 1), i % 1024));
        }
        m.stop();
        EXPECT_LT(m.unmanaged().peak_bytes, 4 * capacity);
    }
    {
        disk_t d(disk_t::options{.capacity = capacity});
        ASSERT_TRUE(d.add_file("/meta", string("m")));
        d.install();
        memory_meter m;
        for (size_t i = 0; i < calls; ++i) {
            ASSERT_TRUE(io::chmod("/meta", io::permissions(i % 2 ? 0600 : 0644)));
        }
        m.stop();
        EXPECT_LT(m.unmanaged().peak_bytes, 4 * capacity);
    }
}

TEST(SimulatedDisk_Tests, DeletedOpenFilesLeaveNothingDurable) {
    // anonymous temporary files (create, unlink, write, close) in a loop:
    // their data never reachable by a name, never kept by the durable tree
    // past their last close, whatever the writeback persisted
    constexpr uint64_t capacity = uint64_t(1) << 20;
    disk_t d(disk_t::options{.capacity = capacity});
    d.install();
    const std::vector<byte> block(4096, byte(3));
    memory_meter m;
    for (int i = 0; i < 2000; ++i) {
        auto f = io::open("/anon", io::open_flags::read | io::open_flags::write | io::open_flags::create | io::open_flags::truncate);
        ASSERT_TRUE(f);
        ASSERT_TRUE(io::remove("/anon"));
        ASSERT_TRUE(f->write(span<const byte>(block.data(), block.size())));
        ASSERT_TRUE(f->close());
    }
    m.stop();
    EXPECT_LT(m.unmanaged().peak_bytes, 4 * capacity);   // 8 MiB written in all
    EXPECT_EQ(d.get_statistics().files, 0u);
}

TEST(SimulatedDisk_Tests, RenameBetweenTwoNamesOfOneFileDoesNothing) {
    // rename(2): two hard links of the same file, renamed one onto the
    // other, stay as they are; nothing of it reaches the durable tree,
    // where the target's link may not have persisted (found by the disk's
    // fuzzing: the source's name moved there)
    disk_t d;
    d.install();
    ASSERT_TRUE(io::write_file("/a", string("x")));
    ASSERT_TRUE(io::mkdir("/s"));
    ASSERT_TRUE(io::link("/a", "/s/c"));
    ASSERT_TRUE(io::rename("/a", "/s/c"));
    EXPECT_EQ(text_at("/a"), "x");
    EXPECT_EQ(text_at("/s/c"), "x");
    auto f = io::open("/a");
    ASSERT_TRUE(f->sync());
    auto root = io::open("/");
    ASSERT_TRUE(root->sync());   // "/" alone: /s/c's link still pending
    EXPECT_EQ(durable_text(d, "/a"), "x");
    d.crash(io::crash_kind::power);
    EXPECT_EQ(text_at("/a"), "x");
}

TEST(SimulatedDisk_Tests, ARenameOverANameWaitsForThatNamesLink) {
    // a rename over a name whose own link is still pending: syncing the
    // rename's source directory persists that link first, so a later sync
    // of the target's directory cannot put the replaced file back (found by
    // the disk's fuzzing)
    disk_t d;
    ASSERT_TRUE(d.add_file("/s/keep", string("")));   // /s durable
    d.install();
    ASSERT_TRUE(io::write_file("/b", string("new")));
    ASSERT_TRUE(io::write_file("/s/e", string("old")));
    ASSERT_TRUE(io::rename("/b", "/s/e"));
    auto f = io::open("/s/e");
    ASSERT_TRUE(f->sync());
    ASSERT_TRUE(io::open("/")->sync());
    ASSERT_TRUE(io::open("/s")->sync());
    EXPECT_EQ(durable_text(d, "/s/e"), "new");
    d.crash(io::crash_kind::power);
    EXPECT_EQ(text_at("/s/e"), "new");
}

TEST(SimulatedDisk_Tests, TheEntriesOfANamePersistInOrder) {
    // two names of a file, one replaced by a rename while the other's link
    // is pending: the file stays for the pending link (it may yet persist);
    // a rename over a name unlinked before, its link and unlink pending:
    // those persist first (both found by the disk's fuzzing)
    {
        disk_t d;
        ASSERT_TRUE(d.add_file("/s/keep", string("")));
        d.install();
        ASSERT_TRUE(io::write_file("/a", string("x")));
        ASSERT_TRUE(io::link("/a", "/s/c"));
        ASSERT_TRUE(io::open("/s/c")->sync());
        ASSERT_TRUE(io::write_file("/b", string("y")));
        ASSERT_TRUE(io::rename("/b", "/a"));
        ASSERT_TRUE(io::open("/")->sync());
        ASSERT_TRUE(io::open("/s")->sync());
        EXPECT_EQ(durable_text(d, "/s/c"), "x");
    }
    {
        disk_t d;
        ASSERT_TRUE(d.add_file("/s/keep", string("")));
        d.install();
        ASSERT_TRUE(io::write_file("/a", string("x")));
        ASSERT_TRUE(io::write_file("/s/c", string("y")));
        ASSERT_TRUE(io::remove("/s/c"));
        ASSERT_TRUE(io::rename("/a", "/s/c"));
        ASSERT_TRUE(io::open("/s/c")->sync());
        ASSERT_TRUE(io::open("/")->sync());
        ASSERT_TRUE(io::open("/s")->sync());
        EXPECT_EQ(durable_text(d, "/s/c"), "x");
    }
    // a directory removed after a name in it was: the removal of the name
    // persists first, so the directory made again under the same name takes
    // its place in the durable tree too
    {
        disk_t d;
        d.install();
        ASSERT_TRUE(io::write_file("/a", string("x")));
        ASSERT_TRUE(io::mkdir("/s"));
        ASSERT_TRUE(io::rename("/a", "/s/c"));
        ASSERT_TRUE(io::remove("/s/c"));
        ASSERT_TRUE(io::write_file("/a", string("y")));
        ASSERT_TRUE(io::remove("/s"));
        ASSERT_TRUE(io::mkdir("/s"));
        ASSERT_TRUE(io::link("/a", "/s/e"));
        ASSERT_TRUE(io::open("/s")->sync());
        ASSERT_TRUE(io::open("/")->sync());
        ASSERT_TRUE(io::open("/a")->sync());
        EXPECT_EQ(durable_text(d, "/s/e"), "y");
        EXPECT_EQ(durable_text(d, "/s/c"), "<none>");
    }
}

TEST(SimulatedDisk_Tests, SyncedFilesRemovedBeforeTheirNamesPersistedAreBounded) {
    // temporary files synced and removed with no sync of their directory:
    // each one's data durable (fsync(2)) before its name, its link and
    // unlink pending (a power loss may keep the link alone, and with it the
    // synced data). A real disk frees those blocks only when the unlink
    // commits, and commits when space runs short: the durable tree's bytes
    // beyond the volatile tree's count toward the writeback's limit (64 MiB
    // at the default capacity), whose reaching persists the log. 3000 files
    // of 64 KiB (188 MiB) in two orders: create, write, sync, close, remove;
    // create, remove, write, sync, close (re-review R1: 522 MB for 8000)
    constexpr size_t files = 3000;
    constexpr uint64_t limit = uint64_t(64) << 20;
    const std::vector<byte> block(64 * 1024, byte(5));
    const span<const byte> data(block.data(), block.size());
    for (int order = 0; order < 2; ++order) {
        disk_t d;
        d.install();
        memory_meter m;
        for (size_t i = 0; i < files; ++i) {
            auto f = io::open("/tmp/t", io::open_flags::write | io::open_flags::create | io::open_flags::truncate);
            ASSERT_TRUE(f);
            if (order == 1) {
                ASSERT_TRUE(io::remove("/tmp/t"));
            }
            ASSERT_TRUE(f->write(data));
            ASSERT_TRUE(f->sync());
            ASSERT_TRUE(f->close());
            if (order == 0) {
                ASSERT_TRUE(io::remove("/tmp/t"));
            }
        }
        m.stop();
        // the limit, a file's data in the volatile tree, the log and the
        // pending entry's copy, and the trees' nodes: 16 MiB of slack
        // (measured: 68.9 MB in either order; 200.7 MB before the fix)
        EXPECT_LT(m.unmanaged().peak_bytes, limit + (uint64_t(16) << 20)) << "order " << order;
        EXPECT_EQ(d.get_statistics().files, 0u);
    }
}

TEST(SimulatedDisk_Tests, ASyncedFileKeepsItsDataForAnyPendingLink) {
    // link(2) gives a file a second name; the file's sync made its data
    // durable before any name. Its first name persists and is removed,
    // the second removed too, the file closed: the second name's link and
    // unlink are still pending, so a power loss may keep the link alone,
    // and then that name shows the synced data, never an empty file (the
    // durable inode was dropped at the last close when only the link that
    // made it was looked at). Over seeds both outcomes come
    int shown = 0;
    for (uint64_t seed = 1; seed <= 64; ++seed) {
        disk_t d(disk_t::options{.seed = seed});
        ASSERT_TRUE(d.add_file("/A/keep", string("")));
        ASSERT_TRUE(d.add_file("/B/keep", string("")));
        d.install();
        auto f = io::open("/A/f", io::open_flags::write | io::open_flags::create);
        ASSERT_TRUE(f);
        ASSERT_TRUE(f->write(string("synced")));
        ASSERT_TRUE(f->sync());
        ASSERT_TRUE(io::link("/A/f", "/B/g"));
        ASSERT_TRUE(io::open("/A")->sync());   // /A/f durable
        ASSERT_TRUE(io::remove("/A/f"));
        ASSERT_TRUE(io::open("/A")->sync());   // and its removal: the file has the pending /B/g alone
        ASSERT_TRUE(io::remove("/B/g"));
        ASSERT_TRUE(f->close());
        d.crash(io::crash_kind::power);
        if (io::exists("/B/g")) {
            ++shown;
            EXPECT_EQ(text_at("/B/g"), "synced") << "seed " << seed;
        }
    }
    EXPECT_GT(shown, 0);
    EXPECT_LT(shown, 64);
}

TEST(SimulatedDisk_Tests, AnUnlinkPersistedBeforeAPendingLinkKeepsTheData) {
    // the same file through the other order: its data and first name
    // durable, a second name linked, both removed, the file closed, and
    // only then the first name's removal persisted (its directory's
    // sync). The durable inode loses its last durable name while the
    // second name's link is pending; a power loss that keeps that link
    // and not its unlink shows the synced data (link(2), fsync(2)), never
    // an empty file the program never had (the inode was erased by the
    // persisted unlink: re-review R1a, 16 of 16 shown were empty)
    int shown = 0;
    for (uint64_t seed = 1; seed <= 64; ++seed) {
        disk_t d(disk_t::options{.seed = seed});
        ASSERT_TRUE(d.add_file("/A/keep", string("")));
        ASSERT_TRUE(d.add_file("/B/keep", string("")));
        d.install();
        auto f = io::open("/A/f", io::open_flags::write | io::open_flags::create);
        ASSERT_TRUE(f);
        ASSERT_TRUE(f->write(string("synced")));
        ASSERT_TRUE(f->sync());
        ASSERT_TRUE(io::open("/A")->sync());   // /A/f durable, with its data
        ASSERT_TRUE(io::link("/A/f", "/B/g"));
        ASSERT_TRUE(io::remove("/A/f"));
        ASSERT_TRUE(io::remove("/B/g"));
        ASSERT_TRUE(f->close());
        ASSERT_TRUE(io::open("/A")->sync());   // /A/f's removal durable; /B/g's link and unlink pending
        d.crash(io::crash_kind::power);
        if (io::exists("/B/g")) {
            ++shown;
            EXPECT_EQ(text_at("/B/g"), "synced") << "seed " << seed;
        }
    }
    EXPECT_GT(shown, 0);
    EXPECT_LT(shown, 64);
}

TEST(SimulatedDisk_Tests, ATruncateOutlivesAFailedSync) {
    // fsync(2)'s write-back error loses the file's dirty data, not its
    // size: a truncate is metadata a journal still commits, so a later
    // sync makes it durable (dropped, the durable tree would keep the
    // file's old bytes for good, beyond what the volatile tree holds)
    bool seen = false;
    for (uint64_t seed = 1; seed <= 200 && !seen; ++seed) {
        disk_t d(disk_t::options{.seed = seed, .sync_error = 0.5});
        ASSERT_TRUE(d.add_file("/j", string("old bytes")));
        d.install();
        auto f = io::open("/j", io::open_flags::write);
        ASSERT_TRUE(f->truncate(0));
        if (f->sync()) {
            continue;
        }
        if (!f->sync()) {
            continue;
        }
        seen = true;
        EXPECT_EQ(durable_text(d, "/j"), "");
        d.crash(io::crash_kind::power);
        EXPECT_EQ(text_at("/j"), "");
    }
    EXPECT_TRUE(seen);
}

TEST(SimulatedDisk_Tests, ADirectorysRemovalAndSyncLookAtItsOwnEntriesOnly) {
    // a directory's removal depends on every pending entry inside it, and
    // its sync persists them: both find those entries by the directory,
    // never by a pass over the whole log (re-review R2: mkdir and remove
    // x 10 000 in 0.22 s, x 40 000 in 4.5 s). Each round, nothing synced:
    // /d made, /d/f made and removed, /d removed, which looks at the link
    // and the unlink of f: two entries a round, while the log grows by
    // four. Then a sync of /tmp, which has no pending entry: none
    constexpr uint64_t rounds = 10000;
    disk_t d;
    d.install();
    auto disk = io::detail::sim_disk_here();
    ASSERT_TRUE(disk);
    const uint64_t before = disk->visited;
    for (uint64_t i = 0; i < rounds; ++i) {
        ASSERT_TRUE(io::mkdir("/d"));
        auto f = io::open("/d/f", io::open_flags::write | io::open_flags::create);
        ASSERT_TRUE(f);
        ASSERT_TRUE(f->close());
        ASSERT_TRUE(io::remove("/d/f"));
        ASSERT_TRUE(io::remove("/d"));
    }
    EXPECT_EQ(disk->visited - before, 2 * rounds);
    const uint64_t synced = disk->visited;
    ASSERT_TRUE(io::open("/tmp")->sync());
    EXPECT_EQ(disk->visited - synced, 0u);
}

// move_to_trash is the real file system's (lstat, rename, NSFileManager): on
// an installed disk the path names the disk's file, and the call is refused
// (std::errc::not_supported) before the system is asked (DESIGN 1585). Before,
// it trashed the host's file of the same name: the host's file of the test's
// own, at a path the disk holds too, went to the user's real trash
TEST(SimulatedDisk_Tests, MoveToTrashTouchesNoFileOfTheHost) {
    const std::string host = std::string(sgcl_test::temp_root_str()) + "/sgcl-disk-trash-" + std::to_string(::getpid()) + ".txt";
    ASSERT_TRUE(io::write_file(host, "the host's"));
    string trashed;
    {
        disk_t d;
        d.install();
        ASSERT_TRUE(io::mkdir_all(io::path::dir(string(host))));
        ASSERT_TRUE(io::write_file(host, "the disk's"));
        auto r = io::move_to_trash(host);
        if (r) {
            trashed = *r;   // the old code's: taken out of the trash again below
        } else {
            EXPECT_EQ(r.error().code(), std::errc::not_supported);
            EXPECT_EQ(r.error().op(), "move_to_trash");
        }
        EXPECT_FALSE(r);
        EXPECT_EQ(text_at(string(host)), "the disk's");   // nothing moved on the disk either
    }
    EXPECT_EQ(text_at(string(host)), "the host's");
    if (!trashed.empty()) {
        (void)io::remove_all(trashed);
    }
    EXPECT_TRUE(io::remove(host));
}
