//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// idempotency.h: the Idempotency-Key field (draft-ietf-httpapi-idempotency-
// key-header-07, its text on disk)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/function.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/http/idempotency.h>
#include <sgcl/net/http/problem.h>
#include <sgcl/concurrent/cache.h>
#include <sgcl/core/map.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/http/server.h>
#include <sgcl/net/http/status.h>
#include <src/net/detail/write_part.h>
#include <src/net/http/detail/server_state.h>
#include <src/net/http/detail/wire.h>
#include <src/net/http/request_state.h>
#include <src/net/http/response_writer_state.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::net::http {
    namespace detail {
        inline constexpr size_t IdempotencyKeyMax = 255;

        // A key's run: its request's fingerprint, and once answered the
        // response, never changed after (state's release store publishes
        // it); its serial given and read under the lock
        struct IdempotencyEntry {
            enum : uint8_t { running, answered, let_go };
            array<byte, 32> fingerprint;
            std::atomic<uint8_t> state = running;
            int status = 0;
            vector<pair<string, string>> fields;
            vector<byte> body;
            size_t bytes = 0;   // what it keeps, for the store's weight
            uint64_t serial = 0;   // its number among the answered entries, given under the lock when kept (the accounts' handle of it)
        };

        struct KeyHash {
            SGCL_INLINE_HOT size_t operator()(const string& s) const noexcept {
                return sgcl::detail::KeyedHash()(s.as_string_view());
            }
        };

        using IdempotencyStore = concurrent::cache<string, tracked_ptr<IdempotencyEntry>, KeyHash>;

        // A client's (scope's) answered keys in the order they were kept,
        // with what each weighs in the store: its share's account. No
        // reference to the entry (an entry the store gave up dies with it):
        // the key and the entry's serial, which the store's entry under the
        // key matches while it is the same one
        struct IdempotencyKept {
            string key;
            uint64_t serial = 0;
            size_t weight = 0;
        };

        // The client's records from `head` on (a vector, not a deque: most
        // clients hold one or a few, and a deque's block is 4 KB)
        struct IdempotencyClient {
            vector<IdempotencyKept> kept;   // the oldest first (some gone from the store already: dropped as they come up)
            size_t head = 0;                // the records before it popped (their keys released), cut off when they are half
            size_t weight = 0;

            SGCL_INLINE_HOT size_t size() const noexcept {
                return kept.size() - head;
            }
        };

        // What the accounts' bookkeeping costs, for their compaction's bound
        // by bytes (an estimate of the managed memory: the record and its
        // key; a client's map node, state and scope)
        inline constexpr size_t KeptRecordBytes = sizeof(IdempotencyKept) + 16;
        inline constexpr size_t ClientRecordBytes = sizeof(IdempotencyClient) + 96;

        struct IdempotencyState {
            explicit IdempotencyState(const idempotency_options& o, size_t quota)
            : quota(quota)
            , client_keys(std::max<size_t>(o.max_keys_per_client, 1))
            , client_weight(quota * std::max<size_t>(o.max_keys_per_client, 1))
            , store(size_t(o.max_bytes ? o.max_bytes : 1),
                    IdempotencyStore::options{.ttl = o.keep, .weight = [quota](const string& k, const tracked_ptr<IdempotencyEntry>& e) -> size_t {
                                                  return quota + k.size() + (e ? e->bytes : 0);
                                              }}) {
            }

            // the answered keys, bounded (max_keys, max_bytes: the least
            // recently used given up); the running ones apart, never given
            // up to the bound (a retry of one must be 409, not a second
            // run), as many as requests run. A key is in one of the two,
            // moved under the lock
            size_t quota;           // what a key weighs besides its response: max_bytes / max_keys
            size_t client_keys;     // max_keys_per_client
            size_t client_weight;   // a client's share of max_bytes: quota x max_keys_per_client
            IdempotencyStore store;
            std::mutex lock;
            map<string, tracked_ptr<IdempotencyEntry>, KeyHash> running;   // keyed: the keys are the clients'
            // each client's answered keys (under the lock), so that a client
            // past its share gives up its own oldest, never another's. The
            // records of entries the store gave up stay until they come up
            // or a compaction drops them: compacted past 2 x max_keys + 64
            // records, or past twice the bytes the last compaction left
            // and max_bytes / 8 (at least 64 KiB) more
            map<string, IdempotencyClient, KeyHash> clients;
            size_t accounted = 0;         // the records
            size_t account_bytes = 0;     // what the records and the clients cost (KeptRecordBytes, ClientRecordBytes)
            size_t compact_slack = 0;     // max_bytes / 8, at least 64 KiB
            size_t compact_bytes = 0;     // account_bytes past it: compacted
            uint64_t serials = 0;         // the last serial given
            size_t max_keys = 1;
            bool required = false;
            vector<string> methods;
            uint64_t max_response = 0;
            function<string(const request&)> scope;
            string documentation;
        };

        // The key as the field gives it (draft-07 §2.1): an Item whose value
        // is an sf-String (RFC 9651 §3.3.3: "…" of the printable ASCII
        // characters, \" and \\ its escapes), parameters after it ignored;
        // the key is the String's characters, 1 to 255 of them. Anything else
        // (a bare token, a control character, an escape of another
        // character, no closing quote): bad, answered 400
        std::string idempotency_key(std::string_view v, bool& bad) {
            v = trim_ows(v);
            std::string key;
            if (v.empty() || v.front() != '"') {
                bad = true;
                return key;
            }
            size_t i = 1;
            for (;; ++i) {
                if (i >= v.size()) {
                    bad = true;   // no closing quote
                    return key;
                }
                const char c = v[i];
                if (c == '\\') {
                    if (i + 1 >= v.size() || (v[i + 1] != '"' && v[i + 1] != '\\')) {
                        bad = true;
                        return key;
                    }
                    key += v[++i];
                } else if (c == '"') {
                    break;
                } else if ((unsigned char)c < 0x20 || (unsigned char)c > 0x7e) {
                    bad = true;
                    return key;
                } else {
                    key += c;
                }
                if (key.size() > IdempotencyKeyMax) {
                    bad = true;
                    return key;
                }
            }
            // what follows the String: nothing, or its parameters
            const std::string_view rest = trim_ows(v.substr(i + 1));
            if ((!rest.empty() && rest.front() != ';') || key.empty()) {
                bad = true;
            }
            return key;
        }

        // Whose keys the request's are: the program's scope, else the SHA-256
        // of Authorization (a credential never kept as text), else the
        // client's address (not its port: a retry comes on a new connection)
        string idempotency_scope(const IdempotencyState& s, const request& r) {
            if (s.scope) {
                return s.scope(r);
            }
            const RequestImpl& req = *RequestAccess::impl(r);
            if (auto auth = authorization_of(req)) {
                const auto d = crypto::sha256::of(span<const byte>(reinterpret_cast<const byte*>(auth->data()), auth->size()));
                return string(std::string_view(reinterpret_cast<const char*>(d.data()), d.size()));
            }
            return req.remote.address().to_string();
        }

        void let_go(IdempotencyState& s, const string& key, const tracked_ptr<IdempotencyEntry>& e) {
            uint8_t was = IdempotencyEntry::running;
            if (!e->state.compare_exchange_strong(was, IdempotencyEntry::let_go, std::memory_order_acq_rel)) {
                return;
            }
            std::lock_guard g(s.lock);
            if (auto it = s.running.find(key); it != s.running.end() && it->second.get() == e.get()) {
                s.running.erase(it);
            }
        }

        // Whether the store still holds this record's entry under its key:
        // a look that leaves the entry's recency and the store's hits as
        // they are
        bool still_kept(IdempotencyState& s, const IdempotencyKept& k) {
            auto cur = concurrent::detail::CachePeek<IdempotencyStore>::get(s.store, k.key);
            return cur && *cur && (*cur)->serial == k.serial;
        }

        SGCL_INLINE_HOT size_t record_bytes(const IdempotencyKept& k) noexcept {
            return KeptRecordBytes + k.key.size();
        }

        // The accounts without the entries gone from the store (expired,
        // evicted by the store's own bound), the empty ones dropped, the
        // lock held: when they hold twice the keys the store can, or their
        // bytes pass twice what the last compaction left and the slack.
        // Amortised O(1) a keep: the live records are at most the store's
        // entries, so a compaction finds as many records dead as it keeps
        // (by count), or bytes of dead ones above those of the live (by
        // bytes; a record's bytes within a fixed ratio of another's)
        void compact_clients_locked(IdempotencyState& s) {
            if (s.accounted <= 2 * s.max_keys + 64 && s.account_bytes <= s.compact_bytes) {
                return;
            }
            vector<string> empty;
            s.accounted = 0;
            s.account_bytes = 0;
            for (auto& [scope, c] : s.clients) {
                vector<IdempotencyKept> live;
                size_t weight = 0;
                for (size_t i = c.head; i < c.kept.size(); ++i) {
                    IdempotencyKept& k = c.kept[i];
                    if (still_kept(s, k)) {
                        weight += k.weight;
                        s.account_bytes += record_bytes(k);
                        live.push_back(std::move(k));
                    }
                }
                c.kept = std::move(live);
                c.head = 0;
                c.weight = weight;
                s.accounted += c.kept.size();
                if (c.kept.empty()) {
                    empty.push_back(scope);
                } else {
                    s.account_bytes += ClientRecordBytes + scope.size();
                }
            }
            for (auto& scope : empty) {
                s.clients.erase(scope);
            }
            s.compact_bytes = 2 * s.account_bytes + s.compact_slack;
        }

        // The client's oldest record popped, its key released: the popped
        // ones cut off when they are half the vector
        void pop_oldest(IdempotencyState& s, IdempotencyClient& c) {
            IdempotencyKept& old = c.kept[c.head];
            c.weight -= old.weight;
            s.accounted -= 1;
            s.account_bytes -= record_bytes(old);
            old.key = string();
            if (++c.head * 2 >= c.kept.size() && c.head >= 8) {
                c.kept.erase(c.kept.begin(), c.kept.begin() + ptrdiff_t(c.head));
                c.head = 0;
            }
        }

        // An answered key put to the client's account, the lock held: past
        // the client's share (keys or bytes) its own oldest given up from
        // the store (the newest always kept)
        void account_locked(IdempotencyState& s, const string& scope, const string& key, const IdempotencyEntry& e) {
            auto it = s.clients.find(scope);
            if (it == s.clients.end()) {
                it = s.clients.insert_or_assign(scope, IdempotencyClient()).first;
                s.account_bytes += ClientRecordBytes + scope.size();
            }
            IdempotencyClient& c = it->second;
            const size_t weight = s.quota + key.size() + e.bytes;
            c.kept.push_back(IdempotencyKept{key, e.serial, weight});
            c.weight += weight;
            s.accounted += 1;
            s.account_bytes += record_bytes(c.kept.back());
            while (c.size() > 1) {
                const IdempotencyKept& front = c.kept[c.head];
                const bool kept = still_kept(s, front);
                if (kept && c.size() <= s.client_keys && c.weight <= s.client_weight) {
                    break;
                }
                if (kept) {
                    s.store.erase(front.key);
                }
                pop_oldest(s, c);
            }
            compact_clients_locked(s);
        }

        // The response kept, when it is whole (no flush), not a 5xx and
        // within max_response; else the key let go of
        void keep_response(IdempotencyState& s, const string& scope, const string& key, const tracked_ptr<IdempotencyEntry>& e, WriterImpl& w) {
            if (e->state.load(std::memory_order_acquire) != IdempotencyEntry::running) {
                return;
            }
            const uint64_t size = uint64_t(w.body.size()) + (w.has_file ? w.file_n : 0);
            // nor an answer to a request the application refused as
            // unauthenticated or forbidden: a retry with credentials runs,
            // and such answers (anyone's) take no room in the store
            if (!w.finishing || w.hijacked || w.status >= 500 || w.status == status::unauthorized || w.status == status::forbidden ||
                size > s.max_response) {
                let_go(s, key, e);
                return;
            }
            w.take_file();
            e->status = w.status;
            size_t bytes = 0;
            for (auto [name, value] : w.fields) {
                const std::string_view n = name.as_string_view();
                // what belongs to this one response, and what a coding filter
                // of an outer middleware will change again on the replay
                if (iequal(n, "set-cookie") || iequal(n, "date") || iequal(n, "content-length") || (w.filter && iequal(n, "content-encoding"))) {
                    continue;
                }
                bytes += name.size() + value.size() + 32;
                e->fields.push_back(pair<string, string>(name, value));
            }
            e->body.reserve(w.body.size());
            w.body.each([&](const net::detail::WritePart& part) {
                e->body.insert(e->body.end(), part.data(), part.data() + part.size());
            });
            e->bytes = bytes + e->body.size() + sizeof(IdempotencyEntry);
            e->state.store(IdempotencyEntry::answered, std::memory_order_release);
            // from the running to the answered, weighed with its response
            std::lock_guard g(s.lock);
            e->serial = ++s.serials;
            s.store.put(key, e);
            if (auto it = s.running.find(key); it != s.running.end() && it->second.get() == e.get()) {
                s.running.erase(it);
            }
            account_locked(s, scope, key, *e);
        }

        void replay(const IdempotencyEntry& e, response_writer& w) {
            auto& wi = *WriterAccess::impl(w);
            wi.status = e.status;
            wi.touched = true;
            for (auto& f : e.fields) {
                wi.fields.add(f.first, f.second);
            }
            wi.fields.set("Idempotent-Replayed", "true");
            if (!e.body.empty()) {
                wi.body.append(e.body.data(), e.body.size());
            }
        }

        // The problems of draft-07 §2.7: the titles of its examples, the type
        // the documentation of the program's (and a Link to it), about:blank
        // without one
        void idempotency_problem(const IdempotencyState& s, response_writer& w, int code, const char* title, const char* detail) {
            problem p;
            if (!s.documentation.empty()) {
                p.type = s.documentation;
                w.add_header("Link", string::concat("<", s.documentation.as_string_view(), ">; rel=\"describedby\"; type=\"text/html\""));
            }
            p.title = title;
            p.detail = detail;
            if (code == status::conflict) {
                w.set_header("Retry-After", "1");
            }
            w.problem(code, p);
        }

        async::task<> run_idempotent(tracked_ptr<IdempotencyState> s, Step next, request r, response_writer w, string scope, string key) {
            auto& req = RequestAccess::impl(r);
            vector<byte> body;
            if (req->body) {
                auto got = co_await r.async_bytes();
                if (!got) {
                    const http::problem p = http::problem::from(got.error());
                    w.problem(p.status, p);
                    co_return;
                }
                body = std::move(*got);
                req->body = make_tracked<Body>(body.as_slice(), false);   // the handler reads what came
            }
            // the fingerprint of the payload (draft-07 §2.4: a checksum of the
            // request payload); the operation (method, target) is in the key
            crypto::sha256 h;
            h.update(body.as_slice());
            tracked_ptr mine = make_tracked<IdempotencyEntry>();
            mine->fingerprint = h.digest();
            mine->bytes = sizeof(IdempotencyEntry);
            tracked_ptr<IdempotencyEntry> got;
            {
                std::lock_guard g(s->lock);
                if (auto it = s->running.find(key); it != s->running.end()) {
                    got = it->second;
                } else if (auto kept = s->store.get(key)) {
                    got = *kept;
                } else {
                    s->running.insert_or_assign(key, mine);
                    got = mine;
                }
            }
            if (got.get() != mine.get()) {
                if (got->fingerprint != mine->fingerprint) {
                    idempotency_problem(*s, w, status::unprocessable_content, "Idempotency-Key is already used",
                                        "This Idempotency-Key was used with another request payload of this operation.");
                } else if (got->state.load(std::memory_order_acquire) == IdempotencyEntry::answered) {
                    replay(*got, w);
                } else {
                    idempotency_problem(*s, w, status::conflict, "A request is outstanding for this Idempotency-Key",
                                        "A request with the same Idempotency-Key for the same operation is being processed.");
                }
                co_return;
            }
            auto& wi = *WriterAccess::impl(w);
            add_before_head(wi, [s, scope, key, mine](WriterImpl& x) {
                keep_response(*s, scope, key, mine, x);
            });
            add_after_end(wi, [s, key, mine](const WriterImpl&, uint64_t) {
                if (mine->state.load(std::memory_order_acquire) == IdempotencyEntry::running) {
                    let_go(*s, key, mine);   // hijacked, or the head never made
                }
            });
            if (auto t = next(r, w)) {
                co_await *t;
            }
        }
    }

    idempotency::idempotency(const idempotency_options& o)
    : _s(make_tracked<detail::IdempotencyState>(o, size_t(std::max<uint64_t>(o.max_bytes / (o.max_keys ? o.max_keys : 1), 1)))) {
        _s->required = o.required;
        _s->methods = o.methods;
        _s->max_response = o.max_response;
        _s->scope = o.scope;
        _s->documentation = o.documentation;
        _s->max_keys = std::max<size_t>(o.max_keys, 1);
        _s->compact_slack = size_t(std::max<uint64_t>(o.max_bytes / 8, 64 * 1024));
        _s->compact_bytes = _s->compact_slack;
    }

    size_t idempotency::keys() const noexcept {
        std::lock_guard g(_s->lock);
        return _s->store.size() + _s->running.size();
    }

    auto idempotency::_wrap(detail::Step next) const -> detail::Step {
        return [s = _s, next = std::move(next)](request& r, response_writer& w) -> optional<async::task<>> {
            auto& req = detail::RequestAccess::impl(r);
            bool ours = false;
            for (auto& m : s->methods) {
                if (m == req->method) {
                    ours = true;
                    break;
                }
            }
            if (!ours) {
                return next(r, w);
            }
            auto field = detail::HeadersAccess::find(req->fields, "idempotency-key");
            if (!field) {
                if (s->required) {
                    detail::idempotency_problem(*s, w, status::bad_request, "Idempotency-Key is missing",
                                                "This operation requires an Idempotency-Key field.");
                    return nullopt;
                }
                return next(r, w);
            }
            bool bad = false;
            const std::string key = detail::idempotency_key(*field, bad);
            if (bad) {
                detail::idempotency_problem(*s, w, status::bad_request, "Idempotency-Key is malformed",
                                            "An Idempotency-Key is a structured-field String (\"...\") of 1 to 255 printable characters.");
                return nullopt;
            }
            // whose and of which operation: the scope, the method and the
            // request-target, each length-prefixed, then the key
            const string scope = detail::idempotency_scope(*s, r);
            const std::string_view target = !req->target.empty() ? req->target.as_string_view() : req->url_text.as_string_view();
            std::string k = std::to_string(scope.size());
            k += ':';
            k += scope.as_string_view();
            k += std::to_string(req->method.size());
            k += ':';
            k += req->method.as_string_view();
            k += std::to_string(target.size());
            k += ':';
            k += target;
            k += key;
            return detail::run_idempotent(s, next, r, w, scope, string(std::string_view(k)));
        };
    }
}
