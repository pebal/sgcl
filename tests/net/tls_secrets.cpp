//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// No secret of a TLS server in managed memory (the rule that secrets never
// lie there): the identity made from the key's PEM, held in plain memory
// by the test, then an exchange of our client and our server over the
// loopback; the managed pages in use searched (tests/managed_scan.h) for
// the private key's scalar and its DER, and for every traffic secret, key
// and IV the connections took (the install hook of the zeroing probe,
// record.h). Then the same with a client certificate and a session resumed
// (a cache on the client, tickets on the server): the client's key too,
// and every secret of resumption (the derived hook: the resumption master
// secrets, the tickets' PSKs, the ticket key). A control first: a secret
// put in managed memory on purpose is found.
#include <tests/managed_scan.h>
#include <src/net/tls/detail/record.h>
#include <src/net/tls/detail/schedule.h>
#include <src/net/tls/detail/types.h>
#include <tests/source_root.h>

#include <sgcl/crypto/p256.h>
#include <sgcl/io/stream.h>
#include <sgcl/net/tls.h>
#include <tests/common/text_bytes.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>

namespace tls = sgcl::net::tls;
using managed_scan::bytes_t;

namespace {
    std::mutex installed_lock;
    std::vector<bytes_t> installed;   // the traffic secrets, their keys and IVs

    void on_derived(const void* p, size_t n) {
        std::lock_guard<std::mutex> g(installed_lock);
        installed.emplace_back(static_cast<const uint8_t*>(p), static_cast<const uint8_t*>(p) + n);
    }

    void on_install(tls::detail::Cipher c, const tls::detail::Secret& s) {
        std::lock_guard<std::mutex> g(installed_lock);
        installed.emplace_back(s.bytes, s.bytes + s.size);
        tls::detail::TrafficKeys keys;
        tls::detail::traffic_keys(tls::detail::hash_of(c), keys, s, tls::detail::key_size(c));
        installed.emplace_back(keys.key, keys.key + keys.key_size);
        installed.emplace_back(keys.iv, keys.iv + 12);
    }

    std::string testdata(const std::string& name) {
        return (source_root() / "tests/net/tls_testdata" / name).string();
    }

    std::string slurp(const std::string& path) {
        std::ifstream in(path);
        std::stringstream s;
        s << in.rdbuf();
        return s.str();
    }

    // The key's PEM where the test holds it: plain memory
    sgcl::span<const std::byte> key_pem(const std::string& text) {
        return text_bytes(text);
    }

    void one(const net::listener& l, const tls::config& scfg, const tls::config& ccfg, bool resumed);

    // `client_key`: a client certificate (mTLS required) and a second
    // connection that resumes the first's session
    SGCL_NOINLINE void exchange(const std::string& key, const std::string& client_key = "") {
        auto l = net::tcp::listen("127.0.0.1:0");
        ASSERT_TRUE(l.has_value());
        tls::config scfg;
        auto id = tls::identity::from_pem(sgcl::string(slurp(testdata("ecdsa.pem"))), key_pem(key));
        ASSERT_TRUE(id.has_value());
        scfg.identities = {*id};
        tls::config ccfg;
        ccfg.roots = crypto::x509::certificate_pool::from_pem(sgcl::string(slurp(testdata("ca.pem"))));
        ccfg.server_name = sgcl::string("localhost");
        const int rounds = client_key.empty() ? 1 : 2;
        if (!client_key.empty()) {
            scfg.client_auth = tls::client_auth::require;
            scfg.client_roots = ccfg.roots;
            auto cid = tls::identity::from_pem(sgcl::string(slurp(testdata("client_ecdsa.pem"))), key_pem(client_key));
            ASSERT_TRUE(cid.has_value());
            ccfg.identities = {*cid};
            ccfg.session_cache = tls::session_cache();
        }
        for (int round = 0; round < rounds; ++round) {
            one(*l, scfg, ccfg, round == 1);
        }
        (void)l->close();
    }

