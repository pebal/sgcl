//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// x509-limbo's cases (limbo.json: RFC 5280, the CA/Browser Forum's web
// profile, BetterTLS's name constraints, pathological chains, CRLs) run
// against the library's path validation (DESIGN 1207). The document is read
// from ~/Programming/oracles/x509-limbo/limbo.json through encoding::json,
// once, in memory; a test whose file is missing is skipped.
//
// How a case runs: its trusted certificates are the roots, its untrusted
// intermediates the intermediates (a certificate that does not parse is
// none a program has), its peer certificate verified at the case's
// validation time (the time now where it fixes none), with its peer name
// (a DNS name, or an IP address as bytes) and the extended key usages it
// asks (serverAuth for a server, clientAuth for a client, where it names
// none); a key usage asked of the leaf is its keyUsage's bit where it has
// one (none: no limit, RFC 5280 §4.2.1.3); an email a client's peer is asked
// for is one of the leaf's rfc822Names, byte for byte; the CRLs of a case
// decide the status of every certificate below the root
// (x509_suites::revocation). A case that fixes a maximum depth of chain
// below the library's own (ten intermediates) cannot be given: the library
// has no such input. Every verdict that differs from the case's is in the
// table of deliberate differences below, with its kind and reason; the test
// fails on any other difference, on an entry that no longer differs and on
// one that names no case run and compared.
#include <tests/crypto/x509_suites.h>
#include <sgcl/encoding/json.h>
#include <sgcl/net/ip.h>
#include <sgcl/time/layout.h>

#include <chrono>
#include <cstdio>
#include <span>
#include <string>
#include <vector>

using namespace x509_suites;
using sgcl::encoding::json;

namespace {
    struct outcome {
        bool run = true;          // false: the case's inputs cannot be given
        bool accepted = false;
        std::string why;          // the reason of a refusal, or why it was not run
    };

    // A field of a case of the schema's type, else why not
    struct reader {
        const json& c;
        std::string error;

        const json& field(const char* key, bool (json::*is)() const noexcept, const char* type) {
            const json& v = c[key];
            if (error.empty() && !(v.*is)()) {
                error = std::string("the field ") + key + " is not " + type;
            }
            return v;
        }

        std::string text(const char* key) {
            const json& v = field(key, &json::is_string, "a string");
            return v.is_string() ? std::string(v.as_string().as_string_view()) : std::string();
        }

        std::vector<std::string> texts(const char* key) {
            std::vector<std::string> out;
            const json& v = field(key, &json::is_array, "an array");
            if (!v.is_array()) {
                return out;
            }
            for (const auto& e : v.elements()) {
                if (!e.is_string()) {
                    if (error.empty()) {
                        error = std::string("an element of ") + key + " is not a string";
                    }
                    return out;
                }
                out.push_back(std::string(e.as_string().as_string_view()));
            }
            return out;
        }
    };

    // The extended key usages of the schema's names
    bool usage_of(const std::string& name, x509::ext_key_usage& out) {
        if (name == "serverAuth") {
            out = x509::ext_key_usage::server_auth;
        } else if (name == "clientAuth") {
            out = x509::ext_key_usage::client_auth;
        } else if (name == "codeSigning") {
            out = x509::ext_key_usage::code_signing;
        } else if (name == "emailProtection") {
            out = x509::ext_key_usage::email_protection;
        } else if (name == "timeStamping") {
            out = x509::ext_key_usage::time_stamping;
        } else if (name == "OCSPSigning") {
            out = x509::ext_key_usage::ocsp_signing;
        } else if (name == "anyExtendedKeyUsage") {
            out = x509::ext_key_usage::any;
        } else {
            return false;
        }
        return true;
    }

    bool key_usage_of(const std::string& name, x509::key_usage& out) {
        static const std::pair<const char*, x509::key_usage> names[] = {
            {"digitalSignature", x509::key_usage::digital_signature}, {"contentCommitment", x509::key_usage::content_commitment},
            {"keyEncipherment", x509::key_usage::key_encipherment},   {"dataEncipherment", x509::key_usage::data_encipherment},
            {"keyAgreement", x509::key_usage::key_agreement},         {"keyCertSign", x509::key_usage::cert_sign},
            {"cRLSign", x509::key_usage::crl_sign},                   {"encipherOnly", x509::key_usage::encipher_only},
            {"decipherOnly", x509::key_usage::decipher_only}};
        for (const auto& [n, u] : names) {
            if (name == n) {
                out = u;
                return true;
            }
        }
        return false;
    }

