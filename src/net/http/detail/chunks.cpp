//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/http/detail/chunks.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/tracked_ptr.h>
#include <src/net/http/detail/chunks.h>

#include <atomic>

namespace sgcl::inline v1::net::http::detail {
    auto ChunkPool::totals() noexcept -> Totals {
        Totals t;
        for (auto& l : instance().lists) {
            t.takes += l.takes.load(std::memory_order_relaxed);
            t.hits += l.hits.load(std::memory_order_relaxed);
        }
        return t;
    }

    void ByteChunks::give_back(tracked_ptr<ByteChunk> c) noexcept {
        while (c) {
            tracked_ptr<ByteChunk> next = c->next;
            ChunkPool::give(c);
            c = next;
        }
    }
}
