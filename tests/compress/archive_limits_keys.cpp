//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Whose limits an archive's reads take, and when an entry's reader lets its
// keys go (DESIGN 1016, the module review's C1, C3 and D3).
//
// 7z: the limits an archive is opened with are its own for the forms of
// read, reader, walk and async_walk given none, and extract walks with its
// options' limits (max_memory against each folder's decoders, before
// anything is written; max_size 0 no bound on a folder). On 34ecd489d those
// forms and extract took the default limits whatever they were given: an
// extract with max_memory 1 MiB wrote the file, a walk of an archive opened
// with max_size 1500 read past it.
//
// zip: an entry's reader zeroes its keys (AES's schedule and HMAC state,
// ZipCrypto's three keys) at the end of its data, at its first error and at
// a read that finds the archive closed, which answers io::errc::closed; a
// 7z reader of an encrypted folder answers closed after the archive's close
// too. On 34ecd489d the keys stayed until the collector swept the reader
// (zip_keys_live +1 a read, +50 after an extract of 50 entries) and a
// reader opened before close() decrypted on to the end. The collector is
// parked: no sweep explains a count back at its start.
//
// zip: read(e, l) holds the entry's decoders to l.max_memory (an LZMA, xz
// or zstd entry whose header asks for more is refused before it is
// allocated); on 34ecd489d they took the default limits.
#include <tests/compress/common.h>
#include <tests/common/temp_dir.h>

#include <sgcl/compress/detail/zip_crypt.h>

#include <filesystem>
#include <string>

using namespace compress_test;
namespace zip = compress::zip;
namespace sevenzip = compress::sevenzip;
namespace fs = std::filesystem;
using compress::errc;

namespace {
    std::string words(size_t n, unsigned seed = 0) {
        static const char* w[] = {"alpha ", "beta ", "gamma ", "delta ", "epsilon ", "zeta\n", "eta ", "theta "};
        std::string s;
        s.reserve(n + 16);
        uint32_t x = 2463534242u + seed;
        while (s.size() < n) {
            x ^= x << 13;
            x ^= x >> 17;
            x ^= x << 5;
            s += w[x % 8];
        }
        s.resize(n);
        return s;
    }

    sgcl::span<const std::byte> view(const std::string& s) {
        return sgcl::span<const std::byte>(reinterpret_cast<const std::byte*>(s.data()), s.size());
    }

    void put(const fs::path& p, sgcl::slice<const std::byte> d) {
        std::FILE* f = std::fopen(p.c_str(), "wb");
        ASSERT_TRUE(f);
        ASSERT_EQ(std::fwrite(d.data(), 1, d.size(), f), d.size());
        std::fclose(f);
    }

    bool too_large(const compress::error& e) {
        // a stream's refusal under zip comes as the decoder's io error
        // (errc::io), its code the compress category's
        return e.code() == errc::too_large || (e.io_error() && e.io_error()->code() == compress::make_error_code(errc::too_large));
    }

    bool closed(const sgcl::io::error& e) {
        return e.code() == sgcl::error_code(sgcl::io::errc::closed);
    }

    // A solid 7z of three entries of 1000 bytes, one folder
    sgcl::io::buffer three_in_a_folder() {
        sgcl::io::buffer b;
        sevenzip::writer w(b, sevenzip::options{.level = 5});
        w.add("a", view(words(1000, 1)));
        w.add("b", view(words(1000, 2)));
        w.add("c", view(words(1000, 3)));
        EXPECT_TRUE(w.close());
        return b;
    }

    // The entries async_walk() reads whole, the archive held by the frame
    sgcl::async::task<int> entries_read_by_async_walk(sevenzip::archive a) {
        int read = 0;
        auto g = a.async_walk();
        while (auto v = co_await g.next()) {
            auto all = co_await v->second.async_read_all();
            read += all ? 1 : 0;
        }
        co_return read;
    }
}

