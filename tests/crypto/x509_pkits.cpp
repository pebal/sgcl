//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// NIST's Public Key Interoperability Test Suite (PKITS 1.0.1), section 4,
// run against the library's path validation (DESIGN 1207). The suite's
// certificates and CRLs are read from ~/Programming/oracles/pkits/
// PKITS_data.zip through compress::zip, in memory; each test's path and the
// result its document states for the default settings are the table
// tools/pkits_table.py reads from PKITS.pdf (x509_pkits_table.h). A test
// whose files are missing is skipped.
//
// How a test runs: the trust anchor is the one root, the other certificates
// of the path the intermediates, the end entity verified at a fixed time
// inside every certificate's validity that is not a test's point
// (2020-01-01), no name, every extended key usage allowed (the suite asks
// none); then the CRLs of the path decide the status of every certificate
// below the anchor (x509_suites::revocation: a status is required, as the
// suite's section 4.4 asks). A test whose every input changes the default
// settings (an initial-policy-set, initial-explicit-policy) is not run: the
// library has none of those inputs. Every verdict that differs from the
// document's is in the table of deliberate differences below, with its
// kind and reason, and the test fails on any other difference, on an
// entry of the table that no longer differs and on one that names no test
// run and compared.
#include <tests/crypto/x509_suites.h>
#include <tests/crypto/x509_pkits_table.h>
#include <sgcl/compress/zip.h>

#include <chrono>
#include <cstdio>
#include <span>
#include <string>
#include <vector>

using namespace x509_suites;

namespace {
    // The fixed time of every test: 2020-01-01T00:00:00Z
    constexpr int64_t at_unix = 1577836800;

    struct named_cert {
        string stem;
        x509::certificate cert;
    };

    struct named_crl {
        string stem;
        x509::revocation_list crl;
    };

    // The suite in memory: every certificate and CRL of the zip that parses,
    // and the stems of those that do not (with why)
    struct corpus {
        vector<named_cert> certs;
        vector<named_crl> crls;
        vector<string> unreadable;
    };

    // The zip's certs/*.crt and crls/*.crl, each parsed; a zip that cannot
    // be opened or an entry that cannot be read refuses the whole corpus
    // with why
    sgcl::expected<corpus, std::string> load(const vector<sgcl::byte>& zip_bytes) {
        auto zip = sgcl::compress::zip::archive::from(zip_bytes);
        if (!zip) {
            return sgcl::unexpected<std::string>("the zip does not open: " + std::string(zip.error().message().as_string_view()));
        }
        corpus c;
        for (const auto& e : zip->entries()) {
            std::string_view name = e.name.as_string_view();
            bool cert = name.starts_with("certs/") && name.ends_with(".crt");
            bool crl = name.starts_with("crls/") && name.ends_with(".crl");
            if (!cert && !crl) {
                continue;
            }
            auto data = zip->read(e);
            if (!data) {
                return sgcl::unexpected<std::string>("the entry " + std::string(name) + " does not read: " + std::string(data.error().message().as_string_view()));
            }
            size_t slash = name.find('/');
            string stem(std::string(name.substr(slash + 1, name.size() - slash - 5)));
            if (cert) {
                if (auto p = x509::certificate::parse(data->as_span())) {
                    c.certs.push_back({stem, *p});
                } else {
                    c.unreadable.push_back(string(std::string(name) + ": " + std::string(p.error().message().as_string_view())));
                }
            } else {
                if (auto p = x509::revocation_list::parse(data->as_span())) {
                    c.crls.push_back({stem, *p});
                } else {
                    c.unreadable.push_back(string(std::string(name) + ": " + std::string(p.error().message().as_string_view())));
                }
            }
        }
        if (c.certs.empty()) {
            return sgcl::unexpected<std::string>("the zip holds no certificate of certs/");
        }
        return c;
    }

    // The words of a space-separated list
    std::vector<std::string> words(const char* s) {
        std::vector<std::string> out;
        std::string w;
        for (const char* p = s;; ++p) {
            if (*p == ' ' || *p == 0) {
                if (!w.empty()) {
                    out.push_back(w);
                }
                w.clear();
                if (*p == 0) {
                    break;
                }
            } else {
                w += *p;
            }
        }
        return out;
    }

    struct outcome {
        bool run = true;          // false: the test's inputs cannot be given
        bool accepted = false;
        std::string why;          // the reason of a refusal
    };

