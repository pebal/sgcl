//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The secret surface of net::ssh under the watch (package 1601; RULES 3.17,
// section 13 point 3; net_secret_watch.h, net_ssh_watch.h): a private key
// made of each kind, read from each of its files (OpenSSH's own with and
// without a passphrase, PEM's PKCS #8, SEC 1 and PKCS #1), refused, written,
// signing and closed; an agent's add of keys; the logins of a client of the
// library against a server of the library (a key, a password, the answers of
// keyboard-interactive, each refused once too), every connect form, the
// sessions, the forwardings and the keepalive over the connection, SOCKS5
// gateways with RFC 1929's password, a re-keying, a host key refused
// half-way through the exchange, the server's close; group 14's exchange
// with its exponent. Every exchange runs over the simulated network, in
// memory: no TCP socket of the machine (a SOCKS5 client reaches its gateway
// on a Unix socket of the test's: through_gateway says why), no agent of
// the machine (the agent's case talks to one of the test's own over a pair
// of ends in memory), no home directory (the process's HOME is a directory
// of the test's for the case's life). The secrets each watch searches for:
// the keys the test made or read back from the library's own pairs, the
// passphrases, the bcrypt_pbkdf key and IV of each passphrase's file, the
// passwords, the SOCKS5 password and the answers, and what the exchange's
// probe tells (K, the DH exponent, every IV, key and MAC key), each in a
// block freed on any thread during the road and its collection, and in the
// managed pages.
#include <sgcl/async/coroutine.h>
#include <sgcl/core/clock.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/p384.h>
#include <sgcl/crypto/p521.h>
#include <sgcl/crypto/rsa.h>
#include <sgcl/net/socket.h>
#include <sgcl/net/socks5.h>
#include <sgcl/net/ssh.h>
#include <src/crypto/detail/bcrypt_pbkdf.h>
#include <src/crypto/detail/ct_text.h>
#include <src/net/ssh/agent_state.h>
#include <src/net/ssh/client_state.h>
#include <tests/crypto/net_ssh_watch.h>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>

using namespace sgcl;
using namespace secret_watch;
using namespace ssh_watch;

namespace {
    // The secrets of the case: text that shares no piece of twelve bytes
    // with anything else the case writes (a banner, a signal's message, an
    // error), so that a hit is the secret's own
    constexpr std::string_view Passphrase = "Qx7!pL2#vB9-kT4r_wM8";
    constexpr std::string_view WrongPassphrase = "w9#Lk2!Hv3-zN6p_Ys1";
    constexpr std::string_view Password = "Zq8#vL2!Mn5-Rt9x_Pa4";
    constexpr std::string_view WrongPassword = "3k!Rf7#Pw2-Gd5q_Lc8";
    constexpr std::string_view Answer = "49170235-Xb8!Jh2_Vq6";
    constexpr std::string_view SocksPassword = "Hn4#Wd8!Kz1-Qs6_Tf3x";

    // --- the text of key files, on the stack -------------------------------

    // A PEM text of DER written into `out` through crypto's constant-time
    // coder (RULES 3.17), lines of 64; its length
    struct Pem {
        char text[4096];
        size_t n = 0;

        Pem() = default;
        Pem(const Pem&) = delete;
        Pem& operator=(const Pem&) = delete;

        ~Pem() {
            crypto::detail::secure_zero(text, sizeof text);
        }

        void put(std::string_view s) noexcept {
            sgcl::detail::copy_bytes(text + n, s.data(), s.size());
            n += s.size();
        }

        void write(const char* label, span<const byte> der) noexcept {
            put("-----BEGIN ");
            put(label);
            put("-----\n");
            const auto* p = reinterpret_cast<const unsigned char*>(der.data());
            for (size_t i = 0; i < der.size(); i += 48) {
                const size_t line = der.size() - i < 48 ? der.size() - i : 48;
                n += crypto::detail::ct_text::base64_encode(p + i, line, text + n);
                text[n++] = '\n';
            }
            put("-----END ");
            put(label);
            put("-----\n");
        }

        span<const byte> bytes() const noexcept {
            return span<const byte>(reinterpret_cast<const byte*>(text), n);
        }
    };

    uint32_t load32(const unsigned char* p) noexcept {
        return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
    }

    // The key and IV bcrypt_pbkdf derived for a passphrase's OpenSSH file
    // (PROTOCOL.key: the salt and the rounds in the kdfoptions, public), the
    // way the library derives them, named to the watch: the file's header
    // decoded on the stack (the private section ciphertext)
    void add_file_key(Known& k, const char* group, span<const byte> file, std::string_view passphrase) {
        const std::string_view t(reinterpret_cast<const char*>(file.data()), file.size());
        const size_t from = t.find('\n') + 1;
        const size_t to = t.find("-----END");
        ASSERT_NE(to, std::string_view::npos);
        unsigned char blob[4096];
        size_t n = 0;
        ASSERT_LE((to - from + 3) / 4 * 3, sizeof blob);
        ASSERT_TRUE(crypto::detail::ct_text::base64_decode_lenient(t.data() + from, to - from, blob, &n));
        ASSERT_GE(n, 64u);
        size_t at = 15;   // "openssh-key-v1\0"
        auto skip = [&] {
            at += 4 + load32(blob + at);
        };
        skip();   // the cipher's name
        skip();   // the KDF's
        at += 4;  // the kdfoptions' length
        const uint32_t salt_n = load32(blob + at);
        const unsigned char* salt = blob + at + 4;
        const uint32_t rounds = load32(blob + at + 4 + salt_n);
        unsigned char kiv[48];
        ASSERT_TRUE(crypto::detail::bcrypt_pbkdf(reinterpret_cast<const uint8_t*>(passphrase.data()), passphrase.size(), salt, salt_n, rounds, kiv, 48));
        k.add(group, kiv, 32);
        k.add(group, kiv + 32, 16);
        crypto::detail::secure_zero(kiv, sizeof kiv);
        crypto::detail::secure_zero(blob, sizeof blob);
    }

