//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Time-stamps of RFC 3161 (tsp.h) against OpenSSL 3.6's `ts`, both ways:
// requests made here answered by `openssl ts -reply` (a TSA of OpenSSL's,
// its certificates made by OpenSSL) and the responses verified here; requests
// of `openssl ts -query` answered by respond() and verified by `openssl ts
// -verify`. Then the tampering a verifier must catch — an imprint, a nonce, a
// policy, a signature, a certificate swapped, a TSA certificate without its
// critical timeStamping usage — the rejections respond() makes, and the
// contract at its boundaries.
#include <sgcl/encoding/base64.h>
#include <tests/expected_access.h>
#include <tests/common/text_bytes.h>
#include <tests/types.h>
#include <tests/common/temp_dir.h>

#include <sgcl/crypto.h>
#include <sgcl/encoding/asn1.h>
#include <src/crypto/detail/signed_data.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <unistd.h>

using namespace sgcl;
namespace tsp = sgcl::crypto::tsp;
namespace x509 = sgcl::crypto::x509;
using sgcl::encoding::asn1;

namespace {
    std::string openssl() {
        if (const char* e = std::getenv("SGCL_OPENSSL")) {
            return e;
        }
        const char* p = "/opt/homebrew/opt/openssl@3/bin/openssl";
        return ::access(p, X_OK) == 0 ? p : "";
    }

    struct Dir {
        std::filesystem::path path = sgcl_test::temp_root() / ("sgcl_tsp_" + std::to_string(::getpid()));

        Dir() {
            std::filesystem::create_directories(path);
        }

        ~Dir() {
            std::error_code ec;
            std::filesystem::remove_all(path, ec);
        }

        std::string operator/(const std::string& name) const {
            return (path / name).string();
        }
    };

    // stdin from /dev/null: OpenSSL opens its console for a passphrase even
    // with -passin, and fails when the program's stdin is a socket
    int sh(const std::string& cmd) {
        return std::system((cmd + " < /dev/null > /dev/null 2>&1").c_str());
    }

    std::string read(const std::string& file) {
        std::ifstream in(file, std::ios::binary);
        std::ostringstream s;
        s << in.rdbuf();
        return s.str();
    }

    void write(const std::string& file, const std::string& data) {
        std::ofstream out(file, std::ios::binary);
        out << data;
    }

    void write(const std::string& file, const vector<byte>& data) {
        write(file, std::string(reinterpret_cast<const char*>(data.data()), data.size()));
    }

    span<const byte> bytes(const std::string& s) {
        return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
    }

    template<class R>
    crypto::errc code(const R& r) {
        return r ? crypto::errc{} : r.error().code();
    }

    template<class R>
    std::string message(const R& r) {
        return r ? std::string() : std::string(r.error().message().as_string_view());
    }

    // A CA and a TSA of the module's: the TSA's extendedKeyUsage critical, timeStamping alone
    struct Tsa {
        crypto::p256::private_key ca_key = crypto::p256::private_key::generate();
        x509::certificate ca = value_of(x509::create_certificate({.common_name = "Test CA", .not_before = time::now() - duration(std::chrono::hours(24 * 90)),
                                                         .is_ca = true},
                                                        ca_key));
        crypto::p256::private_key key = crypto::p256::private_key::generate();
        x509::certificate cert = value_of(x509::create_certificate(
            {.common_name = "Test TSA", .ext_key_usages = {x509::ext_key_usage::time_stamping}, .critical_ext_key_usage = true},
            key.public_key().to_pkix_der(), ca, ca_key));

        tsp::verify_options trust() const {
            tsp::verify_options o;
            o.chain.roots = x509::certificate_pool();
            o.chain.roots->add(ca);
            return o;
        }
    };

    std::string pem_of(const x509::certificate& c) {
        return "-----BEGIN CERTIFICATE-----\n" + std::string(encoding::base64::standard.encode(c.raw()).as_string_view()) + "\n-----END CERTIFICATE-----\n";
    }