    outcome run_test(const pkits::test& t, const corpus& c) {
        outcome o;
        if (t.expected == pkits::verdict::other_settings) {
            o.run = false;
            o.why = t.note;
            return o;
        }
        auto find_cert = [&](const std::string& stem) -> const x509::certificate* {
            for (const auto& n : c.certs) {
                if (n.stem.as_string_view() == stem) {
                    return &n.cert;
                }
            }
            return nullptr;
        };
        std::vector<std::string> path = words(t.certs);
        const x509::certificate* leaf = find_cert(path.back());
        if (!leaf) {
            o.why = "malformed: the end entity " + path.back() + " does not parse";
            return o;
        }
        x509::certificate_pool roots;
        x509::certificate_pool intermediates;
        vector<x509::certificate> given;
        for (size_t i = 0; i < path.size(); ++i) {
            const x509::certificate* p = find_cert(path[i]);
            if (!p) {
                continue;   // a certificate that does not parse is no certificate a program has
            }
            given.push_back(*p);
            if (i == 0) {
                roots.add(*p);
            } else if (i + 1 < path.size()) {
                intermediates.add(*p);
            }
        }
        vector<x509::revocation_list> crls;
        for (const auto& stem : words(t.crls)) {
            for (const auto& n : c.crls) {
                if (n.stem.as_string_view() == stem) {
                    crls.push_back(n.crl);
                }
            }
        }
        auto at = sgcl::time::datetime::from_unix(at_unix, sgcl::time::zone::utc());
        x509::verify_options options{.roots = roots, .intermediates = intermediates, .time = at, .key_usages = {x509::ext_key_usage::any}};
        auto chain = leaf->verify(options);
        if (!chain) {
            o.why = std::string(x509_test::reason_name(chain.error().reason())) + ": " + std::string(chain.error().message().as_string_view());
            return o;
        }
        o.why = revocation(crls, given, options, at).check(*chain);
        o.accepted = o.why.empty();
        return o;
    }

    // A test whose verdict here differs from the document's, on purpose:
    // all of section 4's are outside what the library does (its page says
    // so); the tests of other settings are not run and not listed
    enum class kind { outside };

    struct difference {
        const char* number;
        kind what;
        const char* reason;
    };

    // The deliberate differences: every test the library answers otherwise
    // than the document, with why (named in the test and on the page of
    // certificate::verify, "Notes"): 47 valid paths refused, none invalid
    // accepted
    constexpr const char* WhyDsa = "DSA signatures are not verified (unsupported_algorithm)";
    constexpr const char* WhyChain = "the chain is built on the bytes of the names, as Go builds it, not by the comparison of RFC 5280 §7.1 (case, spaces, PrintableString against UTF8String)";
    constexpr const char* WhyPolicy = "no certificate policy processing (RFC 5280 §6.1.3 (d)-(f), §6.1.4): a critical policyConstraints, policyMappings or inhibitAnyPolicy is refused (unhandled_critical_extension)";
    constexpr const char* WhyDn = "directoryName name constraints are not processed: a critical nameConstraints with one is refused (unhandled_critical_extension)";
    constexpr const char* WhyDp = "a CRL whose issuingDistributionPoint is a directoryName cannot be matched to a certificate: revocation_list::status_of matches URI points only (revocation_unknown)";
    constexpr const char* WhyIndirect = "an indirect CRL, or one of a cRLIssuer that is not the certificate's issuer, is not taken (revocation_unknown, or no CRL of the issuer's name)";

    constexpr difference deliberate[] = {
        {"4.1.4", kind::outside, WhyDsa},
        {"4.1.5", kind::outside, WhyDsa},
        {"4.3.3", kind::outside, WhyChain},
        {"4.3.4", kind::outside, WhyChain},
        {"4.3.5", kind::outside, WhyChain},
        {"4.3.10", kind::outside, WhyChain},
        {"4.3.11", kind::outside, WhyChain},
        {"4.9.1", kind::outside, WhyPolicy},
        {"4.9.2", kind::outside, WhyPolicy},
        {"4.9.4", kind::outside, WhyPolicy},
        {"4.9.6", kind::outside, WhyPolicy},
        {"4.10.9", kind::outside, WhyPolicy},
        {"4.10.11", kind::outside, WhyPolicy},
        {"4.10.13", kind::outside, WhyPolicy},
        {"4.10.14", kind::outside, WhyPolicy},
        {"4.11.2", kind::outside, WhyPolicy},
        {"4.11.4", kind::outside, WhyPolicy},
        {"4.11.7", kind::outside, WhyPolicy},
        {"4.12.2", kind::outside, WhyPolicy},
        {"4.12.3", kind::outside, WhyPolicy},
        {"4.12.7", kind::outside, WhyPolicy},
        {"4.12.9", kind::outside, WhyPolicy},
        {"4.13.1", kind::outside, WhyDn},
        {"4.13.4", kind::outside, WhyDn},
        {"4.13.5", kind::outside, WhyDn},
        {"4.13.6", kind::outside, WhyDn},
        {"4.13.11", kind::outside, WhyDn},
        {"4.13.14", kind::outside, WhyDn},
        {"4.13.18", kind::outside, WhyDn},
        {"4.13.19", kind::outside, WhyDn},
        {"4.13.27", kind::outside, WhyDn},
        {"4.5.3", kind::outside, WhyDp},
        {"4.5.4", kind::outside, WhyDp},
        {"4.5.6", kind::outside, WhyDp},
        {"4.14.1", kind::outside, WhyDp},
        {"4.14.4", kind::outside, WhyDp},
        {"4.14.5", kind::outside, WhyDp},
        {"4.14.7", kind::outside, WhyDp},
        {"4.14.18", kind::outside, WhyDp},
        {"4.14.19", kind::outside, WhyDp},
        {"4.14.28", kind::outside, WhyDp},
        {"4.14.29", kind::outside, WhyDp},
        {"4.14.22", kind::outside, WhyIndirect},
        {"4.14.24", kind::outside, WhyIndirect},
        {"4.14.25", kind::outside, WhyIndirect},
        {"4.14.30", kind::outside, WhyIndirect},
        {"4.14.33", kind::outside, WhyIndirect},
    };

