//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/hash_bytes.h>
#include <sgcl/core/detail/os.h>

#include <bit>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <limits>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>

// Keys chosen by the input (DESIGN 540, the audit's groups (g), (c) and (f1)):
//
// - KeyedHash: the hash for a std::unordered_* table whose keys come from
//   outside (the names of a TOML table, the keys of a JSON object, a nonce):
//   the per-process keyed hash sgcl::string uses (hash_bytes.h), so that
//   which keys share a bucket is not known outside the process. std::hash
//   of a string is the same in every process, and its collisions can be
//   made in advance (HashDoS). Transparent: a table of std::string keys
//   is searched with a string_view (the string family only: a table of
//   integers is searched with its own type). Integers and doubles are
//   hashed with the key too. A structural hash (of a map, a set) combines
//   its parts with KeyedHash::combine(key_hash, value_hash), never
//   31·k + v, whose collisions follow from the arithmetic. Every NaN hashes
//   alike and no NaN equals another, so a table of doubles from input
//   keeps NaN out (n NaNs in one bucket are n² comparisons).
//
//       std::unordered_map<std::string, size_t, KeyedHash, std::equal_to<>> index;
//
// - KeyIndex: a key's position, for the duplicate checks and lookups of a
//   parser that reads keys from its input (the members of an object, the
//   entries of a map): a scan of the first 16, which costs no allocation
//   and is the fastest for the usual few, then a table under KeyedHash, so
//   that n keys cost O(n) and not O(n²) (the threshold of 16 is the one
//   protobuf.h and plist.h use). The keys are views: the bytes they point
//   to stay alive and unmoved while the index is used (a temporary
//   std::string is refused at compile time). About 430 bytes on the
//   stack: a recursion that holds one per level counts it in its frame
//   (depth_budget, src/core/detail/depth_guard.h).
//
// - compose_key: a key made of several parts, each written with its length
//   before it, so that two lists of parts give one key only when they are
//   the same parts ("a\0b" + "c" and "a" + "b\0c" are two keys). For the
//   keys of caches and registries that join a name, a host, a user (the
//   audit's group f1: a TLS session cache, a zone registry, a keyring).
namespace sgcl::inline v1::detail {
    struct KeyedHash {
        using is_transparent = void;

        SGCL_INLINE_HOT size_t operator()(std::string_view s) const noexcept {
            return size_t(hash_bytes(s.data(), s.size()));
        }

        SGCL_INLINE_HOT size_t operator()(const std::string& s) const noexcept {
            return size_t(hash_bytes(s.data(), s.size()));
        }

        SGCL_INLINE_HOT size_t operator()(const char* s) const noexcept {
            return operator()(std::string_view(s));
        }

        // An integer (and an enumeration): its eight bytes through the
        // keyed hash, so that the keys of one bucket are not known
        template<class T>
            requires (std::is_integral_v<T> || std::is_enum_v<T>)
        SGCL_INLINE_HOT size_t operator()(T v) const noexcept {
            static_assert(sizeof(T) <= 8, "KeyedHash: an integer of at most 64 bits");
            const uint64_t w = uint64_t(v);
            return size_t(hash_bytes(&w, sizeof w));
        }

        // A double: -0.0 as 0.0 (they compare equal), every NaN as one
        SGCL_INLINE_HOT size_t operator()(double v) const noexcept {
            const double d = v == 0.0 ? 0.0 : v != v ? std::numeric_limits<double>::quiet_NaN() : v;
            return operator()(std::bit_cast<uint64_t>(d));
        }

        // The hash of a pair of a structural hash (a key and its value in
        // a map): the value's hash mixed before the key's goes in, so that
        // (a, b) and (b, a) differ and no arithmetic gives a collision.
        // Summed over the entries of an unordered map (xor only where the
        // entries are unique: two equal pairs xor to nothing).
        SGCL_INLINE_HOT static size_t combine(uint64_t key_hash, uint64_t value_hash) noexcept {
            KeyedHash h;
            return h(key_hash ^ uint64_t(h(value_hash)));
        }
    };

    class KeyIndex {
    public:
        static constexpr size_t Inline = 16;    // the keys scanned before the table is made

        struct Insert {
            size_t value;       // the value under the key: the one given, or the one found
            bool inserted;      // whether the key was new
        };

        KeyIndex() noexcept = default;

        SGCL_API KeyIndex(const KeyIndex& other);

        SGCL_API KeyIndex& operator=(const KeyIndex& other);

        // The moved-from index is empty
        SGCL_API KeyIndex(KeyIndex&& other) noexcept;

        SGCL_API KeyIndex& operator=(KeyIndex&& other) noexcept;

        // `value` put under `key` when the key is new; the value it has
        // when it is not (nothing changes then)
        SGCL_API Insert insert(std::string_view key, size_t value);

        Insert insert(const char* key, size_t value) {
            return insert(std::string_view(key), value);
        }

        // A view of a temporary would dangle as soon as the call returns
        Insert insert(std::string&&, size_t) = delete;

        // The value under `key`, null when there is none; valid until the
        // next insert or clear
        SGCL_INLINE_HOT const size_t* find(std::string_view key) const noexcept {
            if (_table.empty()) {
                for (size_t i = 0; i < _count; ++i) {
                    if (_inline[i].key == key) {
                        return &_inline[i].value;
                    }
                }
                return nullptr;
            }
            auto it = _table.find(key);
            return it == _table.end() ? nullptr : &it->second;
        }

        SGCL_INLINE_HOT bool contains(std::string_view key) const noexcept {
            return find(key) != nullptr;
        }

        SGCL_INLINE_HOT size_t size() const noexcept {
            return _count;
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return _count == 0;
        }

        // Every key gone; the table's buckets kept for the next use
        SGCL_INLINE_HOT void clear() noexcept {
            _table.clear();
            _count = 0;
        }

    private:
        struct Entry {
            std::string_view key;
            size_t value;
        };

        // The entries [0, _count) of the scan while the table is empty;
        // only those are read or copied. The form is told by the count
        // (at most Inline while scanned, more once the table holds every
        // key), not by the table: a move has emptied the other's table
        // before this runs, and its count of 17 or more would read and
        // write past the 16 entries
        SGCL_API void _copy_inline(const KeyIndex& other) noexcept;

        Entry _inline[Inline];
        size_t _count = 0;
        std::unordered_map<std::string_view, size_t, KeyedHash, std::equal_to<>> _table;
    };

    // One part of a composed key appended to `key`: its length in decimal,
    // a ':' and its bytes (a netstring without the trailing comma)
    SGCL_API void append_key_part(std::string& key, std::string_view part);

    // The key of the parts, each with its length before it:
    // compose_key({"T", name, bytes})
    SGCL_API std::string compose_key(std::initializer_list<std::string_view> parts);
}
