//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// known_hosts against OpenSSH and Go (DESIGN 1485): one file per line form,
// its answer by /usr/bin/ssh against the tests' sshd (helpers.h, run live,
// StrictHostKeyChecking=yes) and by load + check here; Go's
// golang.org/x/crypto/ssh/knownhosts answers are a recorded column (x/crypto
// v0.36.0, knownhosts.New over the same files, then its callback, a
// certificate through ssh.CertChecker; run 2026-11-19 from a scratch module,
// golang.org/x is never committed: RULES 8). Every row where this library's
// answer is not OpenSSH's names its reason. Skipped where OpenSSH is not
// installed.
//
// What the table shows: OpenSSH passes over every line it cannot read,
// marked or not (a debug line at -v at most), so a broken @revoked line
// loses its revocation without a word; Go refuses the whole file for any
// line it cannot read; DESIGN 1485 takes Go's side for the marked lines and
// OpenSSH's for the unmarked ones.
#include <tests/net/ssh/helpers.h>

#include <sgcl/encoding/base64.h>
#include <sgcl/net/error.h>
#include <sgcl/net/ssh/known_hosts.h>

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

using namespace sgcl;
using namespace sgcl_ssh_test;
namespace ssh = sgcl::net::ssh;

namespace {
    enum class Verdict {
        accepted,       // the host key taken
        revoked,        // refused as revoked
        refused,        // refused: not known (or not matching)
        file_refused,   // the file itself refused (load's error; Go's New)
    };

    const char* name(Verdict v) {
        switch (v) {
            case Verdict::accepted: return "accepted";
            case Verdict::revoked: return "revoked";
            case Verdict::refused: return "refused";
            case Verdict::file_refused: return "file refused";
        }
        return "?";
    }

    std::pair<std::string, std::string> words(const std::string& pub) {
        const size_t sp = pub.find(' ');
        const size_t end = pub.find_first_of(" \n", sp + 1);
        return {pub.substr(0, sp), pub.substr(sp + 1, end - sp - 1)};
    }

    std::string cut3(const std::string& b) {
        const size_t m = b.size() / 2;
        return b.substr(0, m) + b.substr(m + 3);
    }

    std::string cut4(const std::string& b) {
        size_t m = b.size() / 2;
        m -= m % 4;
        return b.substr(0, m) + b.substr(m + 4);
    }

    std::string be32(uint32_t v) {
        return {char(v >> 24), char(v >> 16), char(v >> 8), char(v)};
    }

    std::string foo_key() {   // a well-formed key of type ssh-foo, which nobody reads
        std::string blob = be32(7) + "ssh-foo" + be32(32);
        for (int i = 0; i < 32; ++i) {
            blob += char(i);
        }
        return "ssh-foo " + std::string(encoding::base64::standard.encode(span<const byte>(reinterpret_cast<const byte*>(blob.data()), blob.size())).as_string_view());
    }

    struct Row {
        const char* form;
        std::vector<std::string> lines;
        bool certificate;   // the server's host certificate checked, else its ed25519 key
        Verdict sgcl;
        Verdict openssh;
        Verdict go;         // recorded
        const char* why;    // where sgcl is not OpenSSH: the reason
    };

    // OpenSSH's answer: the client's words for a host key refused as
    // revoked, refused, or taken (the login then refused: no key offered)
    Verdict openssh_verdict(uint16_t port, const std::string& file, bool certificate) {
        const std::string algs = certificate ? "ecdsa-sha2-nistp256-cert-v01@openssh.com,ecdsa-sha2-nistp256" : "ssh-ed25519";
        const std::string out = shell("/usr/bin/ssh -F /dev/null -o BatchMode=yes -o StrictHostKeyChecking=yes -o UserKnownHostsFile=" + file +
                                      " -o GlobalKnownHostsFile=/dev/null -o HostKeyAlgorithms=" + algs +
                                      " -o PubkeyAuthentication=no -o PasswordAuthentication=no -o KbdInteractiveAuthentication=no"
                                      " -o ConnectTimeout=30 -p " + std::to_string(port) + " 127.0.0.1 true 2>&1 </dev/null");
        if (out.find("REVOKED HOST KEY") != std::string::npos) {
            return Verdict::revoked;
        }
        if (out.find("Host key verification failed") != std::string::npos) {
            return Verdict::refused;
        }
        if (out.find("Permission denied") != std::string::npos) {
            return Verdict::accepted;
        }
        ADD_FAILURE() << "ssh said neither: " << out;
        return Verdict::refused;
    }

