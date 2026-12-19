//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/crypto/secure_zero.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <type_traits>

#if !defined(_WIN32)
#include <cerrno>
#include <pthread.h>
#include <time.h>
#include <unistd.h>
#if defined(__APPLE__) || defined(__linux__)
#include <sys/random.h>
#endif
#if defined(__linux__)
#include <new>
#include <sys/mman.h>
#endif
#endif

// The generator behind crypto::random: ChaCha20 in user space, a state per
// thread, seeded from the operating system's generator (getentropy,
// BCryptGenRandom) and reseeded from it.
//
// Fast key erasure (D. J. Bernstein, "Fast-key-erasure random-number
// generators", 2017; the shape of BoringSSL's and of Go's runtime
// generators): a refill runs ChaCha20 under the thread's key for nine
// blocks (576 bytes, one step of the NEON path), the first 32 bytes become
// the next key at once and the other 544 are given out, each byte zeroed
// in the buffer as it is given. The key that made them is gone before the
// first byte leaves, so a state read later (a core dump, a thread's memory
// after an exploit) tells nothing of what was given before. A request over
// 1 KiB takes a one-time key of 32 bytes from the buffer for each piece of
// it and fills the piece's output under that key directly, the key zeroed
// after it (DESIGN 957, src/crypto/detail/drbg_aes.h): with AES-256-CTR on
// the processor's AES instructions where cpu.h's gate says they are there,
// pieces of at most 64 KiB; with ChaCha20 elsewhere (and under
// SGCL_CRYPTO_PORTABLE), pieces of at most 256 GiB.
//
// The nonce is 0 and the block counter starts at 0 for every key. That is
// safe ONLY because no key is ever used twice: the thread's key is
// replaced at every refill (the erasure above) and a large request's key
// is used for that piece alone. Whoever "saves" the erasure, or keeps a
// key across refills or pieces to spare a block or a key schedule, makes
// the generator repeat its output: the erasure is the security of this
// file, not a cost of it.
//
// Reseeded from the system after 1 MiB given or 60 s since the last seed,
// both checked at a refill (when the buffer is empty, never on a call's
// fast path), the bytes also before a request over 1 KiB takes its key
// (each piece of it): a reseed there drops the rest of the buffer and
// refills it under the reseeded key, which the piece's key comes from, and
// a piece that takes the count past the limit drops the rest of the buffer
// too. So under one seed less than 1 MiB plus the larger of 544 bytes and
// one piece of a request over 1 KiB with its key are given (DESIGN 945). A
// piece's key comes whole from one buffer: with fewer than 32 bytes left
// the rest is dropped and the buffer refilled first, through the checks.
// The fresh 32 bytes are XORed into the key, so that a weak source cannot
// spoil a state that is already good.
//
// After a fork the child's copy of the state is thrown away and seeded
// afresh, not reseeded: the owner word, the id of the process the states
// belong to, compared with the thread's on every call (one relaxed load; on
// Linux through the page's pointer, read with it) and set to the child's id
// by a pthread_atfork handler. On Linux the word lies in a page of its own
// marked MADV_WIPEONFORK (Linux 4.14, documented in madvise(2)): the kernel
// gives every child that page zeroed, the child of a fork that runs no
// atfork handlers too (a raw clone, syscall(SYS_fork), a sandbox's
// launcher), so not even the bytes still in the buffer are given twice.
// Elsewhere (macOS, which has no wipe-on-fork memory and whose fork runs
// the atfork handlers; a Linux kernel before 4.14) such a child is caught
// by the process id, compared at every refill and before every request
// over 1 KiB takes its one-time key: it may give, in requests of 1 KiB or
// less before its first refill, up to 543 bytes its parent gives too. The
// clock counts time asleep (CLOCK_MONOTONIC on macOS, CLOCK_BOOTTIME on
// Linux), so a machine woken, or a virtual machine restored, after a minute
// reseeds at its next refill.
//
// The state lives in the thread's own storage, never in managed memory,
// and is zeroed when the thread ends; a call after that (from the
// destructor of another thread_local) takes its bytes from the system
// directly. Not async-signal-safe: a signal handler that asks for random
// bytes while its thread is inside fill() would take them from the same
// position.
namespace sgcl::inline v1::crypto::detail {
    [[noreturn]] SGCL_API void no_entropy() noexcept;

