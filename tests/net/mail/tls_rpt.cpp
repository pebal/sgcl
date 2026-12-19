//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::tls_rpt: RFC 8460's record (§3) both ways, the report of §4.4's
// example read and written back, gzipped, as mail (§5.3: the subject, the
// fields, the attachment's name and type) and back; Python's json and gzip
// read what we write; the recorder's grouping, periods and threads; the
// record looked up on the loopback's DNS; a report sent to an https: and a
// mailto: destination (the mail DKIM-signed, refused without a signer),
// an https: one's redirect not followed (the audit's net-dns 14); the
// receiving handler's answers; a domain under .local not asked of the link
// (net-dns 9).
#include <tests/net/mail/common.h>
#include <tests/net/smtp_common.h>
#include <tests/common/small_stack.h>
#include <sgcl/net/http.h>
#include <tests/common/text_bytes.h>
#include <tests/common/memory_meter.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <ctime>
#include <thread>
#include <vector>

using namespace mail_test;
using namespace std::chrono_literals;
namespace tls_rpt = sgcl::net::tls_rpt;
namespace mta_sts = sgcl::net::mta_sts;
namespace http = sgcl::net::http;

namespace {
    // RFC 8460 §4.4's example
    const char* rfc_report = R"({
     "organization-name": "Company-X",
     "date-range": {
       "start-datetime": "2016-04-01T00:00:00Z",
       "end-datetime": "2016-04-01T23:59:59Z"
     },
     "contact-info": "sts-reporting@company-x.example",
     "report-id": "5065427c-23d3-47ca-b6e0-946ea0e8c4be",
     "policies": [{
       "policy": {
         "policy-type": "sts",
         "policy-string": ["version: STSv1","mode: testing",
               "mx: *.mail.company-y.example","max_age: 86400"],
         "policy-domain": "company-y.example",
         "mx-host": ["*.mail.company-y.example"]
       },
       "summary": {
         "total-successful-session-count": 5326,
         "total-failure-session-count": 303
       },
       "failure-details": [{
         "result-type": "certificate-expired",
         "sending-mta-ip": "2001:db8:abcd:0012::1",
         "receiving-mx-hostname": "mx1.mail.company-y.example",
         "failed-session-count": 100
       }, {
         "result-type": "starttls-not-supported",
         "sending-mta-ip": "2001:db8:abcd:0013::1",
         "receiving-mx-hostname": "mx2.mail.company-y.example",
         "receiving-ip": "203.0.113.56",
         "failed-session-count": 200,
         "additional-information": "https://reports.company-x.example/report_info?id=5065427c-23d3#StarttlsNotSupported"
       }, {
         "result-type": "validation-failure",
         "sending-mta-ip": "198.51.100.62",
         "receiving-ip": "203.0.113.58",
         "receiving-mx-hostname": "mx-backup.mail.company-y.example",
         "failed-session-count": 3,
         "failure-reason-code": "X509_V_ERR_PROXY_PATH_LENGTH_EXCEEDED"
       }]
     }]
   })";

    tls_rpt::report rfc() {
        auto r = tls_rpt::report::parse(rfc_report);
        EXPECT_TRUE(r) << (r ? "" : str(r.error().message()));
        return r ? *r : tls_rpt::report();
    }
}

TEST(MailTlsRpt, RecordParse) {
    auto r = tls_rpt::record::parse("v=TLSRPTv1; rua=mailto:reports@example.com,https://reporting.example.com/v1/tlsrpt");
    ASSERT_TRUE(r) << str(r.error().message());
    ASSERT_EQ(r->rua.size(), 2u);
    EXPECT_EQ(str(r->rua[1]), "https://reporting.example.com/v1/tlsrpt");
    EXPECT_EQ(str(r->to_string()), "v=TLSRPTv1; rua=mailto:reports@example.com,https://reporting.example.com/v1/tlsrpt");
    EXPECT_EQ(tls_rpt::record::parse(r->to_string()).value(), *r);
    EXPECT_EQ(tls_rpt::record::parse("v=TLSRPTv1;rua=mailto:a@b.example ; ext=1;").value().rua.size(), 1u);
    EXPECT_EQ(tls_rpt::record::parse("v=TLSRPTv1; rua=mailto:a@b.example , ftp://x").value().rua.size(), 2u);
    for (const char* bad : {"", "v=TLSRPTv2; rua=mailto:a@b", "rua=mailto:a@b; v=TLSRPTv1", "v=TLSRPTv1", "v=TLSRPTv1;", "v=TLSRPTv1; rua=",
                            "v=TLSRPTv1; rua=mailto:a@b,", "v=TLSRPTv1; rua=nocolon", "v=TLSRPTv1; rua=mailto:a@b; x", "v=TLSRPTv1 rua=mailto:a@b",
                            "v=TLSRPTv1; rua=mailto:a@b; b@d=1"}) {
        auto e = tls_rpt::record::parse(bad);
        ASSERT_FALSE(e) << bad;
        EXPECT_EQ(e.error().code(), net::errc::malformed_tls_report) << bad;
    }
    EXPECT_THROW(tls_rpt::record("nope"), sgcl::bad_expected_access<io::error>);
}

