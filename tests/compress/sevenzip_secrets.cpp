//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// No 7z password in managed memory (the rule that secrets never lie there):
// an archive 7-Zip encrypts (7zz, its header too) read through
// sevenzip::options::password, a crypto::secret_text on the test's stack:
// opened, an entry read, every entry walked, the whole extracted, in a task
// too; then the managed pages in use searched (tests/managed_scan.h) for
// the password as given (UTF-8) and as the key derivation takes it
// (UTF-16LE). A control first: the password put in managed memory on
// purpose is found.
#include <tests/compress/common.h>
#include <tests/common/temp_dir.h>
#include <tests/managed_scan.h>
#include <src/compress/sevenzip_state.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

using namespace compress_test;
namespace sevenzip = sgcl::compress::sevenzip;
namespace fs = std::filesystem;
using managed_scan::bytes_t;

namespace {
    const std::string Password = "Tr0ub4dor&3 correct horse battery stapl";   // 40 bytes, found nowhere else

    std::vector<bytes_t> patterns() {
        std::vector<bytes_t> p;
        p.emplace_back(Password.begin(), Password.end());
        bytes_t utf16;
        for (char c : Password) {
            utf16.push_back(uint8_t(c));
            utf16.push_back(0);
        }
        p.push_back(utf16);
        return p;
    }

    // The password where the test holds it: the options' secret, on the stack
    sgcl::crypto::secret_text password() {
        return sgcl::crypto::secret_text(std::string_view(Password));
    }

    fs::path scratch() {
        auto d = sgcl_test::temp_root() / "sgcl_sevenzip_secrets";
        fs::create_directories(d);
        return d;
    }

    void put(const fs::path& p, const std::string& data) {
        std::ofstream(p, std::ios::binary) << data;
    }
}

TEST(SevenZipSecrets_Tests, TheScanFindsWhatIsThere) {
    // a pattern of its own: a freed slot keeps its bytes until it is given
    // out again, so the password itself here would be found by the next test
    const std::string control = "the control's own forty bytes, not used";
    std::vector<bytes_t> p = {bytes_t(control.begin(), control.end())};
    sgcl::string held;
    EXPECT_EQ(managed_scan::found_after(p, [&] { held = sgcl::string(control); }), 1u);
}

TEST(SevenZipSecrets_Tests, NoPasswordInManagedMemory) {
    if (seven_zip().empty()) {
        GTEST_SKIP() << "7zz not found";
    }
    const fs::path dir = scratch();
    fs::remove_all(dir / "tree");
    fs::remove_all(dir / "out");
    fs::remove_all(dir / "out2");
    fs::remove(dir / "secret.7z");
    fs::create_directories(dir / "tree/sub");
    put(dir / "tree/a.txt", std::string(5000, 'a'));
    put(dir / "tree/sub/b.txt", std::string(300, 'b'));
    // 7-Zip's process takes the password: never in this one's managed memory
    ASSERT_EQ(run_in(dir / "tree", seven_zip() + " a -mhe=on '-p" + Password + "' '" + (dir / "secret.7z").string() + "' ."), 0);
    const std::string archive = (dir / "secret.7z").string();
    const std::string out = (dir / "out").string(), out2 = (dir / "out2").string();
    auto p = patterns();
    std::vector<size_t> which;
    const size_t found = managed_scan::found_after(
        p,
        [&] {
            auto a = sevenzip::archive::open(sgcl::string(archive), sevenzip::options{.password = password()});
            ASSERT_TRUE(a) << a.error().message();
            auto d = a->read("a.txt");
            ASSERT_TRUE(d) << d.error().message();
            EXPECT_EQ(d->size(), 5000u);
            for (auto [e, r] : a->walk()) {
                (void)e;
                (void)r;
            }
            auto x = sevenzip::extract(sgcl::string(archive), sgcl::string(out), sevenzip::options{.password = password()});
            ASSERT_TRUE(x) << x.error().message();
            auto t = sgcl::async::spawn(sevenzip::async_extract(sgcl::string(archive), sgcl::string(out2), sevenzip::options{.password = password()}));
            auto y = t.wait();
            ASSERT_TRUE(y) << y.error().message();
        },
        &which);
    std::string names;
    for (size_t i : which) {
        names += i == 0 ? " as given (UTF-8)" : " as hashed (UTF-16LE)";
    }
    EXPECT_EQ(found, 0u) << "the password in managed memory:" << names;
    EXPECT_EQ(fs::file_size(dir / "out/sub/b.txt"), 300u);
    EXPECT_EQ(fs::file_size(dir / "out2/a.txt"), 5000u);
}

