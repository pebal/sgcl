//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// What the tests of net::ssh share: the test data's paths, a server of the
// module's on the loopback, an echo server, shell commands.
#pragma once

#include <tests/types.h>
#include <tests/net/capped_starts.h>
#include <tests/common/eventually.h>
#include <tests/common/temp_dir.h>
#include <sgcl/io/exec.h>
#include <tests/source_root.h>
#include <sgcl/net/ssh.h>
#include <tests/net/loopback_target.h>

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

namespace sgcl_ssh_test {
    using namespace sgcl;

    inline std::string data_path(const std::string& name) {
        return (source_root() / "tests/net/ssh/testdata" / name).string();
    }

    inline std::string read_file(const std::string& path) {
        std::ifstream f(path);
        std::stringstream s;
        s << f.rdbuf();
        return s.str();
    }

    inline std::string read_data(const std::string& name) {
        return read_file(data_path(name));
    }

    inline std::string text(const sgcl::string& s) {
        return std::string(s.data(), s.size());
    }

    inline std::string shell(const std::string& cmd) {
        return test_helpers::output_of(cmd);
    }

    inline bool have(const char* path) {
        return ::access(path, X_OK) == 0;
    }

    inline std::filesystem::path temp_dir(const std::string& name) {
        auto p = sgcl_test::temp_root() / ("sgcl_ssh_" + name);
        std::filesystem::remove_all(p);
        std::filesystem::create_directories(p);
        return p;
    }

    inline net::ssh::private_key key(const std::string& name, const std::string& pass = "") {
        return *net::ssh::private_key::load(sgcl::string(data_path(name)), sgcl::string(pass));
    }

    inline net::ssh::public_key pub(const std::string& name) {
        return *net::ssh::public_key::parse(sgcl::string(read_data(name)));
    }

    inline async::task<> serve_task(net::ssh::server srv, net::listener l) {
        (void)co_await srv.async_serve(l);
    }

    // A server of the module's on 127.0.0.1, port of the system's choice,
    // closed with the object
    struct LocalServer {
        net::ssh::server srv;
        uint16_t port = 0;

        explicit LocalServer(net::ssh::server s)
        : srv(s) {
            auto l = net::tcp::listen("127.0.0.1:0");
            port = l->local_endpoint().port();
            async::go(serve_task(srv, *l));
        }

        LocalServer(const LocalServer&) = delete;

        ~LocalServer() {
            srv.close();
        }

        sgcl::string address() const {
            return sgcl::string("127.0.0.1:" + std::to_string(port));
        }
    };

    // A server whose sessions echo: the command's text, the input back,
    // a line on stderr, the exit code the command names ("exit 3")
    inline net::ssh::server echo_server() {
        net::ssh::server srv;
        srv.host_keys = {key("ed25519")};
        srv.check_password = [](const sgcl::string& user, sgcl::string_view pw) { return user == "user" && pw == "secret"; };
        srv.check_public_key = [](const sgcl::string&, const net::ssh::public_key&) { return true; };
        srv.handle([](net::ssh::server_session s) -> async::task<> {
            auto in = co_await s.input().async_read_all();
            std::string out = "cmd=" + text(s.command()) + " sub=" + text(s.subsystem()) + " in=" + (in ? std::string(reinterpret_cast<const char*>(in->data()), in->size()) : "?");
            co_await s.output().async_write(sgcl::string(out));
            co_await s.error_output().async_write(sgcl::string("err"));
            std::string cmd = text(s.command());
            int code = cmd.rfind("exit ", 0) == 0 ? std::atoi(cmd.c_str() + 5) : 0;
            co_await s.async_exit(code);
        });
        return srv;
    }

    inline net::ssh::client::options client_options() {
        net::ssh::client::options o;
        o.user = "user";
        o.insecure_ignore_host_key = true;
        o.agent = false;
        o.keys = {key("ed25519")};
        o.timeout = 30 * second;   // a net (RULES, tests under load), not a measure
        return o;
    }

    inline async::task<> echo_one(net::connection c) {
        (void)co_await c.async_copy_to(c);
        (void)c.close();
    }

