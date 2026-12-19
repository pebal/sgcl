//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Reading 7z. The oracles make the archives: 7-Zip itself (7zz) with every
// method, filter and switch that matters — solid and not, packed and plain
// headers, PPMd of other orders and memories, BCJ2, the branch converters,
// passwords, anti-items — and libarchive (bsdtar) with the methods it
// writes; each archive is of a tree the test makes (text, a program,
// random bytes, an empty file, an empty directory, a symbolic link, a name
// past ASCII), and what we read is compared with the tree. Without the
// tools the tests are skipped. Files go in a directory of their own under
// the system's temporary directory, removed when the test ends.
#include <tests/compress/common.h>
#include <tests/common/linearity.h>
#include <tests/common/memory_meter.h>
#include <tests/source_root.h>

#include <sys/stat.h>

#include <cstdio>
#include <map>
#include <set>
#include <thread>

#if defined(__APPLE__)
#include <CommonCrypto/CommonDigest.h>
#endif

using namespace compress_test;
namespace sevenzip = sgcl::compress::sevenzip;
namespace fs = std::filesystem;

namespace {
    std::string repo_text(size_t limit) {
        auto root = source_root() / "sgcl";
        std::vector<fs::path> files;
        for (auto& e : fs::recursive_directory_iterator(root)) {
            if (e.path().extension() == ".h") {
                files.push_back(e.path());
            }
        }
        std::sort(files.begin(), files.end());
        std::string all;
        for (auto& f : files) {
            all += slurp(f);
            if (all.size() >= limit) {
                break;
            }
        }
        all.resize(std::min(all.size(), limit));
        return all;
    }

    std::string program(size_t limit) {
        for (auto f : {"/bin/zsh", "/bin/bash", "/bin/ls"}) {
            auto s = slurp(f);
            if (s.size() > 50000) {
                s.resize(std::min(s.size(), limit));
                return s;
            }
        }
        return std::string(limit, 'p');
    }

    void put(const fs::path& p, const std::string& data) {
        fs::create_directories(p.parent_path());
        std::ofstream(p, std::ios::binary).write(data.data(), std::streamsize(data.size()));
    }

    // The tree the archives are made of, under dir/tree
    fs::path make_tree(const fs::path& dir) {
        auto t = dir / "tree";
        std::mt19937 rng(3);
        std::string noise(60000, 0);
        for (auto& c : noise) {
            c = char(rng());
        }
        put(t / "text.txt", repo_text(250000));
        put(t / "dir/prog.bin", program(150000));
        put(t / "dir/random.bin", noise);
        put(t / "empty.txt", "");
        put(t / "dir/sub/one.txt", "x");
        put(t / "dir/n\xC3\xAFme \xE2\x82\xAC.txt", "na\xC3\xAFve \xF0\x9F\x98\x80");
        fs::create_directories(t / "empty-dir");
        fs::create_symlink("dir/sub/one.txt", t / "link");
        return t;
    }

    std::string text_of(const sgcl::vector<std::byte>& v) {
        return std::string(reinterpret_cast<const char*>(v.data()), v.size());
    }

    // Every entry of the archive against the tree: the set of names, the
    // kinds, the data (by read() and by walk()), the times and modes
    void check_against_tree(const sevenzip::archive& a, const fs::path& tree, const std::string& what, bool times = true) {
        std::set<std::string> expected;
        for (auto& e : fs::recursive_directory_iterator(tree)) {
            expected.insert(e.path().lexically_relative(tree).generic_string());
        }
        std::set<std::string> seen;
        for (auto& e : a.entries()) {
            std::string name(e.name.as_string_view());
            if (name == "." || name == "./") {
                continue;   // bsdtar's entry of the root
            }
            if (name.rfind("./", 0) == 0) {
                name = name.substr(2);
            }
            if (!name.empty() && name.back() == '/') {
                name.pop_back();
            }
            seen.insert(name);
            fs::path p = tree / name;
            EXPECT_TRUE(e.is_local()) << what << " " << name;
            EXPECT_FALSE(e.is_anti) << what << " " << name;
            auto data = a.read(e);
            ASSERT_TRUE(data) << what << " " << name << ": " << data.error().message();
            if (fs::is_symlink(p)) {
                EXPECT_TRUE(e.is_symlink()) << what << " " << name;
                EXPECT_EQ(text_of(*data), fs::read_symlink(p).string()) << what << " " << name;
            } else if (fs::is_directory(p)) {
                EXPECT_TRUE(e.is_directory) << what << " " << name;
                EXPECT_EQ(e.size, 0u);
            } else {
                EXPECT_FALSE(e.is_directory) << what << " " << name;
                ASSERT_EQ(text_of(*data), slurp(p)) << what << " " << name;
                if (e.attributes & 0x8000) {
                    struct stat st;
                    ASSERT_EQ(::lstat(p.c_str(), &st), 0);
                    EXPECT_EQ((e.attributes >> 16) & 07777, st.st_mode & 07777) << what << " " << name;
                }
            }
            if (times && !fs::is_symlink(p)) {
                ASSERT_TRUE(e.modified) << what << " " << name;
                auto ft = fs::last_write_time(p);
                auto sys = std::chrono::file_clock::to_sys(ft);
                int64_t secs = std::chrono::duration_cast<std::chrono::seconds>(sys.time_since_epoch()).count();
                EXPECT_LE(std::abs(e.modified->unix_seconds() - secs), 1) << what << " " << name;
            }
        }
        EXPECT_EQ(seen, expected) << what;
        // one pass with one decoder a folder gives the same bytes
        size_t walked = 0;
        for (auto [e, r] : a.walk()) {
            auto all = r.read_all();
            ASSERT_TRUE(all) << what << " walk " << e.name;
            auto again = a.read(e);
            ASSERT_TRUE(again);
            EXPECT_EQ(text_of(*all), text_of(*again)) << what << " walk " << e.name;
            ++walked;
        }
        EXPECT_EQ(walked, a.entries().size());
    }

#define SKIP_WITHOUT_7ZZ() \
    if (seven_zip().empty()) GTEST_SKIP() << "7zz not found"
}

// 7-Zip's archives of every method and filter, solid and not, the header
// packed and plain; PPMd of three orders and memories; BCJ2 (four streams
// and a range coder, bound to three LZMA coders)
TEST(SevenZip_Tests, Every7ZipMethod) {
    SKIP_WITHOUT_7ZZ();
    scratch_dir scratch("sgcl-7z");
    auto tree = make_tree(scratch.path());
    std::vector<std::pair<std::string, std::string>> cases = {
        {"lzma", "-m0=LZMA"}, {"lzma2", "-m0=LZMA2"}, {"ppmd", "-m0=PPMd"}, {"bzip2", "-m0=BZip2"}, {"deflate", "-m0=Deflate"},
        {"copy", "-m0=Copy"}, {"nonsolid", "-ms=off"}, {"plainheader", "-mhc=off"}, {"ppmd2", "-m0=PPMd:o=2:mem=1m"},
        {"ppmd32", "-m0=PPMd:o=32:mem=24m"}, {"ppmd16", "-m0=PPMd:o=16:mem=2m"}, {"bcj2", "-mf=BCJ2 -m0=LZMA"},
        {"x86", "-mf=BCJ"}, {"arm64", "-mf=ARM64"}, {"arm", "-mf=ARM"}, {"armt", "-mf=ARMT"}, {"ppc", "-mf=PPC"},
        {"sparc", "-mf=SPARC"}, {"ia64", "-mf=IA64"}, {"riscv", "-mf=RISCV"}, {"delta", "-mf=Delta:4"},
        {"lzma-bcj", "-m0=BCJ -m1=LZMA:d=1m"}, {"level1", "-mx=1"}, {"level9", "-mx=9"},
    };
    for (auto& [name, switches] : cases) {
        auto archive = scratch.path() / (name + ".7z");
        ASSERT_EQ(run_in(tree, seven_zip() + " a -snl " + switches + " '" + archive.string() + "' ."), 0) << name;
        auto a = sevenzip::archive::open(sgcl::string(archive.string()));
        ASSERT_TRUE(a) << name << ": " << a.error().message();
        check_against_tree(*a, tree, name);
        (void)a->close();
    }
}

// libarchive's archives of the methods it writes
TEST(SevenZip_Tests, EveryLibarchiveMethod) {
    if (!have_bsdtar()) {
        GTEST_SKIP() << "bsdtar not found";
    }
    scratch_dir scratch("sgcl-7z");
    auto tree = make_tree(scratch.path());
    for (std::string m : {"lzma1", "lzma2", "ppmd", "bzip2", "deflate", "copy"}) {
        auto archive = scratch.path() / (m + ".7z");
        ASSERT_EQ(run_in(tree, "bsdtar --format 7zip --options 7zip:compression=" + m + " -cf '" + archive.string() + "' ."), 0) << m;
        auto bytes = slurp(archive);
        auto a = sevenzip::archive::from(compress_test::bytes(bytes));
        ASSERT_TRUE(a) << m << ": " << a.error().message();
        check_against_tree(*a, tree, "bsdtar " + m);
    }
}

// libarchive reads 7-Zip's BCJ2 archive as we do (its decoder of BCJ2 is
// the other one we have)
TEST(SevenZip_Tests, Bcj2AsLibarchiveReadsIt) {
    SKIP_WITHOUT_7ZZ();
    if (!have_bsdtar()) {
        GTEST_SKIP() << "bsdtar not found";
    }
    scratch_dir scratch("sgcl-7z");
    auto tree = make_tree(scratch.path());
    auto archive = scratch.path() / "bcj2.7z";
    ASSERT_EQ(run_in(tree, seven_zip() + " a -snl -mf=BCJ2 -m0=LZMA '" + archive.string() + "' ."), 0);
    fs::create_directories(scratch.path() / "out");
    ASSERT_EQ(run_in(scratch.path() / "out", "bsdtar -xf '" + archive.string() + "'"), 0);
    auto a = sevenzip::archive::open(sgcl::string(archive.string()));
    ASSERT_TRUE(a);
    for (auto& e : a->entries()) {
        if (e.is_directory || e.is_symlink()) {
            continue;
        }
        auto d = a->read(e);
        ASSERT_TRUE(d);
        EXPECT_EQ(text_of(*d), slurp(scratch.path() / "out" / std::string(e.name.as_string_view()))) << e.name;
    }
}

// A password not given: the entries are there, marked encrypted, their
// data asks for it; an encrypted header asks for it when the archive is
// opened
TEST(SevenZip_Tests, APasswordNotGivenIsNamed) {
    SKIP_WITHOUT_7ZZ();
    scratch_dir scratch("sgcl-7z");
    auto tree = make_tree(scratch.path());
    auto enc = scratch.path() / "enc.7z";
    ASSERT_EQ(run_in(tree, seven_zip() + " a -snl -pSecret '" + enc.string() + "' ."), 0);
    auto a = sevenzip::archive::open(sgcl::string(enc.string()));
    ASSERT_TRUE(a) << a.error().message();
    auto e = a->find("text.txt");
    ASSERT_TRUE(e);
    EXPECT_TRUE(e->encrypted);
    EXPECT_EQ(e->size, 250000u);
    auto d = a->read(*e);
    ASSERT_FALSE(d);
    EXPECT_EQ(d.error().code(), sgcl::compress::errc::password_required);
    EXPECT_NE(std::string(d.error().message().as_string_view()).find("password required"), std::string::npos) << d.error().message();
    auto dir = a->find("empty-dir");
    ASSERT_TRUE(dir);
    EXPECT_FALSE(dir->encrypted);
    auto hidden = scratch.path() / "hidden.7z";
    ASSERT_EQ(run_in(tree, seven_zip() + " a -snl -pSecret -mhe=on '" + hidden.string() + "' ."), 0);
    auto h = sevenzip::archive::open(sgcl::string(hidden.string()));
    ASSERT_FALSE(h);
    EXPECT_EQ(h.error().code(), sgcl::compress::errc::password_required);
    EXPECT_NE(std::string(h.error().message().as_string_view()).find("password required"), std::string::npos) << h.error().message();
}

