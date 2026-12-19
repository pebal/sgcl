//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// zip's archive keeps the limits it is opened with (DESIGN 1023 B3):
// max_memory reaches every reader, read and extract, and reader(e, l) takes
// its own. The test gaps of the 1016 review's O-6 (B4): 7z extract's check
// of a folder's decoders at the limit, and extract's keys after a file write
// that fails mid-entry.
#include <tests/compress/common.h>
#include <tests/common/temp_dir.h>

#include <sgcl/compress/detail/zip_crypt.h>

#include <csignal>
#include <filesystem>
#include <string>

#include <sys/resource.h>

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

    bool too_large(const compress::error& e) {
        return e.code() == errc::too_large || (e.io_error() && e.io_error()->code() == compress::make_error_code(errc::too_large));
    }

    long zip_keys() {
        return compress::detail::zip_keys_live.load();
    }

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

// B3: zip's open limits. The bound of an LZMA entry's decoder found by
// reader(e, l) (one byte under refused, at it read), then the same bound
// through the archive opened with it (reader(e), read(e)), the options'
// max_memory, and extract
TEST(ZipArchiveLimits_Tests, TheOpensLimitsReachTheReadersAtTheLimit) {
    const std::string data = words(size_t(1) << 20, 9);
    sgcl::io::buffer b;
    {
        zip::writer w(sgcl::io::writer(b), zip::options{.method = zip::method::lzma});
        ASSERT_TRUE(w.add(sgcl::string("a.txt"), view(data)));
        ASSERT_TRUE(w.close());
    }
    auto a = zip::archive::from(b.data());
    ASSERT_TRUE(a);
    const zip::entry e = a->entries()[0];
    auto reads = [&](const sgcl::expected<sgcl::io::reader, compress::error>& r) {
        EXPECT_TRUE(r);
        std::byte kb[1024];
        return bool(r->read(kb));
    };
    // the bound: the least max_memory under which the first read works
    uint64_t lo = 1, hi = uint64_t(1) << 30;
    while (lo < hi) {
        uint64_t mid = lo + (hi - lo) / 2;
        if (reads(a->reader(e, compress::limits{.max_memory = mid}))) {
            hi = mid;
        } else {
            lo = mid + 1;
        }
    }
    const uint64_t need = lo;
    // From the format (APPNOTE 5.8.8, the LZMA SDK's lzma.txt): the
    // dictionary and the literal coder's 0x300 << (lc + lp) probabilities
    // of 2 bytes the properties give, beside the decoder's own state
    const auto* p = reinterpret_cast<const uint8_t*>(b.data().data()) + 30 + e.name.size() + 9 + 4;
    const unsigned props = p[0], lc = props % 9, lp = props / 9 % 5;
    const uint64_t dictionary = uint64_t(p[1]) | uint64_t(p[2]) << 8 | uint64_t(p[3]) << 16 | uint64_t(p[4]) << 24;
    EXPECT_EQ(need, std::max<uint64_t>(dictionary, 4096) + (uint64_t(0x300) << (lc + lp)) * 2 + sizeof(compress::detail::LzmaDecoder));
    EXPECT_FALSE(reads(a->reader(e, compress::limits{.max_memory = need - 1})));

    for (uint64_t m : {need - 1, need}) {
        SCOPED_TRACE(m);
        const bool ok = m == need;
        auto opened = zip::archive::from(b.data(), compress::limits{.max_memory = m});
        ASSERT_TRUE(opened);
        EXPECT_EQ(reads(opened->reader(e)), ok) << "reader(e): the archive's limits";
        auto whole = opened->read(e);
        EXPECT_EQ(bool(whole), ok);
        if (!ok) {
            EXPECT_TRUE(too_large(whole.error())) << whole.error().message();
        }
        auto task = sgcl::async::spawn(opened->async_read(e)).wait();
        EXPECT_EQ(bool(task), ok);
        zip::options o;
        o.max_memory = m;
        auto by_options = zip::archive::from(b.data(), o);
        ASSERT_TRUE(by_options);
        EXPECT_EQ(bool(by_options->read("a.txt")), ok) << "options::max_memory";
        EXPECT_TRUE(reads(opened->reader(e, compress::limits{})) ) << "a call's own limits over the archive's";
    }

    const fs::path dir = sgcl_test::scratch_dir("sgcl_zip_open_limits");
    {
        std::FILE* f = std::fopen((dir / "l.zip").c_str(), "wb");
        ASSERT_TRUE(f);
        std::fwrite(b.data().data(), 1, b.size(), f);
        std::fclose(f);
    }
    for (uint64_t m : {need - 1, need}) {
        zip::options o;
        o.max_memory = m;
        const std::string out = (dir / ("out" + std::to_string(m))).string();
        auto x = zip::extract((dir / "l.zip").string(), out, o);
        EXPECT_EQ(bool(x), m == need) << "extract with options::max_memory " << m;
        auto opened = zip::archive::open(sgcl::string((dir / "l.zip").string()), compress::limits{.max_memory = m});
        ASSERT_TRUE(opened);
        EXPECT_EQ(bool(opened->read("a.txt")), m == need) << "open(path, limits)";
        ASSERT_TRUE(opened->close());
    }
    fs::remove_all(dir);
}

