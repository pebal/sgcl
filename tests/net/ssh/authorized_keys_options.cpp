//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// authorized_keys' options as sshd(8)'s parser reads them (DESIGN 1485):
// names without case, and a line whose options sshd refuses lets no one in.
// On 5725e452a `FROM="10.1.1.1"` and `fron="10.1.1.1"` (a misspelt
// restriction) were kept and ignored, so allows() let the key in from any
// address, where sshd enforces the first and refuses the line for the
// second. On 0d87652a3 the names were read but not the line's forms:
// `FROM="127.0.0.1",from="10.1.1.1"` (two from=), principals= on a plain
// key's line, two expiry-times of which one has passed, `command` with no
// value and `no-pty="x"` let the key in, where sshd refuses each line ("bad
// key options" in its log), and so did the values it does not read. The
// expected answers are sshd's: OpenSSH_10.2p1 /usr/sbin/sshd, the line as
// its AuthorizedKeysFile, /usr/bin/ssh logging in from 127.0.0.1 with the
// tests' ed25519 key (a cert-authority line: of the tests' CA, the key with
// its certificate, principals alice and admin), in the differential test
// below.
#include <tests/net/ssh/helpers.h>

#include <sgcl/net/ip.h>
#include <sgcl/net/ssh/authorized_keys.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace sgcl;
using namespace sgcl_ssh_test;
namespace ssh = sgcl::net::ssh;

namespace {
    struct Row {
        const char* options;   // in front of the key; empty: none
        bool allowed;          // sshd's answer for a login from 127.0.0.1
        bool authority = false;   // a cert-authority line of the CA, the login by the certificate
    };

