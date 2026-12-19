//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/http/session.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/map.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/chacha20_poly1305.h>
#include <sgcl/crypto/secret.h>

#include <sgcl/net/http/session.h>
#include <sgcl/crypto/hmac.h>
#include <cstring>
#include <memory>
#include <mutex>
#include <vector>

#include <cstdint>
#include <string_view>

namespace sgcl::inline v1::net::http {
    namespace detail {
        // The memory store's key of a session: HMAC-SHA-256 of its id under
        // the store's random key, never the id (a secret keys no map,
        // crypto/secret.h; RULES 3.17, DESIGN 973). Compared over its fixed
        // 32 bytes as four words with no early exit, so a lookup tells
        // nothing of where a guess and a real key differ; the table's hash
        // is the digest's own first 8 bytes, uniform and not to be shaped
        // by a client without the store's key (RULES 5 "Keys from input":
        // no std::hash over the client's bytes)
        struct SessionDigest {
            array<byte, 32> bytes{};

            SGCL_INLINE_HOT friend bool operator==(const SessionDigest& a, const SessionDigest& b) noexcept {
                uint64_t differ = 0;
                for (size_t i = 0; i < 32; i += 8) {
                    uint64_t x, y;
                    std::memcpy(&x, a.bytes.data() + i, 8);
                    std::memcpy(&y, b.bytes.data() + i, 8);
                    differ |= x ^ y;
                }
                return differ == 0;
            }
        };

        struct SessionDigestHash {
            SGCL_INLINE_HOT size_t operator()(const SessionDigest& d) const noexcept {
                uint64_t h;
                std::memcpy(&h, d.bytes.data(), 8);
                return size_t(h);
            }
        };

        // A session kept on the server: its values and times, its key in
        // the store, and its place in the store's order of use (the most
        // recently used first), which a save past max_sessions ends from the
        // other end and the sweep walks from there (DESIGN 1002)
        struct MemorySession {
            vector<pair<string, string>> values;
            int64_t created = 0;        // unix seconds
            int64_t touched = 0;
            SessionDigest key;          // its key in the store
            tracked_ptr<MemorySession> newer;   // the order of use: null at the newest end
            tracked_ptr<MemorySession> older;   // null at the oldest end
        };

        struct SessionState {
            vector<pair<string, string>> values;
            // rules-lint: ok zeroed at the end of the work: the memory store's id is cleared when the session ends, is renewed and
            // when its request has ended (DESIGN 973)
            // the memory store's id, a bearer secret: empty for a new one
            // and for the cookie store; cleared when the session ends, when
            // it is renewed and when its request has ended (DESIGN 973)
            crypto::secret_text id;
            optional<SessionDigest> digest;   // the store's key of the id the session came with or was saved under
            // the memory store's entry the session came with: a destroy
            // drops it wherever it lies now, also under the key another
            // request's renew gave it (DESIGN 1002); held by the request's
            // state for the request's life, an entry evicted or dropped
            // meanwhile unlinked (its links cleared) and dropped no more
            tracked_ptr<MemorySession> entry;
            int64_t created = 0;        // unix seconds
            bool loaded = false;        // from a cookie the client sent
            bool changed = false;
            bool renewed = false;
            bool destroyed = false;

            SGCL_INLINE_HOT const string* find(std::string_view key) const noexcept {
                for (auto& v : values) {
                    if (v.first.as_string_view() == key) {
                        return &v.second;
                    }
                }
                return nullptr;
            }
        };
    }
}
namespace sgcl::inline v1::net::http {
    namespace detail {
        struct SessionsState {
            string cookie;
            duration max_age;
            duration idle_timeout;
            string path;
            string domain;
            bool secure = true;
            bool http_only = true;
            string same_site;
            bool in_cookie = false;
            // plain: the session keys, secrets their holder zeroes (RULES 3.17), the program's few (DESIGN 886)
            std::unique_ptr<std::vector<crypto::xchacha20_poly1305>> keys;   // the first seals, all open
            // plain: the memory store's HMAC key (32 random bytes), the store's whole-life secret used by every
            // request until the store goes, zeroed by the hmac's destructor as the cookie keys are (DESIGN 886, 973)
            std::unique_ptr<crypto::hmac_sha256> id_key;
            std::mutex lock;                                                    // the memory store's
            map<SessionDigest, tracked_ptr<MemorySession>, SessionDigestHash> sessions;   // by the HMAC of the id
            // the store's sessions in their order of use, under the lock: the
            // newest end the last loaded or saved, the oldest the first to end
            tracked_ptr<MemorySession> newest;
            tracked_ptr<MemorySession> oldest;
            size_t max_sessions = 100000;   // at least 1

            SGCL_INLINE_HOT int64_t max_age_seconds() const noexcept {
                return max_age.nanoseconds() / 1000000000;
            }

            SGCL_INLINE_HOT int64_t idle_seconds() const noexcept {
                return idle_timeout.nanoseconds() / 1000000000;
            }

            // A session out of the order of use (under the lock), its links
            // cleared after the unlink
            void unlink(const tracked_ptr<MemorySession>& m) noexcept {
                if (m->newer) {
                    m->newer->older = m->older;
                } else {
                    newest = m->older;
                }
                if (m->older) {
                    m->older->newer = m->newer;
                } else {
                    oldest = m->newer;
                }
                m->newer = nullptr;
                m->older = nullptr;
            }

            // A session at the newest end (under the lock): one not in the
            // order yet, or one moved there from its place
            void to_newest(const tracked_ptr<MemorySession>& m) noexcept {
                if (newest.get() == m.get()) {
                    return;
                }
                if (m->newer || m->older || oldest.get() == m.get()) {
                    unlink(m);
                }
                m->older = newest;
                if (newest) {
                    newest->newer = m;
                } else {
                    oldest = m;
                }
                newest = m;
            }

            // A session out of the store, its map entry and its place in the
            // order (under the lock); m held by the caller's word throughout
            void drop(const tracked_ptr<MemorySession>& m) {
                unlink(m);
                sessions.erase(m->key);
            }

            // The store kept within max_sessions, the least recently used
            // ended first, and the expired sessions at the oldest end dropped
            // (under the lock): the walk stops at the first live one, so it
            // costs what it drops and one look. With an idle_timeout the
            // order of use is the order of the idle deadlines; a session past
            // max_age but used since stays until it is met (load_session),
            // reaches the oldest end, or is ended by the bound
            void trim(int64_t now) {
                while (sessions.size() > max_sessions && oldest) {
                    const tracked_ptr<MemorySession> m = oldest;
                    drop(m);
                }
                while (oldest && expired(*oldest, now)) {
                    const tracked_ptr<MemorySession> m = oldest;
                    drop(m);
                }
            }

            // The store's key of an id: one HMAC-SHA-256 over its 22 bytes,
            // the keyed states copied (clone) and zeroed as the copy goes
            SGCL_INLINE_HOT SessionDigest digest_of(string_view id) const noexcept {
                crypto::hmac_sha256 h = id_key->clone();
                h.update(span<const byte>(reinterpret_cast<const byte*>(id.data()), id.size()));
                return SessionDigest{h.value()};
            }

            SGCL_INLINE_HOT bool expired(const MemorySession& s, int64_t now) const noexcept {
                return (max_age > duration::zero() && now - s.created >= max_age_seconds()) ||
                       (idle_timeout > duration::zero() && now - s.touched >= idle_seconds());
            }
        };
    }
}
