//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// src/net/tls/detail/revocation.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/x509_revocation.h>
#include <src/net/tls/detail/revocation.h>

#include <cstddef>
#include <cstdint>
#include <mutex>

namespace sgcl::inline v1::net::tls::detail {
    struct RevocationCacheState {
        struct Entry {
            string key;
            int64_t expires = 0;                                  // Unix seconds
            crypto::x509::revocation_status status = crypto::x509::revocation_status::unknown;   // an OCSP entry's
            optional<crypto::x509::revocation_list> crl;          // a CRL entry's
        };

        SGCL_INLINE_HOT explicit RevocationCacheState(size_t c) noexcept
        : capacity(c) {
        }

        // The entry of the key while it is fresh; a stale one dropped
        optional<Entry> find(const string& key, int64_t now) noexcept {
            std::lock_guard<std::mutex> g(_lock);
            for (size_t i = 0; i < _entries.size(); ++i) {
                if (_entries[i].key != key) {
                    continue;
                }
                if (_entries[i].expires < now) {
                    _entries.erase(_entries.begin() + std::ptrdiff_t(i));
                    return nullopt;
                }
                return _entries[i];
            }
            return nullopt;
        }

        void put(const Entry& e) noexcept {
            std::lock_guard<std::mutex> g(_lock);
            if (capacity == 0) {
                return;
            }
            for (size_t i = 0; i < _entries.size(); ++i) {
                if (_entries[i].key == e.key) {
                    _entries.erase(_entries.begin() + std::ptrdiff_t(i));
                    break;
                }
            }
            if (_entries.size() >= capacity) {
                _entries.erase(_entries.begin());
            }
            _entries.push_back(e);
        }

        SGCL_INLINE_HOT size_t size() const noexcept {
            std::lock_guard<std::mutex> g(_lock);
            return _entries.size();
        }

        SGCL_INLINE_HOT void clear() noexcept {
            std::lock_guard<std::mutex> g(_lock);
            _entries.clear();
        }

        const size_t capacity;

    private:
        mutable std::mutex _lock;
        vector<Entry> _entries;
    };
}
