//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::ssh's client against its server in one process on the loopback; the
// same cases in Go over golang.org/x/crypto/ssh (benchmarks/go/ssh/main.go).
// Prints "ssh <case> ns/op=… ops/s=… wall=…s cpu=…s MB/s=…".
//
//   ssh handshake sgcl [n]          a TCP connection, curve25519-sha256 (x/crypto has no ML-KEM yet),
//                                   an Ed25519 host key and user key, the authentication, closed:
//                                   per connection
//   ssh handshake_mlkem sgcl [n]    the same with the module's default, mlkem768x25519-sha256 (no
//                                   Go side)
//   ssh exec sgcl [n]               a session that runs "true" on one kept connection: open, exec,
//                                   the exit status, closed: per session
//   ssh throughput_gcm sgcl [MB]    MB megabytes (1024 by default) written to a session's input in
//                                   writes of 32 KB, the server reading them to their end,
//                                   aes128-gcm@openssh.com: per write, and MB/s
//   ssh throughput_chacha sgcl [MB] the same with chacha20-poly1305@openssh.com
//   ssh throughput_down_gcm sgcl [MB], throughput_down_chacha sgcl [MB]
//                                   the other direction: the server writes MB megabytes to the
//                                   session's output in writes of 32 KB, the client reads them to
//                                   their end in reads of 64 KB: per write, and MB/s
//   ssh sftp_upload sgcl <client> <server> [MB]
//                                   a file of MB megabytes (512 by default) put through SFTP, the
//                                   connection included: client sgcl (net::sftp::client::upload) or
//                                   openssh (/usr/bin/sftp -b), server sgcl (net::sftp::serve in this
//                                   process) or openssh (/usr/sbin/sshd run unprivileged on the
//                                   loopback, /usr/libexec/sftp-server); curve25519-sha256,
//                                   aes128-gcm@openssh.com, Ed25519 keys: per file, and MB/s
//   ssh sftp_download sgcl <client> <server> [MB]
//                                   the same file got back
//   ssh sftp_list sgcl sgcl <sgcl|openssh> [n]
//                                   read_dir of a directory of 10 000 empty files, n times (20 by
//                                   default), net::sftp::client against the module's server or
//                                   OpenSSH's sftp-server (as sftp_upload starts them), one kept
//                                   connection: per listing
//   ssh throughput_small sgcl [n]   n writes of 64 bytes (500 000 by default) to a session's input,
//                                   each a packet of its own, aes128-gcm@openssh.com: per write
//   ssh to_openssh_<ed25519|p256|rsa> sgcl [n]
//                                   private_key::to_openssh() of a key of the kind (RSA 2048), no
//                                   passphrase, nothing sent: per key file
//   ssh parse_openssh_<ed25519|p256|rsa> sgcl [n]
//                                   private_key::parse() of that key file's text (no passphrase:
//                                   bcrypt's rounds would be the whole call): per key file
//   ssh known_hosts_literal sgcl [n] known_hosts::check of "github.com" (port 22) against a set of
//                                   four plain lines (the host's Ed25519 key the third), the name a
//                                   literal: per check (no Go side: x/crypto's knownhosts is not
//                                   the standard library)
//   ssh known_hosts_kept sgcl [n]   the same, the name a string the program keeps
//   ssh dropped_unread sgcl [n]     n connections (10 by default) one after another, each writing 1 920 KiB to a
//                                   session whose handler reads nothing, then closed: the server's channel keeps the
//                                   data unread until the collector frees it (DESIGN 1402, probe 1385's F1); prints
//                                   the collector's cycles during the loop and the peak resident memory (no Go side:
//                                   Go's collector counts what its heap holds)
#include <benchmarks/common.h>
#include <sgcl/core.h>
#include <sgcl/async.h>
#include <sgcl/net.h>
#include <sgcl/net/sftp.h>
#include <sgcl/net/ssh.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

#include <atomic>

#include <signal.h>
#include <unistd.h>

namespace {
    using namespace sgcl;

    std::atomic<long> held_ended{0};   // the "hold" sessions' handlers ended

    // The peak resident memory of the process, MB
    double peak_mb() {
#if defined(_WIN32)
        return 0;
#else
        rusage r;
        ::getrusage(RUSAGE_SELF, &r);
#if defined(__APPLE__)
        return double(r.ru_maxrss) / (1 << 20);
#else
        return double(r.ru_maxrss) / 1024;
#endif
#endif
    }