// An update into a new archive of what changed (7-Zip's -u switches):
// the deleted file and directory are anti-items
TEST(SevenZip_Tests, AntiItems) {
    SKIP_WITHOUT_7ZZ();
    scratch_dir scratch("sgcl-7z");
    auto t = scratch.path() / "t";
    put(t / "a.txt", "one");
    put(t / "b.txt", "two");
    put(t / "d/c.txt", "three");
    ASSERT_EQ(run_in(t, seven_zip() + " a ../base.7z ."), 0);
    fs::remove(t / "b.txt");
    fs::remove_all(t / "d");
    put(t / "e.txt", "four");
    ASSERT_EQ(run_in(t, seven_zip() + " u ../base.7z -u- '-up0q3r2x2y2z0w2!../diff.7z' ."), 0);
    auto a = sevenzip::archive::open(sgcl::string((scratch.path() / "diff.7z").string()));
    ASSERT_TRUE(a) << a.error().message();
    ASSERT_EQ(a->entries().size(), 4u);
    auto b = a->find("b.txt");
    auto d = a->find("d");
    auto c = a->find("d/c.txt");
    auto e = a->find("e.txt");
    ASSERT_TRUE(b && d && c && e);
    EXPECT_TRUE(b->is_anti);
    EXPECT_FALSE(b->is_directory);
    EXPECT_TRUE(d->is_anti);
    EXPECT_TRUE(d->is_directory);
    EXPECT_TRUE(c->is_anti);
    EXPECT_FALSE(e->is_anti);
    EXPECT_EQ(text_of(value_of(a->read(*e))), "four");
}

// The walk: one reader at a time; one read only in part leaves the next
// entry right; a reader of an entry passed by is closed
TEST(SevenZip_Tests, TheWalkGoesOnInOrder) {
    SKIP_WITHOUT_7ZZ();
    scratch_dir scratch("sgcl-7z");
    auto tree = make_tree(scratch.path());
    auto archive = scratch.path() / "w.7z";
    ASSERT_EQ(run_in(tree, seven_zip() + " a -snl -m0=LZMA2 '" + archive.string() + "' ."), 0);
    auto a = sevenzip::archive::open(sgcl::string(archive.string()));
    ASSERT_TRUE(a);
    std::optional<sgcl::io::reader> old;
    size_t i = 0;
    for (auto [e, r] : a->walk()) {
        if (old) {
            std::byte b[1];
            auto n = old->read(b);
            ASSERT_FALSE(n);
            EXPECT_EQ(n.error().code(), sgcl::error_code(sgcl::io::errc::closed));
        }
        if (i++ % 2 == 0 && e.size > 10) {
            std::byte part[7];
            ASSERT_TRUE(r.read(part));   // the rest dropped when the walk goes on
        } else {
            auto all = r.read_all();
            ASSERT_TRUE(all);
            EXPECT_EQ(text_of(*all), text_of(value_of(a->read(e)))) << e.name;
        }
        old = r;
    }
}

// A read of a walk's reader let go of while the walk goes on (DESIGN 677,
// the audit coreaudit-data L3): the read runs on the blocking pool (an
// archive in a file), and the walk's next step, on the pool too, replaced
// the decoder the read was decoding with: on the old code this test ended
// in a segmentation fault in 5 runs of 5 (sevenzip_folder::Node::read, the
// decoder freed under it; the probe in the package's progress file). Now the
// step waits for the read: each read let go of gives its entry's first bytes
// or io::errc::closed (the walk went on before it began), whichever the
// scheduling makes, and every entry after it reads right
TEST(SevenZip_Tests, AReadLetGoOfWhileTheWalkGoesOn) {
    scratch_dir scratch("sgcl-7z");
    auto path = sgcl::string((scratch.path() / "letgo.7z").string());
    constexpr size_t Entries = 64;
    std::vector<std::string> data;
    {
        sevenzip::options o;
        o.solid = false;   // a folder an entry: every step makes a new decoder
        sevenzip::writer w(path, o);
        for (size_t i = 0; i < Entries; ++i) {
            std::string d;
            uint64_t x = i + 1;
            while (d.size() < (size_t(16) << 10)) {
                x = x * 6364136223846793005ull + 1442695040888963407ull;
                d += "word" + std::to_string((x >> 40) % 1000) + (x % 9 ? " " : "\n");
            }
            data.push_back(d);
            w.add(sgcl::string("e" + std::to_string(i)), compress_test::bytes(data.back()));
        }
        ASSERT_TRUE(w.close());
    }
    auto a = sevenzip::archive::open(path);
    ASSERT_TRUE(a);
    struct Outcome {
        size_t entries = 0, right = 0, closed = 0, wrong = 0, last_right = 0;
    };
    auto t = sgcl::async::spawn([](sevenzip::archive ar, const std::vector<std::string>* data) -> sgcl::async::task<Outcome> {
        Outcome out;
        sgcl::vector<sgcl::vector<std::byte>> bufs;
        sgcl::vector<sgcl::async::task<sgcl::expected<size_t, sgcl::io::error>>> reads;
        auto g = ar.async_walk();
        while (auto v = co_await g.next()) {
            auto [e, r] = *v;
            bufs.push_back(sgcl::vector<std::byte>(e.size));
            reads.push_back(sgcl::async::spawn(r.async_read(bufs.back().as_slice())));   // started and let go of: the walk goes on at once
            ++out.entries;
        }
        for (size_t k = 0; k < reads.size(); ++k) {
            auto n = co_await reads[k];
            if (!n) {
                n.error().code() == sgcl::error_code(sgcl::io::errc::closed) ? ++out.closed : ++out.wrong;
            } else if (*n > 0 && std::memcmp(bufs[k].data(), (*data)[k].data(), *n) == 0) {
                ++out.right;
            } else {
                ++out.wrong;
            }
        }
        // the walk again, each reader read to its end before the next step
        auto again = ar.async_walk();
        size_t k = 0;
        while (auto v = co_await again.next()) {
            auto [e, r] = *v;
            auto all = co_await r.async_read_all();
            if (all && all->size() == (*data)[k].size() && std::memcmp(all->data(), (*data)[k].data(), all->size()) == 0) {
                ++out.last_right;
            }
            ++k;
        }
        co_return out;
    }(*a, &data));
    auto out = t.wait();
    EXPECT_EQ(out.entries, Entries);
    EXPECT_EQ(out.wrong, 0u);
    EXPECT_EQ(out.right + out.closed, Entries);
    EXPECT_EQ(out.last_right, Entries);
}

TEST(SevenZip_Tests, TheAsyncForms) {
    SKIP_WITHOUT_7ZZ();
    scratch_dir scratch("sgcl-7z");
    auto tree = make_tree(scratch.path());
    auto archive = scratch.path() / "async.7z";
    ASSERT_EQ(run_in(tree, seven_zip() + " a -snl -mf=BCJ2 -m0=LZMA '" + archive.string() + "' ."), 0);
    auto expect = slurp(tree / "text.txt");
    auto task = sgcl::async::spawn([](std::string path, std::string expect) -> sgcl::async::task<std::string> {
        auto a = co_await sevenzip::archive::async_open(sgcl::string(path));
        if (!a) {
            co_return "open: " + std::string(a.error().message().as_string_view());
        }
        auto e = a->find("text.txt");
        auto d = co_await a->async_read(*e);
        if (!d || text_of(*d) != expect) {
            co_return "async_read";
        }
        auto r = a->reader(*e);
        auto all = co_await r->async_read_all();
        if (!all || text_of(*all) != expect) {
            co_return "reader";
        }
        size_t n = 0, bytes = 0;
        auto g = a->async_walk();
        while (auto v = co_await g.next()) {
            auto [entry, rd] = *v;
            auto data = co_await rd.async_read_all();
            if (!data) {
                co_return "walk " + std::string(entry.name.as_string_view());
            }
            bytes += data->size();
            ++n;
        }
        (void)a->close();
        co_return n == a->entries().size() && bytes > 0 ? std::string("ok") : std::string("walk count");
    }(archive.string(), expect));
    EXPECT_EQ(task.wait(), "ok");
    sgcl::async::scheduler::stop();
}

// max_entries against the header's count before the table is made;
// max_memory against a folder's decoders; max_size before a read
TEST(SevenZip_Tests, TheLimits) {
    SKIP_WITHOUT_7ZZ();
    scratch_dir scratch("sgcl-7z");
    auto tree = make_tree(scratch.path());
    auto archive = scratch.path() / "l.7z";
    ASSERT_EQ(run_in(tree, seven_zip() + " a -snl -m0=LZMA:d=64m -mhc=off '" + archive.string() + "' ."), 0);
    auto path = sgcl::string(archive.string());
    auto few = sevenzip::archive::open(path, sgcl::compress::limits{.max_entries = 3});
    ASSERT_FALSE(few);
    EXPECT_EQ(few.error().code(), sgcl::compress::errc::too_large);
    auto a = sevenzip::archive::open(path);
    ASSERT_TRUE(a);
    auto e = a->find("text.txt");
    auto tight = a->read(*e, sgcl::compress::limits{.max_memory = 100000});
    ASSERT_FALSE(tight);
    EXPECT_EQ(tight.error().code(), sgcl::compress::errc::too_large);
    auto small = a->read(*e, sgcl::compress::limits{.max_size = 1000});
    ASSERT_FALSE(small);
    EXPECT_EQ(small.error().code(), sgcl::compress::errc::too_large);
    EXPECT_TRUE(a->read(*e));   // the window no larger than the folder: 64 MiB is not taken
}

// Cut short anywhere, a byte flipped anywhere: an error (the header's and
// the data's CRCs), never a crash; the walk agreeing with the reads
TEST(SevenZip_Tests, DamageIsFound) {
    SKIP_WITHOUT_7ZZ();
    scratch_dir scratch("sgcl-7z");
    auto t = scratch.path() / "small";
    put(t / "a.txt", repo_text(3000));
    put(t / "b/c.txt", "short");
    for (std::string sw : {"-m0=LZMA2", "-m0=PPMd -mhc=off", "-mf=BCJ2 -m0=LZMA", "-m0=BZip2 -ms=off"}) {
        auto archive = scratch.path() / "d.7z";
        fs::remove(archive);
        ASSERT_EQ(run_in(t, seven_zip() + " a " + sw + " '" + archive.string() + "' ."), 0);
        auto good = slurp(archive);
        // every entry's name and data, read and walked; any_error when a step failed
        auto read_all = [](const std::string& bytes, bool& any_error) {
            any_error = false;
            std::string seen;
            auto a = sevenzip::archive::from(compress_test::bytes(bytes));
            if (!a) {
                any_error = true;
                return seen;
            }
            for (auto& e : a->entries()) {
                auto d = a->read(e);
                any_error |= !d;
                seen += std::string(e.name.as_string_view()) + "=" + (d ? text_of(*d) : std::string("?")) + ";";
            }
            for (auto [e, r] : a->walk()) {
                auto all = r.read_all();
                any_error |= !all;
            }
            return seen;
        };
        bool none;
        auto original = read_all(good, none);
        ASSERT_FALSE(none) << sw;
        for (size_t n = 0; n < good.size(); ++n) {
            bool err;
            read_all(good.substr(0, n), err);
            EXPECT_TRUE(err) << sw << " cut at " << n;
        }
        // a flip is found, or it changed nothing that is read (byte 7, the
        // minor version, which no CRC covers; a bzip2 stream's level digit
        // or its padding bits): never other bytes without an error
        std::mt19937 rng(1);
        for (int i = 0; i < 600; ++i) {
            auto bad = good;
            size_t at = rng() % bad.size();
            bad[at] = char(bad[at] ^ (1 << (rng() % 8)));
            bool err;
            auto seen = read_all(bad, err);
            EXPECT_TRUE(err || seen == original) << sw << " flip at " << at;
            if (sw.find("BZip2") == std::string::npos && at != 7) {
                EXPECT_TRUE(err) << sw << " flip at " << at;
            }
        }
    }
    // a name with an unpaired surrogate is corrupt (a plain header made by hand)
    // kHeader, kFilesInfo, one file; kEmptyStream (1 byte: it has none);
    // kName (5 bytes: not external, U+D800 alone, the terminator); the ends
    std::string h("\x01\x05\x01" "\x0E\x01\x80" "\x11\x05\x00\x00\xD8\x00\x00" "\x00\x00", 15);
    std::string arc = std::string("7z\xBC\xAF\x27\x1C\x00\x04", 8);
    std::string start(20, '\0');
    start[8] = char(h.size());
    uint32_t hcrc = sgcl::hash::crc32::of(compress_test::bytes(h));
    for (int i = 0; i < 4; ++i) start[16 + i] = char(hcrc >> (8 * i));
    uint32_t scrc = sgcl::hash::crc32::of(compress_test::bytes(start));
    for (int i = 0; i < 4; ++i) arc += char(scrc >> (8 * i));
    arc += start + h;
    auto bad = sevenzip::archive::from(compress_test::bytes(arc));
    ASSERT_FALSE(bad);
    EXPECT_EQ(bad.error().code(), sgcl::compress::errc::corrupt) << bad.error().message();
    EXPECT_NE(std::string(bad.error().message().as_string_view()).find("surrogate"), std::string::npos) << bad.error().message();
}