    std::string temp_path(const char* name) {
        const auto dir = sgcl_test::temp_root() / "sgcl_ssh_watch_keys";
        std::filesystem::create_directories(dir);
        return (dir / name).string();
    }
}

// --- the helper's own test -------------------------------------------------------

namespace {
    // The bytes of a key's own OpenSSH file without a passphrase (its
    // private section in the clear: the seed, the scalar, d, p, q and iqmp),
    // decoded on the stack; their length
    size_t file_bytes(const ssh::private_key& key, unsigned char* out, size_t room) {
        const crypto::secret_text text = key.to_openssh();
        const std::string_view t = text.as_string_view();
        const size_t from = t.find('\n') + 1;
        const size_t to = t.find("-----END");
        size_t n = 0;
        if (to == std::string_view::npos || (to - from + 3) / 4 * 3 > room ||
            !crypto::detail::ct_text::base64_decode_lenient(t.data() + from, to - from, out, &n)) {
            ADD_FAILURE() << "a key file that does not read";
            return 0;
        }
        return n;
    }

    // A watch over `named`'s secrets as add_key names them, whose road
    // leaves `shown`'s file in managed memory (a vector the road lets go of,
    // its block still in the pages when they are searched)
    Outcome key_file_left(const ssh::private_key& named, const ssh::private_key& shown) {
        unsigned char bytes[4096];
        const size_t n = file_bytes(shown, bytes, sizeof bytes);
        Known k;
        add_key(k, "key", named);
        const Outcome o = run(k, false, [&] {
            vector<byte> left(n);
            sgcl::detail::copy_bytes(left.data(), bytes, n);
        });
        crypto::detail::secure_zero(bytes, sizeof bytes);
        return o;
    }
}

// add_key's secrets are what a key holds (net_ssh_watch.h), both ways: of
// each kind, the key's own file in the managed pages is found, the file of
// another key of the kind is not. A part named in a form the key does not
// hold would let every key case of this file pass without looking
TEST(NetSshSecretsWatch_Tests, TheKeysPartsAreWhatItsFileHolds) {
    const ssh::key_type kinds[] = {ssh::key_type::ed25519, ssh::key_type::ecdsa_p256, ssh::key_type::ecdsa_p384, ssh::key_type::ecdsa_p521,
                                   ssh::key_type::rsa};
    for (const ssh::key_type kind : kinds) {
        ssh::private_key key = ssh::private_key::generate(kind, 2048);
        ssh::private_key other = ssh::private_key::generate(kind, 2048);
        // the control first: a swept slot keeps its bytes until it is
        // reused (RULES 3.16), so after the key's own file it would see that
        const Outcome control = key_file_left(key, other);
        EXPECT_EQ(control.managed, 0u) << "kind " << int(kind) << ": another key's file taken for this one's: " << control.managed_found;
        EXPECT_EQ(control.freed.with_secret, 0u) << "kind " << int(kind);
        const Outcome seen = key_file_left(key, key);
        EXPECT_GT(seen.managed, 0u) << "kind " << int(kind) << ": the key's own file not found";
        key.close();
        other.close();
    }
}

// --- the private keys ----------------------------------------------------------

