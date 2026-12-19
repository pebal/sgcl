//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/webdav/server.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/blocking.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/virtual_fs.h>
#include <sgcl/net/error.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/sftp/detail/codes.h>
#include <sgcl/net/url.h>
#include <src/net/sftp/detail/protocol.h>
#include <src/net/sftp/detail/tree.h>

#include <sgcl/net/webdav/server.h>
#include <sgcl/crypto/random.h>
#include <src/net/http/detail/content.h>
#include <sgcl/encoding/xml.h>
#include <src/net/detail/client_key.h>
#include <src/net/webdav/server_state.h>
#include <src/net/http/request_state.h>
#include <src/net/http/response_writer_state.h>
#include <src/net/http/detail/wire.h>
#include <sgcl/core/detail/park.h>
#include <sgcl/core/detail/small_vector.h>
#include <cerrno>
#include <condition_variable>
#include <ctime>
#include <map>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <vector>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <utility>

namespace sgcl::inline v1::net::webdav {
    namespace detail {
        void DavFairLock::unlock() {
            {
                std::lock_guard g(_m);
                ++_serving;
            }
            _cv.notify_all();
        }

        DavHold::~DavHold() {
            for (auto& p : paths) {
                if (auto it = std::find(s.busy.begin(), s.busy.end(), p); it != s.busy.end()) {
                    s.busy.erase(it);
                }
            }
            release_bytes();
        }

        void dav_close_stream(DavState& s, DavOutcome& o) {
            if (o.stream >= 0) {
                DavGuard g(s.lock);
                s.fs.close(o.stream);
                o.stream = -1;
            }
        }
    }

    server::server(string_view root, const server_options& o)
    : _s(make_tracked<State>()) {
        auto tree = io::dir_fs(root);
        if (tree) {
            _s->own_tree = *tree;   // the server's own, which close() closes (RULES 3.13)
            _s->dav.fs = detail::sd::Tree(*tree);
        } else {
            // a root that is not there: every request answered with its error
            _s->dav.fs = detail::sd::Tree(io::fs(detail::DavMissingRoot{tree.error()}));
        }
        _init(o);
    }

    server::server(const io::fs& tree, const server_options& o)
    : _s(make_tracked<State>()) {
        if (!tree) {
            throw std::invalid_argument("sgcl::net::webdav::server: an empty fs");
        }
        _s->dav.fs = detail::sd::Tree(tree);
        _init(o);
    }

    void server::_init(const server_options& o) {
        std::string p(o.prefix.as_string_view());
        while (!p.empty() && p.back() == '/') {
            p.pop_back();
        }
        _s->cfg.prefix = p;
        _s->cfg.read_only = o.read_only;
        _s->cfg.max_body = o.max_body;
        _s->cfg.max_xml_body = o.max_xml_body;
        _s->cfg.max_copy_bytes = o.max_copy_bytes;
        _s->cfg.max_copy_entries = o.max_copy_entries;
        _s->cfg.max_property_bytes = o.max_property_bytes;
        _s->cfg.max_locks_per_client = o.max_locks_per_client;
        _s->cfg.max_property_bytes_per_client = o.max_property_bytes_per_client;
        _s->cfg.authorize = o.authorize;
        _s->cfg.principal = o.principal;
        _s->cfg.allow_anonymous = o.allow_anonymous;
    }

    void server::close() const {
        State& s = *io::detail::held(_s, "net::webdav::server");
        if (s.closed.exchange(true)) {
            return;
        }
        if (s.working.load() == 0) {
            s.release_tree();   // no request at work: the tree now; else the last one to leave lets it go
        }
    }

    void server::State::release_tree() noexcept {
        if (!tree_released.exchange(true) && own_tree) {
            (void)own_tree.close();   // the directory's descriptor; the files a GET streams keep theirs
        }
    }

    namespace {
        // A request at work on the tree, counted from before the closed flag
        // is read to its end; the last one out after close() lets the tree go
        template<class State>
        struct AtWork {
            State& s;

            explicit AtWork(State& st) noexcept
            : s(st) {
                s.working.fetch_add(1);
            }

            AtWork(const AtWork&) = delete;
            AtWork& operator=(const AtWork&) = delete;

            ~AtWork() {
                if (s.working.fetch_sub(1) == 1 && s.closed.load()) {
                    s.release_tree();
                }
            }
        };
    }

    detail::DavOutcome server::State::handle(const detail::DavRequest& q) {
        // A request's work on the tree, counted: close() lets the tree go only
        // once none is at work, so that a PUT, a COPY or a MOVE that passed the
        // test below ends its steps (and its cleanup) on an open tree. The
        // count is raised before the closed flag is read, and close() sets
        // the flag before it reads the count (both sequentially consistent):
        // one of the two sees the other
        AtWork<State> at_work(*this);
        if (closed.load()) {
            detail::DavOutcome o;
            o.status = 503;
            return o;
        }
        on_pool.fetch_add(1, std::memory_order_relaxed);
        return detail::dav_handle(dav, cfg, q);
    }

    bool server::State::try_handle(const detail::DavRequest& q, detail::DavOutcome& out) {
        if (!own_tree || !detail::dav_short(q)) {
            return false;   // a program's tree may block in any call: the pool's
        }
        AtWork<State> at_work(*this);   // as handle() counts it, before the closed flag is read
        if (closed.load()) {
            out = detail::DavOutcome();
            out.status = 503;
            return true;
        }
        detail::DavGuard g(dav.lock, std::try_to_lock);
        if (!g.owns_lock()) {
            return false;   // held or waited for: never a wait on a worker
        }
        on_worker.fetch_add(1, std::memory_order_relaxed);
        out = detail::dav_handle(dav, cfg, q, g);
        return true;
    }

    auto server::_co_serve(tracked_ptr<State> s, http::request r, http::response_writer w) noexcept -> async::task<> {
        if (s->closed.load(std::memory_order_acquire)) [[unlikely]] {
            w.set_status(503);
            co_return;
        }
        // who is served: authorize decides; without it nobody, unless
        // allow_anonymous names the open server (DESIGN 1465), read_only
        // or not. The refusal is authorize's own, before anything is read
        if (s->cfg.authorize ? !s->cfg.authorize(r) : !s->cfg.allow_anonymous) {
            w.set_status(401).set_header(string("WWW-Authenticate"), string("Basic realm=\"WebDAV\""));
            co_return;
        }
        const string method = r.method();
        const std::string_view m = method.as_string_view();
        const bool put = m == "PUT";
        string content;
        if (put || m == "PROPFIND" || m == "PROPPATCH" || m == "LOCK" || m == "MKCOL") {
            // an XML method's body is held and parsed whole: at most
            // max_xml_body (Apache's LimitXMLRequestBody, DESIGN 564 pt 8);
            // a PUT's at most max_body. Past the limit by its length, 413
            // before a byte is read; a chunked body read no further than it
            const size_t limit = put ? s->cfg.max_body : s->cfg.max_xml_body;
            auto cl = r.header(string("Content-Length"));
            if (!cl.empty() && std::strtoull(cl.c_str(), nullptr, 10) > limit) {
                http::detail::WriterAccess::impl(w)->close_after = true;   // the body is not read: the connection cannot go on
                w.set_status(413);
                co_return;
            }
            if (auto& body = http::detail::RequestAccess::impl(r)->body) {
                body->lower_limit(uint64_t(limit) ? uint64_t(limit) : 1);   // 0 lowers nothing: a limit of 0 bytes is 1, past which a byte is too much
            }
            auto t = co_await r.async_text();
            if (!t) {
                w.set_status(t.error().code() == net::errc::body_too_large ? 413 : 400);
                co_return;
            }
            if (t->size() > limit) {
                w.set_status(413);
                co_return;
            }
            content = std::move(*t);   // the request's string, one word: the methods read it, never a copy
        }
        tracked_ptr<State> keep = s;
        // What the answer streams or cuts, taken out of the outcome: the
        // request's fields and the outcome live in a scope that ends before
        // the flush and the stream, which the peer holds by not reading
        // (DESIGN 1429)
        bool cut = false;
        int stream = -1;
        uint64_t stream_at = 0, stream_end = 0;
        {
            // rules-lint: ok the request's fields (the head's limit), made after the body's read and moved into the blocking job's closure at its await, the only suspension of their scope; the job moves them out of its closure and frees them when it ends
            detail::DavRequest q;
            q.method = std::string(m);
            q.content = std::move(content);
            auto get = [&](const char* name) { return std::string(r.header(name).as_string_view()); };
            q.path = std::string(r.url().path().as_string_view());
            q.host = std::string(r.url().host().as_string_view());
            if (q.host.empty()) {
                q.host = get("Host");
                if (auto colon = q.host.rfind(':'); colon != std::string::npos && q.host.find(']') == std::string::npos) {
                    q.host.erase(colon);
                }
            }
            q.depth = get("Depth");
            q.destination = get("Destination");
            q.overwrite = get("Overwrite");
            q.if_h = get("If");
            q.timeout = get("Timeout");
            q.lock_token = get("Lock-Token");
            q.range = get("Range");
            q.if_range = get("If-Range");
            if (s->cfg.principal) {
                q.principal = std::string(s->cfg.principal(r).as_string_view());
            }
            // whose share of the lock table a LOCK, and of the dead properties'
            // bytes a PROPPATCH or a COPY, counts in: the principal, else the
            // user an authentication middleware let in, else the remote address
            // (made for those alone), a name longer than 64 bytes as its
            // SHA-256 (net::detail::client_key: the key a row keeps is bounded)
            if (q.method != "LOCK" && q.method != "PROPPATCH" && q.method != "COPY") {
            } else if (!q.principal.empty()) {
                q.client = net::detail::client_key("p:", q.principal);
            } else if (string user = r.authenticated_user(); !user.empty()) {
                q.client = net::detail::client_key("u:", user.as_string_view());
            } else {
                q.client = net::detail::client_key("a:", r.remote_endpoint().address().unmap().to_string().as_string_view());   // an IPv4-mapped address as its IPv4 address (DESIGN 1102)
            }
            // A short request on the server's own directory is done here when
            // the tree's lock is free (a hop to the pool and back costs more
            // than its work); the rest, and every request that finds the lock
            // taken, on the blocking pool (DESIGN 1045)
            // rules-lint: ok empty across the blocking job's await that fills it, the only suspension of its scope; its body and fields given to the writer before the scope ends
            detail::DavOutcome out;
            if (!s->try_handle(q, out)) {
                // the fields moved out of the closure into the job's own
                // frame, freed on the pool when the job ends: the closure
                // lives in the job's managed state until its sweep, and
                // plain memory left in it would wait for that sweep
                out = co_await async::spawn_blocking([keep, q = std::move(q)]() mutable {
                    const detail::DavRequest fields = std::move(q);
                    return keep->handle(fields);
                });
            }
            w.set_status(out.status);
            for (auto& [k, v] : out.headers) {
                w.set_header(string(k), string(v));
            }
            if (!out.content_type.empty()) {
                w.set_header(string("Content-Type"), string(out.content_type));
            }
            if (!out.body.empty() && !out.head) {
                w.write(std::string_view(out.body.data(), out.body.size()));   // the text form: the bytes where they lie
            }
            cut = out.cut;
            stream = out.stream;
            stream_at = out.stream_at;
            stream_end = out.stream_end;
        }
        if (cut) {
            // short of the Content-Length declared: the head and what came sent
            // (the declared length kept by the flush), then the connection broken off
            (void)co_await w.async_flush();
            http::detail::WriterAccess::abort(w);
            co_return;
        }
        if (stream >= 0) {
            co_await _co_stream(keep, w, stream, stream_at, stream_end);
        }
    }

