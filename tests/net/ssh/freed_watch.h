//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The freed-block watch of the ssh tests (RULES §13 point 3, DESIGN 1040):
// every block the program's operator delete frees while the watch is armed,
// on every thread, searched for byte patterns (a key's bytes, their base64,
// a password as it travels). The probe runs inside operator delete
// (tests/common/memory_meter_new.cpp): static storage, nothing allocated,
// no lock. Its counters lie on cache lines of their own (RULES §6): every
// thread's free writes them while armed.
#pragma once

#include <sgcl/core/detail/settings.h>
#include <tests/common/memory_meter_internal.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <thread>

namespace sgcl_ssh_test {
    struct FreedPatterns {
        static constexpr size_t max_patterns = 512;
        static constexpr size_t max_length = 64;
        unsigned char bytes[max_patterns][max_length];
        size_t length[max_patterns];
        bool masked[max_patterns];   // a signature of add_masked: matched as XOR of bytes 4 apart
        size_t count = 0;
        size_t min_block = 0;   // blocks smaller than this not looked at (a test watching one kind of block)

        // One pattern, cut to max_length; ignored past max_patterns (asserted
        // by the test through full())
        void add(const void* p, size_t n) noexcept {
            if (count == max_patterns || n == 0) {
                return;
            }
            n = n < max_length ? n : max_length;
            std::memcpy(bytes[count], p, n);
            masked[count] = false;
            length[count++] = n;
        }

        // A secret as a WebSocket client sends it, masked with a key the
        // test cannot know beforehand (RFC 6455 §5.3: byte i XOR key[i % 4]):
        // the XOR of each byte with the one 4 after it is the same in the
        // masked and the plain copy, whatever the key and the alignment, so
        // the signature of n bytes (n - 4 XORs) finds either. Cut to
        // max_length XORs
        void add_masked(const void* p, size_t n) noexcept {
            if (count == max_patterns || n <= 4) {
                return;
            }
            const auto* b = static_cast<const unsigned char*>(p);
            size_t k = n - 4 < max_length ? n - 4 : max_length;
            for (size_t i = 0; i < k; ++i) {
                bytes[count][i] = static_cast<unsigned char>(b[i] ^ b[i + 4]);
            }
            masked[count] = true;
            length[count++] = k;
        }

        void add(std::string_view s) noexcept {
            add(s.data(), s.size());
        }

        // Windows of `width` bytes of a secret, every `step`: a copy of a
        // part of it is found as well as a whole one
        void add_windows(const void* p, size_t n, size_t width, size_t step) noexcept {
            const auto* b = static_cast<const unsigned char*>(p);
            if (n <= width) {
                add(b, n);
                return;
            }
            for (size_t at = 0; at + width <= n; at += step) {
                add(b + at, width);
            }
            add(b + n - width, width);
        }

        bool full() const noexcept {
            return count == max_patterns;
        }

        // The first pattern the block holds, or max_patterns
        size_t in(const unsigned char* p, size_t n) const noexcept {
            for (size_t i = 0; i < count; ++i) {
                if (masked[i]) {
                    if (n >= length[i] + 4 && masked_in(p, n, bytes[i], length[i])) {
                        return i;
                    }
                } else if (n >= length[i] && ::memmem(p, n, bytes[i], length[i]) != nullptr) {
                    return i;
                }
            }
            return max_patterns;
        }

        static bool masked_in(const unsigned char* p, size_t n, const unsigned char* sig, size_t k) noexcept {
            for (size_t at = 0; at + k + 4 <= n; ++at) {
                size_t i = 0;
                while (i < k && static_cast<unsigned char>(p[at + i] ^ p[at + i + 4]) == sig[i]) {
                    ++i;
                }
                if (i == k) {
                    return true;
                }
            }
            return false;
        }
    };

    struct FreedWatchState {
        struct alignas(sgcl::config::cache_line_size) Flag {
            std::atomic<bool> value{false};
        };
        struct alignas(sgcl::config::cache_line_size) Count {
            std::atomic<size_t> value{0};
        };
        Flag armed;
        Count inside;
        Count blocks;
        Count seen;
        Count last_size;      // the last block found: its size and its pattern (a failure's message)
        Count last_pattern;
        FreedPatterns patterns;
    };

    inline FreedWatchState& freed_watch_state() noexcept {
        static FreedWatchState s;
        return s;
    }

    // A store of armed and a load of inside on one side, the other way round
    // on the probe's (seq_cst both): after stop() no probe reads the patterns
    // (RULES pitfall 23)
    inline void freed_watch_probe(const void* p, size_t n) noexcept {
        FreedWatchState& f = freed_watch_state();
        f.inside.value.fetch_add(1, std::memory_order_seq_cst);
        if (f.armed.value.load(std::memory_order_seq_cst) && n >= f.patterns.min_block) {
            f.seen.value.fetch_add(1, std::memory_order_relaxed);
            const size_t i = f.patterns.in(static_cast<const unsigned char*>(p), n);
            if (i != FreedPatterns::max_patterns) {
                f.blocks.value.fetch_add(1, std::memory_order_relaxed);
                f.last_size.value.store(n, std::memory_order_relaxed);
                f.last_pattern.value.store(i, std::memory_order_relaxed);
            }
        }
        f.inside.value.fetch_sub(1, std::memory_order_seq_cst);
    }

    struct FreedWatch {
        explicit FreedWatch(const FreedPatterns& patterns) noexcept {
            FreedWatchState& f = freed_watch_state();
            f.patterns = patterns;
            f.blocks.value.store(0);
            f.seen.value.store(0);
            memory_meter_detail::free_probe().store(freed_watch_probe, std::memory_order_release);
            f.armed.value.store(true, std::memory_order_seq_cst);
        }

        FreedWatch(const FreedWatch&) = delete;
        FreedWatch& operator=(const FreedWatch&) = delete;

        ~FreedWatch() {
            stop();
            memory_meter_detail::free_probe().store(nullptr, std::memory_order_release);
        }

        void stop() noexcept {
            FreedWatchState& f = freed_watch_state();
            f.armed.value.store(false, std::memory_order_seq_cst);
            while (f.inside.value.load(std::memory_order_seq_cst) != 0) {
                std::this_thread::yield();
            }
        }

        // The freed blocks that held a pattern, and every block freed while armed
        static size_t blocks() noexcept {
            return freed_watch_state().blocks.value.load();
        }

        static size_t seen() noexcept {
            return freed_watch_state().seen.value.load();
        }

        // The last block found, for a failure's message: "<size> B, pattern <i>"
        static std::string last() {
            return std::to_string(freed_watch_state().last_size.value.load()) + " B, pattern " + std::to_string(freed_watch_state().last_pattern.value.load());
        }
    };

    // Whether the probe sees this program's frees (not under a sanitizer,
    // nor on Windows): a block of its own, freed with a canary
    inline bool freed_watch_works() {
        static const char canary[] = "freed-watch canary 0123456789";
        FreedPatterns p;
        p.add(std::string_view(canary));
        FreedWatch w(p);
        void* block = ::operator new(64);
        auto* volatile b = static_cast<volatile unsigned char*>(block);
        for (size_t i = 0; i < sizeof canary - 1; ++i) {
            b[i] = static_cast<unsigned char>(canary[i]);
        }
        ::operator delete(block);
        w.stop();
        return FreedWatch::blocks() == 1;
    }
}
