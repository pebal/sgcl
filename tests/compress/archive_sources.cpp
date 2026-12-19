//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// zip::archive and sevenzip::archive opened from any random source (DESIGN
// 732 point 2, 734, 786 Q9, 790): open(const io::random_source&) and
// async_open(io::random_source) in place of the io::file forms — an io::file
// converts (its state bound), so the calls with a file are the ones they
// were; a program's class that reads at positions and seeks, made with
// make_tracked, opens the same archives with the same entries and data as
// from(bytes); an empty value is refused with std::invalid_argument at the
// call, an async form before its task; a source that fails half way gives
// the archive's error and nothing more is read of it; an exception the
// source's class throws reaches the caller of the open or the read, the
// same exception, and the archive goes on serving its other entries; the
// archive holds its source as long as it lives, past a collection with
// nothing else holding it, and a cycle through it (the program's source
// holding what holds the archive) is collected (DoD 10). An exception kept
// for the rethrow lies in the reader's managed state as the library keeps one
// there (detail::StoredException): a source's bad_expected_access whose error
// reaches back to what holds the reader is collected with it. A source whose
// size claims more than it holds sets aside no more than arrived: 7z's header
// and zip's entry data grow by doubling from 64 KB with the bytes read
// (review 2026-10-29 D1, D2).
#include <tests/compress/common.h>
#include <tests/common/memory_meter.h>
#include <tests/common/temp_dir.h>

#include <atomic>
#include <cstring>
#include <stdexcept>
#include <string>

using namespace compress_test;

namespace {
    using sgcl::byte;
    using sgcl::slice;
    using sgcl::vector;
    namespace zip = compress::zip;
    namespace sevenzip = compress::sevenzip;

    // A source of the program's: bytes in memory, read at any offset. It
    // counts its reads, and a read that covers the byte at fail_at fails
    // (or throws, with throws), every read with fail_all; reads_after
    // counts the reads asked of it after the first failure
    struct MemorySource {
        using families = sgcl::families<io::family::reader_at, io::family::seeker>;

        std::string bytes;
        uint64_t fail_at = UINT64_MAX;
        bool fail_all = false;
        bool throws = false;
        bool over = false;              // a read that fills its room answers one byte more
        mutable size_t overs = 0;       // the reads so answered
        mutable uint64_t pos = 0;
        mutable size_t reads = 0;
        mutable size_t failures = 0;
        mutable size_t reads_after = 0;

        sgcl::expected<size_t, io::error> read_at(span<byte> out, uint64_t offset) const {
            ++reads;
            if (failures) {
                ++reads_after;
            }
            if (fail_all || (offset <= fail_at && fail_at < offset + out.size() && fail_at < bytes.size())) {
                ++failures;
                if (throws) {
                    throw std::runtime_error("the program's source broke at " + std::to_string(offset));
                }
                return sgcl::unexpected(io::error(std::make_error_code(std::errc::io_error), "read_at", "memory"));
            }
            if (offset >= bytes.size()) {
                return size_t(0);
            }
            size_t n = std::min<size_t>(out.size(), bytes.size() - size_t(offset));
            std::memcpy(out.data(), bytes.data() + offset, n);
            if (over && n == out.size()) {
                ++overs;
                return n + 1;
            }
            return n;
        }

        sgcl::expected<uint64_t, io::error> seek(int64_t offset, io::seek_from from) const {
            int64_t base = from == io::seek_from::begin ? 0 : from == io::seek_from::current ? int64_t(pos) : int64_t(bytes.size());
            pos = uint64_t(base + offset);
            return pos;
        }

        sgcl::expected<uint64_t, io::error> stream_size() const {
            return bytes.size();
        }
    };

    // Text that compresses next to text that does not, for entries whose
    // data crosses several reads of the source
    std::string entry_text(size_t n, uint32_t seed) {
        std::string s(n, '\0');
        uint32_t x = seed;
        for (size_t i = 0; i < n; ++i) {
            x = x * 1103515245u + 12345u;
            s[i] = (i / 4096) % 2 ? char(x >> 24) : "words of an entry "[i % 18];
        }
        return s;
    }

    const std::string A = entry_text(200000, 1);
    const std::string B = "the second entry, short";

    std::string zip_file() {
        io::buffer out;
        zip::writer w{io::writer(out)};
        EXPECT_TRUE(w.add("a.txt", bytes(A)));
        EXPECT_TRUE(w.add("b.txt", bytes(B)));
        EXPECT_TRUE(w.close());
        auto d = out.data();
        return std::string(reinterpret_cast<const char*>(d.data()), d.size());
    }

    std::string sevenzip_file() {
        io::buffer out;
        sevenzip::writer w(out, sevenzip::options{.solid = false});
        w.add("a.txt", bytes(A), {});
        w.add("b.txt", bytes(B), {});
        EXPECT_TRUE(w.close());
        auto d = out.data();
        return std::string(reinterpret_cast<const char*>(d.data()), d.size());
    }