namespace {
    // What a command prints, run in a directory
    std::string capture(const fs::path& dir, const std::string& command) {
        capped_run r = run_capped(command, query_cap, {.dir = dir, .merge_err = true});
        return dropped(r, command, query_cap) ? std::string() : std::move(r.out);
    }

    // The tree written by our writer: in the order of the paths, links as
    // links, modes and times as the files have them
    sgcl::optional<sgcl::compress::error> write_tree(const fs::path& tree, const fs::path& archive, const sevenzip::options& o) {
        sevenzip::writer w(sgcl::string(archive.string()), o);
        std::vector<fs::path> all;
        for (auto& e : fs::recursive_directory_iterator(tree)) {
            all.push_back(e.path());
        }
        std::sort(all.begin(), all.end());
        for (auto& p : all) {
            std::string name = p.lexically_relative(tree).generic_string();
            auto st = fs::symlink_status(p);
            sevenzip::entry_info info;
            info.mode = sgcl::io::permissions(unsigned(st.permissions()) & 07777);
            if (!fs::is_symlink(st)) {
                auto sys = std::chrono::file_clock::to_sys(fs::last_write_time(p));
                info.modified = sgcl::time::datetime::from_unix_nano(std::chrono::duration_cast<std::chrono::nanoseconds>(sys.time_since_epoch()).count());
            }
            if (fs::is_symlink(st)) {
                info.symlink = true;
                w.add(sgcl::string(name), sgcl::string(fs::read_symlink(p).string()).as_span(), info);
            } else if (fs::is_directory(st)) {
                w.add_directory(sgcl::string(name), info);
            } else {
                auto data = slurp(p);
                sgcl::io::writer e = w.create(sgcl::string(name), info);
                for (size_t i = 0; i < data.size(); i += 70001) {
                    e.write(compress_test::bytes(data.substr(i, 70001)));
                }
            }
        }
        auto r = w.close();
        if (!r) {
            return r.error();
        }
        return sgcl::nullopt;
    }

    // Two trees alike: names, kinds, link targets, contents, modes, times to the second
    void expect_same_tree(const fs::path& a, const fs::path& b, const std::string& what) {
        std::set<std::string> na, nb;
        for (auto& e : fs::recursive_directory_iterator(a)) na.insert(e.path().lexically_relative(a).generic_string());
        for (auto& e : fs::recursive_directory_iterator(b)) nb.insert(e.path().lexically_relative(b).generic_string());
        ASSERT_EQ(na, nb) << what;
        for (auto& n : na) {
            auto pa = a / n, pb = b / n;
            auto sa = fs::symlink_status(pa), sb = fs::symlink_status(pb);
            ASSERT_EQ(sa.type(), sb.type()) << what << " " << n;
            if (fs::is_symlink(sa)) {
                EXPECT_EQ(fs::read_symlink(pa), fs::read_symlink(pb)) << what << " " << n;
                continue;
            }
            EXPECT_EQ(sa.permissions(), sb.permissions()) << what << " " << n;
            if (fs::is_regular_file(sa)) {
                ASSERT_EQ(slurp(pa), slurp(pb)) << what << " " << n;
                auto ta = std::chrono::file_clock::to_sys(fs::last_write_time(pa));
                auto tb = std::chrono::file_clock::to_sys(fs::last_write_time(pb));
                EXPECT_LE(std::abs(std::chrono::duration_cast<std::chrono::seconds>(ta - tb).count()), 1) << what << " " << n;
            }
        }
    }
}

// Our archives of every method, solid and not, levels and filters, read
// by 7-Zip (7zz t, and 7zz x compared with the tree), by libarchive where
// it reads them, and by our own reader
TEST(SevenZip_Tests, OurArchivesReadByTheOracles) {
    SKIP_WITHOUT_7ZZ();
    scratch_dir scratch("sgcl-7zw");
    auto tree = make_tree(scratch.path());
    struct Case {
        std::string name;
        sevenzip::options o;
    };
    std::vector<Case> cases = {
        {"lzma2", {}},
        {"lzma2-nonsolid", {.solid = false}},
        {"lzma2-0", {.level = 0}},
        {"lzma2-9", {.level = 9}},
        {"lzma", {.method = sevenzip::method::lzma, .level = 5}},
        {"ppmd", {.method = sevenzip::method::ppmd}},
        {"ppmd-1", {.method = sevenzip::method::ppmd, .level = 1}},
        {"ppmd-8", {.method = sevenzip::method::ppmd, .level = 8}},
        {"deflate", {.method = sevenzip::method::deflate}},
        {"copy", {.method = sevenzip::method::copy}},
        {"bzip2", {.method = sevenzip::method::bzip2}},
        {"bzip2-0", {.method = sevenzip::method::bzip2, .level = 0}},
        {"bzip2-9", {.method = sevenzip::method::bzip2, .level = 9}},
        {"bzip2-nonsolid", {.method = sevenzip::method::bzip2, .solid = false}},
        {"bzip2-nofilters", {.method = sevenzip::method::bzip2, .auto_filters = false}},
        {"blocks", {.solid_block = 50000}},
        {"nofilters", {.auto_filters = false}},
    };
    for (auto& c : cases) {
        auto archive = scratch.path() / (c.name + ".7z");
        auto e = write_tree(tree, archive, c.o);
        ASSERT_FALSE(e) << c.name << ": " << e->message();
        auto test = capture(scratch.path(), seven_zip() + " t '" + archive.string() + "'");
        EXPECT_NE(test.find("Everything is Ok"), std::string::npos) << c.name << ": " << test;
        auto out = scratch.path() / ("x-" + c.name);
        fs::create_directories(out);
        ASSERT_EQ(run_in(out, seven_zip() + " x -snl '" + archive.string() + "'"), 0) << c.name;
        expect_same_tree(tree, out, "7zz x " + c.name);
        if (have_bsdtar()) {
            auto bx = scratch.path() / ("b-" + c.name);
            fs::create_directories(bx);
            EXPECT_EQ(run_in(bx, "bsdtar -xf '" + archive.string() + "'"), 0) << "bsdtar " << c.name;
            for (auto n : {"text.txt", "dir/prog.bin", "dir/random.bin"}) {
                EXPECT_EQ(slurp(bx / n), slurp(tree / n)) << "bsdtar " << c.name << " " << n;
            }
        }
        auto a = sevenzip::archive::open(sgcl::string(archive.string()));
        ASSERT_TRUE(a) << c.name << ": " << a.error().message();
        check_against_tree(*a, tree, "ours " + c.name);
    }
}

// PPMd of every order 2..32 and memories from 1 MiB, written as a folder
// of our own (the writer takes the order and memory from the level): 7-Zip
// reads them, which closes what S3 left to the round trip
TEST(SevenZip_Tests, PpmdOrdersAndMemoriesRead7Zip) {
    SKIP_WITHOUT_7ZZ();
    namespace wr = sgcl::compress::detail::sevenzip_writing;
    scratch_dir scratch("sgcl-7zw");
    auto text = repo_text(200000);
    for (uint32_t order : {2u, 3u, 5u, 8u, 13u, 16u, 24u, 32u}) {
        for (uint32_t mem : {uint32_t(1) << 20, uint32_t(3) << 20, uint32_t(16) << 20}) {
            auto enc = std::make_unique<sgcl::compress::detail::Ppmd7Encoder>(order, mem);
            std::vector<uint8_t> packed;
            enc->encode(reinterpret_cast<const uint8_t*>(text.data()), text.size(), packed);
            enc->finish(packed);
            wr::FolderRecord f;
            wr::CoderRecord c;
            c.method = sgcl::compress::detail::sevenzip_format::Ppmd;
            c.props.push_back(uint8_t(order));
            for (int i = 0; i < 4; ++i) c.props.push_back(uint8_t(mem >> (8 * i)));
            f.coders.push_back(c);
            f.unpacked = text.size();
            f.packed = packed.size();
            f.sizes.push_back(text.size());
            f.crcs.push_back(sgcl::hash::crc32::of(compress_test::bytes(text)));
            wr::FileRecord r;
            r.name = u"text.txt";
            r.stream = true;
            r.size = text.size();
            r.crc = f.crcs[0];
            r.attributes = 0x8020 | (0100644u << 16);
            std::vector<uint8_t> out(32, 0);
            out.insert(out.end(), packed.begin(), packed.end());
            auto plain = wr::header({f}, {r});
            std::vector<uint8_t> hp, he;
            wr::packed_header(plain, packed.size(), hp, he);
            out.insert(out.end(), hp.begin(), hp.end());
            out.insert(out.end(), he.begin(), he.end());
            auto sig = wr::signature(packed.size() + hp.size(), he);
            std::copy(sig.begin(), sig.end(), out.begin());
            auto path = scratch.path() / ("o" + std::to_string(order) + "m" + std::to_string(mem) + ".7z");
            std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(out.data()), std::streamsize(out.size()));
            auto x = scratch.path() / ("x" + std::to_string(order) + "-" + std::to_string(mem));
            fs::create_directories(x);
            ASSERT_EQ(run_in(x, seven_zip() + " x '" + path.string() + "'"), 0) << order << " " << mem;
            EXPECT_EQ(slurp(x / "text.txt"), text) << order << " " << mem;
        }
    }
}

// More than 65 535 entries once (7-Zip's numbers take them all), several
// folders by a small block, and a writer's folder per entry when not solid
TEST(SevenZip_Tests, ManyEntriesAndFolders) {
    SKIP_WITHOUT_7ZZ();
    scratch_dir scratch("sgcl-7zw");
    auto archive = scratch.path() / "many.7z";
    {
        sevenzip::writer w(sgcl::string(archive.string()), {.level = 1, .solid_block = uint64_t(1) << 20});
        for (int i = 0; i < 70000; ++i) {
            if (i % 1000 == 0) {
                w.add_directory(sgcl::string("d" + std::to_string(i / 1000)));
            }
            w.add(sgcl::string("d" + std::to_string(i / 1000) + "/f" + std::to_string(i)), sgcl::string(std::string(i % 50, char('a' + i % 26))).as_span());
        }
        ASSERT_TRUE(w.close());
    }
    auto test = capture(scratch.path(), seven_zip() + " t '" + archive.string() + "'");
    EXPECT_NE(test.find("Everything is Ok"), std::string::npos) << test.substr(0, 2000);
    EXPECT_NE(test.find("Files: 70000"), std::string::npos) << test.substr(test.size() > 300 ? test.size() - 300 : 0);
    auto a = sevenzip::archive::open(sgcl::string(archive.string()));
    ASSERT_TRUE(a);
    EXPECT_EQ(a->entries().size(), 70070u);
    auto e = a->find("d69/f69999");
    ASSERT_TRUE(e);
    EXPECT_EQ(text_of(value_of(a->read(*e))), std::string(69999 % 50, char('a' + 69999 % 26)));
    std::set<uint32_t> folders;
    for (auto& x : a->entries()) {
        if (x.folder != UINT32_MAX) folders.insert(x.folder);
    }
    EXPECT_GT(folders.size(), 1u);
}