    Verdict sgcl_verdict(uint16_t port, const std::string& file, const ssh::public_key& key) {
        auto kh = ssh::known_hosts::load(sgcl::string(file));
        if (!kh) {
            EXPECT_EQ(kh.error().code(), net::errc::invalid_known_hosts) << text(kh.error().message());
            return Verdict::file_refused;
        }
        auto c = kh->check(sgcl::string("127.0.0.1:" + std::to_string(port)), key);
        if (c) {
            return Verdict::accepted;
        }
        return c.error().code() == net::errc::ssh_host_key_revoked ? Verdict::revoked : Verdict::refused;
    }
}

TEST(KnownHostsOracle, TheLineFormsAgainstOpenSshAndGo) {
    if (!have("/usr/sbin/sshd") || !have("/usr/bin/ssh")) {
        GTEST_SKIP() << "no OpenSSH";
    }
    // OpenSSH 10 refuses an address after repeated failed logins
    // (PerSourcePenalties): every row ends in one, from 127.0.0.1
    Sshd sshd("PerSourcePenalties no\n");
    ASSERT_TRUE(sshd.running);
    const std::string host = "[127.0.0.1]:" + std::to_string(sshd.port);
    const auto ed = words(read_data("ed25519.pub"));
    const auto ca = words(read_data("ca.pub"));
    const auto hk = words(read_data("host.pub"));
    const std::string good = host + " " + ed.first + " " + ed.second;
    const std::string edk = ed.first + " " + ed.second;
    const std::string cak = ca.first + " " + ca.second;
    const char* const decided = "DESIGN 1485: a marked line that does not read refuses the file";
    const std::vector<Row> rows = {
        {"@revoked, read", {"@revoked " + host + " " + edk, good}, false, Verdict::revoked, Verdict::revoked, Verdict::revoked, nullptr},
        {"@revoked, base64 cut by 3", {"@revoked " + host + " " + ed.first + " " + cut3(ed.second), good}, false, Verdict::file_refused, Verdict::accepted, Verdict::file_refused, decided},
        {"@revoked, base64 cut by 4", {"@revoked " + host + " " + ed.first + " " + cut4(ed.second), good}, false, Verdict::file_refused, Verdict::accepted, Verdict::file_refused, decided},
        {"@revoked, no key", {"@revoked " + host, good}, false, Verdict::file_refused, Verdict::accepted, Verdict::file_refused, decided},
        {"@revoked, the word ssh-foo over an ed25519 blob", {"@revoked " + host + " ssh-foo " + ed.second, good}, false, Verdict::file_refused, Verdict::accepted, Verdict::revoked,
         "DESIGN 1485: the word and the blob disagree, a line that does not read (Go reads the blob alone and revokes it)"},
        {"@revoked, the word ecdsa over an ed25519 blob", {"@revoked " + host + " ecdsa-sha2-nistp256 " + ed.second, good}, false, Verdict::file_refused, Verdict::accepted, Verdict::revoked,
         "DESIGN 1485: the word and the blob disagree"},
        {"@revoked, a well-formed key of a kind nobody reads", {"@revoked " + host + " " + foo_key(), good}, false, Verdict::accepted, Verdict::accepted, Verdict::file_refused, nullptr},
        {"@revoked, a hashed name that does not decode", {"@revoked |1|AAAA|bad== " + edk, good}, false, Verdict::file_refused, Verdict::accepted, Verdict::revoked,
         "DESIGN 1485: a marked line's hashed name that does not read (Go revokes by the key for every host)"},
        {"@revoked, a hashed name cut by 3", {"@revoked |1|c2FsdHNhbHRzYWx0c2FsdHNhbHQ=|" + cut3("AAECAwQFBgcICQoLDA0ODxAREhM=") + " " + edk, good}, false, Verdict::file_refused, Verdict::accepted,
         Verdict::revoked, "DESIGN 1485: a marked line's hashed name that does not read"},
        {"@revoked for another host", {"@revoked other.example " + edk, good}, false, Verdict::accepted, Verdict::accepted, Verdict::revoked, nullptr},
        {"@revoked for *", {"@revoked * " + edk, good}, false, Verdict::revoked, Verdict::revoked, Verdict::revoked, nullptr},
        {"@cert-authority, read", {"@cert-authority " + host + " " + cak}, true, Verdict::accepted, Verdict::accepted, Verdict::accepted, nullptr},
        {"@cert-authority, base64 cut by 3", {"@cert-authority " + host + " " + ca.first + " " + cut3(ca.second)}, true, Verdict::file_refused, Verdict::refused, Verdict::file_refused, decided},
        {"@cert-authority cut by 3, the host's plain key", {"@cert-authority " + host + " " + ca.first + " " + cut3(ca.second), host + " " + hk.first + " " + hk.second}, true,
         Verdict::file_refused, Verdict::accepted, Verdict::file_refused, decided},
        {"@cert-authority cut by 3, a good one after", {"@cert-authority " + host + " " + ca.first + " " + cut3(ca.second), "@cert-authority " + host + " " + cak}, true,
         Verdict::file_refused, Verdict::accepted, Verdict::file_refused, decided},
        {"@cert-authority, the word ssh-foo over the authority's blob", {"@cert-authority " + host + " ssh-foo " + ca.second}, true, Verdict::file_refused, Verdict::refused,
         Verdict::accepted, "DESIGN 1485: the word and the blob disagree"},
        {"@cert-authority, a well-formed key of a kind nobody reads", {"@cert-authority " + host + " " + foo_key()}, true, Verdict::refused, Verdict::refused, Verdict::file_refused, nullptr},
        {"plain, base64 cut by 3", {host + " " + ed.first + " " + cut3(ed.second), good}, false, Verdict::accepted, Verdict::accepted, Verdict::file_refused, nullptr},
        {"plain, the word ssh-foo over an ed25519 blob", {host + " ssh-foo " + ed.second, good}, false, Verdict::accepted, Verdict::accepted, Verdict::accepted, nullptr},
        {"plain, a well-formed key of a kind nobody reads", {host + " " + foo_key(), good}, false, Verdict::accepted, Verdict::accepted, Verdict::file_refused, nullptr},
        {"@foo, alone", {"@foo " + host + " " + edk}, false, Verdict::file_refused, Verdict::refused, Verdict::file_refused,
         "DESIGN 1485: a marker of another name refuses the file (a misspelt @revoked)"},
        {"@foo, a plain line after", {"@foo " + host + " " + edk, good}, false, Verdict::file_refused, Verdict::accepted, Verdict::file_refused,
         "DESIGN 1485: a marker of another name refuses the file (a misspelt @revoked)"},
        {"plain, read", {good}, false, Verdict::accepted, Verdict::accepted, Verdict::accepted, nullptr},
    };
    const ssh::public_key key(sgcl::string(read_data("ed25519.pub")));
    const ssh::public_key cert(sgcl::string(read_data("host-cert.pub")));
    auto dir = temp_dir("kh_oracle");
    for (size_t i = 0; i < rows.size(); ++i) {
        const Row& r = rows[i];
        const std::string file = (dir / ("kh" + std::to_string(i))).string();
        {
            std::ofstream f(file);
            for (const auto& l : r.lines) {
                f << l << "\n";
            }
        }
        const Verdict ours = sgcl_verdict(sshd.port, file, r.certificate ? cert : key);
        const Verdict theirs = openssh_verdict(sshd.port, file, r.certificate);
        EXPECT_EQ(int(ours), int(r.sgcl)) << r.form << ": sgcl " << name(ours) << ", expected " << name(r.sgcl);
        EXPECT_EQ(int(theirs), int(r.openssh)) << r.form << ": OpenSSH " << name(theirs) << ", recorded " << name(r.openssh);
        // a departure from OpenSSH carries its reason, and only one does
        EXPECT_EQ(r.sgcl != r.openssh, r.why != nullptr) << r.form;
        std::printf("known_hosts oracle: %-55s sgcl %-12s OpenSSH %-12s Go %-12s%s%s\n", r.form, name(ours), name(theirs), name(r.go), r.why ? " -- " : "", r.why ? r.why : "");
    }
    std::filesystem::remove_all(dir);
}