    // The entries' names and data as from(bytes) gives them and as the
    // archive does
    template<class Archive>
    std::string listing(const Archive& a) {
        std::string s;
        for (auto& e : a.entries()) {
            s += std::string(e.name.as_string_view()) + "=";
            auto d = a.read(e.name);
            s += d ? std::to_string(d->size()) + ":" + std::to_string(std::hash<std::string>()(text(*d))) : "error";
            s += ";";
        }
        return s;
    }

    tracked_ptr<MemorySource> source_of(const std::string& file) {
        tracked_ptr<MemorySource> s = make_tracked<MemorySource>();
        s->bytes = file;
        return s;
    }

    std::string write_file(const sgcl_test::TempDir& dir, const char* name, const std::string& data) {
        std::string path = (dir.path() / name).string();
        auto f = io::create(sgcl::string(path));
        EXPECT_TRUE(f);
        EXPECT_TRUE(f->write(bytes(data)));
        EXPECT_TRUE(f->close());
        return path;
    }

    // Every way to open the same archive: the entries and their data as
    // from(bytes) gives them
    template<class Archive>
    void opens_from_every_source(const std::string& file, const char* name) {
        SCOPED_TRACE(name);
        sgcl_test::TempDir dir("sources");
        auto from = Archive::from(bytes(file));
        ASSERT_TRUE(from);
        const std::string want = listing(*from);
        EXPECT_NE(want.find("a.txt=200000:"), std::string::npos);

        std::string path = write_file(dir, name, file);
        auto f = io::open(sgcl::string(path));
        ASSERT_TRUE(f);
        {
            auto a = Archive::open(*f);   // an io::file, as before
            ASSERT_TRUE(a);
            EXPECT_EQ(listing(*a), want);
        }
        {
            auto a = Archive::open(io::random_source(*f));
            ASSERT_TRUE(a);
            EXPECT_EQ(listing(*a), want);
        }
        {
            auto src = source_of(file);
            auto a = Archive::open(io::random_source(src));
            ASSERT_TRUE(a);
            EXPECT_EQ(listing(*a), want);
            EXPECT_GT(src->reads, 0u);
        }
        // the task's forms: a file, a random source of a file, the program's
        bool ok = sgcl::async::spawn([](io::file f, std::string want, std::string file) -> sgcl::async::task<bool> {
            auto a1 = co_await Archive::async_open(f);
            auto a2 = co_await Archive::async_open(io::random_source(f));
            auto a3 = co_await Archive::async_open(io::random_source(source_of(file)));
            if (!a1 || !a2 || !a3) {
                co_return false;
            }
            auto r = co_await a3->async_read(*a3->find("a.txt"));
            co_return listing(*a1) == want && listing(*a2) == want && listing(*a3) == want && r && text(*r) == A;
        }(*f, want, file)).wait();
        EXPECT_TRUE(ok);
        sgcl::async::scheduler::stop();
        EXPECT_TRUE(f->close());
    }

    // An empty value: std::invalid_argument at the call, naming the
    // archive's type; an async form before any task is made
    template<class F>
    std::string refusal(F f) {
        try {
            (void)f();
        } catch (const std::invalid_argument& e) {
            return e.what();
        } catch (...) {
            return "another exception";
        }
        return "nothing thrown";
    }

