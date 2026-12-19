//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/io/error.h>
#include <sgcl/net/dkim.h>
#include <sgcl/net/dns.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/spf.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

// Domain-based Message Authentication, Reporting and Conformance (RFC
// 7489): what the domain of a message's From asks a receiver to do with
// mail that neither SPF nor DKIM ties to it — its record found at
// "_dmarc.<domain>" or at its organizational domain's (the registrable
// domain of the Public Suffix List, net::http::registrable_domain), the
// identifiers aligned relaxed or strict, the policy for the domain, its
// subdomains (sp=) and its names that do not exist (np=, RFC 9091), the
// sample of pct=; aggregate reports read
namespace sgcl::inline v1::net::dmarc {
    // What a record asks for mail that fails
    enum class policy : uint8_t {
        none,         // nothing: monitoring
        quarantine,   // treated as suspicious (a spam folder)
        reject        // refused
    };

    // A check's result as RFC 8601 names DMARC's
    enum class status : uint8_t {
        none,        // the domain has no record
        pass,        // SPF or DKIM passed for an aligned domain
        fail,        // neither did
        temperror,   // DNS failed for now
        permerror    // no domain to check (no From, or more than one of different domains)
    };

    SGCL_API string to_string(policy p) noexcept;

    SGCL_API string to_string(status s) noexcept;

    namespace detail {
        using namespace sgcl::net::detail;
    }

    struct record;

    namespace detail {
        SGCL_API expected<record, io::error> dmarc_record_parse(std::string_view text);
    }

    // A DMARC record (RFC 7489 §6.3): the policy, the subdomains' and the
    // non-existent names' when they differ, the alignment modes, the
    // sample, where reports go and how. A plain value of the record's
    // fields; to_string writes it back, the tags at their defaults left out.
    struct record {
        dmarc::policy policy = dmarc::policy::none;   // p=
        optional<dmarc::policy> subdomain_policy;     // sp=: the subdomains' policy; none: policy
        optional<dmarc::policy> nonexistent_policy;   // np= (RFC 9091): the policy of names that do not exist; none: subdomain_policy, then policy
        bool strict_dkim = false;                     // adkim=s: d= equal to From's domain, not only of its organization
        bool strict_spf = false;                      // aspf=s: the same for SPF's domain
        int percent = 100;                            // pct=: the percentage of failing mail the policy is applied to
        string failure_options = string("0");         // fo=: when failure reports are asked for
        vector<string> aggregate_reports;             // rua=: where aggregate reports go ("mailto:dmarc@example.com")
        vector<string> failure_reports;               // ruf=: where failure reports go
        duration report_interval = 24 * hour;         // ri=: the time between aggregate reports, in whole seconds
        string report_format = string("afrf");        // rf=: the format of failure reports

        record() = default;

        // The text of a TXT record ("v=DMARC1; p=reject; rua=mailto:d@example.com").
        // A record whose p= is missing or unknown is p=none when it names
        // rua (§6.6.3), errc::malformed_dmarc otherwise, as is one that does
        // not start with v=DMARC1; a bad value of another tag leaves its
        // default (§6.3); unknown tags are ignored
        static expected<record, io::error> parse(string_view text) {
            return detail::dmarc_record_parse(text);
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

        // "v=DMARC1; p=reject; sp=none; adkim=s; pct=50; rua=mailto:d@example.com"
        SGCL_API string to_string() const;

        friend bool operator==(const record&, const record&) noexcept = default;
    };

    namespace detail {
        // record::parse on the text's bytes
        SGCL_API expected<record, io::error> dmarc_record_parse(std::string_view text);
    }

    // A check's outcome: the status; From's domain and where its record
    // was found (the domain, or its organizational domain); the record;
    // which of DKIM and SPF passed aligned; the policy the record sets for
    // this domain (p, sp or np), and what to do (the policy, one step
    // milder for a failing message outside pct's sample; none for a pass)
    struct result {
        dmarc::status status = dmarc::status::none;
        string domain;
        string record_domain;
        optional<dmarc::record> record;
        bool dkim_aligned = false;
        bool spf_aligned = false;
        dmarc::policy policy = dmarc::policy::none;
        dmarc::policy disposition = dmarc::policy::none;
        string reason;
    };

