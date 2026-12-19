//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// crypto::keyring: on macOS the Keychain itself, under a service of this run
// alone whose items are removed at the end (set, replace, get, remove, the
// missing item, binary and empty secrets, two accounts of one service, the
// contract of the names); and the Secret Service's client of Linux, run here
// on a session bus of its own (Homebrew's dbus-daemon, which validates every
// message it carries) against a fake Secret Service written below on the
// same D-Bus client: OpenSession, SearchItems, Unlock and its Prompt with
// the Completed signal, CreateItem, GetSecret, Delete. The real services
// (GNOME Keyring, KWallet) are the Linux machine's.
#include <tests/types.h>
#include <tests/common/eventually.h>
#include <tests/common/temp_dir.h>
#include <tests/crypto/freed_watch.h>
#include <tests/crypto/stack_search.h>
#include <sgcl/crypto/crypto.h>
#include <src/crypto/detail/keyring_platform.h>   // the systems' names of an item (the library's, DESIGN 571)

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <set>
#include <spawn.h>
#include <string>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

extern char** environ;

namespace {
    namespace crypto = sgcl::crypto;
    namespace kr = sgcl::crypto::keyring;
    using sgcl::string;

    std::string text(const crypto::secret_bytes& s) {
        auto v = s.as_span();
        return std::string(reinterpret_cast<const char*>(v.data()), v.size());
    }

    sgcl::span<const sgcl::byte> bytes_of(const std::string& s) {
        return sgcl::span<const byte>(reinterpret_cast<const sgcl::byte*>(s.data()), s.size());
    }

    // A service no other run uses
    std::string unique_service() {
        return "org.sgcl.test.keyring." + std::to_string(getpid()) + "." +
               std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    }
}

// The target of Credential Manager's item (Windows): Python keyring's
// account@service, which is one text for ("a@b", "c") and ("b", "c@a"); a
// service with an '@' or a '%' has them as %40 and %25, so that two pairs
// never share an item (the audit's crypto-pki 14). Composed on every
// system, so tested here; the calls of Credential Manager run on Windows
TEST(Crypto_Keyring, TheTargetOfCredentialManager) {
    using sgcl::crypto::detail::keyring_os::credential_target;
    EXPECT_EQ(credential_target("com.example.tool", "me"), "me@com.example.tool");   // Python keyring's own
    EXPECT_EQ(credential_target("svc", "user@example.com"), "user@example.com@svc");
    EXPECT_NE(credential_target("a@b", "c"), credential_target("b", "c@a"));
    EXPECT_EQ(credential_target("a@b", "c"), "c@a%40b");
    EXPECT_EQ(credential_target("b", "c@a"), "c@a@b");
    // the escape escaped: a service of "%40" is not one of "@"
    EXPECT_EQ(credential_target("x%40y", "u"), "u@x%2540y");
    EXPECT_NE(credential_target("x%40y", "u"), credential_target("x@y", "u"));
    EXPECT_EQ(credential_target("x@y", "u"), "u@x%40y");
    // the last '@' ends the account in every target
    for (const auto& [service, account] : std::vector<std::pair<std::string, std::string>>{{"a@b", "c"}, {"b", "c@a"}, {"@", "@"}, {"%", ""}}) {
        const std::string t = credential_target(service, account);
        EXPECT_EQ(t.substr(0, t.rfind('@')), account) << service << " " << account;
    }
}

