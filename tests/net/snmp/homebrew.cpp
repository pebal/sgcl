//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::snmp's SNMPv3 messages with the SHA-2 authentication of RFC 7860
// and the AES privacy beyond RFC 3826's AES-128, read by independent
// implementations run, never read (interop.cpp has macOS's net-snmp 5.6,
// SHA-1 and AES-128 alone):
// - Homebrew's net-snmp 5.9 (/opt/homebrew/opt/net-snmp): its snmpget,
//   snmpwalk and snmpset against the agent, and its snmpd, started on a
//   loopback port with a configuration of the test's alone (-C), against
//   the client, with HMAC-SHA-224, -256, -384 and -512 (RFC 7860), each with
//   AES-128 (RFC 3826) and without privacy. Its tools take only DES and AES
//   (AES-128) as privacy (`-x AES192` is refused: "Invalid privacy protocol",
//   a build without the Blumenthal key extension), so AES-192 and AES-256
//   are read by:
// - github.com/gosnmp/gosnmp v1.45.0 of the Go module cache, a manager of
//   the test's own beside it (go_gosnmp/main.go): GET, walk and SET against
//   the agent with AES-192 and AES-256 in both key extensions the module
//   has (draft-blumenthal-aes-usm-04's, and Reeder's that Cisco uses). A
//   key extension runs only where the localized key is shorter than the
//   cipher's (both drafts): so the users are of SHA-1 (20 bytes: extended
//   for AES-192 and AES-256) and SHA-224 (28 bytes: extended for AES-256),
//   with SHA-256 (32 bytes, never extended) as the control; and a user of
//   one extension asked for in the other must fail where the key is
//   extended and pass where it is not.
// Every program runs under the time cap of tests/common/capped_run.h; the
// tests skip, with the reason, where a reference is absent.
#include <tests/types.h>
#include <tests/common/capped_run.h>
#include <tests/common/temp_dir.h>
#include <tests/net/go_module.h>
#include <tests/net/helper_process.h>
#include <sgcl/net/net.h>
#include <sgcl/net/snmp.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {
    namespace snmp = sgcl::net::snmp;

    const std::string Brew = "/opt/homebrew/opt/net-snmp";

    std::string str(const sgcl::string& s) {
        return std::string(s.as_string_view());
    }

    bool have_brew() {
        return std::filesystem::exists(Brew + "/bin/snmpget") && std::filesystem::exists(Brew + "/sbin/snmpd");
    }

    // A port for snmpd, a foreign daemon that binds it itself: taken free
    // and given back (the agent of the tests serves a socket bound first)
    int free_udp_port() {
        auto u = sgcl::net::udp::bind(sgcl::string("127.0.0.1:0"));
        if (!u) {
            return 0;
        }
        const int p = u->local_endpoint().port();
        (void)u->close();
        return p;
    }

    // The queries a cap ended, counted and printed by each test
    int dropped = 0;

    // A tool of Homebrew's net-snmp, its MIBs not loaded (numeric names only)
    std::string tool(const std::string& name, const std::string& args) {
        auto r = sgcl_test::run_capped("/usr/bin/env MIBS= '" + Brew + "/bin/" + name + "' " + args, 30, {.merge_err = true});
        if (r.capped) {
            ++dropped;
        }
        return r.out;
    }

    // "name = TYPE: value" lines of a tool's -On output, by name (the leading dot taken off)
    std::map<std::string, std::string> lines(const std::string& out) {
        std::map<std::string, std::string> m;
        std::istringstream in(out);
        std::string line;
        while (std::getline(in, line)) {
            const size_t eq = line.find(" = ");
            if (eq == std::string::npos || line.empty() || line[0] != '.') {
                continue;
            }
            m[line.substr(1, eq - 1)] = line.substr(eq + 3);
        }
        return m;
    }

    struct Kind {
        snmp::auth auth;
        const char* tool;   // net-snmp's -a
        const char* go;     // gosnmp's
        const char* tag;    // in the user's name
    };

    const Kind Kinds[] = {{snmp::auth::sha224, "SHA-224", "SHA224", "224"},
                          {snmp::auth::sha256, "SHA-256", "SHA256", "256"},
                          {snmp::auth::sha384, "SHA-384", "SHA384", "384"},
                          {snmp::auth::sha512, "SHA-512", "SHA512", "512"}};

    // The authentications of the AES-192/256 users: their localized keys of
    // 20, 28 and 32 bytes (RFC 3414 A.2.2, RFC 7860 §4.2.2)
    const Kind Wide[] = {{snmp::auth::sha1, "SHA", "SHA", "1"}, Kinds[0], Kinds[1]};

    // The AES-192/256 users: the agent's privacy, gosnmp's name of it, the
    // user's name before "_<tag>"
    struct Wider {
        snmp::privacy p;
        const char* go;
        const char* name;
        size_t key;   // the cipher's key in bytes
    };

    const Wider Widers[] = {{snmp::privacy::aes192, "AES192", "b192", 24},
                            {snmp::privacy::aes256, "AES256", "b256", 32},
                            {snmp::privacy::aes192_cisco, "AES192C", "c192", 24},
                            {snmp::privacy::aes256_cisco, "AES256C", "c256", 32}};

    // The localized key's length of each authentication (its digest's)
    size_t key_size(snmp::auth a) {
        return a == snmp::auth::sha1 ? 20 : a == snmp::auth::sha224 ? 28 : 32;
    }

    // The agent of the tests: every SHA-2 user, with AES-128 and without
    // privacy, and the AES-192/256 users; a writable scalar of text
    struct Agent {
        snmp::agent a;
        const snmp::oid scalar{"1.3.6.1.4.1.99999.5.1.0"};
        tracked_ptr<sgcl::string> value = make_tracked<sgcl::string>("initial");
        tracked_ptr<std::atomic<int>> sets = make_tracked<std::atomic<int>>(0);
        async::task<expected<void, io::error>> served;
        // bound before the agent serves it: the first query waits in it
        decltype(sgcl::net::udp::bind(sgcl::string())) bound = sgcl::net::udp::bind(sgcl::string("127.0.0.1:0"));
        std::string at;

        Agent() {
            for (const Kind& k : Kinds) {
                a.users.push_back(snmp::user{.name = sgcl::string(std::string("a") + k.tag), .auth = k.auth, .auth_password = "authpass123"});
                a.users.push_back(snmp::user{.name = sgcl::string(std::string("p") + k.tag), .auth = k.auth, .auth_password = "authpass123",
                                             .privacy = snmp::privacy::aes128, .privacy_password = "privpass123"});
            }
            for (const Wider& w : Widers) {
                for (const Kind& k : Wide) {
                    a.users.push_back(snmp::user{.name = sgcl::string(std::string(w.name) + "_" + k.tag), .auth = k.auth, .auth_password = "authpass123", .privacy = w.p,
                                                 .privacy_password = "privpass123"});
                }
            }
            // the users with privacy write; the others read
            a.authorize = [](const sgcl::string& user, const snmp::oid&, snmp::access x) {
                return x == snmp::access::read || user.as_string_view()[0] != 'a';
            };
            snmp::handler h;
            tracked_ptr<sgcl::string> v = value;
            const snmp::oid s = scalar;
            h.get = [v, s](const snmp::oid& n) -> optional<snmp::value> {
                return n == s ? optional<snmp::value>(snmp::value::text(*v)) : nullopt;
            };
            h.next = [v, s](const snmp::oid& after) -> optional<snmp::variable> {
                return after < s ? optional<snmp::variable>(snmp::variable{s, snmp::value::text(*v)}) : nullopt;
            };
            h.check = [](const snmp::oid&, const snmp::value& x) -> optional<snmp::errc> {
                return x.type() == snmp::type::octet_string ? nullopt : optional<snmp::errc>(snmp::errc::wrong_type);
            };
            tracked_ptr<std::atomic<int>> n = sets;
            h.set = [v, n](const snmp::oid&, const snmp::value& x) -> optional<snmp::errc> {
                *v = *x.as_text();
                n->fetch_add(1);
                return nullopt;
            };
            a.handle(snmp::oid("1.3.6.1.4.1.99999.5"), h);
            a.set(snmp::oid("1.3.6.1.4.1.99999.2.0"), snmp::value::counter64(12345678901ull));
            if (!bound) {
                ADD_FAILURE() << "no loopback UDP socket: " << str(bound.error().message());
                return;
            }
            at = "127.0.0.1:" + std::to_string(bound->local_endpoint().port());
            served = async::spawn(a.async_serve(*bound));
        }

        ~Agent() {
            a.close();
            if (bound) {
                (void)served.wait();
                (void)bound->close();
            }
        }
    };

    snmp::options quick(snmp::user u) {
        snmp::options o;
        o.user = std::move(u);
        o.timeout = 2 * second;
        o.retries = 1;
        return o;
    }
}