TEST(MailTlsRpt, RfcReportReadAndWritten) {
    auto r = rfc();
    EXPECT_EQ(str(r.organization), "Company-X");
    EXPECT_EQ(r.start.unix_seconds(), 1459468800);
    EXPECT_EQ(r.end.unix_seconds(), 1459555199);
    EXPECT_EQ(str(r.id), "5065427c-23d3-47ca-b6e0-946ea0e8c4be");
    ASSERT_EQ(r.policies.size(), 1u);
    auto& p = r.policies[0];
    EXPECT_EQ(p.type, tls_rpt::policy_type::sts);
    EXPECT_EQ(p.strings.size(), 4u);
    EXPECT_EQ(p.successful, 5326u);
    EXPECT_EQ(p.failed, 303u);
    ASSERT_EQ(p.failures.size(), 3u);
    EXPECT_EQ(str(p.failures[0].result), "certificate-expired");
    EXPECT_EQ(str(p.failures[0].sending_mta_ip->to_string()), "2001:db8:abcd:12::1");
    EXPECT_FALSE(p.failures[0].receiving_ip);
    EXPECT_EQ(str(p.failures[2].failure_reason_code), "X509_V_ERR_PROXY_PATH_LENGTH_EXCEEDED");
    EXPECT_EQ(str(r.domain()), "company-y.example");
    // written back and read again: the same report
    auto again = tls_rpt::report::parse(r.to_json());
    ASSERT_TRUE(again);
    EXPECT_EQ(*again, r);
    // gzipped: the body of application/tlsrpt+gzip
    auto gz = r.to_gzip();
    ASSERT_GE(gz.size(), 2u);
    EXPECT_EQ(uint8_t(gz[0]), 0x1F);
    EXPECT_EQ(uint8_t(gz[1]), 0x8B);
    EXPECT_EQ(tls_rpt::report::parse(slice<const byte>(gz)).value(), r);
    std::string json = str(r.to_json());
    EXPECT_EQ(tls_rpt::report::parse(kept_bytes(span<const byte>(reinterpret_cast<const byte*>(json.data()), json.size()))).value(), r);
}

TEST(MailTlsRpt, MalformedReports) {
    for (const char* bad : {"", "[]", "{}", "not json", R"({"organization-name":"x","date-range":{"start-datetime":"2016-04-01T00:00:00Z","end-datetime":"x"},"contact-info":"c","report-id":"i","policies":[]})",
                            R"({"organization-name":"x","date-range":{"start-datetime":"2016-04-01T00:00:00Z","end-datetime":"2016-04-02T00:00:00Z"},"contact-info":"c","report-id":"i"})",
                            R"({"organization-name":"x","date-range":{"start-datetime":"2016-04-01T00:00:00Z","end-datetime":"2016-04-02T00:00:00Z"},"contact-info":"c","report-id":"i","policies":[{"policy":{"policy-type":"bogus","policy-domain":"d"},"summary":{"total-successful-session-count":1,"total-failure-session-count":0}}]})",
                            R"({"organization-name":"x","date-range":{"start-datetime":"2016-04-01T00:00:00Z","end-datetime":"2016-04-02T00:00:00Z"},"contact-info":"c","report-id":"i","policies":[{"policy":{"policy-type":"sts","policy-domain":"d"}}]})",
                            R"({"organization-name":"x","date-range":{"start-datetime":"2016-04-01T00:00:00Z","end-datetime":"2016-04-02T00:00:00Z"},"contact-info":"c","report-id":"i","policies":[{"policy":{"policy-type":"sts","policy-domain":"d","policy-string":[1]},"summary":{"total-successful-session-count":1,"total-failure-session-count":0}}]})",
                            R"({"organization-name":"x","date-range":{"start-datetime":"2016-04-01T00:00:00Z","end-datetime":"2016-04-02T00:00:00Z"},"contact-info":"c","report-id":"i","policies":[{"policy":{"policy-type":"sts","policy-domain":"d"},"summary":{"total-successful-session-count":1,"total-failure-session-count":0},"failure-details":[{"result-type":"x"}]}]})"}) {
        auto e = tls_rpt::report::parse(bad);
        ASSERT_FALSE(e) << bad;
        EXPECT_EQ(e.error().code(), net::errc::malformed_tls_report) << bad;
    }
    // a gzip that does not decompress
    std::vector<unsigned char> broken = {0x1F, 0x8B, 0x08, 0x00, 0x01, 0x02};
    EXPECT_FALSE(tls_rpt::report::parse(kept_bytes(span<const byte>(reinterpret_cast<const byte*>(broken.data()), broken.size()))));
    // a result type of a later registry kept as it came
    std::string later = std::string(rfc_report);
    later.replace(later.find("certificate-expired"), 19, "dane-is-new-thing");
    EXPECT_EQ(str(tls_rpt::report::parse(sgcl::string(later)).value().policies[0].failures[0].result), "dane-is-new-thing");
}

TEST(MailTlsRpt, MailFormBothWays) {
    auto r = rfc();
    auto m = r.to_email("tlsrpt@company-x.example", "reports@company-y.example");
    EXPECT_EQ(str(m.subject()), "Report Domain: company-y.example Submitter: Company-X Report-ID: <5065427c-23d3-47ca-b6e0-946ea0e8c4be>");
    EXPECT_EQ(str(m.header("TLS-Report-Domain")), "company-y.example");
    EXPECT_EQ(str(m.header("TLS-Report-Submitter")), "Company-X");
    EXPECT_EQ(str(m.body().content_type()), "multipart/report");
    EXPECT_EQ(str(m.body().param("report-type")), "tlsrpt");
    auto files = m.attachments();
    ASSERT_EQ(files.size(), 1u);
    EXPECT_EQ(str(files[0].content_type()), "application/tlsrpt+gzip");
    EXPECT_EQ(str(files[0].filename()), "company-x.example!company-y.example!1459468800!1459555199!5065427c-23d3-47ca-b6e0-946ea0e8c4be.json.gz");
    // written, read back as a message, the report taken out
    auto text = m.to_string();
    auto parsed = encoding::email::parse(text);
    ASSERT_TRUE(parsed);
    auto back = tls_rpt::report::from_email(*parsed);
    ASSERT_TRUE(back) << str(back.error().message());
    EXPECT_EQ(*back, r);
    // a message without a report
    encoding::email plain("a@b.example", {"c@d.example"}, "x", "y");
    EXPECT_EQ(tls_rpt::report::from_email(plain).error().code(), net::errc::malformed_tls_report);
}

