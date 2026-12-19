//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The NTP server's answers read by chrony (Homebrew's chronyd 4.x), an
// independent implementation run, never read: `chronyd -Q` queries the
// server on a loopback port of the test's (no privileges: -Q sets no
// clock), with a configuration in a temporary directory that logs every
// measurement (`log measurements`). Each sample's line says how chrony read
// the answer: the leap indicator, the stratum, its tests of the packet
// (RFC 5905's, all passed: "111 111 1111"), the offset and the delay it
// measured, the root delay and dispersion, the reference id, the mode. The
// server's clock is set 2.5 s ahead of this machine's, so the offset chrony
// finds is the server's word for its time. chronyd runs under the time cap
// of tests/common/capped_run.h; skipped where there is no chronyd. NTS
// (RFC 8915) too: chrony's key exchange over TLS 1.3 with the server, the
// test CA trusted, then its requests authenticated; a server that answers
// only NTS shows that every sample chrony took was one.
#include <tests/types.h>
#include <tests/common/capped_run.h>
#include <tests/common/eventually.h>
#include <tests/common/temp_dir.h>
#include <tests/source_root.h>
#include <sgcl/crypto/crypto.h>
#include <sgcl/io/io.h>
#include <sgcl/net/net.h>
#include <sgcl/net/ntp.h>
#include <sgcl/net/tls.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace {
    std::string chronyd() {
        for (const char* p : {"/opt/homebrew/sbin/chronyd", "/usr/local/sbin/chronyd", "/usr/sbin/chronyd"}) {
            if (std::filesystem::exists(p)) {
                return p;
            }
        }
        return {};
    }

    // One line of chrony's measurements log, by its columns
    struct Sample {
        std::string leap;
        int stratum = 0;
        std::string tests;   // the three groups of test bits, "111 111 1111" when every one passed
        double offset = 0;
        double delay = 0;
        double root_delay = 0;
        double root_dispersion = 0;
        std::string refid;
        std::string mode;
    };

    std::vector<Sample> samples(const std::filesystem::path& log) {
        std::vector<Sample> out;
        std::ifstream in(log);
        std::string line;
        while (std::getline(in, line)) {
            // "2026-11-30 18:16:55 127.0.0.1 N 2 111 111 1111 6 6 0.00 1.500e+00 3.0e-04 2.6e-06 3.9e-03 7.8e-03 C0000201 4B D K"
            std::istringstream s(line);
            std::string date, time, ip, t1, t2, t3, lp, rp, score, peer_disp;
            Sample x;
            if (!(s >> date >> time >> ip >> x.leap >> x.stratum >> t1 >> t2 >> t3 >> lp >> rp >> score >> x.offset >> x.delay >> peer_disp >> x.root_delay >>
                  x.root_dispersion >> x.refid >> x.mode) ||
                ip != "127.0.0.1") {
                continue;
            }
            x.tests = t1 + " " + t2 + " " + t3;
            out.push_back(x);
        }
        return out;
    }

    // chronyd -Q against the server on the port: its output, its samples
    struct Run {
        sgcl_test::capped_run r;
        std::vector<Sample> samples;
    };

    // ke_port: NTS through the key exchange there (the NTP port the exchange names)
    Run query(int port, const std::string& name, int ke_port = 0) {
        const std::filesystem::path dir = sgcl_test::scratch_dir("chrony_" + name);
        const std::string server = ke_port ? "server 127.0.0.1 nts ntsport " + std::to_string(ke_port) + " iburst maxsamples 4\nntstrustedcerts " +
                                                 (source_root() / "tests/net/tls_testdata/ca.pem").string() + "\n"
                                           : "server 127.0.0.1 port " + std::to_string(port) + " iburst maxsamples 4\n";
        std::ofstream(dir / "chrony.conf") << server
                                           << "pidfile " << (dir / "chronyd.pid").string() << "\n"
                                           << "cmdport 0\nport 0\n"
                                           << "logdir " << dir.string() << "\nlog measurements\n";
        Run out;
        // -t: chronyd ends by itself after 30 s without four samples
        out.r = sgcl_test::run_capped("'" + chronyd() + "' -Q -t 30 -f '" + (dir / "chrony.conf").string() + "'", 60, {.merge_err = true});
        out.samples = samples(dir / "measurements.log");
        return out;
    }

    // chronyd's word for this clock against the server's ("System clock
    // wrong by 2.499999 seconds (ignored)") held to NTP's own bound: its
    // estimate is drawn from the samples, each off the server's true offset
    // by at most half its delay (RFC 5905 §8), so it is off by at most half
    // the largest delay among them; 1 ms for the rounding of the six digits
    // it prints and of the timestamps. It was the text "wrong by 2.5", which
    // chronyd's 2.499999 failed in the full tests without optimisation, its
    // samples within the bound (DESIGN 1664)
    void expect_wrong_by(const Run& q, double want) {
        const std::string head = "System clock wrong by ";
        const size_t at = q.r.out.find(head);
        ASSERT_NE(at, std::string::npos) << q.r.out;
        const double said = std::strtod(q.r.out.c_str() + at + head.size(), nullptr);
        double widest = 0;
        for (const Sample& x : q.samples) {
            widest = std::max(widest, x.delay);
        }
        EXPECT_LE(std::fabs(said - want), widest / 2 + 1e-3) << said << " largest delay " << widest << "\n" << q.r.out;
    }

    struct Served {
        net::ntp::server srv;
        net::udp::socket sock = net::udp::bind(sgcl::string("127.0.0.1:0")).value();
        net::listener ke;
        async::task<expected<void, io::error>> serving, exchanging;

        // nts: the key exchange served too, on a listener of its own, with
        // the test certificate of localhost and 127.0.0.1
        explicit Served(const net::ntp::server& s, bool nts = false)
        : srv(s) {
            if (nts) {
                const std::string dir = (source_root() / "tests/net/tls_testdata/").string();
                srv.nts_tls.identities = {net::tls::identity(io::read_text(sgcl::string(dir + "ecdsa.pem")).value(),
                                                             sgcl::span<const sgcl::byte>(crypto::read_secret(sgcl::string(dir + "ecdsa.key")).value()))};
                srv.nts_port = uint16_t(port());
                ke = net::tcp::listen(sgcl::string("127.0.0.1:0")).value();
                exchanging = async::spawn(srv.async_serve_key_exchange(ke));
            }
            serving = async::spawn(srv.async_serve(sock));
        }

        ~Served() {
            srv.close();
            (void)serving.wait();
            if (ke) {
                (void)exchanging.wait();
            }
        }

        int port() const {
            return sock.local_endpoint().port();
        }

        int ke_port() const {
            return ke.local_endpoint().port();
        }
    };
}

