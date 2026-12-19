//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// smtp::deliver with DANE (RFC 7672) over the loopback: a hierarchy signed
// by BIND's tools (root, test., and under it m.test. whose first exchanger's
// TLSA record does not match the server and whose second's does, n.test.
// whose only exchanger's does not, u.test. unsigned, x.test. with every
// signature expired), served by named; the exchangers are one smtp::server
// with STARTTLS. What must hold: a secure TLSA is enforced (the wrong one's
// exchanger skipped, the next taken; none left: a temporary failure, never
// clear text), an insecure domain delivered as before (its exchanger
// "localhost.", which the system's resolver knows), a bogus MX deferred;
// and, with a second exchanger that offers no STARTTLS, RFC 7672 §2.2: a
// secure TLSA RRset whose records are all unusable (w.test.'s exchanger
// localhost., a signed zone here, TLSA usage 9) still makes TLS mandatory
// (never delivered in clear text), while the insecure u.test. is delivered
// to it as before.
// Skipped where BIND is not installed.
#include <tests/types.h>
#include <tests/net/bind_named.h>
#include <tests/net/smtp_common.h>
#include <sgcl/net/dns_server.h>
#include <sgcl/net/net.h>

#include <string>

namespace {
    using sgcl::net::dns;
    using namespace smtp_test;

    std::string hexs(const vector<byte>& v) {
        static const char d[] = "0123456789abcdef";
        std::string s;
        for (auto b : v) {
            s += d[unsigned(b) >> 4];
            s += d[unsigned(b) & 15];
        }
        return s;
    }

    // The zones (port and the matching digest put in), signed; false when a tool is missing
    bool build(const std::filesystem::path& dir, uint16_t port, const std::string& good, const std::string& bad, uint16_t plain_port) {
        if (!bind_test::have("dnssec-signzone") || !bind_test::have("named")) {
            return false;
        }
        const std::string p = std::to_string(port);
        std::string script = R"SH(set -e
key() { dnssec-keygen -q -a "$2" $3 -n ZONE "$1" > /dev/null; }
soa() { printf '@ 300 IN SOA ns.test. admin.test. 1 3600 600 86400 300\n@ 300 IN NS ns.test.\n' > "db.$1"; }
leaf() { soa "$1"; printf '%b' "$3" >> "db.$1"; key "$1" ED25519 "-f KSK"; key "$1" ED25519 ""; cat K"$1".+*.key >> "db.$1"; dnssec-signzone -q -S -O full $2 -o "$1" "db.$1" > /dev/null 2>&1; }
leaf m.test "" '@ 300 IN MX 10 mx1\n@ 300 IN MX 20 mx2\nmx1 300 IN A 127.0.0.1\nmx2 300 IN A 127.0.0.1\n_PORT._tcp.mx1 300 IN TLSA 3 1 1 BAD\n_PORT._tcp.mx2 300 IN TLSA 3 1 1 GOOD\n'
leaf n.test "" '@ 300 IN MX 10 mx1\nmx1 300 IN A 127.0.0.1\n_PORT._tcp.mx1 300 IN TLSA 3 1 1 BAD\n'
leaf x.test "-P -s 20200101000000 -e 20200201000000" '@ 300 IN MX 10 mx1\nmx1 300 IN A 127.0.0.1\n'
leaf w.test "" '@ 300 IN MX 10 localhost.\n'
leaf localhost "" '@ 300 IN A 127.0.0.1\n_PLAIN._tcp 300 IN TLSA 9 1 1 0000\n'
soa u.test; printf '@ 300 IN MX 10 localhost.\n' >> db.u.test
soa test; printf 'ns 300 IN A 127.0.0.1\nm 300 IN NS ns\nn 300 IN NS ns\nu 300 IN NS ns\nx 300 IN NS ns\nw 300 IN NS ns\n' >> db.test
cat dsset-m.test. dsset-n.test. dsset-x.test. dsset-w.test. >> db.test
key test ED25519 "-f KSK"; key test ED25519 ""; cat Ktest.+*.key >> db.test
dnssec-signzone -q -S -O full -o test db.test > /dev/null 2>&1
printf '@ 300 IN SOA ns.test. admin.test. 1 3600 600 86400 300\n@ 300 IN NS ns.test.\ntest 300 IN NS ns.test.\nns.test 300 IN A 127.0.0.1\nlocalhost 300 IN NS ns.test.\n' > db.root
cat dsset-test. dsset-localhost. >> db.root
dnssec-keygen -q -a ED25519 -f KSK -n ZONE . > rootksk; key . ED25519 ""; cat K.+*.key >> db.root
dnssec-signzone -q -S -O full -o . db.root > /dev/null 2>&1
dnssec-dsfromkey "$(cat rootksk).key" > root.ds
)SH";
        for (auto [from, to] : {std::pair<std::string, std::string>("PLAIN", std::to_string(plain_port)), {"PORT", p}, {"GOOD", good}, {"BAD", bad}}) {
            for (size_t at = script.find(from); at != std::string::npos; at = script.find(from, at + to.size())) {
                script.replace(at, from.size(), to);
            }
        }
        std::ofstream(dir / "build.sh") << script;
        bind_test::run("cd '" + dir.string() + "' && sh build.sh");
        return std::filesystem::exists(dir / "root.ds");
    }
}