// What we write, Python's json and gzip read: the members RFC 8460 names
// The report found in a message whose parts nest 10 000 multiparts deep,
// by a loop over the parts (DESIGN 545) on a thread of 128 KB, where the
// recursion of a level a multipart ended the process: depth first, the
// first part of a report's type (a multipart/report's own type is not one,
// an empty multipart is no leaf of one), a text beside each level passed by
TEST(MailTlsRpt, AReportInVeryDeepPartsOnASmallStack) {
    constexpr int N = 10000;
    encoding::email::part deep("multipart/mixed");
    deep.add(encoding::email::part("multipart/report"));   // empty: nothing in it
    deep.add(encoding::email::part("application/tlsrpt+json", sgcl::string(rfc_report)));
    for (int k = 0; k < N; ++k) {
        encoding::email::part level("multipart/mixed");
        level.add(encoding::email::part("text/plain; charset=utf-8", "level"));
        level.add(deep);
        deep = level;
    }
    // a second report after the deep one: not the first depth first
    deep.add(encoding::email::part("application/tlsrpt+json", "{}"));
    encoding::email m("a@b.example", {"c@d.example"}, "deep", "");
    m.set_body(deep);
    // read and compared on the thread: a handle lives on its own thread's stack
    bool found = false, same = false;
    small_stack::on_stack([&] {
        auto r = tls_rpt::report::from_email(m);
        found = bool(r);
        same = r && *r == rfc();
    }, 128 * 1024);
    EXPECT_TRUE(found);
    EXPECT_TRUE(same);
    // a body of one part, the report itself
    encoding::email single("a@b.example", {"c@d.example"}, "one", "");
    single.set_body(encoding::email::part("application/tlsrpt+json", sgcl::string(rfc_report)));
    EXPECT_EQ(tls_rpt::report::from_email(single).value(), rfc());
}

TEST(MailTlsRpt, PythonReadsOurGzip) {
    if (!have("python3")) {
        GTEST_SKIP() << "no python3";
    }
    auto dir = temp_dir("tlsrpt");
    auto gz = rfc().to_gzip();
    write_file(dir / "r.json.gz", std::string(reinterpret_cast<const char*>(gz.data()), gz.size()));
    std::string py = "import gzip,json,sys;r=json.loads(gzip.open(sys.argv[1]).read());p=r['policies'][0];"
                     "print(r['organization-name'],r['date-range']['start-datetime'],p['policy']['policy-domain'],"
                     "p['summary']['total-failure-session-count'],len(p['failure-details']),p['failure-details'][1]['receiving-ip'])";
    std::string out = run_command("python3 -I -c \"" + py + "\" " + (dir / "r.json.gz").string() + " 2>&1");
    EXPECT_EQ(out, "Company-X 2016-04-01T00:00:00Z company-y.example 303 3 203.0.113.56\n");
    std::filesystem::remove_all(dir);
}

TEST(MailTlsRpt, RecorderGroupsSessions) {
    tls_rpt::recorder rec;
    EXPECT_EQ(rec.size(), 0u);
    EXPECT_TRUE(rec.take("Sender", "c@s.example").empty());
    mta_sts::policy p("version: STSv1\nmode: testing\nmx: *.mail.example.test\nmax_age: 86400\n");
    p.domain = "example.test";
    auto s = tls_rpt::session::of(p);
    EXPECT_EQ(s.type, tls_rpt::policy_type::sts);
    ASSERT_EQ(s.policy_strings.size(), 4u);
    EXPECT_EQ(str(s.policy_strings[2]), "mx: *.mail.example.test");
    rec.add(s);
    rec.add(s);
    s.failure = tls_rpt::result_type::certificate_expired;
    s.receiving_mx_hostname = "mx1.mail.example.test";
    rec.add(s);
    rec.add(s);
    s.receiving_mx_hostname = "mx2.mail.example.test";
    rec.add(s);
    tls_rpt::session other;
    other.domain = "Other.Test";
    rec.add(other);
    EXPECT_EQ(rec.size(), 6u);
    auto reports = rec.take("Sender", "c@s.example");
    ASSERT_EQ(reports.size(), 2u);
    auto& a = reports[0];
    EXPECT_EQ(str(a.domain()), "example.test");
    EXPECT_EQ(str(a.organization), "Sender");
    EXPECT_NE(str(a.id).find("@Sender"), std::string::npos);
    ASSERT_EQ(a.policies.size(), 1u);
    EXPECT_EQ(a.policies[0].successful, 2u);
    EXPECT_EQ(a.policies[0].failed, 3u);
    ASSERT_EQ(a.policies[0].failures.size(), 2u);
    EXPECT_EQ(a.policies[0].failures[0].failed_session_count, 2u);
    EXPECT_EQ(str(reports[1].domain()), "other.test");
    EXPECT_EQ(reports[1].policies[0].type, tls_rpt::policy_type::no_policy_found);
    EXPECT_NE(str(reports[0].id), str(reports[1].id));
    // taken: a new period, empty
    EXPECT_EQ(rec.size(), 0u);
    EXPECT_TRUE(rec.take("Sender", "c").empty());
    rec.add(other);
    rec.clear();
    EXPECT_TRUE(rec.take("Sender", "c").empty());
    // copies share
    tls_rpt::recorder same = rec;
    same.add(other);
    EXPECT_EQ(rec.size(), 1u);
    EXPECT_TRUE(same == rec);
    EXPECT_FALSE(same == tls_rpt::recorder());
}