// Every reader and maker of a key (generate of each kind, from_key of each
// kind, parse of OpenSSH's file with and without a passphrase and of PEM's
// PKCS #8, SEC 1 and PKCS #1, load of a file save wrote, with and without a
// passphrase), its refusals (no passphrase, a wrong one, a damaged file, a
// missing file, RSA's size out of range), the holder's own (public_key,
// type, comment, with_comment, sign, to_openssh, save) and close() of each,
// after which its own refuse: the keys, the passphrase and the files' derived
// keys nowhere
TEST(NetSshSecretsWatch_Tests, PrivateKeysLeaveNoKeyBehind) {
    const auto ed = crypto::ed25519::private_key::generate();
    const auto p256 = crypto::p256::private_key::generate();
    const auto p384 = crypto::p384::private_key::generate();
    const auto p521 = crypto::p521::private_key::generate();
    const auto rsa = crypto::rsa::private_key::generate(2048);
    Known k;
    {
        const auto seed = ed.seed();
        add_ed25519(k, "program's keys", seed.bytes());
    }
    Scalar(p256).add_to(k, "program's keys");
    Scalar(p384).add_to(k, "program's keys");
    Scalar(p521).add_to(k, "program's keys");
    add_rsa(k, "program's rsa", rsa);
    k.add("passphrase", Passphrase);
    const std::string plain_path = temp_path("plain");
    const std::string sealed_path = temp_path("sealed");
    size_t made = 0;
    const Outcome o = run(k, false, [&] {
        vector<ssh::private_key> keys;
        // made here: their secrets read from the library's pairs
        keys.push_back(ssh::private_key::generate());
        keys.push_back(ssh::private_key::generate(ssh::key_type::ecdsa_p256));
        keys.push_back(ssh::private_key::generate(ssh::key_type::ecdsa_p384));
        keys.push_back(ssh::private_key::generate(ssh::key_type::ecdsa_p521));
        keys.push_back(ssh::private_key::generate(ssh::key_type::rsa, 2048));
        for (size_t i = 0; i < keys.size(); ++i) {
            add_key(k, i == 4 ? "generated rsa" : "generated", keys[i]);
        }
        EXPECT_THROW((void)ssh::private_key::generate(ssh::key_type::rsa, 1024), std::invalid_argument);
        // the program's keys
        keys.push_back(ssh::private_key::from_key(ed, "watch ed25519"));
        keys.push_back(ssh::private_key::from_key(p256, "watch p256"));
        keys.push_back(ssh::private_key::from_key(p384, "watch p384"));
        keys.push_back(ssh::private_key::from_key(p521, "watch p521"));
        keys.push_back(ssh::private_key::from_key(rsa, "watch rsa"));
        // OpenSSH's file of each, read back, with and without a passphrase
        for (size_t i = 5; i < 10; ++i) {
            const crypto::secret_text plain = keys[i].to_openssh();
            const crypto::secret_text sealed = keys[i].to_openssh(Passphrase);
            add_file_key(k, "file keys", sealed.as_span(), Passphrase);
            auto a = ssh::private_key::parse(plain.as_span());
            auto b = ssh::private_key::parse(sealed.as_span(), Passphrase);
            EXPECT_TRUE(a.has_value() && b.has_value()) << i;
            if (a && b) {
                EXPECT_EQ(a->public_key(), keys[i].public_key());
                EXPECT_EQ(b->public_key(), keys[i].public_key());
                keys.push_back(*a);
                keys.push_back(*b);
            }
            // refused: no passphrase, a wrong one, the plain file's last
            // character before its end line one outside the alphabet, so
            // that the rest, the key among it, was decoded first (a copy on
            // the stack)
            EXPECT_FALSE(ssh::private_key::parse(sealed.as_span()).has_value());
            EXPECT_FALSE(ssh::private_key::parse(sealed.as_span(), WrongPassphrase).has_value());
            Pem damaged;
            damaged.put(plain.as_string_view());
            const size_t end = std::string_view(damaged.text, damaged.n).find("-----END");
            ASSERT_NE(end, std::string_view::npos);
            damaged.text[end - 2] = '!';
            EXPECT_FALSE(ssh::private_key::parse(damaged.bytes()).has_value());
        }
        // PEM's forms: PKCS #8 (the program's export), SEC 1, PKCS #1
        {
            const crypto::secret_text pkcs8 = p256.to_pem();
            auto a = ssh::private_key::parse(pkcs8.as_span());
            Pem sec1;
            const crypto::secret_bytes der = p384.to_sec1_der();
            sec1.write("EC PRIVATE KEY", der.as_span());
            auto b = ssh::private_key::parse(sec1.bytes());
            Pem pkcs1;
            const crypto::secret_bytes rder = rsa.to_pkcs1_der();
            pkcs1.write("RSA PRIVATE KEY", rder.as_span());
            auto c = ssh::private_key::parse(pkcs1.bytes());
            EXPECT_TRUE(a.has_value() && b.has_value() && c.has_value());
            for (auto* x : {&a, &b, &c}) {
                if (*x) {
                    keys.push_back(**x);
                }
            }
            EXPECT_FALSE(ssh::private_key::parse(bytes_of("-----BEGIN PRIVATE KEY-----\nMIGHAgEAMBMGByqGSM49\n-----END PRIVATE KEY-----\n")).has_value());
        }
        // a file written and read back, both ways; a missing one
        ASSERT_TRUE(keys[5].save(plain_path).has_value());
        ASSERT_TRUE(keys[9].save(sealed_path, Passphrase).has_value());
        auto loaded = ssh::private_key::load(plain_path);
        auto opened = ssh::private_key::load(sealed_path, Passphrase);
        ASSERT_TRUE(loaded.has_value() && opened.has_value());
        EXPECT_EQ(loaded->public_key(), keys[5].public_key());
        EXPECT_EQ(opened->public_key(), keys[9].public_key());
        EXPECT_FALSE(ssh::private_key::load(sealed_path, WrongPassphrase).has_value());
        EXPECT_FALSE(ssh::private_key::load(temp_path("missing")).has_value());
        keys.push_back(*loaded);
        keys.push_back(*opened);
        {
            Pem sealed;   // the file save wrote, its derived key named
            FILE* f = std::fopen(sealed_path.c_str(), "rb");
            ASSERT_NE(f, nullptr);
            setvbuf(f, nullptr, _IONBF, 0);   // no buffer of stdio's
            sealed.n = std::fread(sealed.text, 1, sizeof sealed.text, f);
            std::fclose(f);
            add_file_key(k, "file keys", sealed.bytes(), Passphrase);
        }
        // the holder's own
        for (auto& key : keys) {
            EXPECT_TRUE((bool)key);
            EXPECT_TRUE((bool)key.public_key());
            (void)key.type();
            (void)key.comment();
            const vector<byte> sig = key.sign(bytes_of("data the watch signs"));
            EXPECT_TRUE(key.public_key().verify(bytes_of("data the watch signs"), span<const byte>(sig.data(), sig.size())));
        }
        const ssh::private_key renamed = keys[0].with_comment("renamed");
        EXPECT_EQ(renamed.comment().as_string_view(), "renamed");
        keys.push_back(renamed);
        made = keys.size();
        // the end of their work: each zeroed now, then refused
        for (auto& key : keys) {
            key.close();
            key.close();   // a second does nothing
        }
        EXPECT_THROW((void)keys[0].sign(bytes_of("x")), std::logic_error);
        EXPECT_THROW((void)keys[0].to_openssh(), std::logic_error);
        EXPECT_THROW((void)keys[0].with_comment("again"), std::logic_error);
        EXPECT_FALSE(keys[0].save(plain_path).has_value());
        EXPECT_TRUE((bool)keys[0].public_key());   // the public half answers as before
        ssh::private_key empty;
        EXPECT_FALSE((bool)empty);
        empty.close();
    });
    EXPECT_EQ(made, 26u);
    EXPECT_EQ(k.parts_of("file keys"), 12u);   // six files under a passphrase: a key and an IV each
    expect_clean("ssh::private_key", k, o);
    std::error_code e;
    std::filesystem::remove_all(sgcl_test::temp_root() / "sgcl_ssh_watch_keys", e);
}

// --- the agent ------------------------------------------------------------------

namespace {
    // The agent's side of the pair in memory: the test's own agent, which
    // reads each request into static storage (no block of the library's or
    // of operator new) and answers it: an add or a removal success, a list
    // empty, anything else a failure; zeroed when the watch is done
    struct AgentInbox {
        inline static unsigned char request[16384] = {};
        inline static size_t adds = 0;
    };

