//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// known_hosts' marked lines (DESIGN 1485): a line marked @revoked or
// @cert-authority whose host patterns, hashed name or key does not read, and
// a line of another marker, refuse the file with invalid_known_hosts naming
// the file and the line; an unmarked line that does not read, and a marked
// line of a well-formed key of a kind not read here, are passed over. The
// expected answers are sshd(8)'s format ("SSH_KNOWN_HOSTS FILE FORMAT") and
// the owner's decision; OpenSSH's and Go's own answers to the same lines are
// held by known_hosts_oracle.cpp.
#include <tests/net/ssh/helpers.h>

#include <sgcl/encoding/base64.h>
#include <sgcl/net/error.h>
#include <sgcl/net/ssh/known_hosts.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

using namespace sgcl;
using namespace sgcl_ssh_test;
namespace ssh = sgcl::net::ssh;

namespace {
    // The two words of a .pub file, "type base64"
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

    // Four cut, on a group's boundary: still base64, the blob 3 bytes short
    std::string cut4(const std::string& b) {
        size_t m = b.size() / 2;
        m -= m % 4;
        return b.substr(0, m) + b.substr(m + 4);
    }

    std::string be32(uint32_t v) {
        return {char(v >> 24), char(v >> 16), char(v >> 8), char(v)};
    }

    // A well-formed key of a type nobody reads: the blob's own type name the
    // word, then 32 bytes, in base64
    std::string other_kind(const std::string& type) {
        std::string blob = be32(uint32_t(type.size())) + type + be32(32);
        for (int i = 0; i < 32; ++i) {
            blob += char(i);
        }
        return std::string(encoding::base64::standard.encode(span<const byte>(reinterpret_cast<const byte*>(blob.data()), blob.size())).as_string_view());
    }

    struct Keys {
        std::pair<std::string, std::string> ed = words(read_data("ed25519.pub"));
        std::pair<std::string, std::string> ca = words(read_data("ca.pub"));
        ssh::public_key key = ssh::public_key(sgcl::string(read_data("ed25519.pub")));
        ssh::public_key cert = ssh::public_key(sgcl::string(read_data("host-cert.pub")));
        std::string good = "example.com " + ed.first + " " + ed.second;
    };

    std::string message(const io::error& e) {
        return text(e.message());
    }
}

// parse's form of the design review's sample (known_hosts_load.cpp holds
// load's): the name given is the name told, "known_hosts" by default
TEST(KnownHostsMarked, ParseNamesItsText) {
    Keys k;
    const std::string cut = cut3(k.ed.second);
    auto parsed = ssh::known_hosts::parse("@revoked example.com " + k.ed.first + " " + cut + "\n" + k.good + "\n", "mine");
    ASSERT_FALSE(parsed.has_value());
    EXPECT_NE(message(parsed.error()).find("mine:1: a @revoked line whose key does not read"), std::string::npos) << message(parsed.error());
    auto unnamed = ssh::known_hosts::parse("@revoked example.com " + k.ed.first + " " + cut + "\n");
    ASSERT_FALSE(unnamed.has_value());
    EXPECT_NE(message(unnamed.error()).find("ssh known_hosts known_hosts:1: "), std::string::npos) << message(unnamed.error());
}

