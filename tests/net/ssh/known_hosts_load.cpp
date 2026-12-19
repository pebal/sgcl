//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// known_hosts' marked lines through load and a client's connect (DESIGN
// 1485), the forms whose signatures the change keeps, so that these tests
// meet the code before it (the old-code check lays this file alone):
// the design review's sample, an unknown marker, a client whose user's file
// does not load. known_hosts_marked.cpp holds parse's forms.
#include <tests/net/ssh/helpers.h>

#include <sgcl/net/error.h>
#include <sgcl/net/ssh/client.h>
#include <sgcl/net/ssh/known_hosts.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <utility>

using namespace sgcl;
using namespace sgcl_ssh_test;
namespace ssh = sgcl::net::ssh;

namespace {
    std::pair<std::string, std::string> words(const std::string& pub) {
        const size_t sp = pub.find(' ');
        const size_t end = pub.find_first_of(" \n", sp + 1);
        return {pub.substr(0, sp), pub.substr(sp + 1, end - sp - 1)};
    }

    // Three characters cut from the middle of a base64 text (the design
    // review's sample): no longer base64
    std::string cut3(const std::string& b) {
        const size_t m = b.size() / 2;
        return b.substr(0, m) + b.substr(m + 3);
    }

    struct Keys {
        std::pair<std::string, std::string> ed = words(read_data("ed25519.pub"));
        ssh::public_key key = ssh::public_key(sgcl::string(read_data("ed25519.pub")));
        std::string good = "example.com " + ed.first + " " + ed.second;
    };

    std::string message(const io::error& e) {
        return text(e.message());
    }
}

// The design review's sample: a @revoked line with three characters cut
// from its base64 above a plain line of the same key. On 5725e452a the line
// was passed over and check() answered ok for the revoked key; now load
// refuses the file, naming it and the line, and no byte of the key
TEST(KnownHostsMarked, ARevokedLineCutByThreeCharactersRefusesTheLoad) {
    Keys k;
    auto dir = temp_dir("kh_marked");
    const std::string file = (dir / "known_hosts").string();
    const std::string cut = cut3(k.ed.second);
    std::ofstream(file) << "@revoked example.com " << k.ed.first << " " << cut << "\n" << k.good << "\n";
    auto loaded = ssh::known_hosts::load(sgcl::string(file));
    ASSERT_FALSE(loaded.has_value()) << "check answers " << (loaded->check("example.com", k.key).has_value() ? "ok" : "an error") << " for the revoked key";
    const std::string m = message(loaded.error());   // the code by its text: this file compiles on the old code, which has no invalid_known_hosts
    EXPECT_NE(m.find(file + ":1: a @revoked line whose key does not read"), std::string::npos) << m;
    EXPECT_NE(m.find(": invalid known_hosts"), std::string::npos) << m;
    EXPECT_EQ(m.find(cut.substr(0, 12)), std::string::npos) << m;   // no byte of the key
    EXPECT_EQ(m.find(cut.substr(cut.size() - 12)), std::string::npos) << m;
    std::filesystem::remove_all(dir);
}

// A misspelt @revoked above a plain line of the key: on 5725e452a passed
// over, the key trusted by the plain line; now the file is refused
TEST(KnownHostsMarked, AMisspeltMarkerRefusesTheLoad) {
    Keys k;
    auto dir = temp_dir("kh_marked_marker");
    const std::string file = (dir / "known_hosts").string();
    std::ofstream(file) << k.good << "\n@revoke example.com " << k.ed.first << " " << k.ed.second << "\n";
    auto loaded = ssh::known_hosts::load(sgcl::string(file));
    ASSERT_FALSE(loaded.has_value()) << "check answers " << (loaded->check("example.com", k.key).has_value() ? "ok" : "an error");
    EXPECT_NE(message(loaded.error()).find(": invalid known_hosts"), std::string::npos) << message(loaded.error());
    EXPECT_NE(message(loaded.error()).find(file + ":2: a marker that is neither @revoked nor @cert-authority"), std::string::npos) << message(loaded.error());
    std::filesystem::remove_all(dir);
}

namespace {
    // HOME set for a test, restored after it
    struct Home {
        std::optional<std::string> saved;

        explicit Home(const std::string& value) {
            if (const char* old = std::getenv("HOME")) {
                saved = old;
            }
            ::setenv("HOME", value.c_str(), 1);
        }

        ~Home() {
            if (saved) {
                ::setenv("HOME", saved->c_str(), 1);
            } else {
                ::unsetenv("HOME");
            }
        }
    };
}

// A client with no known_hosts of its options reads the user's file at the
// first key exchange; a file that does not load ends the connection, the
// connect's error naming the file, the line and what the user does about it
TEST(KnownHostsMarked, AClientWhoseUsersFileDoesNotLoadSaysSo) {
    Keys k;
    auto dir = temp_dir("kh_marked_client");
    std::filesystem::create_directories(dir / ".ssh");
    const std::string file = (dir / ".ssh" / "known_hosts").string();
    LocalServer s(echo_server());
    std::ofstream(file) << "[127.0.0.1]:" << s.port << " " << k.ed.first << " " << k.ed.second << "\n"
                        << "@revoked [127.0.0.1]:" << s.port << " " << k.ed.first << " " << cut3(k.ed.second) << "\n";
    Home home(dir.string());
    auto o = client_options();
    o.insecure_ignore_host_key = false;
    auto c = net::ssh::client::connect(sgcl::string("127.0.0.1:" + std::to_string(s.port)), o);
    ASSERT_FALSE(c.has_value());
    const std::string m = message(c.error());
    EXPECT_NE(m.find(": invalid known_hosts"), std::string::npos) << m;
    EXPECT_NE(m.find(file + ":2: a @revoked line whose key does not read"), std::string::npos) << m;
    EXPECT_NE(m.find("fix or remove that line, or give the options a known_hosts"), std::string::npos) << m;
    // the line mended, the same client connects
    std::ofstream(file) << "[127.0.0.1]:" << s.port << " " << k.ed.first << " " << k.ed.second << "\n";
    auto again = net::ssh::client::connect(sgcl::string("127.0.0.1:" + std::to_string(s.port)), o);
    ASSERT_TRUE(again.has_value()) << message(again.error());
    EXPECT_TRUE(again->close());
    std::filesystem::remove_all(dir);
}
