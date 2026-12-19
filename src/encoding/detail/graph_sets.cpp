//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <src/encoding/detail/graph_sets.h>

#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/mapper.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>

namespace sgcl::inline v1::encoding::detail {
    namespace {
        // Addresses of one run, never input
        uint64_t mixed(uint64_t h, const void* p) noexcept {
            h = (h ^ uint64_t(reinterpret_cast<uintptr_t>(p))) * 0x9E3779B97F4A7C15ull;
            return h ^ h >> 32;
        }

        // A chain is as long as the records by value an entry's view lies
        // in: the first links tell the views of one set apart
        uint64_t views_hash(const ViewLink* views) noexcept {
            uint64_t h = 0;
            for (int i = 0; views && i < 8; ++i, views = views->up) {
                h = mixed(mixed(h, views->of), views->table);
            }
            return h;
        }
    }

    auto GraphSets::_slot(const void* at, const ValueOps* ops, uint64_t views) noexcept -> Slot& {
        if (!_cap) {
            size_t i = 0;
            while (_first[i].at && (_first[i].at != at || _first[i].ops != ops || _first[i].views != views)) {   // (a free one: meet())
                ++i;
            }
            return _first[i];
        }
        size_t i = size_t(mixed(mixed(views, at), ops)) & (_cap - 1);
        while (_slots[i].at && (_slots[i].at != at || _slots[i].ops != ops || _slots[i].views != views)) {
            i = (i + 1) & (_cap - 1);
        }
        return _slots[i];
    }

    void GraphSets::_grow() {
        const size_t old = _cap;
        std::unique_ptr<Slot[]> slots = std::move(_slots);
        _cap = old ? old * 2 : 16;
        _slots = std::make_unique<Slot[]>(_cap);
        Slot* const from = old ? slots.get() : _first;
        for (size_t i = 0; i < (old ? old : First); ++i) {
            if (from[i].at) {
                _slot(from[i].at, from[i].ops, from[i].views) = std::move(from[i]);
            }
        }
    }

    auto GraphSets::meet(const void* set, const ValueOps* ops, const ViewLink* views) -> Kept* {
        const uint64_t under = views_hash(views);
        if (_cap ? (_n + 1) * 4 > _cap * 3 : _n == First) {
            _grow();
        }
        Slot& s = _slot(set, ops, under);
        if (!s.at) {
            s.at = set;
            s.ops = ops;
            s.views = under;
            ++_n;
            return nullptr;
        }
        if (!s.kept) {
            s.kept = std::make_unique<Kept>();
        }
        return s.kept.get();
    }

    void GraphSets::forget() noexcept {
        Slot* const slots = _cap ? _slots.get() : _first;
        for (size_t i = 0; i < (_cap ? _cap : First); ++i) {
            if (Kept* const k = slots[i].kept.get()) {   // (it stays: a match under way may lead to it)
                k->elements.clear();
                k->whole.reset();
            }
        }
    }
}
