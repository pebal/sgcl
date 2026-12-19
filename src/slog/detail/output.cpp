//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/slog/detail/output.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/slog/detail/output.h>
#if SGCL_SIMULATION
#include <src/sim/hooks.h>
#endif
#include <sgcl/async/scheduler.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/park.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/root_ptr.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/writer.h>
#include <sgcl/slog/level.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <vector>

namespace sgcl::inline v1::slog::detail {
    Waiting* waiting() noexcept {
        static Waiting* lists = new Waiting[Slots];
        return lists;
    }

    constinit std::atomic<bool> collector_pending = {false};

    constinit std::atomic<void (*)() noexcept> collector_drain = {nullptr};

    void install_batch_hooks() noexcept {
        static std::once_flag once;
        std::call_once(once, [] {
            (void)waiting();
            async::detail::worker_idle_hook.store(&worker_idle, std::memory_order_relaxed);
            std::atexit([] { write_all_waiting(); });
            std::at_quick_exit([] { write_all_waiting(); });
        });
    }

    Output::Output(Format f, const io::writer& w, bool batch) noexcept
    : format(f), writer(w), buffered(batch) {
        if (buffered) {
            slots = new Slot[Slots];
            install_batch_hooks();
        }
    }

    Output::~Output() {
        if (slots) {
            for (unsigned i = 0; i < Slots; ++i) {
                std::free(slots[i].data);
            }
            delete[] slots;
        }
    }
}

namespace sgcl::inline v1::slog::detail {
    SGCL_NOINLINE void SlotLock::_contended() noexcept {
        while (_s.exchange(2, std::memory_order_acquire) != 0) {
            sgcl::detail::parked([&] { _s.wait(2, std::memory_order_relaxed); });
        }
    }

    void Output::drain_quietly(Slot& s) noexcept {
        const uint32_t lines = s.records;
        try {
            drain(s);
        } catch (...) {
            dropped.fetch_add(lines, std::memory_order_relaxed);
        }
    }

    void Output::flush() {
        if (!slots) {
            return;
        }
        for (unsigned i = 0; i < Slots; ++i) {
            SlotGuard guard(slots[i]);
            drain(slots[i]);
        }
    }

    void write_waiting(unsigned slot) {
        Waiting& list = waiting()[slot];
        if (!list.any.load(std::memory_order_relaxed)) {
            return;
        }
        std::vector<root_ptr<Output>> taken;
        {
            std::lock_guard<std::mutex> g(list.lock);
            taken.swap(list.outputs);
            list.any.store(false, std::memory_order_relaxed);
        }
        for (auto& p : taken) {
            Output& o = *p;
            Slot& s = o.slots[slot];
            SlotGuard guard(s);
            s.listed = false;
            o.drain_quietly(s);
        }
    }

    void write_all_waiting() {
        for (unsigned i = 0; i < Slots; ++i) {
            write_waiting(i);
        }
    }
}

namespace sgcl::inline v1::slog::detail {
    void Output::batch(const tracked_ptr<Output>& self, const char* p, size_t n, slog::level l) {
#if SGCL_SIMULATION
        if (sim::detail::running()) [[unlikely]] {
            self->write_now(p, n, 1);   // written through: no worker goes idle in a run to write a batch
            return;
        }
#endif
        Output& o = *self;
        const unsigned w = Scheduler::worker_index();
        Slot& s = o.slots[w];
        SlotGuard guard(s);
        if (s.n + n > BatchSize) {
            o.drain(s);
        }
        if (n > BatchSize) {
            o.write_now(p, n, 1);
        } else {
            if (!s.data) [[unlikely]] {
                s.data = static_cast<char*>(std::malloc(BatchSize));
                if (!s.data) [[unlikely]] {
                    sgcl::detail::os::memory_refused("a batch of log lines", BatchSize);
                }
            }
            sgcl::detail::copy_bytes(s.data + s.n, p, n);
            s.n += n;
            ++s.records;
        }
        if (int(l) >= int(slog::level::warn)) {
            o.drain(s);
        } else if (s.n && !s.listed) {
            s.listed = true;
            Waiting& list = waiting()[w];
            std::lock_guard<std::mutex> g(list.lock);
            list.outputs.emplace_back(self);
            list.any.store(true, std::memory_order_relaxed);
        }
    }
}
