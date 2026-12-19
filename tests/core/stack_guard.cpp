//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// detail/stack_guard.h (DESIGN 546 point 2, 549 point 2): the bounds of
// the thread's stack as the documented calls give them, on the main thread,
// a thread of the default size and one of 128 KB (musl's default); the
// stack left falling as a recursion goes deeper; and a recursion of 1 KB
// frames asked to go 100 000 levels deep, stopped by stack_low before the
// end of a 128 KB stack, in Release, Debug and under the sanitizers (whose
// stack small_stack makes larger, as their frames are); a frame on another
// stack (a signal handler on sigaltstack) not measured.
#include <tests/types.h>
#include <tests/common/small_stack.h>
#include <src/core/detail/stack_guard.h>   // the library's own header

#include <cstdint>
#include <cstring>
#include <thread>
#include <vector>

#if !defined(_WIN32)
#include <signal.h>
#endif

using sgcl::detail::stack_here;
using sgcl::detail::stack_left;
using sgcl::detail::stack_low;
using sgcl::detail::stack_size;
using sgcl::detail::StackReserve;

namespace {
    constexpr size_t KB = 1024;

    // A frame's address escapes here, so that the frame is kept as written
    // (a portable barrier)
    volatile const char* volatile escaped = nullptr;

    struct Seen {
        size_t size = 0;
        size_t left = 0;
        uintptr_t here = 0;
    };

    SGCL_NOINLINE Seen look() {
        return Seen{stack_size(), stack_left(), stack_here()};
    }

    // Goes `left` levels deep, each with a frame of about 1 KB, while the
    // stack left is above the reserve; the deepest level and the stack left
    // there in `run`. False when the guard stopped it.
    struct Descent {
        uint32_t deepest = 0;
        size_t lowest = SIZE_MAX;   // the least stack left a level saw
        size_t first = 0;           // the stack left at the first level
        bool falling = true;        // each level saw less left than the one above it
    };

    SGCL_NOINLINE bool descend(uint32_t depth, uint32_t left, Descent& run, size_t above) {
        const size_t here = stack_left();
        if (depth == 0) {
            run.first = here;
        }
        run.falling = run.falling && here < above;
        if (stack_low()) {
            return false;
        }
        char frame[1000];
        std::memset(frame, int(left), sizeof frame);
        escaped = frame;   // the frame kept, its size counted
        run.deepest = depth > run.deepest ? depth : run.deepest;
        run.lowest = here < run.lowest ? here : run.lowest;
        if (left == 0) {
            return true;
        }
        const bool ok = descend(depth + 1, left - 1, run, here);
        return ok && frame[left % sizeof frame] == char(left);
    }
}

TEST(DetailStackGuard, MainThread) {
    const Seen s = look();
    // 8 MB on macOS and Linux by default; at least what the tests run in
    EXPECT_GE(s.size, 512 * KB);
    EXPECT_GT(s.left, 0u);
    EXPECT_LT(s.left, s.size);
    EXPECT_FALSE(stack_low());
    // read once: the same bounds again, the stack left from a frame deeper
    // than the test's own is less
    EXPECT_EQ(stack_size(), s.size);
    EXPECT_LE(look().left, s.size);
    static_assert(noexcept(stack_left()) && noexcept(stack_low()) && noexcept(stack_size()));
}

TEST(DetailStackGuard, DefaultThread) {
    Seen main = look(), other;
    std::thread t([&] { other = look(); });
    t.join();
    // 512 KB on macOS, 8 MB on glibc, 128 KB on musl: each thread its own
    // bounds, a sane size
    EXPECT_GE(other.size, 64 * KB);
    EXPECT_LE(other.size, size_t(1) << 32);
    EXPECT_GT(other.left, other.size / 2);   // a shallow frame: most of it left
    EXPECT_LT(other.left, other.size);
    const bool apart = other.here + other.left > main.here || other.here < main.here - main.left;
    EXPECT_TRUE(apart);   // its stack is not the main thread's
}

