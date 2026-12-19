//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/txt/spell/detail/registry.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/txt/spell/detail/registry.h>

#include <atomic>
#include <cstring>
#include <string_view>

namespace sgcl::inline v1::txt::detail::spell {
    Registration::Registration(const Table* table) noexcept
    : node{table, nullptr} {
        auto& h = head();
        Node* first = h.load(std::memory_order_relaxed);
        do {
            node.next = first;
        } while (!h.compare_exchange_weak(first, &node, std::memory_order_release, std::memory_order_relaxed));
    }
}

namespace sgcl::inline v1::txt::detail::spell {
    std::atomic<Node*>& head() noexcept {
        static std::atomic<Node*> list{nullptr};
        return list;
    }

    const Table* table_of(std::string_view key) noexcept {
        for (Node* n = head().load(std::memory_order_acquire); n; n = n->next) {
            if (key == n->table->key) {
                return n->table;
            }
        }
        return nullptr;
    }
}