    // The resolver of the records (the module's own; servers empty:
    // /etc/resolv.conf's)
    struct options {
        net::dns::options dns;
    };

    namespace detail {

        SGCL_API async::task<expected<dmarc::record, io::error>> dmarc_lookup(string domain, options o);

        SGCL_API async::task<dmarc::result> dmarc_check(string from_domain, spf::result spf, vector<dkim::result> dkim, options o);
    }

    // The record that applies to mail from the domain: its own, else its
    // organizational domain's. net::errc::no_data when there is none (or
    // more than one), server_failure when DNS failed, malformed_dmarc
    // for one that does not parse, invalid_address for no domain
    // `lookup(...)` on this thread, `co_await async_lookup(...)` in a task
    SGCL_API expected<record, io::error> lookup(const string& domain, const options& o = {});

    SGCL_API async::task<expected<record, io::error>> async_lookup(string domain, options o = {}) noexcept;

    // DMARC for a message whose From is of from_domain, given what SPF
    // and DKIM found for it: the record discovered, the identifiers
    // aligned, the policy and the disposition. A check never fails: what
    // went wrong is its status and reason
    // `check(...)` on this thread, `co_await async_check(...)` in a task
    SGCL_API result check(const string& from_domain, const spf::result& spf, const vector<dkim::result>& dkim, const options& o = {});

    SGCL_API async::task<result> async_check(string from_domain, spf::result spf, vector<dkim::result> dkim, options o = {}) noexcept;

    // An aggregate report (RFC 7489 §7.2, Appendix C): who sent it, for
    // which period and domain, the policy it saw published, and a row per
    // source address with what was done and what SPF and DKIM found.
    // Reports come zipped or gzipped in mail; the XML inside is parsed.
    struct report {
        // One result of SPF or DKIM in a row: the domain, DKIM's selector
        // or SPF's scope ("mfrom", "helo"), the result ("pass", "fail", ...)
        struct auth_result {
            string domain;
            string selector;
            string scope;
            string result;

            friend bool operator==(const auth_result&, const auth_result&) noexcept = default;
        };

        // A source and what was done with its messages
        struct row {
            ip_address source;              // source_ip
            uint64_t count = 0;             // the messages
            dmarc::policy disposition = dmarc::policy::none;
            string dkim;                    // policy_evaluated's DKIM: "pass" or "fail"
            string spf;                     // and SPF's
            vector<string> reasons;         // the overrides' types ("forwarded", "local_policy", ...)
            string header_from;             // the identifiers
            string envelope_from;
            string envelope_to;
            vector<auth_result> dkim_results;
            vector<auth_result> spf_results;

            friend bool operator==(const row&, const row&) noexcept = default;
        };

        string org_name;                    // report_metadata
        string email;
        string report_id;
        int64_t begin = 0;                  // the period, seconds since the epoch
        int64_t end = 0;
        vector<string> errors;
        string domain;                      // policy_published
        dmarc::record policy;
        vector<row> rows;

        // The XML of a report; errc::malformed_dmarc when it is not XML or
        // not a feedback document with its metadata and policy
        SGCL_API static expected<report, io::error> parse(string_view xml_text);
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::dmarc::record) == 88);
    static_assert(alignof(sgcl::net::dmarc::record) == 8);
    static_assert(sizeof(sgcl::net::dmarc::result) == 136);
    static_assert(alignof(sgcl::net::dmarc::result) == 8);
    static_assert(sizeof(sgcl::net::dmarc::options) == 72);
    static_assert(alignof(sgcl::net::dmarc::options) == 8);
    static_assert(sizeof(sgcl::net::dmarc::report) == 184);
    static_assert(alignof(sgcl::net::dmarc::report) == 8);
    static_assert(sizeof(sgcl::net::dmarc::report::auth_result) == 32);
    static_assert(alignof(sgcl::net::dmarc::report::auth_result) == 8);
    static_assert(sizeof(sgcl::net::dmarc::report::row) == 160);
    static_assert(alignof(sgcl::net::dmarc::report::row) == 8);
}
#endif
// ABI layout end
