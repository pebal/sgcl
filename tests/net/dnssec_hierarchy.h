//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A signed DNS hierarchy for the DNSSEC tests, made by BIND's own tools
// (dnssec-keygen, dnssec-signzone, dnssec-dsfromkey) in a temporary directory
// and served by named on the loopback (tests/net/bind_named.h):
//
//   .          ECDSAP256SHA256, NSEC        the trust anchor: its KSK's DS
//   test.      RSASHA256 (2048/1024), NSEC  delegates a, b, c, e, f, g, h, t
//   a.test.    ED25519, NSEC                A, AAAA, CNAME chain, wildcard *.w, DNAME sub -> c.test., TLSA, TXT
//   b.test.    unsigned                     no DS in test.: insecure
//   c.test.    ECDSAP256SHA256, NSEC3       A, an empty non-terminal (er.x), wildcard *.w
//   e.test.    ECDSAP384SHA384, NSEC        A
//   f.test.    ED25519, signatures expired  bogus
//   g.test.    RSASHA512, NSEC              A
//   h.test.    ECDSAP256SHA256, NSEC3 opt-out, delegating ins.h.test. unsigned
//   t.test.    ED25519, www's RRSIG changed bogus
//
// The questions' verdicts are delv's (BIND's validator: "fully validated",
// "unsigned answer", a failure of the validation) over the same server and
// anchor, read from delv's own words alone (delv_verdict): a run of delv
// that got no answer to judge ("resolution failed: address in use",
// "failure", a server's SERVFAIL) gives no verdict, never "bogus". delv
// sends from a source port the test chose free (-b 127.0.0.1#port), not
// from a random port of its own, which another process may hold: on
// 2026-12-15 a process holding 10 000 of the 16 384 ephemeral UDP ports
// made about a quarter of delv's runs fail to bind ("address in use"),
// read then as "bogus" against net::dns's "secure" (DESIGN 1666).
#pragma once

#include <tests/net/bind_named.h>

#include <algorithm>
#include <string>
#include <vector>

namespace dnssec_test {
    inline const char* BuildScript = R"SH(set -e
key() { dnssec-keygen -q -a "$2" $3 -n ZONE "$1" > /dev/null; }
soa() { printf '@ 300 IN SOA ns.test. admin.test. 1 3600 600 86400 300\n@ 300 IN NS ns.test.\n' > "db.$1"; }
leaf() { # zone, algorithm, signzone options, records
  soa "$1"; printf '%b' "$4" >> "db.$1"
  key "$1" "$2" "-f KSK"; key "$1" "$2" ""
  cat K"$1".+*.key >> "db.$1"
  dnssec-signzone -q -S -O full $3 -o "$1" "db.$1" > /dev/null 2>&1
}
leaf a.test ED25519 "" 'www 300 IN A 192.0.2.1\nwww 300 IN AAAA 2001:db8::1\nalias 300 IN CNAME www\nchain 300 IN CNAME alias\nout 300 IN CNAME www.e.test.\nunsigned 300 IN CNAME www.b.test.\n*.w 300 IN A 192.0.2.99\n*.w 300 IN TXT "wild"\nsub 300 IN DNAME c.test.\n_443._tcp.www 300 IN TLSA 3 1 1 0000000000000000000000000000000000000000000000000000000000000000\n_25._tcp.www 300 IN TLSA 9 1 1 0000\ntxt 300 IN TXT "hello"\n'
leaf c.test ECDSAP256SHA256 "-3 -" 'www 300 IN A 192.0.2.3\ndeep.er.x 300 IN A 192.0.2.4\n*.w 300 IN A 192.0.2.98\n'
leaf e.test ECDSAP384SHA384 "" 'www 300 IN A 192.0.2.5\n'
leaf f.test ED25519 "-P -s 20200101000000 -e 20200201000000" 'www 300 IN A 192.0.2.6\n'
leaf g.test RSASHA512 "" 'www 300 IN A 192.0.2.7\n'
leaf h.test ECDSAP256SHA256 "-3 - -A" 'www 300 IN A 192.0.2.8\nins 300 IN NS ns.test.\n'
leaf t.test ED25519 "" 'www 300 IN A 192.0.2.9\n'
# t.test: the first character of www's RRSIG's signature changed
awk 'BEGIN{d=0} /^www\.t\.test\..*RRSIG[ \t]+A / && !d {c=$NF; f=substr(c,1,1); r=(f=="A")?"B":"A"; sub(/[^ \t]+$/, r substr(c,2)); d=1} {print}' db.t.test.signed > t.tmp
mv t.tmp db.t.test.signed
soa b.test; printf 'www 300 IN A 192.0.2.2\n' >> db.b.test
soa ins.h.test; printf 'www 300 IN A 192.0.2.80\n' >> db.ins.h.test
soa test; printf 'ns 300 IN A 127.0.0.1\nwww 300 IN A 192.0.2.10\n' >> db.test
for z in a b c e f g h t; do printf '%s 300 IN NS ns.test.\n' "$z" >> db.test; done
cat dsset-a.test. dsset-c.test. dsset-e.test. dsset-f.test. dsset-g.test. dsset-h.test. dsset-t.test. >> db.test
key test RSASHA256 "-b 2048 -f KSK"; key test RSASHA256 "-b 1024"
cat Ktest.+*.key >> db.test
dnssec-signzone -q -S -O full -o test db.test > /dev/null 2>&1
printf '@ 300 IN SOA ns.test. admin.test. 1 3600 600 86400 300\n@ 300 IN NS ns.test.\ntest 300 IN NS ns.test.\nns.test 300 IN A 127.0.0.1\n' > db.root
cat dsset-test. >> db.root
dnssec-keygen -q -a ECDSAP256SHA256 -f KSK -n ZONE . > rootksk
key . ECDSAP256SHA256 ""
cat K.+*.key >> db.root
dnssec-signzone -q -S -O full -o . db.root > /dev/null 2>&1
dnssec-dsfromkey "$(cat rootksk).key" > root.ds
)SH";

    inline const char* Zones = R"(zone "." { type primary; file "db.root.signed"; };