    void serve_agent(const net::connection& c, size_t requests) {
        for (size_t i = 0; i < requests; ++i) {
            unsigned char len[4];
            auto r = c.read_full(span<byte>(reinterpret_cast<byte*>(len), 4));
            if (!r || *r != 4) {
                return;
            }
            const uint32_t n = load32(len);
            if (n == 0 || n > sizeof AgentInbox::request) {
                return;
            }
            auto body = c.read_full(span<byte>(reinterpret_cast<byte*>(AgentInbox::request), n));
            if (!body || *body != n) {
                return;
            }
            const unsigned char type = AgentInbox::request[0];
            unsigned char answer[9] = {0, 0, 0, 1, ssh::detail::AgentFailure};
            size_t size = 5;
            if (type == ssh::detail::AgentAddIdentity || type == ssh::detail::AgentAddIdConstrained) {
                ++AgentInbox::adds;
                answer[4] = ssh::detail::AgentSuccess;
            } else if (type == ssh::detail::AgentRemoveAllIdentities) {
                answer[4] = ssh::detail::AgentSuccess;
            } else if (type == ssh::detail::AgentRequestIdentities) {
                answer[3] = 5;
                answer[4] = ssh::detail::AgentIdentitiesAnswer;   // and a count of 0
                size = 9;
            }
            (void)c.write(span<const byte>(reinterpret_cast<const byte*>(answer), size));
        }
    }
}

// add and async_add of keys of three kinds, for good and for a time, a task
// made and dropped before it ran, a closed key's refusal: the keys nowhere
// but in the agent's own storage (the test's)
TEST(NetSshSecretsWatch_Tests, AgentAddsLeaveNoKeyBehind) {
    vector<ssh::private_key> keys = {
        ssh::private_key::generate(),
        ssh::private_key::generate(ssh::key_type::ecdsa_p256),
        ssh::private_key::generate(ssh::key_type::rsa, 2048),
    };
    Known k;
    add_key(k, "keys", keys[0]);
    add_key(k, "keys", keys[1]);
    add_key(k, "rsa key", keys[2]);
    AgentInbox::adds = 0;
    const Outcome o = run(k, false, [&] {
        auto [mine, theirs] = net::connection::in_memory();
        tracked_ptr<ssh::detail::AgentState> s = make_tracked<ssh::detail::AgentState>();
        s->c = mine;
        s->path = string("the watch's agent");
        const ssh::agent a = ssh::detail::AgentAccess::make(s);
        auto adding = async::spawn([a, keys]() -> async::task<size_t> {
            size_t added = 0;
            for (const auto& key : keys) {
                added += co_await a.async_add(key) ? 1 : 0;
                added += co_await a.async_add(key, 60 * second) ? 1 : 0;
            }
            co_return added;
        });
        serve_agent(theirs, 6);
        EXPECT_EQ(adding.wait(), 6u);
        // the blocking form, on a thread of the pool, the agent here
        auto blocking = async::spawn([a, key = keys[0]]() -> async::task<bool> {
            co_return co_await async::spawn_blocking([a, key] { return a.add(key).has_value(); });
        });
        serve_agent(theirs, 1);
        EXPECT_TRUE(blocking.wait());
        (void)a.async_add(keys[1]);   // made and dropped before it ran: its request zeroed
        auto listed = async::spawn(a.async_list());
        serve_agent(theirs, 1);
        EXPECT_TRUE(listed.wait().has_value());
        for (auto& key : keys) {
            key.close();
        }
        EXPECT_FALSE(a.add(keys[0]).has_value());   // closed: refused before a request
        EXPECT_TRUE(a.close().has_value());
        (void)theirs.close();
    });
    EXPECT_EQ(AgentInbox::adds, 7u);
    crypto::detail::secure_zero(AgentInbox::request, sizeof AgentInbox::request);
    expect_clean("ssh::agent's add", k, o);
}

// --- the client and the server ------------------------------------------------

namespace {
    // The connections the server dials for a client (direct-tcpip): a line
    // read from each and sent back, until the listener is closed
    async::task<> echo(net::listener l) {
        for (;;) {
            auto c = co_await l.async_accept();
            if (!c) {
                co_return;
            }
            auto line = co_await c->async_read_line();
            if (line && *line) {
                (void)co_await c->async_write(string(std::string((*line)->as_string_view()) + "\n"));
            }
            (void)c->close();
        }
    }

    // The server's getters, run once a session (none carries a secret: the
    // session's facts, its streams)
    void session_facts(const ssh::server_session& s) {
        EXPECT_TRUE((bool)s);
        EXPECT_FALSE(s.user().empty());
        (void)s.kind();
        (void)s.forced_command();
        (void)s.command();
        (void)s.original_command();
        (void)s.subsystem();
        (void)s.pty();
        (void)s.env();
        (void)s.last_signal();
        (void)s.stop();
        (void)s.remote_endpoint();
        (void)s.key();
        (void)s.window_changes();
    }

    // A session's work as the task handler does it: the input read whole
    // and sent back, a line on stderr, the end by a status or a signal
    async::task<> async_handler(ssh::server_session s) {
        session_facts(s);
        auto ag = co_await s.async_agent();   // refused: the client did not ask for its agent
        EXPECT_FALSE(ag.has_value());
        if (s.command().as_string_view() == "stream") {
            // each piece sent back as it comes, until the input ends or the
            // connection does
            vector<byte> piece(32768);
            for (;;) {
                auto got = co_await s.input().async_read(piece.as_slice());
                if (!got || *got == 0) {
                    break;
                }
                if (!co_await s.output().async_write(piece.as_slice().first(*got))) {
                    break;
                }
            }
            (void)co_await s.async_exit(0);
            co_return;
        }
        auto in = co_await s.input().async_read_all();
        if (in && !in->empty()) {
            (void)co_await s.output().async_write(in->as_slice());
        }
        (void)co_await s.error_output().async_write(string("e"));
        if (s.command().as_string_view() == "signal") {
            (void)co_await s.async_exit_signal("TERM", false, "the watch's signal");
        } else {
            (void)co_await s.async_exit(0);
        }
    }