    auto server::_co_stream(tracked_ptr<State> s, http::response_writer w, int handle, uint64_t at, uint64_t end) noexcept -> async::task<> {
        for (;;) {
            if (!co_await w.async_flush()) {
                break;   // the client went away
            }
            if (at >= end) {
                break;
            }
            const size_t n = end - at < detail::DavChunk ? size_t(end - at) : detail::DavChunk;
            auto block = co_await async::spawn_blocking([s, handle, at, n] { return detail::dav_read_block(s->dav, handle, at, n); });
            if (block.size() != n) {
                http::detail::WriterAccess::abort(w);
                break;
            }
            at += n;
            w.write(block);   // the text form: the bytes where they lie
        }
        (void)co_await async::spawn_blocking([s, handle] {
            detail::DavGuard g(s->dav.lock);
            s->dav.fs.close(handle);
            return true;
        });
    }

}

namespace sgcl::inline v1::net::webdav {
    namespace detail {
        std::string dav_escape(std::string_view p) {
            static constexpr char hex[] = "0123456789ABCDEF";
            std::string out;
            out.reserve(p.size());
            for (char ch : p) {
                uint8_t c = uint8_t(ch);
                bool keep = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_' || c == '~' || c == '/';
                if (keep) {
                    out += ch;
                } else {
                    out += '%';
                    out += hex[c >> 4];
                    out += hex[c & 15];
                }
            }
            return out;
        }

        std::string dav_xml_escape(std::string_view s) {
            std::string out;
            out.reserve(s.size());
            size_t i = 0, n = s.size();
            while (i < n) {
                uint8_t c = uint8_t(s[i]);
                if (c < 0x80) {
                    switch (c) {
                        case '&': out += "&amp;"; break;
                        case '<': out += "&lt;"; break;
                        case '>': out += "&gt;"; break;
                        case '"': out += "&quot;"; break;
                        default:
                            if (c < 0x20 && c != '\t' && c != '\n' && c != '\r') {
                                out += "\xEF\xBF\xBD";
                            } else {
                                out += char(c);
                            }
                    }
                    ++i;
                    continue;
                }
                // a sequence of UTF-8 (RFC 3629): its length, the bounds of its second byte
                size_t len = c >= 0xC2 && c <= 0xDF ? 2 : c >= 0xE0 && c <= 0xEF ? 3 : c >= 0xF0 && c <= 0xF4 ? 4 : 0;
                uint8_t lo = c == 0xE0 ? 0xA0 : c == 0xF0 ? 0x90 : 0x80;
                uint8_t hi = c == 0xED ? 0x9F : c == 0xF4 ? 0x8F : 0xBF;
                bool ok = len != 0 && i + len <= n;
                for (size_t k = 1; ok && k < len; ++k) {
                    uint8_t b = uint8_t(s[i + k]);
                    ok = k == 1 ? b >= lo && b <= hi : (b & 0xC0) == 0x80;
                }
                ok = ok && !(c == 0xEF && uint8_t(s[i + 1]) == 0xBF && (uint8_t(s[i + 2]) & 0xFE) == 0xBE);   // U+FFFE, U+FFFF
                if (ok) {
                    out.append(s.data() + i, len);
                    i += len;
                } else {
                    out += "\xEF\xBF\xBD";
                    ++i;
                }
            }
            return out;
        }

        std::string dav_http_date(int64_t secs) {
            std::time_t t = std::time_t(secs);
            std::tm tm{};
            ::gmtime_r(&t, &tm);
            char buf[64];
            std::strftime(buf, sizeof buf, "%a, %d %b %Y %H:%M:%S GMT", &tm);
            return buf;
        }

        std::string dav_iso_date(int64_t secs) {
            std::time_t t = std::time_t(secs);
            std::tm tm{};
            ::gmtime_r(&t, &tm);
            char buf[64];
            std::strftime(buf, sizeof buf, "%Y-%m-%dT%H:%M:%SZ", &tm);
            return buf;
        }

        std::string_view dav_content_type(std::string_view name) {
            size_t dot = name.rfind('.');
            std::string_view ext = dot == std::string_view::npos ? std::string_view() : name.substr(dot + 1);
            struct T {
                std::string_view ext, type;
            };
            static constexpr T types[] = {{"txt", "text/plain"}, {"html", "text/html"}, {"htm", "text/html"}, {"css", "text/css"}, {"js", "text/javascript"},
                                          {"json", "application/json"}, {"xml", "application/xml"}, {"pdf", "application/pdf"}, {"png", "image/png"},
                                          {"jpg", "image/jpeg"}, {"jpeg", "image/jpeg"}, {"gif", "image/gif"}, {"svg", "image/svg+xml"}, {"zip", "application/zip"},
                                          {"md", "text/markdown"}, {"csv", "text/csv"}};
            for (auto& t : types) {
                if (t.ext.size() == ext.size()) {
                    bool same = true;
                    for (size_t i = 0; i < ext.size() && same; ++i) {
                        same = char(ext[i] | 0x20) == t.ext[i];
                    }
                    if (same) {
                        return t.type;
                    }
                }
            }
            return "application/octet-stream";
        }

        bool dav_infinity(std::string_view depth) noexcept {
            constexpr std::string_view word = "infinity";
            if (depth.size() != word.size()) {
                return false;
            }
            unsigned diff = 0;
            for (size_t i = 0; i < word.size(); ++i) {
                diff |= unsigned(uint8_t(depth[i]) | 0x20) ^ uint8_t(word[i]);
            }
            return diff == 0;
        }

        int dav_status_of(int e) noexcept {
            switch (e) {
                case 0: return 200;
                case DavOutside: return 404;
                case ENOENT: return 404;
                case ENOTDIR: return 409;
                case EEXIST: return 405;
                case EACCES: case EPERM: case ELOOP: return 403;
                // a refusal for space, of the medium or of the tree's own
                // limits (memory_fs: max_bytes ENOSPC, max_file EFBIG; a
                // quota EDQUOT): 507 Insufficient Storage (RFC 4918 §11.5;
                // a COPY or a MOVE whose destination has no room, §9.8.5),
                // never 500. A PUT's content past one file's limit (EFBIG)
                // is 413 instead (RFC 9110 §15.5.14: it never fits, 507 is
                // a temporary condition), as is a body past max_body
                case ENOSPC: return 507;
                case EFBIG: return 507;
#if defined(EDQUOT)
                case EDQUOT: return 507;
#endif
                case ENOTEMPTY: return 409;
                case EISDIR: return 405;
                case ENAMETOOLONG: return 414;   // a path longer than a name may be (io::fs)
                default: return 500;
            }
        }

        bool dav_unprefix(std::string_view prefix, std::string& p) noexcept {
            if (prefix.empty()) {
                return true;
            }
            if (p.compare(0, prefix.size(), prefix) != 0 || (p.size() > prefix.size() && p[prefix.size()] != '/')) {
                return false;
            }
            p.erase(0, prefix.size());
            return true;
        }

        int dav_rel(DavState& s, std::string_view prefix, std::string_view url_path, std::string& rel, bool follow) {
            std::string p = net::detail::url_unescape(url_path);
            if (!dav_unprefix(prefix, p)) {
                return DavOutside;
            }
            if (p.empty()) {
                p = "/";
            }
            return sd::resolve(s.fs, p, "/", follow, rel);
        }

        int dav_new_rel(DavState& s, std::string_view prefix, std::string_view url_path, std::string& rel) {
            std::string p = net::detail::url_unescape(url_path);
            if (!dav_unprefix(prefix, p)) {
                return 404;
            }
            while (p.size() > 1 && p.back() == '/') {
                p.pop_back();
            }
            size_t slash = p.rfind('/');
            std::string parent_rel;
            if (sd::resolve(s.fs, slash == std::string::npos ? std::string("/") : p.substr(0, slash + 1), "/", true, parent_rel)) {
                return 409;   // a parent that is not there
            }
            std::string leaf = slash == std::string::npos ? p : p.substr(slash + 1);
            if (leaf.empty() || leaf == "." || leaf == "..") {
                return 403;
            }
            rel = parent_rel.empty() ? leaf : parent_rel + "/" + leaf;
            return 0;
        }

        std::string dav_href(std::string_view prefix, const std::string& rel, bool collection) {
            std::string h(prefix);
            h += '/';
            h += rel;
            if (collection && !rel.empty()) {
                h += '/';
            }
            return dav_escape(h);
        }

        bool dav_busy(const DavState& s, const std::string& rel, bool subtree) noexcept {
            for (auto& b : s.busy) {
                if (b == rel || dav_inside(rel, b) || (subtree && dav_inside(b, rel))) {
                    return true;
                }
            }
            return false;
        }

        const DavLock* DavLockTable::find(std::string_view token) const noexcept {
            ++_steps;
            auto it = _by_token.find(token);
            return it == _by_token.end() ? nullptr : &it->second;
        }

        size_t DavLockTable::held_by(std::string_view client) const noexcept {
            auto it = _held.find(client);
            return it == _held.end() ? 0 : it->second;
        }