    // The source fails at a read half way through an entry's data: the
    // archive's read gives the error, the archive's other entry is read as
    // before, and after the failure nothing more is asked of the source by
    // the failed read
    template<class Archive>
    void a_failing_source(const std::string& file) {
        auto src = source_of(file);
        auto a = Archive::open(io::random_source(src));
        ASSERT_TRUE(a);
        auto e = a->find("a.txt");
        ASSERT_TRUE(e);
        src->fail_at = file.size() / 2;   // inside a.txt's data, which is most of the file
        src->reads = 0;
        auto r = a->read(*e);
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code(), compress::errc::io);
        EXPECT_EQ(src->failures, 1u);
        EXPECT_EQ(src->reads_after, 0u);   // nothing asked of the source past its failure
        EXPECT_GT(src->reads, 0u);
        // through the entry's reader: the same, the reader's error kept
        auto rd = a->reader(*e);
        ASSERT_TRUE(rd);
        auto all = io::read_all(*rd);
        EXPECT_FALSE(all);
        src->fail_at = UINT64_MAX;
        auto b = a->read("b.txt");
        ASSERT_TRUE(b);
        EXPECT_EQ(text(*b), B);
        // a source that fails every read: the open's error at its first
        auto broken = source_of(file);
        broken->fail_all = true;
        auto none = Archive::open(io::random_source(broken));
        ASSERT_FALSE(none);
        EXPECT_EQ(none.error().code(), compress::errc::io);
        EXPECT_EQ(broken->reads_after, 0u);
    }

    // The source's class throws half way through an entry's data: the
    // exception reaches the caller of read(name), of read(entry), of the
    // entry reader's read, of the async read and of a 7z walk's reader, the
    // same type with the same message; the archive serves its other entry
    // after it
    template<class Archive>
    void a_throwing_source(const std::string& file) {
        auto src = source_of(file);
        auto a = Archive::open(io::random_source(src));
        ASSERT_TRUE(a);
        src->fail_at = file.size() / 2;
        src->throws = true;
        auto message = [&](auto f) -> std::string {
            try {
                (void)f();
            } catch (const std::runtime_error& e) {
                return e.what();
            } catch (...) {
                return "another exception";
            }
            return "nothing thrown";
        };
        const std::string want = "the program's source broke at ";
        EXPECT_EQ(message([&] { return a->read("a.txt"); }).rfind(want, 0), 0u);
        EXPECT_EQ(message([&] { return a->read(*a->find("a.txt")); }).rfind(want, 0), 0u);
        EXPECT_EQ(message([&] {
            auto r = a->reader("a.txt");
            return io::read_all(*r);
        }).rfind(want, 0), 0u);
        EXPECT_EQ(message([&] {
            return sgcl::async::spawn([](Archive a) -> sgcl::async::task<sgcl::expected<vector<byte>, compress::error>> {
                co_return co_await a.async_read(*a.find("a.txt"));
            }(*a)).wait();
        }).rfind(want, 0), 0u);
        sgcl::async::scheduler::stop();
        if constexpr (requires { a->walk(); }) {
            // 7z's walk: the reader that meets the failure of the walk's decoder
            EXPECT_EQ(message([&] {
                size_t n = 0;
                for (auto& [e, r] : a->walk()) {
                    auto all = io::read_all(r);
                    n += all ? all->size() : 0;
                }
                return n;
            }).rfind(want, 0), 0u);
        }
        // the archive goes on: the other entry, and the first once the source mends
        auto b = a->read("b.txt");
        ASSERT_TRUE(b);
        EXPECT_EQ(text(*b), B);
        src->fail_at = UINT64_MAX;
        auto again = a->read("a.txt");
        ASSERT_TRUE(again);
        EXPECT_EQ(text(*again), A);
        // the open: a source that throws at its first read
        auto broken = source_of(file);
        broken->fail_all = true;
        broken->throws = true;
        EXPECT_EQ(message([&] { return Archive::open(io::random_source(broken)); }).rfind(want, 0), 0u);
        EXPECT_EQ(message([&] {
            return sgcl::async::spawn([](tracked_ptr<MemorySource> s) -> sgcl::async::task<sgcl::expected<Archive, compress::error>> {
                co_return co_await Archive::async_open(io::random_source(s));
            }(broken)).wait();
        }).rfind(want, 0), 0u);
        sgcl::async::scheduler::stop();
    }

    // The managed object of a cycle: the program's source holds it, it holds
    // the archive, which holds the source
    template<class Archive>
    struct Holder {
        sgcl::optional<Archive> archive;
    };

    template<class Archive>
    struct BackSource : MemorySource {
        using families = sgcl::families<io::family::reader_at, io::family::seeker>;
        tracked_ptr<Holder<Archive>> back;
    };

    // The counts of the two cases below. The stack is scanned
    // conservatively, and a count clears only the stack below its caller:
    // the frames above it stand as they are. In a build without
    // optimization a frame has a slot for every temporary and for every
    // local of the collector's inlined calls (force_collect's arguments,
    // get_live_object_count's count, gtest's result), written only when its
    // expression runs; until then the slot holds what earlier frames at
    // that depth left there — the test body's zip_file() and
    // sevenzip_file(), the case before. Such a word kept an earlier call's
    // managed buffer alive through the count before (in the assertion
    // build: a byte buffer of a 256 KB slot, or an object of 48 bytes, held
    // by nothing but one word of the case's own frame, get_path_to_root),
    // a later expression of the case wrote over the slot before the count
    // after, and the count after came out one below the count before;
    // nothing of an archive's state, its source or the program's holder was
    // among them (an optimized build keeps those locals in registers). So each case runs in a
    // frame made on a stack cleared below a caller of its own, and its count
    // before in frames made on a stack cleared below the case's frame: the
    // two counts see the same objects of the test's own frames, none.
    template<class F>
    SGCL_NOINLINE void on_cleared_stack(F&& f) {
        collector::clear_stack();
        f();
    }

    template<class Archive>
    SGCL_NOINLINE void held_and_collected_case(const std::string& file) {
        // kept: only the value in the archive's state holds the source
        sgcl::optional<Archive> kept;
        off_frame([&] {
            auto a = Archive::open(io::random_source(source_of(file)));
            ASSERT_TRUE(a);
            kept = *a;
        });
        collector::force_collect(true);
        off_frame([&] {
            auto b = kept->read("b.txt");
            ASSERT_TRUE(b);
            EXPECT_EQ(text(*b), B);
            auto a = kept->read("a.txt");
            ASSERT_TRUE(a);
            EXPECT_EQ(a->size(), A.size());
        });
        size_t before = 0;
        collector::clear_stack();
        off_frame([&] {
            kept = sgcl::nullopt;
            collector::force_collect(true);
            before = collector::get_live_object_count();
        });
        // the cycle: nothing of either is alive after a collection
        off_frame([&] {
            tracked_ptr<Holder<Archive>> holder = make_tracked<Holder<Archive>>();
            tracked_ptr<BackSource<Archive>> src = make_tracked<BackSource<Archive>>();
            src->bytes = file;
            src->back = holder;
            auto a = Archive::open(io::random_source(src));
            ASSERT_TRUE(a);
            holder->archive = *a;
            auto b = holder->archive->read("b.txt");
            ASSERT_TRUE(b);
        });
        collector::force_collect(true);
        EXPECT_EQ(collector::get_live_object_count(), before);
    }

    template<class Archive>
    void held_and_collected(const std::string& file) {
        on_cleared_stack([&] { held_and_collected_case<Archive>(file); });
    }

    // An error of the program's whose context reaches back: the object that
    // holds the entry's reader (review 2026-10-29 D1)
    struct ReachingHolder {
        sgcl::optional<io::reader> reader;
    };

    struct ReachingError {
        tracked_ptr<ReachingHolder> holder;

        sgcl::string message() const {
            return sgcl::string("the program's source broke while its holder read");
        }
    };

    // Throws bad_expected_access<ReachingError> at fail_at, the error holding
    // the holder of the reader that reads
    struct ReachingSource : MemorySource {
        using families = sgcl::families<io::family::reader_at, io::family::seeker>;
        tracked_ptr<ReachingHolder> holder;

        sgcl::expected<size_t, io::error> read_at(span<byte> out, uint64_t offset) const {
            if (offset <= fail_at && fail_at < offset + out.size() && fail_at < bytes.size()) {
                throw sgcl::bad_expected_access<ReachingError>(ReachingError{holder});
            }
            return MemorySource::read_at(out, offset);
        }
    };

    // The program's object holds the reader of a.txt (an entry's reader, or
    // a 7z walk's); the read throws; the exception the reader keeps holds
    // the error, which holds the program's object: after the program lets go
    // and a collection, nothing of any of them is alive. The case runs once
    // before the count starts: the first exception the engine roots may add
    // a block of root cells, the engine's, which stays for the next
    template<class Archive>
    bool reaching_exception(const std::string& file, bool walk) {
        bool same = false;
        off_frame([&] {
            tracked_ptr<ReachingHolder> holder = make_tracked<ReachingHolder>();
            tracked_ptr<ReachingSource> src = make_tracked<ReachingSource>();
            src->bytes = file;
            src->holder = holder;
            auto a = Archive::open(io::random_source(src));
            ASSERT_TRUE(a);
            src->fail_at = file.size() / 2;   // inside a.txt's data
            auto read = [&] {
                try {
                    (void)io::read_all(*holder->reader);
                } catch (const sgcl::bad_expected_access<ReachingError>& e) {
                    same = e.error().holder == holder;
                }
            };
            if constexpr (requires { a->walk(); }) {
                if (walk) {
                    for (auto& [e, r] : a->walk()) {
                        holder->reader = r;
                        read();
                        break;
                    }
                    return;
                }
            }
            auto r = a->reader("a.txt");
            ASSERT_TRUE(r);
            holder->reader = *r;
            read();
        });
        return same;
    }

    template<class Archive>
    SGCL_NOINLINE void a_reaching_exception_case(const std::string& file, bool walk) {
        EXPECT_TRUE(reaching_exception<Archive>(file, walk));
        size_t before = 0;
        collector::clear_stack();
        off_frame([&] {
            collector::force_collect(true);
            before = collector::get_live_object_count();
        });
        EXPECT_TRUE(reaching_exception<Archive>(file, walk));   // the caller's exception, its error what the source threw
        collector::force_collect(true);
        EXPECT_EQ(collector::get_live_object_count(), before);
    }

    // The count's frames as held_and_collected's (above)
    template<class Archive>
    void a_reaching_exception_is_collected(const std::string& file, bool walk) {
        on_cleared_stack([&] { a_reaching_exception_case<Archive>(file, walk); });
    }

    // A source that holds `bytes` and states its size as `claimed`; asked
    // sums the bytes its reads were asked to fill (review 2026-10-29 D2)
    struct ClaimingSource : MemorySource {
        using families = sgcl::families<io::family::reader_at, io::family::seeker>;
        uint64_t claimed = 0;
        mutable uint64_t asked = 0;

        sgcl::expected<size_t, io::error> read_at(span<byte> out, uint64_t offset) const {
            asked += out.size();
            return MemorySource::read_at(out, offset);
        }

        sgcl::expected<uint64_t, io::error> stream_size() const {
            return claimed;
        }
    };

    // A source that counts the calls of its primitives made on a worker of
    // the scheduler: a source's stream_size and read_at may wait (an SFTP
    // file's stream_size is a FSTAT the thread waits for, a program's class
    // may block), so a task's open and read call neither there; they run on
    // the blocking pool (DESIGN 846)
    struct WorkerWatchingSource : MemorySource {
        using families = sgcl::families<io::family::reader_at, io::family::seeker>;
        mutable std::atomic<size_t> sized{0};
        mutable std::atomic<size_t> sized_on_worker{0};
        mutable std::atomic<size_t> read_on_worker{0};
        bool size_fails = false;
        bool size_throws = false;

        sgcl::expected<size_t, io::error> read_at(span<byte> out, uint64_t offset) const {
            if (sgcl::async::scheduler::on_worker()) {
                ++read_on_worker;
            }
            return MemorySource::read_at(out, offset);
        }

        sgcl::expected<uint64_t, io::error> stream_size() const {
            ++sized;
            if (sgcl::async::scheduler::on_worker()) {
                ++sized_on_worker;
            }
            if (size_throws) {
                throw std::runtime_error("the program's source has no size");
            }
            if (size_fails) {
                return sgcl::unexpected(io::error(std::make_error_code(std::errc::io_error), "stream_size", "memory"));
            }
            return MemorySource::stream_size();
        }
    };

    // The task's open and an entry's read over that source: the archive as
    // from(bytes) gives it, the size asked once, nothing on a worker; a size
    // that fails is the open's errc::io, one that throws reaches the task's
    // co_await, the same exception, the size taken off the workers both times
    template<class Archive>
    void a_task_waits_on_no_worker(const std::string& file) {
        tracked_ptr<WorkerWatchingSource> src = make_tracked<WorkerWatchingSource>();
        src->bytes = file;
        const std::string want = listing(*Archive::from(bytes(file)));
        auto opened = sgcl::async::spawn([](tracked_ptr<WorkerWatchingSource> src) -> sgcl::async::task<sgcl::optional<Archive>> {
            auto a = co_await Archive::async_open(io::random_source(src));
            if (!a) {
                co_return sgcl::nullopt;
            }
            auto r = co_await a->async_read(*a->find("a.txt"));
            if (!r || text(*r) != A) {
                co_return sgcl::nullopt;
            }
            co_return *a;
        }(src)).wait();
        sgcl::async::scheduler::stop();
        ASSERT_TRUE(opened);
        EXPECT_EQ(src->read_on_worker.load(), 0u);
        EXPECT_EQ(listing(*opened), want);   // on this thread
        EXPECT_EQ(src->sized.load(), 1u);
        EXPECT_EQ(src->sized_on_worker.load(), 0u);   // the old code: 1, the size asked on the worker
        EXPECT_GT(src->reads, 0u);

        tracked_ptr<WorkerWatchingSource> bad = make_tracked<WorkerWatchingSource>();
        bad->bytes = file;
        bad->size_fails = true;
        auto failed = sgcl::async::spawn([](tracked_ptr<WorkerWatchingSource> src) -> sgcl::async::task<sgcl::error_code> {
            auto a = co_await Archive::async_open(io::random_source(src));
            co_return a ? sgcl::error_code() : a.error().code();
        }(bad)).wait();
        EXPECT_EQ(failed, compress::errc::io);
        bad->size_fails = false;
        bad->size_throws = true;
        std::string what;
        try {
            (void)sgcl::async::spawn([](tracked_ptr<WorkerWatchingSource> src) -> sgcl::async::task<bool> {
                auto a = co_await Archive::async_open(io::random_source(src));
                co_return a.has_value();
            }(bad)).wait();
        } catch (const std::runtime_error& e) {
            what = e.what();
        }
        sgcl::async::scheduler::stop();
        EXPECT_EQ(what, "the program's source has no size");
        EXPECT_EQ(bad->sized.load(), 2u);
        EXPECT_EQ(bad->sized_on_worker.load(), 0u);
        EXPECT_EQ(bad->reads, 0u);   // nothing read without a size
    }

    void put_le(std::string& s, size_t at, uint64_t v, int width) {
        for (int i = 0; i < width; ++i) {
            s[at + size_t(i)] = char(uint8_t(v >> (8 * i)));
        }
    }

    // 7z's signature header (7zFormat.txt, "SignatureHeader"): the next
    // header of `next` bytes at offset 0 after it, its CRC zero, the start
    // header's CRC by zlib; then `body` bytes of the next header, the rest
    // of it never there, while the size claims all of it
    tracked_ptr<ClaimingSource> sevenzip_claim(uint64_t next, size_t body) {
        std::string h(32, '\0');
        const char sig[] = {'7', 'z', char(0xBC), char(0xAF), char(0x27), char(0x1C), 0, 4};
        std::memcpy(h.data(), sig, sizeof sig);
        put_le(h, 12, 0, 8);
        put_le(h, 20, next, 8);
        put_le(h, 28, 0, 4);
        put_le(h, 8, crc32(0, reinterpret_cast<const Bytef*>(h.data() + 12), 20), 4);
        tracked_ptr<ClaimingSource> s = make_tracked<ClaimingSource>();
        s->bytes = h + std::string(body, 'h');
        s->claimed = 32 + next;
        return s;
    }

    constexpr uint64_t MaxSevenzipHeader = uint64_t(64) << 20;   // sevenzip.h: the most a next header may state

    // A zip of one entry whose central record says 50000 bytes deflated to
    // 1 GiB (APPNOTE 4.3.12: compression method at 10, compressed size at
    // 20, uncompressed size at 24), held whole at 0, its size claimed as
    // `claimed`
    tracked_ptr<ClaimingSource> zip_claim(uint64_t claimed) {
        io::buffer out;
        {
            zip::writer w{io::writer(out)};
            EXPECT_TRUE(w.add("a.txt", bytes(std::string("hello"))));
            EXPECT_TRUE(w.close());
        }
        auto d = out.data();
        std::string z(reinterpret_cast<const char*>(d.data()), d.size());
        const size_t cd = z.find(std::string("PK\x01\x02", 4));
        EXPECT_NE(cd, std::string::npos);
        put_le(z, cd + 10, 8, 2);
        put_le(z, cd + 20, 50000, 4);
        put_le(z, cd + 24, uint64_t(1) << 30, 4);
        tracked_ptr<ClaimingSource> s = make_tracked<ClaimingSource>();
        s->bytes = z;
        s->claimed = claimed;
        return s;
    }
}

