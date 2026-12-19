//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// An archive's close() reaches every reader still alive (DESIGN 1023 B1, B2).
//
// B1. A 7z walk stepped past a partly read entry of an encrypted solid
// folder after close(): on a7ea9f0b1 the step kept the walk's decoder and
// skipped the rest of the entry with the key made before the close (one
// CBC state alive after the step, cbc_live +1); now the decoder goes at the
// step's start and the next entry's is made from the cleared keys.
//
// B2. A reader the program dropped mid-entry: on a7ea9f0b1 its keys lived
// until the collector freed it (zip_keys_live +1, cbc_live +1 after the
// close); now close() lets them go at once, the collector parked. A reader
// on another thread reading while close() runs ends each read with its
// data or io::errc::closed.
//
// The registry close() reaches the readers by (review round 1, D4) keeps the
// readers made since the last collection, never those of the archive's
// whole life: the same bound at 1000 and 4000 reads.

#include <tests/compress/common.h>
#include <tests/common/temp_dir.h>

#include <sgcl/compress/detail/sevenzip_aes.h>
#include <sgcl/compress/detail/zip_crypt.h>
#include <sgcl/core/thread.h>
#include <src/compress/zip_state.h>

#include <atomic>
#include <filesystem>
#include <string>
#include <vector>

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

    bool closed(const sgcl::io::error& e) {
        return e.code() == sgcl::error_code(sgcl::io::errc::closed);
    }

    long cbc_live() {
        return compress::detail::sevenzip_aes::cbc_live.load();
    }

    long zip_keys() {
        return compress::detail::zip_keys_live.load();
    }

    // A tool of the system run in a directory with a time cap (RULES §7:
    // every query to an oracle has one; tests/common/capped_run.h): its
    // status, a run the cap ended failing the test as a dropped query
    int run_capped_in(const fs::path& dir, const std::string& command, unsigned seconds = 60) {
        const capped_run r = run_capped(command, seconds, {.dir = dir});
        if (r.capped) {
            ADD_FAILURE() << "a dropped query, past its cap of " << seconds << " s: " << command;
        }
        return r.status;
    }

    // n AES-256 entries of the text, the password "pw"
    sgcl::io::buffer aes_zip(const std::string& data, int n = 1) {
        sgcl::io::buffer b;
        zip::writer w(sgcl::io::writer(b), zip::options{.password = "pw"});
        for (int i = 0; i < n; ++i) {
            EXPECT_TRUE(w.add(sgcl::string("f" + std::to_string(i)), view(data)));
        }
        EXPECT_TRUE(w.close());
        return b;
    }

    // An encrypted solid 7z of three entries of the size, one folder
    sgcl::io::buffer encrypted_7z(size_t size) {
        sgcl::io::buffer b;
        sevenzip::writer w(b, sevenzip::options{.level = 1, .password = "pw"});
        w.add("a", view(words(size, 1)));
        w.add("b", view(words(size, 2)));
        w.add("c", view(words(size, 3)));
        EXPECT_TRUE(w.close());
        return b;
    }
}

// B1: the step to entry 1 after the close holds no key; the reader of
// entry 1 answers closed
TEST(SevenZipWalkKeys_Tests, AStepAfterTheCloseUsesNoKey) {
    sgcl::io::buffer b = encrypted_7z(300000);
    sgcl::collector::stepper parked(true);
    parked.advance_to(sgcl::collector::stepper::phase::start);
    {
        auto a = sevenzip::archive::from(b.data(), sevenzip::options{.password = "pw"});
        ASSERT_TRUE(a);
        const long base = cbc_live();
        auto g = a->walk();
        auto it = g.begin();
        ASSERT_NE(it, g.end());
        std::byte kb[1024];
        auto first = (*it).second.read(kb);
        ASSERT_TRUE(first);
        EXPECT_EQ(cbc_live(), base + 1) << "the walk's decoder decrypts entry 0";
        ASSERT_TRUE(a->close());
        ++it;
        ASSERT_NE(it, g.end());
        EXPECT_EQ((*it).first.name, "b");
        EXPECT_EQ(cbc_live(), base) << "the step after the close made no use of the key made before it (a7ea9f0b1: base + 1)";
        auto after = (*it).second.read(kb);
        ASSERT_FALSE(after);
        EXPECT_TRUE(closed(after.error())) << std::string_view(after.error().message());
    }
    parked.finish_cycle();
    parked.finish_cycle();
}