// The same when writing (DESIGN 766): the options' password a
// crypto::secret_text, copied with the options; the 7z writer makes its key
// before its managed state and keeps options without the password there,
// zip's writer and archive copy it into plain memory of their own. A 7z
// archive and a zip archive written with the password, in a task too, and
// the zip read back: the password, as given or as UTF-16LE, nowhere in
// managed memory.
TEST(SevenZipSecrets_Tests, NoPasswordInManagedMemoryWhenWriting) {
    namespace zip = sgcl::compress::zip;
    const fs::path dir = scratch();
    fs::remove_all(dir / "wtree");
    fs::remove_all(dir / "wout");
    fs::remove_all(dir / "wout2");
    fs::create_directories(dir / "wtree/sub");
    put(dir / "wtree/a.txt", std::string(5000, 'a'));
    put(dir / "wtree/sub/b.txt", std::string(300, 'b'));
    const std::string tree = (dir / "wtree").string();
    const std::string s7 = (dir / "w.7z").string(), s7t = (dir / "wt.7z").string();
    const std::string z = (dir / "w.zip").string(), zt = (dir / "wt.zip").string();
    const std::string out = (dir / "wout").string(), out2 = (dir / "wout2").string();
    auto p = patterns();
    std::vector<size_t> which;
    const size_t found = managed_scan::found_after(
        p,
        [&] {
            ASSERT_TRUE(sevenzip::create(sgcl::string(tree), sgcl::string(s7), sevenzip::options{.level = 1, .password = password()}));
            auto t7 = sgcl::async::spawn(sevenzip::async_create(sgcl::string(tree), sgcl::string(s7t), sevenzip::options{.level = 1, .password = password()}));
            ASSERT_TRUE(t7.wait());
            ASSERT_TRUE(zip::create(sgcl::string(tree), sgcl::string(z), zip::options{.password = password()}));
            auto tz = sgcl::async::spawn(zip::async_create(sgcl::string(tree), sgcl::string(zt), zip::options{.password = password()}));
            ASSERT_TRUE(tz.wait());
            auto x = zip::extract(sgcl::string(z), sgcl::string(out), zip::options{.password = password()});
            ASSERT_TRUE(x) << x.error().message();
            auto tx = sgcl::async::spawn(zip::async_extract(sgcl::string(zt), sgcl::string(out2), zip::options{.password = password()}));
            auto y = tx.wait();
            ASSERT_TRUE(y) << y.error().message();
            auto a = zip::archive::open(sgcl::string(z), zip::options{.password = password()});
            ASSERT_TRUE(a) << a.error().message();
            auto d = a->read("a.txt");
            ASSERT_TRUE(d) << d.error().message();
            EXPECT_EQ(d->size(), 5000u);
        },
        &which);
    std::string names;
    for (size_t i : which) {
        names += i == 0 ? " as given (UTF-8)" : " as hashed (UTF-16LE)";
    }
    EXPECT_EQ(found, 0u) << "the password in managed memory:" << names;
    EXPECT_EQ(fs::file_size(dir / "wout/sub/b.txt"), 300u);
    EXPECT_EQ(fs::file_size(dir / "wout2/a.txt"), 5000u);
    auto back = sevenzip::extract(sgcl::string(s7t), sgcl::string((dir / "wout3").string()), sevenzip::options{.password = password()});
    ASSERT_TRUE(back) << back.error().message();
    EXPECT_EQ(fs::file_size(dir / "wout3/sub/b.txt"), 300u);
    fs::remove_all(dir / "wout3");
}

// An archive's password let go at close() (RULES 3.17): the UTF-16LE the key
// derivation takes, the keys made from it (the header's, the folders') and
// a decoder left decrypting in a solid folder, of an archive in memory, of
// a file the caller gave and of a path; the archive's copies share them. An
// encrypted entry read after it answers the closed error, as the read of a
// closed file does
TEST(SevenZipSecrets_Tests, AnArchivesSecretsLetGoAtClose) {
    using Access = sevenzip::detail::ArchiveAccess;
    sgcl::io::buffer b;
    {
        sevenzip::writer w(b, sevenzip::options{.level = 1, .password = password()});
        w.add("a.txt", compress_test::bytes(std::string(5000, 'a')));
        w.add("b.txt", compress_test::bytes(std::string(300, 'b')));
        ASSERT_TRUE(w.close());
    }
    const fs::path dir = scratch();
    const std::string path = (dir / "close.7z").string();
    put(dir / "close.7z", std::string(reinterpret_cast<const char*>(b.data().data()), b.data().size()));
    auto file = sgcl::io::open(sgcl::string(path));
    ASSERT_TRUE(file) << file.error().message();
    for (int source : {0, 1, 2}) {
        SCOPED_TRACE(source);
        auto a = source == 0 ? sevenzip::archive::from(b.data(), sevenzip::options{.password = password()})
                 : source == 1 ? sevenzip::archive::open(*file, sevenzip::options{.password = password()})
                               : sevenzip::archive::open(sgcl::string(path), sevenzip::options{.password = password()});
        ASSERT_TRUE(a) << a.error().message();
        const sevenzip::archive copy = *a;
        EXPECT_TRUE(Access::holds_secrets(copy));
        auto d = a->read("a.txt");   // the folder goes on: its decoder kept by the archive
        ASSERT_TRUE(d) << d.error().message();
        EXPECT_EQ(d->size(), 5000u);
        EXPECT_TRUE(Access::holds_secrets(copy));
        ASSERT_TRUE(a->close());
        EXPECT_FALSE(Access::holds_secrets(copy));
        auto after = copy.read("b.txt");
        ASSERT_FALSE(after);
        EXPECT_EQ(after.error().code(), sgcl::compress::errc::io) << after.error().message();
        ASSERT_TRUE(after.error().io_error());
        EXPECT_EQ(after.error().io_error()->code(), sgcl::error_code(sgcl::io::errc::closed));
        auto again = copy.read("a.txt");   // the folder from its start
        ASSERT_FALSE(again);
        ASSERT_TRUE(again.error().io_error());
        EXPECT_EQ(again.error().io_error()->code(), sgcl::error_code(sgcl::io::errc::closed));
        EXPECT_FALSE(Access::holds_secrets(copy));
        ASSERT_TRUE(a->close());
        EXPECT_FALSE(Access::holds_secrets(copy));
    }
    (void)file->close();
    fs::remove(dir / "close.7z");
}