// The automatic filters by the first bytes: ELF, Mach-O and PE of each
// processor, a WAV file; 7-Zip names the filter it reads, and decodes
TEST(SevenZip_Tests, TheAutomaticFilters) {
    SKIP_WITHOUT_7ZZ();
    scratch_dir scratch("sgcl-7zw");
    auto body = program(60000);
    auto elf = [&](uint16_t machine, bool big = false) {
        std::string h(64, '\0');
        h[0] = 0x7F; h[1] = 'E'; h[2] = 'L'; h[3] = 'F'; h[4] = 2; h[5] = big ? 2 : 1;
        h[18] = char(big ? machine >> 8 : machine); h[19] = char(big ? machine : machine >> 8);
        return h + body;
    };
    auto macho = [&](uint32_t cpu) {
        std::string h("\xCF\xFA\xED\xFE", 4);
        for (int i = 0; i < 4; ++i) h += char(cpu >> (8 * i));
        h.resize(64, '\0');
        return h + body;
    };
    auto pe = [&](uint16_t machine) {
        std::string h(0x100, '\0');
        h[0] = 'M'; h[1] = 'Z'; h[0x3C] = char(0x80);
        h.replace(0x80, 4, std::string("PE\0\0", 4));
        h[0x84] = char(machine); h[0x85] = char(machine >> 8);
        return h + body;
    };
    std::string wav("RIFF\0\0\0\0WAVEfmt \x10\0\0\0\x01\0\x02\0\x44\xAC\0\0\x10\xB1\x02\0\x04\0\x10\0", 36);
    wav += body;
    struct Case {
        std::string file;
        std::string data;
        std::string method;   // as 7-Zip names it
    };
    std::vector<Case> cases = {
        {"x64.elf", elf(0x3E), "BCJ"}, {"arm64.elf", elf(0xB7), "ARM64"}, {"riscv.elf", elf(0xF3), "RISCV"},
        {"arm.elf", elf(0x28), "ARM"}, {"ppc.elf", elf(0x14, true), "PPC"}, {"sparc.elf", elf(0x2B, true), "SPARC"},
        {"ia64.elf", elf(0x32), "IA64"}, {"arm64.macho", macho(0x0100000C), "ARM64"}, {"x64.macho", macho(0x01000007), "BCJ"},
        {"x86.exe", pe(0x14C), "BCJ"}, {"arm64.exe", pe(0xAA64), "ARM64"}, {"thumb.exe", pe(0x1C4), "ARMT"},
        {"sound.wav", wav, "Delta:4"}, {"plain.bin", body, ""},
    };
    for (auto& c : cases) {
        auto archive = scratch.path() / (c.file + ".7z");
        {
            sevenzip::writer w(sgcl::string(archive.string()));
            w.add(sgcl::string(c.file), compress_test::bytes(c.data));
            ASSERT_TRUE(w.close()) << c.file;
        }
        auto list = capture(scratch.path(), seven_zip() + " l -slt '" + archive.string() + "'");
        auto at = list.rfind("Method = ");
        ASSERT_NE(at, std::string::npos) << list;
        std::string method = list.substr(at + 9, list.find('\n', at) - at - 9);
        if (c.method.empty()) {
            EXPECT_EQ(method.find(' '), std::string::npos) << c.file << ": " << method;
        } else {
            EXPECT_EQ(method.rfind(c.method + " ", 0), 0u) << c.file << ": " << method;
        }
        EXPECT_NE(capture(scratch.path(), seven_zip() + " t '" + archive.string() + "'").find("Everything is Ok"), std::string::npos) << c.file;
        auto a = sevenzip::archive::open(sgcl::string(archive.string()));
        ASSERT_TRUE(a);
        EXPECT_EQ(text_of(value_of(a->read(a->entries()[0]))), c.data) << c.file;
    }
}

// Every error is the first: after it nothing is written, close() gives it;
// a write to an entry that ended fails by itself, kept by nothing; a path
// that cannot be made
TEST(SevenZip_Tests, AWriterKeepsItsFirstError) {
    scratch_dir scratch("sgcl-7zw");
    {
        sevenzip::writer w(sgcl::string((scratch.path() / "a.7z").string()));
        w.add("good.txt", compress_test::bytes("fine"));
        w.add(sgcl::string(std::string("bad\xFF", 4)), compress_test::bytes("never"));
        ASSERT_TRUE(w.last_error());
        EXPECT_EQ(w.last_error()->code(), sgcl::compress::errc::invalid_argument);
        w.add("after.txt", compress_test::bytes("refused"));
        auto r = w.close();
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code(), sgcl::compress::errc::invalid_argument);
        EXPECT_FALSE(w.close());   // the same error again
    }
    {
        sevenzip::writer w(sgcl::string((scratch.path() / "b.7z").string()));
        sgcl::io::writer first = w.create("one.txt");
        ASSERT_TRUE(first.write("1"));
        w.add("two.txt", compress_test::bytes("2"));
        // the entry ended: the write fails by itself, the archive goes on
        auto late = first.write("late");
        ASSERT_FALSE(late);
        EXPECT_EQ(late.error().code(), sgcl::error_code(sgcl::io::errc::closed));
        EXPECT_FALSE(w.last_error());
        sgcl::io::writer third = w.create("three.txt");
        ASSERT_TRUE(third.write("3"));
        ASSERT_TRUE(third.close());
        auto closed_entry = third.write("late");   // after its own close
        ASSERT_FALSE(closed_entry);
        EXPECT_EQ(closed_entry.error().code(), sgcl::error_code(sgcl::io::errc::closed));
        auto t = sgcl::async::spawn([](sgcl::io::writer stale) -> sgcl::async::task<bool> {
            auto r = co_await stale.async_write(std::string("late"));
            co_return !r && r.error().is_closed();
        }(first));
        EXPECT_TRUE(t.wait());
        EXPECT_FALSE(w.last_error());
        EXPECT_FALSE(w.is_closed());
        ASSERT_TRUE(w.close());
        EXPECT_TRUE(w.is_closed());
        auto after = third.write("late");   // after the writer's close
        ASSERT_FALSE(after);
        EXPECT_EQ(after.error().code(), sgcl::error_code(sgcl::io::errc::closed));
        EXPECT_FALSE(w.last_error());
        ASSERT_TRUE(w.close());
        auto a = sevenzip::archive::open(sgcl::string((scratch.path() / "b.7z").string()));
        ASSERT_TRUE(a);
        EXPECT_EQ(a->entries().size(), 3u);
        sgcl::async::scheduler::stop();
    }
    {
        sevenzip::writer w(sgcl::string((scratch.path() / "no/such/dir/c.7z").string()));
        w.add("x.txt", compress_test::bytes("x"));
        auto r = w.close();
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code(), sgcl::compress::errc::io);
    }
    {
        sevenzip::writer w(sgcl::string((scratch.path() / "d.7z").string()));
        w.add_directory("dir");
        sgcl::io::writer data_for_dir = w.create("file");
        (void)data_for_dir.close();
        w.add("x", compress_test::bytes("x"));
        ASSERT_TRUE(w.close());
        auto a = sevenzip::archive::open(sgcl::string((scratch.path() / "d.7z").string()));
        ASSERT_TRUE(a);
        ASSERT_EQ(a->entries().size(), 3u);
        EXPECT_TRUE(a->entries()[0].is_directory);
        EXPECT_FALSE(a->entries()[1].is_directory);   // an empty file
        EXPECT_EQ(a->entries()[1].size, 0u);
    }
}

// Into a buffer after what it holds (sought back for the signature
// header), the task's forms, and an archive of nothing (32 bytes)
TEST(SevenZip_Tests, IntoABufferAndInATask) {
    sgcl::io::buffer b;
    ASSERT_TRUE(b.write("prefix"));
    auto text = repo_text(300000);
    auto task = sgcl::async::spawn([](sgcl::io::buffer b, std::string text) -> sgcl::async::task<std::string> {
        sevenzip::writer w(b, {.method = sevenzip::method::ppmd, .level = 4});
        sgcl::io::writer e = w.create("text.txt");
        for (size_t i = 0; i < text.size(); i += 100000) {
            if (!co_await e.async_write(compress_test::bytes(text.substr(i, 100000)))) {
                co_return "write";
            }
        }
        w.add_directory("d");
        auto r = co_await w.async_close();
        co_return r ? std::string("ok") : std::string(r.error().message().as_string_view());
    }(b, text));
    ASSERT_EQ(task.wait(), "ok");
    sgcl::async::scheduler::stop();
    auto all = b.data();
    ASSERT_EQ(std::string(reinterpret_cast<const char*>(all.data()), 6), "prefix");
    auto a = sevenzip::archive::from(all.subslice(6));
    ASSERT_TRUE(a) << a.error().message();
    EXPECT_EQ(text_of(value_of(a->read("text.txt"))), text);
    sgcl::io::buffer empty;
    {
        sevenzip::writer w(empty);
        ASSERT_TRUE(w.close());
    }
    EXPECT_EQ(empty.size(), 32u);
    auto none = sevenzip::archive::from(empty.data());
    ASSERT_TRUE(none) << none.error().message();
    EXPECT_TRUE(none->entries().empty());
    if (!seven_zip().empty()) {
        scratch_dir scratch("sgcl-7zw");
        std::ofstream(scratch.path() / "empty.7z", std::ios::binary).write(reinterpret_cast<const char*>(empty.data().data()), 32);
        EXPECT_EQ(run_in(scratch.path(), seven_zip() + " t empty.7z"), 0);
    }
}

// ---- 7zAES -----------------------------------------------------------------

namespace {
    namespace aes7 = sgcl::compress::detail::sevenzip_aes;

    std::vector<uint8_t> hex(const std::string& h) {
        std::vector<uint8_t> out;
        for (size_t i = 0; i + 1 < h.size(); i += 2) {
            out.push_back(uint8_t(std::stoi(h.substr(i, 2), nullptr, 16)));
        }
        return out;
    }

    sgcl::crypto::secret<32> key_of(const std::vector<uint8_t>& k) {
        auto s = sgcl::crypto::detail::SecretAccess::make<32>();
        std::memcpy(sgcl::crypto::detail::SecretAccess::data(s), k.data(), 32);
        return s;
    }

    std::vector<uint8_t> key_bytes(const sgcl::crypto::secret<32>& k) {
        auto b = k.bytes();
        return std::vector<uint8_t>(reinterpret_cast<const uint8_t*>(b.data()), reinterpret_cast<const uint8_t*>(b.data()) + 32);
    }

    // SHA-256 of one message, from another implementation where there is one
    std::vector<uint8_t> sha256_apart(const std::string& m) {
        std::vector<uint8_t> d(32);
#if defined(__APPLE__)
        CC_SHA256(m.data(), CC_LONG(m.size()), d.data());
#else
        auto v = sgcl::crypto::sha256::of(compress_test::bytes(m));
        std::memcpy(d.data(), v.data(), 32);
#endif
        return d;
    }

    // 7-Zip's key, computed as its description reads: every round's bytes
    // (the salt, the password in UTF-16LE, the round's number of 8 bytes)
    // one after another in one message, and that message hashed once
    std::vector<uint8_t> key_apart(const std::u16string& password, const std::string& salt, uint32_t k) {
        std::string pw;
        for (char16_t c : password) {
            pw += char(c & 0xFF);
            pw += char(c >> 8);
        }
        if (k == 0x3F) {
            std::string key = salt + pw;
            key.resize(32, '\0');
            return std::vector<uint8_t>(key.begin(), key.end());
        }
        std::string m;
        for (uint64_t i = 0; i < (uint64_t(1) << k); ++i) {
            m += salt + pw;
            for (int b = 0; b < 8; ++b) {
                m += char(i >> (8 * b));
            }
        }
        return sha256_apart(m);
    }

    // What 7-Zip prints and its exit code
    struct Run {
        int code;
        std::string out;
    };

    Run run_7zz(const fs::path& dir, const std::string& args) {
        const std::string c = seven_zip() + " " + args + " < /dev/null";
        capped_run r = run_capped(c, query_cap, {.dir = dir, .merge_err = true});
        dropped(r, c, query_cap);
        return Run{r.status, std::move(r.out)};
    }

    sevenzip::options with_password(const std::string& p) {
        sevenzip::options o;
        o.password = sgcl::crypto::secret_text(p);
        return o;
    }

    // A program 7-Zip's filter is chosen for (an ELF of ARM64), put in the tree
    void put_program(const fs::path& tree) {
        std::string h(64, '\0');
        h[0] = 0x7F; h[1] = 'E'; h[2] = 'L'; h[3] = 'F'; h[4] = 2; h[5] = 1; h[18] = char(0xB7);
        put(tree / "dir/arm64.elf", h + program(80000));
    }
}

// AES-256-CBC on NIST SP 800-38A F.2.5 (encryption) and F.2.6 (decryption),
// whole and in pieces (the chain carried from call to call)
TEST(SevenZipAes_Tests, CbcOnTheNistVectors) {
    auto key = key_of(hex("603deb1015ca71be2b73aef0857d77811f352c073b6108d72d9810a30914dff4"));
    auto iv = hex("000102030405060708090a0b0c0d0e0f");
    auto plain = hex("6bc1bee22e409f96e93d7e117393172aae2d8a571e03ac9c9eb76fac45af8e51"
                     "30c81c46a35ce411e5fbc1191a0a52eff69f2445df4f9b17ad2b417be66c3710");
    auto cipher = hex("f58c4c04d6e5f1ba779eabfb5f7bfbd69cfc4e967edb808d679f777bc6702c7d"
                      "39f23369a9d9bacfa530e26304231461b2eb05e2c39be9fcda6c19078c6a9d1b");
    auto b = plain;
    aes7::Cbc(key, iv.data()).encrypt(b.data(), b.size());
    EXPECT_EQ(b, cipher);
    aes7::Cbc(key, iv.data()).decrypt(b.data(), b.size());
    EXPECT_EQ(b, plain);
    for (size_t cut : {16u, 32u, 48u}) {
        auto e = plain;
        aes7::Cbc enc(key, iv.data());
        enc.encrypt(e.data(), cut);
        enc.encrypt(e.data() + cut, e.size() - cut);
        EXPECT_EQ(e, cipher) << cut;
        aes7::Cbc dec(key, iv.data());
        dec.decrypt(e.data(), cut);
        dec.decrypt(e.data() + cut, e.size() - cut);
        EXPECT_EQ(e, plain) << cut;
    }
}