    // n bytes from the operating system's generator
    SGCL_API void system_random(unsigned char* p, size_t n) noexcept;

    inline constexpr size_t drbg_buffer_size = 576;            // nine ChaCha20 blocks
    inline constexpr size_t drbg_key_size = 32;
    inline constexpr size_t drbg_large = 1024;                 // a request over this: a key of its own
    inline constexpr uint64_t drbg_reseed_bytes = uint64_t(1) << 20;
    inline constexpr uint64_t drbg_reseed_ns = uint64_t(60) * 1000000000u;

    // Nanoseconds on a clock that counts time asleep; on Windows the system's
    // tick count, read in drbg.cpp, so that no SDK header stands in sgcl/
#if defined(_WIN32)
    SGCL_API uint64_t drbg_system_clock() noexcept;
#else
    SGCL_INLINE_HOT uint64_t drbg_system_clock() noexcept {
        timespec t{};
#if defined(__linux__)
        ::clock_gettime(CLOCK_BOOTTIME, &t);
#else
        ::clock_gettime(CLOCK_MONOTONIC, &t);
#endif
        return uint64_t(t.tv_sec) * 1000000000u + uint64_t(t.tv_nsec);
    }
#endif

    SGCL_INLINE_HOT int drbg_pid() noexcept {
#if defined(_WIN32)
        return 0;
#else
        return int(::getpid());
#endif
    }

    // For the tests: the clock the reseed by time reads, and a function
    // the end of a thread calls with its state once it is zeroed
    SGCL_API extern constinit uint64_t (*drbg_clock)() noexcept;
    SGCL_API extern constinit void (*drbg_on_thread_exit)(const void* state, size_t size) noexcept;

    // The owner word: the id of the process the threads' states belong to,
    // 0 in a child the kernel wiped it for, set again by the first seed
    // after that. Linux: in a page marked MADV_WIPEONFORK, mapped at the
    // process's first seed (before any state is seeded, so a seeded state
    // finds it there); where the mapping or the advice fails (an old
    // kernel), the word is the plain one below and the atfork handler
    // alone keeps it. Elsewhere the plain word
    SGCL_API extern constinit std::atomic<uint64_t> drbg_owner_word;
#if defined(__linux__)
#if defined(MADV_WIPEONFORK)
    inline constexpr int drbg_madv_wipeonfork = MADV_WIPEONFORK;
#else
    inline constexpr int drbg_madv_wipeonfork = 18;   // MADV_WIPEONFORK of <linux/mman.h> (older C libraries lack it)
#endif
    SGCL_API extern constinit std::atomic<uint64_t>* drbg_owner_page;

    SGCL_INLINE_HOT std::atomic<uint64_t>& drbg_owner() noexcept {
        return *drbg_owner_page;
    }

    SGCL_API void drbg_map_owner() noexcept;
#else
    SGCL_INLINE_HOT std::atomic<uint64_t>& drbg_owner() noexcept {
        return drbg_owner_word;
    }
#endif

    // A thread's generator. Rule 1: no tracked word lives in thread
    // storage, which the collector does not scan; the state is bytes and
    // counters only, trivially copyable and trivially destructible (a
    // tracked_ptr or a handle in it would fail both assertions below), so
    // that it needs neither a constructor run nor a destructor registered
    // on the fast path, and a call after the thread's wiper ran reads
    // memory that is still there.
    struct DrbgState {
        enum : uint8_t { fresh, seeded, dead };