    inline async::task<> echo_loop(net::listener l) {
        for (;;) {
            auto c = co_await l.async_accept();
            if (!c) {
                co_return;
            }
            async::go(echo_one(*c));
        }
    }

    // A TCP echo server on 127.0.0.1
    struct EchoServer {
        net::listener l;
        net::listener l6;
        uint16_t port = 0;

        EchoServer() {
            l = *net::tcp::listen("127.0.0.1:0");
            port = l.local_endpoint().port();
            async::go(echo_loop(l));
        }

        // On 127.0.0.1 and [::1] at one port, for a test whose server
        // resolves the name localhost: whichever address its race takes is
        // this echo's, never another test's listener (DESIGN 1482); 127.0.0.1
        // alone on a host without an IPv6 loopback. port 0 when no port was
        // held (the test skips)
        struct BothLoopbacks {};
        explicit EchoServer(BothLoopbacks) {
            auto both = sgcl_test::listen_both_loopbacks();
            if (!both.ok) {
                return;
            }
            l = both.v4;
            l6 = both.v6;
            port = uint16_t(both.port);
            async::go(echo_loop(l));
            if (l6) {   // empty on a host without an IPv6 loopback
                async::go(echo_loop(l6));
            }
        }

        ~EchoServer() {
            if (l) {
                (void)l.close();
            }
            if (l6) {
                (void)l6.close();
            }
        }
    };

    inline std::string user_name() {
        const char* u = std::getenv("USER");
        return u ? u : "";
    }

    inline uint16_t free_port() {
        auto l = net::tcp::listen("127.0.0.1:0");
        uint16_t p = l->local_endpoint().port();
        (void)l->close();
        return p;
    }

    // Whether a server listens on the port: asked until it does or the hang
    // net (30 s, RULES tests under load) passes
    inline bool wait_port(uint16_t port) {
        return test_wait::eventually([port] {
            auto c = net::tcp::connect(net::endpoint(*net::ip_address::parse(sgcl::string("127.0.0.1")), port));
            if (!c) {
                return false;
            }
            (void)c->close();
            return true;
        });
    }

    inline void copy_key(const std::filesystem::path& dir, const std::string& name) {
        std::filesystem::copy_file(data_path(name), dir / name, std::filesystem::copy_options::overwrite_existing);
        std::filesystem::permissions(dir / name, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write);
    }

    // /usr/sbin/sshd for the duration of a test
    struct Sshd {
        std::filesystem::path dir;
        uint16_t port = 0;
        io::command cmd{sgcl::string("/usr/sbin/sshd")};
        bool running = false;

        explicit Sshd(const std::string& extra = "") {
            dir = temp_dir("sshd");
            for (const char* k : {"ed25519", "p256", "p521", "rsa", "host", "ca"}) {
                copy_key(dir, k);
            }
            std::filesystem::copy_file(data_path("host-cert.pub"), dir / "host-cert.pub");
            std::filesystem::copy_file(data_path("ca.pub"), dir / "ca.pub");
            std::ofstream(dir / "authorized_keys") << read_data("ed25519.pub") << read_data("p256.pub") << read_data("p521.pub") << read_data("rsa.pub");
            port = free_port();
            std::ofstream cfg(dir / "sshd_config");
            cfg << "Port " << port << "\nListenAddress 127.0.0.1\n"
                << "HostKey " << (dir / "ed25519").string() << "\n"
                << "HostKey " << (dir / "p256").string() << "\n"
                << "HostKey " << (dir / "p521").string() << "\n"
                << "HostKey " << (dir / "rsa").string() << "\n"
                << "HostKey " << (dir / "host").string() << "\n"
                << "HostCertificate " << (dir / "host-cert.pub").string() << "\n"
                << "AuthorizedKeysFile " << (dir / "authorized_keys").string() << "\n"
                << "TrustedUserCAKeys " << (dir / "ca.pub").string() << "\n"
                << "PidFile " << (dir / "sshd.pid").string() << "\n"
                << "UsePAM no\nStrictModes no\nPasswordAuthentication no\nKbdInteractiveAuthentication no\n"
                << "AcceptEnv SGCL_TEST\n"
                << "KexAlgorithms +diffie-hellman-group16-sha512,diffie-hellman-group14-sha256\n"
                << "Subsystem sftp /usr/libexec/sftp-server\n"
                << extra;
            cfg.close();
            // under the cap of a program that serves (tests/net/capped_starts.h)
            cmd = test_helpers::capped(test_helpers::ServeCap, "/usr/sbin/sshd", {sgcl::string("-D"), sgcl::string("-e"), sgcl::string("-f"), sgcl::string((dir / "sshd_config").string())});
            running = cmd.start().has_value() && wait_port(port);
        }

