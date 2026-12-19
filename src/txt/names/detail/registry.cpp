//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/txt/names/detail/registry.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/txt/detail/cldr.h>
#include <sgcl/txt/names/detail/registry.h>

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::txt::detail::names {
    Registration::Registration(const Table* table) noexcept
    : node{table, nullptr} {
        auto& h = head();
        Node* first = h.load(std::memory_order_relaxed);
        do {
            node.next = first;
        } while (!h.compare_exchange_weak(first, &node, std::memory_order_release, std::memory_order_relaxed));
    }

    uint32_t find_key(const Packed& keys, uint32_t n, uint32_t key) noexcept {
        uint32_t lo = 0, count = n;
        while (count > 0) {
            uint32_t half = count / 2;
            if (keys[lo + half] < key) {
                lo += half + 1;
                count -= half + 1;
            } else {
                count = half;
            }
        }
        return lo < n && keys[lo] == key ? lo : n;
    }
}

namespace sgcl::inline v1::txt::detail::names {
    std::atomic<Node*>& head() noexcept {
        static std::atomic<Node*> list{nullptr};
        return list;
    }

    const Table* table_of(uint64_t key) noexcept {
        for (Node* n = head().load(std::memory_order_acquire); n; n = n->next) {
            if (n->table->locale == key) {
                return n->table;
            }
        }
        return nullptr;
    }

    uint32_t find_key(const uint64_t* keys, uint32_t n, uint64_t key) noexcept {
        size_t i = n ? cldr::lower_bound(keys, n, key) : 0;
        return i < n && keys[i] == key ? uint32_t(i) : n;
    }
}