// The key of a password: against one computed apart (every round in one
// message, hashed by the system's SHA-256), of an ASCII password and one
// past the BMP (a surrogate pair in UTF-16), with a salt and without, at
// several k, and k = 63 (no hashing); the properties parsed and written
TEST(SevenZipAes_Tests, TheKeyComputedApart) {
    struct Case {
        std::string utf8;
        std::u16string utf16;
    };
    std::vector<Case> passwords = {
        {"Secret", u"Secret"},
        {"za\xC5\xBC\xC3\xB3\xC5\x82\xC4\x87 \xF0\x9F\x98\x80", u"zażółć \U0001F600"},
        {"", u""},
    };
    std::string salts[] = {"", "0123456789abcdef", "salt"};
    for (auto& pw : passwords) {
        aes7::Password password(pw.utf8);
        for (auto& salt : salts) {
            for (uint32_t k : {0u, 1u, 6u, 12u, 0x3Fu}) {
                aes7::Props p;
                p.k = k;
                p.salt_size = salt.size();
                std::memcpy(p.salt, salt.data(), salt.size());
                EXPECT_EQ(key_bytes(aes7::derive(password, p)), key_apart(pw.utf16, salt, k)) << pw.utf8 << " salt " << salt.size() << " k " << k;
            }
        }
    }
    // 7-Zip's k at a salt of 16 bytes, once
    aes7::Password password("Secret");
    aes7::Props p;
    p.k = 19;
    p.salt_size = 16;
    std::memcpy(p.salt, "0123456789abcdef", 16);
    EXPECT_EQ(key_bytes(aes7::derive(password, p)), key_apart(u"Secret", "0123456789abcdef", 19));
    // the properties as the writer makes them, read back
    uint8_t salt[16], iv[16];
    for (int i = 0; i < 16; ++i) {
        salt[i] = uint8_t(i * 7);
        iv[i] = uint8_t(200 - i);
    }
    auto bytes = aes7::props(19, salt, iv);
    ASSERT_EQ(bytes.size(), 34u);
    aes7::Props back;
    ASSERT_TRUE(aes7::parse(bytes, back));
    EXPECT_EQ(back.k, 19u);
    EXPECT_EQ(back.salt_size, 16u);
    EXPECT_EQ(std::memcmp(back.salt, salt, 16), 0);
    EXPECT_EQ(std::memcmp(back.iv, iv, 16), 0);
    // 7-Zip's own: no salt, an IV of 8 bytes, padded with zeros
    std::vector<uint8_t> seven = {0x40 | 19, 0x07, 1, 2, 3, 4, 5, 6, 7, 8};
    ASSERT_TRUE(aes7::parse(seven, back));
    EXPECT_EQ(back.salt_size, 0u);
    EXPECT_EQ(back.iv[7], 8);
    EXPECT_EQ(back.iv[8], 0);
    const std::vector<uint8_t> short_props = {0xC0 | 19, 0x07, 1, 2};
    EXPECT_FALSE(aes7::parse(short_props, back));   // shorter than its sizes
    EXPECT_FALSE(aes7::parse({}, back));
}

// 7-Zip's archives with a password (the header plain and encrypted; LZMA2,
// PPMd, Copy, a filter, BCJ2's four streams each encrypted): read with the
// password, and without it or with a wrong one one error each
TEST(SevenZipAes_Tests, SevenZipArchivesWithAPassword) {
    SKIP_WITHOUT_7ZZ();
    scratch_dir scratch("sgcl-7zaes");
    auto tree = make_tree(scratch.path());
    put_program(tree);
    std::vector<std::pair<std::string, std::string>> cases = {
        {"lzma2", "-m0=LZMA2"}, {"ppmd", "-m0=PPMd"}, {"copy", "-m0=Copy"}, {"arm64", "-mf=ARM64 -m0=LZMA2"},
        {"bcj2", "-mf=BCJ2 -m0=LZMA"}, {"nonsolid", "-ms=off"},
    };
    for (auto& [name, switches] : cases) {
        for (bool hidden : {false, true}) {
            std::string what = name + (hidden ? " -mhe=on" : "");
            auto archive = scratch.path() / (name + (hidden ? "-he" : "") + ".7z");
            ASSERT_EQ(run_in(tree, seven_zip() + " a -snl -pSecret " + switches + (hidden ? " -mhe=on" : "") + " '" + archive.string() + "' ."), 0) << what;
            auto a = sevenzip::archive::open(sgcl::string(archive.string()), with_password("Secret"));
            ASSERT_TRUE(a) << what << ": " << a.error().message();
            check_against_tree(*a, tree, what);
            auto bytes = slurp(archive);
            auto m = sevenzip::archive::from(compress_test::bytes(bytes), with_password("Secret"));
            ASSERT_TRUE(m) << what;
            EXPECT_EQ(text_of(value_of(m->read("text.txt"))), slurp(tree / "text.txt")) << what;
            // no password, a wrong one
            auto none = sevenzip::archive::open(sgcl::string(archive.string()));
            auto wrong = sevenzip::archive::open(sgcl::string(archive.string()), with_password("Wrong"));
            if (hidden) {
                ASSERT_FALSE(none) << what;
                EXPECT_EQ(none.error().code(), sgcl::compress::errc::password_required) << what;
                ASSERT_FALSE(wrong) << what;
                EXPECT_EQ(wrong.error().code(), sgcl::compress::errc::wrong_password) << what << ": " << wrong.error().message();
                EXPECT_NE(std::string(wrong.error().message().as_string_view()).find("7z: wrong password"), std::string::npos) << wrong.error().message();
                continue;
            }
            ASSERT_TRUE(none) << what;
            ASSERT_TRUE(wrong) << what;
            for (auto n : {"text.txt", "dir/random.bin", "dir/arm64.elf"}) {
                auto d = none->read(n);
                ASSERT_FALSE(d) << what << " " << n;
                EXPECT_EQ(d.error().code(), sgcl::compress::errc::password_required) << what << " " << n;
                auto w = wrong->read(n);
                ASSERT_FALSE(w) << what << " " << n;
                EXPECT_EQ(w.error().code(), sgcl::compress::errc::wrong_password) << what << " " << n << ": " << w.error().message();
                EXPECT_NE(std::string(w.error().message().as_string_view()).find("7z: wrong password"), std::string::npos) << w.error().message();
            }
            size_t failed = 0;
            for (auto [e, r] : wrong->walk()) {
                if (e.size && !r.read_all()) {
                    ++failed;
                }
            }
            EXPECT_GE(failed, 3u) << what;
        }
    }
}

// Our archives with a password, the header plain and encrypted, of every
// method (and a filter): 7-Zip tests and extracts them with the password,
// names the coders, refuses a wrong one; without the password it lists the
// names of a plain header and cannot open an encrypted one; our reader
// reads them back
TEST(SevenZipAes_Tests, OurArchivesWithAPassword) {
    SKIP_WITHOUT_7ZZ();
    scratch_dir scratch("sgcl-7zaesw");
    auto tree = make_tree(scratch.path());
    put_program(tree);
    struct Case {
        std::string name;
        sevenzip::method method;
    };
    std::vector<Case> cases = {
        {"lzma2", sevenzip::method::lzma2}, {"ppmd", sevenzip::method::ppmd}, {"copy", sevenzip::method::copy},
        {"lzma", sevenzip::method::lzma}, {"deflate", sevenzip::method::deflate}, {"bzip2", sevenzip::method::bzip2},
    };
    for (auto& c : cases) {
        for (bool hidden : {true, false}) {
            std::string what = c.name + (hidden ? " encrypted header" : " plain header");
            auto archive = scratch.path() / (c.name + (hidden ? "-he" : "") + ".7z");
            auto o = with_password("Secret");
            o.method = c.method;
            o.encrypt_header = hidden;
            auto err = write_tree(tree, archive, o);
            ASSERT_FALSE(err) << what << ": " << err->message();
            auto t = run_7zz(scratch.path(), "t -pSecret '" + archive.string() + "'");
            EXPECT_EQ(t.code, 0) << what << ": " << t.out;
            EXPECT_NE(t.out.find("Everything is Ok"), std::string::npos) << what << ": " << t.out;
            auto l = run_7zz(scratch.path(), "l -slt -pSecret '" + archive.string() + "'");
            EXPECT_NE(l.out.find("7zAES:19"), std::string::npos) << what << ": " << l.out.substr(0, 3000);
            if (c.method != sevenzip::method::copy) {
                EXPECT_NE(l.out.find("ARM64"), std::string::npos) << what;
            }
            auto out = scratch.path() / ("x-" + c.name + (hidden ? "-he" : ""));
            fs::create_directories(out);
            ASSERT_EQ(run_in(out, seven_zip() + " x -snl -pSecret '" + archive.string() + "'"), 0) << what;
            expect_same_tree(tree, out, "7zz x " + what);
            auto wrong = run_7zz(scratch.path(), "t -pWrong '" + archive.string() + "'");
            EXPECT_NE(wrong.code, 0) << what << ": " << wrong.out;
            EXPECT_NE(wrong.out.find("Wrong password"), std::string::npos) << what << ": " << wrong.out;
            auto names = run_7zz(scratch.path(), "l '" + archive.string() + "'");
            if (hidden) {
                EXPECT_EQ(names.out.find("text.txt"), std::string::npos) << what << ": " << names.out;
            } else {
                EXPECT_NE(names.out.find("text.txt"), std::string::npos) << what << ": " << names.out;
            }
            auto a = sevenzip::archive::open(sgcl::string(archive.string()), with_password("Secret"));
            ASSERT_TRUE(a) << what << ": " << a.error().message();
            check_against_tree(*a, tree, "ours " + what);
            auto bad = sevenzip::archive::open(sgcl::string(archive.string()), with_password("secret"));
            if (hidden) {
                ASSERT_FALSE(bad) << what;
                EXPECT_EQ(bad.error().code(), sgcl::compress::errc::wrong_password) << what;
            } else {
                ASSERT_TRUE(bad) << what;
                auto d = bad->read("text.txt");
                ASSERT_FALSE(d) << what;
                EXPECT_EQ(d.error().code(), sgcl::compress::errc::wrong_password) << what;
            }
        }
    }
}

// Round trips in memory: sizes around the block (0..33 bytes, the padding
// of the last one), solid and not, only directories with the header
// encrypted, a writer in a task; the key not kept in the options
TEST(SevenZipAes_Tests, RoundTrips) {
    sgcl::io::buffer b;
    {
        auto o = with_password("p\xC3\xA4ss");
        o.solid = false;
        o.level = 1;
        sevenzip::writer w(b, o);
        for (size_t n = 0; n <= 33; ++n) {
            w.add(sgcl::string("f" + std::to_string(n)), compress_test::bytes(std::string(n, char('a' + n % 26))));
        }
        w.add("big", compress_test::bytes(repo_text(200000)));
        ASSERT_TRUE(w.close());
    }
    auto a = sevenzip::archive::from(b.data(), with_password("p\xC3\xA4ss"));
    ASSERT_TRUE(a) << a.error().message();
    for (size_t n = 0; n <= 33; ++n) {
        auto d = a->read(sgcl::string("f" + std::to_string(n)));
        ASSERT_TRUE(d) << n << ": " << d.error().message();
        EXPECT_EQ(text_of(*d), std::string(n, char('a' + n % 26))) << n;
        auto e = a->find(sgcl::string("f" + std::to_string(n)));
        EXPECT_EQ(e->encrypted, n != 0) << n;
    }
    EXPECT_EQ(text_of(value_of(a->read("big"))), repo_text(200000));
    // readers from several threads at once: the keys shared, made once
    {
        auto opened = sevenzip::archive::from(b.data(), with_password("p\xC3\xA4ss"));
        ASSERT_TRUE(opened);
        std::atomic<int> good{0};
        std::vector<std::thread> threads;
        for (int t = 0; t < 4; ++t) {
            threads.emplace_back([&, t] {
                for (size_t n = size_t(t); n <= 33; n += 4) {
                    auto d = opened->read(sgcl::string("f" + std::to_string(n)));
                    good += d && text_of(*d) == std::string(n, char('a' + n % 26));
                }
            });
        }
        for (auto& t : threads) {
            t.join();
        }
        EXPECT_EQ(good.load(), 34);
    }
    // only directories: no folder, the header encrypted
    sgcl::io::buffer dirs;
    {
        sevenzip::writer w(dirs, with_password("x"));
        w.add_directory("d1");
        w.add_directory("d1/d2");
        ASSERT_TRUE(w.close());
    }
    EXPECT_FALSE(sevenzip::archive::from(dirs.data()));
    auto d = sevenzip::archive::from(dirs.data(), with_password("x"));
    ASSERT_TRUE(d) << d.error().message();
    EXPECT_EQ(d->entries().size(), 2u);
    // a task's writer, and async_open with the password
    scratch_dir scratch("sgcl-7zaesrt");
    auto path = (scratch.path() / "t.7z").string();
    auto text = repo_text(150000);
    auto task = sgcl::async::spawn([](std::string path, std::string text) -> sgcl::async::task<std::string> {
        {
            sevenzip::writer w(sgcl::string(path), with_password("Secret"));
            sgcl::io::writer e = w.create("text.txt");
            if (!co_await e.async_write(compress_test::bytes(text))) {
                co_return "write";
            }
            auto r = co_await w.async_close();
            if (!r) {
                co_return std::string(r.error().message().as_string_view());
            }
        }
        auto a = co_await sevenzip::archive::async_open(sgcl::string(path), with_password("Secret"));
        if (!a) {
            co_return std::string(a.error().message().as_string_view());
        }
        auto d = co_await a->async_read(*a->find("text.txt"));
        if (!d || text_of(*d) != text) {
            co_return "read";
        }
        auto n = co_await sevenzip::archive::async_open(sgcl::string(path));
        co_return n ? std::string("opened without a password") : std::string(n.error().message().as_string_view());
    }(path, text));
    auto said = task.wait();
    EXPECT_NE(said.find("7z: password required"), std::string::npos) << said;
    sgcl::async::scheduler::stop();
    if (!seven_zip().empty()) {
        std::ofstream(scratch.path() / "rt.7z", std::ios::binary).write(reinterpret_cast<const char*>(b.data().data()), std::streamsize(b.size()));
        auto t = run_7zz(scratch.path(), "t -pp\xC3\xA4ss rt.7z");
        EXPECT_NE(t.out.find("Everything is Ok"), std::string::npos) << t.out;
        EXPECT_NE(run_7zz(scratch.path(), "t -pSecret t.7z").out.find("Everything is Ok"), std::string::npos);
    }
}