        ~Sshd() {
            if (cmd.process) {
                (void)cmd.process.signal(SIGTERM);   // to the cap's wrapper, which kills the group
                (void)cmd.wait();
            }
            std::filesystem::remove_all(dir);
        }

        sgcl::string address() const {
            return sgcl::string("127.0.0.1:" + std::to_string(port));
        }
    };

    // Ends a child the test started under the cap (tests/net/capped_starts.h)
    // on every path out of the test, a failed ASSERT's return and an
    // exception included (RULES 14, pitfall 29): SIGTERM to the cap's
    // wrapper, which kills the child's group; a signal to a process the
    // test already waited for answers process_done
    struct EndsChild {
        io::command& cmd;

        ~EndsChild() {
            if (cmd.process) {
                (void)cmd.process.signal(SIGTERM);   // to the cap's wrapper, which kills the group
                (void)cmd.wait();
            }
        }
    };

    // Environment variables set or unset for a test, each put back as it was
    // when the object ends
    struct Env {
        std::vector<std::pair<std::string, std::optional<std::string>>> saved;

        void set(const char* name, const std::string& value) {
            save(name);
            ::setenv(name, value.c_str(), 1);
        }

        void unset(const char* name) {
            save(name);
            ::unsetenv(name);
        }

        Env() = default;
        Env(const Env&) = delete;
        Env& operator=(const Env&) = delete;

        ~Env() {
            for (auto it = saved.rbegin(); it != saved.rend(); ++it) {
                if (it->second) {
                    ::setenv(it->first.c_str(), it->second->c_str(), 1);
                } else {
                    ::unsetenv(it->first.c_str());
                }
            }
        }

    private:
        void save(const char* name) {
            const char* old = std::getenv(name);
            saved.emplace_back(name, old ? std::optional<std::string>(old) : std::nullopt);
        }
    };

    // /usr/bin/ssh-agent -D on a socket in a directory of its own, for the
    // duration of a test. Ready once a connect to it succeeds, within the
    // hang net: the agent makes the socket's file when it binds, before it
    // listens, and a connect in between is refused, so the file's existence
    // is not the condition. The agent and the directory end with the object,
    // on every path out of the test.
    struct SshAgent {
        std::filesystem::path dir;
        std::string sock;
        io::command cmd{sgcl::string("/usr/bin/ssh-agent")};
        bool running = false;

        explicit SshAgent(const std::string& name) {
            dir = temp_dir(name);
            sock = (dir / "agent.sock").string();
            cmd = test_helpers::capped(test_helpers::ServeCap, "/usr/bin/ssh-agent", {sgcl::string("-D"), sgcl::string("-a"), sgcl::string(sock)});   // under the cap
            running = cmd.start().has_value() && test_wait::eventually([&] {
                auto a = net::ssh::agent::connect(sgcl::string(sock));
                if (!a) {
                    return false;
                }
                (void)a->close();
                return true;
            });
        }

        SshAgent(const SshAgent&) = delete;
        SshAgent& operator=(const SshAgent&) = delete;

        ~SshAgent() {
            if (cmd.process) {
                (void)cmd.process.signal(SIGTERM);   // to the cap's wrapper, which kills the group
                (void)cmd.wait();
            }
            std::filesystem::remove_all(dir);
        }
    };

    // A line through a connection and back
    inline std::string round_trip(const net::connection& c, const std::string& line) {
        auto w = c.write(sgcl::string(line));
        if (!w) {
            return "write: " + text(w.error().message());
        }
        vector<byte> buf(line.size());
        auto r = c.read_full(buf.as_slice());
        if (!r) {
            return "read: " + text(r.error().message());
        }
        return std::string(reinterpret_cast<const char*>(buf.data()), *r);
    }
}