    // One case run; a field outside the schema is the error of the reader
    outcome run_case(const json& c, std::string& schema_error) {
        outcome o;
        reader r{c, {}};
        std::string id = r.text("id");
        std::string kind = r.text("validation_kind");
        std::string peer = r.text("peer_certificate");
        std::vector<std::string> trusted = r.texts("trusted_certs");
        std::vector<std::string> untrusted = r.texts("untrusted_intermediates");
        std::vector<std::string> crl_texts = r.texts("crls");
        std::vector<std::string> ekus = r.texts("extended_key_usage");
        std::vector<std::string> kus = r.texts("key_usage");
        const json& depth = c["max_chain_depth"];
        const json& when = c["validation_time"];
        const json& name = c["expected_peer_name"];
        const json& names = r.field("expected_peer_names", &json::is_array, "an array");
        if (!depth.is_null() && !depth.is_integer() && r.error.empty()) {
            r.error = "the field max_chain_depth is neither null nor an integer";
        }
        if (!when.is_null() && !when.is_string() && r.error.empty()) {
            r.error = "the field validation_time is neither null nor a string";
        }
        if (!name.is_null() && !name.is_object() && r.error.empty()) {
            r.error = "the field expected_peer_name is neither null nor an object";
        }
        if (kind != "SERVER" && kind != "CLIENT" && r.error.empty()) {
            r.error = "the validation_kind " + kind + " is none of the schema's";
        }
        if (!r.error.empty()) {
            schema_error = r.error;
            return o;
        }
        // a maximum depth below the library's own ten intermediates
        if (!depth.is_null() && depth.as_int(0) < 10) {
            o.run = false;
            o.why = "the case limits the chain to " + std::to_string(depth.as_int(0)) + " intermediates: verify_options has no such limit";
            return o;
        }
        x509::verify_options options;
        options.roots = x509::certificate_pool();
        vector<x509::certificate> given;
        for (const auto& t : trusted) {
            if (auto p = x509::certificate::from_pem(t)) {
                options.roots->add(*p);
                given.push_back(*p);
            }
        }
        for (const auto& t : untrusted) {
            if (auto p = x509::certificate::from_pem(t)) {
                options.intermediates.add(*p);
                given.push_back(*p);
            }
        }
        auto at = sgcl::time::now();
        if (when.is_string()) {
            auto t = sgcl::time::datetime::parse(when.as_string().as_string_view(), sgcl::time::rfc3339);
            if (!t) {
                schema_error = "the validation_time " + std::string(when.as_string().as_string_view()) + " is not RFC 3339";
                return o;
            }
            at = *t;
        }
        options.time = at;
        for (const auto& e : ekus) {
            x509::ext_key_usage u;
            if (!usage_of(e, u)) {
                o.run = false;
                o.why = "the extended key usage " + e + " has no name in ext_key_usage";
                return o;
            }
            options.key_usages.push_back(u);
        }
        if (options.key_usages.empty()) {
            options.key_usages.push_back(kind == "CLIENT" ? x509::ext_key_usage::client_auth : x509::ext_key_usage::server_auth);
        }
        vector<sgcl::byte> ip;
        if (name.is_object()) {
            std::string nk = name["kind"].is_string() ? std::string(name["kind"].as_string().as_string_view()) : std::string();
            std::string nv = name["value"].is_string() ? std::string(name["value"].as_string().as_string_view()) : std::string();
            if (nk == "DNS") {
                options.dns_name = string(nv);
            } else if (nk == "IP") {
                auto a = sgcl::net::ip_address::parse(nv);
                if (!a) {
                    schema_error = "the IP name " + nv + " is not an address";
                    return o;
                }
                auto b = a->bytes();
                size_t from = a->is_v4() ? 12 : 0;
                for (size_t i = from; i < 16; ++i) {
                    ip.push_back(sgcl::byte(b[i]));
                }
                options.ip = ip;
            } else {
                o.run = false;
                o.why = "a peer name of the kind " + nk + ": verify_options has the DNS name and the IP address";
                return o;
            }
        }
        std::vector<std::string> emails;
        for (const auto& n : names.elements()) {
            std::string nk = n["kind"].is_string() ? std::string(n["kind"].as_string().as_string_view()) : std::string();
            std::string nv = n["value"].is_string() ? std::string(n["value"].as_string().as_string_view()) : std::string();
            if (nk != "RFC822") {
                o.run = false;
                o.why = "an expected peer name of the kind " + nk;
                return o;
            }
            emails.push_back(nv);
        }
        auto leaf = x509::certificate::from_pem(peer);
        if (!leaf) {
            o.why = "malformed: " + std::string(leaf.error().message().as_string_view());
            return o;
        }
        auto chain = leaf->verify(options);
        if (!chain) {
            o.why = std::string(x509_test::reason_name(chain.error().reason())) + ": " + std::string(chain.error().message().as_string_view());
            return o;
        }
        for (const auto& k : kus) {
            x509::key_usage u;
            if (!key_usage_of(k, u)) {
                schema_error = "the key usage " + k + " is none of RFC 5280's";
                return o;
            }
            if (leaf->has_key_usage() && !leaf->allows(u)) {
                o.why = "the leaf's keyUsage lacks " + k;
                return o;
            }
        }
        for (const auto& e : emails) {
            bool found = false;
            for (const auto& have : leaf->email_addresses()) {
                found = found || have.as_string_view() == e;
            }
            if (!found) {
                o.why = "the leaf holds no rfc822Name " + e;
                return o;
            }
        }
        if (!crl_texts.empty()) {
            vector<x509::revocation_list> crls;
            for (const auto& t : crl_texts) {
                if (auto l = x509::revocation_list::from_pem(t)) {
                    crls.push_back(*l);
                }
            }
            o.why = revocation(crls, given, options, at).check(*chain);
        }
        o.accepted = o.why.empty();
        return o;
    }