// The agent read and written by Homebrew's snmpget, snmpwalk and snmpset,
// at every SHA-2 authentication, with AES-128 and without privacy
TEST(SnmpHomebrew, AgentReadByTheTools) {
    if (!have_brew()) {
        GTEST_SKIP() << "Homebrew's net-snmp is not installed (" << Brew << ")";
    }
    dropped = 0;
    Agent ag;
    ASSERT_TRUE(ag.bound);
    int set = 0;
    for (const Kind& k : Kinds) {
        const std::string auth = std::string("-v3 -l authNoPriv -u a") + k.tag + " -a " + k.tool + " -A authpass123";
        const std::string priv = std::string("-v3 -l authPriv -u p") + k.tag + " -a " + k.tool + " -A authpass123 -x AES -X privpass123";
        for (const std::string& level : {auth, priv}) {
            auto got = lines(tool("snmpget", level + " -t 2 -r 1 -M /dev/null -On " + ag.at + " 1.3.6.1.2.1.1.1.0 1.3.6.1.4.1.99999.2.0 1.3.6.1.4.1.99999.5.1.0"));
            EXPECT_EQ(got["1.3.6.1.2.1.1.1.0"], "STRING: \"SGCL\"") << level;
            EXPECT_EQ(got["1.3.6.1.4.1.99999.2.0"], "Counter64: 12345678901") << level;
            EXPECT_EQ(got["1.3.6.1.4.1.99999.5.1.0"].rfind("STRING: ", 0), 0u) << level;
            // the system group, the six names
            auto sys = lines(tool("snmpwalk", level + " -t 2 -r 1 -M /dev/null -On " + ag.at + " 1.3.6.1.2.1.1"));
            EXPECT_EQ(sys.size(), 6u) << level;
            EXPECT_EQ(sys["1.3.6.1.2.1.1.2.0"], "OID: .0.0") << level;
        }
        // SET by the user with privacy, read back by the one without
        const std::string text = std::string("set by sha") + k.tag;
        auto s = tool("snmpset", priv + " -t 2 -r 1 -M /dev/null -On " + ag.at + " 1.3.6.1.4.1.99999.5.1.0 s '" + text + "'");
        EXPECT_NE(s.find("STRING: \"" + text + "\""), std::string::npos) << s;
        ++set;
        EXPECT_EQ(ag.sets->load(), set);
        EXPECT_EQ(lines(tool("snmpget", auth + " -t 2 -r 1 -M /dev/null -On " + ag.at + " 1.3.6.1.4.1.99999.5.1.0"))["1.3.6.1.4.1.99999.5.1.0"], "STRING: \"" + text + "\"");
        // a user without the right to write: refused (noAccess)
        auto no = tool("snmpset", auth + " -t 2 -r 1 -M /dev/null -On " + ag.at + " 1.3.6.1.4.1.99999.5.1.0 s x");
        EXPECT_NE(no.find("noAccess"), std::string::npos) << no;
        // the wrong password at this hash: the tool reports the authentication failure
        auto bad = tool("snmpget", std::string("-v3 -l authNoPriv -u a") + k.tag + " -a " + k.tool + " -A wrongpass99 -t 1 -r 0 -M /dev/null -On " + ag.at + " 1.3.6.1.2.1.1.1.0");
        EXPECT_NE(bad.find("uthentication"), std::string::npos) << bad;
    }
    std::printf("[ snmp homebrew ] dropped queries: %d\n", dropped);
    EXPECT_EQ(dropped, 0) << "a dropped query: a tool past its cap of 30 s";
}