TEST(MailTlsRpt, RecorderFromManyThreads) {
    tls_rpt::recorder rec;
    tls_rpt::recorder* shared = &rec;   // the handle stays on this stack: the threads reach it by its address
    std::vector<std::thread> ts;
    for (int t = 0; t < 8; ++t) {
        ts.emplace_back([shared, t] {
            const tls_rpt::recorder& rec = *shared;
            for (int i = 0; i < 1000; ++i) {
                tls_rpt::session s;
                s.domain = (t % 2) ? "a.test" : "b.test";
                if (i % 10 == 0) {
                    s.failure = tls_rpt::result_type::starttls_not_supported;
                }
                rec.add(s);
            }
        });
    }
    for (auto& t : ts) {
        t.join();
    }
    EXPECT_EQ(rec.size(), 8000u);
    uint64_t ok = 0, failed = 0;
    for (auto& r : rec.take("S", "c")) {
        for (auto& p : r.policies) {
            ok += p.successful;
            failed += p.failed;
        }
    }
    EXPECT_EQ(ok, 7200u);
    EXPECT_EQ(failed, 800u);
}

namespace {
    // the CPU time this thread spent, in nanoseconds: the work of a loop,
    // whatever else the machine runs (RULES §7, "Under load")
    uint64_t thread_cpu_ns() {
        timespec t{};
        clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
        return uint64_t(t.tv_sec) * 1000000000u + uint64_t(t.tv_nsec);
    }

    // n sessions of n different policy domains, or n failures of n
    // different exchangers under one policy
    sgcl::vector<tls_rpt::session> distinct_sessions(size_t n, bool failures) {
        sgcl::vector<tls_rpt::session> v;
        v.reserve(n);
        for (size_t i = 0; i < n; ++i) {
            tls_rpt::session s;
            if (failures) {
                s.domain = "one.test";
                s.failure = tls_rpt::result_type::validation_failure;
                s.receiving_mx_hostname = sgcl::string("mx" + std::to_string(i) + ".one.test");
            } else {
                s.domain = sgcl::string("d" + std::to_string(i) + ".test");
            }
            v.push_back(std::move(s));
        }
        return v;
    }

    // the least CPU time of three recorders filled with these sessions
    uint64_t fill_cpu_ns(const sgcl::vector<tls_rpt::session>& v) {
        uint64_t best = UINT64_MAX;
        for (int r = 0; r < 3; ++r) {
            tls_rpt::recorder rec;
            const uint64_t t0 = thread_cpu_ns();
            for (const auto& s : v) {
                rec.add(s);
            }
            best = std::min(best, thread_cpu_ns() - t0);
            EXPECT_EQ(rec.dropped(), 0u);
        }
        return best;
    }

    uint64_t policies_taken(const tls_rpt::recorder& rec) {
        uint64_t n = 0;
        for (auto& r : rec.take("S", "c")) {
            n += r.policies.size();
        }
        return n;
    }
}

// The module review's D6: add() found a session's policy, and a failure's
// group, by scanning every one kept, so a period of n distinct domains
// (or n distinct failures) cost O(n^2). Through the index one add costs
// a hash and one chain: 4n sessions cost about 4 times n's, where the scan
// costs 16 times. The work is the thread's CPU time, a ratio of two sizes
// in one run (RULES §7); the bound 8 lies between the index's 4 (its maps'
// growth adds a little) and the scan's 16.
TEST(MailTlsRpt, RecorderAddCostsTheSameAtAnySize) {
    for (bool failures : {false, true}) {
        const auto small = distinct_sessions(2000, failures);
        const auto large = distinct_sessions(8000, failures);
        fill_cpu_ns(small);   // warmed up: the first run of a process reads high
        const double ratio = double(fill_cpu_ns(large)) / double(std::max<uint64_t>(fill_cpu_ns(small), 1));
        EXPECT_LT(ratio, 8.0) << (failures ? "failures" : "policies") << " at 2000 and 8000 sessions";
    }
}