    SGCL_NOINLINE void one(const net::listener& l, const tls::config& scfg, const tls::config& ccfg, bool resumed) {
        std::thread server([&] {
            auto a = l.accept();
            if (!a) {
                return;
            }
            auto s = tls::server(*a, scfg);
            if (!s) {
                return;
            }
            auto line = s->read_line();
            (void)line;
            (void)s->write(sgcl::string("reply\n"));
            byte buf[4096];
            size_t total = 0;
            while (total < 200000) {
                auto n = s->read(buf);
                if (!n || *n == 0) {
                    break;
                }
                total += *n;
            }
            (void)s->read(buf);
            (void)s->close();
        });
        auto t = net::tcp::connect(l.local_endpoint());
        ASSERT_TRUE(t.has_value());
        auto c = tls::client(*t, ccfg);
        ASSERT_TRUE(c.has_value());
        EXPECT_EQ(tls::state_of(*c)->resumed, resumed);
        ASSERT_TRUE(c->write(sgcl::string("hello\n")).has_value());
        auto reply = c->read_line();
        ASSERT_TRUE(reply && *reply);
        ASSERT_TRUE(c->write(sgcl::string(std::string(200000, 'k'))).has_value());
        (void)c->close();
        server.join();
    }
}

TEST(TlsSecrets, TheScanFindsWhatIsThere) {
    std::vector<bytes_t> patterns = {{0x5e, 0xc2, 0xe7, 0x01, 0x9a, 0x44, 0x71, 0x0d, 0xbe, 0x33, 0x86, 0x27, 0xf0, 0x12, 0xd9, 0x6c,
                                      0x48, 0xa1, 0x3f, 0x77, 0xc5, 0x0b, 0xe2, 0x94, 0x6d, 0x19, 0xab, 0x52, 0x80, 0x3e, 0xf6, 0x2d}};
    sgcl::vector<std::byte> held;
    const size_t found = managed_scan::found_after(patterns, [&] {
        held.assign(reinterpret_cast<const std::byte*>(patterns[0].data()), reinterpret_cast<const std::byte*>(patterns[0].data() + 32));
    });
    EXPECT_EQ(found, 1u);
    std::vector<bytes_t> absent = {bytes_t(patterns[0].rbegin(), patterns[0].rend())};
    EXPECT_EQ(managed_scan::found_after(absent, [] {}), 0u);
}

TEST(TlsSecrets, NoKeyAndNoTrafficSecretInManagedMemory) {
    const std::string key = slurp(testdata("ecdsa.key"));
    // the scalar and the DER of the key, the patterns
    std::vector<bytes_t> patterns;
    {
        auto k = crypto::p256::private_key::from_pem(key_pem(key));
        ASSERT_TRUE(k.has_value());
        auto scalar = k->bytes();
        patterns.emplace_back(reinterpret_cast<const uint8_t*>(scalar.bytes().data()), reinterpret_cast<const uint8_t*>(scalar.bytes().data()) + 32);
        auto der = k->to_pkcs8_der();
        auto d = der.as_span();
        patterns.emplace_back(reinterpret_cast<const uint8_t*>(d.data()), reinterpret_cast<const uint8_t*>(d.data()) + d.size());
    }
    tls::detail::ZeroingProbe::installed.store(&on_install);
    std::vector<size_t> which;
    const size_t found = managed_scan::found_after(
        patterns,
        [&] {
            std::thread([&] { exchange(key); }).join();
            std::lock_guard<std::mutex> g(installed_lock);
            patterns.insert(patterns.end(), installed.begin(), installed.end());
        },
        &which);
    tls::detail::ZeroingProbe::installed.store(nullptr);
    EXPECT_GE(patterns.size(), 2u + 8 * 3);   // the key, and both sides' traffic secrets with their keys and IVs
    std::string names;
    for (size_t i : which) {
        names += i == 0 ? " the key's scalar" : i == 1 ? " the key's DER" : " traffic secret/key/IV " + std::to_string(i - 2);
    }
    EXPECT_EQ(found, 0u) << "in managed memory:" << names;
}

TEST(TlsSecrets, NoResumptionSecretAndNoClientKeyInManagedMemory) {
    const std::string key = slurp(testdata("ecdsa.key"));
    const std::string client_key = slurp(testdata("client_ecdsa.key"));
    std::vector<bytes_t> patterns;
    for (const std::string* k : {&key, &client_key}) {
        auto p = crypto::p256::private_key::from_pem(key_pem(*k));
        ASSERT_TRUE(p.has_value());
        auto scalar = p->bytes();
        patterns.emplace_back(reinterpret_cast<const uint8_t*>(scalar.bytes().data()), reinterpret_cast<const uint8_t*>(scalar.bytes().data()) + 32);
        auto der = p->to_pkcs8_der();
        auto d = der.as_span();
        patterns.emplace_back(reinterpret_cast<const uint8_t*>(d.data()), reinterpret_cast<const uint8_t*>(d.data()) + d.size());
    }
    {
        std::lock_guard<std::mutex> g(installed_lock);
        installed.clear();
    }
    tls::detail::ZeroingProbe::installed.store(&on_install);
    tls::detail::ZeroingProbe::derived.store(&on_derived);
    std::vector<size_t> which;
    size_t derived = 0;
    const size_t found = managed_scan::found_after(
        patterns,
        [&] {
            std::thread([&] { exchange(key, client_key); }).join();
            std::lock_guard<std::mutex> g(installed_lock);
            derived = installed.size();
            patterns.insert(patterns.end(), installed.begin(), installed.end());
        },
        &which);
    tls::detail::ZeroingProbe::installed.store(nullptr);
    tls::detail::ZeroingProbe::derived.store(nullptr);
    // two connections of both sides' traffic secrets, the resumption master
    // secrets of both sides, the PSKs of two tickets each side, the ticket key
    EXPECT_GE(derived, 2u * 8 * 3 + 4 + 4 + 1);
    std::string names;
    for (size_t i : which) {
        names += i < 4 ? " a private key (" + std::to_string(i) + ")" : " a secret " + std::to_string(i - 4);
    }
    EXPECT_EQ(found, 0u) << "in managed memory:" << names;
}