    // OpenSSL's TSA: a CA, a TSA certificate of a critical timeStamping usage, the config of `ts -reply`
    void openssl_tsa(const Dir& d) {
        const std::string o = openssl();
        sh(o + " req -x509 -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -keyout " + d / "ca.key" + " -subj /CN=ossl-ca -days 30 -out " + d / "ca.pem");
        write(d / "ext.cnf", std::string("[tsa]\nextendedKeyUsage = critical,timeStamping\nkeyUsage = critical,digitalSignature\n"));
        sh(o + " req -new -newkey rsa:2048 -nodes -keyout " + d / "tsa.key" + " -subj /CN=ossl-tsa -out " + d / "tsa.csr");
        sh(o + " x509 -req -in " + d / "tsa.csr" + " -CA " + d / "ca.pem" + " -CAkey " + d / "ca.key" + " -days 30 -extfile " + d / "ext.cnf" +
           " -extensions tsa -out " + d / "tsa.pem");
        write(d / "serial", std::string("01\n"));
        write(d / "ts.cnf", "[tsa]\ndefault_tsa = tsa1\n[tsa1]\nserial = " + d / "serial" + "\nsigner_cert = " + d / "tsa.pem" + "\ncerts = " +
                                d / "ca.pem" + "\nsigner_key = " + d / "tsa.key" +
                                "\nsigner_digest = sha256\ndefault_policy = 1.2.3.4.1\nother_policies = 1.2.3.4.5\n"
                                "digests = sha256, sha384, sha512\naccuracy = secs:1, millisecs:500, microsecs:100\n"
                                "clock_precision_digits = 3\nordering = yes\ntsa_name = no\ness_cert_id_chain = no\ness_cert_id_alg = sha256\n");
    }
}

// Requests made here, answered by OpenSSL's TSA, verified here
TEST(Tsp, OpensslAnswersOurRequests) {
    if (openssl().empty()) {
        GTEST_SKIP() << "the OpenSSL 3 command line is the oracle of this test (SGCL_OPENSSL)";
    }
    Dir d;
    openssl_tsa(d);
    auto ca = x509::certificate::from_pem(string(read(d / "ca.pem")));
    ASSERT_TRUE(ca);
    tsp::verify_options trust;
    trust.chain.roots = x509::certificate_pool();
    trust.chain.roots->add(*ca);
    struct Case {
        const char* what;
        tsp::request_options o;
    };
    const Case cases[] = {{"defaults", {}},
                          {"SHA-512, no nonce", {.hash = crypto::hash_id::sha512, .nonce = false}},
                          {"SHA-384, the other policy", {.hash = crypto::hash_id::sha384, .policy = "1.2.3.4.5"}},
                          {"no certificate asked", {.certificate = false}}};
    for (const auto& c : cases) {
        tsp::request req(bytes("contract.pdf bytes"), c.o);
        write(d / "q.der", req.to_der());
        ASSERT_EQ(sh(openssl() + " ts -reply -config " + d / "ts.cnf" + " -queryfile " + d / "q.der" + " -out " + d / "r.der"), 0) << c.what;
        auto resp = tsp::response::parse(bytes(read(d / "r.der")));
        ASSERT_TRUE(resp) << c.what << ": " << message(resp);
        EXPECT_EQ(resp->status(), tsp::status::granted) << c.what;
        auto o = trust;
        if (!c.o.certificate) {
            o.certificates.push_back(*x509::certificate::from_pem(string(read(d / "tsa.pem"))));
        }
        auto t = resp->verify(req, o);
        ASSERT_TRUE(t) << c.what << ": " << message(t);
        EXPECT_EQ(t->policy(), c.o.policy.empty() ? string("1.2.3.4.1") : c.o.policy) << c.what;
        EXPECT_EQ(t->hash(), c.o.hash) << c.what;
        EXPECT_TRUE(t->ordering()) << c.what;
        ASSERT_TRUE(t->accuracy()) << c.what;
        EXPECT_EQ(t->accuracy()->microseconds(), 1500100) << c.what;
        EXPECT_EQ(t->nonce() == req.nonce(), true) << c.what;
        EXPECT_LT(std::llabs(time::now().unix_seconds() - t->time().unix_seconds()), 300) << c.what << ": genTime is now";
        // the data verified by the token alone
        EXPECT_TRUE(t->verify(bytes("contract.pdf bytes"), o)) << c.what;
        EXPECT_EQ(code(t->verify(bytes("other bytes"), o)), crypto::errc::verification) << c.what;
    }
}