// The bound of a period's entries (the coordinator's answer to D6): at
// max_entries every session still counts where its entry is kept; a new
// policy, or a new failure, past it is dropped and counted; take() and
// clear() start the count again
TEST(MailTlsRpt, RecorderKeepsAtMostMaxEntries) {
    tls_rpt::recorder rec(tls_rpt::recorder::options{.max_entries = 3});
    EXPECT_EQ(rec.dropped(), 0u);
    tls_rpt::session a;
    a.domain = "a.test";
    tls_rpt::session b;
    b.domain = "b.test";
    tls_rpt::session fa = a;
    fa.failure = tls_rpt::result_type::starttls_not_supported;
    tls_rpt::session fa2 = fa;
    fa2.receiving_mx_hostname = "mx2.a.test";
    rec.add(a);
    rec.add(b);
    rec.add(fa);                  // the third entry: at the bound, kept
    EXPECT_EQ(rec.dropped(), 0u);
    tls_rpt::session c;
    c.domain = "c.test";
    rec.add(c);                   // one past: a new policy, dropped
    EXPECT_EQ(rec.dropped(), 1u);
    rec.add(fa2);                 // a new failure under a kept policy: its details dropped, the policy's failed count kept
    EXPECT_EQ(rec.dropped(), 2u);
    rec.add(a);                   // kept entries count on
    rec.add(fa);
    rec.add(b);
    EXPECT_EQ(rec.dropped(), 2u);
    EXPECT_EQ(rec.size(), 8u);    // every session added, the dropped ones too
    auto reports = rec.take("S", "c");
    EXPECT_EQ(rec.dropped(), 0u);   // a new period
    ASSERT_EQ(reports.size(), 2u);
    EXPECT_EQ(str(reports[0].domain()), "a.test");
    ASSERT_EQ(reports[0].policies.size(), 1u);
    EXPECT_EQ(reports[0].policies[0].successful, 2u);
    EXPECT_EQ(reports[0].policies[0].failed, 3u);
    ASSERT_EQ(reports[0].policies[0].failures.size(), 1u);
    EXPECT_EQ(reports[0].policies[0].failures[0].failed_session_count, 2u);
    EXPECT_EQ(str(reports[1].domain()), "b.test");
    EXPECT_EQ(reports[1].policies[0].successful, 2u);
    // the new period keeps three entries again
    rec.add(c);
    rec.add(b);
    rec.add(a);
    rec.add(fa);
    EXPECT_EQ(rec.dropped(), 1u);
    rec.clear();
    EXPECT_EQ(rec.dropped(), 0u);
    rec.add(fa);
    EXPECT_EQ(rec.dropped(), 0u);
    // zero is no bound of entries, as the module's other limits read it
    // (the review's O1): every session kept
    tls_rpt::recorder unbounded(tls_rpt::recorder::options{.max_entries = 0});
    unbounded.add(a);
    unbounded.add(fa);
    unbounded.add(fa2);
    unbounded.add(b);
    unbounded.add(c);
    EXPECT_EQ(unbounded.dropped(), 0u);
    EXPECT_EQ(unbounded.size(), 5u);
    EXPECT_EQ(policies_taken(unbounded), 3u);
    // a copy shares the count
    tls_rpt::recorder one(tls_rpt::recorder::options{.max_entries = 1});
    one.add(a);
    tls_rpt::recorder same = one;
    same.add(b);
    EXPECT_EQ(one.dropped(), 1u);
    // the defaults are the documented ones
    EXPECT_EQ(tls_rpt::recorder::options().max_entries, size_t(32768));
    EXPECT_EQ(tls_rpt::recorder::options().max_bytes, size_t(16) << 20);
}

namespace {
    // A session of one domain under an STS policy of about 64 KB that
    // differs per session (k): 1000 "mx: " lines of a 60-byte pattern, the
    // patterns too, each a string of its own as session::of makes them (a
    // domain that changes its policy per delivery: the review's R1)
    tls_rpt::session big_policy_session(size_t k) {
        tls_rpt::session s;
        s.domain = "one.test";
        s.type = tls_rpt::policy_type::sts;
        s.policy_strings.push_back(sgcl::string("version: STSv1"));
        s.policy_strings.push_back(sgcl::string("mode: enforce"));
        for (size_t i = 0; i < 1000; ++i) {
            std::string host = "h" + std::to_string(i) + "-" + std::to_string(k) + ".";
            host.resize(60, 'x');
            s.policy_strings.push_back(sgcl::string("mx: " + host));
            s.mx_hosts.push_back(sgcl::string(host));
        }
        s.policy_strings.push_back(sgcl::string("max_age: 86400"));
        return s;
    }

    // The bytes one entry of `s` counts: the least max_bytes that keeps it
    // (found by halving: the recorder tells kept from dropped by dropped())
    size_t entry_cost(const tls_rpt::session& s) {
        size_t lo = 1, hi = size_t(1) << 24;
        while (lo < hi) {
            const size_t mid = lo + (hi - lo) / 2;
            tls_rpt::recorder r(tls_rpt::recorder::options{.max_bytes = mid});
            r.add(s);
            if (r.dropped() == 0) {
                hi = mid;
            } else {
                lo = mid + 1;
            }
        }
        return lo;
    }
}

// The bound of a period's bytes (the review's R1): entries of one domain
// whose policy changes per session are kept until the next would pass
// max_bytes, then dropped and counted as past max_entries; the bound
// reached exactly keeps the entry, one byte less drops it; take() and
// clear() start the count again; zero on both bounds keeps everything
TEST(MailTlsRpt, RecorderKeepsAtMostMaxBytes) {
    // sessions 100..999: equal lengths, so equal costs
    const size_t cost = entry_cost(big_policy_session(100));
    ASSERT_EQ(entry_cost(big_policy_session(101)), cost);
    size_t text = 0;
    for (const auto& l : big_policy_session(100).policy_strings) {
        text += l.size();
    }
    EXPECT_GT(cost, text);   // the lines' text and more: their blocks, the patterns, the record
    EXPECT_LT(cost, 4 * text);
    {
        tls_rpt::recorder r(tls_rpt::recorder::options{.max_bytes = 3 * cost});
        r.add(big_policy_session(100));
        r.add(big_policy_session(101));
        r.add(big_policy_session(102));   // the bound reached exactly: kept
        EXPECT_EQ(r.dropped(), 0u);
        r.add(big_policy_session(103));   // one entry past it: dropped
        EXPECT_EQ(r.dropped(), 1u);
        r.add(big_policy_session(101));   // a kept entry counts on
        EXPECT_EQ(r.dropped(), 1u);
        EXPECT_EQ(r.size(), 5u);
        EXPECT_EQ(policies_taken(r), 3u);   // take(): a new period, the bytes counted from zero
        EXPECT_EQ(r.dropped(), 0u);
        r.add(big_policy_session(104));
        r.add(big_policy_session(105));
        r.add(big_policy_session(106));
        EXPECT_EQ(r.dropped(), 0u);
        r.add(big_policy_session(107));
        EXPECT_EQ(r.dropped(), 1u);
        r.clear();   // the bytes dropped with the counts
        r.add(big_policy_session(107));
        EXPECT_EQ(r.dropped(), 0u);
    }
    {
        tls_rpt::recorder r(tls_rpt::recorder::options{.max_bytes = 3 * cost - 1});   // one byte short of the third
        r.add(big_policy_session(100));
        r.add(big_policy_session(101));
        r.add(big_policy_session(102));
        EXPECT_EQ(r.dropped(), 1u);
        EXPECT_EQ(policies_taken(r), 2u);
    }
    {
        // the byte bound drops a failure's details as the entry bound does:
        // its policy's failed count still holds the session
        tls_rpt::session p;
        p.domain = "two.test";
        const size_t policy_cost = entry_cost(p);
        tls_rpt::session f = p;
        f.failure = tls_rpt::result_type::validation_failure;
        f.receiving_mx_hostname = "mx.two.test";
        tls_rpt::recorder r(tls_rpt::recorder::options{.max_bytes = policy_cost});
        r.add(p);
        r.add(f);
        EXPECT_EQ(r.dropped(), 1u);
        auto reports = r.take("S", "c");
        ASSERT_EQ(reports.size(), 1u);
        ASSERT_EQ(reports[0].policies.size(), 1u);
        EXPECT_EQ(reports[0].policies[0].failed, 1u);
        EXPECT_TRUE(reports[0].policies[0].failures.empty());
    }
    {
        // zero on both: no bound
        tls_rpt::recorder r(tls_rpt::recorder::options{.max_entries = 0, .max_bytes = 0});
        for (size_t k = 100; k < 140; ++k) {
            r.add(big_policy_session(k));
        }
        EXPECT_EQ(r.dropped(), 0u);
        EXPECT_EQ(policies_taken(r), 40u);
    }
}