    const char* verdict_name(pkits::verdict v) {
        switch (v) {
            case pkits::verdict::valid: return "valid";
            case pkits::verdict::invalid: return "invalid";
            case pkits::verdict::either: return "either";
            case pkits::verdict::other_settings: return "other_settings";
        }
        return "?";
    }

    // The suite against a table of deliberate differences: the counts,
    // and every way the table and the verdicts disagree — a difference the
    // table lacks, an entry whose test answers as the document says, an
    // entry that names no test run and compared (a number the document
    // lacks, a test of either result, one not run)
    struct comparison {
        size_t run = 0, not_run = 0, same = 0, either = 0;
        size_t wrong_accepts = 0, wrong_refusals = 0;
        std::vector<std::string> unlisted;
        std::vector<std::string> agreeing;
        std::vector<std::string> unmet;
    };

    comparison compare(const corpus& c, std::span<const difference> table, bool print) {
        comparison r;
        std::vector<bool> met(table.size());
        auto entry_of = [&](const char* number) -> size_t {
            for (size_t i = 0; i < table.size(); ++i) {
                if (std::string_view(table[i].number) == number) {
                    return i;
                }
            }
            return table.size();
        };
        for (const auto& t : pkits::tests) {
            outcome o = run_test(t, c);
            if (!o.run) {
                ++r.not_run;
                if (print) {
                    std::printf("[ pkits ] NOTRUN %s %s | %s\n", t.number, t.title, o.why.c_str());
                }
                continue;
            }
            ++r.run;
            if (t.expected == pkits::verdict::either) {
                ++r.either;
                if (print) {
                    std::printf("[ pkits ] EITHER %s %s | %s %s\n", t.number, t.title, o.accepted ? "accepted" : "refused", o.why.c_str());
                }
                continue;
            }
            bool want = t.expected == pkits::verdict::valid;
            size_t e = entry_of(t.number);
            const difference* d = e < table.size() ? &table[e] : nullptr;
            if (d) {
                met[e] = true;
            }
            if (o.accepted == want) {
                ++r.same;
                if (d) {
                    r.agreeing.push_back(std::string(t.number) + " " + t.title);
                }
                continue;
            }
            (o.accepted ? r.wrong_accepts : r.wrong_refusals) += 1;
            if (print) {
                std::printf("[ pkits ] DIFF %s %s | expected %s, %s | %s | %s\n", t.number, t.title, verdict_name(t.expected), o.accepted ? "accepted" : "refused",
                            o.why.c_str(), d ? d->reason : "NOT IN THE TABLE");
            }
            if (!d) {
                r.unlisted.push_back(std::string(t.number) + " " + t.title + ": the document says " + verdict_name(t.expected) + ", the library "
                                     + (o.accepted ? "accepted it" : "refused it: " + o.why));
            }
        }
        for (size_t i = 0; i < table.size(); ++i) {
            if (!met[i]) {
                r.unmet.push_back(table[i].number);
            }
        }
        return r;
    }
}

