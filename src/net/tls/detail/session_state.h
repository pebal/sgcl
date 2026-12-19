//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// src/net/tls/detail/session.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/core/detail/os.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <src/net/tls/detail/session.h>

#include <cstddef>
#include <cstdint>
#include <mutex>

namespace sgcl::inline v1::net::tls::detail {
    struct SessionCacheState {
        static constexpr size_t PerServer = 4;

        struct Entry {
            string key;
            tracked_ptr<Session> session;
        };

        SGCL_INLINE_HOT explicit SessionCacheState(size_t c) noexcept
        : capacity(c) {
        }

        // A session the server gave; the oldest of its key dropped past
        // PerServer, the oldest of all past the capacity
        void put(const string& key, const tracked_ptr<Session>& s) noexcept {
            std::lock_guard<std::mutex> g(_lock);
            if (capacity == 0) {
                s->wipe();
                return;
            }
            size_t mine = 0;
            for (auto& e : _entries) {
                mine += e.key == key;
            }
            if (mine >= PerServer) {
                for (size_t i = 0; i < _entries.size(); ++i) {
                    if (_entries[i].key == key) {
                        _drop(i);
                        break;
                    }
                }
            }
            if (_entries.size() >= capacity) {
                _drop(0);
            }
            _entries.push_back(Entry{key, s});
        }

        // The newest fresh session of the key, removed (a ticket is offered
        // once); the stale ones of the key dropped on the way; null for none
        tracked_ptr<Session> take(const string& key, int64_t now_ms) noexcept {
            std::lock_guard<std::mutex> g(_lock);
            tracked_ptr<Session> found;
            for (size_t i = _entries.size(); i-- > 0;) {
                if (_entries[i].key != key) {
                    continue;
                }
                if (!found && _entries[i].session->fresh(now_ms)) {
                    found = _entries[i].session;
                    _entries.erase(_entries.begin() + std::ptrdiff_t(i));
                } else if (!_entries[i].session->fresh(now_ms)) {
                    _drop(i);
                }
            }
            return found;
        }

        SGCL_INLINE_HOT size_t size() const noexcept {
            std::lock_guard<std::mutex> g(_lock);
            return _entries.size();
        }

        void clear() noexcept {
            std::lock_guard<std::mutex> g(_lock);
            while (!_entries.empty()) {
                _drop(_entries.size() - 1);
            }
        }

        const size_t capacity;

    private:
        SGCL_INLINE_HOT void _drop(size_t i) noexcept {
            _entries[i].session->wipe();
            _entries.erase(_entries.begin() + std::ptrdiff_t(i));
        }

        mutable std::mutex _lock;
        vector<Entry> _entries;   // the oldest first
    };
}