// The domain is the entry's as kept: lowered, its trailing dots off (the
// review's R4: the key kept the dot the entry's domain had not, so every
// session of "example.com." made a new entry)
TEST(MailTlsRpt, RecorderDomainWithATrailingDot) {
    tls_rpt::recorder r;
    tls_rpt::session s;
    s.domain = "example.com.";
    for (int i = 0; i < 100; ++i) {
        r.add(s);
    }
    auto reports = r.take("S", "c");
    ASSERT_EQ(reports.size(), 1u);
    ASSERT_EQ(reports[0].policies.size(), 1u);
    EXPECT_EQ(str(reports[0].policies[0].domain), "example.com");
    EXPECT_EQ(reports[0].policies[0].successful, 100u);
    for (const char* d : {"Example.COM", "example.com", "example.com.", "EXAMPLE.com.."}) {
        tls_rpt::session x;
        x.domain = sgcl::string(d);
        r.add(x);
    }
    reports = r.take("S", "c");
    ASSERT_EQ(reports.size(), 1u);
    ASSERT_EQ(reports[0].policies.size(), 1u);
    EXPECT_EQ(reports[0].policies[0].successful, 4u);
}

// The default bound holds: a period of one domain more than the default
// keeps the default's policies (before the bound every one was kept, so
// the period's memory grew with every domain the mail went to)
TEST(MailTlsRpt, RecorderDefaultBoundHolds) {
    constexpr size_t Default = 32768;
    tls_rpt::recorder rec;
    for (const auto& s : distinct_sessions(Default + 1, false)) {
        rec.add(s);
    }
    EXPECT_EQ(rec.size(), Default + 1);
    EXPECT_EQ(policies_taken(rec), Default);
}

// What an entry of a period costs (Debug: the managed heap counted): a
// policy's element, its domain made a string of its own, its index's slot
// and chain link; a failure's element (its names shared with the session),
// its result's name, its index's slot and link. Printed by this code: a
// policy 351.5 B of peak and allocated, a failure 375.8 B of peak and
// 519.8 B allocated (its result's name, a string made per add, is
// garbage until the next collection). The bounds add a size class's
// step of 32 B. The default max_entries is derived from these
// (sgcl/net/tls_rpt/report.h)
TEST(MailTlsRpt, RecorderMemoryPerEntry) {
    auto gen = [](size_t n) { return distinct_sessions(n, false); };
    auto f = [](const sgcl::vector<tls_rpt::session>& v) {
        tls_rpt::recorder rec(tls_rpt::recorder::options{.max_entries = SIZE_MAX});
        for (const auto& s : v) {
            rec.add(s);
        }
        return rec;
    };
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.n = 1000, .peak_per_unit = 384, .allocated_per_unit = 384});
    auto failures = [](size_t n) { return distinct_sessions(n, true); };
    EXPECT_MEMORY_LINEAR(failures, f, memory_linearity::Options{.n = 1000, .peak_per_unit = 408, .allocated_per_unit = 552});
}

// Past the bound a period's memory stays: the sessions past 1000 entries
// cost what one add allocates and lets go (the domain lowered, the key),
// nothing that stays. Without the bound the peak grows by an entry's cost
// a session (RecorderMemoryPerEntry) and this fails
TEST(MailTlsRpt, RecorderMemoryStopsAtTheBound) {
    auto gen = [](size_t n) { return distinct_sessions(n, false); };
    auto f = [](const sgcl::vector<tls_rpt::session>& v) {
        tls_rpt::recorder rec(tls_rpt::recorder::options{.max_entries = 1000});
        for (const auto& s : v) {
            rec.add(s);
        }
        return rec;
    };
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.n = 1000, .peak_per_unit = 16, .allocated_per_unit = 256});
}