// An archive of 1.5 MiB of text at the default level: its LZMA2 decoder
// takes a dictionary of more than 1 MiB. read(e, l) refuses it under
// max_memory 1 MiB (as on the base); extract with that bound refuses it
// before anything is written, and its task the same; the default extracts
TEST(SevenZipArchiveLimits_Tests, ExtractHoldsTheOptionsMaxMemory) {
    const fs::path dir = sgcl_test::scratch_dir("sgcl_7z_limits");
    const std::string data = words(size_t(3) << 19);
    const std::string path = (dir / "big.7z").string();
    {
        sevenzip::writer w{sgcl::string(path)};
        w.add("big.txt", view(data));
        ASSERT_TRUE(w.close());
    }
    sevenzip::options tight;
    tight.limit.max_memory = uint64_t(1) << 20;
    auto a = sevenzip::archive::open(sgcl::string(path));
    ASSERT_TRUE(a);
    auto refused = a->read(a->entries()[0], compress::limits{.max_memory = uint64_t(1) << 20});
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().code(), errc::too_large) << refused.error().message();
    ASSERT_TRUE(a->close());

    auto x = sevenzip::extract(sgcl::string(path), sgcl::string((dir / "out").string()), tight);
    ASSERT_FALSE(x) << "the bound of the options held";
    EXPECT_EQ(x.error().code(), errc::too_large) << x.error().message();
    EXPECT_FALSE(fs::exists(dir / "out" / "big.txt")) << "nothing written";

    auto t = sgcl::async::spawn(sevenzip::async_extract(sgcl::string(path), sgcl::string((dir / "task").string()), tight)).wait();
    ASSERT_FALSE(t);
    EXPECT_EQ(t.error().code(), errc::too_large) << t.error().message();
    EXPECT_FALSE(fs::exists(dir / "task" / "big.txt"));

    ASSERT_TRUE(sevenzip::extract(sgcl::string(path), sgcl::string((dir / "all").string())));
    EXPECT_EQ(fs::file_size(dir / "all" / "big.txt"), data.size());
    fs::remove_all(dir);
}

// The archive opened with max_memory 1 MiB: walk(), async_walk(), read(e)
// and reader(e) take that bound; walk(limits{}) the defaults it is given
TEST(SevenZipArchiveLimits_Tests, TheOpensLimitsAreTheArchives) {
    const std::string data = words(size_t(3) << 19);
    sgcl::io::buffer b;
    {
        sevenzip::writer w(b, sevenzip::options{});
        w.add("big.txt", view(data));
        ASSERT_TRUE(w.close());
    }
    sevenzip::options tight;
    tight.limit.max_memory = uint64_t(1) << 20;
    auto a = sevenzip::archive::from(b.data(), tight);
    ASSERT_TRUE(a);
    const auto& e = a->entries()[0];
    for (auto [entry, r] : a->walk()) {
        auto all = r.read_all();
        ASSERT_FALSE(all) << "walk() with the archive's max_memory";
        EXPECT_TRUE(too_large(compress::sevenzip::detail::from_reader(all.error()))) << std::string_view(all.error().message());
    }
    auto read = a->read(e);
    ASSERT_FALSE(read);
    EXPECT_EQ(read.error().code(), errc::too_large) << read.error().message();
    auto r = a->reader(e);
    ASSERT_TRUE(r);
    EXPECT_FALSE(r->read_all());
    EXPECT_EQ(sgcl::async::spawn(entries_read_by_async_walk(*a)).wait(), 0) << "async_walk() with the archive's max_memory";
    for (auto [entry, rd] : a->walk(compress::limits{})) {
        auto all = rd.read_all();
        ASSERT_TRUE(all) << "walk(limits{}): the defaults given";
        EXPECT_EQ(all->size(), data.size());
    }
}