    // The rows: sshd's answers, held below against the daemon itself
    const std::vector<Row> rows = {
        {"", true},
        {"from=\"127.0.0.1\"", true},
        {"FROM=\"127.0.0.1\"", true},
        {"from=\"10.1.1.1\"", false},
        {"FROM=\"10.1.1.1\"", false},                  // the name without case: enforced
        {"From=\"10.1.1.1\"", false},
        {"fron=\"10.1.1.1\"", false},                  // a misspelt from: sshd refuses the line
        {"frobnicate", false},                        // a flag nobody knows
        {"No-Pty", true},                             // a known flag, its case another
        {"no-pty,no-port-forwarding,restrict", true},
        {"X11-forwarding", true},
        {"verify-required", true},
        {"no-touch-required", true},
        {"restrict,pty", true},
        {"no-user-rc,user-rc", true},
        {"from=\"10.1.1.1", false},                   // an open quote: the line passed over
        {"from=\"10.0.0.0/33\"", false},              // a block that does not parse
        {"expiry-time=\"2020\"", false},              // a time that does not parse
        {"Expiry-Time=\"20200101\"", false},          // past, the name without case
        {"expiry-time=\"20991231\"", true},
        // an option sshd counts, given twice: the line refused
        {"from=\"10.1.1.1\",from=\"127.0.0.1\"", false},   // sshd refuses a second from=
        {"FROM=\"127.0.0.1\",from=\"10.1.1.1\"", false},
        {"from=\"127.0.0.1\",from=\"10.1.1.1\"", false},
        {"from=\"127.0.0.1\",from=\"127.0.0.1\"", false},
        {"from=\"127.0.0.1\",FROM=\"127.0.0.1\"", false},
        {"command=\"echo LOGGED-IN\",command=\"echo LOGGED-IN\"", false},
        {"command=\"true\",COMMAND=\"true\"", false},
        // two expiry-times: the earliest holds
        {"expiry-time=\"20991231\",expiry-time=\"20200101\"", false},
        {"expiry-time=\"20991231\",expiry-time=\"20991230\"", true},
        // the options sshd takes again
        {"no-pty,no-pty", true},
        {"restrict,restrict", true},
        {"tunnel=\"1\",tunnel=\"2\"", true},
        {"permitopen=\"localhost:22\",permitopen=\"localhost:23\"", true},
        {"permitlisten=\"2222\",permitlisten=\"2223\"", true},
        {"environment=\"A=b\",environment=\"C=d\"", true},
        // a value on a flag
        {"no-pty=\"x\"", false},
        {"no-pty=\"\"", false},
        {"restrict=\"x\"", false},
        {"agent-forwarding=\"x\"", false},
        {"no-touch-required=\"x\"", false},
        // an option lacking its value, or given an empty one
        {"command", false},
        {"command=\"\"", true},                       // an empty forced command reads
        {"command=\"echo LOGGED-IN\"", true},
        {"from", false},
        {"from=\"\"", false},
        {"principals", false},
        {"expiry-time", false},
        {"environment", false},
        {"environment=\"\"", false},
        {"tunnel=\"\"", false},
        {"permitopen=\"\"", false},
        {"permitlisten=\"\"", false},
        // values sshd reads and does not
        {"tunnel=\"1\"", true},
        {"tunnel=\"any\"", true},
        {"tunnel=\"ANY\"", true},
        {"tunnel=\" +1\"", true},
        {"tunnel=\"2147483645\"", true},
        {"tunnel=\"2147483646\"", false},
        {"tunnel=\"-1\"", false},
        {"tunnel=\"abc\"", false},
        {"tunnel=\"0x10\"", false},
        {"tunnel=\"1 \"", false},
        {"permitopen=\"localhost:22\"", true},
        {"permitopen=\"*:*\"", true},
        {"permitopen=\"[::1]:22\"", true},
        {"permitopen=\":22\"", true},
        {"permitopen=\"bad\"", false},
        {"permitopen=\"localhost\"", false},
        {"permitopen=\"localhost:0\"", false},
        {"permitopen=\"localhost:65536\"", false},
        {"permitopen=\"::1:22\"", false},
        {"permitopen=\"[::1]22\"", false},
        {"permitlisten=\"2222\"", true},
        {"permitlisten=\"*\"", true},
        {"permitlisten=\"localhost:*\"", true},
        {"permitlisten=\"[::1]:2222\"", true},
        {"permitlisten=\"0\"", false},
        {"permitlisten=\"abc\"", false},
        {"permitlisten=\"[::1]\"", false},
        {"permitlisten=\"1:2:3\"", false},
        {"environment=\"A=b\"", true},
        {"environment=\"A=\"", true},
        {"environment=\"1A_B=c d\"", true},
        {"environment=\"bad\"", false},
        {"environment=\"=b\"", false},
        {"environment=\"A-B=c\"", false},
        {"environment=\"A B=c\"", false},
        {"expiry-time=\"20991200\"", true},           // day 00 reads
        {"expiry-time=\"20991231235960\"", true},     // second 60 reads
        {"expiry-time=\"20991232\"", false},
        {"expiry-time=\"20991231235961\"", false},
        {"expiry-time=\"2099123112\"", false},
        // a "Z" (or "z") after the time: UTC (DESIGN 1490)
        {"expiry-time=\"20991231Z\"", true},
        {"expiry-time=\"20991231z\"", true},
        {"expiry-time=\"209912312359Z\"", true},
        {"expiry-time=\"20991231235959Z\"", true},
        {"expiry-time=\"20200101Z\"", false},
        {"expiry-time=\"Z\"", false},
        {"expiry-time=\"20991231ZZ\"", false},
        {"expiry-time=\"20991231 Z\"", false},
        // a cert-authority line's option on a plain key's line, and the reverse
        {"principals=\"alice\"", false},
        {"cert-authority", false},
        // cert-authority lines
        {"cert-authority,principals=\"alice\"", true, true},
        {"Cert-Authority,Principals=\"alice\"", true, true},
        {"principals=\"alice\",cert-authority", true, true},
        {"cert-authority,principals=\"nobody,alice\"", true, true},
        {"cert-authority,principals=\"nobody\"", false, true},
        {"cert-authority", false, true},              // the certificate's principals hold no such user
        {"cert-authority,cert-authority,principals=\"alice\"", true, true},
        {"cert-authority,principals=\"alice\",principals=\"alice\"", false, true},
        {"cert-authority,principals=\"\"", false, true},
        {"cert-authority,principals=\"alice\",from=\"127.0.0.1\"", true, true},
        {"cert-authority,principals=\"alice\",from=\"10.1.1.1\"", false, true},
        {"cert-authority,principals=\"alice\",from=\"127.0.0.1\",from=\"127.0.0.1\"", false, true},
        {"cert-authority,principals=\"alice\",expiry-time=\"20991231\",expiry-time=\"20200101\"", false, true},
        {"cert-authority,principals=\"alice\",expiry-time=\"20991231\",expiry-time=\"20991230\"", true, true},
        {"cert-authority,principals=\"alice\",command=\"true\",command=\"true\"", false, true},
        {"cert-authority,principals=\"alice\",no-pty=\"x\"", false, true},
        {"cert-authority=\"x\",principals=\"alice\"", false, true},
        {"cert-authority,principals=\"alice\",frobnicate", false, true},
    };