TEST(CompressArchiveSources_Tests, ZipOpensFromEverySource) {
    opens_from_every_source<zip::archive>(zip_file(), "a.zip");
}

TEST(CompressArchiveSources_Tests, SevenzipOpensFromEverySource) {
    opens_from_every_source<sevenzip::archive>(sevenzip_file(), "a.7z");
}

TEST(CompressArchiveSources_Tests, ATaskAsksNothingOfTheSourceOnAWorker) {
    {
        SCOPED_TRACE("zip");
        a_task_waits_on_no_worker<zip::archive>(zip_file());
    }
    {
        SCOPED_TRACE("7z");
        a_task_waits_on_no_worker<sevenzip::archive>(sevenzip_file());
    }
}

TEST(CompressArchiveSources_Tests, AnEmptySourceIsRefusedAtTheCall) {
    const std::string z = "sgcl::compress::zip::archive: an empty random source";
    EXPECT_EQ(refusal([] { return zip::archive::open(io::random_source()); }), z);
    EXPECT_EQ(refusal([] { return zip::archive::open(io::random_source(), zip::options{}); }), z);
    EXPECT_EQ(refusal([] { return zip::archive::async_open(io::random_source()); }), z);
    EXPECT_EQ(refusal([] { return zip::archive::async_open(io::random_source(), zip::options{}); }), z);
    EXPECT_EQ(refusal([] { return zip::archive::open(io::file()); }), z);   // an empty file makes an empty value
    const std::string s = "sgcl::compress::sevenzip::archive: an empty random source";
    EXPECT_EQ(refusal([] { return sevenzip::archive::open(io::random_source()); }), s);
    EXPECT_EQ(refusal([] { return sevenzip::archive::open(io::random_source(), compress::limits{}); }), s);
    EXPECT_EQ(refusal([] { return sevenzip::archive::open(io::random_source(), sevenzip::options{}); }), s);
    EXPECT_EQ(refusal([] { return sevenzip::archive::async_open(io::random_source()); }), s);
    EXPECT_EQ(refusal([] { return sevenzip::archive::async_open(io::random_source(), compress::limits{}); }), s);
    EXPECT_EQ(refusal([] { return sevenzip::archive::async_open(io::random_source(), sevenzip::options{}); }), s);
    EXPECT_EQ(refusal([] { return sevenzip::archive::async_open(io::file()); }), s);
}