// Every form of a marked line that does not read, each above (or below) a
// plain line of the same key: refused, at its line, with what it is
TEST(KnownHostsMarked, EveryMarkedLineThatDoesNotReadRefusesTheText) {
    Keys k;
    const std::string ed = k.ed.first + " " + k.ed.second;
    struct Row {
        std::string text;
        size_t line;
        const char* why;
    };
    const std::vector<Row> rows = {
        {"@revoked example.com " + k.ed.first + " " + cut3(k.ed.second) + "\n" + k.good, 1, "a @revoked line whose key does not read"},
        {"@revoked example.com " + k.ed.first + " " + cut4(k.ed.second) + "\n" + k.good, 1, "a @revoked line whose key does not read"},
        {"@revoked example.com\n" + k.good, 1, "a @revoked line whose key does not read"},
        {"@revoked example.com " + k.ed.first + "\n" + k.good, 1, "a @revoked line whose key does not read"},
        {"@revoked\n" + k.good, 1, "a @revoked line without its host patterns"},
        {"@revoked   \t\n" + k.good, 1, "a @revoked line without its host patterns"},
        {"@revoked example.com ssh-foo " + k.ed.second + "\n" + k.good, 1, "a @revoked line whose key does not read"},   // the word no type, the blob an ed25519 key's
        {"@revoked example.com ecdsa-sha2-nistp256 " + k.ed.second + "\n" + k.good, 1, "a @revoked line whose key does not read"},   // the word another type than the blob's
        {"@revoked |1|AAAA|bad== " + ed + "\n" + k.good, 1, "a @revoked line whose hashed name does not read"},
        {"@revoked |1|c2FsdHNhbHRzYWx0c2FsdHNhbHQ=|" + cut3("AAECAwQFBgcICQoLDA0ODxAREhM=") + " " + ed + "\n" + k.good, 1, "a @revoked line whose hashed name does not read"},
        {"@revoked |1|c2FsdA==|AAECAwQ= " + ed + "\n" + k.good, 1, "a @revoked line whose hashed name does not read"},   // a hash of 5 bytes
        {"@revoked |2|c2FsdA==|AAECAwQFBgcICQoLDA0ODxAREhM= " + ed + "\n" + k.good, 1, "a @revoked line whose hashed name does not read"},
        {"@cert-authority example.com " + k.ca.first + " " + cut3(k.ca.second), 1, "a @cert-authority line whose key does not read"},
        {"@cert-authority example.com ssh-foo " + k.ca.second, 1, "a @cert-authority line whose key does not read"},
        {"@cert-authority\n", 1, "a @cert-authority line without its host patterns"},
        {"@cert-authority |1|AAAA|bad== " + k.ca.first + " " + k.ca.second, 1, "a @cert-authority line whose hashed name does not read"},
        {"@foo example.com " + ed + "\n" + k.good, 1, "a marker that is neither @revoked nor @cert-authority"},
        {"@revoke example.com " + ed + "\n" + k.good, 1, "a marker that is neither @revoked nor @cert-authority"},
        {"@ example.com " + ed, 1, "a marker that is neither @revoked nor @cert-authority"},
        {"@REVOKED example.com " + ed, 1, "a marker that is neither @revoked nor @cert-authority"},   // sshd(8) spells the markers in lower case
        {k.good + "\n# a comment\n\n@revoked example.com " + k.ed.first + " " + cut3(k.ed.second), 4, "a @revoked line whose key does not read"},   // the last line, no \n after it
        {"@revoked example.com " + ed + "\r\n@revoked\r\n" + k.good + "\r\n", 2, "a @revoked line without its host patterns"},   // CRLF: the \r is no pattern
    };
    for (size_t i = 0; i < rows.size(); ++i) {
        auto r = ssh::known_hosts::parse(rows[i].text, "kh");
        ASSERT_FALSE(r.has_value()) << "row " << i;
        EXPECT_EQ(r.error().code(), net::errc::invalid_known_hosts) << "row " << i;
        const std::string want = "kh:" + std::to_string(rows[i].line) + ": " + rows[i].why;
        EXPECT_NE(message(r.error()).find(want), std::string::npos) << "row " << i << ": " << message(r.error()) << " (wanted " << want << ")";
        EXPECT_EQ(message(r.error()).find("AAAAC3NzaC1lZDI1NTE5"), std::string::npos) << "row " << i;   // no key bytes
    }
}

// What stays passed over: an unmarked line that does not read, a key of a
// kind not read here, marked or not; the lines around them read, and the
// marked lines that read do their work
TEST(KnownHostsMarked, WhatIsPassedOverAndWhatReads) {
    Keys k;
    const std::string ed = k.ed.first + " " + k.ed.second;
    struct Row {
        std::string text;
        size_t size;   // the lines held
        bool ok;       // check("example.com", the key)
    };
    const std::vector<Row> rows = {
        {"example.com " + k.ed.first + " " + cut3(k.ed.second) + "\n" + k.good, 1, true},
        {"example.com ssh-foo " + k.ed.second + "\n" + k.good, 1, true},
        {"example.com ssh-foo " + other_kind("ssh-foo") + "\n" + k.good, 1, true},
        {"@revoked example.com ssh-foo " + other_kind("ssh-foo") + "\n" + k.good, 1, true},
        {"@revoked example.com ssh-dss " + other_kind("ssh-dss") + "\n" + k.good, 1, true},
        {"@revoked * sk-ssh-ed25519@openssh.com " + other_kind("sk-ssh-ed25519@openssh.com") + "\n" + k.good, 1, true},
        {"@cert-authority * ssh-foo " + other_kind("ssh-foo") + "\n" + k.good, 1, true},
        {"garbage line\n" + k.good, 1, true},
        {"# @revoked example.com " + ed + "\n" + k.good, 1, true},   // a comment
        {"@revoked example.com " + ed + "\n" + k.good, 2, false},
        {"@revoked * " + ed + "\n" + k.good, 2, false},
        {"@revoked other.example " + ed + "\n" + k.good, 2, true},   // revoked for another host (OpenSSH's reading)
        {"@revoked example.com " + ed + "\r\n" + k.good + "\r\n", 2, false},
        {"\t @revoked\texample.com\t" + ed + "\n" + k.good, 2, false},
    };
    for (size_t i = 0; i < rows.size(); ++i) {
        auto r = ssh::known_hosts::parse(rows[i].text);
        ASSERT_TRUE(r.has_value()) << "row " << i << ": " << message(r.error());
        EXPECT_EQ(r->size(), rows[i].size) << "row " << i;
        auto c = r->check("example.com", k.key);
        EXPECT_EQ(c.has_value(), rows[i].ok) << "row " << i;
        if (!rows[i].ok) {
            EXPECT_EQ(c.error().code(), net::errc::ssh_host_key_revoked) << "row " << i;
        }
    }
    // a hashed @revoked line as ssh-keygen -H writes it (made by add()) reads
    auto empty = ssh::known_hosts::parse("").value();
    ASSERT_TRUE(empty.add("example.com", k.key, true));
    auto hashed = ssh::known_hosts::parse("@revoked " + text(empty.to_string()) + k.good + "\n");
    ASSERT_TRUE(hashed.has_value()) << message(hashed.error());
    EXPECT_EQ(hashed->check("example.com", k.key).error().code(), net::errc::ssh_host_key_revoked);
    EXPECT_TRUE(hashed->check("other.example", k.key).has_value() == false);   // unknown there, not revoked
    EXPECT_EQ(hashed->check("other.example", k.key).error().code(), net::errc::ssh_host_key_unknown);
}