    std::string line_of(const Row& r) {
        const std::string key = read_data(r.authority ? "ca.pub" : "ed25519.pub");
        return (r.options[0] ? std::string(r.options) + " " : std::string()) + key;
    }

    // The user no certificate of the tests names (sshd's login is the
    // running user's; the rows hold for any but alice and admin)
    const char* const User = "tester";
}

TEST(SshAuthorizedKeysOptions, NamesReadAsSshdReadsThem) {
    const ssh::public_key key(sgcl::string(read_data("ed25519.pub")));
    const ssh::public_key certificate(sgcl::string(read_data("ed25519-cert.pub")));
    for (const Row& r : rows) {
        auto keys = ssh::authorized_keys::parse(sgcl::string(line_of(r)));
        const ssh::key_login login{sgcl::string(User), r.authority ? certificate : key, net::endpoint(*net::ip_address::parse(sgcl::string("127.0.0.1")), 50000)};
        EXPECT_EQ(bool(keys.allows(login)), r.allowed) << r.options;
    }
    // a refused line is found as written; the form without an address refuses it too
    for (const char* refused : {"from=\"127.0.0.1\",from=\"10.1.1.1\"", "command", "no-pty=\"x\"", "principals=\"alice\""}) {
        auto keys = ssh::authorized_keys::parse(sgcl::string(std::string(refused) + " " + read_data("ed25519.pub")));
        ASSERT_TRUE(keys.find(key).has_value()) << refused;
        EXPECT_FALSE(keys.allows(User, key)) << refused;
    }
    EXPECT_FALSE(ssh::authorized_keys::parse(sgcl::string("expiry-time=\"20991231\",expiry-time=\"20200101\" " + read_data("ed25519.pub"))).allows(User, key));
    EXPECT_TRUE(ssh::authorized_keys::parse(sgcl::string("command=\"\",restrict " + read_data("ed25519.pub"))).allows(User, key));
    // a refused line among others refuses only its own key
    auto two = ssh::authorized_keys::parse(sgcl::string("no-pty=\"x\" " + read_data("p256.pub") + "\n" + read_data("ed25519.pub")));
    ASSERT_EQ(two.size(), 2u);
    EXPECT_TRUE(two.allows(User, key));
    EXPECT_FALSE(two.allows(User, ssh::public_key(sgcl::string(read_data("p256.pub")))));
    // has() and option() read names without case; options keeps them as written
    auto keys = ssh::authorized_keys::parse(sgcl::string("FROM=\"127.0.0.1\",No-Pty " + read_data("ed25519.pub")));
    auto e = keys.find(key);
    ASSERT_TRUE(e.has_value());
    EXPECT_TRUE(e->has("from"));
    EXPECT_TRUE(e->has("no-pty"));
    EXPECT_TRUE(e->has("NO-PTY"));
    EXPECT_FALSE(e->has("pty"));
    EXPECT_EQ(text(e->option("From")), "127.0.0.1");
    ASSERT_EQ(e->options.size(), 2u);
    EXPECT_EQ(text(e->options[0].first), "FROM");
    EXPECT_EQ(text(e->options[1].first), "No-Pty");
    // the form without an address: an unknown option refuses too, a known flag does not
    EXPECT_FALSE(ssh::authorized_keys::parse(sgcl::string("frobnicate " + read_data("ed25519.pub"))).allows("alice", key));
    EXPECT_TRUE(ssh::authorized_keys::parse(sgcl::string("No-Pty " + read_data("ed25519.pub"))).allows("alice", key));
    EXPECT_FALSE(ssh::authorized_keys::parse(sgcl::string("From=\"127.0.0.1\" " + read_data("ed25519.pub"))).allows("alice", key));   // from= of any case: no address here
    // a Cert-Authority line is an authority's, whatever its case: its key itself is no plain key's line
    auto authority = ssh::authorized_keys::parse(sgcl::string("Cert-Authority " + read_data("ed25519.pub")));
    EXPECT_FALSE(authority.find(key).has_value());
    EXPECT_FALSE(authority.allows("alice", key));
}