namespace {
    // Bytes that do not compress: the coder's output reaches the flush
    std::string scrambled(size_t n) {
        std::string s(n, '\0');
        uint64_t x = 0x9e3779b97f4a7c15u;
        for (char& c : s) {
            x ^= x << 13;
            x ^= x >> 7;
            x ^= x << 17;
            c = char(x >> 56);
        }
        return s;
    }

    sgcl::span<const std::byte> view_of(const std::string& s) {
        return {reinterpret_cast<const std::byte*>(s.data()), s.size()};
    }
}

// A 7-Zip writer lets go of its key, its encoder (the folder's key and CBC
// state with the coder's tables), its records and its output at its first
// kept error, at the end of the call that kept it, before any close (RULES
// 3.17, 3.13; review D2: on 32736a3ec they stayed until the close or the
// sweep); every later call answers that error. A sink that refuses writes
// (a file opened for reading) fails the first flush; a path that cannot be
// made fails the writer's making; a name that is not UTF-8 fails a create
// after an entry was written
TEST(SevenZipSecrets_Tests, AWriterLetsGoOfItsKeyAndEncoderAtItsFirstError) {
    using Access = sevenzip::detail::WriterAccess;
    const fs::path dir = scratch();
    const fs::path ro = dir / "read-only.7z";
    put(ro, "");
    const std::string data = scrambled(size_t(5) << 20);   // past LZMA2's first chunks and FlushAt (256 KB) of output at level 1
    const sevenzip::options o{.level = 1, .password = password()};
    for (bool task : {false, true}) {
        auto f = sgcl::io::open(sgcl::string(ro.string()));
        ASSERT_TRUE(f);
        sevenzip::writer w(*f, o);
        auto h = Access::held(w);
        EXPECT_TRUE(h.key) << task;
        EXPECT_TRUE(h.encoder) << task;
        EXPECT_FALSE(h.password) << task << ": the state's options keep no password (the key made before it; package 1271)";
        auto made = w.create("a");
        ASSERT_TRUE(made) << task;
        const sgcl::io::writer e = *made;
        sgcl::expected<size_t, sgcl::io::error> r;
        if (task) {
            const sgcl::vector<std::byte> owned = compress_test::bytes(data);
            r = e.async_write(owned.as_slice()).wait();
        } else {
            r = e.write(view_of(data));
        }
        ASSERT_FALSE(r) << task;
        ASSERT_TRUE(w.last_error()) << task;
        h = Access::held(w);
        EXPECT_FALSE(h.key) << task << ": the key let go of at the failed write";
        EXPECT_FALSE(h.encoder) << task;
        EXPECT_EQ(h.records, 0u) << task;
        EXPECT_EQ(h.out_room, 0u) << task;
        EXPECT_FALSE(e.write(view_of(data).first(10))) << task;
        auto c = w.close();
        ASSERT_FALSE(c) << task;
        EXPECT_EQ(c.error(), *w.last_error()) << task;
        (void)f->close();
    }
    {
        sevenzip::writer w(sgcl::string((dir / "no" / "such" / "x.7z").string()), o);
        ASSERT_TRUE(w.last_error());
        auto h = Access::held(w);
        EXPECT_FALSE(h.key) << "the key let go of at the writer's making";
        EXPECT_FALSE(h.encoder);
        EXPECT_FALSE(w.close());
    }
    {
        sgcl::io::buffer out;
        sevenzip::writer w(out, o);
        w.add("a", view_of(data).first(1000));
        ASSERT_FALSE(w.last_error());
        auto h = Access::held(w);
        EXPECT_TRUE(h.key);
        EXPECT_EQ(h.records, 1u);   // the entry's; its folder is still open
        auto e = w.create(sgcl::string(std::string_view("\xff", 1)));   // not UTF-8: the caller's mistake, kept
        ASSERT_FALSE(e);
        ASSERT_TRUE(w.last_error());
        EXPECT_EQ(e.error(), *w.last_error());   // kept by this call: given back by it (DESIGN 1023)
        h = Access::held(w);
        EXPECT_FALSE(h.key);
        EXPECT_FALSE(h.encoder);
        EXPECT_EQ(h.records, 0u);
        EXPECT_FALSE(w.close());
    }
    sgcl::async::scheduler::stop();
}