        const DavLock& DavLockTable::insert(DavLock l) {
            if (const DavLock* old = find(l.token)) {
                erase(*old);
            }
            auto it = _by_token.emplace(l.token, std::move(l)).first;
            const DavLock* p = &it->second;
            _by_root.insert(p);
            if (p->expires) {
                _by_deadline.insert(p);
            }
            auto h = _held.find(p->client);
            if (h == _held.end()) {
                h = _held.emplace(p->client, size_t(0)).first;
            }
            ++h->second;
            _deep += p->deep;
            return *p;
        }

        void DavLockTable::erase(const DavLock& l) {
            auto it = _by_token.find(l.token);
            if (it == _by_token.end()) {
                return;
            }
            const DavLock* p = &it->second;
            _by_root.erase(p);
            if (p->expires) {
                _by_deadline.erase(p);
            }
            if (auto h = _held.find(p->client); h != _held.end() && --h->second == 0) {
                _held.erase(h);
            }
            _deep -= p->deep;
            _by_token.erase(it);
        }

        void DavLockTable::renew(const DavLock& l, int64_t timeout, int64_t expires) {
            auto it = _by_token.find(l.token);
            if (it == _by_token.end()) {
                return;
            }
            DavLock& m = it->second;
            if (m.expires) {
                _by_deadline.erase(&m);   // out of the order its old deadline keeps it in, before the deadline changes
            }
            m.timeout = timeout;
            m.expires = expires;
            if (m.expires) {
                _by_deadline.insert(&m);
            }
        }

        void DavLockTable::expire(int64_t now) {
            ++_steps;
            while (!_by_deadline.empty() && (*_by_deadline.begin())->expires < now) {
                ++_steps;
                erase(**_by_deadline.begin());
            }
        }

        void dav_expire(DavState& s) {
            s.locks.expire(dav_now());
        }

        std::vector<const DavLock*> dav_locks_on(DavState& s, const std::string& rel) {
            dav_expire(s);
            std::vector<const DavLock*> out;
            s.locks.each_covering(rel, [&](const DavLock& l) {
                out.push_back(&l);
                return true;
            });
            return out;
        }

        bool dav_parse_if(std::string_view h, std::vector<DavIfList>& out) {
            size_t i = 0;
            const size_t n = h.size();
            auto ws = [&] {
                while (i < n && (h[i] == ' ' || h[i] == '\t' || h[i] == '\r' || h[i] == '\n')) {
                    ++i;
                }
            };
            // "<...>" from i: its inside, i past it; false when it does not close or is empty
            auto coded = [&](std::string& v) {
                size_t close = h.find('>', i + 1);
                if (close == std::string_view::npos || close == i + 1) {
                    return false;
                }
                v.assign(h.substr(i + 1, close - i - 1));
                i = close + 1;
                return true;
            };
            int mode = 0;          // 1: no-tag lists, 2: tagged lists
            bool listed = true;    // the last tag has a list
            std::string tag;
            for (;;) {
                ws();
                if (i == n) {
                    break;
                }
                if (h[i] == '<') {
                    if (mode == 1 || !listed || !coded(tag)) {
                        return false;
                    }
                    mode = 2;
                    listed = false;
                    continue;
                }
                if (h[i] != '(') {
                    return false;
                }
                ++i;
                if (mode == 0) {
                    mode = 1;
                }
                DavIfList list;
                if (mode == 2) {
                    list.tag = tag;
                }
                for (;;) {
                    ws();
                    if (i == n) {
                        return false;
                    }
                    if (h[i] == ')') {
                        ++i;
                        break;
                    }
                    DavCondition c;
                    if (n - i >= 3 && (h[i] | 0x20) == 'n' && (h[i + 1] | 0x20) == 'o' && (h[i + 2] | 0x20) == 't') {
                        c.negate = true;
                        i += 3;
                        ws();
                        if (i == n) {
                            return false;
                        }
                    }
                    if (h[i] == '<') {
                        if (!coded(c.value)) {
                            return false;
                        }
                    } else if (h[i] == '[') {
                        size_t start = ++i;
                        if (n - i >= 2 && h[i] == 'W' && h[i + 1] == '/') {
                            i += 2;
                        }
                        if (i == n || h[i] != '"') {
                            return false;
                        }
                        size_t q = h.find('"', i + 1);
                        if (q == std::string_view::npos || q + 1 >= n || h[q + 1] != ']') {
                            return false;
                        }
                        c.etag = true;
                        c.value.assign(h.substr(start, q + 1 - start));
                        i = q + 2;
                    } else {
                        return false;
                    }
                    if (list.conditions.size() >= DavMaxIfLists) {
                        return false;   // past the lists' and conditions' cap: each list is resolved under the lock
                    }
                    list.conditions.push_back(std::move(c));
                }
                if (list.conditions.empty() || out.size() >= DavMaxIfLists) {
                    return false;
                }
                out.push_back(std::move(list));
                listed = true;
            }
            return listed && !out.empty();   // at least one list (§10.4.2): one of white space alone does not read
        }

        std::vector<std::string> dav_submitted(const std::vector<DavIfList>& lists) {
            std::vector<std::string> out;
            for (auto& l : lists) {
                for (auto& c : l.conditions) {
                    if (!c.etag && !c.negate) {
                        out.push_back(c.value);
                    }
                }
            }
            return out;
        }

        bool dav_if_holds(DavState& s, std::string_view prefix, const std::vector<DavIfList>& lists, const std::string& rel, const std::string* drel) {
            if (lists.empty()) {
                return true;
            }
            dav_expire(s);
            for (auto& l : lists) {
                std::string trel = rel;
                bool known = true;
                if (!l.tag.empty()) {
                    std::string path = l.tag;
                    if (auto u = net::url::parse(string(l.tag)); u && !u->scheme().empty()) {
                        path = std::string(u->path().as_string_view());
                    }
                    int e = dav_rel(s, prefix, path, trel, false);
                    known = e == 0 || (e == ENOENT && dav_new_rel(s, prefix, path, trel) == 0);
                }
                bool all = true;
                for (auto& c : l.conditions) {
                    bool v = false;
                    if (!known) {
                        v = false;
                    } else if (c.etag) {
                        sd::Attrs a;
                        v = s.fs.lstat(trel, a) == 0 && dav_etag(a) == c.value;
                    } else if (const DavLock* found = s.locks.find(c.value)) {
                        const DavLock& lk = *found;
                        v = !l.tag.empty() ? dav_covers(lk, trel)
                                           : dav_covers(lk, rel) || dav_inside(lk.root, rel) || (!rel.empty() && dav_covers(lk, dav_parent(rel))) ||
                                                 (drel && (dav_covers(lk, *drel) || dav_inside(lk.root, *drel) || (!drel->empty() && dav_covers(lk, dav_parent(*drel)))));
                    }
                    if (c.negate ? v : !v) {
                        all = false;
                        break;
                    }
                }
                if (all) {
                    return true;
                }
            }
            return false;
        }

        int dav_lock_check(DavState& s, const std::string& rel, bool subtree, const std::vector<std::string>& submitted, const std::string& principal) {
            if (dav_busy(s, rel, subtree)) {
                return 423;   // a COPY, a MOVE or a DELETE at work holds it
            }
            dav_expire(s);
            int st = 0;
            auto check = [&](const DavLock& l) {
                if (!std::binary_search(submitted.begin(), submitted.end(), l.token)) {
                    st = 423;
                } else if (l.principal != principal) {
                    st = 403;
                }
                return st == 0;
            };
            if (s.locks.each_covering(rel, check) && subtree) {
                s.locks.each_inside(rel, check);
            }
            return st;
        }

        std::string dav_lockdiscovery(DavState& s, std::string_view prefix, const std::string& rel, const std::string& principal) {
            std::string out = "<D:lockdiscovery>";
            for (auto* l : dav_locks_on(s, rel)) {
                out += "<D:activelock><D:locktype><D:write/></D:locktype><D:lockscope><D:exclusive/></D:lockscope><D:depth>";
                out += l->deep ? "infinity" : "0";
                out += "</D:depth>";
                if (!l->owner.empty()) {
                    out += "<D:owner>" + l->owner + "</D:owner>";
                }
                out += "<D:timeout>" + (l->timeout ? "Second-" + std::to_string(l->timeout) : std::string("Infinite")) + "</D:timeout>";
                if (l->principal == principal) {
                    // rules-lint: ok no secret: a WebDAV lock token (RFC 4918 section 6.5: a unique id, no credential), shown to its own principal
                    out += "<D:locktoken><D:href>" + l->token + "</D:href></D:locktoken>";
                }
                sd::Attrs ra;
                bool dir = s.fs.lstat(l->root, ra) == 0 && dav_is_dir(ra);
                out += "<D:lockroot><D:href>" + dav_href(prefix, l->root, dir) + "</D:href></D:lockroot></D:activelock>";
            }
            out += "</D:lockdiscovery>";
            return out;
        }

        optional<std::string> dav_live(DavState& s, std::string_view prefix, const std::string& rel, const sd::Attrs& a, std::string_view name,
                                             const std::string& principal) {
            bool dir = dav_is_dir(a);
            std::string leaf = rel.substr(rel.rfind('/') == std::string::npos ? 0 : rel.rfind('/') + 1);
            if (name == "resourcetype") {
                return std::string(dir ? "<D:resourcetype><D:collection/></D:resourcetype>" : "<D:resourcetype/>");
            }
            if (name == "displayname") {
                return "<D:displayname>" + dav_xml_escape(leaf) + "</D:displayname>";
            }
            if (name == "getlastmodified") {
                return "<D:getlastmodified>" + dav_http_date(a.mtime) + "</D:getlastmodified>";
            }
            if (name == "creationdate") {
                return "<D:creationdate>" + dav_iso_date(a.mtime) + "</D:creationdate>";
            }
            if (name == "getetag") {
                return "<D:getetag>" + dav_xml_escape(dav_etag(a)) + "</D:getetag>";
            }
            if (name == "supportedlock") {
                return std::string("<D:supportedlock><D:lockentry><D:lockscope><D:exclusive/></D:lockscope><D:locktype><D:write/></D:locktype></D:lockentry></D:supportedlock>");
            }
            if (name == "lockdiscovery") {
                return dav_lockdiscovery(s, prefix, rel, principal);
            }
            if (!dir && name == "getcontentlength") {
                return "<D:getcontentlength>" + std::to_string(a.size) + "</D:getcontentlength>";
            }
            if (!dir && name == "getcontenttype") {
                return "<D:getcontenttype>" + std::string(dav_content_type(leaf)) + "</D:getcontenttype>";
            }
            return nullopt;
        }

