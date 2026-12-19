//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/http/cookie_jar.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/json.h>
#include <sgcl/io/error.h>
#include <sgcl/io/file.h>
#include <sgcl/io/fs.h>
#include <sgcl/net/error.h>
#include <sgcl/net/http/cookie.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/url.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/layout.h>
#include <sgcl/time/zone.h>

#include <sgcl/net/http/cookie_jar.h>
#include <sgcl/txt/idna.h>
#include <sgcl/net/http/public_suffix.h>
#include <sgcl/encoding/hex.h>
#include <src/net/http/cookie_jar_state.h>
#include <algorithm>
#include <mutex>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::net::http {
    namespace detail {
        bool jar_has_control(std::string_view s) noexcept {
            uint8_t bad = 0;
            for (unsigned char c : s) {
                bad |= uint8_t((c < 0x20 && c != 0x09) | (c == 0x7F));
            }
            return bad != 0;
        }

        std::string_view default_path(std::string_view path) noexcept {
            if (path.empty() || path.front() != '/') {
                return "/";
            }
            size_t last = path.rfind('/');
            return last == 0 ? std::string_view("/") : path.substr(0, last);
        }

        std::string_view jar_bucket(std::string_view name, bool is_ip) noexcept {
            if (is_ip) {
                return name;
            }
            size_t n = public_suffix_length(name);
            if (n == 0 || n >= name.size()) {
                return name;
            }
            size_t from = name.rfind('.', name.size() - n - 2);
            return name.substr(from == std::string_view::npos ? 0 : from + 1);
        }

        optional<JarTarget> jar_target(const net::url& u) noexcept {
            auto scheme = u.scheme();
            auto s = scheme.as_string_view();
            bool tls = s == "https" || s == "wss";
            if (!tls && s != "http" && s != "ws") {
                return nullopt;
            }
            JarTarget t;
            t.host.assign(u.hostname().as_string_view());
            if (!t.host.empty() && t.host.back() == '.') {
                t.host.pop_back();
            }
            auto address = u.host_address();
            t.is_ip = address.has_value();
            if (t.host.empty() || (!t.is_ip && (t.host.front() == '.' || t.host.back() == '.' || t.host.find("..") != std::string::npos))) {
                return nullopt;   // a name with an empty label is no host a cookie could name
            }
            bool loopback = t.is_ip ? address->is_loopback()
                                    : (t.host == "localhost" || (t.host.size() > 10 && std::string_view(t.host).substr(t.host.size() - 10) == ".localhost"));
            t.secure = tls || loopback;
            t.path = u.path();
            if (t.path.empty()) {
                t.path = "/";
            }
            return t;
        }

        optional<std::string> jar_domain(std::string_view d) noexcept {
            if (!d.empty() && d.front() == '.') {
                d.remove_prefix(1);
            }
            if (d.empty() || d.size() > 1024) {
                return std::string();   // none, or past 1024 bytes: the attribute ignored (RFC 6265bis §5.6)
            }
            if (d.back() == '.') {
                return nullopt;
            }
            bool ascii = true;
            for (char c : d) {
                ascii = ascii && uint8_t(c) < 0x80;
            }
            std::string out;
            if (ascii) {
                out.assign(d);
                for (auto& c : out) {
                    c = ascii_lower(c);
                }
            } else {
                auto r = txt::idna::to_ascii(string(d), txt::idna::options::whatwg());
                if (!r || r->empty()) {
                    return nullopt;
                }
                out.assign(r->as_string_view());
            }
            if (out.empty() || out.back() == '.' || out.front() == '.') {
                return nullopt;
            }
            return out;
        }

        cookie jar_cookie(const JarEntry& e) noexcept {
            cookie c(e.name, e.value);
            c.domain = e.host_only ? e.domain : string::concat('.', e.domain);
            c.path = e.path;
            if (e.persistent) {
                c.expires = time::datetime::from_unix_nano(e.expiry, time::zone::utc());
            }
            c.secure = e.secure;
            c.http_only = e.http_only;
            c.partitioned = e.partitioned;
            c.same_site = same_site_text(e.same_site);
            return c;
        }

        void Jar::store(JarState& s, JarEntry e, const string& bucket, int64_t now, bool keep_created) noexcept {
            auto it = s.buckets.find(bucket);
            if (it != s.buckets.end()) {
                auto& list = it->second;
                for (size_t i = 0; i < list.size(); ++i) {
                    if (jar_same(list[i], e)) {
                        if (!keep_created) {
                            e.created = list[i].created;
                            e.sequence = list[i].sequence;
                        }
                        list.erase(list.begin() + i);
                        --s.count;
                        break;
                    }
                }
            }
            if (e.persistent && e.expiry <= now) {
                if (it != s.buckets.end() && it->second.empty()) {
                    s.buckets.erase(it);
                }
                return;
            }
            if (it == s.buckets.end()) {
                it = s.buckets.insert_or_assign(bucket, vector<JarEntry>()).first;
            }
            it->second.push_back(std::move(e));
            ++s.count;
            limit_bucket(s, it->second, now);
            if (it->second.empty()) {
                s.buckets.erase(it);
            }
            if (s.count > s.max_cookies) {
                limit_total(s, now);
            }
        }

        size_t Jar::purge(JarState& s, vector<JarEntry>& list, int64_t now) noexcept {
            size_t kept = 0, n = list.size();
            for (size_t i = 0; i < n; ++i) {
                if (list[i].persistent && list[i].expiry <= now) {
                    continue;
                }
                if (kept != i) {
                    list[kept] = std::move(list[i]);
                }
                ++kept;
            }
            size_t gone = n - kept;
            list.erase(list.begin() + kept, list.end());
            s.count -= gone;
            return gone;
        }

        void Jar::limit_bucket(JarState& s, vector<JarEntry>& list, int64_t now) noexcept {
            if (list.size() <= s.max_cookies_per_domain) {
                return;
            }
            purge(s, list, now);
            for (int pass = 0; pass < 2 && list.size() > s.max_cookies_per_domain; ++pass) {
                while (list.size() > s.max_cookies_per_domain) {
                    size_t victim = list.size();
                    for (size_t i = 0; i < list.size(); ++i) {
                        if ((pass == 0 && list[i].secure) || (victim < list.size() && !older(list[i], list[victim]))) {
                            continue;
                        }
                        victim = i;
                    }
                    if (victim == list.size()) {
                        break;
                    }
                    list.erase(list.begin() + victim);
                    --s.count;
                }
            }
        }

        void Jar::limit_total(JarState& s, int64_t now) noexcept {
            for (auto& kv : s.buckets) {
                purge(s, kv.second, now);
            }
            while (s.count > s.max_cookies) {
                vector<JarEntry>* where = nullptr;
                size_t victim = 0;
                for (auto& kv : s.buckets) {
                    auto& list = kv.second;
                    for (size_t i = 0; i < list.size(); ++i) {
                        if (!where || older(list[i], (*where)[victim])) {
                            where = &list;
                            victim = i;
                        }
                    }
                }
                if (!where) {
                    break;
                }
                where->erase(where->begin() + victim);
                --s.count;
            }
            drop_empty(s);
        }

        void Jar::drop_empty(JarState& s) noexcept {
            vector<string> empty;
            for (auto& kv : s.buckets) {
                if (kv.second.empty()) {
                    empty.push_back(kv.first);
                }
            }
            for (auto& k : empty) {
                s.buckets.erase(k);
            }
        }

        void Jar::set(JarState& s, const JarTarget& t, const cookie& c, int64_t now) noexcept {
            auto name = c.name.as_string_view();
            auto value = c.value.as_string_view();
            if (!is_token(name) || name.size() + value.size() > 4096 || jar_has_control(value)) {
                return;   // a name that is not a token (as cookie::parse reads one), a control in the value
            }
            JarEntry e;
            e.name = c.name;
            e.value = c.value;
            if (c.max_age) {
                e.persistent = true;
                int64_t age = c.max_age->nanoseconds();
                e.expiry = age <= 0 ? INT64_MIN : jar_add(now, std::min(age, JarAgeLimit));
            } else if (c.expires) {
                e.persistent = true;
                e.expiry = std::min(c.expires->unix_nano(), jar_add(now, JarAgeLimit));
            }
            auto domain = jar_domain(c.domain.as_string_view());
            if (!domain) {
                return;
            }
            if (!domain->empty()) {
                if (t.is_ip) {
                    if (*domain != t.host) {
                        return;   // an address's cookie is its own alone
                    }
                    domain->clear();
                } else if (public_suffix_length(*domain) >= domain->size()) {
                    // a public suffix (§5.7 step 5): the host's own when it is the host
                    if (*domain != t.host) {
                        return;
                    }
                    domain->clear();
                } else if (!domain_match(t.host, *domain, false)) {
                    return;
                }
            }
            e.host_only = domain->empty();
            e.domain = e.host_only ? string(t.host) : string(*domain);
            auto path = c.path.as_string_view();
            // a Path that does not begin with '/' (§5.2.4), is past 1024 bytes
            // or holds a control is none: the default path
            bool given = !path.empty() && path.front() == '/' && path.size() <= 1024 && !jar_has_control(path);
            e.path = given ? c.path : string(default_path(t.path.as_string_view()));
            e.secure = c.secure;
            if (e.secure && !t.secure) {
                return;   // Secure from an origin that is not
            }
            e.http_only = c.http_only;
            e.partitioned = c.partitioned;
            e.same_site = same_site_of(c.same_site.as_string_view());
            if (e.same_site == 3 && !e.secure) {
                return;   // SameSite=None without Secure
            }
            if (jar_prefix(name, "__Secure-") && !e.secure) {
                return;
            }
            if (jar_prefix(name, "__Host-") && (!e.secure || !e.host_only || c.path.as_string_view() != "/")) {
                return;
            }
            string bucket(jar_bucket(e.domain.as_string_view(), t.is_ip));
            if (!e.secure && !t.secure) {
                // a Secure cookie is left alone by an insecure origin
                auto it = s.buckets.find(bucket);
                if (it != s.buckets.end()) {
                    for (auto& old : it->second) {
                        if (old.secure && old.name == e.name
                            && (domain_match(old.domain.as_string_view(), e.domain.as_string_view(), t.is_ip) || domain_match(e.domain.as_string_view(), old.domain.as_string_view(), t.is_ip))
                            && path_match(e.path.as_string_view(), old.path.as_string_view())) {
                            return;
                        }
                    }
                }
            }
            e.created = now;
            e.last_access = now;
            e.sequence = s.next_sequence++;
            store(s, std::move(e), bucket, now, false);
        }

        auto Jar::matching(JarState& s, const JarTarget& t, int64_t now) noexcept -> vector<JarEntry*> {
            vector<JarEntry*> out;
            auto it = s.buckets.find(string(jar_bucket(t.host, t.is_ip)));
            if (it == s.buckets.end()) {
                return out;
            }
            auto& list = it->second;
            purge(s, list, now);
            for (auto& e : list) {
                bool host = e.host_only ? e.domain.as_string_view() == t.host : domain_match(t.host, e.domain.as_string_view(), t.is_ip);
                if (host && path_match(t.path.as_string_view(), e.path.as_string_view()) && (!e.secure || t.secure)) {
                    out.push_back(&e);
                }
            }
            if (out.size() > 1) {
                std::sort(out.begin(), out.end(), [](const JarEntry* a, const JarEntry* b) {
                    if (a->path.size() != b->path.size()) {
                        return a->path.size() > b->path.size();
                    }
                    return created_before(*a, *b);
                });
            }
            for (auto* e : out) {
                e->last_access = now;
            }
            if (list.empty()) {
                s.buckets.erase(it);
            }
            return out;
        }

        optional<int64_t> jar_parse_time(const string& text) noexcept {
            if (text.size() > 64) {
                return nullopt;
            }
            auto t = time::datetime::parse(text, time::rfc3339);
            if (!t) {
                return nullopt;
            }
            return t->unix_nano();
        }

        optional<string> jar_bytes(const string& as_text, const string& as_hex) noexcept {
            if (as_hex.empty()) {
                return as_text;
            }
            auto b = encoding::hex::decode(as_hex);
            if (!as_text.empty() || !b) {
                return nullopt;
            }
            return string(std::string_view(reinterpret_cast<const char*>(b->data()), b->size()));
        }

        optional<JarEntry> jar_entry(const JarRecord& r, int64_t now) noexcept {
            JarEntry e;
            auto name = r.name.as_string_view();
            auto value = jar_bytes(r.value, r.value_hex);
            auto path = jar_bytes(r.path, r.path_hex);
            if (!value || !path || !is_token(name) || name.size() + value->size() > 4096 || jar_has_control(value->as_string_view())) {
                return nullopt;
            }
            e.name = r.name;
            e.value = *value;
            auto d = r.domain.as_string_view();
            if (d.empty() || d.size() > 1024 || d.front() == '.' || d.back() == '.' || d.find("..") != std::string_view::npos) {
                return nullopt;
            }
            for (char c : d) {
                if (uint8_t(c) >= 0x7F || (c >= 'A' && c <= 'Z') || uint8_t(c) <= 0x20) {
                    return nullopt;   // a host as a URL gives it: ASCII, lower case, no space or control
                }
            }
            auto address = ip_address::parse(r.domain);
            const bool is_ip = address.has_value();
            e.host_only = r.host_only || is_ip;
            if (!e.host_only && public_suffix_length(d) >= d.size()) {
                return nullopt;
            }
            e.domain = r.domain;
            auto p = path->as_string_view();
            if (p.empty() || p.front() != '/' || jar_has_control(p)) {   // a default path may pass 1024 bytes
                return nullopt;
            }
            e.path = *path;
            if (!r.expires.empty()) {
                auto x = jar_parse_time(r.expires);
                if (!x) {
                    return nullopt;
                }
                e.persistent = true;
                e.expiry = std::min(*x, jar_add(now, JarAgeLimit));
            }
            e.secure = r.secure;
            e.http_only = r.http_only;
            e.partitioned = r.partitioned;
            if (!r.same_site.empty()) {
                e.same_site = same_site_of(r.same_site.as_string_view());
                if (e.same_site == 0) {
                    return nullopt;
                }
            }
            if ((e.same_site == 3 && !e.secure) || (jar_prefix(name, "__Secure-") && !e.secure)
                || (jar_prefix(name, "__Host-") && (!e.secure || !e.host_only || p != "/"))) {
                return nullopt;
            }
            auto created = r.created.empty() ? optional<int64_t>(now) : jar_parse_time(r.created);
            auto access = r.last_access.empty() ? created : jar_parse_time(r.last_access);
            if (!created || !access) {
                return nullopt;
            }
            e.created = *created;
            e.last_access = *access;
            return e;
        }
    }

    cookie_jar::cookie_jar() noexcept
    : _s(make_tracked<detail::JarState>()) {
    }

    cookie_jar::cookie_jar(const options& o) noexcept
    : cookie_jar() {
        _s->max_cookies = o.max_cookies;
        _s->max_cookies_per_domain = o.max_cookies_per_domain;
    }

    void cookie_jar::set_cookies(const net::url& u, const vector<cookie>& cookies) const noexcept {
        if (cookies.empty()) {
            return;
        }
        auto t = detail::jar_target(u);
        if (!t) {
            return;
        }
        int64_t now = time::detail::now_nanos();
        std::lock_guard<std::mutex> g(_s->lock);
        for (auto& c : cookies) {
            detail::Jar::set(*_s, *t, c, now);
        }
    }

    auto cookie_jar::cookies(const net::url& u) const noexcept -> vector<cookie> {
        vector<cookie> out;
        auto t = detail::jar_target(u);
        if (!t) {
            return out;
        }
        int64_t now = time::detail::now_nanos();
        std::lock_guard<std::mutex> g(_s->lock);
        auto found = detail::Jar::matching(*_s, *t, now);
        out.reserve(found.size());
        for (auto* e : found) {
            out.push_back(detail::jar_cookie(*e));
        }
        return out;
    }

    auto cookie_jar::header(const net::url& u) const noexcept -> string {
        auto t = detail::jar_target(u);
        if (!t) {
            return string();
        }
        int64_t now = time::detail::now_nanos();
        std::lock_guard<std::mutex> g(_s->lock);
        if (_s->count == 0) {
            return string();
        }
        auto found = detail::Jar::matching(*_s, *t, now);
        if (found.empty()) {
            return string();
        }
        size_t n = 0;
        for (auto* e : found) {
            n += e->name.size() + 1 + e->value.size() + 2 + (detail::jar_quoted(e->value.as_string_view()) ? 2 : 0);
        }
        n -= 2;
        return sgcl::detail::StringAccess::filled<string>(n, [&](char* at) {
            bool first = true;
            for (auto* e : found) {
                if (!first) {
                    *at++ = ';';
                    *at++ = ' ';
                }
                first = false;
                sgcl::detail::copy_bytes(at, e->name.data(), e->name.size());
                at += e->name.size();
                *at++ = '=';
                bool quote = detail::jar_quoted(e->value.as_string_view());
                if (quote) {
                    *at++ = '"';
                }
                sgcl::detail::copy_bytes(at, e->value.data(), e->value.size());
                at += e->value.size();
                if (quote) {
                    *at++ = '"';
                }
            }
        });
    }

    auto cookie_jar::all() const noexcept -> vector<cookie> {
        vector<const detail::JarEntry*> list;
        vector<cookie> out;
        int64_t now = time::detail::now_nanos();
        std::lock_guard<std::mutex> g(_s->lock);
        for (auto& kv : _s->buckets) {
            for (auto& e : kv.second) {
                if (!e.persistent || e.expiry > now) {
                    list.push_back(&e);
                }
            }
        }
        std::sort(list.begin(), list.end(), [](const detail::JarEntry* a, const detail::JarEntry* b) {
            int c = a->domain.as_string_view().compare(b->domain.as_string_view());
            return c != 0 ? c < 0 : detail::Jar::created_before(*a, *b);
        });
        out.reserve(list.size());
        for (auto* e : list) {
            out.push_back(detail::jar_cookie(*e));
        }
        return out;
    }

    size_t cookie_jar::size() const noexcept {
        std::lock_guard<std::mutex> g(_s->lock);
        return _s->count;
    }

    bool cookie_jar::remove(string_view domain, string_view path, string_view name) const noexcept {
        auto d = detail::jar_domain(domain);
        if (!d || d->empty()) {
            return false;
        }
        std::lock_guard<std::mutex> g(_s->lock);
        bool any = false;
        for (auto& kv : _s->buckets) {
            auto& list = kv.second;
            for (size_t i = 0; i < list.size();) {
                if (list[i].domain.as_string_view() == *d && list[i].path == path && list[i].name == name) {
                    list.erase(list.begin() + i);
                    --_s->count;
                    any = true;
                } else {
                    ++i;
                }
            }
        }
        detail::Jar::drop_empty(*_s);
        return any;
    }

    size_t cookie_jar::remove(string_view domain) const noexcept {
        auto d = detail::jar_domain(domain);
        if (!d || d->empty()) {
            return 0;
        }
        std::lock_guard<std::mutex> g(_s->lock);
        size_t gone = 0;
        for (auto& kv : _s->buckets) {
            auto& list = kv.second;
            for (size_t i = 0; i < list.size();) {
                auto address = ip_address::parse(list[i].domain);
                if (detail::domain_match(list[i].domain.as_string_view(), *d, address.has_value())) {
                    list.erase(list.begin() + i);
                    --_s->count;
                    ++gone;
                } else {
                    ++i;
                }
            }
        }
        detail::Jar::drop_empty(*_s);
        return gone;
    }

    void cookie_jar::clear() const noexcept {
        std::lock_guard<std::mutex> g(_s->lock);
        _s->buckets.clear();
        _s->count = 0;
    }

    size_t cookie_jar::clear_expired() const noexcept {
        int64_t now = time::detail::now_nanos();
        std::lock_guard<std::mutex> g(_s->lock);
        size_t gone = 0;
        for (auto& kv : _s->buckets) {
            gone += detail::Jar::purge(*_s, kv.second, now);
        }
        detail::Jar::drop_empty(*_s);
        return gone;
    }

    size_t cookie_jar::clear_session() const noexcept {
        std::lock_guard<std::mutex> g(_s->lock);
        size_t gone = 0;
        for (auto& kv : _s->buckets) {
            auto& list = kv.second;
            size_t before = list.size();
            for (size_t i = 0; i < list.size();) {
                if (!list[i].persistent) {
                    list.erase(list.begin() + i);
                } else {
                    ++i;
                }
            }
            gone += before - list.size();
        }
        _s->count -= gone;
        detail::Jar::drop_empty(*_s);
        return gone;
    }

    auto cookie_jar::to_json(bool session_cookies) const noexcept -> string {
        detail::JarFile file;
        file.version = 1;
        int64_t now = time::detail::now_nanos();
        {
            std::lock_guard<std::mutex> g(_s->lock);
            vector<const detail::JarEntry*> list;
            for (auto& kv : _s->buckets) {
                for (auto& e : kv.second) {
                    if (e.persistent ? e.expiry > now : session_cookies) {
                        list.push_back(&e);
                    }
                }
            }
            std::sort(list.begin(), list.end(), [](const detail::JarEntry* a, const detail::JarEntry* b) {
                int c = a->domain.as_string_view().compare(b->domain.as_string_view());
                return c != 0 ? c < 0 : detail::Jar::created_before(*a, *b);
            });
            file.cookies.reserve(list.size());
            for (auto* e : list) {
                detail::JarRecord r;
                r.name = e->name;
                if (e->value.is_valid_utf8()) {
                    r.value = e->value;
                } else {
                    r.value_hex = encoding::hex::encode(e->value);
                }
                r.domain = e->domain;
                r.host_only = e->host_only;
                if (e->path.is_valid_utf8()) {
                    r.path = e->path;
                } else {
                    r.path_hex = encoding::hex::encode(e->path);
                }
                if (e->persistent) {
                    r.expires = detail::jar_time(e->expiry);
                }
                r.secure = e->secure;
                r.http_only = e->http_only;
                r.same_site = detail::same_site_text(e->same_site);
                r.partitioned = e->partitioned;
                r.created = detail::jar_time(e->created);
                r.last_access = detail::jar_time(e->last_access);
                file.cookies.push_back(std::move(r));
            }
        }
        auto text = encoding::json::stringify(file, encoding::json::pretty);
        return text ? *text : string();
    }

    auto cookie_jar::_load(string_view text, const char* op, string_view path) const noexcept -> expected<void, io::error> {
        auto bad = [&] {
            return unexpected(net::detail::net_error(net::errc::invalid_cookie, op, string(path)));   // the failure's copy
        };
        encoding::json::options o;
        o.max_depth = 8;
        auto file = encoding::json::parse<detail::JarFile>(text, o);
        if (!file || file->version != 1) {
            return bad();
        }
        int64_t now = time::detail::now_nanos();
        vector<detail::JarEntry> entries;
        entries.reserve(file->cookies.size());
        for (auto& r : file->cookies) {
            auto e = detail::jar_entry(r, now);
            if (!e) {
                return bad();
            }
            e->sequence = entries.size();   // the file's order, for the ties
            entries.push_back(std::move(*e));
        }
        // in the order they were created, so that the jar's order of
        // creation is theirs (std::sort: stable_sort's buffer is no
        // place for the entries' strings)
        std::sort(entries.begin(), entries.end(), [](const detail::JarEntry& a, const detail::JarEntry& b) {
            return a.created != b.created ? a.created < b.created : a.sequence < b.sequence;
        });
        std::lock_guard<std::mutex> g(_s->lock);
        for (auto& e : entries) {
            if (e.persistent && e.expiry <= now) {
                continue;
            }
            e.sequence = _s->next_sequence++;
            auto address = ip_address::parse(e.domain);
            string bucket(detail::jar_bucket(e.domain.as_string_view(), address.has_value()));
            detail::Jar::store(*_s, std::move(e), bucket, now, true);
        }
        return {};
    }
}