    void report(const char* what, double wall, double ops, double mb = 0) {
        char extra[64] = "";
        if (mb > 0) {
            std::snprintf(extra, sizeof extra, " MB/s=%.1f", mb / wall);
        }
        std::printf("ssh %s ns/op=%.1f ops/s=%.0f wall=%.2fs cpu=%.2fs%s\n", what, wall * 1e9 / ops, ops / wall, wall, bench::cpu_seconds(), extra);
    }

    // known_hosts::check from a literal or a kept string: the set of four
    // lines made once, the measured loop warmed up first (a tenth of n)
    int known_hosts_case(const std::string& what, long n) {
        n = n ? n : 2000000;
        const auto key = net::ssh::private_key::generate().public_key();
        const auto other = net::ssh::private_key::generate().public_key();
        const string text = string::concat("gitlab.com ", other.to_string(), "\n[git.example.org]:2222 ", other.to_string(), "\ngithub.com ",
                                           key.to_string(), "\nbitbucket.org ", other.to_string(), "\n");
        const auto kh = net::ssh::known_hosts::parse(text).value();
        if (kh.size() != 4) {
            return 1;
        }
        const string kept("github.com");
        const bool literal = what == "known_hosts_literal";
        bool ok = true;
        auto loop = [&](long count) {
            for (long i = 0; i < count; ++i) {
                ok &= (literal ? kh.check("github.com", key) : kh.check(kept, key)).has_value();
            }
        };
        loop(n / 10);
        auto t0 = bench::Clock::now();
        loop(n);
        report(what.c_str(), bench::seconds_since(t0), double(n));
        return ok ? 0 : 1;
    }

    async::task<> serve(net::ssh::server srv, net::listener l) {
        (void)co_await srv.async_serve(l);
    }

    net::ssh::server make_server() {
        net::ssh::server srv;
        srv.host_keys = {net::ssh::private_key::generate()};
        srv.check_public_key = [](const string&, const net::ssh::public_key&) { return true; };
        srv.handle([](net::ssh::server_session s) -> async::task<> {
            if (s.command() == "sink") {
                vector<byte> buf(65536);
                auto in = s.input();
                for (;;) {
                    auto n = co_await in.async_read(buf.as_slice());
                    if (!n || *n == 0) {
                        break;
                    }
                }
            } else if (s.command() == "hold") {
                // nothing read: the session's input waits in its channel
                // until the connection ends and the collector frees it
                co_await s.stop().stopped();
                held_ended.fetch_add(1);
            } else if (s.command().starts_with("source ")) {
                // "source MB": MB megabytes written to the session's output
                // in writes of 32 KB
                const long mb = std::atol(std::string(s.command().as_string_view().substr(7)).c_str());
                vector<byte> block(32768);
                auto out = s.output();
                for (long i = 0; i < mb * 32; ++i) {
                    if (!co_await out.async_write(block.as_slice())) {
                        break;
                    }
                }
            }
        });
        return srv;
    }

