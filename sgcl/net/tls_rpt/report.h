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
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/mta_sts.h>
#include <sgcl/net/http/server.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/compress/gzip.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/function.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/email.h>
#include <sgcl/encoding/json.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/zone.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

// SMTP TLS Reporting (RFC 8460): what a sender of mail tells a receiving
// domain of the TLS sessions it made with the domain's exchangers — how
// many succeeded under each policy (MTA-STS, DANE, none), which failed
// and why — as a JSON report sent daily to the addresses the domain
// publishes at "_smtp._tls.<domain>". The record, the report both ways,
// a recorder that counts sessions (smtp::deliver records its own), the
// report's mail form; sending is tls_rpt/send.h
namespace sgcl::inline v1::net::tls_rpt {
    // The kind of policy a session was made under (RFC 8460 §4.4)
    enum class policy_type : uint8_t {
        sts,               // an MTA-STS policy (RFC 8461)
        tlsa,              // DANE's TLSA records (RFC 7672)
        no_policy_found    // none: opportunistic TLS
    };

    // Why a session failed (RFC 8460 §4.3)
    enum class result_type : uint8_t {
        starttls_not_supported,       // the exchanger offered no STARTTLS
        certificate_host_mismatch,    // its certificate is not of its name
        certificate_expired,          // its certificate has expired (or is not yet valid)
        certificate_not_trusted,      // its certificate leads to no trusted root
        validation_failure,           // any other failure of TLS or of the policy
        tlsa_invalid,                 // DANE: a TLSA record that does not validate
        dnssec_invalid,               // DANE: DNSSEC failed
        dane_required,                // DANE: no TLSA where one is required
        sts_policy_fetch_error,       // MTA-STS: the policy could not be fetched
        sts_policy_invalid,           // MTA-STS: the policy does not parse
        sts_webpki_invalid            // MTA-STS: the policy host's certificate does not verify
    };

    // "sts", "tlsa", "no-policy-found" as a report writes it
    SGCL_API string to_string(policy_type t) noexcept;

    // "starttls-not-supported", ... as a report writes it
    SGCL_API string to_string(result_type t) noexcept;

    struct record;
    struct report;

    namespace detail {
        SGCL_API expected<record, io::error> rpt_record_parse(std::string_view text);
        SGCL_API expected<report, io::error> rpt_report_parse(std::string_view json_text);
    }

    // The TXT record at "_smtp._tls.<domain>" (RFC 8460 §3): where the
    // domain's reports go. A plain value; to_string writes it back.
    struct record {
        vector<string> rua;   // "mailto:tlsrpt@example.com", "https://reports.example.com/tlsrpt", in their order

        record() = default;

        // The text of a TXT record ("v=TLSRPTv1; rua=mailto:r@example.com"):
        // errc::malformed_tls_report for one that does not start with
        // v=TLSRPTv1, has no rua, or a field that is no name=value; URIs of
        // schemes other than mailto and https are kept (send passes them over)
        static expected<record, io::error> parse(string_view text) {
            return detail::rpt_record_parse(text);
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

        // "v=TLSRPTv1; rua=mailto:r@example.com,https://example.com/r"
        SGCL_API string to_string() const;

        friend bool operator==(const record&, const record&) noexcept = default;
    };

    // A report (RFC 8460 §4): who wrote it, the period, and for each policy
    // a sender applied to the domain the sessions that succeeded and
    // those that failed, grouped by what failed where. A plain value of
    // the JSON's fields; to_json writes it, parse reads it.
    struct report {
        // A group of failed sessions ("failure-details")
        struct failure {
            string result;                        // result-type: a result_type's name (another name kept as it came)
            optional<ip_address> sending_mta_ip;
            string receiving_mx_hostname;
            string receiving_mx_helo;
            optional<ip_address> receiving_ip;
            uint64_t failed_session_count = 0;
            string additional_information;        // a URI with more
            string failure_reason_code;           // free text

            friend bool operator==(const failure&, const failure&) noexcept = default;
        };

        // One policy and its sessions (an element of "policies")
        struct policy {
            policy_type type = policy_type::no_policy_found;
            vector<string> strings;               // policy-string: the policy's lines
            string domain;                        // policy-domain
            vector<string> mx_hosts;              // mx-host: an STS policy's patterns
            uint64_t successful = 0;              // total-successful-session-count
            uint64_t failed = 0;                  // total-failure-session-count
            vector<failure> failures;

            friend bool operator==(const policy&, const policy&) noexcept = default;
        };

        string organization;                      // organization-name
        time::datetime start;                     // date-range: start-datetime
        time::datetime end;                       // and end-datetime
        string contact;                           // contact-info
        string id;                                // report-id
        vector<policy> policies;