// B2: a zip reader of an AES entry dropped after 1 KB: its keys go at the
// archive's close, no collection
TEST(ArchiveCloseKeys_Tests, ADroppedZipReadersAesKeysGoAtTheClose) {
    const std::string data = words(200000);
    sgcl::io::buffer b = aes_zip(data, 2);
    sgcl::collector::stepper parked(true);
    parked.advance_to(sgcl::collector::stepper::phase::start);
    const long keys = zip_keys();
    {
        auto a = zip::archive::from(b.data(), zip::options{.password = "pw"});
        ASSERT_TRUE(a);
        {
            auto r = a->reader("f0");
            ASSERT_TRUE(r);
            std::byte kb[1024];
            ASSERT_TRUE(r->read(kb));
        }
        {
            auto r = a->reader(a->entries()[1]);
            ASSERT_TRUE(r);
            sgcl::vector<std::byte> kb(1024);
            ASSERT_TRUE(sgcl::async::spawn(r->async_read(kb.as_slice())).wait());   // a task's read
        }
        EXPECT_EQ(zip_keys(), keys + 2) << "two readers dropped mid-entry, not collected";
        ASSERT_TRUE(a->close());
        EXPECT_EQ(zip_keys(), keys) << "close() let them go (a7ea9f0b1: keys + 2 until the sweep)";
    }
    parked.finish_cycle();
    parked.finish_cycle();
}

// B2: the same of ZipCrypto (Info-ZIP's zip -P, under a time cap)
TEST(ArchiveCloseKeys_Tests, ADroppedZipReadersZipCryptoKeysGoAtTheClose) {
    if (!tool_available("zip -v")) {
        GTEST_SKIP() << "no zip";
    }
    const fs::path dir = sgcl_test::scratch_dir("sgcl_zip_close_keys");
    const std::string data = words(200000, 5);
    {
        std::FILE* f = std::fopen((dir / "a.txt").c_str(), "wb");
        ASSERT_TRUE(f);
        std::fwrite(data.data(), 1, data.size(), f);
        std::fclose(f);
    }
    ASSERT_EQ(run_capped_in(dir, "zip -q -P secret c.zip a.txt"), 0);
    auto bytes = sgcl::io::read_file(sgcl::string((dir / "c.zip").string()));
    ASSERT_TRUE(bytes);
    sgcl::collector::stepper parked(true);
    parked.advance_to(sgcl::collector::stepper::phase::start);
    const long keys = zip_keys();
    {
        auto a = zip::archive::from(bytes->as_slice(), zip::options{.password = "secret"});
        ASSERT_TRUE(a);
        ASSERT_EQ(a->entries()[0].encryption, zip::encryption::zip_crypto);
        {
            auto r = a->reader("a.txt");
            ASSERT_TRUE(r);
            std::byte kb[1024];
            ASSERT_TRUE(r->read(kb));
        }
        EXPECT_EQ(zip_keys(), keys + 1);
        ASSERT_TRUE(a->close());
        EXPECT_EQ(zip_keys(), keys) << "a7ea9f0b1: keys + 1 until the sweep";
    }
    parked.finish_cycle();
    parked.finish_cycle();
    fs::remove_all(dir);
}

// B2: a 7z reader and a walk of an encrypted folder dropped mid-entry:
// their decoders' keys go at the close
TEST(ArchiveCloseKeys_Tests, ADropped7zReaderAndWalkLetGoAtTheClose) {
    sgcl::io::buffer b = encrypted_7z(300000);
    sgcl::collector::stepper parked(true);
    parked.advance_to(sgcl::collector::stepper::phase::start);
    {
        auto a = sevenzip::archive::from(b.data(), sevenzip::options{.password = "pw"});
        ASSERT_TRUE(a);
        const long base = cbc_live();
        {
            auto r = a->reader("b");
            ASSERT_TRUE(r);
            std::byte kb[1024];
            ASSERT_TRUE(r->read(kb));
        }
        {
            auto g = a->walk();
            auto it = g.begin();
            std::byte kb[1024];
            ASSERT_TRUE((*it).second.read(kb));
        }
        EXPECT_EQ(cbc_live(), base + 2) << "a reader and a walk dropped mid-entry, not collected";
        ASSERT_TRUE(a->close());
        EXPECT_EQ(cbc_live(), base) << "close() dropped both decoders (a7ea9f0b1: base + 2 until the sweep)";
    }
    parked.finish_cycle();
    parked.finish_cycle();
}

namespace {
    // A reader on a thread reading 1 KB at a time while the main thread
    // closes the archive: each read gives data, or io::errc::closed and
    // every read after it the same; the count of bytes and of each answer
    // sent back as plain data (pitfall 11)
    struct ThreadReads {
        size_t bytes = 0;
        int ok = 0;
        int closed_reads = 0;
        int other = 0;
        bool ok_after_closed = false;
    };

    void read_on_a_thread(sgcl::io::reader r, std::atomic<int>& started, ThreadReads& out) {
        std::byte kb[1024];
        for (int i = 0; i < 100000; ++i) {
            auto n = r.read(kb);
            if (n) {
                if (*n == 0) {
                    break;
                }
                out.bytes += *n;
                ++out.ok;
                if (out.closed_reads) {
                    out.ok_after_closed = true;
                }
                if (out.ok == 4) {
                    started.store(1);
                }
            } else if (closed(n.error())) {
                started.store(1);
                if (++out.closed_reads == 3) {
                    break;
                }
            } else {
                ++out.other;
                break;
            }
        }
        started.store(1);
    }
}