// The end of a connection's work zeroes the secrets it kept for after the
// handshake (RULES 3.17), while the connection itself lives on: the
// exporter's secret (inline in the managed handshake machine: looked for in
// the managed pages, its bytes taken from the key log, EXPORTER_SECRET of
// TLS 1.3, the master secret of CLIENT_RANDOM in 1.2), and each direction's
// keys and the client's resumption master secret (unmanaged: the zeroing
// probe's `wiped` hears of each as it is zeroed, its bytes searched for
// every traffic secret, key, IV and secret of resumption). The collector is
// parked from before the handshake to after the scan, so nothing is zeroed
// by a sweep: on the old code, which zeroed them only when the sweep
// destroyed their holders, the exporter is found, no `wiped` is heard and
// the export after the end still answers. Each end of the work its own
// case (End below): close(), async_close(), a failure of the records (a
// record that does not open written straight to the client's transport:
// bad_record_mac, the client's read fails and its alert goes; the server
// reads the alert; neither connection closed), a failure of the client's
// transport writes (the server gone), and close_write() before close()
// (the write keys zeroed at its close_notify, the exporter not).
namespace {
    struct Ended {
        std::mutex lock;
        size_t wiped = 0;        // `wiped` heard: a secret zeroed while its holder lives on
        size_t handshakes = 0;   // `handshake` heard: a handshake's own state zeroed as it is let go
        size_t found = 0;        // traffic secrets, keys, IVs and secrets of resumption seen in them
    };

    Ended& ended() {
        static Ended e;
        return e;
    }

    void on_wiped(const void* p, size_t n, tls::detail::ZeroingProbe::Kind k) {
        if (k != tls::detail::ZeroingProbe::wiped && k != tls::detail::ZeroingProbe::handshake) {
            return;
        }
        auto& e = ended();
        std::lock_guard<std::mutex> g(e.lock);
        ++(k == tls::detail::ZeroingProbe::wiped ? e.wiped : e.handshakes);
        const uint8_t* b = static_cast<const uint8_t*>(p);
        std::lock_guard<std::mutex> g2(installed_lock);
        for (const bytes_t& s : installed) {
            if (!s.empty() && std::search(b, b + n, s.begin(), s.end()) != b + n) {
                ++e.found;
            }
        }
    }

    bytes_t from_hex(std::string_view h) {
        bytes_t out;
        for (size_t i = 0; i + 1 < h.size(); i += 2) {
            out.push_back(uint8_t(std::stoi(std::string(h.substr(i, 2)), nullptr, 16)));
        }
        return out;
    }

    // The secret of the key log's line with `label`; empty when none
    bytes_t logged(const std::vector<std::string>& lines, const std::string& label) {
        for (const std::string& l : lines) {
            if (l.rfind(label + " ", 0) == 0) {
                std::string_view v(l);
                v = v.substr(v.rfind(' ') + 1);
                while (!v.empty() && (v.back() == '\n' || v.back() == '\r')) {
                    v.remove_suffix(1);
                }
                return from_hex(v);
            }
        }
        return {};
    }

    // How the work ends
    enum class End {
        closed,         // close() at both ends
        async_closed,   // the client's async_close(), the server's close()
        failed,         // a record that does not open: the client's read fails, its alert ends the server's
        write_failed,   // the server closed at once: the client's writes fail in its transport
        half_closed,    // the client's close_write() first, then close() at both ends
    };

    const char* name_of(End e) {
        switch (e) {
        case End::closed: return "closed";
        case End::async_closed: return "async_close";
        case End::failed: return "failed";
        case End::write_failed: return "a write failed";
        case End::half_closed: return "close_write, then closed";
        }
        return "";
    }

