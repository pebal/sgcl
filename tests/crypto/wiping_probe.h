//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A test's probe on one of crypto's wiping hooks
// (crypto::detail::WipingPolicy::probe, the blocks of secret_bytes and
// secret_text; crypto::detail::ZeroedBytes::probe, src/crypto/detail/
// owned_bytes.h), shared by the tests that set them (DESIGN 1126).
//
// A hook calls the probe on the thread that lets a block go: the test's own,
// or a collector's thread whose sweep destroys an object holding a secret.
// So a probe's record and the test's reads of it take one lock (lock()),
// and the hook itself is an atomic, stored here and loaded by the library,
// relaxed. A Hold installs the probe for its life: it first lets the
// collector finish (force_collect(true): at least two cycles, every sweep
// begun before it ended), so that no sweep of an earlier test's objects
// shows this test's probe a block, then clears what the probe recorded under
// the lock, then stores the probe; its destructor stores null (pitfall 17:
// nothing left behind for the next test). A sweep that loaded the probe just
// before the null store may still record once after it: under the lock, into
// the test's own record, which the next Hold clears after its collection.
#pragma once

#include <sgcl/core/collector.h>
#include <sgcl/crypto/secure_zero.h>

#include <atomic>
#include <cstddef>
#include <mutex>

namespace wiping_probe {
    using Probe = void (*)(const void* block, size_t n) noexcept;
    using Hook = std::atomic<Probe>;

    // The lock of the probes' records: taken by a record, wherever it runs,
    // and by the test's reads of what was recorded
    inline std::mutex& lock() noexcept {
        static std::mutex m;
        return m;
    }

    // A copy of what was recorded, read under the lock
    template<class T>
    T read(const T& recorded) {
        const std::lock_guard<std::mutex> g(lock());
        return recorded;
    }

    // probe installed on hook for the guard's life; clear() empties what it
    // records, under the lock, after the collector's earlier sweeps ended
    class Hold {
    public:
        template<class Clear>
        Hold(Hook& hook, Probe probe, Clear clear)
        : _hook(hook) {
            sgcl::collector::force_collect(true);
            {
                const std::lock_guard<std::mutex> g(lock());
                clear();
            }
            _hook.store(probe, std::memory_order_relaxed);
        }

        Hold(const Hold&) = delete;
        Hold& operator=(const Hold&) = delete;

        ~Hold() {
            _hook.store(nullptr, std::memory_order_relaxed);
        }

    private:
        Hook& _hook;
    };
}