// A solid folder of three entries of 1000 bytes, the archive opened with
// max_size 1500: walk() reads the first entry and refuses the two whose
// end in the folder passes 1500, as walk(l) does; extract with max_size 0
// (none) or the total reads the whole folder, and past the total refuses
// before anything is written
TEST(SevenZipArchiveLimits_Tests, ASolidFolderUnderTheArchivesMaxSize) {
    sgcl::io::buffer b = three_in_a_folder();
    auto a = sevenzip::archive::from(b.data(), compress::limits{.max_size = 1500});
    ASSERT_TRUE(a);
    ASSERT_EQ(a->entries().size(), 3u);
    EXPECT_EQ(a->entries()[0].folder, a->entries()[2].folder) << "one folder";
    int i = 0;
    for (auto [e, r] : a->walk()) {
        auto all = r.read_all();
        EXPECT_EQ(bool(all), i == 0) << e.name;
        if (!all) {
            EXPECT_TRUE(too_large(compress::sevenzip::detail::from_reader(all.error()))) << std::string_view(all.error().message());
        }
        ++i;
    }
    EXPECT_EQ(i, 3);
    EXPECT_FALSE(a->read("c")) << "read(name) with the archive's max_size";
    EXPECT_TRUE(a->read("c", compress::limits{})) << "with the limits given";

    const fs::path dir = sgcl_test::scratch_dir("sgcl_7z_solid");
    const fs::path path = dir / "solid.7z";
    put(path, b.data());
    sevenzip::options none;
    none.limit.max_size = 0;
    ASSERT_TRUE(sevenzip::extract(sgcl::string(path.string()), sgcl::string((dir / "none").string()), none));
    EXPECT_EQ(fs::file_size(dir / "none" / "c"), 1000u);
    sevenzip::options total;
    total.limit.max_size = 3000;
    ASSERT_TRUE(sevenzip::extract(sgcl::string(path.string()), sgcl::string((dir / "total").string()), total));
    EXPECT_EQ(fs::file_size(dir / "total" / "c"), 1000u);
    sevenzip::options under;
    under.limit.max_size = 2999;
    auto x = sevenzip::extract(sgcl::string(path.string()), sgcl::string((dir / "under").string()), under);
    ASSERT_FALSE(x);
    EXPECT_EQ(x.error().code(), errc::too_large);
    EXPECT_FALSE(fs::exists(dir / "under" / "a"));
    fs::remove_all(dir);
}

namespace {
    // An archive of n AES-256 entries of the text, the password "pw"
    sgcl::io::buffer aes_zip(const std::string& data, int n = 1) {
        sgcl::io::buffer b;
        zip::writer w(sgcl::io::writer(b), zip::options{.password = "pw"});
        for (int i = 0; i < n; ++i) {
            EXPECT_TRUE(w.add(sgcl::string("f" + std::to_string(i)), view(data)));
        }
        EXPECT_TRUE(w.close());
        return b;
    }
}