// Requests of OpenSSL's answered by respond(), verified by `openssl ts -verify`
TEST(Tsp, OpensslVerifiesOurResponses) {
    if (openssl().empty()) {
        GTEST_SKIP() << "the OpenSSL 3 command line is the oracle of this test (SGCL_OPENSSL)";
    }
    Dir d;
    Tsa tsa;
    write(d / "ca.pem", pem_of(tsa.ca));
    write(d / "tsa.pem", pem_of(tsa.cert));
    write(d / "data", std::string("the stamped data"));
    struct Case {
        const char* what;
        std::string query;
        tsp::respond_options o;
    };
    const Case cases[] = {
        {"defaults", "-sha256 -cert", {.policy = "1.3.6.1.4.1.99999.1"}},
        {"SHA-512, no nonce", "-sha512 -cert -no_nonce", {.policy = "1.3.6.1.4.1.99999.1"}},
        {"a policy asked", "-sha384 -cert -tspolicy 1.3.6.1.4.1.99999.7", {.policy = "1.3.6.1.4.1.99999.1", .policies = {"1.3.6.1.4.1.99999.7"}}},
        {"accuracy and ordering", "-sha256 -cert", {.policy = "1.3.6.1.4.1.99999.1", .accuracy = duration(std::chrono::milliseconds(1250)), .ordering = true}},
        {"no certificate asked", "-sha256", {.policy = "1.3.6.1.4.1.99999.1"}},
    };
    for (const auto& c : cases) {
        ASSERT_EQ(sh(openssl() + " ts -query -data " + d / "data" + " " + c.query + " -out " + d / "q.der"), 0) << c.what;
        auto resp = value_of(tsp::respond(bytes(read(d / "q.der")), tsa.cert, tsa.key, c.o));
        write(d / "r.der", resp);
        const std::string untrusted = c.query.find("-cert") == std::string::npos ? " -untrusted " + d / "tsa.pem" : "";
        EXPECT_EQ(sh(openssl() + " ts -verify -in " + d / "r.der" + " -queryfile " + d / "q.der" + " -CAfile " + d / "ca.pem" + untrusted), 0) << c.what;
        EXPECT_EQ(sh(openssl() + " ts -verify -in " + d / "r.der" + " -data " + d / "data" + " -CAfile " + d / "ca.pem" + untrusted), 0) << c.what;
        // and here, against the request OpenSSL made
        auto req = tsp::request::parse(bytes(read(d / "q.der")));
        ASSERT_TRUE(req) << c.what;
        auto r = tsp::response::parse(resp);
        ASSERT_TRUE(r) << c.what;
        auto o = tsa.trust();
        o.certificates.push_back(tsa.cert);
        auto t = r->verify(*req, o);
        ASSERT_TRUE(t) << c.what << ": " << message(t);
        if (c.o.accuracy) {
            EXPECT_EQ(t->accuracy()->microseconds(), 1250000);
            EXPECT_TRUE(t->ordering());
        }
    }
    // a rejection OpenSSL reads: SHA-1
    ASSERT_EQ(sh(openssl() + " ts -query -data " + d / "data" + " -sha1 -out " + d / "q.der"), 0);
    write(d / "r.der", value_of(tsp::respond(bytes(read(d / "q.der")), tsa.cert, tsa.key, {.policy = "1.3.6.1.4.1.99999.1"})));
    FILE* f = ::popen((openssl() + " ts -reply -in " + d / "r.der" + " -text < /dev/null 2>&1").c_str(), "r");
    std::string text;
    char buf[512];
    while (size_t n = std::fread(buf, 1, sizeof buf, f)) {
        text.append(buf, n);
    }
    ::pclose(f);
    EXPECT_NE(text.find("Status: Rejected"), std::string::npos) << text;
    EXPECT_NE(text.find("unrecognized or unsupported algorithm identifier"), std::string::npos) << text;
}