    // The same through the blocking forms, on a thread of the pool
    void plain_handler(ssh::server_session s) {
        session_facts(s);
        EXPECT_FALSE(s.agent().has_value());
        auto in = s.input().read_all();
        if (in && !in->empty()) {
            (void)s.output().write(span<const byte>(in->data(), in->size()));
        }
        (void)s.error_output().write(string("e"));
        if (s.command().as_string_view() == "signal") {
            (void)s.exit_signal("TERM", true, "the watch's signal");
        } else {
            (void)s.exit(3);
        }
    }

    // A server's settings: its host keys, a key, a password and the answer
    // of keyboard-interactive taken, the forwardings allowed
    void configure(ssh::server& srv, const vector<ssh::private_key>& host_keys, const ssh::public_key& user_key) {
        srv.host_keys = host_keys;
        srv.check_password = [](const string& user, string_view pw) {
            return user.as_string_view() == "watch" && pw == Password;
        };
        srv.check_public_key = [user_key](const string&, const ssh::public_key& key) {
            return key == user_key;
        };
        srv.check_keyboard_interactive = [](const string&, const vector<crypto::secret_text>& answers) {
            return answers.size() == 1 && answers[0].as_string_view() == Answer;
        };
        srv.allow_direct_tcpip = [](const string&, const string&, uint16_t) {
            return true;
        };
        srv.allow_tcpip_forward = [](const string&, const string&, uint16_t) {
            return true;
        };
        srv.banner = string("the watch's banner\r\n");
        srv.on_error = [](const string&) {
        };
        srv.penalties = nullopt;   // the refusals of the case would close the address
    }

    // The client's sessions through the blocking forms: an exec with its
    // environment and terminal, a window change and a signal, its input
    // sent and its output read back; a shell; a subsystem; a session closed
    void sessions(const ssh::client& c) {
        auto r = c.run("run");
        ASSERT_TRUE(r.has_value()) << r.error().message().as_string_view();
        EXPECT_EQ(r->err.as_string_view(), "e");
        const char* kinds[] = {"exec", "shell", "subsystem"};
        for (const char* kind : kinds) {
            auto s = c.open_session();
            ASSERT_TRUE(s.has_value());
            EXPECT_TRUE((bool)*s);
            (void)s->set_env("WATCH", "1");
            (void)s->request_pty();
            if (kind[0] == 'e') {
                EXPECT_TRUE(s->exec("signal").has_value());
            } else if (kind[0] == 's' && kind[1] == 'h') {
                EXPECT_TRUE(s->shell().has_value());
            } else {
                EXPECT_TRUE(s->subsystem("watch").has_value());
            }
            (void)s->window_change(100, 40);
            (void)s->signal("INT");
            EXPECT_TRUE(s->input().write(string("input of the session")).has_value());
            EXPECT_TRUE(s->close_input().has_value());
            auto out = s->output().read_all();
            auto err = s->error_output().read_all();
            EXPECT_TRUE(out.has_value() && err.has_value());
            auto st = s->wait();
            EXPECT_TRUE(st.has_value());
            (void)s->close();
        }
        ssh::session none;
        EXPECT_FALSE((bool)none);
    }

    // The same through the task forms, and the forwardings and the
    // keepalive of both forms
    async::task<bool> async_sessions(ssh::client c, string at) {
        auto s = co_await c.async_open_session();
        if (!s) {
            co_return false;
        }
        (void)co_await s->async_set_env("WATCH", "2");
        (void)co_await s->async_request_pty();
        if (!co_await s->async_exec("async")) {
            co_return false;
        }
        (void)co_await s->async_window_change(90, 30);
        (void)co_await s->async_signal("HUP");
        (void)co_await s->input().async_write(string("async input"));
        (void)co_await s->async_close_input();
        (void)co_await s->output().async_read_all();
        auto st = co_await s->async_wait();
        for (int which = 0; which < 2; ++which) {
            auto t = co_await c.async_open_session();
            if (!t) {
                co_return false;
            }
            auto started = which == 0 ? co_await t->async_shell() : co_await t->async_subsystem("watch");
            auto closed = co_await t->async_close_input();
            auto ended = co_await t->async_wait();
            if (!started || !closed || !ended) {
                co_return false;
            }
        }
        auto r = co_await c.async_run("async run");
        auto k = co_await c.async_keepalive();
        auto d = co_await c.async_dial(at);
        if (d) {
            (void)d->close();
        }
        auto l = co_await c.async_listen("127.0.0.1:0");
        if (l) {
            (void)l->close();
        }
        co_return st.has_value() && r.has_value() && k.has_value();
    }

    // A program's SOCKS5 server for a gateway through the connection:
    // RFC 1929's username and password; `asked` counts authenticate's calls
    net::socks5::server gateway(std::atomic<int>& asked) {
        net::socks5::server p;
        p.authenticate = [&asked](const string& user, string_view password) {
            asked.fetch_add(1);
            return user.as_string_view() == "gateway-user" && password == SocksPassword;
        };
        return p;
    }

    // A client of such a gateway on the Unix socket at `path`, with the
    // username and the password: CONNECT to `at` through the connection, a
    // line sent and read back. Its hop to the gateway is a Unix socket's,
    // its bytes the kernel's: the simulated network carries a stream's bytes
    // in managed segments it drops unzeroed, and the password crosses this
    // hop in the clear (RFC 1929), so a hit there would be the test's, not
    // the gateway's
    bool through_gateway(const std::string& path, const string& at) {
        auto t = net::unix_domain::connect(string(path));
        if (!t) {
            return false;
        }
        net::socks5::options so;
        so.username = "gateway-user";
        so.password = crypto::secret_text(SocksPassword);
        so.timeout = std::chrono::seconds(30);   // a net, not a measure
        auto c = net::socks5::client(*t, at, so);
        if (!c) {
            return false;
        }
        const bool sent = c->write(string("through the gateway\n")).has_value();
        auto back = c->read_line();
        (void)c->close();
        return sent && back && *back;
    }