    // An SFTP file through one of the four pairs of a client and a server
    int sftp_case(const std::string& what, const std::string& client, const std::string& server, long mb) {
        namespace fsys = std::filesystem;
        const bool up = what == "sftp_upload";
        const bool list = what == "sftp_list";
        const fsys::path dir = fsys::temp_directory_path() / ("sgcl_sftp_bench_" + std::to_string(::getpid()));
        fsys::create_directories(dir / "root");
        const fsys::path local = dir / "local.bin", remote = dir / "root" / "remote.bin";
        if (list) {
            fsys::create_directories(dir / "root" / "big");
            for (int i = 0; i < 10000; ++i) {
                std::ofstream(dir / "root" / "big" / ("entry-" + std::to_string(100000 + i)));
            }
            (void)std::ofstream(remote);   // the size check below
        } else {
            std::ofstream out(up ? local : remote, std::ios::binary);
            std::string block(1 << 20, 0);
            for (size_t i = 0; i < block.size(); ++i) {
                block[i] = char(i * 2654435761u >> 24);
            }
            for (long i = 0; i < mb; ++i) {
                out.write(block.data(), std::streamsize(block.size()));
            }
        }
        auto user = net::ssh::private_key::generate();
        auto host = net::ssh::private_key::generate();
        (void)user.save(string((dir / "user").string()));
        (void)host.save(string((dir / "host").string()));
        std::ofstream(dir / "authorized_keys") << std::string(user.public_key().to_string().as_string_view()) << "\n";
        uint16_t port = 0;
        net::ssh::server srv;
        long sshd = 0;
        if (server == "sgcl") {
            srv.host_keys = {host};
            srv.check_public_key = [](const string&, const net::ssh::public_key&) { return true; };
            string root((dir / "root").string());
            srv.handle([root](net::ssh::server_session s) -> async::task<> {
                if (s.subsystem() == "sftp") {
                    (void)co_await net::sftp::async_serve(s, root);
                }
            });
            auto l = net::tcp::listen("127.0.0.1:0");
            if (!l) {
                return 1;
            }
            port = l->local_endpoint().port();
            async::go(serve(srv, *l));
        } else {
            {
                auto l = net::tcp::listen("127.0.0.1:0");   // a free port, given back for sshd
                port = l ? l->local_endpoint().port() : 0;
                if (l) {
                    (void)l->close();
                }
            }
            std::ofstream(dir / "sshd_config") << "Port " << port << "\nListenAddress 127.0.0.1\nHostKey " << (dir / "host").string()
                                                << "\nAuthorizedKeysFile " << (dir / "authorized_keys").string() << "\nPidFile " << (dir / "sshd.pid").string()
                                                << "\nUsePAM no\nStrictModes no\nPasswordAuthentication no\nKbdInteractiveAuthentication no\n"
                                                   "Subsystem sftp /usr/libexec/sftp-server\n";
            if (std::system(("/usr/sbin/sshd -f " + (dir / "sshd_config").string() + " -E " + (dir / "sshd.log").string()).c_str()) != 0) {
                return 1;
            }
            for (int i = 0; i < 500 && !net::tcp::connect(net::endpoint(*net::ip_address::parse(string("127.0.0.1")), port)); ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            std::ifstream(dir / "sshd.pid") >> sshd;
        }
        const std::string address = "127.0.0.1:" + std::to_string(port);
        const char* login = std::getenv("USER");   // sshd refuses a user it does not know
        const std::string name = login ? login : "bench";
        // sftp-server sees the whole file system, the module's server the root only
        const std::string path = server == "sgcl" ? "/remote.bin" : remote.string();
        bool ok = true;
        auto t0 = bench::Clock::now();
        if (client == "sgcl") {
            net::ssh::client::options o;
            o.user = string(std::string_view(name));
            o.keys = {user};
            o.agent = false;
            o.insecure_ignore_host_key = true;
            o.kex = {string("curve25519-sha256")};
            o.ciphers = {string("aes128-gcm@openssh.com")};
            auto fs = net::sftp::client::connect(string(std::string_view(address)), o);
            ok = fs.has_value();
            if (!ok) {
                std::fprintf(stderr, "%s\n", std::string(fs.error().message().as_string_view()).c_str());
            } else if (list) {
                const string big(std::string_view(server == "sgcl" ? std::string("/big") : (dir / "root" / "big").string()));
                auto first = fs->read_dir(big);   // warmed up first
                ok = first && first->size() == 10000;
                t0 = bench::Clock::now();
                for (long i = 0; i < mb && ok; ++i) {
                    auto l = fs->read_dir(big);
                    ok = l && l->size() == 10000;
                }
                (void)fs->close();
            } else {
                auto n = up ? fs->upload(string(local.string()), string(std::string_view(path))) : fs->download(string(std::string_view(path)), string(local.string()));
                ok = n && *n == uint64_t(mb) << 20;
                (void)fs->close();
            }
        } else {
            std::ofstream(dir / "batch") << (up ? "put " + local.string() + " " + path : "get " + path + " " + local.string()) << "\n";
            const std::string command = "/usr/bin/sftp -F /dev/null -q -o BatchMode=yes -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=error "
                                        "-o KexAlgorithms=curve25519-sha256 -c aes128-gcm@openssh.com -i " + (dir / "user").string() + " -P " + std::to_string(port) +
                                        " -b " + (dir / "batch").string() + " " + name + "@127.0.0.1 > /dev/null";
            ok = std::system(command.c_str()) == 0;
        }
        const double wall = bench::seconds_since(t0);
        if (list) {
            report((what + "/" + client + "-" + server).c_str(), wall, double(mb));
        } else {
            ok = ok && fsys::file_size(up ? remote : local) == uint64_t(mb) << 20;
            report((what + "/" + client + "-" + server).c_str(), wall, 1, double(mb));
        }
        if (sshd > 0) {
            ::kill(pid_t(sshd), SIGTERM);
        }
        srv.close();
        if (!ok && sshd > 0) {
            std::ifstream log(dir / "sshd.log");
            std::fprintf(stderr, "%s\n", std::string(std::istreambuf_iterator<char>(log), {}).c_str());
        }
        fsys::remove_all(dir);
        return ok ? 0 : 1;
    }
}

int main(int argc, char** argv) {
    if (argc < 3 || std::string(argv[2]) != "sgcl") {
        std::fprintf(stderr, "usage: ssh <handshake|handshake_mlkem|exec|throughput_gcm|throughput_chacha|known_hosts_literal|known_hosts_kept> sgcl [n]\n"
                             "       ssh <sftp_upload|sftp_download> sgcl <sgcl|openssh> <sgcl|openssh> [MB]\n");
        return 2;
    }
    const std::string what = argv[1];
    bench::Deadline deadline(what);   // a case that waits for an event ends with a FAILED line past its deadline (DESIGN 808)
    if (what == "sftp_upload" || what == "sftp_download" || what == "sftp_list") {
        if (argc < 5 || (what == "sftp_list" && std::string(argv[3]) != "sgcl")) {
            return 2;
        }
        return sftp_case(what, argv[3], argv[4], argc > 5 ? std::atol(argv[5]) : what == "sftp_list" ? 20 : 512);
    }
    if (what.starts_with("to_openssh_") || what.starts_with("parse_openssh_")) {
        const bool parse = what.starts_with("parse_");
        const std::string kind = what.substr(parse ? 14 : 11);
        if (kind != "ed25519" && kind != "p256" && kind != "rsa") {
            std::fprintf(stderr, "unknown case %s\n", what.c_str());
            return 2;
        }
        long n = argc > 3 ? std::atol(argv[3]) : 0;
        n = n ? n : kind == "rsa" ? 20000 : 200000;
        const auto key = kind == "ed25519" ? net::ssh::private_key::generate()
                         : kind == "p256"  ? net::ssh::private_key::generate(net::ssh::key_type::ecdsa_p256)
                                           : net::ssh::private_key::generate(net::ssh::key_type::rsa, 2048);
        size_t bytes = 0;
        if (parse) {
            const auto text = key.to_openssh();
            const auto pub = key.public_key();
            for (long i = 0; i < n / 10; ++i) {   // warmed up first
                auto k = net::ssh::private_key::parse(text.as_span());
                bytes += k && k->public_key() == pub ? 1 : 0;
            }
            auto t0 = bench::Clock::now();
            for (long i = 0; i < n; ++i) {
                auto k = net::ssh::private_key::parse(text.as_span());
                bytes += k ? 1 : 0;
            }
            report(what.c_str(), bench::seconds_since(t0), double(n));
            return bytes == size_t(n + n / 10) ? 0 : 1;
        }
        for (long i = 0; i < n / 10; ++i) {   // warmed up first
            bytes += key.to_openssh().size();
        }
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            bytes += key.to_openssh().size();
        }
        report(what.c_str(), bench::seconds_since(t0), double(n));
        return bytes > 0 ? 0 : 1;
    }
    if (what == "known_hosts_literal" || what == "known_hosts_kept") {
        return known_hosts_case(what, argc > 3 ? std::atol(argv[3]) : 0);
    }
    long n = argc > 3 ? std::atol(argv[3]) : 0;
    net::ssh::server srv = make_server();
    auto l = net::tcp::listen("127.0.0.1:0");
    if (!l) {
        return 1;
    }
    string address(std::string_view("127.0.0.1:" + std::to_string(l->local_endpoint().port())));
    async::go(serve(srv, *l));
    net::ssh::client::options o;
    o.user = "bench";
    o.keys = {net::ssh::private_key::generate()};
    o.agent = false;
    o.insecure_ignore_host_key = true;
    o.kex = {string("curve25519-sha256")};
    bool ok = true;
    if (what == "handshake" || what == "handshake_mlkem") {
        n = n ? n : 2000;
        if (what == "handshake_mlkem") {
            o.kex = {};
        }
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            auto c = net::ssh::client::connect(address, o);
            if (!c) {
                std::fprintf(stderr, "%s\n", std::string(c.error().message().as_string_view()).c_str());
                return 1;
            }
            (void)c->close();
        }
        report(what.c_str(), bench::seconds_since(t0), double(n));
    } else if (what == "exec") {
        n = n ? n : 5000;
        auto c = net::ssh::client::connect(address, o);
        if (!c) {
            return 1;
        }
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            auto r = c->run(string("true"));
            ok &= r && r->status.code == 0;
        }
        report(what.c_str(), bench::seconds_since(t0), double(n));
        (void)c->close();
    } else if (what == "throughput_gcm" || what == "throughput_chacha") {
        n = n ? n : 1024;
        o.ciphers = {string(what == "throughput_gcm" ? "aes128-gcm@openssh.com" : "chacha20-poly1305@openssh.com")};
        auto c = net::ssh::client::connect(address, o);
        if (!c) {
            return 1;
        }
        auto s = c->open_session();
        ok &= s && s->exec(string("sink")).has_value();
        vector<byte> block(32768);
        const long writes = n * 32;
        auto in = s->input();
        auto t0 = bench::Clock::now();
        for (long i = 0; i < writes; ++i) {
            ok &= in.write(block.as_slice()).has_value();
        }
        ok &= s->close_input().has_value();
        auto st = s->wait();
        ok &= st && st->code == 0;
        report(what.c_str(), bench::seconds_since(t0), double(writes), double(n));
        (void)c->close();
    } else if (what == "throughput_down_gcm" || what == "throughput_down_chacha") {
        // the other direction: the server writes n MB to the session's
        // output in writes of 32 KB, the client reads them to their end
        n = n ? n : 1024;
        o.ciphers = {string(what == "throughput_down_gcm" ? "aes128-gcm@openssh.com" : "chacha20-poly1305@openssh.com")};
        auto c = net::ssh::client::connect(address, o);
        if (!c) {
            return 1;
        }
        auto s = c->open_session();
        ok &= s && s->exec(string("source " + std::to_string(n))).has_value();
        vector<byte> buf(65536);
        auto out = s->output();
        size_t total = 0;
        auto t0 = bench::Clock::now();
        for (;;) {
            auto r = out.read(span<byte>(buf.data(), buf.size()));
            if (!r || *r == 0) {
                ok &= r.has_value();
                break;
            }
            total += *r;
        }
        auto st = s->wait();
        ok &= st && st->code == 0 && total == size_t(n) << 20;
        report(what.c_str(), bench::seconds_since(t0), double(n * 32), double(n));
        (void)c->close();
    } else if (what == "throughput_small") {
        n = n ? n : 500000;
        o.ciphers = {string("aes128-gcm@openssh.com")};
        auto c = net::ssh::client::connect(address, o);
        if (!c) {
            return 1;
        }
        auto s = c->open_session();
        ok &= s && s->exec(string("sink")).has_value();
        vector<byte> block(64);
        auto in = s->input();
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            ok &= in.write(block.as_slice()).has_value();
        }
        ok &= s->close_input().has_value();
        auto st = s->wait();
        ok &= st && st->code == 0;
        report(what.c_str(), bench::seconds_since(t0), double(n), double(n) * 64 / (1 << 20));
        (void)c->close();
    } else if (what == "dropped_unread") {
        n = n ? n : 10;
        o.ciphers = {string("aes128-gcm@openssh.com")};
        vector<byte> block(65536);
        const size_t c0 = collector::get_statistics().cycles;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n && ok; ++i) {
            const long before = held_ended.load();
            auto c = net::ssh::client::connect(address, o);
            if (!c) {
                return 1;
            }
            auto s = c->open_session();
            ok &= s && s->exec(string("hold")).has_value();
            auto in = s->input();
            for (int k = 0; k < 30 && ok; ++k) {   // 1 920 KiB, under the window of 2 MiB: no write waits
                ok &= in.write(block.as_slice()).has_value();
            }
            (void)c->close();
            while (ok && held_ended.load() == before) {   // the server's end of the connection (the deadline is the net)
                std::this_thread::sleep_for(std::chrono::microseconds(200));
            }
        }
        const double wall = bench::seconds_since(t0);
        std::printf("ssh dropped_unread n=%ld ns/op=%.1f cycles=%zu peak_mb=%.1f wall=%.2fs cpu=%.2fs\n", n, wall * 1e9 / double(n), collector::get_statistics().cycles - c0,
                    peak_mb(), wall, bench::cpu_seconds());
    } else {
        std::fprintf(stderr, "unknown case %s\n", what.c_str());
        return 2;
    }
    srv.close();
    return ok ? 0 : 1;
}