// What respond() rejects, as a TimeStampResp, and what it refuses to do
TEST(Tsp, Rejections) {
    Tsa tsa;
    const tsp::respond_options o{.policy = "1.3.6.1.4.1.99999.1"};
    auto reject = [&](const vector<byte>& der) {
        auto r = tsp::response::parse(value_of(tsp::respond(der, tsa.cert, tsa.key, o)));
        EXPECT_TRUE(r);
        EXPECT_EQ(r->status(), tsp::status::rejection);
        EXPECT_FALSE(r->token());
        return r->failure();
    };
    EXPECT_EQ(reject(vector<byte>{byte{1}, byte{2}}), tsp::failure::bad_data_format);
    // SHA-1: badAlg
    auto sha1 = crypto::sha1::of("x");
    const asn1 mi1 = asn1::sequence({asn1::sequence({asn1::object_identifier(asn1::oid("1.3.14.3.2.26")), asn1::null()}),
                                     asn1::octet_string(kept_bytes(span<const byte>(sha1.data(), sha1.size())))});
    auto b1 = asn1::sequence({asn1::integer(1), mi1}).bytes();
    EXPECT_EQ(reject(vector<byte>(b1.data(), b1.data() + b1.size())), tsp::failure::bad_alg);
    // a policy it does not stamp under
    auto unknown = tsp::request(bytes("x"), {.policy = "1.2.3"}).to_der();
    EXPECT_EQ(reject(unknown), tsp::failure::unaccepted_policy);
    // extensions
    auto sha = crypto::sha256::of("x");
    const asn1 mi = asn1::sequence({asn1::sequence({asn1::object_identifier(asn1::oid("2.16.840.1.101.3.4.2.1")), asn1::null()}),
                                    asn1::octet_string(kept_bytes(span<const byte>(sha.data(), sha.size())))});
    const asn1 ext = asn1::implicit_tag(0, asn1::sequence({asn1::sequence({asn1::object_identifier(asn1::oid("1.2.3.4")), asn1::octet_string(kept_bytes(bytes("v")))})}));
    auto b2 = asn1::sequence({asn1::integer(1), mi, ext}).bytes();
    EXPECT_EQ(reject(vector<byte>(b2.data(), b2.data() + b2.size())), tsp::failure::unaccepted_extension);
    // a version other than 1, a digest of another length
    auto b3 = asn1::sequence({asn1::integer(2), mi}).bytes();
    EXPECT_EQ(reject(vector<byte>(b3.data(), b3.data() + b3.size())), tsp::failure::bad_data_format);
    const asn1 short_mi = asn1::sequence({asn1::sequence({asn1::object_identifier(asn1::oid("2.16.840.1.101.3.4.2.1")), asn1::null()}),
                                          asn1::octet_string(kept_bytes(span<const byte>(sha.data(), 31)))});
    auto b4 = asn1::sequence({asn1::integer(1), short_mi}).bytes();
    EXPECT_EQ(reject(vector<byte>(b4.data(), b4.data() + b4.size())), tsp::failure::bad_data_format);
    // a rejection verified: errc::verification, the failure named
    tsp::request req(bytes("x"), {.policy = "1.2.3"});
    auto r = tsp::response::parse(value_of(tsp::respond(req.to_der(), tsa.cert, tsa.key, o)));
    auto v = r->verify(req, tsa.trust());
    EXPECT_EQ(code(v), crypto::errc::verification);
    EXPECT_NE(message(v).find("unacceptedPolicy"), std::string::npos) << message(v);
    // the contract: no policy, a key not the certificate's, a TSA without its usage
    tsp::request good(bytes("x"));
    EXPECT_THROW(value_of(tsp::respond(good.to_der(), tsa.cert, tsa.key, {})), std::invalid_argument);
    auto other = crypto::p256::private_key::generate();
    EXPECT_THROW(value_of(tsp::respond(good.to_der(), tsa.cert, other, o)), std::invalid_argument);
    auto plain = value_of(x509::create_certificate({.common_name = "no usage"}, tsa.key.public_key().to_pkix_der(), tsa.ca, tsa.ca_key));
    EXPECT_THROW(value_of(tsp::respond(good.to_der(), plain, tsa.key, o)), std::invalid_argument);
    auto not_critical = value_of(x509::create_certificate({.common_name = "eku", .ext_key_usages = {x509::ext_key_usage::time_stamping}},
                                                 tsa.key.public_key().to_pkix_der(), tsa.ca, tsa.ca_key));
    EXPECT_THROW(value_of(tsp::respond(good.to_der(), not_critical, tsa.key, o)), std::invalid_argument);
}

namespace {
    // A token of the TSA for the data, with what a test changes in it
    vector<byte> token_of(const Tsa& tsa, const std::string& data, tsp::request_options ro = {}) {
        tsp::request req(bytes(data), ro);
        auto r = tsp::response::parse(value_of(tsp::respond(req.to_der(), tsa.cert, tsa.key, {.policy = "1.3.6.1.4.1.99999.1"})));
        auto raw = r->token()->raw();
        return vector<byte>(raw.data(), raw.data() + raw.size());
    }
}