TEST(DetailStackGuard, ThreadOf128KB) {
    const size_t asked = 128 * KB * small_stack::SanitizerFactor;   // as on_stack makes it
    Seen s;
    small_stack::on_stack([&] { s = look(); }, 128 * KB);
    EXPECT_GE(s.size, asked);
    EXPECT_LE(s.size, asked + 64 * KB);   // rounded to pages, a guard at most
    EXPECT_GT(s.left, s.size / 2);
    EXPECT_LT(s.left, s.size);
}

// A recursion of 1 KB frames that would need 100 MB: stopped where the
// stack left falls under the reserve, without a fault, having used most of
// what was there above the reserve
TEST(DetailStackGuard, StopsARecursionBeforeTheEnd) {
    Descent run;
    bool ok = true;
    small_stack::on_stack([&] { ok = descend(0, 100000, run, SIZE_MAX); }, 128 * KB);
    EXPECT_FALSE(ok);
    EXPECT_TRUE(run.falling);
    EXPECT_GE(run.lowest, StackReserve);           // no level went under the reserve
    EXPECT_GT(run.first, StackReserve);
    // the levels used what was above the reserve: within 4 KB of it (one
    // level's frame and the stack_left call's), the run longer than a few
    // levels
    EXPECT_LT(run.lowest - StackReserve, 4 * KB);
    EXPECT_GE(run.deepest, (run.first - StackReserve) / (4 * KB));
    EXPECT_GE(run.deepest, 16u);
    // on the main thread the same recursion of 200 levels runs to its end
    Descent shallow;
    EXPECT_TRUE(descend(0, 200, shallow, SIZE_MAX));
    EXPECT_EQ(shallow.deepest, 200u);
}

// The reserve follows the optimization, not the assertions (DESIGN 1650):
// an optimized build with assertions keeps the optimized one's
#if !defined(SGCL_ASAN) && !defined(SGCL_TSAN) && !defined(SGCL_STACK_GUARD_UBSAN) && !defined(_MSC_VER)
#if defined(__OPTIMIZE__)
static_assert(StackReserve == 32 * KB);
#else
static_assert(StackReserve == 64 * KB);
#endif
#endif

// The reserve is the caller's: one larger than the whole stack stops at
// once, one of nothing never
TEST(DetailStackGuard, AReserveLargerThanTheStackStopsAtOnce) {
    bool low = false, high = true;
    small_stack::on_stack([&] {
        low = stack_low(stack_size() + 1);
        high = stack_low(0);
    }, 128 * KB);
    EXPECT_TRUE(low);
    EXPECT_FALSE(high);
}

#if !defined(_WIN32)
namespace {
    volatile size_t handler_left = 0;

    void on_signal(int) {
        handler_left = stack_left();
    }
}

// A frame on another stack than the thread's own (a signal handler on
// sigaltstack; a fiber alike) is not measured: SIZE_MAX, never a size
// computed against the thread's bounds
TEST(DetailStackGuard, AFrameOnAnotherStackIsNotMeasured) {
    size_t inside = 0, outside = 0, after = 0;
    std::thread t([&] {
        inside = stack_left();   // the bounds read before the handler runs
        std::vector<char> other(256 * KB);
        stack_t ss{}, old{};
        ss.ss_sp = other.data();
        ss.ss_size = other.size();
        if (sigaltstack(&ss, &old) != 0) {
            return;
        }
        struct sigaction sa{}, previous{};
        sa.sa_handler = on_signal;
        sa.sa_flags = SA_ONSTACK;
        sigemptyset(&sa.sa_mask);
        sigaction(SIGUSR1, &sa, &previous);
        handler_left = 0;
        raise(SIGUSR1);
        outside = handler_left;
        sigaction(SIGUSR1, &previous, nullptr);
        sigaltstack(&old, nullptr);
        after = stack_left();
    });
    t.join();
    EXPECT_LT(inside, SIZE_MAX);
    EXPECT_EQ(outside, SIZE_MAX);
    EXPECT_LT(after, SIZE_MAX);
}
#endif
