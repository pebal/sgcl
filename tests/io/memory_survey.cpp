//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The memory survey, part 2 (DESIGN 558): the io suspicions of part 1
// (.agent/handoff/audit/reports/memory-survey-part1.md, F1-F7), each a test
// that shows the cost on today's code and states, derived in its comment,
// the bound the fixed code must meet. Disabled until the fix: each prints
// its numbers on one line ("memory-survey <ID>: ..."). What is counted:
// managed memory live after a full collection
// (collector::get_type_statistics, every thread's objects, Debug and
// Release), the managed bytes a call allocates on this thread (Debug only,
// memory_meter), the pages taken from the managed heap by every thread
// while the collector is parked (managed_bytes_of, tests/types.h), or this
// thread's operator new (memory_meter, unmanaged).
#if !defined(_WIN32)

#include <tests/common/memory_meter.h>
#include <tests/types.h>
#include <tests/common/temp_dir.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {
    namespace io = sgcl::io;
    using sgcl::byte;
    using sgcl::slice;
    using sgcl::string;

    // The managed bytes live after a full collection, every type summed
    // (the slots of the objects and buffers, the pages of the large ones).
    // Inline in the test, as get_type_statistics is: a frame of its own
    // would lie over the dead frame of the off_frame callee it is meant to
    // see past, and a slot of it the compiler left unwritten would keep a
    // dropped block (F2, F4, F5)
    SGCL_ALWAYS_INLINE size_t survey_live_managed() {
        size_t bytes = 0;
        for (auto& s : collector::get_type_statistics()) {
            bytes += s.live_bytes;
        }
        return bytes;
    }

    size_t survey_minus(size_t after, size_t before) {
        return after > before ? after - before : 0;
    }

    void survey_print(const char* id, const memory_linearity::Result& r) {
        std::printf("memory-survey %s: n=%zu peak=%zu allocated=%zu allocations=%zu; at %zu*n: peak=%zu allocated=%zu allocations=%zu; "
                    "per unit: peak=%.2f allocated=%.2f\n",
                    id, r.n, r.at_n.peak_bytes, r.at_n.allocated_bytes, r.at_n.allocations, r.o.factor, r.at_kn.peak_bytes,
                    r.at_kn.allocated_bytes, r.at_kn.allocations, r.peak_per_unit, r.allocated_per_unit);
    }

    // A reader over a text the test keeps (unmanaged, not counted as the
    // call's): the bytes as they are asked for, at once
    class survey_text_reader final : public io::mixin::reader<survey_text_reader> {
    public:
        using families = sgcl::families<io::family::reader>;

    public:
        explicit survey_text_reader(const std::string* s) : _s(s) {}

        sgcl::expected<size_t, io::error> read(span<byte> out) {
            const size_t k = std::min(out.size(), _s->size() - _pos);
            std::memcpy(out.data(), _s->data() + _pos, k);
            _pos += k;
            return k;
        }

        sgcl::async::task<sgcl::expected<size_t, io::error>> async_read(slice<byte> out) {
            co_return read(out);
        }

    private:
        const std::string* _s;
        size_t _pos = 0;
    };

    // root, then `levels` directories "a" one in another below it; root
    // and each of them hold eight empty files "f0" .. "f7" (the deepest
    // one the files alone). Made through descriptors.
    bool survey_chain(const std::string& root, size_t levels) {
        if (::mkdir(root.c_str(), 0755) != 0) {
            return false;
        }
        int fd = ::open(root.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (fd < 0) {
            return false;
        }
        for (size_t i = 0;; ++i) {
            for (char k = '0'; k < '8'; ++k) {
                const char name[3] = {'f', k, 0};
                const int f = ::openat(fd, name, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
                if (f < 0) {
                    ::close(fd);
                    return false;
                }
                ::close(f);
            }
            if (i == levels) {
                break;
            }
            if (::mkdirat(fd, "a", 0755) != 0) {
                ::close(fd);
                return false;
            }
            const int next = ::openat(fd, "a", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
            ::close(fd);
            if (next < 0) {
                return false;
            }
            fd = next;
        }
        ::close(fd);
        return true;
    }

    // The managed bytes live when walk_dir is at the deepest file of a
    // chain (survey_chain), less those live before the walk
    size_t survey_held_at_deepest(const std::string& root) {
        const size_t before = survey_live_managed();
        size_t at_deepest = 0;
        bool measured = false;
        auto r = io::walk_dir(string(root), [&](const io::directory_entry& e, const sgcl::optional<io::error>& err) {
            EXPECT_FALSE(err) << std::string(e.path.as_string_view());
            // "a" sorts before "f0": the walk goes down the chain first,
            // so its first file is the deepest directory's, every listing
            // above it still pending
            if (!measured && e.name.as_string_view() == "f0") {
                measured = true;
                at_deepest = survey_live_managed();
            }
            return io::walk_action::next;
        });
        EXPECT_TRUE(r);
        EXPECT_TRUE(measured);
        return survey_minus(at_deepest, before);
    }
}

// Pending entries of a walk: walk_dir keeps the listing of every directory
// it is in (detail::walk, io/fs.h), and each entry carries its full path
// (_read_dir_into joins it for every entry, visited or not). In a chain of
// n levels whose directory "a" sorts before its eight files, the walk at
// its deepest file holds 9 entries a level, the path of an entry at level
// d being the root's path (about 75 characters under macOS's temporary
// directory) plus 2d: about 9 x (n x 91 + n^2) characters of paths, O(n^2).
// Today (estimate): at n = 400 about 1.8 MB of paths, 4.5-5 KB a level, the
// growth from n = 100 about 12x. The fix (part 1): the pending entries keep
// their names (and types) only, the directory's path in one shared buffer
// with an end offset a level (pitfall 10), the entry with its path made
// when it is visited. A level then costs 9 entries of a listing (a name's
// string, a slot of 32 B, and the entry's slot of 24 B in the listings'
// vector, which doubles: 48) and 2 characters of the shared path: 9 x (32
// + 48) + 2, about 720 B; the bound 1024 B a level at n = 400 (part 1's),
// and a growth from n = 100 to 400 of at most 6 (linear is 4, as
// EXPECT_MEMORY_LINEAR's ratio). Measured: managed memory live after a full
// collection (every thread), Debug and Release.
// memory survey F1: measured 2.3 MB held at 400 levels vs 236 KB at 100 (growth 9.8 for 4x, 5.8 KB a level) on 675b0e0e2; fixed in close-encio
TEST(IoMemorySurvey, F1_DeepWalkHoldsAPathPerPendingEntry) {
    const std::string dir = io::make_temp_dir(sgcl_test::temp_root_str(), "sgcl-memsurvey-*").value().str();
    const std::string small = dir + "/c100", large = dir + "/c400";
    const bool made = survey_chain(small, 100) && survey_chain(large, 400);
    size_t held_small = 0, held_large = 0;
    if (made) {
        held_small = survey_held_at_deepest(small);
        held_large = survey_held_at_deepest(large);
    }
    std::error_code ec;
    std::filesystem::remove_all(std::filesystem::path(dir), ec);
    ASSERT_TRUE(made) << dir;
    const double per_level = double(held_large) / 400;
    const double growth = double(std::max<size_t>(held_large, 1024)) / double(std::max<size_t>(held_small, 1024));
    std::printf("memory-survey F1: levels=100 held=%zu levels=400 held=%zu per_level_at_400=%.1f growth=%.2f\n", held_small, held_large,
                per_level, growth);
    EXPECT_LE(per_level, 1024.0);
    EXPECT_LE(growth, 6.0);
}

// io::buffer as a queue (io/stream.h, BufferState): a read consumes from
// the front by moving _read, and the front is dropped only when the buffer
// is read empty; a write appends at the end. A reader that leaves one byte
// behind each time keeps every byte ever written: R rounds of {write 4096,
// read 4095} hold R x 4096 bytes in the vector (its capacity doubling to
// that or twice that) for R live bytes. Today (estimate): R = 4096, 16 MiB
// held. The fix (part 1): a write that would grow the vector while _read >
// 0 first slides the live bytes into a new vector with room for one more
// of the larger of the live bytes and the write: live + write + max(live,
// write), at most 4096 + 4096 + 4096 = 12288 bytes at R = 4096 (the last
// slide, in round 4095 at 4094 live bytes, asks for 12286), at most 2 x
// (R + 4096); the size class that holds either is 16368 bytes, a slot of
// 16384 with its header; the state object is 48 more: 16432 live. The
// bound 2 x (4096 + 4096) + 4096 = 20480 leaves 4048 bytes of slack: a
// second block, or a final block one size class larger, still fails. Measured: managed memory live after a full collection, with
// the buffer alive (Debug and Release); the managed bytes the rounds
// allocated printed too (Debug). The rounds run in a frame of their own:
// the stack is scanned conservatively, and the inline first write (the
// vector grown from empty, a slot of 5456) left the address of that first
// block in the test's own frame, where no later round wrote again: 5456
// more, 21888 held (fix-buffer-front, on 1454db47f).
// memory survey F2: measured 33.5 MB held for 4 KiB live after 4096 write/read rounds on 675b0e0e2; fixed in close-encio
TEST(IoMemorySurvey, F2_BufferKeepsTheConsumedFront) {
    constexpr size_t Rounds = 4096;
    const std::vector<byte> in(4096, byte('q'));
    std::vector<byte> out(4095);
    const size_t before = survey_live_managed();
    io::buffer b;
    memory_meter m;
    bool ok = true;
    off_frame([&] {   // no word of the rounds left in this frame to keep a block they dropped
        for (size_t i = 0; i < Rounds && ok; ++i) {
            ok = b.write(span<const byte>(in)) && b.read(span<byte>(out));
        }
    });
    m.stop();
    ASSERT_TRUE(ok);
    ASSERT_EQ(b.size(), Rounds);
    const size_t held = survey_minus(survey_live_managed(), before);
    const size_t bound = 2 * (Rounds + 4096) + 4096;
    std::printf("memory-survey F2: rounds=%zu live=%zu held=%zu bound=%zu allocated=%zu (managed, Debug only)\n", Rounds, b.size(), held, bound,
                m.managed().allocated_bytes);
    EXPECT_LE(held, bound);
}

// memory_fs's open (io/virtual_fs.h, MemoryFs::open): read_file copies the
// node's bytes (copy_of_bytes), then io::buffer(slice) copies them again
// into its vector (BufferState(slice)): 2 KiB allocated for each KiB of the
// file, the first copy garbage at once. Today (estimate): 2048 B per KiB
// and more (the buffer's state and the reader's). The fix (part 1): a
// reader over the node's vector itself (the node's bytes are never changed:
// 0 per KiB) or a buffer adopting the vector read_file made (1024 per KiB):
// the bound 1100 B per KiB of file, the larger with 76 B of room for the
// size classes of large slots. Measured: the managed bytes the open
// allocates on this thread (Debug only; the unmanaged ones counted with
// them, about none).
// memory survey F3: measured 2048 B allocated per KiB of file (two copies) on 675b0e0e2; fixed in close-encio
TEST(IoMemorySurvey, F3_MemoryFsOpenCopiesTheFileTwice) {
    auto gen = [](size_t kib) {
        io::fs f = io::memory_fs();
        sgcl::vector<byte> data(kib * 1024, byte('v'));
        EXPECT_TRUE(f.write_file("f", data));
        return f;
    };
    auto open_file = [](const io::fs& f) {
        return f.open("f");
    };
    const auto r = memory_linearity::measure(gen, open_file, memory_linearity::Options{.n = 256, .peak_per_unit = 1100, .allocated_per_unit = 1100});
    if (r.skipped) {
        std::printf("memory-survey F3: skipped (%s)\n", r.reason.c_str());
        GTEST_SKIP() << r.reason;
    }
    survey_print("F3", r);
    EXPECT_TRUE(r.ok) << r.describe();
}

// command::output() (io/exec.h, _capture_output and _captured): the child's
// output is copied by a task into an io::buffer that the command's `out`
// keeps, and the result is a copy of it (captured.text()). With the command
// alive after the call, N bytes of output hold the buffer (its vector
// grown by doubling: N to 2N) and the string (N): 2N to 3N. Today
// (estimate): N = 8 MiB, 16-24 MiB held. The fix (part 1): the output
// gathered where nothing keeps it after the call (detail::Gathered and
// take_text, or `out` reset after _captured), one copy: the string, N, and
// the command's own state with its finished copy tasks (their blocks of
// io_copy_buffer_size, 32 KiB, one for each of out and err): the bound N +
// 256 KiB. Measured: managed memory live after a full collection, the
// command and the result alive (every thread: the copies run on the
// runtime's). Uses `head -c N /dev/zero`.
// memory survey F4: measured 25.3 MB held for 8 MiB of output (3.0x) on 675b0e0e2; fixed in close-encio
TEST(IoMemorySurvey, F4_CommandOutputKeepsItsCaptureBuffer) {
    constexpr size_t Bytes = size_t(8) << 20;
    io::command c("head", "-c", string(std::to_string(Bytes)), "/dev/zero");
    string text;
    const size_t before = survey_live_managed();
    bool ok = false;
    off_frame([&] {   // no word of the call left in this frame to keep what it dropped
        auto out = c.output();
        ok = bool(out);
        if (out) {
            text = *out;
        }
    });
    const size_t held = survey_minus(survey_live_managed(), before);
    ASSERT_TRUE(ok);
    ASSERT_EQ(text.size(), Bytes);
    const size_t bound = Bytes + 256 * 1024;
    std::printf("memory-survey F4: output=%zu held=%zu bound=%zu ratio=%.2f\n", text.size(), held, bound, double(held) / double(Bytes));
    EXPECT_LE(held, bound);
}

// buffered_reader's long line (io/buffered.h, _long): a line longer than
// the block is assembled in _long, whose clear() at the next read keeps its
// capacity; a reader that once read a line of L bytes holds L to 2L for
// the rest of its life (max_line is unbounded by default). Today
// (estimate): L = 8 MiB, then 1000 short lines: 8-16 MiB held. The fix
// (part 1): a read that starts with _long's capacity above 4 x
// io_buffer_size (32 KiB) makes it a fresh vector. The reader then holds
// its block (8 KiB, made with it, before the count starts) and _long of at
// most 32 KiB: the bound 64 KiB with room for the slots of the reader's
// state. Measured: managed memory live after a full collection, the reader
// alive and the long line's slice gone (Debug and Release).
// memory survey F5: measured 16.8 MB held after one 8 MiB line and 1000 short ones on 675b0e0e2; fixed in close-encio
TEST(IoMemorySurvey, F5_BufferedReaderKeepsItsLongestLine) {
    constexpr size_t Long = size_t(8) << 20, Short = 1000;
    std::string text(Long, 'l');
    text += '\n';
    for (size_t i = 0; i < Short; ++i) {
        text += "short\n";
    }
    io::buffered_reader r(make_tracked<survey_text_reader>(&text));
    const size_t before = survey_live_managed();
    size_t long_size = 0, shorts = 0;
    off_frame([&] {   // the long line's slice not left in this frame
        auto first = r.read_line();
        if (first && *first) {
            long_size = (*first)->size();
        }
    });
    off_frame([&] {
        for (size_t i = 0; i < Short; ++i) {
            auto l = r.read_line();
            if (l && *l && (*l)->size() == 5) {
                ++shorts;
            }
        }
    });
    const size_t held = survey_minus(survey_live_managed(), before);
    ASSERT_EQ(long_size, Long);
    ASSERT_EQ(shorts, Short);
    const size_t bound = 64 * 1024;
    std::printf("memory-survey F5: long_line=%zu short_lines=%zu held=%zu bound=%zu\n", long_size, shorts, held, bound);
    EXPECT_LE(held, bound);
}

// async_read_all_text (io/functions.h): the bytes read into managed blocks
// (8 KiB, then 32 KiB each), copied into a vector of their size, the vector
// copied into the string: 3 bytes allocated for each one read. Today
// (estimate): 3 MiB for 1 MiB. The fix: the blocks copied straight into the
// string (StringAccess::filled, as take_text does). A call then allocates
// the blocks (N rounded up to a block of 32 KiB, and the first of 8 KiB) and
// the string (N and its header, rounded up to the heap's page): 2 bytes a
// byte read, the slope between N = 1 MiB and 4 MiB at most 2.1 (the
// blocks' and the page's rounding over 3 MiB). Besides, a call's small
// objects (the task frames, the first block, the vector of block pointers)
// come from the pages of their size classes, which the 8 calls measured
// share: with the rounding of the last block (32 KiB) and of the string (a
// page, 64 KiB), under 4 pages (256 KiB) a call: the bound 2N + 256 KiB.
// Measured: the pages every thread takes from the managed heap while the
// collector is parked (managed_bytes_of, tests/types.h: the reads run on
// the runtime's threads), Debug and Release, over 8 calls after 8 that fill
// the free slots.
// memory survey F6: measured 3.14 B per byte (3.3 MB per 1 MiB call) on 675b0e0e2; fixed in close-encio
TEST(IoMemorySurvey, F6_AsyncReadAllTextCopiesThrice) {
#if defined(SGCL_ASAN)
    GTEST_SKIP() << "under ASan a managed block carries a redzone, so a block of 32 KiB takes a page of 64 KiB: the pages counted are not the bytes";
#endif
    constexpr size_t Calls = 8;
    auto per_call = [&](size_t bytes) {
        const std::string text(bytes, 't');
        size_t read_ok = 0;
        const size_t grown = managed_bytes_of(Calls, [&] {
            io::reader src(make_tracked<survey_text_reader>(&text));
            auto r = sgcl::async::spawn(io::async_read_all_text(src)).wait();
            if (r && r->size() == bytes) {
                ++read_ok;
            }
        });
        EXPECT_EQ(read_ok, 2 * Calls);
        return grown / Calls;
    };
    constexpr size_t Bytes = size_t(1) << 20;
    const size_t small = per_call(Bytes);
    const size_t large = per_call(4 * Bytes);
    const double slope = (double(large) - double(small)) / double(3 * Bytes);
    const size_t bound = 2 * Bytes + 256 * 1024;
    std::printf("memory-survey F6: input=%zu per_call=%zu input=%zu per_call=%zu per_byte=%.3f bound=%zu\n", Bytes, small, 4 * Bytes, large,
                slope, bound);
    EXPECT_LE(small, bound);
    EXPECT_LE(slope, 2.1);
}

// glob_pattern::match with `**` (io/glob.h, glob_match): the memo `seen`
// has a row of (names + 1) bytes for every part of the alternative, though
// only the rows of `**` parts are used, and the path's components are
// split into 16-byte string_views. A pattern of `**` and 30 literal parts
// against a path of n components: 31 + 16 B per component, the views'
// vector doubling (at its last growth the old block lives beside the new
// one). Today (estimate): about 48 B of peak and 64 B allocated per
// component. The fix (part 1): rows for the `**` parts only, as bits (here
// one row: n / 8 B), the components as uint32_t begin/end pairs (8 B,
// doubling): at the last growth 8 x (cap / 2 + cap) = 12 B per component
// of peak, the doubling's sum 16 B allocated, plus 0.125 B of the row:
// the bounds 16 of peak and 20 allocated per component. Measured: this
// thread's operator new (unmanaged: both vectors are std::vector), Debug
// and Release, at 4000 and 16 000 components.
// memory survey F7: measured 49 B peak, 66 B allocated per path component on 675b0e0e2; fixed in close-encio
TEST(IoMemorySurvey, F7_GlobMemoHasARowForEveryPart) {
    std::string p = "**";
    for (int i = 0; i < 30; ++i) {
        p += "/a";
    }
    const auto pattern = io::glob_pattern::parse(string(p));
    ASSERT_TRUE(pattern);
    auto gen = [](size_t n) {
        std::string s;
        s.reserve(2 * n);
        for (size_t i = 0; i < n; ++i) {
            s += i ? "/x" : "x";
        }
        return string(s);
    };
    auto match = [&](const string& path) {
        return pattern->match(path);
    };
    const auto r = memory_linearity::measure(gen, match, memory_linearity::Options{.n = 4000, .peak_per_unit = 16, .allocated_per_unit = 20,
                                                                                  .which = memory_linearity::memory::unmanaged});
    if (r.skipped) {
        std::printf("memory-survey F7: skipped (%s)\n", r.reason.c_str());
        GTEST_SKIP() << r.reason;
    }
    survey_print("F7", r);
    EXPECT_TRUE(r.ok) << r.describe();
}

#endif