// What a verifier must catch
TEST(Tsp, Tampering) {
    Tsa tsa;
    tsp::request req(bytes("data"));
    auto der = value_of(tsp::respond(req.to_der(), tsa.cert, tsa.key, {.policy = "1.3.6.1.4.1.99999.1"}));
    auto resp = tsp::response::parse(der);
    ASSERT_TRUE(resp->verify(req, tsa.trust()));
    // another request: the imprint, the nonce
    tsp::request other(bytes("other"));
    EXPECT_EQ(code(resp->verify(other, tsa.trust())), crypto::errc::verification);
    auto same_data = tsp::request::of_digest(crypto::hash_id::sha256, req.digest());
    auto nonce = resp->verify(same_data, tsa.trust());
    EXPECT_EQ(code(nonce), crypto::errc::verification);
    EXPECT_NE(message(nonce).find("nonce"), std::string::npos) << message(nonce);
    // a policy asked, another given
    tsp::request asks(bytes("data"), {.policy = "1.3.6.1.4.1.99999.2"});
    auto granted = tsp::response::parse(value_of(tsp::respond(asks.to_der(), tsa.cert, tsa.key, {.policy = "1.3.6.1.4.1.99999.1", .policies = {"1.3.6.1.4.1.99999.2"}})));
    EXPECT_TRUE(granted->verify(asks, tsa.trust()));
    // a byte of the signature changed: the last byte of the token is the signature's
    auto t = token_of(tsa, "data");
    t[t.size() - 1] ^= byte{1};
    auto bad = tsp::token::parse(t);
    ASSERT_TRUE(bad);
    EXPECT_EQ(code(bad->verify(bytes("data"), tsa.trust())), crypto::errc::verification);
    // the certificate swapped for another of the same name and key holder's CA: the ESSCertIDv2 does not name it
    auto key2 = crypto::p256::private_key::generate();
    auto impostor = value_of(x509::create_certificate(
        {.serial_number = tsa.cert.serial_number(), .common_name = "Test TSA", .ext_key_usages = {x509::ext_key_usage::time_stamping}, .critical_ext_key_usage = true},
        tsa.key.public_key().to_pkix_der(), tsa.ca, tsa.ca_key));
    auto plain_token = token_of(tsa, "data", {.certificate = false});
    auto tok = tsp::token::parse(plain_token);
    ASSERT_TRUE(tok);
    auto o = tsa.trust();
    o.certificates.push_back(impostor);
    auto swapped = tok->verify(bytes("data"), o);
    EXPECT_EQ(code(swapped), crypto::errc::verification);
    EXPECT_NE(message(swapped).find("signing certificate"), std::string::npos) << message(swapped);
    o.certificates.clear();
    o.certificates.push_back(tsa.cert);
    EXPECT_TRUE(tok->verify(bytes("data"), o));
    // no certificate at all
    EXPECT_EQ(code(tok->verify(bytes("data"), tsa.trust())), crypto::errc::verification);
    // a chain to another root
    tsp::verify_options foreign;
    foreign.chain.roots = x509::certificate_pool();
    foreign.chain.roots->add(value_of(x509::create_certificate({.common_name = "Other CA", .is_ca = true}, key2)));
    EXPECT_EQ(code(tsp::token::parse(token_of(tsa, "data"))->verify(bytes("data"), foreign)), crypto::errc::verification);
}

// The time of a token is its genTime, and the chain is checked then: a TSA
// certificate expired today verifies at the token's time
TEST(Tsp, TheChainAtGenTime) {
    Tsa tsa;
    auto old = value_of(x509::create_certificate({.common_name = "Old TSA", .not_before = time::now() - duration(std::chrono::hours(24 * 30)),
                                         .not_after = time::now() - duration(std::chrono::hours(24)), .ext_key_usages = {x509::ext_key_usage::time_stamping},
                                         .critical_ext_key_usage = true},
                                        tsa.key.public_key().to_pkix_der(), tsa.ca, tsa.ca_key));
    tsp::request req(bytes("then"));
    const auto when = time::now() - duration(std::chrono::hours(24 * 2));
    auto r = tsp::response::parse(value_of(tsp::respond(req.to_der(), old, tsa.key, {.policy = "1.3.6.1.4.1.99999.1", .time = when})));
    auto t = r->verify(req, tsa.trust());
    ASSERT_TRUE(t) << message(t);
    EXPECT_EQ(t->time().unix_seconds(), when.unix_seconds());
    // checked now instead: expired
    auto now = tsa.trust();
    now.chain.time = time::now();
    EXPECT_EQ(code(r->verify(req, now)), crypto::errc::verification);
}