zone "test" { type primary; file "db.test.signed"; };
zone "a.test" { type primary; file "db.a.test.signed"; };
zone "b.test" { type primary; file "db.b.test"; };
zone "c.test" { type primary; file "db.c.test.signed"; };
zone "e.test" { type primary; file "db.e.test.signed"; };
zone "f.test" { type primary; file "db.f.test.signed"; };
zone "g.test" { type primary; file "db.g.test.signed"; };
zone "h.test" { type primary; file "db.h.test.signed"; };
zone "ins.h.test" { type primary; file "db.ins.h.test"; };
zone "t.test" { type primary; file "db.t.test.signed"; };
)";

    // The hierarchy built in a directory: false when a tool is missing or fails
    inline bool build(const std::filesystem::path& dir) {
        if (!bind_test::have("dnssec-keygen") || !bind_test::have("dnssec-signzone") || !bind_test::have("named")) {
            return false;
        }
        std::ofstream(dir / "build.sh") << BuildScript;
        const std::string out = bind_test::run("cd '" + dir.string() + "' && sh build.sh");
        return std::filesystem::exists(dir / "root.ds") && std::filesystem::exists(dir / "db.t.test.signed");
    }

    // The root's DS ("." IN DS tag alg digest-type digest) as dnssec-dsfromkey printed it
    inline std::string root_ds(const std::filesystem::path& dir) {
        std::ifstream in(dir / "root.ds");
        std::string line;
        std::getline(in, line);
        return line;
    }

    // named over the hierarchy (its zones read from the directory)
    inline std::unique_ptr<bind_test::named> serve(const std::filesystem::path& dir, const std::string& zones = Zones) {
        std::vector<std::pair<std::string, std::string>> none;
        std::string conf = zones;
        // the zone files are in `dir`: named's directory is its own, so the paths are made absolute
        std::string abs;
        size_t at = 0;
        while (true) {
            const size_t f = conf.find("file \"", at);
            if (f == std::string::npos) {
                abs += conf.substr(at);
                break;
            }
            abs += conf.substr(at, f + 6 - at) + dir.string() + "/";
            at = f + 6;
        }
        return std::make_unique<bind_test::named>(abs, none, "minimal-responses no;");
    }

    // n loopback ports free for UDP and TCP at the moment of asking, each a
    // different one (empty when the system gives none)
    inline std::vector<int> free_ports(size_t n) {
        std::vector<int> ports;
        for (int tries = 0; ports.size() < n && tries < 100; ++tries) {
            const int p = bind_test::free_port();
            if (p != 0 && std::find(ports.begin(), ports.end(), p) == ports.end()) {
                ports.push_back(p);
            }
        }
        return ports.size() == n ? ports : std::vector<int>();
    }

    // delv's verdict in its own words (its output, stdout and stderr), ""
    // where they state none. The words, as delv 9.20 prints them over the
    // hierarchy:
    //   "; fully validated"                       secure (a negative answer's
    //                                             "; negative response, fully validated" too)
    //   "; unsigned answer"                       insecure (a negative answer's
    //                                             "; negative response, unsigned answer" too)
    //   ";; resolution failed: broken trust chain"
    //   ";; resolution failed: RRSIG failed to verify"
    //                                             bogus: the validation's failures the
    //                                             hierarchy's bogus zones meet (f.test's
    //                                             expired keys, t.test's changed RRSIG)
    //   ";; resolution failed: ncache nxdomain"   a negative answer (nxrrset too): its
    //                                             verdict is in the lines before it
    // Any other failure ("address in use" when its source port is taken,
    // "failure" when the server refuses or answers SERVFAIL, a time out) is
    // no verdict: delv got no answer to judge. A failure of the validation
    // not listed here reads as none too, and the test then shows delv's
    // words: the list grows with the hierarchy, never by a guess.
    inline std::string delv_verdict(const std::string& out) {
        const std::string failed_at = "resolution failed: ";
        const size_t failed = out.find(failed_at);
        if (failed != std::string::npos) {
            const std::string why = out.substr(failed + failed_at.size(), out.find('\n', failed) - failed - failed_at.size());
            if (why.rfind("ncache ", 0) != 0) {
                return why == "broken trust chain" || why == "RRSIG failed to verify" ? "bogus" : "";
            }
        }
        // an unsigned part of the chain makes the answer insecure, whatever delv says of the others
        if (out.find("unsigned answer") != std::string::npos) {
            return "insecure";
        }
        if (out.find("fully validated") != std::string::npos) {
            return "secure";
        }
        return "";
    }

    // delv's verdict of a question: "secure", "insecure", "bogus", or "no
    // verdict: <delv's words>" when they state none. delv sends from
    // `source_port` on the loopback (a free one when 0) and from no other
    // port: its resolver otherwise binds random ports, and one another
    // process holds fails the run
    inline std::string delv(const bind_test::named& n, const std::filesystem::path& dir, const std::string& name, const std::string& type, int source_port = 0) {
        const std::string ds = root_ds(dir);
        // ". IN DS 59429 13 2 HEX" -> the anchor file of delv -a
        std::vector<std::string> w;
        {
            std::string cur;
            for (char c : ds) {
                if (c == ' ' || c == '\t') {
                    if (!cur.empty()) {
                        w.push_back(cur);
                    }
                    cur.clear();
                } else {
                    cur += c;
                }
            }
            if (!cur.empty()) {
                w.push_back(cur);
            }
        }
        if (w.size() < 7) {
            return "no anchor";
        }
        std::ofstream(dir / "anchors.conf") << "trust-anchors { \".\" static-ds " << w[3] << " " << w[4] << " " << w[5] << " \"" << w[6] << "\"; };\n";
        const int from = source_port != 0 ? source_port : bind_test::free_port();
        if (from == 0) {
            return "no verdict: no free source port for delv";
        }
        const std::string out = bind_test::run("delv @127.0.0.1 -p " + std::to_string(n.port()) + " -b 127.0.0.1#" + std::to_string(from) + " -a '" +
                                               (dir / "anchors.conf").string() + "' +root=. " + name + " " + type);
        const std::string verdict = delv_verdict(out);
        return verdict.empty() ? "no verdict: " + out : verdict;
    }
}