// Past the byte bound a period's memory stays (the review's R1): sessions
// of one domain whose 64 KB policy differs per session, a recorder bounded
// at 1 MiB, which holds about six of them; from 8 to 32 sessions what the
// recorder makes (its copies of the lists, the records, the index) stays
// at those six: a dropped session makes nothing managed. Without the bytes
// counted every session is a new entry (the entry bound, 32768, is far),
// about 16 KB of copied lists each beyond the strings it holds, and this
// fails. Managed memory, counted in Debug (RULES §7)
TEST(MailTlsRpt, RecorderMemoryStopsAtTheByteBound) {
    auto gen = [](size_t n) {
        sgcl::vector<tls_rpt::session> v;
        v.reserve(n);
        for (size_t k = 0; k < n; ++k) {
            v.push_back(big_policy_session(100 + k));
        }
        return v;
    };
    auto f = [](const sgcl::vector<tls_rpt::session>& v) {
        tls_rpt::recorder rec(tls_rpt::recorder::options{.max_bytes = size_t(1) << 20});
        for (const auto& s : v) {
            rec.add(s);
        }
        return rec;
    };
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.n = 8, .peak_per_unit = 1024, .allocated_per_unit = 1024, .which = memory_linearity::memory::managed});
}

TEST(MailTlsRpt, Lookup) {
    Behaviour b;
    b.zone = {txt_rr("_smtp._tls.example.test.", "v=TLSRPTv1; rua=mailto:r@example.test"), txt_rr("_smtp._tls.example.test.", "v=spf1 -all"),
              txt_rr("_smtp._tls.two.test.", "v=TLSRPTv1; rua=mailto:a@two.test"), txt_rr("_smtp._tls.two.test.", "v=TLSRPTv1; rua=mailto:b@two.test"),
              txt_rr("_smtp._tls.bad.test.", "v=TLSRPTv1;")};
    Server dns(b);
    ASSERT_TRUE(dns.ok());
    auto r = tls_rpt::lookup("example.test", dns.options());
    ASSERT_TRUE(r) << str(r.error().message());
    EXPECT_EQ(str(r->rua[0]), "mailto:r@example.test");
    EXPECT_TRUE(tls_rpt::async_lookup("EXAMPLE.test.", dns.options()).wait());
    EXPECT_EQ(tls_rpt::lookup("two.test", dns.options()).error().code(), net::errc::no_data);
    EXPECT_EQ(tls_rpt::lookup("none.test", dns.options()).error().code(), net::errc::no_data);
    EXPECT_EQ(tls_rpt::lookup("bad.test", dns.options()).error().code(), net::errc::malformed_tls_report);
    EXPECT_EQ(tls_rpt::lookup("", dns.options()).error().code(), net::errc::invalid_address);
}

TEST(MailTlsRpt, SendToHttpsAndMail) {
    // the https: destination
    sgcl::tracked_ptr<std::atomic<int>> posted = sgcl::make_tracked<std::atomic<int>>(0);
    http::test_server::options so;
    so.tls = true;
    http::test_server https(tls_rpt::receive([posted](const tls_rpt::report& r) {
        if (r.organization.as_string_view() == "Company-X") {
            ++*posted;
        }
    }), so);
    // the mailto: destination: the domain's exchanger, localhost.: both loopbacks (DESIGN 1482)
    smtp_test::Running r;
    r.start(true, false, true);
    Behaviour b;
    b.zone = {txt_rr("_smtp._tls.company-y.example.", "v=TLSRPTv1; rua=" + str(https.url()) + "/tlsrpt,mailto:reports@company-y.example"),
              rr_mx("company-y.example.", 10, "localhost.")};
    Server dns(b);
    ASSERT_TRUE(dns.ok());
    tls_rpt::send_options o;
    o.dns = dns.options();
    o.http = https.client();
    o.smtp.dns = dns.options();
    o.smtp.port = r.port;
    // a mail report without a DKIM signer: refused, the https one still sent
    auto unsigned_ = tls_rpt::send(rfc(), "tlsrpt@company-x.example", o);
    ASSERT_FALSE(unsigned_);
    EXPECT_EQ(unsigned_.error().code(), std::errc::invalid_argument);
    EXPECT_EQ(posted->load(), 1);
    EXPECT_EQ(r.taken->size(), 0u);
    o.smtp.dkim = net::dkim::signer::generate("company-x.example", "s1", net::dkim::algorithm::ed25519_sha256);
    auto sent = tls_rpt::async_send(rfc(), "tlsrpt@company-x.example", o).wait();
    ASSERT_TRUE(sent) << str(sent.error().message());
    EXPECT_EQ(posted->load(), 2);
    ASSERT_EQ(r.taken->size(), 1u);
    std::string mail = r.taken->text(0);
    EXPECT_NE(mail.find("DKIM-Signature:"), std::string::npos);
    EXPECT_NE(mail.find("TLS-Report-Domain: company-y.example"), std::string::npos);
    auto back = tls_rpt::report::from_email(encoding::email::parse(sgcl::string(mail)).value());
    ASSERT_TRUE(back);
    EXPECT_EQ(*back, rfc());
    // no record; a report of two domains
    tls_rpt::report none = rfc();
    none.policies[0].domain = "nowhere.test";
    EXPECT_EQ(tls_rpt::send(none, "x@company-x.example", o).error().code(), net::errc::no_data);
    tls_rpt::report two = rfc();
    two.policies.push_back(two.policies[0]);
    two.policies[1].domain = "other.example";
    EXPECT_EQ(tls_rpt::send(two, "x@company-x.example", o).error().code(), std::errc::invalid_argument);
    r.stop();
}

