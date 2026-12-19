//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/http/cache.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/core/aliases.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/map.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/path.h>
#include <sgcl/net/http/headers.h>

#include <sgcl/net/http/cache.h>
#include <sgcl/io/file.h>
#include <sgcl/crypto/hmac.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/encoding/hex.h>
#include <algorithm>
#include <mutex>
#include <string>
#include <string_view>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::net::http {
    namespace detail {
        struct CacheState {
            std::mutex lock;
            map<string, vector<tracked_ptr<CacheEntry>>> entries;   // by URL
            uint64_t bytes = 0;
            uint64_t clock = 0;
            uint64_t max_bytes = uint64_t(64) << 20;
            uint64_t max_entry_bytes = uint64_t(8) << 20;
            double heuristic = 0.1;
            int64_t heuristic_max = 86400;
            string directory;                       // "" in memory
            // rules-lint: ok whole-life use (DESIGN 759 point 3): the Vary digest's key serves every lookup and store of the cache,
            // zeroed by secret_bytes' destructor when the cache's state goes (DESIGN 1033)
            // The key of the Vary value of "authorization" (DESIGN 1033):
            // 32 random bytes drawn when the cache is made, never written to
            // disk nor into an entry; a disk cache read back after a restart
            // has another, so its entries that vary on authorization miss
            crypto::secret_bytes vary_key = crypto::random::secret(32);

            // The entry of a URL whose Vary values are the request's;
            // `authorization` the request's own secret (empty for none)
            tracked_ptr<CacheEntry> find(const string& url, const http::headers& request, std::string_view authorization) {
                const string auth = vary_value("authorization", request, authorization);   // once, before the lock
                std::lock_guard<std::mutex> g(lock);
                auto it = entries.find(url);
                if (it == entries.end()) {
                    return tracked_ptr<CacheEntry>();
                }
                for (auto& e : it->second) {
                    if (vary_matches(*e, request, auth)) {
                        e->used.at = ++clock;
                        return e;
                    }
                }
                return tracked_ptr<CacheEntry>();
            }

            // `auth` the request's Vary value of "authorization" (vary_value)
            static bool vary_matches(const CacheEntry& e, const http::headers& request, const string& auth) {
                for (auto& [name, value] : e.vary) {
                    // §4.1: the values compared after their whitespace is normalized (here: trimmed, the list items joined by ", ")
                    if (name.as_string_view() == "authorization" ? auth != value : normalized(request, name.as_string_view()) != value) {
                        return false;
                    }
                }
                return true;
            }

            // A Vary value of the request: its fields' normalized, but for
            // "authorization" the HMAC-SHA256 under vary_key of what the hop
            // sends (the request's secret, else its field), in hex, "" for
            // none: no credential, secret or field, kept in an entry or on
            // disk (RULES 3.17, DESIGN 1033)
            string vary_value(std::string_view name, const http::headers& request, std::string_view authorization) const {
                if (name != "authorization") {
                    return normalized(request, name);
                }
                std::string_view v = authorization;
                if (v.empty()) {
                    if (auto f = HeadersAccess::find(request, "authorization")) {
                        v = trim_ows(*f);
                    }
                }
                if (v.empty()) {
                    return string();
                }
                auto tag = crypto::hmac_sha256::of(span<const byte>(reinterpret_cast<const byte*>(v.data()), v.size()), vary_key.as_span());
                // rules-lint: ok K6: an HMAC tag naming a cache entry, no secret
                return encoding::hex::encode(span<const byte>(tag.data(), tag.size()));
            }

            static string normalized(const http::headers& h, std::string_view name) {
                std::string out;
                for (auto& f : HeadersAccess::fields(h)) {
                    if (!iequal(f.first.as_string_view(), name)) {
                        continue;
                    }
                    std::string_view list = f.second.as_string_view();
                    while (!list.empty()) {
                        const size_t comma = list.find(',');
                        const std::string_view item = trim_ows(list.substr(0, comma));
                        list = comma == std::string_view::npos ? std::string_view() : list.substr(comma + 1);
                        if (!item.empty()) {
                            if (!out.empty()) {
                                out += ", ";
                            }
                            out += item;
                        }
                    }
                }
                return string(std::string_view(out));
            }

            // The Vary values of a request for a response (the names it
            // lists, in lower case); `authorization` as find's
            vector<pair<string, string>> vary_of(const http::headers& response, const http::headers& request, std::string_view authorization) const {
                vector<pair<string, string>> out;
                for (auto& f : HeadersAccess::fields(response)) {
                    if (!iequal(f.first.as_string_view(), "vary")) {
                        continue;
                    }
                    std::string_view list = f.second.as_string_view();
                    while (!list.empty()) {
                        const size_t comma = list.find(',');
                        std::string name(trim_ows(list.substr(0, comma)));
                        list = comma == std::string_view::npos ? std::string_view() : list.substr(comma + 1);
                        if (name.empty()) {
                            continue;
                        }
                        for (auto& c : name) {
                            c = ascii_lower(c);
                        }
                        out.push_back(pair<string, string>(string(std::string_view(name)), vary_value(name, request, authorization)));
                    }
                }
                return out;
            }

            // An entry kept, in the place of the variant it matches; the
            // least recently used dropped past max_bytes
            void store(const tracked_ptr<CacheEntry>& e) {
                std::lock_guard<std::mutex> g(lock);
                auto& list = entries[e->url];
                for (size_t i = 0; i < list.size(); ++i) {
                    if (list[i]->vary == e->vary) {
                        bytes -= list[i]->size;
                        if (list[i]->file != e->file) {
                            drop_file(*list[i]);   // the new entry's files have the same name: written over already
                        }
                        list.erase(list.begin() + std::ptrdiff_t(i));
                        break;
                    }
                }
                e->used.at = ++clock;
                list.push_back(e);
                bytes += e->size;
                while (bytes > max_bytes) {
                    tracked_ptr<CacheEntry> oldest;
                    for (auto& [url, l] : entries) {
                        for (auto& x : l) {
                            if (!oldest || x->used.at < oldest->used.at) {
                                oldest = x;
                            }
                        }
                    }
                    if (!oldest || oldest == e) {
                        break;
                    }
                    erase_locked(oldest);
                }
            }

            void erase_locked(const tracked_ptr<CacheEntry>& e) {
                auto it = entries.find(e->url);
                if (it == entries.end()) {
                    return;
                }
                auto& l = it->second;
                for (size_t i = 0; i < l.size(); ++i) {
                    if (l[i] == e) {
                        bytes -= e->size;
                        drop_file(*e);
                        l.erase(l.begin() + std::ptrdiff_t(i));
                        break;
                    }
                }
                if (l.empty()) {
                    entries.erase(it);
                }
            }

            void erase_url(string_view url) {
                std::lock_guard<std::mutex> g(lock);
                auto it = entries.find(url);
                if (it == entries.end()) {
                    return;
                }
                for (auto& e : it->second) {
                    bytes -= e->size;
                    drop_file(*e);
                }
                entries.erase(it);
            }

            static void drop_file(const CacheEntry& e) {
                if (!e.file.empty()) {
                    (void)io::remove(e.file + ".head");
                    (void)io::remove(e.file + ".body");
                }
            }

            // --- the disk: an entry is two files in the directory, <key>.head
            // and <key>.body, the key the SHA-256 of the URL and the Vary
            // values (one file name a variant); the head is the entry's
            // fields, each a length, a colon, the bytes and a newline

            string file_of(const CacheEntry& e) const {
                std::string k(e.url.as_string_view());
                for (auto& [name, value] : e.vary) {
                    k += '\n';
                    k += name.as_string_view();
                    k += '\t';
                    k += value.as_string_view();
                }
                auto h = crypto::sha256::of(string(std::string_view(k)));
                return io::path::join(directory, encoding::hex::encode(h));
            }

            static void put(std::string& out, std::string_view v) {
                out += std::to_string(v.size());
                out += ':';
                out += v;
                out += '\n';
            }

            static void put(std::string& out, int64_t v) {
                put(out, std::string_view(std::to_string(v)));
            }

            static constexpr std::string_view HeadMagic = "sgcl-http-cache 1\n";

            std::string head_of(const CacheEntry& e) {
                std::string out(HeadMagic);
                std::lock_guard<std::mutex> g(lock);
                put(out, e.url.as_string_view());
                put(out, int64_t(e.vary.size()));
                for (auto& [name, value] : e.vary) {
                    put(out, name.as_string_view());
                    put(out, value.as_string_view());
                }
                put(out, int64_t(e.status));
                put(out, e.request_time);
                put(out, e.response_time);
                put(out, int64_t(e.uncompressed));
                put(out, int64_t(e.size));
                auto& fields = HeadersAccess::fields(e.fields);
                put(out, int64_t(fields.size()));
                for (auto& f : fields) {
                    put(out, f.first.as_string_view());
                    put(out, f.second.as_string_view());
                }
                return out;
            }

            static optional<std::string_view> take(std::string_view& in) noexcept {
                const size_t colon = in.find(':');
                if (colon == std::string_view::npos || colon == 0 || colon > 10) {
                    return nullopt;
                }
                uint64_t n = 0;
                for (char c : in.substr(0, colon)) {
                    if (c < '0' || c > '9') {
                        return nullopt;
                    }
                    n = n * 10 + uint64_t(c - '0');
                }
                if (in.size() - colon - 1 < n + 1 || in[colon + 1 + n] != '\n') {
                    return nullopt;
                }
                std::string_view v = in.substr(colon + 1, n);
                in.remove_prefix(colon + 2 + n);
                return v;
            }

            static optional<int64_t> take_number(std::string_view& in) noexcept {
                auto v = take(in);
                if (!v || v->empty() || v->size() > 19) {
                    return nullopt;
                }
                // a head file of another program, or a damaged one: "-"
                // alone is no number, and digits past INT64_MAX are refused
                // before they overflow (the file is read, not trusted)
                int64_t n = 0;
                const bool negative = (*v)[0] == '-';
                const std::string_view digits = v->substr(negative ? 1 : 0);
                if (digits.empty()) {
                    return nullopt;
                }
                for (char c : digits) {
                    if (c < '0' || c > '9') {
                        return nullopt;
                    }
                    const int d = c - '0';
                    if (n > (INT64_MAX - d) / 10) {
                        return nullopt;
                    }
                    n = n * 10 + d;
                }
                return negative ? -n : n;
            }

            // An entry of a head file; null for one that does not read back
            static tracked_ptr<CacheEntry> entry_of(std::string_view in) {
                if (in.substr(0, HeadMagic.size()) != HeadMagic) {
                    return tracked_ptr<CacheEntry>();
                }
                in.remove_prefix(HeadMagic.size());
                tracked_ptr e = make_tracked<CacheEntry>();
                auto url = take(in);
                auto nvary = take_number(in);
                if (!url || !nvary || *nvary < 0 || *nvary > 64) {
                    return tracked_ptr<CacheEntry>();
                }
                e->url = string(*url);
                for (int64_t i = 0; i < *nvary; ++i) {
                    auto name = take(in);
                    auto value = take(in);
                    if (!name || !value) {
                        return tracked_ptr<CacheEntry>();
                    }
                    e->vary.push_back(pair<string, string>(string(*name), string(*value)));
                }
                auto status = take_number(in);
                auto request_time = take_number(in);
                auto response_time = take_number(in);
                auto uncompressed = take_number(in);
                auto size = take_number(in);
                auto nfields = take_number(in);
                if (!status || *status < 100 || *status > 999 || !request_time || !response_time || !uncompressed || !size || *size < 0 ||
                    !nfields || *nfields < 0 || *nfields > 10000) {
                    return tracked_ptr<CacheEntry>();
                }
                e->status = int(*status);
                e->request_time = *request_time;
                e->response_time = *response_time;
                e->uncompressed = *uncompressed != 0;
                e->size = uint64_t(*size);
                for (int64_t i = 0; i < *nfields; ++i) {
                    auto name = take(in);
                    auto value = take(in);
                    if (!name || !value) {
                        return tracked_ptr<CacheEntry>();
                    }
                    e->fields.add(string(*name), string(*value));
                }
                return in.empty() ? e : tracked_ptr<CacheEntry>();
            }

            // The entries the directory holds, read at the cache's start: the
            // heads that read back and whose body has its size; the rest
            // (a write broken off, another program's file) removed
            void load() {
                auto list = io::read_dir(directory);
                if (!list) {
                    return;
                }
                vector<tracked_ptr<CacheEntry>> found;
                for (auto& d : *list) {
                    const std::string_view name = d.name.as_string_view();
                    if (name.size() <= 5 || name.substr(name.size() - 5) != ".head") {
                        if (name.size() > 4 && name.substr(name.size() - 4) == ".tmp") {
                            (void)io::remove(d.path);   // a write broken off
                        }
                        continue;
                    }
                    const string base = string(d.path.as_string_view().substr(0, d.path.size() - 5));
                    auto head = io::read_file(d.path);
                    tracked_ptr<CacheEntry> e;
                    if (head) {
                        e = entry_of(std::string_view(reinterpret_cast<const char*>(head->data()), head->size()));
                    }
                    auto body = io::stat(base + ".body");
                    if (!e || !body || body->size != e->size || file_of(*e) != base) {
                        (void)io::remove(d.path);
                        (void)io::remove(base + ".body");
                        continue;
                    }
                    e->file = base;
                    found.push_back(e);
                }
                std::sort(found.begin(), found.end(), [](const tracked_ptr<CacheEntry>& a, const tracked_ptr<CacheEntry>& b) {
                    return a->response_time < b->response_time;
                });
                for (auto& e : found) {
                    store(e);   // the oldest first: the least recently used
                }
            }
        };
    }
}