// A source that answers more than the room it was given is read within the
// room: the count clamped to it where the archives read their source
// (detail::Source), the entries whole. On 96d21601f the count was added as
// it came: a read past the caller's buffer, the name of a zip entry copied
// past its end (review F5)
template<class Archive>
void a_source_that_answers_past_its_room(const std::string& file) {
    auto src = source_of(file);
    src->over = true;
    auto from = Archive::from(bytes(file));
    ASSERT_TRUE(from);
    auto a = Archive::open(io::random_source(src));
    ASSERT_TRUE(a);
    EXPECT_EQ(listing(*a), listing(*from));
    bool ok = sgcl::async::spawn([](tracked_ptr<MemorySource> src) -> sgcl::async::task<bool> {
        auto b = co_await Archive::async_open(io::random_source(src));
        if (!b) {
            co_return false;
        }
        auto r = co_await b->async_read(*b->find("a.txt"));
        co_return r && text(*r) == A;
    }(src)).wait();
    EXPECT_TRUE(ok);
    EXPECT_GT(src->overs, 0u);   // the source did answer past its room
    sgcl::async::scheduler::stop();
}

TEST(CompressArchiveSources_Tests, ASourceThatAnswersPastItsRoomIsReadWithinIt) {
    a_source_that_answers_past_its_room<zip::archive>(zip_file());
    a_source_that_answers_past_its_room<sevenzip::archive>(sevenzip_file());
}