// The rows against sshd itself: the same line as its AuthorizedKeysFile,
// a login from 127.0.0.1 with the key (a cert-authority row: with its certificate)
TEST(SshAuthorizedKeysOptions, TheRowsAgainstSshd) {
    if (!have("/usr/sbin/sshd") || !have("/usr/bin/ssh")) {
        GTEST_SKIP() << "no OpenSSH";
    }
    const char* who = std::getenv("USER");
    if (who && (std::string(who) == "alice" || std::string(who) == "admin")) {
        GTEST_SKIP() << "the running user is one the tests' certificate names";
    }
    Sshd sshd("PerSourcePenalties no\n");   // the refused rows are failed logins from one address
    ASSERT_TRUE(sshd.running);
    for (const Row& r : rows) {
        {
            std::ofstream f(sshd.dir / "authorized_keys");
            f << line_of(r);
        }
        // in when ssh ends with 0: a forced command (command="") may print nothing
        const std::string certificate = r.authority ? " -o CertificateFile=" + data_path("ed25519-cert.pub") : std::string();
        const std::string out = shell("/usr/bin/ssh -F /dev/null -o BatchMode=yes -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null"
                                      " -o LogLevel=ERROR -o IdentitiesOnly=yes -o IdentityAgent=none -o ConnectTimeout=30 -i " +
                                      (sshd.dir / "ed25519").string() + certificate + " -p " + std::to_string(sshd.port) +
                                      " 127.0.0.1 true 2>&1 </dev/null; echo \"EXIT=$?\"");
        const bool in = out.find("EXIT=0") != std::string::npos;
        EXPECT_TRUE(in || out.find("Permission denied") != std::string::npos) << r.options << ": " << out;
        EXPECT_EQ(in, r.allowed) << r.options << ": sshd " << (in ? "let it in" : "refused it");
    }
    // the lists at sshd's caps (DESIGN 1490): 4097 entries of a forwarding
    // list and 1025 names of the environment read, one more refuses; a
    // name given again is not counted
    auto many = [](const std::string& option, size_t n, bool distinct) {
        std::string s;
        for (size_t i = 0; i < n; ++i) {
            s += (i ? "," : "") + option + "=\"" + (option == "environment" ? "A" + (distinct ? std::to_string(i) : std::string()) + "=b" : option == "permitopen" ? "h:1" : "1") + "\"";
        }
        return s + " " + read_data("ed25519.pub");
    };
    struct Capped {
        std::string line;
        bool allowed;
    };
    const std::vector<Capped> capped = {
        {many("permitopen", 4097, false), true},  {many("permitopen", 4098, false), false},   {many("permitlisten", 4097, false), true},
        {many("permitlisten", 4098, false), false}, {many("environment", 1025, true), true}, {many("environment", 1026, true), false},
        {many("environment", 4098, false), true},
    };
    const ssh::public_key plain(sgcl::string(read_data("ed25519.pub")));
    for (const Capped& r : capped) {
        {
            std::ofstream f(sshd.dir / "authorized_keys");
            f << r.line;
        }
        const std::string out = shell("/usr/bin/ssh -F /dev/null -o BatchMode=yes -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null"
                                      " -o LogLevel=ERROR -o IdentitiesOnly=yes -o IdentityAgent=none -o ConnectTimeout=30 -i " +
                                      (sshd.dir / "ed25519").string() + " -p " + std::to_string(sshd.port) + " 127.0.0.1 true 2>&1 </dev/null; echo \"EXIT=$?\"");
        const bool in = out.find("EXIT=0") != std::string::npos;
        const std::string what = r.line.substr(0, 40) + "… (" + std::to_string(r.line.size()) + " bytes)";
        EXPECT_EQ(in, r.allowed) << what << ": sshd " << (in ? "let it in" : "refused it");
        EXPECT_EQ(bool(ssh::authorized_keys::parse(sgcl::string(r.line)).allows(sgcl::string(User), plain)), r.allowed) << what;
    }
}
