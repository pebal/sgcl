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
#include <sgcl/io/error.h>
#include <sgcl/net/dns.h>
#include <sgcl/net/error.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/server.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/time/datetime.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

// SMTP MTA Strict Transport Security (RFC 8461): a mail domain's promise,
// published as a TXT record at "_mta-sts.<domain>" and a policy file at
// "https://mta-sts.<domain>/.well-known/mta-sts.txt", that its exchangers
// take STARTTLS with a certificate valid for their names, and which names
// those are. A sender that keeps the policy (a cache, §5.1) refuses to
// deliver in clear text or to another host while the policy enforces:
// smtp::deliver applies it by itself
namespace sgcl::inline v1::net::mta_sts {
    // What a policy asks of a sender (§5)
    enum class mode : uint8_t {
        none,       // nothing: the domain withdraws its policy
        testing,    // deliver as without it, report the failures (TLS-RPT)
        enforce     // deliver only to a matching host over valid TLS
    };

    // "none", "testing", "enforce" as a policy writes it
    SGCL_API string to_string(mode m) noexcept;

    struct record;
    struct policy;

    namespace detail {
        SGCL_API expected<record, io::error> sts_record_parse(std::string_view text);
        SGCL_API expected<policy, io::error> sts_policy_parse(std::string_view text);
    }

    // The TXT record at "_mta-sts.<domain>" (RFC 8461 §3.1): the version and
    // the id of the policy published, which changes whenever the policy
    // does. A plain value; to_string writes it back.
    struct record {
        string id;   // 1 to 32 letters and digits

        record() = default;

        // The text of a TXT record ("v=STSv1; id=20160831085700Z;"):
        // errc::malformed_mta_sts for one that does not start with
        // v=STSv1, has no id, an id of other characters or more than 32,
        // or a field that is no name=value (§3.1's extension fields are
        // passed over)
        static expected<record, io::error> parse(string_view text) {
            return detail::sts_record_parse(text);
        }

        // The record a literal spells: parse's value or its
        // bad_expected_access<io::error> (DESIGN 234)
        explicit record(string_view text)
        : record(parse(text).value()) {
        }

        // A char array is read up to its first NUL or its end, never past
        // (RULES 4, DESIGN 980): the better match for an array, which never
        // decays into the view's strlen
        template<size_t N>
        explicit record(const char (&text)[N])
        : record(sgcl::detail::array_text<char, std::char_traits<char>>(text)) {
        }

        // A null pointer is no text (a string_view would take it, C++20)
        record(std::nullptr_t) = delete;

        // "v=STSv1; id=20160831085700Z;"
        SGCL_API string to_string() const;

        friend bool operator==(const record&, const record&) noexcept = default;
    };

    // A policy (RFC 8461 §3.2): the mode, the patterns of the exchangers
    // the domain sends mail to, and how long a sender keeps it; with what
    // a lookup knows of it — the domain, the id of the record it was
    // fetched under, when. A plain value; to_string writes the file.
    struct policy {
        mta_sts::mode mode = mta_sts::mode::none;
        vector<string> mx;                      // "mail.example.com", "*.example.net" (one label in place of "*")
        duration max_age = duration::zero();    // whole seconds, at most 31557600 (a year)
        string domain;                          // the policy domain (a lookup's; parse leaves it empty)
        string id;                              // the record's id it was fetched under (a lookup's)
        optional<time::datetime> fetched;       // when it was fetched (a lookup's); it expires max_age later

        policy() = default;

        // The text of a policy file, lines ending in CRLF or LF: "version:
        // STSv1", "mode:", "max_age:" and one "mx:" per pattern (none needed
        // with mode none); fields of other names passed over, a field other
        // than mx given twice taken at its first. errc::malformed_mta_sts for
        // a line that is no field, a version that is not STSv1, a mode of
        // another word, a max_age that is no number or past 31557600, a
        // pattern that is no domain, or a field missing
        static expected<policy, io::error> parse(string_view text) {
            return detail::sts_policy_parse(text);
        }

        // The policy a literal spells: parse's value or its
        // bad_expected_access<io::error> (DESIGN 234)
        explicit policy(string_view text)
        : policy(parse(text).value()) {
        }

        // A char array is read up to its first NUL or its end, never past
        // (RULES 4, DESIGN 980): the better match for an array, which never
        // decays into the view's strlen
        template<size_t N>
        explicit policy(const char (&text)[N])
        : policy(sgcl::detail::array_text<char, std::char_traits<char>>(text)) {
        }

        // A null pointer is no text (a string_view would take it, C++20)
        policy(std::nullptr_t) = delete;