// A folder made by hand: 7zAES over Copy at k = 63 (the key the salt and
// the password themselves, which 7-Zip reads too), and at k = 25, past the
// limit, refused before any round is run
TEST(SevenZipAes_Tests, NoHashingAndPastTheLimit) {
    namespace wr = sgcl::compress::detail::sevenzip_writing;
    auto make = [](uint32_t k, const std::string& data, const std::string& password) {
        uint8_t salt[16], iv[16];
        for (int i = 0; i < 16; ++i) {
            salt[i] = uint8_t(i + 1);
            iv[i] = uint8_t(0xA0 + i);
        }
        aes7::Props p;
        p.k = k;
        p.salt_size = 16;
        std::memcpy(p.salt, salt, 16);
        std::vector<uint8_t> packed(data.begin(), data.end());
        packed.resize((packed.size() + 15) & ~size_t(15), 0);
        if (k <= aes7::MaxRounds || k == aes7::NoHash) {
            aes7::Password pw(password);
            aes7::Cbc(aes7::derive(pw, p), iv).encrypt(packed.data(), packed.size());
        }
        wr::FolderRecord f;
        wr::CoderRecord a, c;
        a.method = sgcl::compress::detail::sevenzip_format::Aes;
        a.props = aes7::props(k, salt, iv);
        c.method = sgcl::compress::detail::sevenzip_format::Copy;
        f.coders = {a, c};
        f.coder_sizes = {data.size(), data.size()};
        f.unpacked = data.size();
        f.packed = packed.size();
        f.sizes.push_back(data.size());
        f.crcs.push_back(sgcl::hash::crc32::of(compress_test::bytes(data)));
        wr::FileRecord r;
        r.name = u"data.bin";
        r.stream = true;
        r.size = data.size();
        r.crc = f.crcs[0];
        r.attributes = 0x8020 | (0100644u << 16);
        std::vector<uint8_t> out(32, 0);
        out.insert(out.end(), packed.begin(), packed.end());
        auto plain = wr::header({f}, {r});
        std::vector<uint8_t> hp, he;
        wr::packed_header(plain, packed.size(), hp, he);
        out.insert(out.end(), hp.begin(), hp.end());
        out.insert(out.end(), he.begin(), he.end());
        auto sig = wr::signature(packed.size() + hp.size(), he);
        std::copy(sig.begin(), sig.end(), out.begin());
        return std::string(out.begin(), out.end());
    };
    std::string data = repo_text(1000);
    auto nohash = make(aes7::NoHash, data, "pw");
    auto a = sevenzip::archive::from(compress_test::bytes(nohash), with_password("pw"));
    ASSERT_TRUE(a);
    auto d = a->read("data.bin");
    ASSERT_TRUE(d) << d.error().message();
    EXPECT_EQ(text_of(*d), data);
    if (!seven_zip().empty()) {
        scratch_dir scratch("sgcl-7zaesk");
        put(scratch.path() / "nohash.7z", nohash);
        auto x = run_7zz(scratch.path(), "x -ppw nohash.7z");
        EXPECT_EQ(x.code, 0) << x.out;
        EXPECT_EQ(slurp(scratch.path() / "data.bin"), data);
    }
    auto past = make(25, data, "pw");
    auto b = sevenzip::archive::from(compress_test::bytes(past), with_password("pw"));
    ASSERT_TRUE(b);
    // refused before any round: its work and not its wall-clock time (a
    // bound of 500 ms before, which a loaded machine stretches); 2^25
    // rounds are about 0.8 s
    auto e = b->read("data.bin");
    const double work = linearity::work_of([&] { (void)b->read("data.bin"); });   // the same refusal, measured
    ASSERT_FALSE(e);
    EXPECT_EQ(e.error().code(), sgcl::compress::errc::too_large);
    EXPECT_NE(std::string(e.error().message().as_string_view()).find("2^25"), std::string::npos) << e.error().message();
    EXPECT_LT(work, 0.1 * sanitizer::work_factor) << work * 1e3 << " ms of nominal work (instructions / 8e9)";
}

// The password's UTF-16 is laid out in one block reserved for the whole
// of it: the vector never grows, so no block that held a part of the
// password is freed without being wiped (a 4-byte UTF-8 character is a
// surrogate pair, four bytes: two per UTF-8 byte at most)
TEST(SevenZipAes_Tests, APasswordIsLaidOutInOneBlock) {
    namespace aes7 = sgcl::compress::detail::sevenzip_aes;
    for (std::string utf8 : {std::string("Secret"), std::string("za\xC5\xBC\xC3\xB3\xC5\x82\xC4\x87 \xF0\x9F\x98\x80"),
                             std::string(1000, 'x'), std::string("\xE2\x82\xAC\xE2\x82\xAC\xE2\x82\xAC")}) {
        aes7::Password password(utf8);
        EXPECT_EQ(password.bytes().capacity(), 2 * utf8.size()) << utf8;
        EXPECT_LE(password.bytes().size(), password.bytes().capacity());
    }
}

// A packed header's streams read short (the file shrank between the
// size taken and the read): what the asynchronous open decodes is the
// bytes it got, as the stream they are, and the decoder stops at their
// end with an error; with all of them it decodes. The Opener's steps as
// async_open takes them, over memory
TEST(SevenZip_Tests, APackedHeaderReadShortEndsWithAnError) {
    sgcl::io::buffer b;
    {
        sevenzip::writer w(b);
        for (int i = 0; i < 40; ++i) {
            sgcl::io::writer e = w.create(sgcl::string("file-" + std::to_string(i) + ".txt"));
            ASSERT_TRUE(e.write(compress_test::bytes(std::string(100 + i, char('a' + i % 26)))));
        }
        ASSERT_TRUE(w.close());
    }
    auto data = b.data();
    auto bytes = reinterpret_cast<const uint8_t*>(data.data());
    auto run = [&](size_t keep, bool& decoded) {
        sevenzip::detail::Opener o(data.size(), sgcl::compress::limits{});
        ASSERT_TRUE(o.signature(bytes, data.size()));
        ASSERT_FALSE(o.empty());
        bool plain = false;
        ASSERT_TRUE(o.header(bytes + o.header_offset(), size_t(o.header_size()), plain));
        ASSERT_FALSE(plain) << "the writer packs its header";
        const auto& p = o.packed();
        uint64_t first = p.pack_offsets.empty() ? 0 : p.pack_offsets.front();
        uint64_t total = 0;
        for (auto v : p.pack_sizes) {
            total += v;
        }
        ASSERT_GT(total, 4u);
        size_t got = keep == size_t(-1) ? size_t(total) : std::min(keep, size_t(total));
        sgcl::compress::detail::Source m;
        m.memory = data.subslice(size_t(first), got);
        m.size = got;
        decoded = o.decode(m, plain, first) && plain;
        if (!decoded) {
            EXPECT_TRUE(o.failure().has_value());
        }
    };
    bool whole = false, half = false, none = false;
    run(size_t(-1), whole);
    run(10, half);
    run(0, none);
    EXPECT_TRUE(whole);
    EXPECT_FALSE(half);
    EXPECT_FALSE(none);
}

// BZip2 folders (DESIGN 619): coder 04 02 02 with no properties, as
// 7-Zip lists it ("BZip2" in 7zz l -slt), one stream a folder whose header
// "BZh" + digit names its block: 100 KB x max(1, level), so 0 and 1 are
// both '1' and 9 is '9' (the folder's packed stream starts right after the
// 32 bytes of the signature header when nothing is encrypted). The entries
// at the edges of a block: empty, one byte, and the most a level-9 block
// holds of bytes without runs (900 000 - 19, the first run-length pass
// adding nothing) and one byte more, which starts a second block (two
// block magics, 31 41 59 26 53 59, in the stream at any bit; a match
// inside the compressed bits by chance is about 2^-48 a bit). A 10 MB input of noise next to text (pitfall
// 13) comes back byte for byte through 7zz and through our reader.
TEST(SevenZip_Tests, Bzip2Folders) {
    SKIP_WITHOUT_7ZZ();
    scratch_dir scratch("sgcl-7zbz");
    sgcl::compress::sevenzip::entry_info info;
    info.modified = sgcl::time::datetime::from_unix(1790000000, sgcl::time::zone::utc());
    auto noise = [](size_t n, uint32_t seed) {
        std::string s(n, '\0');
        uint32_t x = seed;
        char last = 0;
        for (auto& c : s) {
            x = x * 1664525u + 1013904223u;
            c = char(x >> 24);
            if (c == last) {
                c = char(c + 1);   // no two equal bytes in a row: no run for the first pass
            }
            last = c;
        }
        return s;
    };
    for (int level = 0; level <= 9; ++level) {
        sgcl::io::buffer b;
        sevenzip::writer w(b, {.method = sevenzip::method::bzip2, .level = level, .auto_filters = false});
        w.add("a.txt", compress_test::bytes(repo_text(5000)), info);
        ASSERT_TRUE(w.close()) << level;
        auto v = b.data();
        ASSERT_GT(v.size(), 36u);
        const auto* p = reinterpret_cast<const char*>(v.data());
        EXPECT_EQ(std::string(p + 32, 3), "BZh") << level;
        EXPECT_EQ(p[35], char('0' + std::max(1, level))) << level;
        auto a = sevenzip::archive::from(b.data());
        ASSERT_TRUE(a) << level;
        auto d = a->read("a.txt");
        ASSERT_TRUE(d) << level;
        EXPECT_EQ(text_of(*d), repo_text(5000)) << level;
    }
    struct Case {
        std::string name;
        std::string data;
        int blocks;
    };
    std::vector<Case> cases = {
        {"empty", "", 0},
        {"one", "x", 1},
        {"block", noise(900000 - 19, 7), 1},
        {"block-and-one", noise(900000 - 18, 7), 2},
    };
    std::string mixed = noise(5u << 20, 11) + repo_text(5u << 20);
    mixed.resize(10u << 20, 'z');
    cases.push_back({"mixed", mixed, -1});
    for (auto& c : cases) {
        auto archive = scratch.path() / (c.name + ".7z");
        {
            sevenzip::writer w(sgcl::string(archive.string()), {.method = sevenzip::method::bzip2, .level = 9, .auto_filters = false});
            w.add(sgcl::string(c.name), compress_test::bytes(c.data), info);
            auto r = w.close();
            ASSERT_TRUE(r) << c.name << ": " << r.error().message();
        }
        auto l = run_7zz(scratch.path(), "l -slt '" + archive.string() + "'");
        if (!c.data.empty()) {
            EXPECT_NE(l.out.find("Method = BZip2"), std::string::npos) << c.name << ": " << l.out.substr(0, 2000);
        }
        auto out = scratch.path() / ("x-" + c.name);
        fs::create_directories(out);
        auto x = run_7zz(out, "x '" + archive.string() + "'");
        ASSERT_EQ(x.code, 0) << c.name << ": " << x.out;
        EXPECT_TRUE(slurp(out / c.name) == c.data) << c.name;
        if (c.blocks >= 0) {
            // a block's magic at any bit: only the first block is aligned to a byte
            std::string packed = slurp(archive);
            int magics = 0;
            uint64_t window = 0;
            for (size_t i = 0; i < packed.size() * 8; ++i) {
                window = ((window << 1) | ((uint8_t(packed[i / 8]) >> (7 - i % 8)) & 1)) & 0xFFFFFFFFFFFFull;
                magics += i >= 47 && window == 0x314159265359ull;
            }
            EXPECT_EQ(magics, c.blocks) << c.name;
        }
        auto a = sevenzip::archive::open(sgcl::string(archive.string()));
        ASSERT_TRUE(a) << c.name;
        auto d = a->read(sgcl::string(c.name));
        ASSERT_TRUE(d) << c.name << ": " << d.error().message();
        EXPECT_TRUE(text_of(*d) == c.data) << c.name;
    }
}

