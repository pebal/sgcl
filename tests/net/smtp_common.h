//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// What the tests of net::smtp share: a server of the module on the loopback
// that keeps what it took, a raw TCP peer that answers with given bytes, the
// Go peer (go_smtp/main.go) built once and run as a child, the TLS settings
// of tests/net/tls_testdata.
#pragma once

#include <tests/source_root.h>
#include <tests/types.h>
#include <tests/net/capped_starts.h>
#include <tests/common/temp_dir.h>
#include <tests/net/loopback_target.h>
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net.h>
#include <sgcl/net/smtp.h>
#include <sgcl/net/tls.h>

#include <chrono>
#include <csignal>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <unistd.h>

namespace smtp_test {
    using namespace sgcl;
    namespace smtp = sgcl::net::smtp;

    inline std::string str(const sgcl::string& s) {
        return std::string(s.as_string_view());
    }

    inline std::string str(const sgcl::vector<byte>& v) {
        return std::string(reinterpret_cast<const char*>(v.data()), v.size());
    }

    inline std::string slurp(const std::string& path) {
        std::ifstream f(path, std::ios::binary);
        std::stringstream s;
        s << f.rdbuf();
        return s.str();
    }

    inline std::string testdata() {
        return (source_root() / "tests/net/tls_testdata/").string();
    }

    // The client's side: the test CA trusted, the name the certificate has
    inline net::tls::config trusted() {
        net::tls::config c;
        c.roots = crypto::x509::certificate_pool::from_pem(sgcl::string(slurp(testdata() + "ca.pem")));
        c.server_name = sgcl::string("localhost");
        return c;
    }

    // The server's side: the ECDSA certificate of localhost and 127.0.0.1
    inline net::tls::config serving() {
        net::tls::config c;
        auto id = net::tls::identity::from_pem(sgcl::string(slurp(testdata() + "ecdsa.pem")), sgcl::string(slurp(testdata() + "ecdsa.key")).as_span());
        c.identities.push_back(*id);
        return c;
    }

    inline std::string run(const std::string& cmd) {
        return test_helpers::output_of(cmd);
    }

    inline bool have(const char* tool) {
        return test_helpers::have_tool(tool);
    }

    inline std::string scratch() {
        // removed with the process's directory when the program ends (tests/common/temp_dir.h)
        return sgcl_test::scratch_dir("sgcl_smtp").string();
    }

    // The Go peer built once; "" when there is no go
    inline const std::string& go_smtp() {
        static std::string path = [] {
            if (!have("go")) {
                return std::string();
            }
            auto out = sgcl_test::temp_root() / ("sgcl_go_smtp_" + std::to_string(::getpid()));
            auto cmd = "go build -o '" + out.string() + "' '" + (source_root() / "tests/net/go_smtp/main.go").string() + "' 2>&1";
            return test_helpers::status_of(cmd, test_helpers::BuildCap) == 0 ? out.string() : std::string();
        }();
        return path;
    }

    // A child whose output goes to a file, read as it grows; killed at the end
    struct Child {
        io::command cmd;
        std::string log;
        bool started = false;

        Child(const std::string& program, sgcl::vector<sgcl::string> args)
        : cmd(test_helpers::capped(test_helpers::ServeCap, program, args)) {   // under the cap of a program that serves (tests/net/capped_starts.h)
        }

        bool start() {
            log = scratch() + "/out.log";
            auto f = io::create(sgcl::string(log));
            if (!f) {
                return false;
            }
            cmd.out = *f;
            cmd.err = *f;
            started = (bool)cmd.start();
            (void)f->close();
            return started;
        }

        std::string output() const {
            return slurp(log);
        }

