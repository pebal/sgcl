//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <src/encoding/detail/graph_given.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>

namespace sgcl::inline v1::encoding::detail {
    // Addresses of one run, never input
    size_t GraphGiven::_slot(const void* at, const void* of) const noexcept {
        uint64_t h = uint64_t(reinterpret_cast<uintptr_t>(at)) * 0x9E3779B97F4A7C15ull + uint64_t(reinterpret_cast<uintptr_t>(of));
        h ^= h >> 32;
        h *= 0x9E3779B97F4A7C15ull;
        size_t i = size_t(h >> 32) & (_cap - 1);
        while (_slots[i].at && (_slots[i].at != at || _slots[i].of != of)) {
            i = (i + 1) & (_cap - 1);
        }
        return i;
    }

    auto GraphGiven::find(const void* at, const void* of) const noexcept -> const Slot* {
        if (!_n) {
            return nullptr;
        }
        const Slot& s = _slots[_slot(at, of)];
        return s.at ? &s : nullptr;
    }

    void GraphGiven::add(const void* at, const void* of, const void* value, size_t count) {
        if ((_n + 1) * 4 > _cap * 3) {
            const size_t old = _cap;
            std::unique_ptr<Slot[]> slots = std::move(_slots);
            _cap = old ? old * 2 : 16;
            _slots = std::make_unique<Slot[]>(_cap);
            for (size_t i = 0; i < old; ++i) {
                if (slots[i].at) {
                    _slots[_slot(slots[i].at, slots[i].of)] = slots[i];
                }
            }
        }
        Slot& s = _slots[_slot(at, of)];
        _n += !s.at;
        s = Slot{at, of, value, count};
    }

    const void** GraphGiven::list(const void* at, const void* of, size_t n) {
        _lists.push_back(std::make_unique<const void*[]>(n));
        const void** const places = _lists.back().get();
        add(at, of, places, n);
        return places;
    }
}