TEST(SmtpDane, Delivery) {
    // both loopbacks: u.test.'s and w.test.'s exchanger localhost. is
    // resolved by the system's resolver, ::1 first (DESIGN 1482)
    Running r;
    r.srv.starttls = serving();
    r.start(true, false, true);
    Running cleartext;   // an exchanger that offers no STARTTLS
    cleartext.start(true, false, true);
    auto leaf = crypto::x509::certificate::from_pem(sgcl::string(slurp(testdata() + "ecdsa.pem"))).value();
    auto other = crypto::x509::certificate::from_pem(sgcl::string(slurp(testdata() + "ca.pem"))).value();
    sgcl_test::TempDir dir("smtp-dane");
    if (!build(dir.path(), r.port, hexs(dns::tlsa::of(leaf).data), hexs(dns::tlsa::of(other).data), cleartext.port)) {
        r.stop();
        cleartext.stop();
        GTEST_SKIP() << "no BIND tools";
    }
    std::string zones;
    for (const char* z : {"m.test", "n.test", "x.test", "w.test", "localhost", "test"}) {
        zones += std::string("zone \"") + z + "\" { type primary; file \"" + (dir.path() / ("db." + std::string(z) + ".signed")).string() + "\"; };\n";
    }
    zones += "zone \"u.test\" { type primary; file \"" + (dir.path() / "db.u.test").string() + "\"; };\n";
    zones += "zone \".\" { type primary; file \"" + (dir.path() / "db.root.signed").string() + "\"; };\n";
    bind_test::named named(zones, {});
    ASSERT_TRUE(named) << named.log();
    std::ifstream ds_in(dir.path() / "root.ds");
    std::string ds;
    std::getline(ds_in, ds);
    dns::validator::options vo;
    vo.trust_anchors = {dns::record::parse(sgcl::string(ds)).value()};
    smtp::options o;
    o.dns.servers = {sgcl::string(named.address())};
    o.dns.timeout = 10 * second;
    o.dns.validator = dns::validator(vo);
    o.port = r.port;
    o.mta_sts = false;
    // m.test.: mx1's TLSA does not match (skipped), mx2's does: delivered over TLS matched to it
    encoding::email m("a@sender.test", {"x@m.test"}, "dane", "hi");
    auto got = smtp::deliver(m, o);
    ASSERT_TRUE(got) << str(got.error().message()) << " " << str(got.error().path());
    EXPECT_EQ(r.taken->size(), 1u);
    // n.test.: the only exchanger's TLSA does not match: not delivered, and never in clear text
    encoding::email n("a@sender.test", {"x@n.test"}, "dane", "hi");
    auto none = smtp::deliver(n, o);
    ASSERT_FALSE(none);
    EXPECT_EQ(r.taken->size(), 1u);
    // u.test.: no DNSSEC: delivered as before (opportunistic TLS)
    encoding::email u("a@sender.test", {"x@u.test"}, "dane", "hi");
    auto plain = smtp::deliver(u, o);
    ASSERT_TRUE(plain) << str(plain.error().message());
    EXPECT_EQ(r.taken->size(), 2u);
    // x.test.: the MX bogus: deferred
    encoding::email x("a@sender.test", {"x@x.test"}, "dane", "hi");
    auto bogus = smtp::deliver(x, o);
    ASSERT_FALSE(bogus);
    EXPECT_EQ(bogus.error().code(), sgcl::net::errc::dnssec_bogus);
    EXPECT_EQ(r.taken->size(), 2u);
    // the exchanger without STARTTLS: u.test.'s insecure MX goes as without DANE (opportunistic: clear text);
    // w.test.'s exchanger has a secure, non-empty TLSA RRset whose one record is unusable (usage 9, RFC 7671
    // §4.1): TLS mandatory (RFC 7672 §2.2), so never in clear text
    smtp::options po = o;
    po.port = cleartext.port;
    encoding::email v("a@sender.test", {"x@u.test"}, "dane", "hi");
    auto clear = smtp::deliver(v, po);
    ASSERT_TRUE(clear) << str(clear.error().message()) << " " << str(clear.error().path());
    EXPECT_EQ(cleartext.taken->size(), 1u);
    encoding::email w("a@sender.test", {"x@w.test"}, "dane", "hi");
    auto unusable = smtp::deliver(w, po);
    EXPECT_FALSE(unusable) << "delivered in clear text to an exchanger whose secure TLSA RRset makes TLS mandatory";
    EXPECT_EQ(cleartext.taken->size(), 1u);
    cleartext.stop();
    r.stop();
}