TEST(Crypto_Keyring, TheContract) {
    const auto secret = bytes_of("x");
    EXPECT_THROW((void)kr::set("", "a", secret), std::invalid_argument);
    EXPECT_THROW((void)kr::set("s", "", secret), std::invalid_argument);
    EXPECT_THROW((void)kr::get(string(std::string("s\0t", 3)), "a"), std::invalid_argument);
    EXPECT_THROW((void)kr::remove("s", string(std::string("\xff\xfe"))), std::invalid_argument);
    EXPECT_THROW((void)kr::get("s", string(std::string("\xc0\x80"))), std::invalid_argument);         // overlong
    EXPECT_THROW((void)kr::get("s", string(std::string("\xed\xa0\x80"))), std::invalid_argument);     // a surrogate
    EXPECT_THROW((void)kr::get("s", string(std::string("\xf4\x90\x80\x80"))), std::invalid_argument); // past U+10FFFF
    EXPECT_THROW((void)kr::get("s", string(std::string("\xe2\x82"))), std::invalid_argument);         // cut short
    EXPECT_EQ(crypto::make_error_code(crypto::errc::not_found).message(), "not found");
    EXPECT_EQ(crypto::make_error_code(crypto::errc::unavailable).message(), "the system's keyring is unavailable");
}

#if defined(__APPLE__)
TEST(Crypto_Keyring, TheKeychain) {
    const std::string service = unique_service();
    const string s(service);
    // nothing yet
    auto none = kr::get(s, "alice");
    ASSERT_FALSE(none.has_value());
    EXPECT_EQ(none.error().code(), crypto::errc::not_found);
    EXPECT_EQ(kr::remove(s, "alice").error().code(), crypto::errc::not_found);
    // set, get, replace
    auto stored = kr::set(s, "alice", bytes_of("first secret"));
    ASSERT_TRUE(stored.has_value()) << std::string(stored.error().message().as_string_view());
    auto got = kr::get(s, "alice");
    ASSERT_TRUE(got.has_value());
    EXPECT_EQ(text(*got), "first secret");
    ASSERT_TRUE(kr::set(s, "alice", bytes_of("second")).has_value());
    EXPECT_EQ(text(kr::get(s, "alice").value()), "second");
    // another account of the service, a secret of any bytes, NULs and all, an empty one
    std::string binary(1000, '\0');
    for (size_t i = 0; i < binary.size(); ++i) {
        binary[i] = char(i * 7);
    }
    ASSERT_TRUE(kr::set(s, "bob \xc5\xbc\xc3\xb3\xc5\x82w", bytes_of(binary)).has_value());
    EXPECT_EQ(text(kr::get(s, "bob \xc5\xbc\xc3\xb3\xc5\x82w").value()), binary);
    EXPECT_EQ(text(kr::get(s, "alice").value()), "second");
    ASSERT_TRUE(kr::set(s, "empty", bytes_of("")).has_value());
    EXPECT_EQ(kr::get(s, "empty").value().size(), 0u);
    // removed, and then not there
    ASSERT_TRUE(kr::remove(s, "alice").has_value());
    EXPECT_EQ(kr::get(s, "alice").error().code(), crypto::errc::not_found);
    EXPECT_EQ(kr::remove(s, "alice").error().code(), crypto::errc::not_found);
    EXPECT_TRUE(kr::remove(s, "bob \xc5\xbc\xc3\xb3\xc5\x82w").has_value());
    EXPECT_TRUE(kr::remove(s, "empty").has_value());
    EXPECT_EQ(kr::get(s, "empty").error().code(), crypto::errc::not_found);
}
#endif

// --- the Secret Service's client on a bus of the test's own --------------------------------------

#if !defined(_WIN32)
namespace {
    namespace dbus = sgcl::crypto::detail::dbus;

    // dbus-daemon on a socket of the temporary directory. The daemon makes the
    // socket's file before it accepts on it, and a connect in between is
    // refused (ECONNREFUSED): of 300 starts probed the moment the file
    // appeared, 296 were refused, the daemon alive, and accepted 37 us later
    // on average (2026-11-01, DESIGN 928). So the bus is ready when a connect
    // succeeds, not when the file exists; a daemon that exits first, or does
    // not accept within the hang net, is the test's failure with its reason,
    // never a skip (only a machine without Homebrew's dbus skips).
    struct Bus {
        pid_t pid = -1;
        bool installed = false;   // Homebrew's dbus-daemon is on disk
        bool ready = false;       // it accepted a connection on the socket
        std::string why;          // what kept it from being ready
        std::string address;
        std::filesystem::path socket;

