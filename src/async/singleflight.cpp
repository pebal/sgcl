//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/async/singleflight.h that are no templates and no hot
// path (DESIGN 570, 572), and its test hook: one definition, in the library (RULES 5)
#include <sgcl/async/singleflight.h>
#include <sgcl/core/dynamic_array.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>

#include <atomic>
#include <cstddef>
#include <utility>

namespace sgcl::inline v1::async::detail {
    constinit std::atomic<void (*)()> flight_room_test_hook = {nullptr};

    void FlightShard::regrow(dynamic_array<tracked_ptr<FlightCall>>& grown) noexcept {
        for (auto& head : buckets) {
            while (head) {
                tracked_ptr<FlightCall> m = head;
                head = m->next;
                tracked_ptr<FlightCall>& to = grown[(m->hash >> 8) & (grown.size() - 1)];
                m->next = to;
                to = std::move(m);
            }
        }
        swap(buckets, grown);
    }

    dynamic_array<tracked_ptr<FlightCall>> flight_buckets(size_t n) {
        if (auto hook = flight_room_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
            hook();
        }
        return dynamic_array<tracked_ptr<FlightCall>>(n);
    }

    size_t FlightAccess::calls(const singleflight& f) noexcept {
        size_t n = 0;
        for (FlightShard& sh : f._s->shards) {
            sh.lock();
            n += sh.count;
            sh.unlock();
        }
        return n;
    }

    tracked_ptr<FlightCall> FlightAccess::call(const singleflight& f, const string& key) noexcept {
        const size_t h = flight_hash(key);
        FlightShard& sh = f._s->shard(h);
        sh.lock();
        tracked_ptr<FlightCall> c(sh.find(key, h));   // linked: the bucket holds it under the lock, as flight_join takes it
        sh.unlock();
        return c;
    }
}