        // The file: "version: STSv1\r\nmode: enforce\r\nmx: mail.example.com\r\nmax_age: 604800\r\n"
        SGCL_API string to_string() const;

        // Whether an exchanger's name matches a pattern (§4.1): equal to
        // one, or a pattern "*.example.net" with exactly one label in place
        // of the "*"; without case, a final dot passed over
        SGCL_API bool matches(string_view mx_host) const noexcept;

        // Whether its max_age has passed since it was fetched; a policy
        // never fetched (parsed, made by the program) never expires
        bool expired(const time::datetime& at = time::now()) const noexcept {
            return fetched && fetched->unix_seconds() + max_age.milliseconds() / 1000 < at.unix_seconds();
        }

        friend bool operator==(const policy&, const policy&) noexcept = default;
    };

    // How a policy is looked up: the resolver of the TXT record (the
    // module's own; servers empty: /etc/resolv.conf's), the HTTP client of
    // the fetch (its TLS roots, proxy, dial and timeouts; its redirects
    // never followed, §3.3), and the longest the fetch may take
    struct options {
        net::dns::options dns;
        net::http::client http;
        duration timeout = 60 * second;
    };

    class cache;

    namespace detail {
        using namespace sgcl::net::detail;

        inline constexpr size_t MaxPolicyBytes = 64 * 1024;          // §3.3: a sender may refuse larger
        inline constexpr int64_t MaxAgeSeconds = 31557600;

        SGCL_INLINE_HOT constexpr bool sts_alnum(char c) noexcept {
            return (c >= '0' && c <= '9') || ((c | 0x20) >= 'a' && (c | 0x20) <= 'z');
        }

        SGCL_API bool sts_ext_name(std::string_view n) noexcept;

        inline io::error sts_bad(const char* op, const char* why) noexcept {
            return net_error(net::errc::malformed_mta_sts, op, string(why));
        }

        // §3.1: sts-version 1*(sts-sep sts-field) [sts-sep]
        SGCL_API expected<record, io::error> sts_record_parse(std::string_view s);

        // A pattern: ["*."] Domain (§3.2), labels of letters, digits and "-"
        SGCL_API bool sts_pattern(std::string_view p) noexcept;

        // §3.2: fields "name:" *WSP value, lines ending in LF or CRLF
        SGCL_API expected<policy, io::error> sts_policy_parse(std::string_view s);

        // What the cache holds: the policies by domain, the soonest to
        // expire dropped first past the capacity
        struct StsCacheState;   // src/net/mta_sts_state.h (the library's alone)

        // The process's cache, for a delivery without one of its own: made
        // at the first use, never destroyed (nothing of it runs at exit)
        SGCL_API const tracked_ptr<StsCacheState>& process_sts_cache();

        struct StsCacheAccess {
            static const tracked_ptr<StsCacheState>& state(const cache& c) noexcept;
        };

        // What failed on the way to a policy, for TLS-RPT (RFC 8460 §4.3.2.2)
        enum class StsFailure : uint8_t {
            none,
            fetch_error,    // sts-policy-fetch-error: the HTTPS fetch did not give a 200
            invalid,        // sts-policy-invalid: the record or the file does not parse
            webpki          // sts-webpki-invalid: the policy host's certificate did not verify
        };

        // A domain as the policy names it, or "" for no name
        SGCL_API std::string sts_domain(std::string_view d);

        // The one STSv1 record of the domain's TXT records (§3.1: those that
        // do not start with "v=STSv1;" passed over, more than one is none)
        struct StsRecordLookup {
            optional<record> found;
            bool dns_failed = false;      // a failure other than no record
            bool invalid = false;         // one record that does not parse
            io::error error;
        };

        SGCL_API async::task<StsRecordLookup> sts_lookup_record(std::string domain, net::dns::options o);

        struct StsFetch {
            optional<policy> found;
            StsFailure failure = StsFailure::none;
            io::error error;
        };

        // The policy file of the domain over HTTPS (§3.3): status 200,
        // text/plain, at most 64 KB, no redirect
        SGCL_API async::task<StsFetch> sts_fetch(std::string domain, net::http::client http, duration timeout);

        SGCL_API async::task<expected<policy, io::error>> sts_lookup(string domain, options o);

        // The policy that applies now, through a cache (§5.1, §3.3)
        struct StsApplied {
            optional<policy> found;
            StsFailure failure = StsFailure::none;   // what failed while a record was there
        };

        SGCL_API async::task<StsApplied> sts_apply(tracked_ptr<StsCacheState> c, std::string domain, net::dns::options dns, net::http::client http, duration timeout);
    }