// The whole of section 4: every test the library's interface can express
// run, its verdict against the document's
TEST(Crypto_X509_Pkits, Section4) {
    auto zip_bytes = oracle_file("pkits/PKITS_data.zip");
    if (!zip_bytes) {
        GTEST_SKIP() << "no ~/Programming/oracles/pkits/PKITS_data.zip";
    }
    auto started = std::chrono::steady_clock::now();
    auto c = load(*zip_bytes);
    ASSERT_TRUE(c.has_value()) << c.error();
    for (const auto& u : c->unreadable) {
        std::printf("[ pkits ] unreadable %s\n", u.data());
    }
    comparison r = compare(*c, deliberate, true);
    for (const auto& u : r.unlisted) {
        ADD_FAILURE() << u;
    }
    for (const auto& a : r.agreeing) {
        ADD_FAILURE() << a << ": in the table of deliberate differences, and answered as the document says";
    }
    for (const auto& u : r.unmet) {
        ADD_FAILURE() << u << ": in the table of deliberate differences, and no test of that number was run and compared";
    }
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count();
    std::printf("[ pkits ] %zu tests: %zu run (%zu as the document says, %zu either way), %zu not run; %zu accepted and %zu refused against the document; %lld ms\n",
                std::size(pkits::tests), r.run, r.same, r.either, r.not_run, r.wrong_accepts, r.wrong_refusals, (long long)ms);
}

// The table's own checks: an entry of a number the document lacks, of a
// test of either result and of a test not run is named; one removed is a
// difference the table lacks; one of a test that agrees is named
TEST(Crypto_X509_Pkits, ATableEntryOfNoComparedTestFails) {
    auto zip_bytes = oracle_file("pkits/PKITS_data.zip");
    if (!zip_bytes) {
        GTEST_SKIP() << "no ~/Programming/oracles/pkits/PKITS_data.zip";
    }
    auto c = load(*zip_bytes);
    ASSERT_TRUE(c.has_value()) << c.error();
    std::vector<difference> table(std::begin(deliberate) + 1, std::end(deliberate));   // 4.1.4 removed
    ASSERT_STREQ(deliberate[0].number, "4.1.4");
    table.push_back({"4.99.1", kind::outside, "no such test"});
    table.push_back({"4.8.4", kind::outside, "a test of either result"});
    table.push_back({"4.8.1", kind::outside, "a test not run"});
    table.push_back({"4.1.1", kind::outside, "a test that agrees"});
    comparison r = compare(*c, table, false);
    ASSERT_EQ(r.unlisted.size(), 1u);
    EXPECT_EQ(r.unlisted[0].rfind("4.1.4 ", 0), 0u) << r.unlisted[0];
    ASSERT_EQ(r.agreeing.size(), 1u);
    EXPECT_EQ(r.agreeing[0].rfind("4.1.1 ", 0), 0u) << r.agreeing[0];
    EXPECT_EQ(r.unmet, (std::vector<std::string>{"4.99.1", "4.8.4", "4.8.1"}));
}

// The loader on a zip that is not one and on the suite's zip cut short: a
// failure of the test that names why, never a crash
TEST(Crypto_X509_Pkits, ADamagedZipIsRefused) {
    vector<sgcl::byte> junk;
    for (char ch : std::string("PK\x03\x04 not an archive")) {
        junk.push_back(sgcl::byte(ch));
    }
    auto j = load(junk);
    ASSERT_FALSE(j.has_value());
    EXPECT_NE(j.error().find("does not open"), std::string::npos) << j.error();
    auto zip_bytes = oracle_file("pkits/PKITS_data.zip");
    if (!zip_bytes) {
        GTEST_SKIP() << "no ~/Programming/oracles/pkits/PKITS_data.zip";
    }
    vector<sgcl::byte> half(zip_bytes->begin(), zip_bytes->begin() + zip_bytes->size() / 2);
    auto h = load(half);
    ASSERT_FALSE(h.has_value());
    // one byte in the middle of a certificate's compressed data changed:
    // the entry's CRC-32 or its inflation refuses it, the corpus with it
    // (its data starts after the local header of 30 bytes, the name and the
    // local extra field, whose length is the header's bytes 28 and 29)
    auto zip = sgcl::compress::zip::archive::from(*zip_bytes);
    ASSERT_TRUE(zip.has_value());
    auto e = zip->find("certs/GoodCACert.crt");
    ASSERT_TRUE(e.has_value());
    size_t local = size_t(e->offset);
    size_t extra = size_t((*zip_bytes)[local + 28]) | size_t((*zip_bytes)[local + 29]) << 8;
    size_t data = local + 30 + e->name.size() + extra;
    vector<sgcl::byte> flipped = *zip_bytes;
    flipped[data + size_t(e->compressed_size) / 2] ^= sgcl::byte(0x5a);
    auto f = load(flipped);
    ASSERT_FALSE(f.has_value());
    EXPECT_NE(f.error().find("does not read"), std::string::npos) << f.error();
}
