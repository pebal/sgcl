//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// BIND 9's named as an oracle of the DNS tests (TSIG, UPDATE, DNSSEC): run
// unprivileged in the foreground (-g) on a free loopback port, its
// configuration and zone files in a temporary directory of the test's own,
// stopped and its files removed when the object goes. Absent where BIND is
// not installed (Homebrew's bind): the tests that need it skip.
#pragma once

#include <tests/common/temp_dir.h>
#include <tests/net/helper_process.h>
#include <sgcl/net/net.h>

#include <chrono>
#include <cstdlib>
#include <fstream>
#include <string>
#include <thread>

namespace bind_test {
    // A probe under its cap (tests/net/capped_starts.h)
    inline bool have(const char* tool) {
        return test_helpers::have_tool(tool);
    }

    // A loopback port free for both UDP and TCP at the moment of asking
    inline int free_port() {
        for (int i = 0; i < 50; ++i) {
            auto u = sgcl::net::udp::bind(sgcl::string("127.0.0.1:0"));
            if (!u) {
                continue;
            }
            const int p = u->local_endpoint().port();
            auto l = sgcl::net::tcp::listen(sgcl::string("127.0.0.1:" + std::to_string(p)));
            (void)u->close();
            if (l) {
                (void)l->close();
                return p;
            }
        }
        return 0;
    }

    class named {
    public:
        // `zones`: the named.conf statements of the zones (and keys); files: name -> text, written into the directory first
        named(const std::string& statements, const std::vector<std::pair<std::string, std::string>>& files, const std::string& options = "")
        : _dir("named") {
            for (auto& [name, text] : files) {
                std::ofstream(_dir.path() / name) << text;
            }
            _port = free_port();
            const std::string dir = _dir.path().string();
            std::ofstream(_dir.path() / "named.conf") << "options { directory \"" << dir << "\"; listen-on port " << _port
                                                      << " { 127.0.0.1; }; listen-on-v6 { none; }; pid-file \"" << dir
                                                      << "/named.pid\"; recursion no; dnssec-validation no; notify no; " << options
                                                      << " };\ncontrols { };\n" << statements;
            _p = std::make_unique<test_helpers::helper_process>("named -g -c '" + dir + "/named.conf' > '" + dir + "/named.log' 2>&1", test_helpers::ServeCap);
            // ready: its TCP port open and its log's line "running", which
            // named writes once every zone is loaded; waited for, a minute at
            // most. The port alone opens before the zones load, and a request
            // sent then is answered SERVFAIL: an update of dns_update.cpp met
            // it (the log ending at "generating session key", no zone loaded;
            // the full tests without optimisation, DESIGN 1664)
            for (int i = 0; i < 600; ++i) {
                auto c = sgcl::net::tcp::connect(sgcl::string("127.0.0.1:" + std::to_string(_port)));
                if (c) {
                    (void)c->close();
                    if (log().find(" running\n") != std::string::npos) {
                        _up = true;
                        break;
                    }
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
        }

        ~named() {
            _p.reset();
        }

        explicit operator bool() const noexcept {
            return _up;
        }

        int port() const noexcept {
            return _port;
        }

        std::string address() const {
            return "127.0.0.1:" + std::to_string(_port);
        }

        const std::filesystem::path& dir() const noexcept {
            return _dir.path();
        }

        std::string log() const {
            std::ifstream in(_dir.path() / "named.log");
            return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        }

    private:
        sgcl_test::TempDir _dir;
        int _port = 0;
        bool _up = false;
        std::unique_ptr<test_helpers::helper_process> _p;
    };

    // A command's output (stdout and stderr), run by the shell under the
    // query's cap; "" and a failure of the test when the cap ended it
    inline std::string run(const std::string& command) {
        return test_helpers::output_of(command + " 2>&1", test_helpers::QueryCap);
    }
}