TEST(CompressArchiveSources_Tests, ASourceThatFailsHalfWay) {
    a_failing_source<zip::archive>(zip_file());
    a_failing_source<sevenzip::archive>(sevenzip_file());
}

TEST(CompressArchiveSources_Tests, AnExceptionOfTheSourceReachesTheCaller) {
    a_throwing_source<zip::archive>(zip_file());
    a_throwing_source<sevenzip::archive>(sevenzip_file());
}

TEST(CompressArchiveSources_Tests, TheArchiveHoldsItsSourceAndACycleIsCollected) {
    held_and_collected<zip::archive>(zip_file());
    held_and_collected<sevenzip::archive>(sevenzip_file());
}

TEST(CompressArchiveSources_Tests, AnExceptionReachingBackToItsReaderIsCollected) {
    {
        SCOPED_TRACE("zip, an entry's reader");
        a_reaching_exception_is_collected<zip::archive>(zip_file(), false);
    }
    {
        SCOPED_TRACE("7z, an entry's reader");
        a_reaching_exception_is_collected<sevenzip::archive>(sevenzip_file(), false);
    }
    {
        SCOPED_TRACE("7z, a walk's reader");
        a_reaching_exception_is_collected<sevenzip::archive>(sevenzip_file(), true);
    }
}