// The request at its boundaries
TEST(Tsp, Requests) {
    tsp::request r(bytes(""));
    EXPECT_EQ(r.hash(), crypto::hash_id::sha256);
    EXPECT_EQ(r.digest().size(), 32u);
    EXPECT_EQ(r.nonce().size(), 8u);
    EXPECT_TRUE(r.certificate_requested());
    EXPECT_TRUE(r.policy().empty());
    auto back = tsp::request::parse(r.to_der());
    ASSERT_TRUE(back);
    EXPECT_EQ(back->digest(), r.digest());
    EXPECT_EQ(back->nonce(), r.nonce());
    EXPECT_TRUE(back->certificate_requested());
    tsp::request plain(bytes("x"), {.hash = crypto::hash_id::sha512, .policy = "1.2.3", .nonce = false, .certificate = false});
    auto p = tsp::request::parse(plain.to_der());
    ASSERT_TRUE(p);
    EXPECT_EQ(p->hash(), crypto::hash_id::sha512);
    EXPECT_EQ(p->policy(), "1.2.3");
    EXPECT_TRUE(p->nonce().empty());
    EXPECT_FALSE(p->certificate_requested());
    EXPECT_THROW(tsp::request(bytes("x"), {.hash = crypto::hash_id::sha1}), std::invalid_argument);
    EXPECT_THROW(tsp::request::of_digest(crypto::hash_id::sha256, bytes("short")), std::invalid_argument);
    EXPECT_THROW(tsp::request(bytes("x"), {.policy = "not an oid"}), std::invalid_argument);
    EXPECT_EQ(code(tsp::request::parse(bytes("junk"))), crypto::errc::malformed);
    EXPECT_EQ(code(tsp::request::parse(slice<const byte>())), crypto::errc::malformed);
    EXPECT_EQ(code(tsp::token::parse(bytes("junk"))), crypto::errc::malformed);
    EXPECT_EQ(code(tsp::response::parse(bytes("junk"))), crypto::errc::malformed);
    // a CMS SignedData of data is not a token
    Tsa tsa;
    auto signed_data = value_of(crypto::cms::sign(bytes("x"), tsa.cert, tsa.key));
    EXPECT_EQ(code(tsp::token::parse(signed_data)), crypto::errc::malformed);
}

// The local stamper: a task of a token
TEST(Tsp, LocalStamper) {
    Tsa tsa;
    auto stamp = tsp::local_stamper(tsa.cert, tsa.key, {.policy = "1.3.6.1.4.1.99999.1"});
    tsp::request req(bytes("stamped"));
    auto t = stamp(req).wait();
    ASSERT_TRUE(t) << message(t);
    EXPECT_TRUE(t->verify(bytes("stamped"), tsa.trust()));
    auto refused = tsp::local_stamper(tsa.cert, tsa.key, {.policy = "1.3.6.1.4.1.99999.1"})(tsp::request(bytes("x"), {.policy = "2.999.1"})).wait();
    EXPECT_EQ(code(refused), crypto::errc::verification);
}

