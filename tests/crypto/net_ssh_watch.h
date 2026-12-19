//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// What the watch over net's ssh and sftp shares (package 1601;
// net_secret_watch.h): the key exchange's probe heard (src/net/ssh/detail/
// kex.h's KexProbe: K, the DH exponent and every IV, key and MAC key
// derived, at the first exchange and at each re-keying), an SSH private
// key's secrets named to the watch in the forms they lie in memory, the
// simulated network with a server of the library on it, and the client's
// options of a watch (no agent of the machine, no home directory).
#pragma once

#include <sgcl/async/coroutine.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/p384.h>
#include <sgcl/crypto/p521.h>
#include <sgcl/crypto/rsa.h>
#include <sgcl/crypto/sha512.h>
#include <sgcl/net/simulated_network.h>
#include <sgcl/net/socket.h>
#include <sgcl/net/ssh.h>
#include <src/net/ssh/detail/kex.h>
#include <src/net/ssh/keys_state.h>
#include <tests/common/temp_dir.h>
#include <tests/crypto/net_secret_watch.h>

#include <gtest/gtest.h>

#include <atomic>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <optional>
#include <string>

namespace ssh_watch {
    using namespace sgcl;
    using namespace secret_watch;
    namespace ssh = sgcl::net::ssh;

    // What the exchange's probe tells as the exchanges make it, copied into
    // static storage by the hook, which runs on the connections' threads
    // and allocates nothing. An entry holds 512 bytes: group 16's K, the
    // largest secret told
    struct KexHeard {
        struct Entry {
            unsigned char bytes[512];
            size_t n;
        };

        static constexpr size_t Max = 160;
        inline static Entry entries[Max] = {};
        inline static size_t count = 0;
        inline static size_t told = 0;   // every secret told, a duplicate (both ends derive the same) too
        inline static size_t dropped = 0;
        inline static std::atomic_flag lock = ATOMIC_FLAG_INIT;

        static void put(const void* p, size_t n) noexcept {
            while (lock.test_and_set(std::memory_order_acquire)) {
            }
            ++told;
            bool held = false;
            for (size_t i = 0; i < count && !held; ++i) {
                held = entries[i].n == n && std::memcmp(entries[i].bytes, p, n) == 0;
            }
            if (!held) {
                if (count == Max || n > sizeof entries[0].bytes) {
                    ++dropped;
                } else {
                    sgcl::detail::copy_bytes(entries[count].bytes, p, n);
                    entries[count].n = n;
                    ++count;
                }
            }
            lock.clear(std::memory_order_release);
        }

        static void start() noexcept {
            while (lock.test_and_set(std::memory_order_acquire)) {
            }
            for (size_t i = 0; i < count; ++i) {
                crypto::detail::secure_zero(entries[i].bytes, sizeof entries[i].bytes);
            }
            count = 0;
            told = 0;
            dropped = 0;
            lock.clear(std::memory_order_release);
            ssh::detail::KexProbe::heard.store(&put);
        }

        // The hook off, what it heard named to the watch (as group) and
        // zeroed here; the secrets told, duplicates counted
        static size_t stop(Known& k, const char* group) noexcept {
            ssh::detail::KexProbe::heard.store(nullptr);
            while (lock.test_and_set(std::memory_order_acquire)) {
            }
            for (size_t i = 0; i < count; ++i) {
                k.add(group, entries[i].bytes, entries[i].n);
                crypto::detail::secure_zero(entries[i].bytes, sizeof entries[i].bytes);
            }
            EXPECT_EQ(dropped, 0u) << "secrets the exchange's probe told past the hook's room";
            const size_t all = told;
            count = 0;
            lock.clear(std::memory_order_release);
            return all;
        }
    };

    // An Ed25519 key's secrets as they lie: the seed (its files, the
    // agent's request) and its SHA-512's halves, the scalar clamped and the
    // prefix (RFC 8032 5.1.5: what a signing key holds)
    inline void add_ed25519(Known& k, const char* group, span<const byte> seed) {
        k.add(group, seed);
        auto h = crypto::sha512::of(seed);
        unsigned char x[64];
        std::memcpy(x, h.data(), 64);
        crypto::detail::secure_zero(h.data(), 64);
        x[0] &= 248;
        x[31] &= 127;
        x[31] |= 64;
        k.add(group, x, 32);
        k.add(group, x + 32, 32);
        crypto::detail::secure_zero(x, sizeof x);
    }

    // The INTEGERs of an RSA key's PKCS #1 DER (version, n, e, d, p, q,
    // dP, dQ, qInv) as views into the DER, their sign's zero dropped
    inline size_t der_integers(span<const byte> der, span<const byte>* out, size_t most) noexcept {
        const auto* p = reinterpret_cast<const unsigned char*>(der.data());
        const size_t n = der.size();
        size_t at = 0;
        auto length = [&](size_t& len) {
            const unsigned char l = p[at++];
            if (l < 0x80) {
                len = l;
                return;
            }
            len = 0;
            for (int i = 0; i < (l & 0x7F); ++i) {
                len = len << 8 | p[at++];
            }
        };
        size_t len = 0;
        ++at;   // SEQUENCE
        length(len);
        size_t found = 0;
        while (at < n && p[at] == 0x02 && found < most) {
            ++at;
            length(len);
            size_t from = at;
            while (len > 1 && p[from] == 0) {
                ++from;
                --len;
            }
            out[found++] = span<const byte>(der.data() + from, len);
            at = from + len;
        }
        return found;
    }