    // A case whose verdict here differs from the suite's, on purpose:
    // outside what the library does (its page says so), or a case the suite
    // itself marks as conflicting with RFC 5280
    enum class kind { outside, conflict };

    struct difference {
        const char* id;
        kind what;
        const char* reason;
    };

    // The deliberate differences: every case the library answers otherwise
    // than the suite, with why (named in the test and on the page of
    // certificate::verify, "Notes"): 51 failures accepted, 5 successes
    // refused
    constexpr const char* WhyRfc = "RFC 5280 §4 issuance rules (what a conforming CA MUST write) are not judged: certificate::verify performs the path validation of §6";
    constexpr const char* WhyPolicy = "a policyConstraints that is not critical is read and not used: that a CA marks it critical is a rule of RFC 5280 §4.2.1.11 for what a CA writes, not judged, and no policy processing is done (a critical one is refused, unhandled_critical_extension)";
    constexpr const char* WhyCrl = "a CRL's profile (RFC 5280 §5: the CRL number present and non-critical, a serial listed once) is not judged by revocation_list::parse";
    constexpr const char* WhyCabf = "the CA/Browser Forum's Baseline Requirements profile is not checked: the subject's CN is ignored, key kinds and sizes are not judged, AKI/SKI forms are not judged, a wildcard over a public suffix is not refused, the leaf's EKU and basicConstraints are not held to the profile";
    constexpr const char* WhyNcCritical = "the RFC 5280 side of a pair the suite marks as conflicting (rfc5280-incompatible-with-webpki): it expects a nameConstraints that is not critical refused, a rule of §4.2.1.10 for what a CA writes, which is not judged; the constraint is applied and the leaf is inside it, so the chain is accepted, as the web profile's case of the pair expects";
    constexpr const char* WhyConflict = "the web profile's side of a pair the suite marks as conflicting (conflicts_with names the RFC 5280 case, which expects the chain accepted): the library performs RFC 5280's path validation, and answers as that case";
    constexpr const char* WhyDn = "directoryName and otherName name constraints are not processed: a critical nameConstraints with one is refused (unhandled_critical_extension)";
    constexpr const char* WhyMldsa = "ML-DSA signatures (RFC 9881) are not verified (unsupported_algorithm)";