    struct EndSeen {
        bool export_before = false;              // the client's export before the end
        bool client_closed_error = false;        // its export after the end: io::errc::closed
        bool server_closed_error = false;
        bool client_read_failed = false;         // failure: the client's read of the record that does not open
        bool server_read_failed = false;         // failure: the server's read of the client's alert
        bool server_export_after_eof = false;    // closed: the server's export after the client's close_notify, before its own close
        bool client_write_failed = false;        // write_failed: a client's write refused by its transport
        bool export_after_close_write = false;   // half_closed: the client's export after its close_write
        size_t wiped_by_close_write = 0;         // half_closed: `wiped` heard during the client's close_write
        size_t wiped_at_end = 0;                 // `wiped` heard by the end, both sides
    };

    size_t wiped_now() {
        std::lock_guard<std::mutex> g(ended().lock);
        return ended().wiped;
    }

    bool closed_error(const expected<crypto::secret_bytes, io::error>& r) {   // the exporter's material is a secret_bytes (DESIGN 975)
        return !r && r.error().code() == io::errc::closed;
    }

    // Our client and server over the loopback: a line each way, the
    // client's export, then the end `how`
    SGCL_NOINLINE void end_of_work(bool tls12, End how, std::vector<std::string>& log, EndSeen& seen) {
        auto l = net::tcp::listen("127.0.0.1:0");
        ASSERT_TRUE(l.has_value());
        tls::config scfg;
        scfg.identities = {tls::identity(sgcl::string(slurp(testdata("ecdsa.pem"))), sgcl::string(slurp(testdata("ecdsa.key"))).as_span())};
        tls::config ccfg;
        ccfg.roots = crypto::x509::certificate_pool::from_pem(sgcl::string(slurp(testdata("ca.pem"))));
        ccfg.server_name = sgcl::string("localhost");
        ccfg.session_cache = tls::session_cache();   // 1.3: the client keeps its resumption master secret for the tickets
        if (tls12) {
            ccfg.max_version = tls::version::tls12;
        }
        io::buffer key_log;
        ccfg.key_log = io::writer(key_log);
        std::atomic<bool> half_seen{false};   // half_closed: the client's checks after close_write done
        std::thread server([&] {
            auto a = l->accept();
            if (!a) {
                return;
            }
            auto s = tls::server(*a, scfg);
            if (!s) {
                return;
            }
            auto line = s->read_line();
            (void)line;
            (void)s->write(sgcl::string("reply\n"));
            byte buf[256];
            if (how == End::write_failed) {
                // gone at once, with no close_notify (the client's reading never ends): the transport closed
                // first, then the connection, whose secrets its close() zeroes; what the client writes next
                // meets a closed socket
                (void)a->close();
                (void)s->close();
                seen.server_closed_error = closed_error(tls::export_keying_material(*s, sgcl::string("EXPERIMENTAL end"), {}, 32));
                return;
            }
            if (how == End::half_closed) {
                half_seen.wait(false);   // nothing read (no close_notify taken) while the client counts its own zeroing
            }
            if (how == End::failed) {
                // an application_data record of 32 bytes that does not open under the client's keys
                std::string junk = {char(23), char(3), char(3), char(0), char(32)};
                junk.append(32, char(0xAA));
                (void)a->write(sgcl::string(junk));
                auto n = s->read(buf);   // the client's alert: the peer's fatal alert
                seen.server_read_failed = !n;
                seen.server_closed_error = closed_error(tls::export_keying_material(*s, sgcl::string("EXPERIMENTAL end"), {}, 32));
                return;   // not closed: the failure alone ends the work
            }
            for (;;) {
                auto n = s->read(buf);
                if (!n || *n == 0) {
                    break;
                }
            }
            // the peer's close_notify ends the reading, not the work: the exporter still answers (NTS-KE exports after it)
            seen.server_export_after_eof = tls::export_keying_material(*s, sgcl::string("EXPERIMENTAL end"), {}, 32).has_value();
            (void)s->close();
            seen.server_closed_error = closed_error(tls::export_keying_material(*s, sgcl::string("EXPERIMENTAL end"), {}, 32));
        });
        auto t = net::tcp::connect(l->local_endpoint());
        ASSERT_TRUE(t.has_value());
        auto c = tls::client(*t, ccfg);
        ASSERT_TRUE(c.has_value());
        ASSERT_TRUE(c->write(sgcl::string("hello\n")).has_value());
        auto reply = c->read_line();
        ASSERT_TRUE(reply && *reply);
        seen.export_before = tls::export_keying_material(*c, sgcl::string("EXPERIMENTAL end"), {}, 32).has_value();
        switch (how) {
        case End::closed:
            (void)c->close();
            break;
        case End::async_closed:
            (void)c->async_close().wait();
            break;
        case End::failed: {
            byte buf[64];
            auto n = c->read(buf);
            seen.client_read_failed = !n;
            break;
        }
        case End::write_failed: {
            // the server closes its end after its reply; the first records may still be taken (the peer's
            // reset comes after them), the later ones fail (a net of 100 000 writes, never the measure)
            const sgcl::string chunk(std::string(16384, 'w'));
            for (int i = 0; i < 100000 && !seen.client_write_failed; ++i) {
                seen.client_write_failed = !c->write(chunk);
            }
            break;
        }
        case End::half_closed: {
            const size_t before = wiped_now();
            EXPECT_TRUE(c->close_write().has_value());   // never an ASSERT here: the server waits for half_seen
            seen.wiped_by_close_write = wiped_now() - before;
            // the write side's end is not the work's: the exporter still answers
            seen.export_after_close_write = tls::export_keying_material(*c, sgcl::string("EXPERIMENTAL end"), {}, 32).has_value();
            half_seen.store(true);
            half_seen.notify_one();
            byte buf[64];
            for (;;) {   // to the server's close_notify
                auto n = c->read(buf);
                if (!n || *n == 0) {
                    break;
                }
            }
            (void)c->close();
            break;
        }
        }
        seen.client_closed_error = closed_error(tls::export_keying_material(*c, sgcl::string("EXPERIMENTAL end"), {}, 32));
        server.join();
        {
            std::lock_guard<std::mutex> g(ended().lock);
            seen.wiped_at_end = ended().wiped;
        }
        (void)l->close();
        std::stringstream text{std::string(key_log.text().as_string_view())};
        for (std::string line; std::getline(text, line);) {
            log.push_back(line);
        }
    }