// The answers chrony reads: every test passed, the fields as the server set
// them, the offset of its clock within NTP's own bound (RFC 5905 §8: half
// the delay chrony measured, 1 ms for the timestamps' rounding)
TEST(NtpChrony, ChronyReadsTheServersAnswers) {
    if (chronyd().empty()) {
        GTEST_SKIP() << "no chronyd (Homebrew's chrony) on this machine";
    }
    net::ntp::server srv;
    srv.stratum = 3;
    srv.reference_id = sgcl::string("192.0.2.7");
    srv.root_delay = 3906250 * nanosecond;        // 0x100 / 65536 s, exact in the short format
    srv.root_dispersion = 7812500 * nanosecond;   // 0x200 / 65536 s
    srv.clock = [] { return time::detail::now_nanos() + int64_t(2500) * 1000000; };
    Served s(srv);
    auto q = query(s.port(), "good");
    std::printf("[ chrony ] %zu samples; dropped queries: %d\n", q.samples.size(), q.r.capped ? 1 : 0);
    ASSERT_FALSE(q.r.capped) << "a dropped query: chronyd past its cap of 60 s";
    EXPECT_EQ(q.r.status, 0) << q.r.out;
    ASSERT_FALSE(q.samples.empty()) << q.r.out;
    for (const Sample& x : q.samples) {
        EXPECT_EQ(x.leap, "N");
        EXPECT_EQ(x.stratum, 3);
        EXPECT_EQ(x.tests, "111 111 1111");
        EXPECT_EQ(x.refid, "C0000207");   // 192.0.2.7
        EXPECT_EQ(x.mode.substr(0, 1), "4");
        EXPECT_NEAR(x.root_delay, 3.906e-3, 1e-6);
        EXPECT_NEAR(x.root_dispersion, 7.812e-3, 1e-6);
        EXPECT_GE(x.delay, 0);
        EXPECT_LE(std::fabs(x.offset - 2.5), x.delay / 2 + 1e-3) << x.offset << " delay " << x.delay;
    }
    expect_wrong_by(q, 2.5);
    // answered() counts a request after its send returns, and chronyd may
    // read the answer first: waited for, never read at once (DESIGN 1664)
    EXPECT_TRUE(test_wait::eventually([&] { return s.srv.answered() >= q.samples.size(); })) << s.srv.answered();
}