        void dav_response_of(DavState& s, const std::string& prefix, const std::string& rel, const sd::Attrs& a, const DavAsk& ask, const std::string& principal,
                                    std::string& out) {
            bool dir = dav_is_dir(a);
            out += "<D:response><D:href>" + dav_href(prefix, rel, dir) + "</D:href>";
            std::string found, missing;
            auto dead = s.dead.find(rel);
            if (ask.k == DavAsk::kind::names) {
                for (auto n : dav_live_names()) {
                    if (dir && (n == "getcontentlength" || n == "getcontenttype")) {
                        continue;
                    }
                    found += "<D:" + std::string(n) + "/>";
                }
                if (dead != s.dead.end()) {
                    for (auto& [k, v] : dead->second) {
                        size_t close = k.find('}');
                        found += "<x:" + k.substr(close + 1) + " xmlns:x=\"" + dav_xml_escape(k.substr(1, close - 1)) + "\"/>";
                    }
                }
            } else if (ask.k == DavAsk::kind::all) {
                for (auto n : dav_live_names()) {
                    if (auto v = dav_live(s, prefix, rel, a, n, principal)) {
                        found += *v;
                    }
                }
                if (dead != s.dead.end()) {
                    for (auto& [k, v] : dead->second) {
                        found += v.xml;
                    }
                }
            } else {
                for (auto& [ns, name] : ask.props) {
                    optional<std::string> v;
                    if (ns == "DAV:") {
                        v = dav_live(s, prefix, rel, a, name, principal);
                    } else if (dead != s.dead.end()) {
                        auto it = dead->second.find("{" + ns + "}" + name);
                        if (it != dead->second.end()) {
                            v = it->second.xml;
                        }
                    }
                    if (v) {
                        found += *v;
                    } else if (ns == "DAV:") {
                        missing += "<D:" + name + "/>";
                    } else {
                        missing += "<x:" + name + " xmlns:x=\"" + dav_xml_escape(ns) + "\"/>";
                    }
                }
            }
            if (!found.empty() || missing.empty()) {
                out += "<D:propstat><D:prop>" + found + "</D:prop><D:status>HTTP/1.1 200 OK</D:status></D:propstat>";
            }
            if (!missing.empty()) {
                out += "<D:propstat><D:prop>" + missing + "</D:prop><D:status>HTTP/1.1 404 Not Found</D:status></D:propstat>";
            }
            out += "</D:response>";
        }

        size_t dav_props_bytes(const DavProps& m) noexcept {
            size_t n = 0;
            for (auto& [k, v] : m) {
                n += k.size() + v.xml.size();
            }
            return n;
        }

        DavClients::iterator dav_client_row(DavState& s, const std::string& client) {
            return s.dead_clients.try_emplace(client).first;
        }

        void dav_client_sub(DavState& s, DavClients::iterator row, size_t bytes) noexcept {
            row->second.bytes -= bytes;
            if (row->second.bytes == 0 && row->second.held == 0) {
                s.dead_clients.erase(row);
            }
        }

        size_t dav_client_taken(const DavState& s, const std::string& client) noexcept {
            auto it = s.dead_clients.find(client);
            return it != s.dead_clients.end() ? it->second.bytes + it->second.held : 0;
        }

        void dav_props_drop(DavState& s, const DavProps& m) noexcept {
            for (auto& [k, v] : m) {
                dav_client_sub(s, v.owner, k.size() + v.xml.size());
            }
            s.dead_bytes -= dav_props_bytes(m);
        }

        std::vector<std::string> dav_dead_keys(DavState& s, const std::string& rel, bool members) {
            std::vector<std::string> keys;
            if (s.dead.count(rel)) {
                keys.push_back(rel);
            }
            if (members) {
                std::string from = rel.empty() ? std::string() : rel + "/";
                for (auto it = s.dead.lower_bound(from); it != s.dead.end() && dav_inside(it->first, rel); ++it) {
                    keys.push_back(it->first);
                }
            }
            return keys;
        }

        size_t dav_dead_bytes_of(DavState& s, const std::string& rel, bool members) {
            size_t n = 0;
            for (auto& k : dav_dead_keys(s, rel, members)) {
                n += dav_props_bytes(s.dead[k]);
            }
            return n;
        }

        void dav_dead_erase(DavState& s, const std::string& rel, bool members) {
            for (auto& k : dav_dead_keys(s, rel, members)) {
                auto it = s.dead.find(k);
                dav_props_drop(s, it->second);
                s.dead.erase(it);
            }
        }

        void dav_dead_carry(DavState& s, const std::string& rel, const std::string& to, bool members, bool move, const std::string& client) {
            for (auto& k : dav_dead_keys(s, rel, members)) {
                auto it = s.dead.find(k);
                std::string target = to + k.substr(rel.size());
                if (auto old = s.dead.find(target); old != s.dead.end()) {
                    dav_props_drop(s, old->second);   // a stale entry of a path made outside the server
                    s.dead.erase(old);
                    it = s.dead.find(k);
                }
                if (move) {
                    auto props = std::move(it->second);
                    s.dead.erase(it);
                    s.dead[target] = std::move(props);
                } else {
                    // the copies are the COPY's client's: its row, made
                    // before anything is counted, and counted in at once
                    DavProps copy = it->second;
                    if (copy.empty()) {
                        continue;
                    }
                    const auto row = dav_client_row(s, client);
                    for (auto& [name, v] : copy) {
                        v.owner = row;
                    }
                    const size_t n = dav_props_bytes(copy);
                    row->second.bytes += n;
                    s.dead_bytes += n;
                    s.dead[target] = std::move(copy);
                }
            }
        }

        bool DavBudget::take(uint64_t n) noexcept {
            if (n > max_bytes - bytes) {
                return false;
            }
            bytes += n;
            return true;
        }

        namespace {
            // A collection open in a walk over a tree: its entries in the
            // walk's list of them, [begin, end), the next one, and the
            // lengths of its path (and of a copy's target) in the walk's
            // path strings; its entries are the list's last until it ends,
            // so it ends by cutting the list back to begin. The frames hold
            // no copy of what grows with the depth (RULES §14, 9)
            struct DavOpen {
                size_t begin;
                size_t next;
                size_t end;
                size_t from_len;
                size_t to_len;
            };

            using DavOpens = sgcl::detail::SmallVector<DavOpen, 8>;

            // path cut to len, then an entry's name under it ("" the root)
            void dav_child(std::string& path, size_t len, const std::string& name) {
                path.resize(len);
                if (len) {
                    path += '/';
                }
                path += name;
            }

            // The walk's top collection ended: its entries dropped, it popped
            void dav_close(DavOpens& open, std::vector<sd::DirEntry>& all) {
                all.erase(all.begin() + std::ptrdiff_t(open[open.size() - 1].begin), all.end());
                open.resize(open.size() - 1);
            }

            // A regular file's bytes copied, the lock given up after each block
            int dav_copy_file(DavState& s, DavGuard& g, const std::string& from, const std::string& to, const sd::Attrs& a, DavBudget& b) {
                if ((a.permissions & S_IFMT) != S_IFREG) {
                    return EACCES;   // a symlink or a device is not copied
                }
                int in = -1, out = -1;
                if (int e = s.fs.open(from, sd::FxfRead, 0, in)) {
                    return e;
                }
                if (int e = s.fs.open(to, sd::FxfWrite | sd::FxfCreat | sd::FxfTrunc, 0644, out)) {
                    s.fs.close(in);
                    return e;
                }
                std::vector<uint8_t> buf(DavChunk);
                uint64_t at = 0;
                int e = 0;
                for (;;) {
                    size_t got = 0;
                    if ((e = s.fs.read(in, at, buf.data(), buf.size(), got)) || got == 0) {
                        break;
                    }
                    if (!b.take(got)) {
                        e = ENOSPC;
                        break;
                    }
                    if ((e = s.fs.write(out, at, buf.data(), got))) {
                        break;
                    }
                    at += got;
                    dav_yield(g);
                }
                s.fs.close(in);
                s.fs.close(out);
                return e;
            }

            // One entry of a copy: its attributes read, counted, a
            // collection made (dir set) or a file's bytes copied
            int dav_copy_entry(DavState& s, DavGuard& g, const std::string& from, const std::string& to, DavBudget& b, bool& dir) {
                sd::Attrs a;
                if (int e = s.fs.lstat(from, a)) {
                    return e;
                }
                if (!b.entry()) {
                    return ENOSPC;
                }
                dir = dav_is_dir(a);
                if (dir) {
                    if (int e = s.fs.mkdir(to, 0755); e && e != EEXIST) {
                        return e;
                    }
                    return 0;
                }
                return dav_copy_file(s, g, from, to, a, b);
            }
        }

        // The walks over a tree below: loops over the collections open, not
        // a call a level (DESIGN 545, 1213); a client's collections nest as
        // deep as MKCOL makes them, refused past 64 levels below the
        // resource (ELOOP) as before

        int dav_measure_tree(DavState& s, DavGuard& g, const std::string& from, bool deep, DavBudget& b, int depth) {
            if (depth > 64) {
                return ELOOP;
            }
            sd::Attrs a;
            if (int e = s.fs.lstat(from, a)) {
                return e;
            }
            if (!b.entry() || (!dav_is_dir(a) && !b.take(a.size))) {
                return ENOSPC;
            }
            if (!dav_is_dir(a) || !deep) {
                return 0;
            }
            std::vector<sd::DirEntry> all;
            std::string path = from;
            DavOpens open;
            if (int e = s.fs.list(path, all)) {
                return e;
            }
            open.push_back({0, 0, all.size(), path.size(), 0});
            while (!open.empty()) {
                DavOpen& o = open[open.size() - 1];
                if (o.next == o.end) {
                    dav_close(open, all);
                    dav_yield(g);
                    continue;
                }
                const sd::DirEntry& en = all[o.next++];
                if (en.name == "." || en.name == "..") {
                    continue;
                }
                if (!dav_is_dir(en.attrs)) {
                    if (!b.entry() || !b.take(en.attrs.size)) {
                        return ENOSPC;
                    }
                    continue;
                }
                // a collection: its attributes read again, then its entries
                if (depth + int(open.size()) > 64) {
                    return ELOOP;
                }
                dav_child(path, o.from_len, en.name);
                if (int e = s.fs.lstat(path, a)) {
                    return e;
                }
                if (!b.entry() || (!dav_is_dir(a) && !b.take(a.size))) {
                    return ENOSPC;
                }
                if (!dav_is_dir(a)) {
                    continue;
                }
                const size_t begin = all.size();
                if (int e = s.fs.list(path, all)) {
                    return e;
                }
                open.push_back({begin, begin, all.size(), path.size(), 0});
            }
            return 0;
        }

