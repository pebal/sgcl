//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/core/detail/keyed_hash.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/keyed_hash.h>

#include <cstddef>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::detail {
    void append_key_part(std::string& key, std::string_view part) {
        char digits[20];
        size_t n = 0;
        size_t v = part.size();
        do {
            digits[n++] = char('0' + v % 10);
            v /= 10;
        } while (v);
        while (n) {
            key += digits[--n];
        }
        key += ':';
        key.append(part.data(), part.size());
    }

    std::string compose_key(std::initializer_list<std::string_view> parts) {
        size_t bytes = 0;
        for (std::string_view p : parts) {
            bytes += p.size() + 21;
        }
        std::string key;
        key.reserve(bytes);
        for (std::string_view p : parts) {
            append_key_part(key, p);
        }
        return key;
    }

    KeyIndex::KeyIndex(const KeyIndex& other)
    : _count(other._count)
    , _table(other._table) {
        _copy_inline(other);
    }

    KeyIndex& KeyIndex::operator=(const KeyIndex& other) {
        if (this != &other) {
            _table = other._table;
            _count = other._count;
            _copy_inline(other);
        }
        return *this;
    }

    KeyIndex::KeyIndex(KeyIndex&& other) noexcept
    : _count(other._count)
    , _table(std::move(other._table)) {
        _copy_inline(other);
        other._table.clear();
        other._count = 0;
    }

    KeyIndex& KeyIndex::operator=(KeyIndex&& other) noexcept {
        if (this != &other) {
            _table = std::move(other._table);
            _count = other._count;
            _copy_inline(other);
            other._table.clear();
            other._count = 0;
        }
        return *this;
    }

    auto KeyIndex::insert(std::string_view key, size_t value) -> Insert {
        if (_table.empty()) {
            for (size_t i = 0; i < _count; ++i) {
                if (_inline[i].key == key) {
                    return {_inline[i].value, false};
                }
            }
            if (_count < Inline) {
                _inline[_count++] = {key, value};
                return {value, true};
            }
            _table.reserve(Inline * 2);   // the 17th key: the scanned ones into the table
            for (const Entry& e : _inline) {
                _table.emplace(e.key, e.value);
            }
        }
        auto [it, inserted] = _table.emplace(key, value);
        _count += inserted;
        return {it->second, inserted};
    }

    void KeyIndex::_copy_inline(const KeyIndex& other) noexcept {
        if (other._count <= Inline) {
            for (size_t i = 0; i < other._count; ++i) {
                _inline[i] = other._inline[i];
            }
        }
    }
}