// 32 bytes held, 64 MiB + 32 claimed: the open fails where the bytes end, as
// it did, having asked the source for at most the first 64 KB block, and held
// no more (the synchronous form's buffer is plain memory grown by realloc,
// measured here by the hook, SevenzipHeaderBlocks, the meter's peak holding
// the rest; the task's is managed, the bytes asked of the source standing
// for it)
TEST(CompressArchiveSources_Tests, SevenzipReadsItsHeaderAsTheBytesArrive) {
    auto s = sevenzip_claim(MaxSevenzipHeader, 0);
    memory_meter m;
    SevenzipHeaderBlocks hb;
    auto a = sevenzip::archive::open(io::random_source(s));
    m.stop();
    ASSERT_FALSE(a);
    EXPECT_EQ(a.error().code(), compress::errc::unexpected_end);
    EXPECT_LT(s->asked, uint64_t(1) << 20);
    EXPECT_EQ(hb.peak(), size_t(64) << 10);   // the first block alone
    if (memory_meter::unmanaged_counted()) {
        EXPECT_LT(m.unmanaged().peak_bytes, size_t(1) << 20);
    }
    auto t = sevenzip_claim(MaxSevenzipHeader, 0);
    auto code = sgcl::async::spawn([](tracked_ptr<ClaimingSource> src) -> sgcl::async::task<sgcl::error_code> {
        auto r = co_await sevenzip::archive::async_open(io::random_source(src));
        co_return r ? sgcl::error_code() : r.error().code();
    }(t)).wait();
    sgcl::async::scheduler::stop();
    EXPECT_EQ(code, compress::errc::unexpected_end);
    EXPECT_LT(t->asked, uint64_t(1) << 20);
    // a header that is all there still opens through the doubling reads
    auto whole = source_of(sevenzip_file());
    auto b = sevenzip::archive::open(io::random_source(whole));
    ASSERT_TRUE(b);
    EXPECT_EQ(listing(*b), listing(*sevenzip::archive::from(bytes(sevenzip_file()))));
}

// Per byte of size claimed beyond what is held, nothing: the first block is
// 64 KB whatever the claim (on the old code a claim of n bytes set n aside).
// The bound read twice: the header's block by the hook (SevenzipHeaderBlocks,
// plain memory the meter does not count), then the meter's figure of the rest
TEST(CompressArchiveSources_Tests, SevenzipHeaderMemoryPerClaimedByte) {
    auto gen = [](size_t n) { return sevenzip_claim(n, 0); };
    auto open = [](const tracked_ptr<ClaimingSource>& s) { return sevenzip::archive::open(io::random_source(s)).has_value(); };
    auto block = sevenzip_block_per_unit(gen, open, size_t(1) << 20);
    EXPECT_EQ(block.peak_at_n, size_t(64) << 10);
    EXPECT_LE(block.peak, 0.01);
    EXPECT_LE(block.allocated, 0.01);
    EXPECT_MEMORY_LINEAR(gen, open, memory_linearity::Options{.n = size_t(1) << 20, .peak_per_unit = 0.01, .allocated_per_unit = 0.01, .which = memory_linearity::memory::unmanaged});
}