        Bus() {
            const char* daemon = "/opt/homebrew/bin/dbus-daemon";
            if (access(daemon, X_OK) != 0) {
                return;
            }
            installed = true;
            socket = sgcl_test::temp_root() / ("sgcl_kr_" + std::to_string(getpid()) + ".sock");
            const std::string path = socket.string();
            if (path.size() >= sizeof(sockaddr_un{}.sun_path)) {
                why = "the socket's path is longer than a unix socket's: " + path;
                return;
            }
            // a file left at the path by an earlier run of this pid: removed, or the reason
            if (std::error_code ec; !std::filesystem::remove(socket, ec) && ec) {
                why = "the socket's path could not be cleared of an earlier file: " + path + ": " + ec.message();
                return;
            }
            const std::string listen = "--address=unix:path=" + path;
            const char* argv[] = {daemon, "--session", "--nofork", listen.c_str(), nullptr};
            if (const int e = posix_spawn(&pid, daemon, nullptr, nullptr, const_cast<char**>(argv), environ); e != 0) {
                pid = -1;
                why = std::string("posix_spawn of dbus-daemon: ") + std::strerror(e);
                return;
            }
            int status = 0;
            bool exited = false;
            int refused = 0;   // the last connect's errno
            (void)test_wait::eventually([&] {
                if (waitpid(pid, &status, WNOHANG) == pid) {
                    exited = true;
                    return true;
                }
                refused = connect_once(path);
                return refused == 0;
            });
            if (exited) {
                pid = -1;
                why = "dbus-daemon ended (wait status " + std::to_string(status) + ") before it accepted on " + path;
                return;
            }
            if (refused != 0) {
                why = "dbus-daemon accepted no connection on " + path + " within the hang net: connect: " +
                      std::strerror(refused);
                return;
            }
            ready = true;
            address = "unix:path=" + path;
        }

        ~Bus() {
            if (pid > 0) {
                kill(pid, SIGTERM);
                int status;
                waitpid(pid, &status, 0);
            }
            std::error_code ec;
            std::filesystem::remove(socket, ec);
        }

        // One connect to the socket, closed at once: 0, or connect's errno
        static int connect_once(const std::string& path) {
            sockaddr_un sa{};
            sa.sun_family = AF_UNIX;
            path.copy(sa.sun_path, path.size());   // shorter than sun_path: checked in the constructor
            const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
            if (fd < 0) {
                return errno;
            }
            const int r = ::connect(fd, reinterpret_cast<const sockaddr*>(&sa), socklen_t(offsetof(sockaddr_un, sun_path) + path.size() + 1));
            const int e = r == 0 ? 0 : errno;
            ::close(fd);
            return e;
        }
    };

    // A Secret Service of the test's own: items of attributes in memory, an
    // item locked after it is made until Unlock's prompt completes
    class FakeSecretService {
    public:
        std::string why;
        int prompts = 0;