        int dav_copy_tree(DavState& s, DavGuard& g, const std::string& from, const std::string& to, bool deep, DavBudget& b, int depth) {
            if (depth > 64) {
                return ELOOP;
            }
            bool dir = false;
            if (int e = dav_copy_entry(s, g, from, to, b, dir)) {
                return e;
            }
            if (!dir || !deep) {
                return 0;
            }
            std::vector<sd::DirEntry> all;
            std::string f = from, t = to;
            DavOpens open;
            if (int e = s.fs.list(f, all)) {
                return e;
            }
            open.push_back({0, 0, all.size(), f.size(), t.size()});
            while (!open.empty()) {
                DavOpen& o = open[open.size() - 1];
                if (o.next == o.end) {
                    dav_close(open, all);
                    if (!open.empty()) {
                        dav_yield(g);   // after each entry of the collection around it
                    }
                    continue;
                }
                const sd::DirEntry& en = all[o.next++];
                if (en.name == "." || en.name == "..") {
                    continue;
                }
                if (depth + int(open.size()) > 64) {
                    return ELOOP;
                }
                dav_child(f, o.from_len, en.name);
                dav_child(t, o.to_len, en.name);
                if (int e = dav_copy_entry(s, g, f, t, b, dir)) {
                    return e;
                }
                if (!dir) {
                    dav_yield(g);
                    continue;
                }
                const size_t begin = all.size();
                if (int e = s.fs.list(f, all)) {
                    return e;
                }
                open.push_back({begin, begin, all.size(), f.size(), t.size()});
            }
            return 0;
        }

        int dav_remove_tree(DavState& s, DavGuard& g, const std::string& rel, int depth) {
            if (depth > 64) {
                return ELOOP;
            }
            sd::Attrs a;
            if (int e = s.fs.lstat(rel, a)) {
                return e;
            }
            if (!dav_is_dir(a)) {
                return s.fs.remove(rel);
            }
            std::vector<sd::DirEntry> all;
            std::string path = rel;
            DavOpens open;
            if (int e = s.fs.list(path, all)) {
                return e;
            }
            open.push_back({0, 0, all.size(), path.size(), 0});
            for (;;) {
                DavOpen& o = open[open.size() - 1];
                if (o.next == o.end) {
                    const size_t len = o.from_len;
                    dav_close(open, all);
                    path.resize(len);
                    if (open.empty()) {
                        return path.empty() ? 0 : s.fs.rmdir(path);
                    }
                    if (int e = s.fs.rmdir(path)) {
                        return e;
                    }
                    dav_yield(g);
                    continue;
                }
                const sd::DirEntry& en = all[o.next++];
                if (en.name == "." || en.name == "..") {
                    continue;
                }
                if (depth + int(open.size()) > 64) {
                    return ELOOP;
                }
                dav_child(path, o.from_len, en.name);
                if (int e = s.fs.lstat(path, a)) {
                    return e;
                }
                if (!dav_is_dir(a)) {
                    if (int e = s.fs.remove(path)) {
                        return e;
                    }
                    dav_yield(g);
                    continue;
                }
                const size_t begin = all.size();
                if (int e = s.fs.list(path, all)) {
                    return e;
                }
                open.push_back({begin, begin, all.size(), path.size(), 0});
            }
        }

        std::string dav_hidden_name(const std::string& rel, const char* kind) {
            uint8_t r[8];
            crypto::random::fill(span<byte>(reinterpret_cast<byte*>(r), sizeof r));
            char tail[48];
            std::snprintf(tail, sizeof tail, ".dav-%s-%02x%02x%02x%02x%02x%02x%02x%02x", kind, r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7]);
            std::string parent = dav_parent(rel);
            return parent.empty() ? std::string(tail) : parent + "/" + tail;
        }

        std::string dav_new_token() {
            uint8_t r[16];
            crypto::random::fill(span<byte>(reinterpret_cast<byte*>(r), sizeof r));
            r[6] = uint8_t((r[6] & 0x0F) | 0x40);
            r[8] = uint8_t((r[8] & 0x3F) | 0x80);
            char uuid[64];
            std::snprintf(uuid, sizeof uuid, "urn:uuid:%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x", r[0], r[1], r[2], r[3], r[4], r[5], r[6],
                          r[7], r[8], r[9], r[10], r[11], r[12], r[13], r[14], r[15]);
            return uuid;
        }

        std::string dav_read_block(DavState& s, int handle, uint64_t at, size_t n) {
            std::string out(n, '\0');
            size_t have = 0;
            DavGuard g(s.lock);
            while (have < n) {
                size_t got = 0;
                if (s.fs.read(handle, at + have, reinterpret_cast<uint8_t*>(out.data()) + have, n - have, got) || got == 0) {
                    break;
                }
                have += got;
            }
            out.resize(have);
            return out;
        }

        bool dav_short(const DavRequest& q) noexcept {
            if (q.method == "LOCK") {
                // its body parsed under the tree's lock: on the worker only up to the bound
                return (q.content.empty() ? q.body.size() : q.content.size()) <= DavInlineLockBody;
            }
            return q.method == "UNLOCK" || q.method == "OPTIONS";
        }

        DavOutcome dav_handle(DavState& s, const DavSettings& cfg, const DavRequest& q) {
            DavGuard g(s.lock);
            return dav_handle(s, cfg, q, g);
        }

