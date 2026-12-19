//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/keyed_hash.h>

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace sgcl::inline v1::encoding::detail {
    // The entries of a parse found by their names (a configuration's keys):
    // a slot holds an entry's index alone, 4 bytes, and the name is read
    // from the entry it indexes (a view of the input, or of the entry's own
    // string), so that no name is copied into the index. Open addressing,
    // linear probing, at most half full, doubling; the names are the
    // input's, hashed by KeyedHash. A hash table node with a copy of the
    // key was 48 bytes and the key's characters a line.
    class ViewIndex {
    public:
        static constexpr uint32_t None = UINT32_MAX;

        // The index whose name is `name` (key_of(index) gives an index's),
        // None when there is none
        template<class KeyOf>
        uint32_t find(std::string_view name, KeyOf&& key_of) const noexcept {
            if (_slots.empty()) {
                return None;
            }
            const size_t mask = _slots.size() - 1;
            for (size_t k = sgcl::detail::KeyedHash{}(name) & mask;; k = (k + 1) & mask) {
                const uint32_t i = _slots[k];
                if (i == None || key_of(i) == name) {
                    return i;
                }
            }
        }

        // `index`, whose name key_of(index) gives and which find did not
        // find, added
        template<class KeyOf>
        void add(uint32_t index, KeyOf&& key_of) {
            if (2 * (_count + 1) > _slots.size()) {
                std::vector<uint32_t> old;
                old.swap(_slots);
                _slots.assign(old.empty() ? 16 : 2 * old.size(), None);
                for (const uint32_t i : old) {
                    if (i != None) {
                        _place(i, key_of(i));
                    }
                }
            }
            _place(index, key_of(index));
            ++_count;
        }

    private:
        void _place(uint32_t index, std::string_view name) noexcept {
            const size_t mask = _slots.size() - 1;
            size_t k = sgcl::detail::KeyedHash{}(name) & mask;
            while (_slots[k] != None) {
                k = (k + 1) & mask;
            }
            _slots[k] = index;
        }

        std::vector<uint32_t> _slots;
        size_t _count = 0;
    };
}