    void expect_zeroed_at_the_end(bool tls12, End how) {
        SCOPED_TRACE(std::string(tls12 ? "TLS 1.2, " : "TLS 1.3, ") + name_of(how));
        {
            std::lock_guard<std::mutex> g(installed_lock);
            installed.clear();
        }
        {
            std::lock_guard<std::mutex> g(ended().lock);
            ended().wiped = ended().handshakes = ended().found = 0;
        }
        tls::detail::ZeroingProbe::installed.store(&on_install);
        tls::detail::ZeroingProbe::derived.store(&on_derived);
        tls::detail::ZeroingProbe::released.store(&on_wiped);
        std::vector<std::string> log;
        EndSeen seen;
        std::vector<bytes_t> patterns;
        std::vector<size_t> which;
        const size_t found = managed_scan::found_after(
            patterns,
            [&] {
                std::thread([&] { end_of_work(tls12, how, log, seen); }).join();
                bytes_t exporter = logged(log, tls12 ? "CLIENT_RANDOM" : "EXPORTER_SECRET");
                ASSERT_FALSE(exporter.empty()) << "no exporter's secret in the key log";
                patterns.push_back(exporter);
            },
            &which);
        tls::detail::ZeroingProbe::installed.store(nullptr);
        tls::detail::ZeroingProbe::derived.store(nullptr);
        tls::detail::ZeroingProbe::released.store(nullptr);
        EXPECT_TRUE(seen.export_before);
        EXPECT_TRUE(seen.client_closed_error);
        EXPECT_TRUE(seen.server_closed_error);
        if (how == End::failed) {
            EXPECT_TRUE(seen.client_read_failed);
            EXPECT_TRUE(seen.server_read_failed);
        } else if (how == End::write_failed) {
            EXPECT_TRUE(seen.client_write_failed);
        } else {
            EXPECT_TRUE(seen.server_export_after_eof);
        }
        if (how == End::half_closed) {
            EXPECT_EQ(seen.wiped_by_close_write, 1u) << "the client's write keys, at its close_notify";
            EXPECT_TRUE(seen.export_after_close_write);
        }
        if (how == End::write_failed) {
            // the server's read and write keys at its close; the client's write keys at the failure (its
            // reading has not ended: its read keys and resumption secret stay until close())
            EXPECT_GE(seen.wiped_at_end, 3u);
        } else {
            // each side's read and write keys; 1.3's client its resumption master secret too
            EXPECT_GE(seen.wiped_at_end, tls12 ? 4u : 5u);
        }
        std::lock_guard<std::mutex> g(ended().lock);
        EXPECT_EQ(ended().found, 0u) << "a secret in what was zeroed";
        EXPECT_EQ(found, 0u) << "the exporter's secret in managed memory after the end of the work";
    }
}