    // Until the gateway serves no client, its handshake's frame gone (a net
    // of 30 s)
    void until_idle(const net::socks5::server& p) {
        const auto until = sgcl::clock::now() + std::chrono::seconds(30);
        while (p.connections() != 0 && sgcl::clock::now() < until) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        EXPECT_EQ(p.connections(), 0u);
    }

    // A bulk of the session's data past the re-keying's limit, both ways
    void bulk(const ssh::client& c, size_t n) {
        auto s = c.open_session();
        ASSERT_TRUE(s.has_value());
        ASSERT_TRUE(s->exec("bulk").has_value());
        vector<byte> data(n);
        for (size_t i = 0; i < n; ++i) {
            data[i] = byte(i * 7 + 3);
        }
        auto sending = async::spawn([in = s->input(), data]() -> async::task<bool> {
            auto w = co_await in.async_write(data.as_slice());
            auto closed = co_await in.async_close();
            co_return w.has_value() && closed.has_value();
        });
        auto out = s->output().read_all();
        EXPECT_TRUE(sending.wait());
        ASSERT_TRUE(out.has_value());
        EXPECT_EQ(out->size(), n);
        (void)s->wait();
    }
}

// A client of the library against a server of the library: a key login
// (a key the server refuses tried first), a password login over a
// connection there is, keyboard-interactive's answer through the task form,
// a wrong password refused, a host key refused half-way through the
// exchange; every session form, the forwardings, the keepalive, SOCKS5's
// serving, a gateway of each form that takes a program's SOCKS5 server
// with RFC 1929's password and a client through it, a re-keying under the
// bulk of a session, both servers' handlers (task and blocking), the server
// copied and assigned, served on a listener and on an address, shut down
// and closed; then the keys closed. The keys, the passwords, the SOCKS5
// password, the answer, K and every derived key nowhere
TEST(NetSshSecretsWatch_Tests, LoginsAndSessionsLeaveNoSecretBehind) {
    Network n;
    ssh::private_key user_key = ssh::private_key::generate();
    ssh::private_key stranger = ssh::private_key::generate(ssh::key_type::ecdsa_p256);
    vector<ssh::private_key> host_keys = {ssh::private_key::generate(), ssh::private_key::generate(ssh::key_type::ecdsa_p256)};
    Known k;
    add_key(k, "user key", user_key);
    add_key(k, "user key", stranger);
    add_key(k, "host keys", host_keys[0]);
    add_key(k, "host keys", host_keys[1]);
    k.add("passwords", Password);
    k.add("passwords", WrongPassword);
    k.add("answer", Answer);
    k.add("socks password", SocksPassword);
    size_t told = 0;
    uint64_t exchanges = 0;
    bool async_ok = false;
    std::atomic<int> asked{0};
    bool through_a = false;
    bool through_b = false;
    const Outcome o = run(k, false, [&] {
        KexHeard::start();
        ssh::server srv;
        configure(srv, host_keys, user_key.public_key());
        srv.handle(async_handler);
        ssh::server copied(srv);
        ssh::server assigned;
        assigned = srv;
        ssh::server blocking;
        configure(blocking, host_keys, user_key.public_key());
        blocking.handle(plain_handler);
        Served a(srv);
        Served b(blocking);
        auto echo_l = value_of(net::tcp::listen("127.0.0.1:0"));
        const string echo_at("127.0.0.1:" + std::to_string(echo_l.local_endpoint().port()));
        auto echoing = async::spawn(echo(echo_l));
        // a key login, the refused key first; a re-keying past 64 KiB
        auto o1 = options("watch");
        o1.keys = {stranger, user_key};
        o1.rekey_bytes = 64 * 1024;
        o1.banner = [](const string&) {
        };
        auto c1 = ssh::client::connect(a.address(), o1);
        ASSERT_TRUE(c1.has_value()) << c1.error().message().as_string_view();
        EXPECT_TRUE((bool)*c1);
        EXPECT_FALSE(c1->is_closed());
        EXPECT_EQ(c1->user().as_string_view(), "watch");
        EXPECT_TRUE((bool)c1->host_key());
        EXPECT_FALSE(c1->server_version().empty());
        sessions(*c1);
        async_ok = async::spawn(async_sessions(*c1, echo_at)).wait();
        auto d = c1->dial(echo_at);
        ASSERT_TRUE(d.has_value()) << d.error().message().as_string_view();
        EXPECT_TRUE(d->write(string("through the server\n")).has_value());
        auto back = d->read_line();
        EXPECT_TRUE(back && *back);
        (void)d->close();
        auto l = c1->listen("127.0.0.1:0");
        if (l) {
            (void)l->close();
        }
        EXPECT_TRUE(c1->keepalive().has_value());
        bulk(*c1, 96 * 1024);
        exchanges = ssh::detail::ClientAccess::conn(*c1)->kex_count();
        // SOCKS5 through the connection, each form, ended by its listener's
        // close or the connection's
        auto sl = value_of(net::tcp::listen("127.0.0.1:0"));
        auto sl2 = value_of(net::tcp::listen("127.0.0.1:0"));
        auto sl3 = value_of(net::tcp::listen("127.0.0.1:0"));
        auto socks = async::spawn(c1->async_serve_socks5(sl));
        auto socks2 = async::spawn(c1->async_serve_socks5(sl2, ssh::detail::ClientAccess::default_socks5()));
        auto socks3 = async::spawn(c1->async_serve_socks5(string("127.0.0.1:0")));
        const ssh::client c1h = *c1;
        auto socks4 = async::spawn([c1h, sl3]() -> async::task<bool> {
            co_return co_await async::spawn_blocking([c1h, sl3] { return c1h.serve_socks5(sl3).has_value(); });
        });
        auto socks5 = async::spawn([c1h]() -> async::task<bool> {
            co_return co_await async::spawn_blocking([c1h] {
                auto l4 = value_of(net::tcp::listen("127.0.0.1:0"));
                return c1h.serve_socks5(l4, ssh::detail::ClientAccess::default_socks5()).has_value();
            });
        });
        auto socks6 = async::spawn([c1h]() -> async::task<bool> {
            co_return co_await async::spawn_blocking([c1h] { return c1h.serve_socks5(string("127.0.0.1:0")).has_value(); });
        });
        (void)sl.close();
        (void)sl2.close();
        (void)sl3.close();
        EXPECT_FALSE(socks.wait().has_value());
        EXPECT_FALSE(socks2.wait().has_value());
        (void)socks4.wait();
        // a gateway: a program's SOCKS5 server, with RFC 1929's password,
        // through each form that takes one; a client each, its CONNECT to
        // the echo through the connection; ended by its listener's close
        // once it serves nobody
        const std::string ga = (n.home / "gateway-a").string();
        const std::string gb = (n.home / "gateway-b").string();
        auto ula = value_of(net::unix_domain::listen(string(ga)));
        auto ulb = value_of(net::unix_domain::listen(string(gb)));
        const net::socks5::server pa = gateway(asked);
        const net::socks5::server pb = gateway(asked);
        auto gwa = async::spawn(c1->async_serve_socks5(ula, pa));
        auto gwb = async::spawn([c1h, ulb, pb]() -> async::task<bool> {
            co_return co_await async::spawn_blocking([c1h, ulb, pb] { return c1h.serve_socks5(ulb, pb).has_value(); });
        });
        through_a = through_gateway(ga, echo_at);
        through_b = through_gateway(gb, echo_at);
        until_idle(pa);
        until_idle(pb);
        (void)ula.close();
        (void)ulb.close();
        EXPECT_FALSE(gwa.wait().has_value());
        EXPECT_FALSE(gwb.wait());
        EXPECT_TRUE(c1->close().has_value());
        EXPECT_TRUE(c1->is_closed());
        (void)c1->wait();
        (void)async::spawn(c1->async_wait()).wait();
        (void)socks3.wait();
        (void)socks5.wait();
        (void)socks6.wait();
        // a password over a connection there is
        auto o2 = options("watch");
        o2.password = crypto::secret_text(Password);
        auto t = value_of(net::tcp::connect(a.address()));
        auto c2 = ssh::client::connect(t, o2);
        ASSERT_TRUE(c2.has_value()) << c2.error().message().as_string_view();
        EXPECT_TRUE(c2->run("password").has_value());
        (void)c2->close();
        // keyboard-interactive, the task forms
        auto o3 = options("watch");
        o3.keyboard_interactive = [](const string&, const string&, const vector<ssh::prompt>& prompts) {
            vector<crypto::secret_text> answers;
            for (size_t i = 0; i < prompts.size(); ++i) {
                answers.push_back(crypto::secret_text(Answer));
            }
            return answers;
        };
        auto c3 = async::spawn(ssh::client::async_connect(a.address(), o3)).wait();
        ASSERT_TRUE(c3.has_value()) << c3.error().message().as_string_view();
        auto t3 = value_of(net::tcp::connect(b.address()));
        auto c3b = async::spawn(ssh::client::async_connect(t3, o3)).wait();
        ASSERT_TRUE(c3b.has_value());
        EXPECT_TRUE(c3b->run("signal").has_value());   // the blocking handler
        EXPECT_TRUE(c3b->run("plain").has_value());
        (void)c3->close();
        (void)c3b->close();
        // refused: a wrong password; a host key the program's callback
        // refuses once the exchange made its keys
        auto o4 = options("watch");
        o4.password = crypto::secret_text(WrongPassword);
        EXPECT_FALSE(ssh::client::connect(a.address(), o4).has_value());
        auto o5 = options("watch");
        o5.password = crypto::secret_text(Password);
        o5.insecure_ignore_host_key = false;
        o5.host_key_callback = [](const string&, const ssh::public_key&) -> expected<void, io::error> {
            return unexpected(io::error(std::make_error_code(std::errc::permission_denied), "watch", string("the watch refuses the host")));
        };
        EXPECT_FALSE(ssh::client::connect(a.address(), o5).has_value());
        ssh::client none;
        EXPECT_FALSE((bool)none);
        ssh::server_session no_session;
        EXPECT_FALSE((bool)no_session);
        // the servers: one on an address, shut down; both closed
        auto on_address = async::spawn(copied.async_serve(string("127.0.0.1:0")));
        async::spawn(assigned.async_shutdown()).wait();
        a.close();
        b.close();
        EXPECT_FALSE(on_address.wait().has_value());
        (void)echo_l.close();
        echoing.wait();
        // the end of the keys' work
        user_key.close();
        stranger.close();
        for (auto& h : host_keys) {
            h.close();
        }
        told = KexHeard::stop(k, "key exchanges");
    });
    EXPECT_TRUE(async_ok);
    EXPECT_TRUE(through_a) << "no line through the gateway of async_serve_socks5";
    EXPECT_TRUE(through_b) << "no line through the gateway of serve_socks5";
    EXPECT_EQ(asked.load(), 2) << "authenticate asked once a gateway";
    EXPECT_GE(exchanges, 2u) << "no re-keying under the bulk";
    EXPECT_GE(told, 20u);
    // K's three parts and two keys an exchange (chacha20-poly1305: no IV, no
    // MAC key), each part told once: c1's exchanges, c2's, c3's, c3b's and
    // o4's whole (o4's password is refused after its exchange), o5's K
    // beyond them
    EXPECT_GE(k.parts_of("key exchanges"), 5 * (exchanges + 4));
    expect_clean("ssh::client and ssh::server", k, o);
}

