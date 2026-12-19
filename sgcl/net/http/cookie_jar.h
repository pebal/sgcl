//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/field_list.h>
#include <sgcl/io/error.h>
#include <sgcl/net/http/cookie.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/url.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/io/file.h>
#include <sgcl/io/fs.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/layout.h>
#include <sgcl/time/zone.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::net::http {
    class cookie_jar;

    namespace detail {
        // A cookie as the jar keeps it (RFC 6265bis §5.7): the domain without
        // a dot in front, the path the cookie applies to, the times in
        // nanoseconds since 1970, the order of creation for the ties
        struct JarEntry {
            string name;
            string value;
            string domain;
            string path;
            int64_t expiry = 0;          // persistent ones'
            int64_t created = 0;
            int64_t last_access = 0;
            uint64_t sequence = 0;       // creation's order: the same as created's, without its ties
            bool persistent = false;
            bool host_only = true;
            bool secure = false;
            bool http_only = false;
            bool partitioned = false;
            uint8_t same_site = 0;       // 0 none given, 1 Strict, 2 Lax, 3 None
        };

        // The jar: its cookies in buckets by the registrable domain of their
        // domain (the domain itself when it has none: an address, a public
        // suffix's own host-only cookies), under one lock
        struct JarState;   // src/net/http/cookie_jar_state.h (the library's alone)

        struct CookieJarAccess {
            static const tracked_ptr<JarState>& state(const cookie_jar& j) noexcept;
        };

        // 400 days: RFC 6265bis §5.5's limit of Expires and Max-Age
        inline constexpr int64_t JarAgeLimit = int64_t(400) * 86400 * 1000000000;

        SGCL_INLINE_HOT int64_t jar_add(int64_t a, int64_t b) noexcept {
            return a > INT64_MAX - b ? INT64_MAX : a + b;
        }

        SGCL_INLINE_HOT const char* same_site_text(uint8_t s) noexcept {
            return s == 1 ? "Strict" : s == 2 ? "Lax" : s == 3 ? "None" : "";
        }

        SGCL_INLINE_HOT uint8_t same_site_of(std::string_view s) noexcept {
            return iequal(s, "strict") ? 1 : iequal(s, "lax") ? 2 : iequal(s, "none") ? 3 : 0;
        }

        // Whether s holds a control a cookie may not (RFC 6265bis §5.6:
        // %x00-08, %x0A-1F, %x7F; a tab is allowed)
        SGCL_API bool jar_has_control(std::string_view s) noexcept;

        // RFC 6265 §5.1.3: the host is the domain, or a name under it (an
        // address only the same)
        SGCL_INLINE_HOT bool domain_match(std::string_view host, std::string_view domain, bool host_is_ip) noexcept {
            if (host == domain) {
                return true;
            }
            return !host_is_ip && host.size() > domain.size() && host[host.size() - domain.size() - 1] == '.'
                && host.substr(host.size() - domain.size()) == domain;
        }

        // §5.1.4: the request's path is the cookie's, or under it
        SGCL_INLINE_HOT bool path_match(std::string_view request, std::string_view cookie) noexcept {
            if (request.size() < cookie.size() || request.substr(0, cookie.size()) != cookie) {
                return false;
            }
            return request.size() == cookie.size() || cookie.back() == '/' || request[cookie.size()] == '/';
        }

        // §5.1.4: the default path of a request's path, its directory
        SGCL_API std::string_view default_path(std::string_view path) noexcept;

        // The bucket of a host or a domain: its registrable domain, itself
        // for an address or a public suffix
        SGCL_API std::string_view jar_bucket(std::string_view name, bool is_ip) noexcept;

        // What of a request URL the jar asks: the host as cookies compare it
        // (lower case, A-labels, no dot at its end), whether it is an address,
        // whether the origin is secure, and the path
        struct JarTarget {
            std::string host;
            bool is_ip = false;
            bool secure = false;
            string path;
        };

        // Secure: https and wss, and the loopback as browsers take it
        // (RFC 6265bis §5.8.3's note: localhost is trusted): localhost, a
        // name under it, 127.0.0.0/8 and ::1
        SGCL_API optional<JarTarget> jar_target(const net::url& u) noexcept;

        // A Domain attribute as the jar compares it: a dot in front left
        // out, lower case, A-labels; "" for none, nullopt for one that
        // cannot be (a dot at its end, a name IDNA refuses)
        SGCL_API optional<std::string> jar_domain(std::string_view d) noexcept;

        SGCL_INLINE_HOT bool jar_prefix(std::string_view name, std::string_view prefix) noexcept {
            return name.size() >= prefix.size() && iequal(name.substr(0, prefix.size()), prefix);
        }

        SGCL_INLINE_HOT bool jar_same(const JarEntry& a, const JarEntry& b) noexcept {
            return a.host_only == b.host_only && a.name == b.name && a.domain == b.domain && a.path == b.path;
        }

        // The cookie of an entry: the domain with a dot in front for a
        // domain cookie, as browsers show it, the host alone for a
        // host-only one; the expiry as Expires
        SGCL_API cookie jar_cookie(const JarEntry& e) noexcept;

        // Every lock taken is the jar's own, and the work under it is a few
        // comparisons per cookie of one bucket
        class Jar {
        public:
            // An entry put in, replacing the one of its name, domain,
            // host-only and path (keeping its creation), the limits then
            // held; an expired one removes that one and stays out
            SGCL_API static void store(JarState& s, JarEntry e, const string& bucket, int64_t now, bool keep_created) noexcept;

            // The expired cookies of a bucket out
            SGCL_API static size_t purge(JarState& s, vector<JarEntry>& list, int64_t now) noexcept;

            // RFC 6265bis §5.7's eviction within a domain: the expired, then
            // the cookies without Secure, then the rest, the least recently
            // used first in each
            SGCL_API static void limit_bucket(JarState& s, vector<JarEntry>& list, int64_t now) noexcept;

            // Past the jar's limit: the expired everywhere, then the least
            // recently used of all
            SGCL_API static void limit_total(JarState& s, int64_t now) noexcept;

            SGCL_API static void drop_empty(JarState& s) noexcept;

            // The order of creation: the time, then the order the jar took
            // them in (a file's cookies loaded in their times' order)
            SGCL_INLINE_HOT static bool created_before(const JarEntry& a, const JarEntry& b) noexcept {
                return a.created != b.created ? a.created < b.created : a.sequence < b.sequence;
            }

            SGCL_INLINE_HOT static bool older(const JarEntry& a, const JarEntry& b) noexcept {
                return a.last_access < b.last_access || (a.last_access == b.last_access && a.sequence < b.sequence);
            }

            // RFC 6265bis §5.7 for one cookie a response to u set
            SGCL_API static void set(JarState& s, const JarTarget& t, const cookie& c, int64_t now) noexcept;

            // §5.8.3: the cookies for t, longer paths first, then earlier
            // creation; their last access now
            SGCL_API static vector<JarEntry*> matching(JarState& s, const JarTarget& t, int64_t now) noexcept;
        };

        // A cookie's value in a Cookie field: as it came, in quotes when it
        // holds a space or a comma (the quotes cookie::parse took off), as Go
        // writes it
        SGCL_INLINE_HOT bool jar_quoted(std::string_view v) noexcept {
            return v.find_first_of(" ,") != std::string_view::npos;
        }

        // A cookie of the file save() writes: the times as RFC 3339 in UTC,
        // Expires "" for a session cookie; a value or a path that is not
        // UTF-8 (a cookie's bytes are any) in hexadecimal instead, which JSON
        // text could not carry as it is
        struct JarRecord {
            string name;
            string value;
            string value_hex;
            string domain;
            bool host_only = true;
            string path;
            string path_hex;
            string expires;
            bool secure = false;
            bool http_only = false;
            string same_site;
            bool partitioned = false;
            string created;
            string last_access;

            SGCL_API void describe(field_list& f);
        };

        struct JarFile {
            int64_t version = 0;         // 1; a text that sets none is no jar's
            vector<JarRecord> cookies;

            SGCL_API void describe(field_list& f);
        };

        SGCL_INLINE_HOT string jar_time(int64_t ns) noexcept {
            return time::datetime::from_unix_nano(ns, time::zone::utc()).format(time::rfc3339_nano);
        }

        SGCL_API optional<int64_t> jar_parse_time(const string& text) noexcept;

        // A record of a file as an entry, held to what set() would have
        // stored; nullopt for one that could not have been
        // A field written as text or, when not UTF-8, in hexadecimal: the
        // bytes, nullopt for both given or a broken hexadecimal
        SGCL_API optional<string> jar_bytes(const string& as_text, const string& as_hex) noexcept;

        SGCL_API optional<JarEntry> jar_entry(const JarRecord& r, int64_t now) noexcept;
    }

    // A cookie jar: the cookies the responses to a client set, kept by RFC
    // 6265's storage model and handed to the requests they belong to (Go's
    // net/http/cookiejar with x/net/publicsuffix in one). A one-word handle,
    // thread-safe: a copy is the same jar, shared by a client's concurrent
    // requests and by any number of clients.
    //
    // Stored (RFC 6265 §5.3, RFC 6265bis §5.7): a cookie of a domain only
    // from a host under it, and never for a public suffix (the embedded
    // list, public_suffix.h; a Domain equal to a suffix that is the host
    // makes a host-only cookie); the default path from the URL's path;
    // Max-Age before Expires, both held to 400 days, zero, a negative age or
    // a past date deleting the cookie; a cookie of the same name, domain,
    // host-only flag and path replaced, its creation kept. RFC 6265bis's
    // rules as browsers follow them: Secure set only from a secure origin
    // (https, wss, or the loopback: localhost and 127.0.0.0/8, ::1), a
    // cookie from an insecure origin never shadowing a Secure one, the
    // prefixes __Secure- (Secure) and __Host- (Secure, no Domain, Path=/),
    // SameSite=None only with Secure, a name and value of 4096 bytes at
    // most and no controls; SameSite is kept and shown, but the client
    // sends what matches regardless (a client has no site of its own).
    //
    // Sent (§5.4): the cookies whose domain and path match the URL, Secure
    // ones over a secure origin, the longer paths first and then the older
    // ones, their last access recorded. Limits: 180 cookies a registrable
    // domain and 3000 in all by default; past one the expired go first,
    // then (within a domain) those without Secure, the least recently used
    // first.
    //
    // save() and load() keep the jar in a JSON file across runs (session
    // cookies only when asked), which Go's jar has no way to do.
    class cookie_jar {
    public:
        // The limits of a jar
        struct options {
            size_t max_cookies = 3000;               // in all
            size_t max_cookies_per_domain = 180;     // a registrable domain's
        };

        // An empty jar with the default limits
        SGCL_API cookie_jar() noexcept;

        // An empty jar with the limits of o
        SGCL_API explicit cookie_jar(const options& o) noexcept;

        // The cookies a response from u set (Go's SetCookies): each stored,
        // replaced, deleted or refused by the rules above. A URL other than
        // http, https, ws and wss, or without a host, sets nothing
        SGCL_API void set_cookies(const net::url& u, const vector<cookie>& cookies) const noexcept;

        // The cookies a request to u carries (Go's Cookies), in the order
        // they are sent, each with its domain (a dot in front for a domain
        // cookie), path, expiry and flags
        SGCL_API vector<cookie> cookies(const net::url& u) const noexcept;

        // The value of the Cookie field of a request to u, "a=1; b=2", ""
        // when no cookie matches
        SGCL_API string header(const net::url& u) const noexcept;

        // Every cookie of the jar that has not expired, by domain and then
        // in the order they were created
        SGCL_API vector<cookie> all() const noexcept;

        // The cookies held, the expired among them until they are found
        SGCL_API size_t size() const noexcept;

        SGCL_INLINE_HOT bool empty() const noexcept {
            return size() == 0;
        }

        // The cookie of the name and path set for domain (a host-only one of
        // that host and a domain cookie of it both; a dot in front is
        // ignored); whether one was there
        SGCL_API bool remove(string_view domain, string_view path, string_view name) const noexcept;

        // Every cookie of domain and of the names under it ("example.com":
        // www.example.com's too); how many
        SGCL_API size_t remove(string_view domain) const noexcept;

        // Every cookie out
        SGCL_API void clear() const noexcept;

        // The expired cookies out (the jar drops them as it finds them
        // anyway); how many
        SGCL_API size_t clear_expired() const noexcept;

        // The session cookies out, as a browser's restart does; how many
        SGCL_API size_t clear_session() const noexcept;

        // The jar as JSON text: the persistent cookies that have not
        // expired, and the session ones too when session_cookies is true
        SGCL_API string to_json(bool session_cookies = false) const noexcept;

        // The cookies of text, which to_json() or save() wrote, put in the
        // jar beside the ones there (each replacing one of its name, domain,
        // host-only flag and path), the expired left out; the limits held.
        // net::errc::invalid_cookie, and nothing put in, for a text that is
        // not such a file or holds a cookie the jar could not have stored
        expected<void, io::error> load_json(string_view text) const noexcept {
            return _load(text, "load cookie jar", string_view());
        }

        // to_json() written to the file at path, readable by its owner alone
        // (0600), through a temporary beside it renamed over it (io's atomic
        // write_file: a name of its own made with O_EXCL, never a file or
        // a link somebody put there, which the cookies would be written
        // into), so that a crash leaves the old file or the new one
        expected<void, io::error> save(string_view path, bool session_cookies = false) const {
            return io::write_file(path, to_json(session_cookies), io::write_options{.mode = io::permissions(0600), .atomic = true});
        }

        async::task<expected<void, io::error>> async_save(string path, bool session_cookies = false) const noexcept {
            return _co_save(*this, std::move(path), session_cookies);
        }

        // The cookies of the file at path, as load_json takes them; the
        // file's error (ENOENT for a jar never saved), or invalid_cookie
        SGCL_API expected<void, io::error> load(string_view path) const;

        async::task<expected<void, io::error>> async_load(string path) const noexcept {
            return _co_load(*this, std::move(path));
        }

    private:
        friend struct detail::CookieJarAccess;
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT cookie_jar(sgcl::detail::FromWord, const tracked_ptr<detail::JarState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::JarState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::JarState>& _handle_word() const noexcept {
            return _s;
        }

        SGCL_API static async::task<expected<void, io::error>> _co_save(cookie_jar jar, string path, bool session_cookies) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_load(cookie_jar jar, string path) noexcept;

        SGCL_API expected<void, io::error> _load(string_view text, const char* op, string_view path) const noexcept;

        tracked_ptr<detail::JarState> _s;
    };

    namespace detail {
        SGCL_INLINE_HOT const tracked_ptr<JarState>& CookieJarAccess::state(const cookie_jar& j) noexcept {
            return j._s;
        }
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::http::cookie_jar) == 8);
    static_assert(alignof(sgcl::net::http::cookie_jar) == 8);
    static_assert(sizeof(sgcl::net::http::cookie_jar::options) == 16);
    static_assert(alignof(sgcl::net::http::cookie_jar::options) == 8);
}
#endif
// ABI layout end