// The client against Homebrew's snmpd, its users of every SHA-2
// authentication with AES-128: GET, walk, SET read back by snmpget
TEST(SnmpHomebrew, ClientAgainstHomebrewSnmpd) {
    if (!have_brew()) {
        GTEST_SKIP() << "Homebrew's net-snmp is not installed (" << Brew << ")";
    }
    dropped = 0;
    const std::filesystem::path dir = sgcl_test::scratch_dir("snmpd_homebrew");
    std::filesystem::create_directories(dir / "persist");
    {
        std::ofstream conf(dir / "snmpd.conf");
        for (const Kind& k : Kinds) {
            conf << "createUser p" << k.tag << " " << k.tool << " \"authpass123\" AES \"privpass123\"\n"
                 << "rwuser p" << k.tag << " priv\n";
        }
        conf << "sysLocation brewlab\n";
    }
    const int port = free_udp_port();
    const std::string at = "127.0.0.1:" + std::to_string(port);
    // the daemon under the cap: ended by the wrapper at the test's end
    test_helpers::helper_process d("/usr/bin/env SNMP_PERSISTENT_DIR='" + (dir / "persist").string() + "' MIBS= '" + Brew + "/sbin/snmpd' -f -C -c '" + (dir / "snmpd.conf").string() +
                                       "' -Lf '" + (dir / "snmpd.log").string() + "' -M /dev/null udp:" + at + " > /dev/null 2>&1",
                                   120);
    ASSERT_TRUE(d);
    // up when it answers (a net for a loaded machine, not a measure)
    bool up = false;
    const std::string first = std::string("-v3 -l authPriv -u p256 -a SHA-256 -A authpass123 -x AES -X privpass123 -t 0.2 -r 0 -M /dev/null -On ") + at + " 1.3.6.1.2.1.1.6.0";
    for (int i = 0; i < 150 && !up; ++i) {
        up = tool("snmpget", first).find("brewlab") != std::string::npos;
        if (!up) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }
    ASSERT_TRUE(up) << "snmpd did not answer";
    for (const Kind& k : Kinds) {
        auto c = snmp::client::connect(sgcl::string(at), quick(snmp::user{.name = sgcl::string(std::string("p") + k.tag), .auth = k.auth, .auth_password = "authpass123",
                                                                          .privacy = snmp::privacy::aes128, .privacy_password = "privpass123"}));
        ASSERT_TRUE(c) << str(c.error().message());
        auto loc = c->get(snmp::oid("1.3.6.1.2.1.1.6.0"));
        ASSERT_TRUE(loc) << k.tool << ": " << str(loc.error().message());
        EXPECT_EQ(str(loc->to_string()), "STRING: \"brewlab\"") << k.tool;
        auto walk = c->walk(snmp::oid("1.3.6.1.2.1.1"));
        ASSERT_TRUE(walk) << k.tool << ": " << str(walk.error().message());
        auto expected = lines(tool("snmpwalk", std::string("-v3 -l authPriv -u p") + k.tag + " -a " + k.tool + " -A authpass123 -x AES -X privpass123 -M /dev/null -On " + at + " 1.3.6.1.2.1.1"));
        EXPECT_EQ(walk->size(), expected.size()) << k.tool;
        for (const auto& v : *walk) {
            const std::string name = str(v.name.to_string());
            EXPECT_TRUE(expected.count(name)) << k.tool << " " << name;
            const std::string ours = str(v.value.to_string());
            if (ours.rfind("STRING", 0) == 0) {
                EXPECT_EQ(ours, expected[name]) << k.tool << " " << name;
            }
        }
        const std::string contact = std::string("ops") + k.tag + "@example.com";
        auto set = c->set(sgcl::vector<snmp::variable>{{snmp::oid("1.3.6.1.2.1.1.4.0"), snmp::value::text(sgcl::string(contact))}});
        ASSERT_TRUE(set) << k.tool << ": " << str(set.error().message());
        EXPECT_EQ(lines(tool("snmpget", std::string("-v3 -l authPriv -u p") + k.tag + " -a " + k.tool + " -A authpass123 -x AES -X privpass123 -M /dev/null -On " + at +
                                            " 1.3.6.1.2.1.1.4.0"))["1.3.6.1.2.1.1.4.0"],
                  "STRING: \"" + contact + "\"")
            << k.tool;
        // the wrong password at this hash: USM's report read
        auto w = snmp::client::connect(sgcl::string(at), quick(snmp::user{.name = sgcl::string(std::string("p") + k.tag), .auth = k.auth, .auth_password = "wrongpass123",
                                                                          .privacy = snmp::privacy::aes128, .privacy_password = "privpass123"}));
        ASSERT_TRUE(w);
        auto r = w->get(snmp::oid("1.3.6.1.2.1.1.6.0"));
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code(), snmp::errc::wrong_digest) << k.tool << ": " << str(r.error().message());
    }
    std::printf("[ snmp homebrew ] dropped queries: %d\n", dropped);
    EXPECT_EQ(dropped, 0) << "a dropped query: a tool past its cap of 30 s";
}

