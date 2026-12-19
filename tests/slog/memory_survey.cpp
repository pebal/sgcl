//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The memory survey, part 2 (DESIGN 558): slog's suspicion of part 1 (D11)
// shown on today's code. A thread renders its records into buffers of its
// own (detail::Buf, grown with realloc, freed only when the thread ends),
// which the memory meter does not see (it counts operator new): the
// logger's lines are read through their capacity (detail::scratch(), the
// thread's Scratch), the syslog handler's, a thread_local inside its
// handle(), through the process's malloc heap in use before and after
// (memory_meter::process_heap_in_use(), coarse: every thread's). Each test
// states the bound the fixed code must meet and fails until the fix comes;
// DISABLED_ keeps the suite green. Each prints its numbers on one line,
// "memory-survey D11: ...", before its assertions.
#include <tests/slog/common.h>
#include <tests/common/memory_meter.h>

#include <cstdio>
#include <string>

// memory survey D11: measured 32 MiB line buffer kept after a 4 MiB value on 675b0e0e2; fixed in close-encio
// A text logger on this thread writes one record whose value is 4 MiB of
// the control byte 0x01, then one short record. The value is quoted with
// an escape for each byte ("\x01", 4 bytes), so the record's line grows to
// about 16 MiB (Buf::_grow doubles from 256: 16 MiB or 32 MiB), and the
// thread's Scratch keeps it, line, tmp and prefix, until the thread ends:
// every thread that ever logged a large value holds its largest record.
// Read after the short record, through detail::scratch() (the thread's
// Scratch; the logger renders into it unless a record is made inside
// another). The fix (part 1): after a record is written, a buffer whose
// capacity is past 64 KiB is freed (or brought back to 4 KiB): after the
// short record each buffer holds at most 64 KiB. Bounds: line, tmp and
// prefix each at most 64 KiB.
TEST(SlogMemorySurvey, D11_ThreadLinesKeepTheLargestRecord) {
    slog::logger log(slog::options{.out = io::writer(io::discard), .utc = true});
    size_t line_big = 0;
    {
        const std::string big(size_t(4) << 20, '\x01');
        log.info("m", "v", big);
        auto* s = slog::detail::scratch();
        ASSERT_NE(s, nullptr);
        line_big = s->lines.line.capacity();
    }
    log.info("short", "v", 1);
    auto* s = slog::detail::scratch();
    ASSERT_NE(s, nullptr);
    const size_t line = s->lines.line.capacity();
    const size_t tmp = s->lines.tmp.capacity();
    const size_t prefix = s->lines.prefix.capacity();
    std::printf("memory-survey D11: case=logger input=%zu line_after_big=%zu line=%zu tmp=%zu prefix=%zu\n", size_t(4) << 20, line_big,
                line, tmp, prefix);
    EXPECT_LE(line, size_t(64) << 10);
    EXPECT_LE(tmp, size_t(64) << 10);
    EXPECT_LE(prefix, size_t(64) << 10);
}

// memory survey D11: measured 64 MiB process heap kept after a 4 MiB value on 675b0e0e2; fixed in close-encio
// The syslog handler (RFC 5424 to a writer that drops what it is given)
// renders a record into two thread_locals of its handle(), the Lines and
// the message's Buf: a record with a value of 4 MiB of 0x01 grows them to
// the record's size (the line with its escapes about 16 MiB, the message
// the same again), and they stay after a short record. No accessor reaches
// them: measured as the process's malloc heap in use after the short
// record above what it was before the large one (the thread_locals made by
// a first short record; the large value freed before the reading). Coarse:
// every thread's malloc counts, so the bound leaves room for what the
// collector's and gtest's threads may hold meanwhile. The fix: as the
// logger's, a buffer past 64 KiB freed after its record. Bound: under
// 1 MiB more held (today: tens of MiB).
TEST(SlogMemorySurvey, D11_SyslogLinesKeepTheLargestRecord) {
    slog::logger log(slog::syslog(io::writer(io::discard), {.app_name = "survey", .hostname = "h"}));
    log.info("first", "v", 1);
    const size_t before = memory_meter::process_heap_in_use();
    {
        const std::string big(size_t(4) << 20, '\x01');
        log.info("m", "v", big);
    }
    log.info("short", "v", 1);
    const size_t after = memory_meter::process_heap_in_use();
    const long long held = (long long)after - (long long)before;
    std::printf("memory-survey D11: case=syslog input=%zu heap_before=%zu heap_after=%zu retained=%lld\n", size_t(4) << 20, before, after,
                held);
    EXPECT_LT(held, 1ll << 20);
}
