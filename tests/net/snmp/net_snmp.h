//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// net-snmp's programs run as oracles (the system's 5.6.2.1 on macOS: SHA-1
// and AES-128): snmpd and snmptrapd on a loopback port of their own with a
// temporary configuration and persistent directory, the command-line tools
// run by the shell. Each process ends with its helper; every one runs under
// the time cap of tests/net/capped_starts.h (a server under ServeCap, a
// tool under bind_test::run's QueryCap).
#include <tests/common/temp_dir.h>
#include <tests/net/bind_named.h>
#include <tests/net/helper_process.h>
#include <sgcl/net/net.h>
#include <sgcl/net/snmp.h>

#include <chrono>
#include <fstream>
#include <memory>
#include <string>
#include <thread>

namespace net_snmp {
    inline std::string snmpd_path() {
        for (const char* p : {"/usr/libexec/snmpd", "/usr/sbin/snmpd", "/opt/homebrew/sbin/snmpd"}) {
            if (std::ifstream(p).good() && std::string(p) != "/usr/sbin/snmpd") {
                return p;
            }
        }
        return bind_test::have("snmpd") ? "snmpd" : "";
    }

    inline std::string trapd_path() {
        for (const char* p : {"/usr/sbin/snmptrapd", "/opt/homebrew/sbin/snmptrapd"}) {
            if (std::ifstream(p).good()) {
                return p;
            }
        }
        return "";
    }

    inline bool have_tools() {
        return bind_test::have("snmpget") && bind_test::have("snmpwalk") && !snmpd_path().empty();
    }

    // A loopback UDP port free at the moment of asking
    inline int free_udp_port() {
        auto u = sgcl::net::udp::bind(sgcl::string("127.0.0.1:0"));
        if (!u) {
            return 0;
        }
        const int p = u->local_endpoint().port();
        (void)u->close();
        return p;
    }

    // snmpd with the configuration's lines, its MIBs not loaded (numeric names only)
    class snmpd {
    public:
        explicit snmpd(const std::string& config)
        : _dir("snmpd") {
            _port = free_udp_port();
            const std::string dir = _dir.path().string();
            std::filesystem::create_directories(_dir.path() / "persist");
            std::ofstream(_dir.path() / "snmpd.conf") << config;
            _p = std::make_unique<test_helpers::helper_process>("env SNMP_PERSISTENT_DIR='" + dir + "/persist' MIBS= '" + snmpd_path() + "' -f -C -c '" + dir + "/snmpd.conf' -Lf '" + dir +
                                                                "/snmpd.log' -M /dev/null udp:127.0.0.1:" + std::to_string(_port) + " > /dev/null 2>&1",
                                                                test_helpers::ServeCap);
            // up when it answers a v2c GET
            for (int i = 0; i < 100 && !_up; ++i) {
                _up = bind_test::run("snmpget -v2c -c public -t 0.1 -r 0 -M /dev/null -m '' -On " + address() + " 1.3.6.1.2.1.1.3.0").find("Timeout") == std::string::npos;
                if (!_up) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                }
            }
        }

        ~snmpd() {
            _p.reset();
        }

        explicit operator bool() const noexcept {
            return _up;
        }

        std::string address() const {
            return "127.0.0.1:" + std::to_string(_port);
        }

    private:
        sgcl_test::TempDir _dir;
        int _port = 0;
        bool _up = false;
        std::unique_ptr<test_helpers::helper_process> _p;
    };

    // snmptrapd logging what it receives to a file
    class snmptrapd {
    public:
        explicit snmptrapd(const std::string& config)
        : _dir("snmptrapd") {
            _port = free_udp_port();
            const std::string dir = _dir.path().string();
            std::filesystem::create_directories(_dir.path() / "persist");
            std::ofstream(_dir.path() / "snmptrapd.conf") << config;
            _p = std::make_unique<test_helpers::helper_process>("env SNMP_PERSISTENT_DIR='" + dir + "/persist' MIBS= '" + trapd_path() + "' -f -C -c '" + dir + "/snmptrapd.conf' -Lf '" +
                                                                dir + "/trap.log' -On -M /dev/null udp:127.0.0.1:" + std::to_string(_port) + " > /dev/null 2>&1",
                                                                test_helpers::ServeCap);
            // up when its log says so
            for (int i = 0; i < 100 && !_up; ++i) {
                _up = log().find("NET-SNMP version") != std::string::npos;
                if (!_up) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                }
            }
        }

        ~snmptrapd() {
            _p.reset();
        }

        explicit operator bool() const noexcept {
            return _up;
        }

        std::string address() const {
            return "127.0.0.1:" + std::to_string(_port);
        }

        std::string log() const {
            std::ifstream in(_dir.path() / "trap.log");
            return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        }

        // the log's text holding `what`, waited for (5 s at most)
        bool logged(const std::string& what) const {
            for (int i = 0; i < 50; ++i) {
                if (log().find(what) != std::string::npos) {
                    return true;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
            return false;
        }

    private:
        sgcl_test::TempDir _dir;
        int _port = 0;
        bool _up = false;
        std::unique_ptr<test_helpers::helper_process> _p;
    };

    // A tool's output, its MIBs not loaded
    inline std::string tool(const std::string& command) {
        return bind_test::run("MIBS= " + command);
    }
}