    // An RSA key's d, p and q, big-endian (its DER) and as a number's words
    // hold them on this machine (the bytes reversed)
    inline void add_rsa(Known& k, const char* group, const crypto::rsa::private_key& key) {
        const crypto::secret_bytes der = key.to_pkcs1_der();
        span<const byte> ints[9];
        const size_t n = der_integers(der.as_span(), ints, 9);
        ASSERT_GE(n, 6u) << group;
        unsigned char le[1024];
        for (size_t i = 3; i < 6; ++i) {
            k.add(group, ints[i]);
            const size_t m = ints[i].size() < sizeof le ? ints[i].size() : sizeof le;
            for (size_t j = 0; j < m; ++j) {
                le[j] = static_cast<unsigned char>(ints[i][m - 1 - j]);
            }
            k.add(group, le, m);
        }
        crypto::detail::secure_zero(le, sizeof le);
    }

    // The secrets of a key of the library's (a white box: the key's pair,
    // read on the test's thread, which is its only user)
    inline void add_key(Known& k, const char* group, const ssh::private_key& key) {
        const ssh::detail::KeyPair& kp = ssh::detail::PrivateKeyAccess::key(key);
        if (kp.ed25519) {
            const auto seed = kp.ed25519->seed();
            add_ed25519(k, group, seed.bytes());
        } else if (kp.p256) {
            Scalar(*kp.p256).add_to(k, group);
        } else if (kp.p384) {
            Scalar(*kp.p384).add_to(k, group);
        } else if (kp.p521) {
            Scalar(*kp.p521).add_to(k, group);
        } else if (kp.rsa) {
            add_rsa(k, group, *kp.rsa);
        } else {
            ADD_FAILURE() << group << ": a key of no kind";
        }
    }

    // The simulated network installed, and the process's view of the user
    // made the test's own for its life: HOME an empty directory of the
    // test's (a client without keys of the program reads ~/.ssh, one
    // without known_hosts ~/.ssh/known_hosts: never the user's), no
    // SSH_AUTH_SOCK (no agent of the machine), USER "watch"; each put back
    // as it was, the directory removed
    struct Network {
        net::simulated_network sim;
        std::filesystem::path home;

        Network()
        : home(sgcl_test::temp_root() / "sgcl_ssh_watch_home") {
            std::filesystem::remove_all(home);
            std::filesystem::create_directories(home / ".ssh");
            keep("HOME", _home);
            keep("SSH_AUTH_SOCK", _sock);
            keep("USER", _user);
            ::setenv("HOME", home.string().c_str(), 1);
            ::unsetenv("SSH_AUTH_SOCK");
            ::setenv("USER", "watch", 1);
            sim.install();
        }

        Network(const Network&) = delete;
        Network& operator=(const Network&) = delete;

        ~Network() {
            restore("HOME", _home);
            restore("SSH_AUTH_SOCK", _sock);
            restore("USER", _user);
            std::error_code e;
            std::filesystem::remove_all(home, e);
        }

    private:
        static void keep(const char* name, std::optional<std::string>& was) {
            if (const char* v = std::getenv(name)) {
                was = std::string(v);
            }
        }

        static void restore(const char* name, const std::optional<std::string>& was) {
            if (was) {
                ::setenv(name, was->c_str(), 1);
            } else {
                ::unsetenv(name);
            }
        }

        std::optional<std::string> _home;
        std::optional<std::string> _sock;
        std::optional<std::string> _user;
    };

    struct Served {
        ssh::server srv;
        net::listener l;
        async::task<expected<void, io::error>> serving;

        explicit Served(const ssh::server& s)
        : srv(s)
        , l(value_of(net::tcp::listen("127.0.0.1:0")))
        , serving(async::spawn(srv.async_serve(l))) {
        }

        Served(const Served&) = delete;
        Served& operator=(const Served&) = delete;

        // A case that stopped half-way (an ASSERT) still ends its server
        ~Served() {
            if (!closed) {
                srv.close();
                (void)serving.wait();
            }
        }

        string address() const {
            return string("127.0.0.1:" + std::to_string(l.local_endpoint().port()));
        }

        // The server closed, its serving ended (server_closed)
        void close() {
            closed = true;
            srv.close();
            auto r = serving.wait();
            EXPECT_FALSE(r.has_value());
        }

    private:
        bool closed = false;
    };

    // A client's options in a watch: the user given, no agent of the
    // machine, the host key taken unchecked (the case that checks it says
    // so), the program's keys and nothing of the home directory
    inline ssh::client::options options(const char* user) {
        ssh::client::options o;
        o.user = string(user);
        o.agent = false;
        o.insecure_ignore_host_key = true;
        o.timeout = 60 * second;
        return o;
    }
}