// A server whose clock is not set (leap 3, stratum 16): chrony takes no
// sample of it as a time
TEST(NtpChrony, ChronyRefusesAnUnsynchronizedServer) {
    if (chronyd().empty()) {
        GTEST_SKIP() << "no chronyd (Homebrew's chrony) on this machine";
    }
    net::ntp::server srv;
    srv.unsynchronized = true;
    srv.clock = [] { return time::detail::now_nanos() + int64_t(2500) * 1000000; };
    Served s(srv);
    auto q = query(s.port(), "unsynchronized");
    std::printf("[ chrony ] %zu samples; dropped queries: %d\n", q.samples.size(), q.r.capped ? 1 : 0);
    ASSERT_FALSE(q.r.capped) << "a dropped query: chronyd past its cap of 60 s";
    EXPECT_EQ(q.r.out.find("System clock wrong"), std::string::npos) << q.r.out;
    EXPECT_TRUE(test_wait::eventually([&] { return s.srv.answered() > 0u; }));   // counted after its send
    for (const Sample& x : q.samples) {
        EXPECT_NE(x.tests, "111 111 1111");   // a test failed: the leap and the stratum
    }
}

// NTS: chrony's key exchange with the server, then its requests
// authenticated; the server answers nothing else (require_nts), so every
// sample chrony took is an NTS answer it verified
TEST(NtpChrony, ChronyReadsTheServersNtsAnswers) {
    if (chronyd().empty()) {
        GTEST_SKIP() << "no chronyd (Homebrew's chrony) on this machine";
    }
    net::ntp::server srv;
    srv.stratum = 2;
    srv.reference_id = sgcl::string("192.0.2.9");
    srv.require_nts = true;
    srv.clock = [] { return time::detail::now_nanos() + int64_t(2500) * 1000000; };
    Served s(srv, true);
    auto q = query(s.port(), "nts", s.ke_port());
    // key_exchanges() counts an exchange after its last write, which
    // chronyd may read first: waited for, never read at once (DESIGN 1664)
    EXPECT_TRUE(test_wait::eventually([&] { return s.srv.key_exchanges() >= 1u; }));
    std::printf("[ chrony ] %zu NTS samples, %llu key exchanges; dropped queries: %d\n", q.samples.size(), (unsigned long long)s.srv.key_exchanges(), q.r.capped ? 1 : 0);
    ASSERT_FALSE(q.r.capped) << "a dropped query: chronyd past its cap of 60 s";
    EXPECT_EQ(q.r.status, 0) << q.r.out;
    ASSERT_FALSE(q.samples.empty()) << q.r.out;
    for (const Sample& x : q.samples) {
        EXPECT_EQ(x.leap, "N");
        EXPECT_EQ(x.stratum, 2);
        EXPECT_EQ(x.tests, "111 111 1111");
        EXPECT_EQ(x.refid, "C0000209");   // 192.0.2.9
        EXPECT_LE(std::fabs(x.offset - 2.5), x.delay / 2 + 1e-3) << x.offset << " delay " << x.delay;
    }
    expect_wrong_by(q, 2.5);
}