        bool start(const std::string& address) {
            if (!_c.open(address, why)) {
                return false;
            }
            dbus::Writer w;
            w.string("org.freedesktop.secrets");
            w.u32(0);
            dbus::Message reply;
            if (!_c.call("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "RequestName", "su", w, reply, why)) {
                return false;
            }
            _thread = std::thread([this] { _serve(); });
            return true;
        }

        ~FakeSecretService() {
            _stop = true;
            _c.shutdown();
            if (_thread.joinable()) {
                _thread.join();
            }
        }

    private:
        struct Item {
            std::map<std::string, std::string> attributes;
            std::string secret;
            bool locked = true;
        };

        dbus::Connection _c;
        std::thread _thread;
        std::atomic<bool> _stop = false;
        std::map<std::string, Item> _items;
        int _next = 0;

        static bool read_attributes(dbus::Reader& r, std::map<std::string, std::string>& out) {
            size_t end;
            if (!r.array(8, end)) {
                return false;
            }
            while (r.ok && r.at < end) {
                std::string_view k, v;
                if (!r.struct_start() || !r.string(k) || !r.string(v)) {
                    return false;
                }
                out[std::string(k)] = std::string(v);
            }
            return r.ok;
        }

        void _serve() {
            while (!_stop) {
                dbus::Message m;
                std::string error;
                if (!_c.receive(m, error)) {
                    return;
                }
                if (m.type != 1) {
                    continue;
                }
                dbus::Writer out;
                dbus::Reader r = m.body_reader();
                if (m.member == "OpenSession") {
                    out.signature("s");
                    out.string("");
                    out.string("/org/freedesktop/secrets/session/1");
                    _c.reply(m.sender, m.serial, "vo", out);
                } else if (m.member == "SearchItems") {
                    std::map<std::string, std::string> want;
                    read_attributes(r, want);
                    std::vector<std::string> unlocked, locked;
                    for (auto& [path, item] : _items) {
                        bool match = true;
                        for (auto& [k, v] : want) {
                            match = match && item.attributes.count(k) && item.attributes[k] == v;
                        }
                        if (match) {
                            (item.locked ? locked : unlocked).push_back(path);
                        }
                    }
                    for (auto* list : {&unlocked, &locked}) {
                        const size_t a = out.begin_array(4);
                        for (auto& p : *list) {
                            out.string(p);
                        }
                        out.end_array(a);
                    }
                    _c.reply(m.sender, m.serial, "aoao", out);
                } else if (m.member == "Unlock") {
                    size_t end;
                    r.array(4, end);
                    while (r.ok && r.at < end) {
                        std::string_view p;
                        r.string(p);
                        _items[std::string(p)].locked = false;
                    }
                    const size_t a = out.begin_array(4);
                    out.end_array(a);
                    out.string("/org/freedesktop/secrets/prompt/1");
                    _c.reply(m.sender, m.serial, "aoo", out);
                } else if (m.member == "Prompt") {
                    ++prompts;
                    _c.reply(m.sender, m.serial, "", out);
                    dbus::Writer signal;
                    signal.boolean(false);
                    signal.signature("ao");
                    const size_t a = signal.begin_array(4);
                    signal.end_array(a);
                    _c.signal("/org/freedesktop/secrets/prompt/1", "org.freedesktop.Secret.Prompt", "Completed", "bv", signal);
                } else if (m.member == "CreateItem") {
                    Item item;
                    size_t end;
                    r.array(8, end);
                    while (r.ok && r.at < end) {
                        std::string_view key, sig;
                        r.struct_start();
                        r.string(key);
                        r.signature(sig);
                        if (key == "org.freedesktop.Secret.Item.Attributes" && sig == "a{ss}") {
                            read_attributes(r, item.attributes);
                        } else {
                            r.skip(sig);
                        }
                    }
                    std::string_view session, content;
                    size_t p_end, v_end;
                    r.struct_start();
                    r.string(session);
                    r.array(1, p_end);
                    r.at = p_end;
                    r.array(1, v_end);
                    item.secret.assign(reinterpret_cast<const char*>(r.p + r.at), v_end - r.at);
                    r.at = v_end;
                    r.string(content);
                    std::string path;
                    for (auto& [p, existing] : _items) {
                        if (existing.attributes == item.attributes) {
                            path = p;   // replace = true
                        }
                    }
                    if (path.empty()) {
                        path = "/org/freedesktop/secrets/collection/login/" + std::to_string(++_next);
                    }
                    _items[path] = item;
                    out.string(path);
                    out.string("/");
                    _c.reply(m.sender, m.serial, "oo", out);
                } else if (m.member == "GetSecret") {
                    const Item& item = _items[m.path];
                    out.begin_struct();
                    out.string("/org/freedesktop/secrets/session/1");
                    out.bytes(nullptr, 0);
                    out.bytes(reinterpret_cast<const unsigned char*>(item.secret.data()), item.secret.size());
                    out.string("text/plain");
                    _c.reply(m.sender, m.serial, "(oayays)", out);
                } else if (m.member == "Delete") {
                    _items.erase(m.path);
                    out.string("/");
                    _c.reply(m.sender, m.serial, "o", out);
                }
            }
        }
    };
}

namespace {
    // DBUS_SESSION_BUS_ADDRESS set for a scope and restored on every way out
    // of it (an ASSERT's return too): to the program's own value, or unset
    // when it had none, so no later test of the program sees the test's bus
    class SessionBusAddress {
    public:
        explicit SessionBusAddress(const std::string& address) {
            if (const char* e = std::getenv(Name)) {
                _had = true;
                _old = e;
            }
            set(address);
        }