TEST(ZipReaderKeys_Tests, TheKeysGoAtTheEndAtAnErrorAndAtTheClose) {
    namespace cd = compress::detail;
    const std::string data = words(200000);
    sgcl::io::buffer b = aes_zip(data);
    sgcl::collector::stepper parked(true);
    parked.advance_to(sgcl::collector::stepper::phase::start);
    const long keys = cd::zip_keys_live.load();
    {
        auto a = zip::archive::from(b.data(), zip::options{.password = "pw"});
        ASSERT_TRUE(a);
        auto r = a->read("f0");
        ASSERT_TRUE(r) << r.error().message();
        EXPECT_EQ(r->size(), data.size());
        EXPECT_EQ(cd::zip_keys_live.load(), keys) << "read(): the keys go at the end of the data";

        auto t = sgcl::async::spawn(a->async_read(a->entries()[0])).wait();
        ASSERT_TRUE(t);
        EXPECT_EQ(cd::zip_keys_live.load(), keys) << "async_read()";

        auto rd = a->reader("f0");
        ASSERT_TRUE(rd);
        auto all = rd->read_all();
        ASSERT_TRUE(all);
        EXPECT_EQ(cd::zip_keys_live.load(), keys) << "a reader read to its end";
        std::byte one[16];
        auto again = rd->read(one);
        ASSERT_TRUE(again);
        EXPECT_EQ(*again, 0u) << "after the end: 0, with no keys";

        auto wrong = zip::archive::from(b.data(), zip::options{.password = "wrong"});
        ASSERT_TRUE(wrong);
        auto w = wrong->read("f0");
        ASSERT_FALSE(w);
        EXPECT_EQ(w.error().code(), errc::wrong_password);
        EXPECT_EQ(cd::zip_keys_live.load(), keys) << "a wrong password: the first error";

        // a reader opened before the close: the keys live while it reads,
        // and its first read after the close answers closed and lets them go
        auto open = a->reader("f0");
        ASSERT_TRUE(open);
        std::byte buf[1000];
        auto n = open->read(buf);
        ASSERT_TRUE(n);
        EXPECT_GT(*n, 0u);
        EXPECT_EQ(cd::zip_keys_live.load(), keys + 1);
        ASSERT_TRUE(a->close());
        auto after = open->read(buf);
        ASSERT_FALSE(after) << "no entry decrypted after the archive's close";
        EXPECT_TRUE(closed(after.error())) << std::string_view(after.error().message());
        EXPECT_EQ(cd::zip_keys_live.load(), keys);
        auto later = open->read(buf);
        ASSERT_FALSE(later);
        EXPECT_TRUE(closed(later.error()));
        (void)wrong->close();
    }
    {
        // extract of 50 entries from a file: no key set left
        const fs::path dir = sgcl_test::scratch_dir("sgcl_zip_keys");
        sgcl::io::buffer many = aes_zip(words(3000), 50);
        put(dir / "e.zip", many.data());
        auto x = zip::extract(sgcl::string((dir / "e.zip").string()), sgcl::string((dir / "out").string()), zip::options{.password = "pw"});
        ASSERT_TRUE(x) << x.error().message();
        EXPECT_EQ(cd::zip_keys_live.load(), keys) << "extract of 50 entries";
        EXPECT_EQ(fs::file_size(dir / "out" / "f49"), 3000u);
        fs::remove_all(dir);
    }
    parked.finish_cycle();
    parked.finish_cycle();
}

// ZipCrypto, Info-ZIP's zip -P: the keys go at the end of the data and at
// the first error, and a read after the close answers closed
TEST(ZipReaderKeys_Tests, ZipCryptosKeysAndTheClose) {
    namespace cd = compress::detail;
    if (run_status(shell_line("command -v zip"), probe_cap) != 0) {
        GTEST_SKIP() << "no zip";
    }
    const fs::path dir = sgcl_test::scratch_dir("sgcl_zip_crypto");
    const std::string data = words(200000, 5);
    {
        std::FILE* f = std::fopen((dir / "a.txt").c_str(), "wb");
        ASSERT_TRUE(f);
        std::fwrite(data.data(), 1, data.size(), f);
        std::fclose(f);
    }
    // the oracle under a time cap of 60 s (RULES §7; tests/common/capped_run.h)
    const capped_run zipped = run_capped("zip -q -P secret c.zip a.txt", 60, {.dir = dir});
    ASSERT_FALSE(zipped.capped) << "a dropped query: zip past its cap of 60 s";
    ASSERT_EQ(zipped.status, 0) << zipped.err;
    auto bytes_of = sgcl::io::read_file(sgcl::string((dir / "c.zip").string()));
    ASSERT_TRUE(bytes_of);
    sgcl::collector::stepper parked(true);
    parked.advance_to(sgcl::collector::stepper::phase::start);
    const long keys = cd::zip_keys_live.load();
    {
        auto a = zip::archive::from(bytes_of->as_slice(), zip::options{.password = "secret"});
        ASSERT_TRUE(a);
        ASSERT_EQ(a->entries()[0].encryption, zip::encryption::zip_crypto);
        auto r = a->read("a.txt");
        ASSERT_TRUE(r) << r.error().message();
        EXPECT_EQ(text(*r), data);
        EXPECT_EQ(cd::zip_keys_live.load(), keys) << "read(): the keys go at the end of the data";
        auto wrong = zip::archive::from(bytes_of->as_slice(), zip::options{.password = "Secret"});
        ASSERT_TRUE(wrong);
        EXPECT_FALSE(wrong->read("a.txt"));
        EXPECT_EQ(cd::zip_keys_live.load(), keys) << "a wrong password";
        auto open = a->reader("a.txt");
        ASSERT_TRUE(open);
        std::byte buf[1000];
        ASSERT_TRUE(open->read(buf));
        EXPECT_EQ(cd::zip_keys_live.load(), keys + 1);
        ASSERT_TRUE(a->close());
        auto after = open->read(buf);
        ASSERT_FALSE(after);
        EXPECT_TRUE(closed(after.error())) << std::string_view(after.error().message());
        EXPECT_EQ(cd::zip_keys_live.load(), keys);
    }
    parked.finish_cycle();
    parked.finish_cycle();
    fs::remove_all(dir);
}