// Options whose smtp.dkim holds an empty signer (DESIGN 1014's O2 made one
// possible) are refused at the call of both forms, before the record is
// asked: on aa93e9019 the empty signer passed the "is a signer set" test,
// smtp::async_deliver threw inside the task, so the wait rethrew smtp's
// invalid_argument after the lookup and the https: destination after the
// mailto: one was never tried (the review's R1)
TEST(MailTlsRpt, SendRefusesAnEmptySigner) {
    sgcl::tracked_ptr<std::atomic<int>> posted = sgcl::make_tracked<std::atomic<int>>(0);
    http::test_server::options so;
    so.tls = true;
    http::test_server https(tls_rpt::receive([posted](const tls_rpt::report&) { ++*posted; }), so);
    Behaviour b;
    b.zone = {txt_rr("_smtp._tls.company-y.example.", "v=TLSRPTv1; rua=mailto:reports@company-y.example," + str(https.url()) + "/tlsrpt"),
              rr_mx("company-y.example.", 10, "localhost.")};
    Server dns(b);
    ASSERT_TRUE(dns.ok());
    tls_rpt::send_options o;
    o.dns = dns.options();
    o.http = https.client();
    o.smtp.dns = dns.options();
    o.smtp.dkim = net::dkim::signer();
    EXPECT_THROW((void)tls_rpt::send(rfc(), "tlsrpt@company-x.example", o), std::invalid_argument);
    EXPECT_THROW((void)tls_rpt::async_send(rfc(), "tlsrpt@company-x.example", o), std::invalid_argument);
    try {
        (void)tls_rpt::send(rfc(), "tlsrpt@company-x.example", o);
    } catch (const std::invalid_argument& e) {
        EXPECT_STREQ(e.what(), "sgcl::net::tls_rpt::send: an empty dkim signer");
    }
    static_assert(!noexcept(tls_rpt::async_send(rfc(), sgcl::string(), o)));
    EXPECT_EQ(dns.b.queries().size(), 0u);   // nothing asked of the DNS server
    EXPECT_EQ(posted->load(), 0);
}

TEST(MailTlsRpt, ReceiveAnswers) {
    sgcl::tracked_ptr<std::atomic<int>> got = sgcl::make_tracked<std::atomic<int>>(0);
    http::server srv;
    srv.route("/r", tls_rpt::receive([got](const tls_rpt::report&) { ++*got; }));
    auto post = [&](const std::string& type, const std::string& body, const char* method = "POST") {
        auto req = http::test_request(method, "/r", sgcl::string(body));
        if (!type.empty()) {
            req.set_header("Content-Type", sgcl::string(type));
        }
        http::response_recorder rec;
        rec.serve(srv, req);
        return rec.status();
    };
    EXPECT_EQ(post("application/tlsrpt+json", rfc_report), 201);
    auto gz = rfc().to_gzip();
    EXPECT_EQ(post("application/tlsrpt+gzip", std::string(reinterpret_cast<const char*>(gz.data()), gz.size())), 201);
    EXPECT_EQ(post("Application/TLSRPT+JSON; charset=utf-8", rfc_report), 201);
    EXPECT_EQ(got->load(), 3);
    EXPECT_EQ(post("application/json", rfc_report), 415);
    EXPECT_EQ(post("", rfc_report), 415);
    EXPECT_EQ(post("application/tlsrpt+json", "{}"), 400);
    EXPECT_EQ(post("application/tlsrpt+json", rfc_report, "GET"), 405);
    EXPECT_EQ(got->load(), 3);
}

// An https: destination's redirect is not followed (the audit's net-dns
// 14): the record's URI is chosen by the domain reported on, and a 3xx to
// an address inside this network must not turn the report into a request
// there. The 3xx is the destination's refusal (http_status)
TEST(MailTlsRpt, AnHttpsDestinationsRedirectIsNotFollowed) {
    sgcl::tracked_ptr<std::atomic<int>> elsewhere = sgcl::make_tracked<std::atomic<int>>(0);
    http::test_server::options so;
    so.tls = true;
    http::test_server https([elsewhere](http::request r, http::response_writer w) {
        if (r.url().path() == "/elsewhere") {
            ++*elsewhere;
            w.write("taken");
            return;
        }
        w.redirect("/elsewhere");
    }, so);
    Behaviour b;
    b.zone = {txt_rr("_smtp._tls.company-y.example.", "v=TLSRPTv1; rua=" + str(https.url()) + "/tlsrpt")};
    Server dns(b);
    ASSERT_TRUE(dns.ok());
    tls_rpt::send_options o;
    o.dns = dns.options();
    o.http = https.client();
    ASSERT_TRUE(o.http.follow_redirects);
    auto sent = tls_rpt::send(rfc(), "tlsrpt@company-x.example", o);
    ASSERT_FALSE(sent);
    EXPECT_EQ(sent.error().code(), net::errc::http_status);
    EXPECT_EQ(elsewhere->load(), 0);
    EXPECT_TRUE(o.http.follow_redirects);   // the caller's options as they were
}

// A domain under .local: its record is not asked of the link by multicast
// DNS (the domain is the one reported on, and anyone on the link could
// answer), nor of a unicast server: no record, at once (the audit's net-dns
// 9)
TEST(MailTlsRpt, ADomainUnderLocalIsNotAskedOfTheLink) {
    Behaviour b;
    b.zone = {txt_rr("_smtp._tls.printer.local.", "v=TLSRPTv1; rua=mailto:r@example.test")};
    Server dns(b);
    ASSERT_TRUE(dns.ok());
    // a multicast lookup would wait the options' 60 s: the net of 30 s below
    // stands between that wait and an answer at once on any machine
    // (RULES, tests under load)
    auto t0 = std::chrono::steady_clock::now();
    auto r = tls_rpt::lookup("printer.local", dns.options(60000ms));
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), net::errc::no_data);
    EXPECT_LT(std::chrono::steady_clock::now() - t0, 30s);   // a net, not a measure
    EXPECT_TRUE(dns.b.queries().empty());
}