TEST(TlsSecrets, ExporterKeysAndResumptionSecretZeroedAtClose) {
    expect_zeroed_at_the_end(false, End::closed);
    expect_zeroed_at_the_end(true, End::closed);
}

TEST(TlsSecrets, ExporterKeysAndResumptionSecretZeroedAfterAFailure) {
    expect_zeroed_at_the_end(false, End::failed);
    expect_zeroed_at_the_end(true, End::failed);
}

TEST(TlsSecrets, ExporterKeysAndResumptionSecretZeroedAtAsyncClose) {
    expect_zeroed_at_the_end(false, End::async_closed);
    expect_zeroed_at_the_end(true, End::async_closed);
}

TEST(TlsSecrets, WriteKeysAndExporterZeroedWhenAWriteFails) {
    expect_zeroed_at_the_end(false, End::write_failed);
    expect_zeroed_at_the_end(true, End::write_failed);
}

TEST(TlsSecrets, WriteKeysZeroedAtCloseWriteTheExporterNot) {
    expect_zeroed_at_the_end(false, End::half_closed);
    expect_zeroed_at_the_end(true, End::half_closed);
}

// A handshake that fails (the client trusts no root of the server's chain):
// the keys of the handshake each side installed are zeroed as it fails, its
// connection never made, the collector parked (nothing swept)
TEST(TlsSecrets, KeysZeroedWhenTheHandshakeFails) {
    {
        std::lock_guard<std::mutex> g(installed_lock);
        installed.clear();
    }
    {
        std::lock_guard<std::mutex> g(ended().lock);
        ended().wiped = ended().handshakes = ended().found = 0;
    }
    tls::detail::ZeroingProbe::installed.store(&on_install);
    tls::detail::ZeroingProbe::released.store(&on_wiped);
    std::vector<bytes_t> patterns;
    bool client_failed = false, server_failed = false;
    (void)managed_scan::found_after(patterns, [&] {
        std::thread([&] {
            auto l = net::tcp::listen("127.0.0.1:0");
            ASSERT_TRUE(l.has_value());
            tls::config scfg;
            scfg.identities = {tls::identity(sgcl::string(slurp(testdata("ecdsa.pem"))), sgcl::string(slurp(testdata("ecdsa.key"))).as_span())};
            std::thread server([&] {
                auto a = l->accept();
                if (a) {
                    server_failed = !tls::server(*a, scfg).has_value();
                }
            });
            tls::config ccfg;   // the system's roots: the test's CA not among them
            ccfg.server_name = sgcl::string("localhost");
            auto t = net::tcp::connect(l->local_endpoint());
            ASSERT_TRUE(t.has_value());
            client_failed = !tls::client(*t, ccfg).has_value();
            server.join();
            (void)l->close();
        }).join();
    });
    tls::detail::ZeroingProbe::installed.store(nullptr);
    tls::detail::ZeroingProbe::released.store(nullptr);
    EXPECT_TRUE(client_failed);
    EXPECT_TRUE(server_failed);
    std::lock_guard<std::mutex> g(ended().lock);
    EXPECT_GE(ended().wiped, 4u);   // each side's read and write keys of the handshake
    EXPECT_EQ(ended().found, 0u);
}

// A handshake its driver gives up, never by an alert: the machine's own
// failure (which zeroes its state: the alert of the test above) never runs,
// so the connection gives the machine up as the call fails (_end_failed:
// abandon()), the handshake's own state zeroed and let go (`handshake`
// heard once for each machine, after its schedule and keys are zeroed, the
// installed secrets looked for in it) before tls::client or tls::server
// returns. The transport's end: a relay between our client and our server
// passes the client's flights on and ends both sides as soon as the
// server's first bytes come (the server, its keys installed and its
// schedule held, waits for the client's next flight; the client waits for
// the server's first). The deadline: each side alone against a silent peer
// (handshake_timeout 200 ms). The collector parked from before to after:
// nothing swept; on the code that never gave the machine up, nothing is
// heard
namespace {
    void heard_reset() {
        {
            std::lock_guard<std::mutex> g(installed_lock);
            installed.clear();
        }
        std::lock_guard<std::mutex> g(ended().lock);
        ended().wiped = ended().handshakes = ended().found = 0;
    }

    size_t handshakes_heard() {
        std::lock_guard<std::mutex> g(ended().lock);
        return ended().handshakes;
    }