// AES-192 and AES-256, both key extensions, read and written by gosnmp:
// users of SHA-1 and SHA-224, whose keys are extended, and of SHA-256, whose
// key is not; then each user asked for in the other extension
TEST(SnmpHomebrew, AgentReadByGosnmpWithAes192And256) {
    std::string why;
    const std::string go = go_module::build("tests/net/snmp/go_gosnmp/main.go", "gosnmp_client", "\tgithub.com/gosnmp/gosnmp v1.45.0\n", &why);
    if (go.empty()) {
        GTEST_SKIP() << "github.com/gosnmp/gosnmp not available: " << why;
    }
    Agent ag;
    ASSERT_TRUE(ag.bound);
    int capped = 0;
    auto query = [&](const std::string& args) {
        auto r = sgcl_test::run_capped("'" + go + "' " + ag.at + " " + args, 60, {.merge_err = true});
        capped += r.capped ? 1 : 0;
        return r;
    };
    auto run = [&](const std::string& args) {
        auto r = query(args);
        EXPECT_EQ(r.status, 0) << args << ": " << r.out;
        return r.out;
    };
    int set = 0;
    int extended = 0;
    for (const Wider& w : Widers) {
        for (const Kind& k : Wide) {
            extended += key_size(k.auth) < w.key ? 1 : 0;
            const std::string user = std::string(w.name) + "_" + k.tag + " " + k.go + " authpass123 " + w.go + " privpass123";
            auto got = run(user + " get 1.3.6.1.2.1.1.1.0 1.3.6.1.4.1.99999.2.0");
            EXPECT_NE(got.find(".1.3.6.1.2.1.1.1.0 OctetString SGCL\n"), std::string::npos) << user << ": " << got;
            EXPECT_NE(got.find(".1.3.6.1.4.1.99999.2.0 Counter64 12345678901\n"), std::string::npos) << user << ": " << got;
            auto walk = run(user + " walk 1.3.6.1.2.1.1");
            EXPECT_EQ(std::count(walk.begin(), walk.end(), '\n'), 6) << user << ": " << walk;
            const std::string text = std::string("by ") + w.name + "_" + k.tag;
            auto s = run(user + " set 1.3.6.1.4.1.99999.5.1.0 '" + text + "'");
            EXPECT_NE(s.find(".1.3.6.1.4.1.99999.5.1.0 OctetString " + text + "\n"), std::string::npos) << user << ": " << s;
            ++set;
            EXPECT_EQ(ag.sets->load(), set);
            EXPECT_EQ(str(*ag.value), text);
            // and the module's own client of the same user reads it
            auto c = snmp::client::connect(sgcl::string(ag.at), quick(snmp::user{.name = sgcl::string(std::string(w.name) + "_" + k.tag), .auth = k.auth,
                                                                                .auth_password = "authpass123", .privacy = w.p, .privacy_password = "privpass123"}));
            ASSERT_TRUE(c);
            auto v = c->get(ag.scalar);
            ASSERT_TRUE(v) << str(v.error().message());
            EXPECT_EQ(str(v->to_string()), "STRING: \"" + text + "\"");
            // the user asked for in the other extension (AES192 <-> AES192C): the two keys differ where the
            // key is extended, so the agent cannot decrypt the request; where it is not, both are the
            // localized key cut to the cipher's length, and the request is read
            const std::string other = std::string(w.go).back() == 'C' ? std::string(w.go).substr(0, std::string(w.go).size() - 1) : std::string(w.go) + "C";
            auto x = query(std::string(w.name) + "_" + k.tag + " " + k.go + " authpass123 " + other + " privpass123 get 1.3.6.1.2.1.1.1.0");
            if (key_size(k.auth) < w.key) {
                EXPECT_NE(x.status, 0) << w.name << "_" << k.tag << " as " << other << ": " << x.out;
            } else {
                EXPECT_EQ(x.status, 0) << w.name << "_" << k.tag << " as " << other << ": " << x.out;
                EXPECT_NE(x.out.find(".1.3.6.1.2.1.1.1.0 OctetString SGCL\n"), std::string::npos) << w.name << "_" << k.tag << " as " << other << ": " << x.out;
            }
        }
    }
    // the users whose key is extended: SHA-1 at both lengths, SHA-224 at AES-256, in both extensions
    EXPECT_EQ(extended, 6);
    // a wrong privacy password: gosnmp's request does not decrypt, no answer
    auto bad = query("b256_256 SHA256 authpass123 AES256 otherpriv123 get 1.3.6.1.2.1.1.1.0");
    EXPECT_NE(bad.status, 0) << bad.out;
    std::printf("[ snmp gosnmp ] users %zu, keys extended %d, dropped queries: %d\n", std::size(Widers) * std::size(Wide), extended, capped);
    EXPECT_EQ(capped, 0) << "a dropped query: go_gosnmp past its cap of 60 s";
}