        // The JSON of a report: errc::malformed_tls_report when it is not
        // JSON, or an object without organization-name, date-range (two
        // RFC 3339 times), contact-info, report-id or policies, or a policy
        // without its type, domain or summary. Unknown members are passed over
        static expected<report, io::error> parse(string_view json_text) {
            return detail::rpt_report_parse(json_text);
        }

        // A body as it came: the JSON, or its gzip (application/tlsrpt+gzip,
        // what starts 1F 8B), at most 16 MB once decompressed. Every text
        // takes the view above, bytes this span
        SGCL_API static expected<report, io::error> parse(span<const byte> body);

        // The report a message carries (§5.3): its part of type
        // application/tlsrpt+gzip or application/tlsrpt+json, anywhere in
        // its tree; errc::malformed_tls_report for a message without one
        SGCL_API static expected<report, io::error> from_email(const encoding::email& m);

        // The JSON with the members in the order of RFC 8460 §4.4, on one
        // line; the members of a failure that are empty left out
        SGCL_API string to_json() const;

        // to_json gzipped: the body of application/tlsrpt+gzip
        vector<byte> to_gzip() const {
            return compress::gzip::compress(to_json());
        }

        // The policies' domain; "" when there is none or they name more than one
        SGCL_API string domain() const;

        // The report as mail (§5.3): From and To as given, the Subject
        // "Report Domain: <domain> Submitter: <organization> Report-ID:
        // <<id>>", the fields TLS-Report-Domain and TLS-Report-Submitter, a
        // body multipart/report; report-type="tlsrpt" of a line of text and
        // the gzip as "<sender>!<domain>!<start>!<end>!<id>.json.gz" (sender
        // the domain of from, the times in seconds since the epoch). It must
        // be DKIM-signed by the sender's domain (smtp::options::dkim)
        SGCL_API encoding::email to_email(string_view from, string_view to) const;

        friend bool operator==(const report&, const report&) noexcept = default;
    };

    // One TLS session a sender made, or tried, with an exchanger of a
    // domain, as a recorder counts it
    struct session {
        string domain;                            // the policy domain: the recipients'
        policy_type type = policy_type::no_policy_found;
        vector<string> policy_strings;            // the policy's lines (an STS policy's file, line by line)
        vector<string> mx_hosts;                  // an STS policy's patterns
        optional<result_type> failure;            // none: TLS was made as the policy asks
        string receiving_mx_hostname;
        string receiving_mx_helo;                 // the name the exchanger's greeting gave
        optional<ip_address> sending_mta_ip;
        optional<ip_address> receiving_ip;
        string failure_reason_code;
        string additional_information;

        // A session under an MTA-STS policy: its domain, type sts, its
        // file's lines and its patterns
        SGCL_API static session of(const mta_sts::policy& p);
    };

    class recorder;

    namespace detail {
        using namespace sgcl::net::detail;

        inline io::error rpt_bad(const char* op, const char* why) noexcept {
            return net_error(net::errc::malformed_tls_report, op, string(why));
        }

        // §3: tlsrpt-version 1*(field-delim tlsrpt-field) [field-delim]
        SGCL_API expected<record, io::error> rpt_record_parse(std::string_view s);

        SGCL_API bool rpt_strings(const encoding::json& a, vector<string>& out);

        SGCL_API bool rpt_policy_type(std::string_view v, policy_type& out) noexcept;

        SGCL_API optional<ip_address> rpt_ip(const encoding::json& v);

        SGCL_API expected<report, io::error> rpt_report_parse(std::string_view text);

        // RFC 3339 in UTC, "2016-04-01T00:00:00Z"
        inline string rpt_time(const time::datetime& t) {
            return time::datetime::from_unix(t.unix_seconds(), time::zone::utc()).to_string();
        }

        SGCL_API encoding::json rpt_policy_json(const report::policy& p);

        // The first part of the tree, depth first, of type
        // application/tlsrpt+gzip or +json; a multipart (an empty one too)
        // is not one. By a loop over the parts (mail_leaves), not a call a
        // level: a message's parts nest as deep as its sender likes
        // (DESIGN 545)
        SGCL_API optional<encoding::email::part> rpt_find_part(const encoding::email::part& p);
    }







    namespace detail {
        // What a recorder holds: the policies counted since the period began
        struct RecorderState;   // src/net/tls_rpt/report_state.h (the library's alone)

        struct RecorderAccess;
    }