namespace {
    // A token of the TSA whose TSTInfo carries the Accuracy given, signed as
    // respond() signs (detail/signed_data.h): what a crafted token holds
    vector<byte> token_with_accuracy(const Tsa& tsa, const asn1& accuracy) {
        namespace cms = sgcl::crypto::detail::cms;
        auto sha = crypto::sha256::of("data");
        const asn1 imprint = asn1::sequence({asn1::sequence({asn1::object_identifier(asn1::oid("2.16.840.1.101.3.4.2.1")), asn1::null()}),
                                             asn1::octet_string(kept_bytes(span<const byte>(sha.data(), sha.size())))});
        const asn1 tst = asn1::sequence({asn1::integer(1), asn1::object_identifier(asn1::oid("1.3.6.1.4.1.99999.1")), imprint, asn1::integer(5),
                                         asn1::generalized_time(time::now()), accuracy});
        const auto content = tst.bytes();
        const x509::signing_key key(tsa.key);
        const x509::detail::SignerUse use(key);
        cms::SignerInput in;
        in.signer = &tsa.cert;
        in.use = &use;
        in.hash = crypto::hash_id::sha256;
        in.content_type = cms::ct_tst_info;
        in.content_digest = cms::digest_of_bytes(in.hash, content);
        in.more.push_back(cms::signing_certificate_v2(tsa.cert, crypto::hash_id::sha256));
        auto signer = *cms::make_signer_info(in);
        return cms::make_signed_data(cms::ct_tst_info, &content, {in.hash}, {*asn1::parse(tsa.cert.raw(), asn1::ber)}, {}, {signer.signer_info});
    }
}

// Accuracy ::= SEQUENCE { seconds INTEGER OPTIONAL, millis [0] INTEGER
// (1..999) OPTIONAL, micros [1] INTEGER (1..999) OPTIONAL } (RFC 3161
// §2.4.2): each field once, in that order. Nine seconds fields of 2^40 were
// summed into an int64_t before (2^40 * 10^6 * 9 > 2^63: signed overflow, the
// review of c1-g13's C2) and the token read; now it is malformed, as is a
// field repeated or out of order. One of each reads, the sum exact
TEST(Tsp, AccuracyFieldsOnceInOrder) {
    Tsa tsa;
    const int64_t big = int64_t(1) << 40;
    auto milli = [](int64_t v) { return asn1::implicit_tag(0, asn1::integer(v)); };
    auto micro = [](int64_t v) { return asn1::implicit_tag(1, asn1::integer(v)); };
    vector<asn1> nine;
    for (int i = 0; i < 9; ++i) {
        nine.push_back(asn1::integer(big));
    }
    EXPECT_EQ(code(tsp::token::parse(token_with_accuracy(tsa, asn1::sequence(nine)))), crypto::errc::malformed);
    EXPECT_EQ(code(tsp::token::parse(token_with_accuracy(tsa, asn1::sequence({asn1::integer(1), asn1::integer(2)})))), crypto::errc::malformed);
    EXPECT_EQ(code(tsp::token::parse(token_with_accuracy(tsa, asn1::sequence({milli(1), milli(2)})))), crypto::errc::malformed);
    EXPECT_EQ(code(tsp::token::parse(token_with_accuracy(tsa, asn1::sequence({micro(1), milli(2)})))), crypto::errc::malformed);
    EXPECT_EQ(code(tsp::token::parse(token_with_accuracy(tsa, asn1::sequence({milli(1), asn1::integer(2)})))), crypto::errc::malformed);
    // one of each, the sum exact: 10^9 s + 999 ms + 999 µs (within duration's
    // range of ±2^63 ns; the 2^40 s the reader takes at most saturates there,
    // as a duration does)
    auto t = tsp::token::parse(token_with_accuracy(tsa, asn1::sequence({asn1::integer(1000000000), milli(999), micro(999)})));
    ASSERT_TRUE(t) << message(t);
    ASSERT_TRUE(t->accuracy());
    EXPECT_EQ(t->accuracy()->microseconds(), int64_t(1000000000) * 1000000 + 999999);
    EXPECT_TRUE(tsp::token::parse(token_with_accuracy(tsa, asn1::sequence({asn1::integer(big), milli(999), micro(999)}))));
    EXPECT_EQ(code(tsp::token::parse(token_with_accuracy(tsa, asn1::sequence({asn1::integer(big + 1)})))), crypto::errc::malformed);
    auto empty = tsp::token::parse(token_with_accuracy(tsa, asn1::sequence(vector<asn1>{})));
    ASSERT_TRUE(empty) << message(empty);
    EXPECT_EQ(empty->accuracy()->microseconds(), 0);
    auto micros_alone = tsp::token::parse(token_with_accuracy(tsa, asn1::sequence({micro(7)})));
    ASSERT_TRUE(micros_alone);
    EXPECT_EQ(micros_alone->accuracy()->microseconds(), 7);
    EXPECT_TRUE(micros_alone->verify(bytes("data"), tsa.trust()));   // the token is a real one
}