    // The policies a sender keeps (RFC 8461 §5.1): each domain's until its
    // max_age passes, fetched again when the record's id changes, applied
    // from here when the record or the fetch fails. A handle of one word;
    // its copies are the same cache, safe from many threads. A delivery
    // without one of its own (smtp::options::mta_sts_cache) shares the
    // process's.
    class cache {
    public:
        // A cache of at most `capacity` domains (0: none kept), the policy
        // soonest to expire dropped first
        SGCL_API explicit cache(size_t capacity = 1024) noexcept;

        // The policy kept for the domain while it has not expired
        SGCL_API optional<policy> find(string_view domain) const;

        // A policy kept under its domain, in place of the one there: one the
        // program saved (policies()) and loads back. One of no domain is
        // not kept
        SGCL_API void insert(const policy& p) const;

        SGCL_API void erase(string_view domain) const;

        // Every policy kept that has not expired, to save
        SGCL_API vector<policy> policies() const;

        SGCL_API size_t size() const noexcept;

        SGCL_API size_t capacity() const noexcept;

        // Everything dropped: the next deliveries fetch again
        SGCL_API void clear() const noexcept;

        // The policy that applies to mail for the domain now: its record
        // asked of DNS; the policy kept when the record's id is its id, else
        // the policy fetched and kept; a lookup or a fetch that fails falls
        // back to the policy kept while it has not expired. nullopt: the
        // domain has no policy. The error only for a domain that is no name
        // `get(...)` on this thread, `co_await async_get(...)` in a task
        // rules-lint: ok never empty: every constructor makes the state (src/net/mta_sts.cpp), a move copies the word and atomic<cache>'s default is a default cache (H3 cannot see that body)
        expected<optional<policy>, io::error> get(const string& domain, const options& o = {}) const {
            return _co_get(_s, domain, o).wait();
        }

        // rules-lint: ok never empty: as get() above
        async::task<expected<optional<policy>, io::error>> async_get(string domain, options o = {}) const noexcept {
            return _co_get(_s, std::move(domain), std::move(o));
        }

        friend bool operator==(const cache& a, const cache& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend struct detail::StsCacheAccess;
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT cache(sgcl::detail::FromWord, const tracked_ptr<detail::StsCacheState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::StsCacheState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::StsCacheState>& _handle_word() const noexcept {
            return _s;
        }

        SGCL_API static async::task<expected<optional<policy>, io::error>> _co_get(tracked_ptr<detail::StsCacheState> s, string domain, options o) noexcept;

        tracked_ptr<detail::StsCacheState> _s;
    };

    namespace detail {
        SGCL_INLINE_HOT const tracked_ptr<StsCacheState>& StsCacheAccess::state(const cache& c) noexcept {
            return c._s;
        }
    }

    // The policy of a domain as published now, no cache: its TXT record at
    // "_mta-sts.<domain>" (exactly one starting v=STSv1), then the file at
    // "https://mta-sts.<domain>/.well-known/mta-sts.txt" — status 200,
    // text/plain, at most 64 KB, no redirect followed; the policy's domain,
    // id and fetched filled. net::errc::no_data for no record (or more than
    // one), malformed_mta_sts for one or a file that does not parse or a
    // file of another type, http_status for a status other than 200,
    // body_too_large past 64 KB, invalid_address for no domain; the
    // errors of the fetch's connection and TLS
    // `lookup(...)` on this thread, `co_await async_lookup(...)` in a task
    SGCL_API expected<policy, io::error> lookup(const string& domain, const options& o = {});

    SGCL_API async::task<expected<policy, io::error>> async_lookup(string domain, options o = {}) noexcept;

    // The publishing side: a handler that answers GET (and HEAD) of
    // "/.well-known/mta-sts.txt" with the policy's file as text/plain, 404
    // for any other path, 405 for another method; to route on the server
    // of "mta-sts.<domain>" over HTTPS
    SGCL_API net::http::handler serve(const policy& p);
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::mta_sts::record) == 8);
    static_assert(alignof(sgcl::net::mta_sts::record) == 8);
    static_assert(sizeof(sgcl::net::mta_sts::policy) == 80);
    static_assert(alignof(sgcl::net::mta_sts::policy) == 8);
    static_assert(sizeof(sgcl::net::mta_sts::options) == 944);
    static_assert(alignof(sgcl::net::mta_sts::options) == 8);
    static_assert(sizeof(sgcl::net::mta_sts::cache) == 8);
    static_assert(alignof(sgcl::net::mta_sts::cache) == 8);
}
#endif
// ABI layout end