TEST(ArchiveCloseKeys_Tests, AReadOnAThreadWhileTheArchiveCloses) {
    const std::string data = words(size_t(8) << 20, 11);
    sgcl::io::buffer zb = aes_zip(data);
    sgcl::io::buffer sb;
    {
        sevenzip::writer w(sb, sevenzip::options{.level = 1, .password = "pw"});
        w.add("a", view(data));
        ASSERT_TRUE(w.close());
    }
    for (int kind = 0; kind < 2; ++kind) {
        SCOPED_TRACE(kind == 0 ? "zip" : "7z");
        const long keys = zip_keys(), cbc = cbc_live();
        std::atomic<int> started{0};
        ThreadReads got;
        if (kind == 0) {
            auto a = zip::archive::from(zb.data(), zip::options{.password = "pw"});
            ASSERT_TRUE(a);
            auto r = a->reader("f0");
            ASSERT_TRUE(r);
            sgcl::thread t(read_on_a_thread, *r, std::ref(started), std::ref(got));
            while (!started.load()) {
                std::this_thread::yield();
            }
            ASSERT_TRUE(a->close());
            t.join();
        } else {
            auto a = sevenzip::archive::from(sb.data(), sevenzip::options{.password = "pw"});
            ASSERT_TRUE(a);
            auto r = a->reader("a");
            ASSERT_TRUE(r);
            sgcl::thread t(read_on_a_thread, *r, std::ref(started), std::ref(got));
            while (!started.load()) {
                std::this_thread::yield();
            }
            ASSERT_TRUE(a->close());
            t.join();
        }
        EXPECT_EQ(got.other, 0) << "every read gave its data or closed";
        EXPECT_FALSE(got.ok_after_closed) << "no data after a read answered closed";
        EXPECT_GT(got.ok, 0);
        // the close ended the reading, or the reading ended first (the
        // thread may be that fast: no scheduling outcome is asserted)
        EXPECT_TRUE(got.closed_reads == 3 || got.bytes == data.size()) << got.closed_reads << " " << got.bytes;
        EXPECT_EQ(zip_keys(), keys);
        EXPECT_EQ(cbc_live(), cbc);
    }
}


namespace {
    // One read of an entry in a frame of its own: archive::read makes a
    // reader and drops it, so at most one reader is alive at a time
    SGCL_NOINLINE void read_once(const zip::archive& a, const zip::entry& e) {
        auto d = a.read(e);
        EXPECT_TRUE(d);
    }

    // The registry's largest size over n reads of the archive's encrypted
    // entries in turn, the collector parked: a full cycle after every
    // `every` reads (none for 0)
    size_t largest_registry(sgcl::collector::stepper& parked, size_t n, size_t every) {
        using Access = compress::zip::detail::ArchiveAccess;
        sgcl::io::buffer b;
        {
            zip::writer w(sgcl::io::writer(b), zip::options{.password = "pw", .encryption = zip::encryption::aes128});
            for (int i = 0; i < 16; ++i) {
                EXPECT_TRUE(w.add(sgcl::string("f" + std::to_string(i)), view("entry " + std::to_string(i))));
            }
            EXPECT_TRUE(w.close());
        }
        auto a = zip::archive::from(b.data(), zip::options{.password = "pw"});
        EXPECT_TRUE(a);
        if (!a) {
            return 0;
        }
        const auto entries = a->entries();
        size_t largest = 0;
        for (size_t i = 0; i < n; ++i) {
            read_once(*a, entries[i % entries.size()]);
            largest = std::max(largest, Access::readers(*a));
            if (every != 0 && (i + 1) % every == 0) {
                sgcl::collector::clear_stack();
                parked.finish_cycle();
            }
        }
        EXPECT_TRUE(a->close());
        return largest;
    }
}

// D4 of the review, round 1: the registry of the readers that made keys
// (src/compress/detail/key_holders.h) keeps every reader made since the
// last collection, an entry expiring only when the collector frees its
// reader, and holds at most about twice the readers made and not yet
// collected at one time, whatever the reads of the archive's life: 1000
// and 4000 reads of encrypted entries, at most one reader alive, a full
// cycle after every 128, stay under the same bound, twice the 128 and some
// (largest 254 and 254, printed by this test); with no cycle the registry
// keeps all 1000 (its prunes free nothing), the figure the bound is about.
// A counter, not time
TEST(ArchiveCloseKeys_Tests, TheRegistryHoldsTheReadersOfOneCollection) {
    constexpr size_t Every = 128;
    sgcl::collector::stepper parked(true);
    parked.advance_to(sgcl::collector::stepper::phase::start);
    const size_t n = largest_registry(parked, 1000, Every);
    const size_t four_n = largest_registry(parked, 4000, Every);
    const size_t uncollected = largest_registry(parked, 1000, 0);
    std::printf("registry largest: %zu at 1000 reads, %zu at 4000, %zu at 1000 with no collection\n", n, four_n, uncollected);
    EXPECT_LE(n, 2 * (Every + 16));
    EXPECT_LE(four_n, 2 * (Every + 16)) << "linear in the reads of the archive's life";
    EXPECT_EQ(uncollected, 1000u) << "between collections every reader made is kept";
    parked.finish_cycle();
    parked.finish_cycle();
}