    constexpr difference deliberate[] = {
        {"rfc5280::aki::leaf-missing-aki", kind::outside, WhyRfc},
        {"rfc5280::aki::intermediate-missing-aki", kind::outside, WhyRfc},
        {"rfc5280::aki::cross-signed-root-missing-aki", kind::outside, WhyRfc},
        {"rfc5280::ski::root-missing-ski", kind::outside, WhyRfc},
        {"rfc5280::ski::intermediate-missing-ski", kind::outside, WhyRfc},
        {"rfc5280::serial::too-long", kind::outside, WhyRfc},
        {"rfc5280::serial::zero", kind::outside, WhyRfc},
        {"rfc5280::serial::negative", kind::outside, WhyRfc},
        {"rfc5280::ca-empty-subject", kind::outside, WhyRfc},
        {"rfc5280::root-non-critical-basic-constraints", kind::outside, WhyRfc},
        {"rfc5280::leaf-ku-keycertsign", kind::outside, WhyRfc},
        {"rfc5280::san::noncritical-with-empty-subject", kind::outside, WhyRfc},
        {"rfc5280::nc::not-allowed-in-ee-noncritical", kind::outside, WhyRfc},
        {"rfc5280::nc::not-allowed-in-ee-critical", kind::outside, WhyRfc},
        {"rfc5280::san::underscore-dns", kind::outside, WhyRfc},
        {"rfc5280::nc::invalid-dnsname-leading-period", kind::outside, WhyRfc},
        {"rfc5280::pc::ica-noncritical-pc", kind::outside, WhyPolicy},
        {"crl::structure::crl-duplicate-revoked-serial", kind::outside, WhyCrl},
        {"crl::crlnumber-missing", kind::outside, WhyCrl},
        {"crl::crlnumber-critical", kind::outside, WhyCrl},
        {"webpki::aki::root-with-aki-missing-keyidentifier", kind::outside, WhyCabf},
        {"webpki::aki::root-with-aki-authoritycertissuer", kind::outside, WhyCabf},
        {"webpki::aki::root-with-aki-authoritycertserialnumber", kind::outside, WhyCabf},
        {"webpki::aki::root-with-aki-all-fields", kind::outside, WhyCabf},
        {"webpki::aki::root-with-aki-ski-mismatch", kind::outside, WhyCabf},
        {"webpki::cn::ipv4-hex-mismatch", kind::outside, WhyCabf},
        {"webpki::cn::ipv4-leading-zeros-mismatch", kind::outside, WhyCabf},
        {"webpki::cn::ipv6-uppercase-mismatch", kind::outside, WhyCabf},
        {"webpki::cn::ipv6-uncompressed-mismatch", kind::outside, WhyCabf},
        {"webpki::cn::ipv6-non-rfc5952-mismatch", kind::outside, WhyCabf},
        {"webpki::cn::punycode-not-in-san", kind::outside, WhyCabf},
        {"webpki::cn::utf8-vs-punycode-mismatch", kind::outside, WhyCabf},
        {"webpki::cn::not-in-san", kind::outside, WhyCabf},
        {"webpki::cn::case-mismatch", kind::outside, WhyCabf},
        {"webpki::eku::ee-anyeku", kind::outside, WhyCabf},
        {"webpki::eku::ee-critical-eku", kind::outside, WhyCabf},
        {"webpki::eku::root-has-eku", kind::outside, WhyCabf},
        {"webpki::san::public-suffix-wildcard-san", kind::outside, WhyCabf},
        {"webpki::san::public-suffix-multi-label-wildcard-san", kind::outside, WhyCabf},
        {"webpki::san::public-suffix-private-namespace-wildcard-san", kind::outside, WhyCabf},
        {"webpki::san::san-critical-with-nonempty-subject", kind::outside, WhyCabf},
        {"webpki::forbidden-p192-leaf", kind::outside, WhyCabf},
        {"webpki::forbidden-dsa-leaf", kind::outside, WhyCabf},
        {"webpki::forbidden-weak-rsa-key-in-root", kind::outside, WhyCabf},
        {"webpki::forbidden-weak-rsa-in-leaf", kind::outside, WhyCabf},
        {"webpki::forbidden-rsa-not-divisible-by-8-in-root", kind::outside, WhyCabf},
        {"webpki::forbidden-rsa-key-not-divisible-by-8-in-leaf", kind::outside, WhyCabf},
        {"webpki::ee-basicconstraints-ca", kind::outside, WhyCabf},
        {"webpki::eku::ee-without-eku", kind::conflict, WhyConflict},
        {"webpki::ca-as-leaf", kind::conflict, WhyConflict},
        {"rfc5280::nc::permitted-dns-match-noncritical", kind::conflict, WhyNcCritical},
        {"rfc5280::nc::permitted-dn-match", kind::outside, WhyDn},
        {"rfc5280::nc::nc-forbids-othername-noop", kind::outside, WhyDn},
        {"rfc9881::ml-dsa-44", kind::outside, WhyMldsa},
        {"rfc9881::ml-dsa-65", kind::outside, WhyMldsa},
        {"rfc9881::ml-dsa-87", kind::outside, WhyMldsa},
    };