// B4: 7z extract's check of every folder's decoders (decoders_past) at the
// limit: the bound the folder's decoder itself holds (found by read(e, l))
// extracts; one byte under is refused before anything is written
TEST(SevenZipArchiveLimits_Tests, ExtractsDecoderCheckAtTheLimit) {
    const fs::path dir = sgcl_test::scratch_dir("sgcl_7z_limit_edge");
    const std::string data = words(size_t(3) << 19, 4);
    const std::string path = (dir / "big.7z").string();
    {
        sevenzip::writer w{sgcl::string(path)};
        ASSERT_TRUE(w.add("big.txt", view(data)));
        ASSERT_TRUE(w.close());
    }
    auto a = sevenzip::archive::open(sgcl::string(path));
    ASSERT_TRUE(a);
    const sevenzip::entry e = a->entries()[0];
    uint64_t lo = 1, hi = uint64_t(1) << 30;
    while (lo < hi) {
        uint64_t mid = lo + (hi - lo) / 2;
        auto r = a->reader(e, compress::limits{.max_memory = mid});
        std::byte kb[16];
        if (r && r->read(kb)) {
            hi = mid;
        } else {
            lo = mid + 1;
        }
    }
    const uint64_t need = lo;
    ASSERT_TRUE(a->close());
    for (uint64_t m : {need - 1, need}) {
        SCOPED_TRACE(m);
        sevenzip::options o;
        o.limit.max_memory = m;
        const fs::path out = dir / ("out" + std::to_string(m));
        auto x = sevenzip::extract(sgcl::string(path), sgcl::string(out.string()), o);
        if (m == need) {
            ASSERT_TRUE(x) << x.error().message();
            EXPECT_EQ(fs::file_size(out / "big.txt"), data.size());
        } else {
            ASSERT_FALSE(x);
            EXPECT_EQ(x.error().code(), errc::too_large) << x.error().message();
            EXPECT_FALSE(fs::exists(out / "big.txt")) << "nothing written";
        }
    }
    fs::remove_all(dir);
}

// B4: zip extract whose file write fails mid-entry (a file size limit of
// 64 KiB, its signal ignored, so the write fails with EFBIG): the extract
// fails and the entry's keys are gone
TEST(ZipReaderKeys_Tests, ExtractLetsTheKeysGoAfterAWriteThatFails) {
    const fs::path dir = sgcl_test::scratch_dir("sgcl_zip_write_fails");
    sgcl::io::buffer many = aes_zip(words(300000, 3), 3);
    {
        std::FILE* f = std::fopen((dir / "e.zip").c_str(), "wb");
        ASSERT_TRUE(f);
        std::fwrite(many.data().data(), 1, many.size(), f);
        std::fclose(f);
    }
    sgcl::collector::stepper parked(true);
    parked.advance_to(sgcl::collector::stepper::phase::start);
    const long keys = zip_keys();
    rlimit old{};
    ASSERT_EQ(getrlimit(RLIMIT_FSIZE, &old), 0);
    auto old_handler = std::signal(SIGXFSZ, SIG_IGN);
    rlimit small = old;
    small.rlim_cur = 64 << 10;
    ASSERT_EQ(setrlimit(RLIMIT_FSIZE, &small), 0);
    auto x = zip::extract((dir / "e.zip").string(), (dir / "out").string(), zip::options{.password = "pw"});
    setrlimit(RLIMIT_FSIZE, &old);
    std::signal(SIGXFSZ, old_handler);
    ASSERT_FALSE(x) << "the write past 64 KiB failed";
    EXPECT_TRUE(fs::exists(dir / "out" / "f0")) << "the entry's file begun";
    EXPECT_EQ(zip_keys(), keys) << "no key set left after the failed write";
    parked.finish_cycle();
    parked.finish_cycle();
    fs::remove_all(dir);
}