// A 7z reader of an encrypted folder opened before the close: its read
// after the close answers closed, and so does a walk's reader
TEST(SevenZipReaderKeys_Tests, AReadAfterTheCloseAnswersClosed) {
    const std::string data = words(300000, 7);
    sgcl::io::buffer b;
    {
        sevenzip::writer w(b, sevenzip::options{.level = 1, .password = "pw"});
        w.add("a.txt", view(data));
        w.add("b.txt", view(data));
        ASSERT_TRUE(w.close());
    }
    {
        auto a = sevenzip::archive::from(b.data(), sevenzip::options{.password = "pw"});
        ASSERT_TRUE(a);
        auto r = a->reader("a.txt");
        ASSERT_TRUE(r);
        std::byte buf[1000];
        auto n = r->read(buf);
        ASSERT_TRUE(n);
        EXPECT_GT(*n, 0u);
        ASSERT_TRUE(a->close());
        auto after = r->read(buf);
        ASSERT_FALSE(after) << "no entry decrypted after the archive's close";
        EXPECT_TRUE(closed(after.error())) << std::string_view(after.error().message());
        EXPECT_FALSE(r->read(buf));
    }
    {
        auto a = sevenzip::archive::from(b.data(), sevenzip::options{.password = "pw"});
        ASSERT_TRUE(a);
        int i = 0;
        for (auto [e, r] : a->walk()) {
            std::byte buf[1000];
            if (i == 0) {
                ASSERT_TRUE(r.read(buf));
                ASSERT_TRUE(a->close());
            }
            auto after = r.read(buf);
            ASSERT_FALSE(after) << e.name;
            EXPECT_TRUE(closed(after.error())) << e.name << ": " << std::string_view(after.error().message());
            ++i;
        }
        EXPECT_EQ(i, 2);
    }
}

// An entry whose header asks its decoder for more memory than read's
// max_memory: refused before it is taken, LZMA's dictionary, xz's and
// zstd's window alike; the default limits read it
TEST(ZipReadLimits_Tests, MaxMemoryReachesTheDecoders) {
    const std::string data = words(size_t(1) << 20, 9);
    for (zip::method m : {zip::method::lzma, zip::method::xz, zip::method::zstd}) {
        SCOPED_TRACE(int(m));
        sgcl::io::buffer b;
        {
            zip::writer w(sgcl::io::writer(b), zip::options{.method = m});
            ASSERT_TRUE(w.add(sgcl::string("a"), view(data)));
            ASSERT_TRUE(w.close());
        }
        auto a = zip::archive::from(b.data());
        ASSERT_TRUE(a);
        ASSERT_EQ(a->entries()[0].method, m);
        auto refused = a->read("a", compress::limits{.max_memory = uint64_t(64) << 10});
        ASSERT_FALSE(refused) << "the decoder under max_memory 64 KiB";
        EXPECT_TRUE(too_large(refused.error())) << refused.error().message();
        auto task = sgcl::async::spawn(a->async_read(a->entries()[0], compress::limits{.max_memory = uint64_t(64) << 10})).wait();
        ASSERT_FALSE(task);
        EXPECT_TRUE(too_large(task.error())) << task.error().message();
        auto read = a->read("a");
        ASSERT_TRUE(read) << read.error().message();
        EXPECT_EQ(read->size(), data.size());
    }
}