        // The output once it holds `what` ("" when it never did after ms: a net
        // for a peer that never writes it, RULES tests under load, not a measure)
        std::string wait_for(const std::string& what, int ms = 30000) {
            for (int i = 0; i < ms / 10; ++i) {
                std::string s = slurp(log);
                if (s.find(what) != std::string::npos) {
                    return s;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            return "";
        }

        void finish() {
            if (started) {
                (void)cmd.process.signal(SIGTERM);   // to the cap's wrapper, which kills the program's group
                (void)cmd.wait();
                started = false;
            }
        }

        ~Child() {
            finish();
        }
    };

    // The Go server of a mode, its port read from its first line
    struct GoServer {
        Child child;
        uint16_t port = 0;

        explicit GoServer(const std::string& mode)
        : child(go_smtp(), [&] {
            sgcl::vector<sgcl::string> a;
            a.push_back(sgcl::string("server"));
            a.push_back(sgcl::string(mode));
            a.push_back(sgcl::string(testdata() + "ecdsa.pem"));
            a.push_back(sgcl::string(testdata() + "ecdsa.key"));
            return a;
        }()) {
            if (go_smtp().empty() || !child.start()) {
                return;
            }
            auto s = child.wait_for("port ");
            if (!s.empty()) {
                port = uint16_t(std::atoi(s.c_str() + s.find("port ") + 5));
            }
        }

        sgcl::string url(const char* scheme = "smtp") const {
            return sgcl::string(std::string(scheme) + "://127.0.0.1:" + std::to_string(port));
        }

        // The JSON lines of the messages taken, once there are n of them (ms a
        // net, not a measure: RULES, tests under load)
        std::vector<std::string> records(size_t n, int ms = 30000) {
            for (int i = 0; i < ms / 10; ++i) {
                std::vector<std::string> out;
                std::istringstream in(child.output());
                std::string line;
                while (std::getline(in, line)) {
                    if (!line.empty() && line.front() == '{') {
                        out.push_back(line);
                    }
                }
                if (out.size() >= n) {
                    return out;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            return {};
        }
    };

    // What a server of the module took, kept where the tests read it
    struct Taken {
        std::mutex m;
        sgcl::vector<smtp::envelope> envelopes;
        sgcl::vector<sgcl::string> data;

        size_t size() {
            std::lock_guard g(m);
            return envelopes.size();
        }

        smtp::envelope envelope(size_t i) {
            std::lock_guard g(m);
            return envelopes[i];
        }

        std::string text(size_t i) {
            std::lock_guard g(m);
            return str(data[i]);
        }
    };

    // A server of the module on 127.0.0.1, serving until close(); with
    // `both_loopbacks` on [::1] at the same port too, for a delivery whose
    // exchanger is the name localhost. (the system's resolver gives ::1
    // first): whichever address the dial's race takes is this server's,
    // never another test's listener (DESIGN 1482). Where no port held both
    // (no IPv6 loopback, the name then gives 127.0.0.1 alone) it serves
    // 127.0.0.1 alone
    struct Running {
        smtp::server srv;
        sgcl::tracked_ptr<Taken> taken = sgcl::make_tracked<Taken>();
        net::listener l;
        net::listener l6;
        async::task<expected<void, io::error>> serving;
        async::task<expected<void, io::error>> serving6;
        uint16_t port = 0;

        // srv's fields set by the test before start(); a handler that keeps
        // each message unless the test set its own
        void start(bool keep = true, bool implicit_tls = false, bool both_loopbacks = false) {
            if (keep) {
                sgcl::tracked_ptr t = taken;
                srv.handle([t](smtp::message m) {
                    std::lock_guard g(t->m);
                    t->envelopes.push_back(m.envelope());
                    t->data.push_back(sgcl::string(m.bytes()));
                });
            }
            if (both_loopbacks) {
                auto both = implicit_tls ? sgcl_test::listen_both_loopbacks([](const sgcl::string& at) { return net::tls::listen(at, smtp_test::serving()); })
                                         : sgcl_test::listen_both_loopbacks();
                if (both.ok) {
                    l = both.v4;
                    l6 = both.v6;
                }
            }
            if (!l) {
                if (implicit_tls) {
                    l = *net::tls::listen("127.0.0.1:0", smtp_test::serving());
                } else {
                    l = *net::tcp::listen("127.0.0.1:0");
                }
            }
            port = l.local_endpoint().port();
            serving = async::spawn(srv.async_serve(l));
            if (l6) {
                serving6 = async::spawn(srv.async_serve(l6));
            }
        }

        sgcl::string url(const char* scheme = "smtp", const char* userinfo = "") const {
            return sgcl::string(std::string(scheme) + "://" + userinfo + "127.0.0.1:" + std::to_string(port));
        }

        sgcl::string address() const {
            return sgcl::string("127.0.0.1:" + std::to_string(port));
        }

        bool stopped = false;

        void stop() {
            if (!stopped && port) {
                stopped = true;
                srv.close();
                (void)serving.wait();
                if (l6) {
                    (void)serving6.wait();
                }
            }
        }

        ~Running() {
            stop();
        }
    };

    // A peer that answers with what the test gives it: each script line
    // written when the client's next line (or the start, for the first)
    // has come; "<wait>" sleeps 3 s; the script's end closes the connection
    inline async::task<> raw_peer(net::listener l, std::vector<std::string> script, bool wait_lines) {
        auto c = co_await l.async_accept();
        if (!c) {
            co_return;
        }
        bool first = true;
        for (auto& s : script) {
            if (!first && wait_lines) {
                auto line = co_await c->async_read_line();
                if (!line || !*line) {
                    break;
                }
            }
            first = false;
            if (s == "<wait>") {
                // silent until the client hangs up (its timeout or its stop
                // closes the connection): the client's side ends the wait,
                // never a time of this side's, which a slow machine could
                // reach first; 60 s a net for a client that never does
                c->set_read_deadline(sgcl::clock::now() + std::chrono::seconds(60));
                (void)co_await c->async_read_line();
                c->set_read_deadline(sgcl::time_point());
                continue;
            }
            if (!co_await c->async_write(sgcl::string(s))) {
                break;
            }
        }
        (void)co_await c->async_close();
    }

    struct RawPeer {
        net::listener l;
        uint16_t port = 0;
        async::task<> serving;

        explicit RawPeer(std::vector<std::string> script, bool wait_lines = true) {
            l = *net::tcp::listen("127.0.0.1:0");
            port = l.local_endpoint().port();
            serving = async::spawn(raw_peer(l, std::move(script), wait_lines));
        }

        sgcl::string url() const {
            return sgcl::string("smtp://127.0.0.1:" + std::to_string(port));
        }

        ~RawPeer() {
            (void)l.close();
            serving.wait();
        }
    };

    inline encoding::email simple_message() {
        encoding::email m("Alice <alice@example.com>", {"bob@example.org"}, "Hello", "Hi Bob.\n");
        return m;
    }
}