// Every connect form that reads what the user's directory holds: the
// address alone (the key ~/.ssh/id_ed25519 without a passphrase, the host in
// ~/.ssh/known_hosts, the user $USER) in both forms, and a configuration's
// host (HostName, Port, User, IdentityFile) with and without options, in
// both forms; the home directory the test's own (Network). The key, K and
// every derived key nowhere
TEST(NetSshSecretsWatch_Tests, ConnectFormsLeaveNoSecretBehind) {
    Network n;
    ssh::private_key user_key = ssh::private_key::generate();
    ssh::private_key host_key = ssh::private_key::generate();
    Known k;
    add_key(k, "user key", user_key);
    add_key(k, "host key", host_key);
    size_t told = 0;
    size_t logins = 0;
    const Outcome o = run(k, false, [&] {
        KexHeard::start();
        ssh::server srv;
        configure(srv, {host_key}, user_key.public_key());
        srv.handle(async_handler);
        Served a(srv);
        const std::string id = (n.home / ".ssh" / "id_ed25519").string();
        ASSERT_TRUE(user_key.save(id).has_value());
        auto kh = ssh::known_hosts::load();
        ASSERT_TRUE(kh.has_value()) << kh.error().message().as_string_view();
        ASSERT_TRUE(kh->add(a.address(), host_key.public_key()).has_value());
        const string at = a.address();
        const std::string_view av = at.as_string_view();
        const std::string port(av.substr(av.rfind(':') + 1));
        const std::string text = "Host watched\n  HostName 127.0.0.1\n  Port " + port + "\n  User watch\n  IdentityFile " + id + "\n";
        auto cfg = ssh::config::parse(text);
        ASSERT_TRUE(cfg.has_value()) << cfg.error().message().as_string_view();
        auto one = [&](expected<ssh::client, io::error> c) {
            ASSERT_TRUE(c.has_value()) << c.error().message().as_string_view();
            EXPECT_EQ(c->user().as_string_view(), "watch");
            EXPECT_TRUE(c->run("form").has_value());
            (void)c->close();
            ++logins;
        };
        one(ssh::client::connect(a.address()));
        one(async::spawn(ssh::client::async_connect(a.address())).wait());
        one(ssh::client::connect(string("watched"), *cfg));
        one(async::spawn(ssh::client::async_connect(string("watched"), *cfg)).wait());
        auto opts = options("watch");
        opts.insecure_ignore_host_key = false;   // the configuration's host checked against the user's known_hosts
        one(ssh::client::connect(string("watched"), *cfg, opts));
        one(async::spawn(ssh::client::async_connect(string("watched"), *cfg, opts)).wait());
        a.close();
        user_key.close();
        host_key.close();
        told = KexHeard::stop(k, "key exchanges");
    });
    EXPECT_EQ(logins, 6u);
    EXPECT_GE(told, 6u * 4);
    expect_clean("ssh::client's connect forms", k, o);
}