    // What a sender counts of its TLS sessions between two reports: the
    // sessions by policy, the failures by what failed where. A handle of
    // one word; its copies are the same recorder, safe from many threads.
    // smtp::deliver records every session with an exchanger into the
    // recorder of its options (smtp::options::tls_report).
    class recorder {
    public:
        struct options {
            // The entries a period keeps: its policies and the failures under
            // them together. The keys come from the mail sent (the recipients'
            // domains, their policies, the exchangers' names): past either
            // bound a session of a policy not kept yet, or a failure not kept
            // yet, is dropped and counted by dropped(); the counts of the
            // entries kept go on. The default, 32768, is the power of two
            // under a budget of 16 MiB at about 370 bytes an entry of short
            // names (measured: about 12 MiB at the bound). Zero: no bound of
            // entries.
            size_t max_entries = 32768;
            // The bytes the kept entries make the recorder hold, counted once
            // when an entry is kept: each string the managed block its size
            // class gives it (an STS policy's lines, its mx patterns, the
            // domain, a failure's names and texts), each list of strings the
            // block of its buffer, each entry its record and its index slot.
            // An entry that would pass the bound is dropped as one past
            // max_entries. The managed memory the kept entries hold is the
            // count for entries of long policies, up to 1.15 times it for
            // small ones (the records' and the index's buffers grow by
            // doubling); the process's resident memory, filled to the bound,
            // grows by about 2 to 2.5 times it (the heap keeps the pages
            // the sessions passed in used until it gives them back). Zero: no
            // bound of bytes. What neither bound catches: no share per
            // remote party, so one domain (its policy changed per delivery,
            // an exchanger's greeting name changed per failure) can take the
            // whole budget and leave the other domains of the period
            // unreported; lifting that takes a share per policy domain (and
            // per exchanger) of the two bounds.
            size_t max_bytes = size_t(16) << 20;
        };

        // An empty recorder; its period starts now
        SGCL_API recorder();

        SGCL_API explicit recorder(const options& o);

        // One session counted: under its policy (domain, type, the policy's
        // lines and patterns), a success, or a failure under its details.
        // The domain is compared without case and without its trailing
        // dots ("Example.COM." is "example.com"). Past max_entries or
        // max_bytes a new policy's session, or a new failure's details (its
        // policy's failed count still counted), is dropped and counted by
        // dropped()
        SGCL_API void add(const session& s) const;

        // The sessions of this period dropped past max_entries or max_bytes
        // (a report of the period lacks their policies, or their failures'
        // details)
        SGCL_API uint64_t dropped() const noexcept;

        // A report per policy domain of what was counted since the period
        // began (or the last take), from the period's start to now; the
        // counts emptied and a new period begun. Each report's id is
        // "<start>.<16 hex digits>@<organization>"
        SGCL_API vector<report> take(const string& organization, const string& contact) const;

        // The sessions counted in this period
        SGCL_API size_t size() const noexcept;

        // The counts dropped (the entries and their bytes with them); the
        // period goes on
        SGCL_API void clear() const noexcept;

        friend bool operator==(const recorder& a, const recorder& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT recorder(sgcl::detail::FromWord, const tracked_ptr<detail::RecorderState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::RecorderState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::RecorderState>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<detail::RecorderState> _s;
    };

    namespace detail {
        SGCL_API async::task<expected<record, io::error>> rpt_lookup(string domain, net::dns::options o);

        inline constexpr size_t MaxReportBytes = size_t(16) << 20;

        SGCL_API async::task<> rpt_receive(function<void(const report&)> on_report, net::http::request req, net::http::response_writer w);
    }

    // The record of a domain at "_smtp._tls.<domain>": net::errc::no_data
    // when it has none or more than one, malformed_tls_report for one that
    // does not parse, invalid_address for no domain, DNS's errors
    // `lookup(...)` on this thread, `co_await async_lookup(...)` in a task
    SGCL_API expected<record, io::error> lookup(const string& domain, const net::dns::options& o = {});

    SGCL_API async::task<expected<record, io::error>> async_lookup(string domain, net::dns::options o = {}) noexcept;

    // The receiving side over HTTPS (§5.4): a handler of a rua's https URI
    // that takes a POST of application/tlsrpt+gzip or application/tlsrpt+json,
    // calls on_report with the report and answers 201; 405 for another
    // method, 415 for another type, 400 for a body that is no report, 413
    // past 16 MB
    SGCL_API net::http::handler receive(function<void(const report&)> on_report);
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::tls_rpt::record) == 24);
    static_assert(alignof(sgcl::net::tls_rpt::record) == 8);
    static_assert(sizeof(sgcl::net::tls_rpt::report) == 80);
    static_assert(alignof(sgcl::net::tls_rpt::report) == 8);
    static_assert(sizeof(sgcl::net::tls_rpt::report::failure) == 128);
    static_assert(alignof(sgcl::net::tls_rpt::report::failure) == 8);
    static_assert(sizeof(sgcl::net::tls_rpt::report::policy) == 104);
    static_assert(alignof(sgcl::net::tls_rpt::report::policy) == 8);
    static_assert(sizeof(sgcl::net::tls_rpt::session) == 176);
    static_assert(alignof(sgcl::net::tls_rpt::session) == 8);
    static_assert(sizeof(sgcl::net::tls_rpt::recorder) == 8);
    static_assert(alignof(sgcl::net::tls_rpt::recorder) == 8);
}
#endif
// ABI layout end