    // The document's cases, or why it cannot be read
    sgcl::expected<json, std::string> load(sgcl::slice<const sgcl::byte> bytes) {
        std::string_view text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        auto doc = json::parse(text);
        if (!doc) {
            return sgcl::unexpected<std::string>("limbo.json does not parse: " + std::string(doc.error().message().as_string_view()));
        }
        if (!doc->is_object() || !(*doc)["testcases"].is_array()) {
            return sgcl::unexpected<std::string>("limbo.json has no array testcases");
        }
        return std::move(*doc);
    }
}

namespace {
    // The cases against a table of deliberate differences: the counts, and
    // every way the table and the verdicts disagree — a difference the
    // table lacks, an entry whose case answers as the suite says, an entry
    // that names no case run and compared (an id the suite lacks, a case
    // not run)
    struct comparison {
        size_t run = 0, not_run = 0, same = 0, wrong_accepts = 0, wrong_refusals = 0;
        std::vector<std::string> unlisted;
        std::vector<std::string> agreeing;
        std::vector<std::string> unmet;
    };

    comparison compare(const json& cases, std::span<const difference> table, bool print) {
        comparison r;
        std::vector<bool> met(table.size());
        for (const auto& c : cases.elements()) {
            std::string schema_error;
            if (!c.is_object()) {
                ADD_FAILURE() << "a case that is not an object";
                continue;
            }
            outcome o = run_case(c, schema_error);
            std::string id = c["id"].is_string() ? std::string(c["id"].as_string().as_string_view()) : std::string("?");
            if (!schema_error.empty()) {
                ADD_FAILURE() << id << ": " << schema_error;
                continue;
            }
            if (!o.run) {
                ++r.not_run;
                if (print) {
                    std::printf("[ limbo ] NOTRUN %s | %s\n", id.c_str(), o.why.c_str());
                }
                continue;
            }
            ++r.run;
            bool want = c["expected_result"].is_string() && c["expected_result"].as_string().as_string_view() == "SUCCESS";
            const difference* d = nullptr;
            for (size_t i = 0; i < table.size(); ++i) {
                if (std::string_view(table[i].id) == id) {
                    d = &table[i];
                    met[i] = true;
                    break;
                }
            }
            if (o.accepted == want) {
                ++r.same;
                if (d) {
                    r.agreeing.push_back(id);
                }
                continue;
            }
            (o.accepted ? r.wrong_accepts : r.wrong_refusals) += 1;
            if (print) {
                std::printf("[ limbo ] DIFF %s | expected %s, %s | %s | %s%s\n", id.c_str(), want ? "SUCCESS" : "FAILURE", o.accepted ? "accepted" : "refused", o.why.c_str(),
                            d && d->what == kind::conflict ? "conflict: " : "", d ? d->reason : "NOT IN THE TABLE");
            }
            if (!d) {
                r.unlisted.push_back(id + ": the suite expects " + (want ? "SUCCESS" : "FAILURE") + ", the library " + (o.accepted ? "accepted it" : "refused it: " + o.why));
            }
        }
        for (size_t i = 0; i < table.size(); ++i) {
            if (!met[i]) {
                r.unmet.push_back(table[i].id);
            }
        }
        return r;
    }
}