        DavOutcome dav_handle(DavState& s, const DavSettings& cfg, const DavRequest& q, DavGuard& g) {
            // the body: the request's own string as the server read it, else the one a caller gave (a test's)
            const string body = q.content.empty() ? string(q.body) : q.content;
            DavOutcome o;
            const std::string& method = q.method;
            // whose share a LOCK, a PROPPATCH and a COPY count in (DavRequest::client)
            const std::string& client = q.client.empty() ? q.principal : q.client;
            std::string rel;
            bool writing = method == "PUT" || method == "DELETE" || method == "MKCOL" || method == "MOVE" || method == "COPY" || method == "PROPPATCH" || method == "LOCK" ||
                           method == "UNLOCK";
            if (writing && cfg.read_only) {
                o.status = 403;
                return o;
            }
            std::vector<DavIfList> lists;
            if (method != "OPTIONS" && !q.if_h.empty() && !dav_parse_if(q.if_h, lists)) {
                o.status = 400;   // an If header that does not read (§10.4.2)
                return o;
            }
            const std::vector<std::string> submitted = dav_submitted(lists);
            // the same sorted, for the lock checks' binary search (submitted keeps the If header's order, which a refresh follows)
            std::vector<std::string> granted = submitted;
            std::sort(granted.begin(), granted.end());
            int re = dav_rel(s, cfg.prefix, q.path, rel, method != "DELETE" && method != "MOVE" && method != "LOCK" && method != "UNLOCK");
            if (re && !(re == ENOENT && (method == "PUT" || method == "MKCOL" || method == "LOCK"))) {
                o.status = dav_status_of(re);
                return o;
            }
            if (re == ENOENT) {
                // a new resource: its parent must resolve
                if (int st = dav_new_rel(s, cfg.prefix, q.path, rel)) {
                    o.status = st;
                    return o;
                }
            }
            sd::Attrs a;
            int se = s.fs.lstat(rel, a);
            if (method == "OPTIONS") {
                o.headers.push_back({"DAV", "1, 2"});
                o.headers.push_back({"Allow", "OPTIONS, GET, HEAD, PUT, DELETE, PROPFIND, PROPPATCH, MKCOL, COPY, MOVE, LOCK, UNLOCK"});
                o.headers.push_back({"MS-Author-Via", "DAV"});
                return o;
            }
            if (method == "GET" || method == "HEAD") {
                if (se) {
                    o.status = dav_status_of(se);
                    return o;
                }
                if (!dav_if_holds(s, cfg.prefix, lists, rel, nullptr)) {
                    o.status = 412;   // the If header holds for every method (§10.4)
                    return o;
                }
                o.head = method == "HEAD";
                if (dav_is_dir(a)) {
                    // a collection: a plain list of its members' names, one a line
                    std::vector<sd::DirEntry> entries;
                    if (int e = s.fs.list(rel, entries)) {
                        o.status = dav_status_of(e);
                        return o;
                    }
                    for (auto& en : entries) {
                        if (en.name != "." && en.name != ".." && !dav_hidden(en.name)) {
                            o.body += en.name + (dav_is_dir(en.attrs) ? "/" : "") + "\n";
                        }
                    }
                    o.content_type = "text/plain; charset=utf-8";
                    return o;
                }
                const std::string etag = dav_etag(a);
                const std::string modified = dav_http_date(a.mtime);
                o.content_type = std::string(dav_content_type(rel));
                o.headers.push_back({"ETag", etag});
                o.headers.push_back({"Last-Modified", modified});
                o.headers.push_back({"Accept-Ranges", "bytes"});
                uint64_t start = 0, length = a.size;
                // one range of a GET answered with 206 (RFC 9110 §14), several with
                // the whole file, a HEAD's ignored (§14.2); an If-Range of another
                // validator gets the whole file (a weak tag never matches: the
                // strong comparison of §13.1.5)
                std::string_view if_range = q.if_range;
                while (!if_range.empty() && (if_range.front() == ' ' || if_range.front() == '\t')) {
                    if_range.remove_prefix(1);
                }
                while (!if_range.empty() && (if_range.back() == ' ' || if_range.back() == '\t')) {
                    if_range.remove_suffix(1);
                }
                if (!o.head && !q.range.empty() && (if_range.empty() || if_range == etag || if_range == modified)) {
                    auto rs = http::detail::parse_ranges(q.range, a.size);
                    if (rs.verdict == http::detail::RangeVerdict::unsatisfiable || rs.verdict == http::detail::RangeVerdict::invalid) {
                        o.status = 416;
                        o.headers.push_back({"Content-Range", http::detail::content_range(nullptr, a.size)});
                        o.content_type.clear();
                        return o;
                    }
                    if (rs.verdict == http::detail::RangeVerdict::ranges && rs.ranges.size() == 1) {
                        start = rs.ranges[0].start;
                        length = rs.ranges[0].length;
                        o.status = 206;
                        o.headers.push_back({"Content-Range", http::detail::content_range(&rs.ranges[0], a.size)});
                    }
                }
                // the length the response declares: a body sent whole is
                // framed by what it holds, a streamed one by this
                o.headers.push_back({"Content-Length", std::to_string(length)});
                if (o.head || length == 0) {
                    return o;
                }
                int h = -1;
                if (int e = s.fs.open(rel, sd::FxfRead, 0, h)) {
                    o.status = dav_status_of(e);
                    return o;
                }
                // the first block now, the rest streamed by the server a block at a time
                const size_t first = length < DavChunk ? size_t(length) : DavChunk;
                o.body.resize(first);
                size_t have = 0;
                while (have < first) {
                    size_t got = 0;
                    if (s.fs.read(h, start + have, reinterpret_cast<uint8_t*>(o.body.data()) + have, first - have, got) || got == 0) {
                        break;
                    }
                    have += got;
                }
                o.body.resize(have);
                if (have == first && first < length) {
                    o.stream = h;
                    o.stream_at = start + first;
                    o.stream_end = start + length;
                    return o;
                }
                s.fs.close(h);
                if (have == 0 && first > 0) {
                    // nothing read where the length promised bytes: an error, not an empty file
                    o = DavOutcome();
                    o.status = 500;
                    return o;
                }
                o.cut = have < first;   // the file shrank since its lstat: what came, then the connection broken off
                return o;
            }
            if (method == "PUT") {
                if (se == 0 && dav_is_dir(a)) {
                    o.status = 405;
                    return o;
                }
                if (!dav_if_holds(s, cfg.prefix, lists, rel, nullptr)) {
                    o.status = 412;
                    return o;
                }
                if (int st = dav_lock_check(s, rel, false, granted, q.principal)) {
                    o.status = st;
                    return o;
                }
                if (se == ENOENT) {
                    if (int st = dav_lock_check(s, dav_parent(rel), false, granted, q.principal)) {
                        o.status = st;   // a member added to a locked collection (§7.4)
                        return o;
                    }
                }
                // written under a hidden name beside it, in blocks with the lock given
                // up between them, then renamed into place: a reader sees the old file
                // or the new one whole, two PUTs never mix, a failed one leaves the old
                if (se == 0) {
                    // the file's own permission asked first: a read-only file stays one, as
                    // a write into it would have been refused (the rename needs only the
                    // directory's)
                    int probe = -1;
                    if (int e = s.fs.open(rel, sd::FxfWrite, 0, probe)) {
                        o.status = dav_status_of(e);
                        return o;
                    }
                    s.fs.close(probe);
                }
                const std::string part = dav_hidden_name(rel, "part");
                int h = -1;
                if (int e = s.fs.open(part, sd::FxfWrite | sd::FxfCreat | sd::FxfTrunc, se == 0 ? (a.permissions & 0777) : 0644, h)) {
                    o.status = dav_status_of(e);
                    return o;
                }
                DavHold hold(s);   // a COPY, a MOVE or a DELETE of the collection waits for it (423)
                hold.add(part);
                int e = 0;
                bool paused = false;
                // the content: the request's own string as the server read it, else the body a caller gave
                const std::string_view content = body.as_string_view();
                for (size_t at = 0; at < content.size() && !e;) {
                    size_t n = content.size() - at < DavPutChunk ? content.size() - at : DavPutChunk;
                    e = s.fs.write(h, at, reinterpret_cast<const uint8_t*>(content.data()) + at, n);
                    at += n;
                    if (at < content.size()) {
                        dav_yield(g);
                        paused = true;
                    }
                }
                s.fs.close(h);
                int now = se;
                if (!e && paused) {
                    // the checks again: the tree and its locks may have changed during the pauses
                    sd::Attrs na;
                    now = s.fs.lstat(rel, na);
                    int st = 0;
                    if (now == 0 && dav_is_dir(na)) {
                        st = 405;
                    } else if (!dav_if_holds(s, cfg.prefix, lists, rel, nullptr)) {
                        st = 412;
                    } else if ((st = dav_lock_check(s, rel, false, granted, q.principal)) == 0 && now == ENOENT) {
                        st = dav_lock_check(s, dav_parent(rel), false, granted, q.principal);
                    }
                    if (st) {
                        (void)s.fs.remove(part);
                        o.status = st;
                        return o;
                    }
                }
                if (!e) {
                    e = s.fs.rename(part, rel, true);
                }
                if (e) {
                    (void)s.fs.remove(part);
                    o.status = e == EFBIG ? 413 : dav_status_of(e);   // the content past one file's limit: never fits (RFC 9110 §15.5.14)
                    return o;
                }
                o.status = now == ENOENT ? 201 : 204;
                return o;
            }
            if (method == "MKCOL") {
                if (!body.empty()) {
                    o.status = 415;   // a body MKCOL does not know (§9.3)
                    return o;
                }
                if (se == 0) {
                    o.status = 405;
                    return o;
                }
                if (!dav_if_holds(s, cfg.prefix, lists, rel, nullptr)) {
                    o.status = 412;
                    return o;
                }
                if (int st = dav_lock_check(s, dav_parent(rel), false, granted, q.principal)) {
                    o.status = st;
                    return o;
                }
                if (int st = dav_lock_check(s, rel, false, granted, q.principal)) {
                    o.status = st;   // a path a COPY or a MOVE at work makes
                    return o;
                }
                int e = s.fs.mkdir(rel, 0755);
                o.status = e ? dav_status_of(e) : 201;
                return o;
            }
            if (method == "DELETE") {
                if (se) {
                    o.status = dav_status_of(se);
                    return o;
                }
                if (rel.empty()) {
                    o.status = 403;   // the root is not deleted
                    return o;
                }
                if (!dav_if_holds(s, cfg.prefix, lists, rel, nullptr)) {
                    o.status = 412;
                    return o;
                }
                if (int st = dav_lock_check(s, rel, true, granted, q.principal)) {
                    o.status = st;
                    return o;
                }
                if (int st = dav_lock_check(s, dav_parent(rel), false, granted, q.principal)) {
                    o.status = st;   // a member taken from a locked collection (§7.4)
                    return o;
                }
                DavHold hold(s);   // nothing made under it while the lock is given up between entries
                hold.add(rel);
                int e = dav_remove_tree(s, g, rel);
                // the locks and dead properties of what is gone (the members' too: a new
                // resource there starts with none); of all of it when it went whole
                {
                    std::vector<const DavLock*> gone;   // rel's and those under it, found through the index
                    auto of_gone = [&](const DavLock& l) {
                        sd::Attrs la;
                        if (!e || s.fs.lstat(l.root, la) != 0) {
                            gone.push_back(&l);
                        }
                        return true;
                    };
                    s.locks.each_covering(rel, [&](const DavLock& l) { return l.root == rel ? of_gone(l) : true; });
                    s.locks.each_inside(rel, of_gone);
                    for (const DavLock* l : gone) {
                        s.locks.erase(*l);
                    }
                }
                for (auto& k : dav_dead_keys(s, rel, true)) {
                    sd::Attrs ka;
                    if (!e || s.fs.lstat(k, ka) != 0) {
                        auto it = s.dead.find(k);
                        dav_props_drop(s, it->second);
                        s.dead.erase(it);
                    }
                }
                o.status = e ? dav_status_of(e) : 204;
                return o;
            }
            if (method == "COPY" || method == "MOVE") {
                if (se) {
                    o.status = dav_status_of(se);
                    return o;
                }
                if (q.destination.empty()) {
                    o.status = 400;
                    return o;
                }
                const bool move = method == "MOVE";
                bool deep = true;
                if (!move && !q.depth.empty()) {
                    // a COPY takes Depth 0 or infinity alone (§9.8.3)
                    if (q.depth == "0") {
                        deep = false;
                    } else if (!dav_infinity(q.depth)) {
                        o.status = 400;
                        return o;
                    }
                }
                // Destination: an absolute URL of this server, or an absolute path
                std::string dest_path = q.destination;
                if (auto u = net::url::parse(string(q.destination)); u && !u->scheme().empty()) {
                    if (!q.host.empty() && std::string(u->host().as_string_view()) != q.host) {
                        o.status = 502;   // another server (§9.8.5)
                        return o;
                    }
                    dest_path = std::string(u->path().as_string_view());
                }
                std::string drel;
                int de = dav_rel(s, cfg.prefix, dest_path, drel, false);
                if (de == DavOutside) {
                    o.status = 502;   // outside the namespace this server serves (§9.8.5)
                    return o;
                }
                if (de == ENOENT) {
                    if (int st = dav_new_rel(s, cfg.prefix, dest_path, drel)) {
                        o.status = st == 404 ? 502 : st;
                        return o;
                    }
                } else if (de) {
                    o.status = dav_status_of(de);
                    return o;
                }
                if (drel.empty() || drel == rel || dav_inside(rel, drel) || (dav_is_dir(a) && (rel.empty() || dav_inside(drel, rel)))) {
                    o.status = 403;   // onto the root, onto itself or an ancestor of itself, or into itself
                    return o;
                }
                bool overwrite = q.overwrite.empty() || q.overwrite == "T" || q.overwrite == "t";
                sd::Attrs da;
                const bool exists = s.fs.lstat(drel, da) == 0;
                if (exists && !overwrite) {
                    o.status = 412;
                    return o;
                }
                // the cheap refusals first, before any walk of the tree
                if (!dav_if_holds(s, cfg.prefix, lists, rel, &drel)) {
                    o.status = 412;
                    return o;
                }
                if (int st = dav_lock_check(s, drel, true, granted, q.principal)) {
                    o.status = st;
                    return o;
                }
                if (!exists) {
                    if (int st = dav_lock_check(s, dav_parent(drel), false, granted, q.principal)) {
                        o.status = st;   // a member added to a locked collection (§7.4)
                        return o;
                    }
                }
                if (move) {
                    if (int st = dav_lock_check(s, rel, true, granted, q.principal)) {
                        o.status = st;
                        return o;
                    }
                    if (int st = dav_lock_check(s, dav_parent(rel), false, granted, q.principal)) {
                        o.status = st;   // a member taken from a locked collection
                        return o;
                    }
                } else if (dav_busy(s, rel, true)) {
                    o.status = 423;   // a source another request at work changes
                    return o;
                }
                // the source, the destination and the names beside it held to the end:
                // a request that would change them while the lock is given up gets 423
                const std::string part = dav_hidden_name(drel, "part");
                const std::string aside = exists ? dav_hidden_name(drel, "aside") : std::string();
                DavHold hold(s);
                hold.add(rel);
                hold.add(drel);
                hold.add(part);
                if (exists) {
                    hold.add(aside);
                }
                DavBudget budget;
                if (!move) {
                    // the copy measured first (the lock given up between collections): past
                    // a limit 507, nothing made; its dead properties' bytes held against
                    // their limit until they are copied
                    budget.max_entries = cfg.max_copy_entries;
                    budget.max_bytes = cfg.max_copy_bytes;
                    DavBudget probe = budget;
                    int me = dav_measure_tree(s, g, rel, deep, probe);
                    const size_t taken = s.dead_bytes + s.dead_held;
                    const size_t room = cfg.max_property_bytes - (taken < cfg.max_property_bytes ? taken : cfg.max_property_bytes);
                    const size_t props = dav_dead_bytes_of(s, rel, deep);
                    if (me == 0 && props > room) {
                        me = ENOSPC;   // the copied dead properties would pass their limit
                    }
                    if (me == 0 && props && cfg.max_property_bytes_per_client) {
                        // the copies are the COPY's client's: within its share (DESIGN 1248)
                        const size_t mine = dav_client_taken(s, client);
                        const size_t share = cfg.max_property_bytes_per_client;
                        if (props > share - (mine < share ? mine : share)) {
                            me = ENOSPC;
                        }
                    }
                    if (me == 0 && s.fs.lstat(rel, a) != 0) {
                        me = ENOENT;   // the source gone while measured (changed outside the server)
                    }
                    if (me) {
                        o.status = dav_status_of(me);
                        return o;
                    }
                    hold.hold_bytes(props, client);
                }
                // a MOVE within a device: the old destination set aside and the source
                // renamed in its place, with no pause between
                int e = 0;
                bool renamed = false;
                if (move) {
                    if (exists && (e = s.fs.rename(drel, aside, false))) {
                        o.status = dav_status_of(e);
                        return o;
                    }
                    e = s.fs.rename(rel, drel, false);
                    renamed = e == 0;
                    if (!renamed && exists) {
                        (void)s.fs.rename(aside, drel, false);   // restored at once
                    }
                    if (!renamed && e != EXDEV && e != ENOTSUP) {
                        o.status = dav_status_of(e);
                        return o;
                    }
                }
                if (!renamed) {
                    // a COPY, or a MOVE across devices: the new resource made under the
                    // hidden name (the lock given up between steps), then renamed into
                    // place, the old destination set aside meanwhile and restored when
                    // that fails (§9.8.4, §9.9.3)
                    e = dav_copy_tree(s, g, rel, part, move || deep, budget);
                    if (!e && exists) {
                        e = s.fs.rename(drel, aside, false);
                    }
                    if (!e) {
                        e = s.fs.rename(part, drel, false);
                        if (e && exists) {
                            (void)s.fs.rename(aside, drel, false);
                        }
                    }
                    if (e) {
                        sd::Attrs pa;
                        if (s.fs.lstat(part, pa) == 0) {
                            (void)dav_remove_tree(s, g, part);   // what was made of the new one
                        }
                        o.status = dav_status_of(e);
                        return o;
                    }
                }
                // the new destination in place: the metadata now, before any pause. The
                // old destination's dead properties and the locks under it go (the locks
                // of the destination itself stay on the new resource)
                auto erase_all = [&](const std::vector<const DavLock*>& ls) {
                    for (const DavLock* l : ls) {
                        s.locks.erase(*l);
                    }
                };
                if (exists) {
                    dav_dead_erase(s, drel, true);
                    std::vector<const DavLock*> under;
                    s.locks.each_inside(drel, [&](const DavLock& l) {
                        under.push_back(&l);
                        return true;
                    });
                    erase_all(under);
                }
                if (move) {
                    dav_dead_carry(s, rel, drel, true, true, client);
                    std::vector<const DavLock*> taken;   // a move takes the source's locks away (§9.9.4)
                    s.locks.each_covering(rel, [&](const DavLock& l) {
                        if (l.root == rel) {
                            taken.push_back(&l);
                        }
                        return true;
                    });
                    s.locks.each_inside(rel, [&](const DavLock& l) {
                        taken.push_back(&l);
                        return true;
                    });
                    erase_all(taken);
                } else {
                    dav_dead_carry(s, rel, drel, deep, false, client);
                    hold.release_bytes();   // counted in dead_bytes now: no longer held twice through the pauses below
                }
                // what is left, the lock given up between entries: the old destination,
                // and the source of a MOVE across devices (what of it cannot be removed stays)
                if (exists) {
                    (void)dav_remove_tree(s, g, aside);
                }
                int left = 0;
                if (move && !renamed) {
                    left = dav_remove_tree(s, g, rel);
                }
                o.status = left ? dav_status_of(left) : exists ? 204 : 201;
                return o;
            }
            if (method == "PROPFIND") {
                if (se) {
                    o.status = dav_status_of(se);
                    return o;
                }
                if (!dav_if_holds(s, cfg.prefix, lists, rel, nullptr)) {
                    o.status = 412;
                    return o;
                }
                DavAsk ask;
                if (!body.empty()) {
                    auto doc = encoding::xml::parse(body);
                    if (!doc || doc->local_name().as_string_view() != "propfind" || doc->namespace_uri().as_string_view() != "DAV:") {
                        o.status = 400;
                        return o;
                    }
                    for (auto& c : doc->children()) {
                        if (!c.is_element() || c.namespace_uri().as_string_view() != "DAV:") {
                            continue;
                        }
                        if (c.local_name().as_string_view() == "propname") {
                            ask.k = DavAsk::kind::names;
                        } else if (c.local_name().as_string_view() == "prop") {
                            ask.k = DavAsk::kind::these;
                            for (auto& p : c.children()) {
                                if (p.is_element()) {
                                    ask.props.push_back({std::string(p.namespace_uri().as_string_view()), std::string(p.local_name().as_string_view())});
                                }
                            }
                        }
                    }
                }
                std::string depth = q.depth.empty() ? "infinity" : q.depth;
                if (depth != "0" && depth != "1") {
                    // Depth infinity refused (§9.1: a server may), so that one request cannot walk the whole tree
                    o.status = 403;
                    o.content_type = "application/xml; charset=utf-8";
                    o.body = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<D:error xmlns:D=\"DAV:\"><D:propfind-finite-depth/></D:error>";
                    return o;
                }
                std::string responses;
                dav_response_of(s, cfg.prefix, rel, a, ask, q.principal, responses);
                if (depth == "1" && dav_is_dir(a)) {
                    std::vector<sd::DirEntry> entries;
                    if (int e = s.fs.list(rel, entries)) {
                        o.status = dav_status_of(e);
                        return o;
                    }
                    for (auto& en : entries) {
                        if (en.name == "." || en.name == ".." || dav_hidden(en.name)) {
                            continue;
                        }
                        dav_response_of(s, cfg.prefix, rel.empty() ? en.name : rel + "/" + en.name, en.attrs, ask, q.principal, responses);
                    }
                }
                o.status = 207;
                o.content_type = "application/xml; charset=utf-8";
                o.body = dav_multistatus(responses);
                return o;
            }
            if (method == "PROPPATCH") {
                if (se) {
                    o.status = dav_status_of(se);
                    return o;
                }
                if (!dav_if_holds(s, cfg.prefix, lists, rel, nullptr)) {
                    o.status = 412;
                    return o;
                }
                if (int st = dav_lock_check(s, rel, false, granted, q.principal)) {
                    o.status = st;
                    return o;
                }
                auto doc = encoding::xml::parse(body);
                if (!doc || doc->local_name().as_string_view() != "propertyupdate") {
                    o.status = 400;
                    return o;
                }
                // dead properties set and removed in order, all of them or none (§9.2): live ones refused,
                // and all refused (507) past the resource's count or the server's bytes
                std::string ok, refused;
                DavProps props;
                const DavProps* old = nullptr;   // the resource's properties as they are, untouched until the end
                if (auto it = s.dead.find(rel); it != s.dead.end()) {
                    props = it->second;
                    old = &it->second;
                }
                const size_t before = dav_props_bytes(props);
                for (auto& op : doc->children()) {
                    if (!op.is_element() || (op.local_name().as_string_view() != "set" && op.local_name().as_string_view() != "remove")) {
                        continue;
                    }
                    bool set = op.local_name().as_string_view() == "set";
                    for (auto& holder : op.children()) {
                        if (!holder.is_element() || holder.local_name().as_string_view() != "prop") {
                            continue;
                        }
                        for (auto& p : holder.children()) {
                            if (!p.is_element()) {
                                continue;
                            }
                            std::string ns(p.namespace_uri().as_string_view());
                            std::string name(p.local_name().as_string_view());
                            std::string tag = ns == "DAV:" ? "<D:" + name + "/>" : "<x:" + name + " xmlns:x=\"" + dav_xml_escape(ns) + "\"/>";
                            if (ns == "DAV:") {
                                refused += tag;
                                continue;
                            }
                            std::string key = "{" + ns + "}" + name;
                            if (set) {
                                props[key] = DavDead{"<x:" + name + " xmlns:x=\"" + dav_xml_escape(ns) + "\">" + dav_xml_escape(std::string(p.text().as_string_view())) + "</x:" + name + ">", s.dead_clients.end()};   // the request's client's: its row at the end
                            } else {
                                props.erase(key);
                            }
                            ok += tag;
                        }
                    }
                }
                const size_t after = dav_props_bytes(props);
                const size_t others = s.dead_bytes - (s.dead.count(rel) ? before : 0);
                const size_t taken = others + s.dead_held;   // with what COPYs at work will add
                // the client's share (DESIGN 1248): what the resource's properties of its own grow by
                // against what it holds; other clients' properties only shrink here (removed, or now its)
                // (a property is the client's when its owner is the client's row; a new one, end(), is)
                const auto none = s.dead_clients.end();
                const auto row = s.dead_clients.find(client);
                size_t mine_before = 0, mine_after = 0;
                for (auto& [k, v] : old ? *old : DavProps()) {
                    mine_before += v.owner == row ? k.size() + v.xml.size() : 0;   // an old property's owner is never end()
                }
                for (auto& [k, v] : props) {
                    mine_after += v.owner == none || v.owner == row ? k.size() + v.xml.size() : 0;
                }
                bool past_share = false;
                if (cfg.max_property_bytes_per_client && mine_after > mine_before) {
                    const size_t mine = dav_client_taken(s, client);
                    const size_t share = cfg.max_property_bytes_per_client;
                    past_share = mine_after - mine_before > share - (mine < share ? mine : share);
                }
                const bool full = props.size() > DavMaxProperties || after > cfg.max_property_bytes || taken > cfg.max_property_bytes - after || past_share;
                std::string r = "<D:response><D:href>" + dav_href(cfg.prefix, rel, dav_is_dir(a)) + "</D:href>";
                if (!refused.empty()) {
                    r += "<D:propstat><D:prop>" + refused + "</D:prop><D:status>HTTP/1.1 403 Forbidden</D:status></D:propstat>";
                    if (!ok.empty()) {
                        r += "<D:propstat><D:prop>" + ok + "</D:prop><D:status>HTTP/1.1 424 Failed Dependency</D:status></D:propstat>";
                    }
                } else if (full) {
                    r += "<D:propstat><D:prop>" + ok + "</D:prop><D:status>HTTP/1.1 507 Insufficient Storage</D:status></D:propstat>";
                } else {
                    r += "<D:propstat><D:prop>" + ok + "</D:prop><D:status>HTTP/1.1 200 OK</D:status></D:propstat>";
                    // the new properties' row made first (nothing changed if that
                    // throws), then what stays and what is new counted in before
                    // the old is taken out, so no row a property refers to
                    // passes through zero
                    bool fresh = false;
                    for (auto& [k, v] : props) {
                        fresh = fresh || v.owner == none;
                    }
                    const auto mine = fresh ? dav_client_row(s, client) : none;
                    s.dead_bytes = others + after;
                    for (auto& [k, v] : props) {
                        if (v.owner == none) {
                            v.owner = mine;
                        }
                        v.owner->second.bytes += k.size() + v.xml.size();
                    }
                    if (old) {
                        for (auto& [k, v] : *old) {
                            dav_client_sub(s, v.owner, k.size() + v.xml.size());
                        }
                    }
                    if (props.empty()) {
                        s.dead.erase(rel);
                    } else {
                        s.dead[rel] = std::move(props);
                    }
                }
                r += "</D:response>";
                o.status = 207;
                o.content_type = "application/xml; charset=utf-8";
                o.body = dav_multistatus(r);
                return o;
            }
            if (method == "LOCK") {
                int64_t secs = 3600;
                if (q.timeout.rfind("Second-", 0) == 0) {
                    secs = std::strtoll(q.timeout.c_str() + 7, nullptr, 10);
                    if (secs <= 0) {
                        secs = 3600;
                    } else if (secs > DavMaxLockSeconds) {
                        secs = DavMaxLockSeconds;   // at most a week
                    }
                } else if (q.timeout.rfind("Infinite", 0) == 0) {
                    secs = DavMaxLockSeconds;   // a lock that never ends would stay in the table for good
                }
                if (body.empty()) {
                    // a refresh: the lock of a token the If header submits that covers the resource
                    dav_expire(s);
                    for (auto& tok : submitted) {
                        const DavLock* found = s.locks.find(tok);
                        if (!found || !dav_covers(*found, rel)) {
                            continue;
                        }
                        const DavLock& l = *found;
                        if (l.principal != q.principal) {
                            o.status = 403;   // another principal's lock
                            return o;
                        }
                        const std::string root = l.root;   // lockdiscovery's expiry pass may erase l (a deadline that passed meanwhile)
                        s.locks.renew(l, secs, secs ? dav_now() + secs : 0);
                        o.status = 200;
                        o.content_type = "application/xml; charset=utf-8";
                        o.body = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<D:prop xmlns:D=\"DAV:\">" + dav_lockdiscovery(s, cfg.prefix, root, q.principal) + "</D:prop>";
                        return o;
                    }
                    o.status = 412;
                    return o;
                }
                auto doc = encoding::xml::parse(body);
                if (!doc || doc->local_name().as_string_view() != "lockinfo") {
                    o.status = 400;
                    return o;
                }
                bool shared = false;
                std::string owner;
                for (auto& c : doc->children()) {
                    if (!c.is_element()) {
                        continue;
                    }
                    if (c.local_name().as_string_view() == "lockscope") {
                        for (auto& sc : c.children()) {
                            shared |= sc.is_element() && sc.local_name().as_string_view() == "shared";
                        }
                    } else if (c.local_name().as_string_view() == "owner") {
                        owner = dav_xml_escape(std::string(c.text().as_string_view()));
                        if (owner.size() > DavMaxLockOwner) {
                            o.status = 400;   // an owner the table would keep whole
                            return o;
                        }
                    }
                }
                if (shared) {
                    o.status = 412;   // shared locks are not taken: exclusive write locks only
                    return o;
                }
                if (!dav_if_holds(s, cfg.prefix, lists, rel, nullptr)) {
                    o.status = 412;
                    return o;
                }
                // Depth 0 or infinity (§9.10.3), the latter by default
                bool deep = true;
                if (q.depth == "0") {
                    deep = false;
                } else if (!q.depth.empty() && !dav_infinity(q.depth)) {
                    o.status = 400;
                    return o;
                }
                dav_expire(s);   // an expired lock under it refuses nothing
                auto any = [](const DavLock&) { return false; };
                const bool inside = deep && !s.locks.each_inside(rel, any);
                if (!s.locks.each_covering(rel, any) || inside || dav_busy(s, rel, true)) {   // with what is held under it: a depth-0 lock guards the members too (§7.4)
                    o.status = 423;
                    return o;
                }
                if (s.locks.size() >= DavMaxLocks || s.locks.held_by(client) >= std::max<size_t>(cfg.max_locks_per_client, 1)) {
                    o.status = 507;   // the lock table full (expired locks were dropped above), or the client's share of it
                    return o;
                }
                bool created = false;
                if (se == ENOENT) {
                    if (int st = dav_lock_check(s, dav_parent(rel), false, granted, q.principal)) {
                        o.status = st;   // a member added to a locked collection (§7.4)
                        return o;
                    }
                    // a lock-null resource becomes an empty file (RFC 4918 §9.10.4)
                    int h = -1;
                    if (int e = s.fs.open(rel, sd::FxfWrite | sd::FxfCreat, 0644, h)) {
                        o.status = dav_status_of(e);
                        return o;
                    }
                    s.fs.close(h);
                    created = true;
                }
                const DavLock& l = s.locks.insert(DavLock{dav_new_token(), rel, deep, owner, secs ? dav_now() + secs : 0, secs, q.principal, client});
                o.status = created ? 201 : 200;
                o.headers.push_back({"Lock-Token", "<" + l.token + ">"});
                o.content_type = "application/xml; charset=utf-8";
                o.body = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<D:prop xmlns:D=\"DAV:\">" + dav_lockdiscovery(s, cfg.prefix, rel, q.principal) + "</D:prop>";
                return o;
            }
            if (method == "UNLOCK") {
                std::string token = q.lock_token;
                if (token.size() >= 2 && token.front() == '<' && token.back() == '>') {
                    token = token.substr(1, token.size() - 2);
                }
                dav_expire(s);
                const DavLock* found = s.locks.find(token);
                if (!found || !dav_covers(*found, rel)) {
                    o.status = 409;   // no such lock on the resource (§9.11.1)
                    return o;
                }
                if (found->principal != q.principal) {
                    o.status = 403;   // the lock of another principal (§6.4)
                    return o;
                }
                s.locks.erase(*found);
                o.status = 204;
                return o;
            }
            o.status = 405;
            o.headers.push_back({"Allow", "OPTIONS, GET, HEAD, PUT, DELETE, PROPFIND, PROPPATCH, MKCOL, COPY, MOVE, LOCK, UNLOCK"});
            return o;
        }
    }
}