// An entry whose data ends in exactly four equal bytes, written with BZip2:
// the stream's last symbol is the run's count of 0, which makes no byte,
// and the reader, asking the folder's decoder at the entry's size whether
// its data ends there, got "more" and refused the archive 7-Zip reads
// ("7z: a coder's data goes on past its size in the header"; the fuzz
// input tests/compress/fuzz/seeds/sevenzip_writer/bzip2-run-of-four-at-the-end,
// its 262 bytes here and in Bzip2_Tests.TheLastSymbolOfABlockMakingNothingInAnExactBuffer;
// DESIGN 757). The same at the end of a solid folder of two entries, at every
// level, and through 7zz where it is.
TEST(SevenZip_Tests, AnEntryEndingInARunOfFourWithBzip2) {
    std::string tail = std::string(256, 'i') + "\xBC\xBC\xBC\xBC";
    std::string fuzz_body;
    {
        static const unsigned char body[] = {
            0x00, 0x00, 0x00, 0x00, 0x6C, 0x72, 0x77, 0x65, 0x20, 0x6C, 0x6C, 0x64, 0x2C, 0x20, 0x28, 0x68,
            0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC,
            0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC,
            0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xA1, 0x00, 0x05, 0x6E, 0x2E, 0x74, 0x78, 0x74,
            0x11, 0x10, 0x23, 0x20, 0x53, 0x47, 0x43, 0x4C, 0x0A, 0x0A, 0x23, 0x23, 0x20, 0x57, 0x68, 0x61,
            0x74, 0x20, 0x69, 0x74, 0x20, 0x69, 0x73, 0x0A, 0x53, 0x47, 0x43, 0x4C, 0x20, 0x69, 0x73, 0x20,
            0x61, 0x20, 0x43, 0x2B, 0x2B, 0x32, 0x30, 0x20, 0x61, 0x70, 0x70, 0x61, 0x6D, 0x20, 0x77, 0x68,
            0x41, 0x74, 0x20, 0x51, 0x74, 0x20, 0x67, 0x69, 0x76, 0x65, 0x73, 0x20, 0x69, 0x74, 0x20, 0x6E,
            0x61, 0x65, 0x20, 0x6C, 0x28, 0x69, 0x62, 0x72, 0x61, 0x72, 0x79, 0x2C, 0x20, 0x68, 0x65, 0x61,
            0x64, 0x65, 0x72, 0x2D, 0x6F, 0x6E, 0x6C, 0x79, 0x2C, 0x20, 0x77, 0x69, 0x74, 0x68, 0x20, 0x6E,
            0x6F, 0x20, 0x64, 0x65, 0x70, 0x65, 0x6E, 0x64, 0x65, 0x6E, 0x63, 0x79, 0x20, 0x62, 0x65, 0x79,
            0x6F, 0x6E, 0x64, 0x20, 0x74, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0xBC, 0x68, 0x65, 0x20,
            0x73, 0x74, 0x61, 0x61, 0x20, 0x43, 0x2B, 0x2B, 0x20, 0x70, 0x72, 0x6F, 0x67, 0x72, 0x61, 0x6D,
            0x20, 0x77, 0x68, 0x61, 0x74, 0x20, 0x51, 0x74, 0x20, 0x67, 0x69, 0x76, 0x65, 0x73, 0x20, 0x69,
            0xBC, 0xBC, 0xBC, 0xBC, 0x74, 0x20, 0xED, 0xED, 0xED, 0xED, 0xED, 0xED, 0xED, 0xED, 0xED, 0xED,
            0xED, 0xED, 0xED, 0xED, 0xED, 0xED, 0xED, 0x20, 0x51, 0x74, 0x20, 0x67, 0x69, 0x76, 0x65, 0x73,
            0x20, 0x69, 0xBC, 0xBC, 0xBC, 0xBC,
        };
        fuzz_body.assign(reinterpret_cast<const char*>(body), sizeof body);
        ASSERT_EQ(fuzz_body.size(), 262u);
    }
    // the fuzz input's settings: BZip2 at level 2, not solid, the automatic filters on (none fits)
    {
        sgcl::io::buffer b;
        sevenzip::writer w(b, {.method = sevenzip::method::bzip2, .level = 2, .solid = false});
        w.add("a.bin", compress_test::bytes(fuzz_body));
        ASSERT_TRUE(w.close());
        auto a = sevenzip::archive::from(b.data());
        ASSERT_TRUE(a);
        ASSERT_EQ(a->entries().size(), 1u);
        auto d = a->read("a.bin");
        ASSERT_TRUE(d) << d.error().message();
        EXPECT_TRUE(text_of(*d) == fuzz_body);
    }
    // the run at the end of a solid folder of two entries, at every level
    for (int level = 0; level <= 9; ++level) {
        sgcl::io::buffer b;
        sevenzip::writer w(b, {.method = sevenzip::method::bzip2, .level = level});
        w.add("first.txt", compress_test::bytes(repo_text(3000)));
        w.add("last.bin", compress_test::bytes(tail));
        ASSERT_TRUE(w.close()) << level;
        auto a = sevenzip::archive::from(b.data());
        ASSERT_TRUE(a) << level;
        ASSERT_EQ(a->entries().size(), 2u) << level;
        auto d = a->read("last.bin");
        ASSERT_TRUE(d) << level << ": " << d.error().message();
        EXPECT_TRUE(text_of(*d) == tail) << level;
        auto first = a->read("first.txt");
        ASSERT_TRUE(first) << level;
        EXPECT_EQ(text_of(*first), repo_text(3000)) << level;
    }
    if (seven_zip().empty()) {
        return;
    }
    // 7-Zip reads what was written (the writer was right all along: the reader was not)
    scratch_dir scratch("sgcl-7zrun4");
    auto archive = scratch.path() / "run4.7z";
    {
        sevenzip::writer w(sgcl::string(archive.string()), {.method = sevenzip::method::bzip2, .level = 2, .solid = false});
        w.add("a.bin", compress_test::bytes(fuzz_body));
        w.add("last.bin", compress_test::bytes(tail));
        ASSERT_TRUE(w.close());
    }
    auto t = run_7zz(scratch.path(), "t '" + archive.string() + "'");
    EXPECT_EQ(t.code, 0) << t.out;
    EXPECT_NE(t.out.find("Everything is Ok"), std::string::npos) << t.out;
    auto out = scratch.path() / "x";
    fs::create_directories(out);
    auto x = run_7zz(out, "x '" + archive.string() + "'");
    ASSERT_EQ(x.code, 0) << x.out;
    EXPECT_TRUE(slurp(out / "a.bin") == fuzz_body);
    EXPECT_TRUE(slurp(out / "last.bin") == tail);
}

namespace {
    // Archives made by hand from 7zFormat.txt (the LZMA SDK's description of
    // the format): a number is its short form below 0x80, else 0xFF and the
    // eight bytes of the value, little-endian (the leading 1 bits of the
    // first byte count the bytes after it)
    std::string number7z(uint64_t v) {
        if (v < 0x80) {
            return std::string(1, char(v));
        }
        std::string s(1, char(0xFF));
        for (int i = 0; i < 8; ++i) {
            s += char(uint8_t(v >> (8 * i)));
        }
        return s;
    }

    std::string le7z(uint64_t v, int width) {
        std::string s;
        for (int i = 0; i < width; ++i) {
            s += char(uint8_t(v >> (8 * i)));
        }
        return s;
    }

    // The signature header ("7z\xBC\xAF\x27\x1C", version 0.4, the start
    // header's CRC-32, the next header's offset, size and CRC-32), the packed
    // streams from byte 32, the next header after them
    std::string archive7z(const std::string& streams, const std::string& next) {
        std::string start = le7z(streams.size(), 8) + le7z(next.size(), 8) + le7z(sgcl::hash::crc32::of(compress_test::bytes(next)), 4);
        return std::string("7z\xBC\xAF\x27\x1C\x00\x04", 8) + le7z(sgcl::hash::crc32::of(compress_test::bytes(start)), 4) + start + streams + next;
    }

    // The streams info of one packed stream of `packed` bytes at 0 and one
    // folder of one coder (`coder`: its flags, ID and properties) over it,
    // stating `unpacked` bytes, no CRC: kPackInfo (pack position, count,
    // kSize, the size, kEnd), kUnpackInfo (kFolder, count, not external,
    // the coders' count and the coder, kCodersUnpackSize, the size, kEnd)
    std::string one_folder7z(size_t packed, const std::string& coder, uint64_t unpacked) {
        return std::string("\x06", 1) + number7z(0) + number7z(1) + "\x09" + number7z(packed) + std::string("\x00", 1) +
               "\x07\x0B" + number7z(1) + std::string("\x00", 1) + number7z(1) + coder + "\x0C" + number7z(unpacked) + std::string("\x00", 1);
    }

    // A packed header (kEncodedHeader, the streams info, kEnd) whose folder
    // states `unpacked` bytes over `stream`
    std::string packed_header7z(const std::string& stream, const std::string& coder, uint64_t unpacked) {
        return archive7z(stream, "\x17" + one_folder7z(stream.size(), coder, unpacked) + std::string("\x00", 1));
    }

    const std::string Copy7z("\x01\x00", 2);           // flags: an ID of one byte; Copy (00)
    const std::string Lzma2Coder7z("\x21\x21\x01\x18", 4);   // flags: an ID of one byte, properties; LZMA2 (21); one byte, a dictionary of 16 MiB
    constexpr uint64_t MaxHeader7z = uint64_t(64) << 20;    // sevenzip.h: the most a packed header may decode to

    // LZMA2 (the xz format's description of its chunks): 0x01, an
    // uncompressed chunk that resets the dictionary, its size less one in
    // two bytes, big-endian, the bytes; 0x00, the end
    std::string lzma2_stored(const std::string& data) {
        return std::string("\x01", 1) + char(uint8_t((data.size() - 1) >> 8)) + char(uint8_t(data.size() - 1)) + data + std::string("\x00", 1);
    }

    std::string message_of(const sgcl::compress::error& e) {
        return std::string(e.message().as_string_view());
    }
}

// A packed header whose folder states 64 MiB over a stream of five bytes
// (Copy, LZMA2): the open fails where the stream ends, with the error it had,
// having set aside no more than the first 64 KB block of the output, which
// grows with what the decoder gives (it was made whole and zeroed, 64 MiB,
// before the first byte was decoded); from memory, from a file, and the
// task's open from the file
TEST(SevenZip_Tests, APackedHeaderStatingMoreThanItsStreamHolds) {
    scratch_dir scratch("sgcl-7zph");
    const std::pair<const char*, std::string> cases[] = {
        {"copy", packed_header7z("hello", Copy7z, MaxHeader7z)},
        {"lzma2", packed_header7z(lzma2_stored("hello"), Lzma2Coder7z, MaxHeader7z)},
    };
    // the bound read twice: the header block's largest size (the hook's
    // figure: its first 64 KB, 64 MiB on the old code) and the meter's peak
    // of the rest the open allocates through operator new
    for (auto& [name, arc] : cases) {
        memory_meter m;
        SevenzipHeaderBlocks hm;
        auto a = sevenzip::archive::from(compress_test::bytes(arc));
        m.stop();
        ASSERT_FALSE(a) << name;
        EXPECT_EQ(a.error().code(), sgcl::compress::errc::corrupt) << name;
        EXPECT_EQ(message_of(a.error()), "offset 32: 7z: a coder's output ends before its size in the header") << name;   // at the folder's stream
        EXPECT_GT(hm.peak(), size_t(0)) << name;   // the hook saw the output's block
        EXPECT_LT(hm.peak(), size_t(1) << 20) << name;
        if (memory_meter::unmanaged_counted()) {
            EXPECT_LT(m.unmanaged().peak_bytes, size_t(1) << 20) << name;
        }
        auto path = scratch.path() / (std::string(name) + ".7z");
        put(path, arc);
        memory_meter f;
        SevenzipHeaderBlocks hf;
        auto b = sevenzip::archive::open(sgcl::string(path.string()));
        f.stop();
        ASSERT_FALSE(b) << name;
        EXPECT_EQ(b.error().code(), sgcl::compress::errc::corrupt) << name;
        EXPECT_EQ(message_of(b.error()), message_of(a.error())) << name;
        EXPECT_GT(hf.peak(), size_t(0)) << name;
        EXPECT_LT(hf.peak(), size_t(1) << 20) << name;
        if (memory_meter::unmanaged_counted()) {
            EXPECT_LT(f.unmanaged().peak_bytes, size_t(1) << 20) << name;
        }
        SevenzipHeaderBlocks ht;   // the task's output block (its reads are managed)
        auto code = sgcl::async::spawn([](std::string p) -> sgcl::async::task<sgcl::error_code> {
            auto r = co_await sevenzip::archive::async_open(sgcl::string(p));
            co_return r ? sgcl::error_code() : r.error().code();
        }(path.string())).wait();
        EXPECT_EQ(code, sgcl::compress::errc::corrupt) << name;
        EXPECT_GT(ht.peak(), size_t(0)) << name;
        EXPECT_LT(ht.peak(), size_t(1) << 20) << name;
    }
    sgcl::async::scheduler::stop();
}