// Per byte of the header that arrived, with the claim at its 64 MiB most: the
// block doubles from 64 KB while reads fill it, so its last size B is below
// 2H for H bytes held (the hook's peak, 2 a byte), and the sizes it took sum
// to below 2 B <= 4H (the hook's allocated, 4 a byte); 1.3 and 2.6 measured.
// The meter's bounds (3 and 4) hold the rest the open allocates
TEST(CompressArchiveSources_Tests, SevenzipHeaderMemoryPerArrivedByte) {
    auto gen = [](size_t n) { return sevenzip_claim(MaxSevenzipHeader, n); };
    auto open = [](const tracked_ptr<ClaimingSource>& s) { return sevenzip::archive::open(io::random_source(s)).has_value(); };
    auto block = sevenzip_block_per_unit(gen, open, 200000);
    EXPECT_GT(block.peak, 0.5);   // the block grew with the bytes held
    EXPECT_LE(block.peak, 2.0);
    EXPECT_LE(block.allocated, 4.0);
    std::printf("7z next header's block per arrived byte: peak %.2f, allocated %.2f\n", block.peak, block.allocated);
    EXPECT_MEMORY_LINEAR(gen, open, memory_linearity::Options{.n = 200000, .peak_per_unit = 3, .allocated_per_unit = 4, .which = memory_linearity::memory::unmanaged});
}

// Per byte of a header in memory (from(bytes)): its size is exact and the
// signature checked it, so it is read in one block of that size, one byte per
// header byte at the peak and in all (the hook's figures, 1.0 and 1.0
// measured); a source's doubling would cost 1.3 and 2.6 here (the test above)
// (re-review 2026-10-29 R1). The meter's bounds hold the rest the open
// allocates
TEST(CompressArchiveSources_Tests, SevenzipHeaderMemoryFromBytesPerHeaderByte) {
    auto gen = [](size_t n) { return string(sevenzip_claim(n, n)->bytes); };
    auto open = [](const string& s) { return sevenzip::archive::from(slice<const byte>(s)).has_value(); };
    auto block = sevenzip_block_per_unit(gen, open, 200000);
    EXPECT_EQ(block.peak_at_n, size_t(200000));
    EXPECT_LE(block.peak, 1.1);
    EXPECT_LE(block.allocated, 1.1);
    std::printf("7z next header's block per byte in memory: peak %.2f, allocated %.2f\n", block.peak, block.allocated);
    EXPECT_MEMORY_LINEAR(gen, open, memory_linearity::Options{.n = 200000, .peak_per_unit = 1.1, .allocated_per_unit = 1.1, .which = memory_linearity::memory::unmanaged});
}

// zip's entry data from a source: 149 bytes held, 60000 claimed, the central
// record saying 50000 deflated bytes to 1 GiB: the read fails at the end of
// the bytes held without setting aside what the claim would allow (1032
// times it on the old code, 52 MB); the managed memory in use is the figure
// in Release, where no counter sees managed allocations (a cycle that runs
// between the two readings can only lower it)
TEST(CompressArchiveSources_Tests, ZipReadsAnEntryAsTheBytesArrive) {
    auto s = zip_claim(60000);
    auto a = zip::archive::open(io::random_source(s));
    ASSERT_TRUE(a);
    collector::force_collect(true);
    const size_t before = collector::get_statistics().live_bytes;
    auto r = a->read("a.txt");
    const size_t after = collector::get_statistics().live_bytes;
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), compress::errc::corrupt);
    EXPECT_LT(after > before ? after - before : 0, size_t(8) << 20) << "managed in use " << before << " -> " << after;
    // the task's read: the same reserve; the scheduler started before the count
    (void)sgcl::async::spawn([]() -> sgcl::async::task<> { co_return; }()).wait();
    collector::force_collect(true);
    const size_t before_task = collector::get_statistics().live_bytes;
    auto code = sgcl::async::spawn([](zip::archive a) -> sgcl::async::task<sgcl::error_code> {
        auto r = co_await a.async_read(*a.find("a.txt"));
        co_return r ? sgcl::error_code() : r.error().code();
    }(*a)).wait();
    const size_t after_task = collector::get_statistics().live_bytes;
    sgcl::async::scheduler::stop();
    EXPECT_EQ(code, compress::errc::corrupt);
    EXPECT_LT(after_task > before_task ? after_task - before_task : 0, size_t(8) << 20) << "managed in use " << before_task << " -> " << after_task;
}

// Per byte of size claimed, nothing: the entry's buffer starts at 64 KB for a
// source whatever it claims
TEST(CompressArchiveSources_Tests, ZipEntryMemoryPerClaimedByte) {
    EXPECT_MEMORY_LINEAR([](size_t n) { return zip::archive::open(io::random_source(zip_claim(n))).value(); },
                         [](const zip::archive& a) { return a.read("a.txt").has_value(); },
                         memory_linearity::Options{.n = 4000, .peak_per_unit = 1, .allocated_per_unit = 1});
}
