//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/http/session.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/chacha20_poly1305.h>
#include <sgcl/crypto/hmac.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/net/http/cookie.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/http/server.h>

#include <sgcl/net/http/session.h>
#include <sgcl/slog/logger.h>
#include <sgcl/encoding/base64.h>
#include <src/net/http/detail/server_state.h>
#include <src/net/http/request_state.h>
#include <src/net/http/response_writer_state.h>
#include <src/net/http/session_state.h>
#include <src/net/detail/secret_base64.h>
#include <memory>
#include <mutex>
#include <vector>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::net::http {
    namespace detail {
        tracked_ptr<SessionState> session_of(const request& req) {
            return RequestAccess::impl(req)->attachment(&SessionKey).template as<SessionState>();
        }

        std::string pack_session(const SessionState& s, int64_t touched) {
            std::string out;
            out += char(1);
            auto put64 = [&](uint64_t v) {
                for (int i = 0; i < 8; ++i) {
                    out += char(v >> (8 * i));
                }
            };
            auto put32 = [&](uint32_t v) {
                for (int i = 0; i < 4; ++i) {
                    out += char(v >> (8 * i));
                }
            };
            put64(uint64_t(s.created));
            put64(uint64_t(touched));
            for (auto& [k, v] : s.values) {
                put32(uint32_t(k.size()));
                out += k.as_string_view();
                put32(uint32_t(v.size()));
                out += v.as_string_view();
            }
            return out;
        }

        bool unpack_session(std::string_view in, SessionState& s, int64_t& touched) {
            size_t at = 0;
            auto get = [&](size_t n, uint64_t& v) {
                if (in.size() - at < n) {
                    return false;
                }
                v = 0;
                for (size_t i = 0; i < n; ++i) {
                    v |= uint64_t(uint8_t(in[at + i])) << (8 * i);
                }
                at += n;
                return true;
            };
            uint64_t version = 0, created = 0, last = 0;
            if (!get(1, version) || version != 1 || !get(8, created) || !get(8, last)) {
                return false;
            }
            s.created = int64_t(created);
            touched = int64_t(last);
            while (at < in.size()) {
                uint64_t kn = 0, vn = 0;
                if (!get(4, kn) || in.size() - at < kn) {
                    return false;
                }
                std::string_view k = in.substr(at, size_t(kn));
                at += size_t(kn);
                if (!get(4, vn) || in.size() - at < vn) {
                    return false;
                }
                std::string_view v = in.substr(at, size_t(vn));
                at += size_t(vn);
                s.values.push_back(pair<string, string>(string(k), string(v)));
            }
            return true;
        }

        tracked_ptr<SessionState> load_session(SessionsState& st, const RequestImpl& req) {
            tracked_ptr s = make_tracked<SessionState>();
            const int64_t now = session_now();
            s->created = now;
            // the cookie's value where it lies in the request's fields: no
            // copy of a memory store's id (a bearer secret) is made here
            auto value = request_cookie_view(req.fields, st.cookie.as_string_view());
            if (!value || value->empty()) {
                return s;
            }
            if (st.in_cookie) {
                // rules-lint: ok K6: a sealed cookie, ciphertext and tag
                auto sealed = encoding::base64::raw_url.decode(*value);
                if (!sealed) {
                    return s;
                }
                const span<const byte> aad(reinterpret_cast<const byte*>(st.cookie.data()), st.cookie.size());
                for (auto& key : *st.keys) {
                    auto opened = key.open_random(slice<const byte>(*sealed), aad);
                    if (!opened) {
                        continue;
                    }
                    tracked_ptr fresh = make_tracked<SessionState>();
                    int64_t touched = 0;
                    if (!unpack_session(std::string_view(reinterpret_cast<const char*>(opened->data()), opened->size()), *fresh, touched)) {
                        return s;
                    }
                    MemorySession times;
                    times.created = fresh->created;
                    times.touched = touched;
                    if (st.expired(times, now) || fresh->created > now + 60) {
                        return s;   // past its time, or from a clock that is wrong
                    }
                    fresh->loaded = true;
                    return fresh;
                }
                return s;
            }
            const SessionDigest key = st.digest_of(*value);
            std::lock_guard<std::mutex> g(st.lock);
            auto it = st.sessions.find(key);
            if (it == st.sessions.end()) {
                return s;
            }
            const tracked_ptr<MemorySession> m = it->second;
            if (st.expired(*m, now)) {
                st.drop(m);
                return s;
            }
            m->touched = now;
            st.to_newest(m);
            s->values = m->values;
            s->created = m->created;
            s->id = crypto::secret_text(*value);
            s->digest = key;
            s->entry = m;
            s->loaded = true;
            return s;
        }

        void set_session_cookie(const SessionsState& st, WriterImpl& w, const string& value, optional<int64_t> max_age) {
            cookie c(st.cookie, value);
            c.path = st.path;
            c.domain = st.domain;
            c.secure = st.secure;
            c.http_only = st.http_only;
            c.same_site = st.same_site;
            if (max_age) {
                c.max_age = duration(std::chrono::seconds(*max_age > 0 ? *max_age : 0));
            }
            w.fields.add("Set-Cookie", c.to_string());
        }

        void save_session(SessionsState& st, SessionState& s, WriterImpl& w) {
            const int64_t now = session_now();
            if (s.destroyed) {
                if (!st.in_cookie && s.entry) {
                    // the entry loaded, under the key it has now: another
                    // request's renew may have moved it, and a logout ends
                    // the renewed session too (DESIGN 1002); one evicted or
                    // dropped meanwhile is no longer the map's
                    std::lock_guard<std::mutex> g(st.lock);
                    if (auto it = st.sessions.find(s.entry->key); it != st.sessions.end() && it->second == s.entry) {
                        st.drop(s.entry);
                    }
                }
                s.entry = nullptr;
                s.id.clear();
                s.digest.reset();
                if (s.loaded) {
                    set_session_cookie(st, w, string(), int64_t(0));
                }
                return;
            }
            const bool touch = st.idle_timeout > duration::zero() && s.loaded;
            if (!s.changed && !s.renewed && !touch) {
                return;
            }
            if (s.values.empty() && !s.loaded) {
                return;
            }
            // the cookie lives to the session's end: its Max-Age what is left
            // of max_age; none (the browser's session) when max_age is zero
            optional<int64_t> left;
            if (st.max_age > duration::zero()) {
                left = s.created + st.max_age_seconds() - now;
            }
            if (st.in_cookie) {
                const std::string plain = pack_session(s, now);
                const span<const byte> aad(reinterpret_cast<const byte*>(st.cookie.data()), st.cookie.size());
                auto sealed = (*st.keys)[0].seal_random(span<const byte>(reinterpret_cast<const byte*>(plain.data()), plain.size()), aad);
                string value = encoding::base64::raw_url.encode(span<const byte>(sealed));
                if (value.size() + st.cookie.size() > 4000) {
                    // past what a browser keeps of a cookie (RFC 6265 §6.1: 4096 for the name, the value and the attributes)
                    slog::default_logger().error("http session too large for its cookie", "bytes", uint64_t(value.size()));
                    return;
                }
                set_session_cookie(st, w, value, left);
                return;
            }
            if (!s.changed && !s.renewed) {
                return;   // used: its time moved by load_session; the cookie as it was
            }
            // made before the lock (RULES 3.8): the values written back, and
            // for a session without an id yet or renewed, the new id, its key
            // and, for one the store never held, its entry
            vector<pair<string, string>> values = s.values;
            const bool fresh_id = !s.digest || s.renewed;
            crypto::secret_text id;
            SessionDigest digest;
            if (fresh_id) {
                id = session_id();
                digest = st.digest_of(id.as_string_view());
            }
            tracked_ptr<MemorySession> made;
            if (!s.digest) {
                made = make_tracked<MemorySession>();
                made->created = s.created;
                made->key = digest;
            }
            {
                std::lock_guard<std::mutex> g(st.lock);
                tracked_ptr<MemorySession> m = made;
                if (s.digest) {
                    // a session loaded: written back only while the store
                    // still holds it, so that a logout (destroy) or a renew
                    // that another request of the same session ran after
                    // this one loaded it is never undone (DESIGN 1002)
                    auto it = st.sessions.find(*s.digest);
                    if (it == st.sessions.end()) {
                        s.id.clear();
                        s.digest.reset();
                        id.clear();
                        return;   // the session has ended: nothing saved, no cookie
                    }
                    m = it->second;
                    if (s.renewed) {
                        // the old id worth nothing (renew() cleared it): its
                        // entry under the new key, the old key gone
                        st.sessions.erase(it);
                        m->key = digest;
                        st.sessions.insert_or_assign(digest, m);
                    }
                } else {
                    st.sessions.insert_or_assign(digest, m);
                }
                m->values = std::move(values);
                m->touched = now;
                st.to_newest(m);
                if (fresh_id) {
                    s.id = std::move(id);
                    s.digest = digest;
                }
                st.trim(now);
            }
            if (fresh_id || !s.loaded) {
                // the Set-Cookie field is the id's wire form: a string of the response's head, as the client's
                // Cookie field is of the request's (DESIGN 973)
                set_session_cookie(st, w, string(s.id.as_string_view()), left);
            }
        }
    }

    auto session::get(string_view key) const noexcept -> string {
        auto v = _s->find(key);
        return v ? *v : string();
    }

    bool session::contains(string_view key) const noexcept {
        return _s->find(key) != nullptr;
    }

    void session::set(const string& key, const string& value) {
        for (auto& v : _s->values) {
            if (v.first == key) {
                v.second = value;
                _s->changed = true;
                return;
            }
        }
        _s->values.push_back(pair<string, string>(key, value));
        _s->changed = true;
    }

    void session::erase(string_view key) {
        for (size_t i = 0; i < _s->values.size(); ++i) {
            if (_s->values[i].first == key) {
                _s->values.erase(_s->values.begin() + std::ptrdiff_t(i));
                _s->changed = true;
                return;
            }
        }
    }

    void session::clear() noexcept {
        if (!_s->values.empty()) {
            _s->values.clear();
            _s->changed = true;
        }
    }

    auto session::id() const noexcept -> crypto::secret_text {
        return _s->id.clone();
    }

    bool session::is_new() const noexcept {
        return !_s->loaded;
    }

    // the old id zeroed at once: the store's entry goes by its HMAC (digest)
    void session::renew() noexcept {
        _s->id.clear();
        _s->renewed = true;
        _s->destroyed = false;
    }

    void session::destroy() noexcept {
        _s->values.clear();
        _s->id.clear();
        _s->destroyed = true;
    }

    sessions sessions::in_cookie(const crypto::secret_bytes& key) {
        return in_cookie(key, options());
    }

    sessions sessions::in_cookie(const crypto::secret_bytes& key, const options& o) {
        sessions out(o);
        out._s->in_cookie = true;
        out._s->id_key.reset();   // the memory store's alone
        out._s->keys = std::make_unique<std::vector<crypto::xchacha20_poly1305>>();
        out._s->keys->push_back(_key(key));
        return out;
    }

    sessions sessions::in_cookie(const crypto::secret_bytes& key, const crypto::secret_bytes& previous, const options& o) {
        sessions out = in_cookie(key, o);
        out._s->keys->push_back(_key(previous));
        return out;
    }

    size_t sessions::size() const {
        std::lock_guard<std::mutex> g(_s->lock);
        return _s->sessions.size();
    }

    sessions::sessions(const options& o)
    : _s(make_tracked<detail::SessionsState>()) {
        const std::string_view name = o.cookie.as_string_view();
        if (name.empty() || !detail::is_token(name)) {
            throw invalid_argument("http::sessions: the cookie's name is a token");
        }
        if (name.starts_with("__Host-") && (!o.secure || o.path != "/" || !o.domain.empty())) {
            throw invalid_argument("http::sessions: a __Host- cookie is secure, of the path / and of no domain");
        }
        if (name.starts_with("__Secure-") && !o.secure) {
            throw invalid_argument("http::sessions: a __Secure- cookie is secure");
        }
        if (o.same_site == "None" && !o.secure) {
            throw invalid_argument("http::sessions: SameSite=None needs secure");
        }
        _s->cookie = o.cookie;
        _s->max_age = o.max_age;
        _s->idle_timeout = o.idle_timeout;
        _s->path = o.path;
        _s->domain = o.domain;
        _s->secure = o.secure;
        _s->http_only = o.http_only;
        _s->same_site = o.same_site;
        _s->max_sessions = std::max<size_t>(o.max_sessions, 1);
        _s->id_key = std::make_unique<crypto::hmac_sha256>(crypto::random::secret(32).as_span());   // the 32 random bytes zeroed as the call ends
    }

    auto sessions::_key(const crypto::secret_bytes& k) -> crypto::xchacha20_poly1305 {
        if (k.size() != crypto::xchacha20_poly1305::key_size) {
            throw invalid_argument("http::sessions: a key is 32 bytes");
        }
        return crypto::xchacha20_poly1305(k.as_span());
    }

    auto sessions::_wrap(detail::Step next) const -> detail::Step {
        return [st = _s, next = std::move(next)](request& r, response_writer& w) -> optional<async::task<>> {
            auto& req = detail::RequestAccess::impl(r);
            tracked_ptr<detail::SessionState> s = detail::load_session(*st, *req);
            req->attach(&detail::SessionKey, s);
            auto& wi = *detail::WriterAccess::impl(w);
            detail::add_before_head(wi, [st, s](detail::WriterImpl& x) {
                detail::save_session(*st, *s, x);
            });
            if (!st->in_cookie) {
                // the request's end: the session's copy of its id (a bearer secret) zeroed, not left to the
                // collector (RULES 3.17, DESIGN 973); the store's entry let go
                detail::add_after_end(wi, [s](const detail::WriterImpl&, uint64_t) {
                    s->id.clear();
                    s->entry = nullptr;
                });
            }
            return next(r, w);
        };
    }
}

namespace sgcl::inline v1::net::http {
    namespace detail {
        // the 16 random bytes and their 22 characters in secret_bytes, zeroed
        // as they go; nothing of the id in a stack array or a string
        crypto::secret_text session_id() {
            crypto::secret_bytes raw = crypto::random::secret(16);
            crypto::secret_bytes text(net::detail::base64url_secret_size(16));
            net::detail::encode_base64url_secret(reinterpret_cast<char*>(text.as_span().data()), span<const byte>(raw));   // the constant-time coder (DESIGN 1582)
            return crypto::secret_text(std::move(text));
        }
    }

    session::session(const request& req)
    : _s(detail::session_of(req)) {
        if (!_s) {
            throw invalid_argument("http::session: no sessions middleware ran for the request");
        }
    }
}