// Why a marked line of a key of a kind not read here is passed over: check()
// never accepts such a key, so its revocation or its authority decides
// nothing. A host whose only line is such an authority, and one whose
// revoked line is such a key, answer what they answer without the line
TEST(KnownHostsMarked, AnOtherKindsMarkedLineDecidesNothing) {
    Keys k;
    const std::string ca = "@cert-authority localhost " + k.ca.first + " " + k.ca.second + "\n";
    for (const std::string type : {"ssh-foo", "ssh-dss", "sk-ssh-ed25519@openssh.com"}) {
        const std::string authority = "@cert-authority localhost " + type + " " + other_kind(type) + "\n";
        const std::string revoked = "@revoked localhost " + type + " " + other_kind(type) + "\n";
        auto only = ssh::known_hosts::parse(authority).value();
        auto none = ssh::known_hosts::parse("").value();
        ASSERT_FALSE(only.check("localhost", k.cert).has_value()) << type;
        EXPECT_EQ(only.check("localhost", k.cert).error().code(), none.check("localhost", k.cert).error().code()) << type;
        EXPECT_EQ(only.check("localhost", k.cert).error().code(), net::errc::ssh_host_key_unknown) << type;
        auto with = ssh::known_hosts::parse(revoked + ca).value();
        auto without = ssh::known_hosts::parse(ca).value();
        EXPECT_TRUE(with.check("localhost", k.cert).has_value()) << type;
        EXPECT_EQ(with.check("localhost", k.cert).has_value(), without.check("localhost", k.cert).has_value()) << type;
        auto plain_with = ssh::known_hosts::parse(revoked + "localhost " + k.ed.first + " " + k.ed.second + "\n").value();
        EXPECT_TRUE(plain_with.check("localhost", k.key).has_value()) << type;
    }
}

// The boundaries: an empty text, one of comments, a line 65 536 deep whose
// line number is told, the first refusing line ending the read, a file of
// load's that is not there
TEST(KnownHostsMarked, Boundaries) {
    Keys k;
    auto empty = ssh::known_hosts::parse("");
    ASSERT_TRUE(empty.has_value());
    EXPECT_EQ(empty->size(), 0u);
    auto comments = ssh::known_hosts::parse("# one\n\n   \n# two\n");
    ASSERT_TRUE(comments.has_value());
    EXPECT_EQ(comments->size(), 0u);
    std::string deep;
    for (int i = 0; i < 65535; ++i) {
        deep += "# x\n";
    }
    deep += "@revoked example.com " + k.ed.first + " " + cut3(k.ed.second) + "\n@foo bar\n";
    auto r = ssh::known_hosts::parse(deep, "deep");
    ASSERT_FALSE(r.has_value());
    EXPECT_NE(message(r.error()).find("deep:65536: a @revoked line whose key does not read"), std::string::npos) << message(r.error());   // the first, not the second
    auto dir = temp_dir("kh_marked_bounds");
    auto missing = ssh::known_hosts::load(sgcl::string((dir / "none").string()));
    ASSERT_TRUE(missing.has_value());
    EXPECT_EQ(missing->size(), 0u);
    // a refused file is left as it was: add() is never reached, the file's bytes stay
    const std::string file = (dir / "known_hosts").string();
    const std::string body = "@foo example.com " + k.ed.first + " " + k.ed.second + "\n";
    std::ofstream(file) << body;
    ASSERT_FALSE(ssh::known_hosts::load(sgcl::string(file)).has_value());
    EXPECT_EQ(read_file(file), body);
    std::filesystem::remove_all(dir);
}