namespace sgcl::inline v1::net::http {
    namespace detail {
        void JarRecord::describe(field_list& f) {
            f.add("name", name).required();
            f.add("value", value);
            f.add("value_hex", value_hex).omit_empty();
            f.add("domain", domain).required();
            f.add("host_only", host_only);
            f.add("path", path);
            f.add("path_hex", path_hex).omit_empty();
            f.add("expires", expires).omit_empty();
            f.add("secure", secure);
            f.add("http_only", http_only);
            f.add("same_site", same_site).omit_empty();
            f.add("partitioned", partitioned).omit_empty();
            f.add("created", created);
            f.add("last_access", last_access);
        }

        void JarFile::describe(field_list& f) {
            f.add("version", version).required();
            f.add("cookies", cookies).required();
        }
    }

    auto cookie_jar::load(string_view path) const -> expected<void, io::error> {
        auto text = io::read_text(path);
        if (!text) {
            return unexpected(text.error());
        }
        return _load(*text, "load cookie jar", path);
    }
}

namespace sgcl::inline v1::net::http {
    async::task<expected<void, io::error>> cookie_jar::_co_save(net::http::cookie_jar jar, string path, bool session_cookies) noexcept {
        co_return co_await io::async_write_file(path, jar.to_json(session_cookies), io::write_options{.mode = io::permissions(0600), .atomic = true});
    }

    async::task<expected<void, io::error>> cookie_jar::_co_load(net::http::cookie_jar jar, string path) noexcept {
        auto text = co_await io::async_read_text(path);
        if (!text) {
            co_return unexpected(text.error());
        }
        co_return jar._load(*text, "load cookie jar", path);
    }
}