    tls::config server_config() {
        tls::config scfg;
        scfg.identities = {tls::identity(sgcl::string(slurp(testdata("ecdsa.pem"))), sgcl::string(slurp(testdata("ecdsa.key"))).as_span())};
        return scfg;
    }

    tls::config client_config(bool tls12) {
        tls::config ccfg;
        ccfg.roots = crypto::x509::certificate_pool::from_pem(sgcl::string(slurp(testdata("ca.pem"))));
        ccfg.server_name = sgcl::string("localhost");
        if (tls12) {
            ccfg.max_version = tls::version::tls12;
        }
        return ccfg;
    }

    // Our client to our server through a relay that ends both transports at
    // the server's first bytes; the two results
    SGCL_NOINLINE void given_up_by_the_transport(bool tls12, bool& client_failed, bool& server_failed) {
        auto sl = net::tcp::listen("127.0.0.1:0");
        ASSERT_TRUE(sl.has_value());
        auto rl = net::tcp::listen("127.0.0.1:0");
        ASSERT_TRUE(rl.has_value());
        const tls::config scfg = server_config();
        std::thread server([&] {
            auto a = sl->accept();
            if (a) {
                server_failed = !tls::server(*a, scfg).has_value();
            }
        });
        std::thread relay([&] {
            auto from = rl->accept();
            if (!from) {
                return;
            }
            auto to = net::tcp::connect(sl->local_endpoint());
            if (!to) {
                (void)from->close();
                return;
            }
            std::thread up([&] {   // the client's bytes on, to the end
                byte buf[4096];
                for (;;) {
                    auto n = from->read(buf);
                    if (!n || *n == 0 || !to->write(sgcl::string(std::string(reinterpret_cast<const char*>(buf), *n)))) {
                        break;
                    }
                }
            });
            byte buf[4096];
            (void)to->read(buf);   // the server's first bytes, never passed back
            (void)to->close();
            (void)from->close();
            up.join();
        });
        auto t = net::tcp::connect(rl->local_endpoint());
        ASSERT_TRUE(t.has_value());
        client_failed = !tls::client(*t, client_config(tls12)).has_value();
        relay.join();
        server.join();
        (void)sl->close();
        (void)rl->close();
    }

    // Each side alone against a peer that accepts or connects and says
    // nothing: the handshake's deadline; how many `handshake` each side's
    // failure made heard before its call returned
    SGCL_NOINLINE void given_up_at_the_deadline(bool& client_timed_out, size_t& client_heard, bool& server_timed_out, size_t& server_heard) {
        auto l = net::tcp::listen("127.0.0.1:0");
        ASSERT_TRUE(l.has_value());
        std::thread silent([&] {
            auto a = l->accept();
            if (a) {
                byte buf[4096];
                while (auto n = a->read(buf)) {   // the client's hello taken, nothing answered, to its end
                    if (*n == 0) {
                        break;
                    }
                }
                (void)a->close();
            }
        });
        tls::config ccfg = client_config(false);
        ccfg.handshake_timeout = 200 * millisecond;
        auto t = net::tcp::connect(l->local_endpoint());
        ASSERT_TRUE(t.has_value());
        const size_t before = handshakes_heard();
        auto c = tls::client(*t, ccfg);
        client_heard = handshakes_heard() - before;
        client_timed_out = !c && c.error().is_timeout();
        (void)t->close();
        silent.join();
        tls::config scfg = server_config();
        scfg.handshake_timeout = 200 * millisecond;
        std::thread mute([&] {   // connects, says nothing, waits for the server's end
            auto m = net::tcp::connect(l->local_endpoint());
            if (m) {
                byte buf[64];
                while (auto n = m->read(buf)) {
                    if (*n == 0) {
                        break;
                    }
                }
                (void)m->close();
            }
        });
        auto a = l->accept();
        ASSERT_TRUE(a.has_value());
        const size_t at = handshakes_heard();
        auto s = tls::server(*a, scfg);
        server_heard = handshakes_heard() - at;
        server_timed_out = !s && s.error().is_timeout();
        (void)a->close();
        mute.join();
        (void)l->close();
    }
}