        // lint-rules-grep: ok the keystream aligned to the 64-byte ChaCha20 block the SIMD path stores, in a thread's own storage: no line is shared between threads, nothing to pad to the cache line
        alignas(64) unsigned char buffer[drbg_buffer_size] = {};   // [pos, 576): keystream not given; the rest zeros
        unsigned char key[drbg_key_size] = {};
        uint32_t pos = drbg_buffer_size;
        uint8_t status = fresh;
        int pid = 0;
        uint64_t owner = 0;             // drbg_owner() at the last seed
        uint64_t given = 0;             // bytes since the last seed or reseed
        uint64_t seeded_at = 0;         // drbg_clock() then
        uint64_t reseeds = 0;           // for the tests: seeds and reseeds so far
    };

    static_assert(std::is_trivially_copyable_v<DrbgState>, "the generator's state must hold no tracked word (Rule 1)");
    static_assert(std::is_trivially_destructible_v<DrbgState>, "the generator's state must outlive its wiper without a destructor of its own");

    inline constinit thread_local DrbgState drbg_state SGCL_VISIBLE {};   // one per process and thread (core/detail/os.h: SGCL_VISIBLE)

    // Zeroes the thread's state when the thread ends; armed at the thread's
    // first seed (the only access that registers its destructor)
    struct DrbgWiper {
        bool armed = false;

        SGCL_INLINE_HOT ~DrbgWiper() {
            DrbgState& s = drbg_state;
            secure_zero(&s, sizeof s);
            s.status = DrbgState::dead;
            if (auto hook = drbg_on_thread_exit) {
                hook(&s, sizeof s);
            }
        }
    };

    inline thread_local DrbgWiper drbg_wiper SGCL_VISIBLE;   // core/detail/os.h: SGCL_VISIBLE

    // 576 bytes of keystream under the key into the buffer (all zeros by
    // then: every byte given was zeroed), the first 32 the next key
    SGCL_API void drbg_refill_now(DrbgState& s) noexcept;

    // The owner word for a seed: the process's id, written first where a
    // fork the kernel wiped the word for left it 0
    SGCL_API uint64_t drbg_claim() noexcept;

    // A new state from the system: the first of a thread, or after a fork
    SGCL_API void drbg_seed(DrbgState& s) noexcept;

    // In the child of a fork that runs the atfork handlers: the word made
    // the child's, so that every state copied from the parent differs
    SGCL_INLINE_HOT void drbg_after_fork() noexcept {
        drbg_owner().store(uint64_t(uint32_t(drbg_pid())) + 1, std::memory_order_relaxed);
    }

    // The slow path of a call: a thread's first, the first after a fork,
    // or one after the thread's end; false for the last (the caller takes
    // the system's bytes)
    SGCL_API bool drbg_prepare(DrbgState& s) noexcept;

    // An empty buffer refilled, reseeded first when the bytes or the time
    // say so, seeded afresh when the process is not the one that seeded it
    SGCL_API void drbg_refill(DrbgState& s) noexcept;

    // n bytes from the buffer, refilled as it empties
    inline void drbg_take(DrbgState& s, unsigned char* out, size_t n) noexcept {
        while (n != 0) {
            if (s.pos == drbg_buffer_size) {
                drbg_refill(s);
            }
            const size_t take = std::min<size_t>(n, drbg_buffer_size - s.pos);
            sgcl::detail::copy_bytes(out, s.buffer + s.pos, take);
            secure_zero(s.buffer + s.pos, take);
            s.pos += uint32_t(take);
            s.given += take;
            out += take;
            n -= take;
        }
    }

    // A large request: in pieces, each under a one-time key from the
    // buffer, AES-256-CTR (pieces of 64 KiB) or ChaCha20 (pieces of 256 GiB,
    // where its counter would wrap) under it into out (drbg_aes.h)
    SGCL_API void drbg_large_fill(DrbgState& s, unsigned char* out, size_t n) noexcept;

    SGCL_INLINE_HOT void drbg_fill(unsigned char* out, size_t n) noexcept {
        DrbgState& s = drbg_state;
        if (s.status != DrbgState::seeded || s.owner != drbg_owner().load(std::memory_order_relaxed)) [[unlikely]] {
            if (!drbg_prepare(s)) {
                system_random(out, n);
                return;
            }
        }
        if (n > drbg_large) {
            drbg_large_fill(s, out, n);
        } else {
            drbg_take(s, out, n);
        }
    }
}