namespace sgcl::inline v1::net::webdav {
    namespace detail {
        std::string dav_etag(const sd::Attrs& a) {
            char buf[64];
            std::snprintf(buf, sizeof buf, "\"%llx-%x\"", (unsigned long long)a.size, unsigned(a.mtime));
            return buf;
        }

        void DavFairLock::lock() {
            std::unique_lock g(_m);
            const uint64_t ticket = _next++;
            while (_serving != ticket) {
                sgcl::detail::parked([&] { _cv.wait(g); });
            }
        }

        bool DavFairLock::try_lock() {
            std::lock_guard g(_m);
            if (_next != _serving) {
                return false;   // held, or waited for: the waiters keep their turn
            }
            ++_next;
            return true;
        }

        uint64_t DavFairLock::queued() {
            std::lock_guard g(_m);
            return _next - _serving;
        }

        void dav_yield(DavGuard& g) {
            g.unlock();
            g.lock();
        }

        void DavHold::add(const std::string& rel) {
            s.busy.push_back(rel);
            paths.push_back(rel);
        }

        void DavHold::hold_bytes(size_t n, const std::string& who) {
            if (n == 0) {
                return;
            }
            row = dav_client_row(s, who);   // the row made before anything is counted
            row->second.held += n;
            s.dead_held += n;
            bytes += n;
        }

        void DavHold::release_bytes() noexcept {
            if (bytes == 0) {
                return;
            }
            s.dead_held -= bytes;
            row->second.held -= bytes;
            if (row->second.bytes == 0 && row->second.held == 0) {
                s.dead_clients.erase(row);
            }
            bytes = 0;
        }

        std::string dav_parent(const std::string& rel) {
            size_t slash = rel.rfind('/');
            return slash == std::string::npos ? std::string() : rel.substr(0, slash);
        }

        bool dav_covers(const DavLock& l, const std::string& rel) noexcept {
            return l.root == rel ||
                   (l.deep && (l.root.empty() || (rel.size() > l.root.size() && rel.compare(0, l.root.size(), l.root) == 0 && rel[l.root.size()] == '/')));
        }

        const std::vector<std::string_view>& dav_live_names() {
            static const std::vector<std::string_view> names = {"resourcetype", "displayname", "getlastmodified", "creationdate", "getetag",
                                                                "supportedlock", "lockdiscovery", "getcontentlength", "getcontenttype"};
            return names;
        }
    }
}