// Per byte the folder states beyond its stream, nothing: the output starts at
// 64 KB whatever the statement (on the old code a statement of n bytes set n
// aside). The bound read twice: the output's block by the hook
// (SevenzipHeaderBlocks, plain memory the meter does not count), then the
// meter's figure of the rest
TEST(SevenZip_Tests, APackedHeaderMemoryPerStatedByte) {
    auto gen = [](size_t n) { return packed_header7z("hello", Copy7z, n); };
    auto open = [](const std::string& arc) { return sevenzip::archive::from(compress_test::bytes(arc)).has_value(); };
    auto block = sevenzip_block_per_unit(gen, open, size_t(1) << 20);
    EXPECT_EQ(block.peak_at_n, size_t(64) << 10);
    EXPECT_LE(block.peak, 0.01);
    EXPECT_LE(block.allocated, 0.01);
    EXPECT_MEMORY_LINEAR(gen, open, memory_linearity::Options{.n = size_t(1) << 20, .peak_per_unit = 0.01, .allocated_per_unit = 0.01, .which = memory_linearity::memory::unmanaged});
}

// Per byte decoded, with the statement at its 64 MiB most: the output's block
// doubles from 64 KB while the decoder fills it, so its last size B is below
// 2D for D bytes decoded (the hook's peak, 2 a byte), and the sizes it took
// sum to below 2 B <= 4D (the hook's allocated, 4 a byte); 1.3 and 2.6
// measured. The meter's bounds (3 and 4) hold the rest the open allocates
TEST(SevenZip_Tests, APackedHeaderMemoryPerDecodedByte) {
    auto gen = [](size_t n) { return packed_header7z(std::string(n, 'd'), Copy7z, MaxHeader7z); };
    auto open = [](const std::string& arc) { return sevenzip::archive::from(compress_test::bytes(arc)).has_value(); };
    auto block = sevenzip_block_per_unit(gen, open, 200000);
    EXPECT_GT(block.peak, 0.5);   // the block grew with the bytes decoded
    EXPECT_LE(block.peak, 2.0);
    EXPECT_LE(block.allocated, 4.0);
    std::printf("7z packed header's block per decoded byte: peak %.2f, allocated %.2f\n", block.peak, block.allocated);
    EXPECT_MEMORY_LINEAR(gen, open, memory_linearity::Options{.n = 200000, .peak_per_unit = 3, .allocated_per_unit = 4, .which = memory_linearity::memory::unmanaged});
}

// A packed header that decodes to its whole size through several growths of
// the output: the library's writer packs the header (LZMA) of 20 000 entries
// whose names make it past 1 MB; the archive opens from memory, from a file
// and in a task with every entry as written, its data read back
TEST(SevenZip_Tests, ALargePackedHeaderOpens) {
    constexpr int Count = 20000;
    auto name_of = [](int i) {
        return "directory-of-entries-" + std::to_string(i / 100) + "/an-entry-with-a-long-name-" + std::to_string(i) + ".txt";
    };
    sgcl::io::buffer b;
    {
        sevenzip::writer w(b);
        for (int i = 0; i < Count; ++i) {
            w.add(sgcl::string(name_of(i)), compress_test::bytes(std::to_string(i)));
        }
        ASSERT_TRUE(w.close());
    }
    auto data = b.data();
    auto raw = reinterpret_cast<const uint8_t*>(data.data());
    {
        // the header is packed, and what it states is past 1 MB: the output grows from 64 KB in five steps at least
        sevenzip::detail::Opener o(data.size(), sgcl::compress::limits{});
        ASSERT_TRUE(o.signature(raw, data.size()));
        bool plain = true;
        ASSERT_TRUE(o.header(raw + o.header_offset(), size_t(o.header_size()), plain));
        ASSERT_FALSE(plain);
        ASSERT_EQ(o.packed().folders.size(), 1u);
        EXPECT_GT(o.packed().folders[0].size(), uint64_t(1) << 20);
    }
    auto check = [&](const sevenzip::archive& a) {
        ASSERT_EQ(a.entries().size(), size_t(Count));
        for (int i = 0; i < Count; ++i) {
            ASSERT_EQ(std::string(a.entries()[size_t(i)].name.as_string_view()), name_of(i));
        }
        for (int i : {0, 1, Count / 2, Count - 1}) {
            auto d = a.read(a.entries()[size_t(i)]);
            ASSERT_TRUE(d);
            EXPECT_EQ(text_of(*d), std::to_string(i));
        }
    };
    auto a = sevenzip::archive::from(data);
    ASSERT_TRUE(a) << message_of(a.error());
    check(*a);
    scratch_dir scratch("sgcl-7zlh");
    auto path = scratch.path() / "large-header.7z";
    put(path, std::string(reinterpret_cast<const char*>(raw), data.size()));
    auto f = sevenzip::archive::open(sgcl::string(path.string()));
    ASSERT_TRUE(f) << message_of(f.error());
    check(*f);
    (void)f->close();
    auto n = sgcl::async::spawn([](std::string p) -> sgcl::async::task<size_t> {
        auto r = co_await sevenzip::archive::async_open(sgcl::string(p));
        co_return r ? r->entries().size() : 0;
    }(path.string())).wait();
    sgcl::async::scheduler::stop();
    EXPECT_EQ(n, size_t(Count));
    if (seven_zip().empty()) {
        return;
    }
    auto t = run_7zz(scratch.path(), "t '" + path.string() + "'");   // the writer's archive, as 7-Zip reads it
    EXPECT_NE(t.out.find("Everything is Ok"), std::string::npos) << t.out.substr(0, 2000);
}

namespace {
    // A plain header (kHeader, kMainStreamsInfo) of one Copy folder of five
    // bytes whose substreams info (kSubStreamsInfo, kNumUnpackStream) states
    // `count` substreams, then kSize and three sizes of 0, and ends there
    std::string substreams7z(uint64_t count) {
        std::string next = "\x01\x04" + one_folder7z(5, Copy7z, 5) + "\x08\x0D" + number7z(count) + "\x09" + std::string(3, '\0');
        return archive7z("hello", next);
    }
}

// A count of substreams stated in a few bytes of the header, past what the
// header holds: the open fails where the header ends, with the error it had,
// and the table of the substreams' sizes grows with the sizes read (the count
// alone set 13 bytes a substream aside, at the limit of 1 000 000 entries)
TEST(SevenZip_Tests, SubstreamsStatedPastTheHeader) {
    const std::string arc = substreams7z(sgcl::compress::limits{}.max_entries);
    memory_meter m;
    auto a = sevenzip::archive::from(compress_test::bytes(arc));
    m.stop();
    ASSERT_FALSE(a);
    EXPECT_EQ(a.error().code(), sgcl::compress::errc::corrupt);
    EXPECT_EQ(message_of(a.error()), "offset " + std::to_string(arc.size()) + ": 7z: the header ends early");   // the header's end: it lies last
    if (memory_meter::unmanaged_counted()) {
        EXPECT_LT(m.unmanaged().peak_bytes, size_t(1) << 20);
    }
    // a count the sizes back opens: two substreams of 2 and 3 bytes
    std::string next = "\x01\x04" + one_folder7z(5, Copy7z, 5) + std::string("\x08\x0D\x02\x09\x02\x00", 6) + std::string("\x00\x05\x02", 3) +
                       "\x11" + number7z(1 + 2 * 4) + std::string("\x00" "a\x00\x00\x00" "b\x00\x00\x00", 9) + std::string("\x00\x00", 2);
    const std::string good = archive7z("hello", next);   // named: the archive reads it in place
    auto ok = sevenzip::archive::from(compress_test::bytes(good));
    ASSERT_TRUE(ok) << message_of(ok.error());
    ASSERT_EQ(ok->entries().size(), 2u);
    EXPECT_EQ(text_of(value_of(ok->read("a"))), "he");
    EXPECT_EQ(text_of(value_of(ok->read("b"))), "llo");
}

// Per substream stated past the header, nothing (18 bytes on the old code:
// the sizes, flags and CRCs, 13 bytes asked, in the blocks malloc gives)
TEST(SevenZip_Tests, SubstreamsMemoryPerStatedCount) {
    EXPECT_MEMORY_LINEAR([](size_t n) { return substreams7z(n); },
                         [](const std::string& arc) { return sevenzip::archive::from(compress_test::bytes(arc)).has_value(); },
                         memory_linearity::Options{.n = 200000, .peak_per_unit = 0.01, .allocated_per_unit = 0.01, .which = memory_linearity::memory::unmanaged});
}

// The same in managed memory (Debug), where the parsed header's sizes, flags
// and CRCs lie since DESIGN 885 (sgcl::vector, as the archive's state that
// keeps them): nothing per substream stated past the header
TEST(SevenZip_Tests, SubstreamsManagedMemoryPerStatedCount) {
    EXPECT_MEMORY_LINEAR([](size_t n) { return substreams7z(n); },
                         [](const std::string& arc) { return sevenzip::archive::from(compress_test::bytes(arc)).has_value(); },
                         memory_linearity::Options{.n = 200000, .peak_per_unit = 0.01, .allocated_per_unit = 0.01, .which = memory_linearity::memory::managed});
}

namespace {
    std::string incompressible(size_t n) {
        std::mt19937_64 rng(11);
        std::string s(n, '\0');
        for (char& c : s) {
            c = char(rng() >> 56);
        }
        return s;
    }

    sgcl::span<const std::byte> bytes_of(const std::string& s) {
        return {reinterpret_cast<const std::byte*>(s.data()), s.size()};
    }
}

// A writer's plain output costs nothing per byte written (review D4). It is
// written at FlushAt (256 KB) and its room kept up to KeepOut (512 KB, the
// capacity the doubling gives it past FlushAt), so the cycle of writes and
// flushes reuses one block: on 32736a3ec each flush gave the room back past
// 64 KB and the output grew from nothing again: 2032 B allocated a KB
// written in writes of 4 KB. A large write goes in portions, its coding
// written at FlushAt between them: on 32736a3ec the whole write's coding was
// held before its flush, 1024 B of peak a KB. The unit a KB of data, Copy
// (the output the data); what stays is the header's and the entry's, the
// same at every size: the bounds a byte a KB, against the 2032 and 1024 B a
// KB the two defects cost
TEST(SevenZip_Tests, AWritersPlainOutputPerByteWritten) {
    auto gen = [](size_t n) { return incompressible(n << 10); };
    auto small = [](const std::string& d) {
        sgcl::io::buffer out;
        sevenzip::writer w(out, sevenzip::options{.method = sevenzip::method::copy});
        auto e = w.create("a");
        if (!e) {
            return false;
        }
        for (size_t at = 0; at < d.size(); at += 4096) {
            (void)e->write(bytes_of(d).subspan(at, std::min<size_t>(4096, d.size() - at)));
        }
        return w.close().has_value();
    };
    auto large = [](const std::string& d) {
        sgcl::io::buffer out;
        sevenzip::writer w(out, sevenzip::options{.method = sevenzip::method::copy});
        auto e = w.create("a");
        if (!e) {
            return false;
        }
        (void)e->write(bytes_of(d));
        return w.close().has_value();
    };
    const memory_linearity::Options o{.n = 1024, .peak_per_unit = 1, .allocated_per_unit = 1, .which = memory_linearity::memory::unmanaged};
    EXPECT_MEMORY_LINEAR(gen, small, o);
    EXPECT_MEMORY_LINEAR(gen, large, o);
}