        ~SessionBusAddress() {
            if (_had) {
                ::setenv(Name, _old.c_str(), 1);
            } else {
                ::unsetenv(Name);
            }
        }

        SessionBusAddress(const SessionBusAddress&) = delete;
        SessionBusAddress& operator=(const SessionBusAddress&) = delete;

        void set(const std::string& address) {
            ::setenv(Name, address.c_str(), 1);
        }

    private:
        static constexpr const char* Name = "DBUS_SESSION_BUS_ADDRESS";
        bool _had = false;
        std::string _old;
    };
}

TEST(Crypto_Keyring, TheSecretServiceClient) {
    Bus bus;
    if (!bus.installed) {
        GTEST_SKIP() << "no dbus-daemon (Homebrew's dbus)";
    }
    ASSERT_TRUE(bus.ready) << bus.why;
    FakeSecretService fake;
    ASSERT_TRUE(fake.start(bus.address)) << fake.why;
    using sgcl::crypto::detail::keyring_os::SecretService;
    auto st = [](auto&& s) { return s.ok() ? std::string() : s.why; };
    SessionBusAddress env(bus.address);
    {
        SecretService s;
        ASSERT_EQ(st(s.open()), "");
        const std::string secret("\0secret\xff bytes", 14);
        ASSERT_EQ(st(s.set("svc", "alice", reinterpret_cast<const unsigned char*>(secret.data()), secret.size())), "");
        std::vector<std::string> items;
        ASSERT_EQ(st(s.search("svc", "alice", items)), "");   // locked: Unlock, its prompt, the signal
        ASSERT_EQ(items.size(), 1u);
        EXPECT_EQ(fake.prompts, 1);
        crypto::secret_bytes out;
        ASSERT_EQ(st(s.get(items[0], out)), "");
        EXPECT_EQ(text(out), secret);
        // replaced, the item kept
        ASSERT_EQ(st(s.set("svc", "alice", reinterpret_cast<const unsigned char*>("v2"), 2)), "");
        std::vector<std::string> again;
        ASSERT_EQ(st(s.search("svc", "alice", again)), "");
        ASSERT_EQ(again.size(), 1u);
        EXPECT_EQ(again[0], items[0]);
        ASSERT_EQ(st(s.get(again[0], out)), "");
        EXPECT_EQ(text(out), "v2");
        std::vector<std::string> other;
        ASSERT_EQ(st(s.search("svc", "bob", other)), "");
        EXPECT_TRUE(other.empty());
        ASSERT_EQ(st(s.remove(again[0])), "");
        std::vector<std::string> gone;
        ASSERT_EQ(st(s.search("svc", "alice", gone)), "");
        EXPECT_TRUE(gone.empty());
    }
    // no Secret Service on a bus: unavailable, said so
    env.set("unix:path=/nonexistent/socket");
    SecretService none;
    auto r = none.open();
    EXPECT_EQ(r.code, crypto::errc::unavailable);
}

// The client's buffers let no block go with the secret in it (RULES 3.17;
// package 1271): CreateItem's body grew after the secret was written into it
// (the content type and the bool after it), and the reply of GetSecret came
// in through a buffer grown a read at a time, each growth freeing the block
// before it as it was. A secret of 10 000 bytes, so that both grow past it;
// the watch on the client's thread, a piece of 32 bytes of it looked for in
// every block freed during set and get (the fake service's own copies live on
// its thread and are not watched)
TEST(Crypto_Keyring, TheSecretServiceClientLetsNoBlockGoWithTheSecret) {
    Bus bus;
    if (!bus.installed) {
        GTEST_SKIP() << "no dbus-daemon (Homebrew's dbus)";
    }
    ASSERT_TRUE(bus.ready) << bus.why;
    FakeSecretService fake;
    ASSERT_TRUE(fake.start(bus.address)) << fake.why;
    using sgcl::crypto::detail::keyring_os::SecretService;
    auto st = [](auto&& s) { return s.ok() ? std::string() : s.why; };
    SessionBusAddress env(bus.address);
    std::string secret;
    for (int i = 0; secret.size() < 10000; ++i) {
        secret += "KR-SECRET-" + std::to_string(1000000 + i) + "|";
    }
    secret.resize(10000);
    SecretService s;
    ASSERT_EQ(st(s.open()), "");
    crypto_test::begin_freed_watch(secret.data(), secret.size(), 32);
    const std::string set = st(s.set("svc", "watch", reinterpret_cast<const unsigned char*>(secret.data()), secret.size()));
    const size_t freed_by_set = crypto_test::end_freed_watch();
    ASSERT_EQ(set, "");
    EXPECT_EQ(freed_by_set, 0u) << "CreateItem";
    std::vector<std::string> items;
    ASSERT_EQ(st(s.search("svc", "watch", items)), "");
    ASSERT_EQ(items.size(), 1u);
    crypto::secret_bytes out;
    crypto_test::begin_freed_watch(secret.data(), secret.size(), 32);
    const std::string got = st(s.get(items[0], out));
    const size_t blocks = crypto_test::freed_watch_blocks();
    const size_t freed_by_get = crypto_test::end_freed_watch();
    ASSERT_EQ(got, "");
    EXPECT_EQ(freed_by_get, 0u) << "GetSecret, " << blocks << " blocks freed";
    ASSERT_EQ(out.size(), secret.size());
    EXPECT_EQ(std::memcmp(out.as_span().data(), secret.data(), secret.size()), 0);
    ASSERT_EQ(st(s.remove(items[0])), "");
}

// Two messages in one read of the socket: each keeps its own serial (the
// first took the second's, read from the buffer after its own bytes had
// left it — past the buffer's end when nothing followed, ASan's
// container-overflow)
TEST(Crypto_Keyring, TheSerialOfEachOfTwoMessagesReadTogether) {
    Bus bus;
    if (!bus.installed) {
        GTEST_SKIP() << "no dbus-daemon (Homebrew's dbus)";
    }
    ASSERT_TRUE(bus.ready) << bus.why;
    std::string why;
    dbus::Connection sender, receiver;
    ASSERT_TRUE(sender.open(bus.address, why)) << why;
    ASSERT_TRUE(receiver.open(bus.address, why)) << why;
    dbus::Writer rule;
    rule.string("type='signal',interface='test.sgcl.Serial'");
    dbus::Message added;
    ASSERT_TRUE(receiver.call("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "AddMatch", "s", rule, added, why)) << why;
    dbus::Writer none;
    ASSERT_TRUE(sender.signal("/test", "test.sgcl.Serial", "One", "", none));
    ASSERT_TRUE(sender.signal("/test", "test.sgcl.Serial", "Two", "", none));
    std::this_thread::sleep_for(std::chrono::milliseconds(100));   // both at the receiver before it reads
    uint32_t one = 0, two = 0;
    for (int i = 0; i < 16 && two == 0; ++i) {   // the bus's own signals (NameAcquired) passed over
        dbus::Message m;
        ASSERT_TRUE(receiver.receive(m, why)) << why;
        if (m.interface == "test.sgcl.Serial" && m.member == "One") {
            one = m.serial;
        } else if (m.interface == "test.sgcl.Serial" && m.member == "Two") {
            two = m.serial;
        }
    }
    ASSERT_NE(one, 0u);
    EXPECT_EQ(two, one + 1);   // the sender's serials, one after the other
}

// The marshalling against the reader, every type the client writes, nested
TEST(Crypto_Keyring, TheDbusMarshalling) {
    dbus::Writer w;
    w.byte(7);
    w.boolean(true);
    w.string("text");
    w.signature("a{sv}");
    const size_t a = w.begin_array(8);
    w.begin_struct();
    w.string("k");
    w.signature("a{ss}");
    const size_t b = w.begin_array(8);
    w.begin_struct();
    w.string("x");
    w.string("y");
    w.end_array(b);
    w.end_array(a);
    const unsigned char raw[3] = {0, 1, 2};
    w.bytes(raw, 3);
    w.u32(0xdeadbeef);
    dbus::Reader r;
    r.p = w.b.data();
    r.size = w.b.size();
    uint8_t y;
    uint32_t u;
    std::string_view s, g;
    ASSERT_TRUE(r.byte(y) && y == 7);
    ASSERT_TRUE(r.u32(u) && u == 1);
    ASSERT_TRUE(r.string(s) && s == "text");
    ASSERT_TRUE(r.signature(g) && g == "a{sv}");
    std::string_view sig = "a{sv}ay";
    ASSERT_TRUE(r.skip(sig));   // one value a call: the a{sv}, then the ay
    ASSERT_TRUE(r.skip(sig));
    EXPECT_TRUE(sig.empty());
    ASSERT_TRUE(r.u32(u) && u == 0xdeadbeef);
    EXPECT_EQ(r.at, r.size);
    // a length past the end, a string without its NUL, nesting too deep: false, nothing read past
    dbus::Reader bad;
    const unsigned char cut[8] = {0xff, 0xff, 0, 0, 'a', 'b', 0, 0};
    bad.p = cut;
    bad.size = sizeof cut;
    EXPECT_FALSE(bad.string(s));
    dbus::Reader deep;
    deep.p = cut;
    deep.size = sizeof cut;
    std::string keep(std::string(40, 'a') + "y");
    std::string_view k = keep;
    EXPECT_FALSE(deep.skip(k));
}

#if defined(SGCL_TEST_STACK_WORDS)
namespace {
    // A bus of the test's own that cuts its first reply short: SASL's OK,
    // then a message's fixed header promising `body` bytes and `sent` bytes
    // of the pattern, then the end of the stream. The client's first fill
    // (16 bytes) reads at most one chunk of 4096 bytes, so its second fill
    // reads the rest of the pattern and meets the end
    class CuttingBus {
    public:
        static constexpr char pattern[8] = {'k', 'R', 'c', 'U', 't', '%', '9', 'Q'};
        std::string address;
        bool ready = false;

        CuttingBus() {
            _path = sgcl_test::temp_root() / ("sgcl_kr_cut_" + std::to_string(getpid()) + ".sock");
            std::error_code ec;
            std::filesystem::remove(_path, ec);
            _listen = ::socket(AF_UNIX, SOCK_STREAM, 0);
            sockaddr_un sa{};
            sa.sun_family = AF_UNIX;
            const std::string p = _path.string();
            if (_listen < 0 || p.size() >= sizeof sa.sun_path) {
                return;
            }
            std::memcpy(sa.sun_path, p.data(), p.size());
            if (::bind(_listen, reinterpret_cast<const sockaddr*>(&sa), sizeof sa) != 0 || ::listen(_listen, 1) != 0) {
                return;
            }
            address = "unix:path=" + p;
            ready = true;
            _thread = std::thread([this] { _serve(); });
        }

        ~CuttingBus() {
            ::shutdown(_listen, SHUT_RDWR);
            ::close(_listen);
            if (_thread.joinable()) {
                _thread.join();
            }
            std::error_code ec;
            std::filesystem::remove(_path, ec);
        }

    private:
        std::filesystem::path _path;
        int _listen = -1;
        std::thread _thread;

        // the bytes read until `end` was seen (or the stream ended)
        static bool read_until(int fd, std::string& got, std::string_view end) {
            char b[256];
            while (got.find(end) == std::string::npos) {
                const ssize_t k = ::read(fd, b, sizeof b);
                if (k <= 0) {
                    return false;
                }
                got.append(b, size_t(k));
            }
            return true;
        }

        static uint32_t le32(const std::string& s, size_t at) {
            return uint32_t((unsigned char)s[at]) | uint32_t((unsigned char)s[at + 1]) << 8 |
                   uint32_t((unsigned char)s[at + 2]) << 16 | uint32_t((unsigned char)s[at + 3]) << 24;
        }

        void _serve() {
            const int c = ::accept(_listen, nullptr, nullptr);
            if (c < 0) {
                return;
            }
            std::string got;
            if (read_until(c, got, "\r\n")) {   // the NUL and AUTH EXTERNAL
                static constexpr char ok[] = "OK 0123456789abcdef0123456789abcdef\r\n";
                (void)!::write(c, ok, sizeof ok - 1);
                got.clear();
                // BEGIN, then the whole of Hello (its fixed header gives its
                // length), so that the client has sent everything before the
                // stream ends
                if (read_until(c, got, "BEGIN\r\n")) {
                    got.erase(0, got.find("BEGIN\r\n") + 7);
                    char b[256];
                    while (got.size() < 16) {
                        const ssize_t k = ::read(c, b, sizeof b);
                        if (k <= 0) {
                            break;
                        }
                        got.append(b, size_t(k));
                    }
                    if (got.size() >= 16) {
                        const size_t total = (16 + size_t(le32(got, 12)) + 7) / 8 * 8 + le32(got, 4);
                        while (got.size() < total) {
                            const ssize_t k = ::read(c, b, sizeof b);
                            if (k <= 0) {
                                break;
                            }
                            got.append(b, size_t(k));
                        }
                        constexpr uint32_t body = 8192, sent = 6000;
                        std::string reply = {'l', 2, 0, 1};
                        for (uint32_t w : {body, uint32_t(1), uint32_t(0)}) {
                            for (int i = 0; i < 4; ++i) {
                                reply += char((w >> (8 * i)) & 0xff);
                            }
                        }
                        for (uint32_t i = 0; i < sent; ++i) {
                            reply += pattern[i % 8];
                        }
                        (void)!::write(c, reply.data(), reply.size());
                    }
                }
            }
            ::shutdown(c, SHUT_WR);
            char b[256];
            while (::read(c, b, sizeof b) > 0) {   // until the client closes
            }
            ::close(c);
        }
    };
}

// A reply cut short leaves nothing of it on the stack (package 1271, the
// review's D3): Connection::_fill reads the bus a chunk of 4096 bytes at a
// time into a buffer of its frame, and when the bus closed in the middle of
// a message it returned with the last chunk read there unzeroed: a GetSecret
// reply cut short left the secret's bytes on the thread's stack. The
// freed-block watch sees freed blocks alone, never a stack; stack_search
// reads what a call leaves below its caller (DESIGN 753), here every 8-byte
// window of the pattern at every alignment
TEST(Crypto_Keyring, AReplyCutShortLeavesNothingOnTheStack) {
    CuttingBus bus;
    ASSERT_TRUE(bus.ready);
    std::set<uint64_t> words;
    for (int r = 0; r < 8; ++r) {
        uint64_t w = 0;
        for (int i = 0; i < 8; ++i) {
            w |= uint64_t((unsigned char)CuttingBus::pattern[(r + i) % 8]) << (8 * i);
        }
        words.insert(w);
    }
    bool opened = true;
    std::string why;
    const size_t found = stack_search::left_by(words, [&] {
        dbus::Connection c;
        opened = c.open(bus.address, why);
    });
    EXPECT_FALSE(opened);
    EXPECT_EQ(why, "the bus closed the connection");
    EXPECT_EQ(found, 0u);
}
#endif
#endif