TEST(TlsSecrets, HandshakeSecretsZeroedWhenItsDriverGivesUp) {
    tls::detail::ZeroingProbe::installed.store(&on_install);
    tls::detail::ZeroingProbe::released.store(&on_wiped);
    std::vector<bytes_t> patterns;
    for (bool tls12 : {false, true}) {
        SCOPED_TRACE(tls12 ? "TLS 1.2, the transport's end" : "TLS 1.3, the transport's end");
        heard_reset();
        bool client_failed = false, server_failed = false;
        (void)managed_scan::found_after(patterns, [&] { std::thread([&] { given_up_by_the_transport(tls12, client_failed, server_failed); }).join(); });
        EXPECT_TRUE(client_failed);
        EXPECT_TRUE(server_failed);
        std::lock_guard<std::mutex> g(ended().lock);
        EXPECT_EQ(ended().handshakes, 2u) << "each machine's state zeroed as its driver gave it up";
        EXPECT_EQ(ended().found, 0u) << "an installed secret in a handshake's state after its zeroing";
    }
    {
        SCOPED_TRACE("the deadline");
        heard_reset();
        bool client_timed_out = false, server_timed_out = false;
        size_t client_heard = 0, server_heard = 0;
        (void)managed_scan::found_after(patterns, [&] {
            std::thread([&] { given_up_at_the_deadline(client_timed_out, client_heard, server_timed_out, server_heard); }).join();
        });
        EXPECT_TRUE(client_timed_out);
        EXPECT_TRUE(server_timed_out);
        EXPECT_EQ(client_heard, 1u) << "the client's machine";
        EXPECT_EQ(server_heard, 1u) << "the server's machine";
    }
    tls::detail::ZeroingProbe::installed.store(nullptr);
    tls::detail::ZeroingProbe::released.store(nullptr);
}

// close() beside a read and a write in progress on other threads: each
// direction's keys are zeroed once, by close() when no use runs, else by the
// use in progress as it ends (the gates), and nothing is sealed or opened
// under zeroed keys; the reads and writes after it fail. Twenty rounds, the
// threads mid-stream when close() comes
TEST(TlsSecrets, ZeroedByTheUseInProgressWhenClosedBesideIt) {
    tls::detail::ZeroingProbe::released.store(&on_wiped);
    std::thread([] {
        auto l = net::tcp::listen("127.0.0.1:0");
        ASSERT_TRUE(l.has_value());
        tls::config scfg;
        scfg.identities = {tls::identity(sgcl::string(slurp(testdata("ecdsa.pem"))), sgcl::string(slurp(testdata("ecdsa.key"))).as_span())};
        tls::config ccfg;
        ccfg.roots = crypto::x509::certificate_pool::from_pem(sgcl::string(slurp(testdata("ca.pem"))));
        ccfg.server_name = sgcl::string("localhost");
        for (int round = 0; round < 20; ++round) {
            {
                std::lock_guard<std::mutex> g(ended().lock);
                ended().wiped = ended().handshakes = ended().found = 0;
            }
            std::thread server([&] {
                auto a = l->accept();
                if (!a) {
                    return;
                }
                auto s = tls::server(*a, scfg);
                if (!s) {
                    return;
                }
                std::thread writer([&] {
                    const sgcl::string chunk(std::string(4096, 's'));
                    while (s->write(chunk)) {
                    }
                });
                byte buf[4096];
                for (;;) {
                    auto n = s->read(buf);
                    if (!n || *n == 0) {
                        break;
                    }
                }
                (void)s->close();
                writer.join();
            });
            auto t = net::tcp::connect(l->local_endpoint());
            ASSERT_TRUE(t.has_value());
            auto c = tls::client(*t, ccfg);
            ASSERT_TRUE(c.has_value());
            std::atomic<size_t> read{0}, written{0};
            std::thread reader([&] {
                byte buf[4096];
                for (;;) {
                    auto n = c->read(buf);
                    if (!n || *n == 0) {
                        break;
                    }
                    read += *n;
                }
            });
            std::thread writer([&] {
                const sgcl::string chunk(std::string(4096, 'c'));
                for (;;) {
                    auto n = c->write(chunk);
                    if (!n) {
                        break;
                    }
                    written += *n;
                }
            });
            // both directions under way (a net of 30 s, never the measure)
            for (int i = 0; i < 30000 && (read.load() < 65536 || written.load() < 65536); ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            EXPECT_GE(read.load(), 65536u);
            EXPECT_GE(written.load(), 65536u);
            (void)c->close();
            reader.join();
            writer.join();
            server.join();
            EXPECT_FALSE(c->write(sgcl::string("after")).has_value());
            std::lock_guard<std::mutex> g(ended().lock);
            EXPECT_GE(ended().wiped, 4u) << "round " << round;   // each side's read and write keys
            EXPECT_EQ(ended().found, 0u);
        }
        (void)l->close();
    }).join();
    tls::detail::ZeroingProbe::released.store(nullptr);
}