// Group 14's exchange (RFC 8268): its exponent and its K of 256 bytes, AES-256
// in counter mode with HMAC-SHA2-512 (a key, an IV and a MAC key each way),
// a re-keying under the bulk of a session, and a close() in the middle of a
// transfer (a stream of 16 MiB echoed, the echo left unread). The exponent, K, every derived key and the user's key nowhere
TEST(NetSshSecretsWatch_Tests, Group14ExchangeAndACloseMidTransferLeaveNoSecretBehind) {
    Network n;
    ssh::private_key user_key = ssh::private_key::generate();
    ssh::private_key host_key = ssh::private_key::generate();
    Known k;
    add_key(k, "user key", user_key);
    add_key(k, "host key", host_key);
    size_t told = 0;
    uint64_t exchanges = 0;
    bool cut = false;
    const Outcome o = run(k, false, [&] {
        KexHeard::start();
        ssh::server srv;
        configure(srv, {host_key}, user_key.public_key());
        srv.handle(async_handler);
        Served a(srv);
        auto x = options("watch");
        x.keys = {user_key};
        x.kex = {string("diffie-hellman-group14-sha256")};
        x.ciphers = {string("aes256-ctr")};
        x.macs = {string("hmac-sha2-512")};
        auto y = x;
        x.rekey_bytes = 64 * 1024;
        auto c = ssh::client::connect(a.address(), x);
        ASSERT_TRUE(c.has_value()) << c.error().message().as_string_view();
        bulk(*c, 96 * 1024);
        exchanges = ssh::detail::ClientAccess::conn(*c)->kex_count();
        (void)c->close();
        // a transfer the connection's close() ends half-way
        auto d = ssh::client::connect(a.address(), y);
        ASSERT_TRUE(d.has_value()) << d.error().message().as_string_view();
        auto s = d->open_session();
        ASSERT_TRUE(s.has_value());
        ASSERT_TRUE(s->exec("stream").has_value());
        // sixteen MiB against windows of two each way: the sender stalls
        // once the echo is no longer read, the close() lands mid-transfer
        vector<byte> data(16 << 20);
        for (size_t i = 0; i < data.size(); ++i) {
            data[i] = byte(i * 5 + 1);
        }
        auto sending = async::spawn([in = s->input(), data]() -> async::task<bool> {
            auto w = co_await in.async_write(data.as_slice());
            co_return w.has_value();
        });
        unsigned char echoed[4096];
        auto first = s->output().read(span<byte>(reinterpret_cast<byte*>(echoed), sizeof echoed));   // the echo began: the transfer under way
        EXPECT_TRUE(first.has_value() && *first > 0);
        (void)d->close();
        cut = !sending.wait();
        (void)s->wait();
        a.close();
        user_key.close();
        host_key.close();
        told = KexHeard::stop(k, "key exchanges");
    });
    EXPECT_GE(exchanges, 2u) << "no re-keying under the bulk";
    EXPECT_TRUE(cut) << "the close() did not end the transfer half-way";
    EXPECT_GE(told, 3u * 6);
    expect_clean("ssh's group 14 exchange and a close() mid-transfer", k, o);
}