// Every case of the document the library's interface can express run, its
// verdict against the case's expected_result
TEST(Crypto_X509_Limbo, EveryCase) {
    auto bytes = oracle_file("x509-limbo/limbo.json");
    if (!bytes) {
        GTEST_SKIP() << "no ~/Programming/oracles/x509-limbo/limbo.json";
    }
    auto started = std::chrono::steady_clock::now();
    auto doc = load(bytes->as_slice());
    ASSERT_TRUE(doc.has_value()) << doc.error();
    auto parsed = std::chrono::steady_clock::now();
    const json& cases = (*doc)["testcases"];
    comparison r = compare(cases, deliberate, true);
    for (const auto& u : r.unlisted) {
        ADD_FAILURE() << u;
    }
    for (const auto& a : r.agreeing) {
        ADD_FAILURE() << a << ": in the table of deliberate differences, and answered as the suite says";
    }
    for (const auto& u : r.unmet) {
        ADD_FAILURE() << u << ": in the table of deliberate differences, and no case of that id was run and compared";
    }
    auto done = std::chrono::steady_clock::now();
    auto ms = [](auto a, auto b) { return (long long)std::chrono::duration_cast<std::chrono::milliseconds>(b - a).count(); };
    std::printf("[ limbo ] %zu cases: %zu run (%zu as the suite says), %zu not run; %zu accepted and %zu refused against the suite; parse %lld ms, cases %lld ms\n",
                cases.size(), r.run, r.same, r.not_run, r.wrong_accepts, r.wrong_refusals, ms(started, parsed), ms(parsed, done));
}

// The table's own checks: an entry of an id the suite lacks and of a case
// not run is named; one removed is a difference the table lacks; one of a
// case that agrees is named
TEST(Crypto_X509_Limbo, ATableEntryOfNoComparedCaseFails) {
    auto bytes = oracle_file("x509-limbo/limbo.json");
    if (!bytes) {
        GTEST_SKIP() << "no ~/Programming/oracles/x509-limbo/limbo.json";
    }
    auto doc = load(bytes->as_slice());
    ASSERT_TRUE(doc.has_value()) << doc.error();
    std::vector<difference> table(std::begin(deliberate) + 1, std::end(deliberate));
    std::string removed = deliberate[0].id;
    table.push_back({"tests::no-such-case", kind::outside, "an id the suite lacks"});
    table.push_back({"pathlen::max-chain-depth-0", kind::outside, "a case not run"});
    table.push_back({"rfc5280::nc::permitted-self-issued", kind::outside, "a case that agrees"});
    comparison r = compare((*doc)["testcases"], table, false);
    ASSERT_EQ(r.unlisted.size(), 1u);
    EXPECT_EQ(r.unlisted[0].rfind(removed + ":", 0), 0u) << r.unlisted[0];
    EXPECT_EQ(r.agreeing, (std::vector<std::string>{"rfc5280::nc::permitted-self-issued"}));
    EXPECT_EQ(r.unmet, (std::vector<std::string>{"tests::no-such-case", "pathlen::max-chain-depth-0"}));
}

// The loader on a document cut short, on one that is not the schema's, and
// on a case whose field has another type: a failure that names why, never a
// crash
TEST(Crypto_X509_Limbo, ADamagedDocumentIsRefused) {
    std::string cut = R"({"version": 1, "testcases": [{"id": "a", "features": [)";
    vector<sgcl::byte> b;
    for (char ch : cut) {
        b.push_back(sgcl::byte(ch));
    }
    auto d = load(b.as_slice());
    ASSERT_FALSE(d.has_value());
    EXPECT_NE(d.error().find("does not parse"), std::string::npos) << d.error();
    vector<sgcl::byte> other;
    for (char ch : std::string(R"({"version": 1, "cases": []})")) {
        other.push_back(sgcl::byte(ch));
    }
    auto o = load(other.as_slice());
    ASSERT_FALSE(o.has_value());
    EXPECT_NE(o.error().find("no array testcases"), std::string::npos) << o.error();
    auto c = json::parse(R"({"id": "x", "validation_kind": "SERVER", "peer_certificate": 7, "trusted_certs": [], "untrusted_intermediates": [],
                             "crls": [], "extended_key_usage": [], "key_usage": [], "max_chain_depth": null, "validation_time": null,
                             "expected_peer_name": null, "expected_peer_names": [], "expected_result": "SUCCESS"})");
    ASSERT_TRUE(c.has_value());
    std::string schema_error;
    run_case(*c, schema_error);
    EXPECT_EQ(schema_error, "the field peer_certificate is not a string");
}
