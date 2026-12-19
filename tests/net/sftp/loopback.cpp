//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::sftp's client against its server on the loopback, a temporary
// directory served: every operation at its boundaries, the errors as their
// errno values, the ways out of the root tried on the disk (".." and
// absolute paths, symlinks the client makes and symlinks already there
// pointing out, a hard link to a file outside, a rename out), files of
// megabytes both ways, requests from many tasks and threads at once, a
// read-only server, a closed session.
#include <tests/expected_access.h>
#include <tests/net/ssh/helpers.h>
#include <tests/common/text_bytes.h>
#include <tests/net/slow_relay.h>
#include <sgcl/net/sftp.h>
#include <sgcl/compress/sevenzip.h>
#include <sgcl/compress/zip.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <thread>
#include <vector>
#include <climits>
#include <cstdio>
#include <stdexcept>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

using namespace sgcl;
using namespace sgcl_ssh_test;
namespace fsys = std::filesystem;

namespace {
    // A directory served over a server of the module's, and a client
    // connected to it
    struct Served {
        fsys::path root;
        fsys::path outside;
        net::ssh::server srv;
        uint16_t port = 0;
        net::sftp::client fs;

        explicit Served(net::sftp::server_options o = {}, const char* name = "sftp") {
            auto base = temp_dir(name);
            root = base / "root";
            outside = base / "outside";
            fsys::create_directories(root);
            fsys::create_directories(outside);
            std::ofstream(outside / "secret") << "do not read";
            srv = net::ssh::server();
            srv.host_keys = {key("ed25519")};
            srv.no_client_auth = true;
            sgcl::string r(root.string());
            srv.handle([r, o](net::ssh::server_session s) {
                if (s.subsystem() == "sftp") {
                    (void)net::sftp::serve(s, r, o);
                }
            });
            auto l = *net::tcp::listen("127.0.0.1:0");
            port = l.local_endpoint().port();
            async::go(serve_task(srv, l));
            auto opts = client_options();
            opts.keys = {};
            auto c = net::sftp::client::connect(sgcl::string("127.0.0.1:" + std::to_string(port)), opts);
            EXPECT_TRUE(c) << text(c.error().message());
            if (c) {
                fs = *c;
            }
        }

        ~Served() {
            if (fs) {
                (void)fs.close();
            }
            srv.close();
            fsys::remove_all(root.parent_path());
        }

        std::string disk(const std::string& rel) const {
            return read_file((root / rel).string());
        }
    };

    std::string err(const io::error& e) {
        return text(e.message());
    }
}

TEST(SftpLoopback, FilesReadWrittenSeekedAsStreams) {
    Served s;
    auto& fs = s.fs;
    EXPECT_TRUE(fs.write_file(sgcl::string("/a.txt"), slice<const byte>(sgcl::string("hello, world"))));
    EXPECT_EQ(s.disk("a.txt"), "hello, world");
    EXPECT_EQ(text(*fs.read_text(sgcl::string("a.txt"))), "hello, world");   // relative: under "/"
    auto f = fs.open(sgcl::string("/a.txt"), io::open_flags::read | io::open_flags::write);
    ASSERT_TRUE(f) << err(f.error());
    vector<byte> buf(5);
    ASSERT_EQ(*f->read(buf.as_slice()), 5u);
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(buf.data()), 5), "hello");
    EXPECT_EQ(*f->seek(7), 7u);
    EXPECT_EQ(text(*f->read_all_text()), "world");
    EXPECT_EQ(*f->read(buf.as_slice()), 0u);   // the end
    EXPECT_EQ(*f->seek(-5, io::seek_from::end), 7u);
    ASSERT_TRUE(f->write(sgcl::string("WORLD")));
    EXPECT_EQ(*f->seek(0, io::seek_from::current), 12u);
    EXPECT_EQ(*f->read_at(buf.as_slice(), 0), 5u);
    ASSERT_TRUE(f->write_at(text_bytes("H"), 0));
    EXPECT_EQ(f->stat()->size, 12u);
    ASSERT_TRUE(f->truncate(5));
    ASSERT_TRUE(f->sync());
    ASSERT_TRUE(f->close());
    ASSERT_TRUE(f->close());   // twice: nothing
    EXPECT_TRUE(f->is_closed());
    EXPECT_EQ(f->read(buf.as_slice()).error().code(), io::errc::closed);
    EXPECT_EQ(s.disk("a.txt"), "Hello");
    EXPECT_FALSE(f->seek(-100, io::seek_from::current));
    // create, append, exclusive
    auto c = fs.create(sgcl::string("/c"), io::permissions(0600));
    ASSERT_TRUE(c);
    ASSERT_TRUE(c->write(sgcl::string("one")));
    ASSERT_TRUE(c->close());
    EXPECT_EQ(unsigned(fs.stat(sgcl::string("/c"))->mode) & 0777, 0600u);
    auto app = fs.open(sgcl::string("/c"), io::open_flags::append);
    ASSERT_TRUE(app->write(sgcl::string("two")));
    ASSERT_TRUE(app->close());
    EXPECT_EQ(s.disk("c"), "onetwo");
    auto excl = fs.open(sgcl::string("/c"), io::open_flags::write | io::open_flags::create | io::open_flags::exclusive);
    ASSERT_FALSE(excl);
    EXPECT_EQ(excl.error().code(), net::errc::sftp_failure);
    // a stream of io: copy from a local file
    auto local = s.root.parent_path() / "local";
    std::ofstream(local) << std::string(100000, 'q');
    auto lf = *io::open(sgcl::string(local.string()));
    auto rf = *fs.create(sgcl::string("/copied"));
    EXPECT_EQ(*io::copy(rf, lf), 100000u);
    ASSERT_TRUE(rf.close());
    EXPECT_EQ(s.disk("copied"), std::string(100000, 'q'));
    (void)lf.close();
    // an io::writer and an io::reader made of a file: its state bound (the
    // handle a temporary here), each half through the file's operations,
    // the stream's close the file's
    io::writer w = *fs.create(sgcl::string("/bound"));
    ASSERT_TRUE(w.write(text_bytes("bound ")));
    ASSERT_TRUE(async::spawn(w.async_write(slice<const byte>(sgcl::string("bytes")))).wait());
    ASSERT_TRUE(w.close());
    EXPECT_EQ(s.disk("bound"), "bound bytes");
    io::reader r = *fs.open(sgcl::string("/bound"));
    vector<byte> head(6);
    ASSERT_EQ(*r.read(head.as_slice()), 6u);
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(head.data()), 6), "bound ");
    vector<byte> rest(16);
    ASSERT_EQ(*async::spawn(r.async_read(rest.as_slice())).wait(), 5u);
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(rest.data()), 5), "bytes");
    ASSERT_TRUE(async::spawn(r.async_close()).wait());
}

TEST(SftpLoopback, StatsListingsAndTheFileSystem) {
    Served s;
    auto& fs = s.fs;
    ASSERT_TRUE(fs.mkdir(sgcl::string("/dir"), io::permissions(0750)));
    EXPECT_EQ(fs.mkdir(sgcl::string("/dir")).error().code(), net::errc::sftp_failure);   // there already
    EXPECT_TRUE(fs.mkdir(sgcl::string("/no/parent")).error().is_not_found());
    ASSERT_TRUE(fs.mkdir_all(sgcl::string("/a/b/c")));
    ASSERT_TRUE(fs.mkdir_all(sgcl::string("/a/b/c")));   // there: no error
    ASSERT_TRUE(fs.write_file(sgcl::string("/dir/f"), slice<const byte>(sgcl::string("12345"))));
    EXPECT_EQ(fs.mkdir_all(sgcl::string("/dir/f/x")).error().code(), std::errc::not_a_directory);
    auto st = fs.stat(sgcl::string("/dir/f"));
    ASSERT_TRUE(st);
    EXPECT_EQ(st->name, "f");
    EXPECT_EQ(st->size, 5u);
    EXPECT_TRUE(st->is_regular());
    EXPECT_TRUE(fs.stat(sgcl::string("/dir"))->is_directory());
    EXPECT_EQ(unsigned(fs.stat(sgcl::string("/dir"))->mode) & 0777, 0750u & ~0u);
    EXPECT_TRUE(fs.stat(sgcl::string("/none")).error().is_not_found());
    EXPECT_TRUE(*fs.exists(sgcl::string("/dir/f")));
    EXPECT_FALSE(*fs.exists(sgcl::string("/dir/g")));
    ASSERT_TRUE(fs.symlink(sgcl::string("f"), sgcl::string("/dir/l")));
    EXPECT_TRUE(fs.lstat(sgcl::string("/dir/l"))->is_symlink());
    EXPECT_TRUE(fs.stat(sgcl::string("/dir/l"))->is_regular());
    EXPECT_EQ(fs.read_link(sgcl::string("/dir/l")), "f");
    EXPECT_EQ(fs.real_path(sgcl::string("/dir/./../dir/l")), "/dir/f");
    EXPECT_EQ(fs.real_path(sgcl::string(".")), "/");
    EXPECT_EQ(fs.home_dir(), "/");
    // a listing of many entries (the server answers 100 a time)
    for (int i = 0; i < 250; ++i) {
        std::ofstream(s.root / "dir" / ("n" + std::to_string(i)));
    }
    auto list = fs.read_dir(sgcl::string("/dir"));
    ASSERT_TRUE(list);
    EXPECT_EQ(list->size(), 252u);
    EXPECT_TRUE(fs.read_dir(sgcl::string("/dir/f")).error().is_not_found());   // ENOTDIR as SSH_FX_NO_SUCH_FILE, as OpenSSH answers it
    // attributes
    ASSERT_TRUE(fs.chmod(sgcl::string("/dir/f"), io::permissions(0604)));
    EXPECT_EQ(unsigned(fs.stat(sgcl::string("/dir/f"))->mode), 0604u);
    auto when = io::file_time(std::chrono::seconds(1500000000));
    ASSERT_TRUE(fs.set_modified(sgcl::string("/dir/f"), when));
    EXPECT_EQ(fs.stat(sgcl::string("/dir/f"))->modified, when);
    net::sftp::attributes a;
    a.size = 2;
    ASSERT_TRUE(fs.set_stat(sgcl::string("/dir/f"), a));
    EXPECT_EQ(s.disk("dir/f"), "12");
    auto v = fs.stat_fs(sgcl::string("/"));
    ASSERT_TRUE(v);
    EXPECT_GT(v->block_size, 0u);
    EXPECT_EQ(fs.limits().max_read_length, net::sftp::detail::MaxData);
    EXPECT_TRUE(fs.has_extension("posix-rename@openssh.com"));
    EXPECT_FALSE(fs.has_extension("copy-data"));
}

TEST(SftpLoopback, RenamesRemovesAndLinks) {
    Served s;
    auto& fs = s.fs;
    ASSERT_TRUE(fs.write_file(sgcl::string("/a"), slice<const byte>(sgcl::string("a"))));
    ASSERT_TRUE(fs.write_file(sgcl::string("/b"), slice<const byte>(sgcl::string("b"))));
    ASSERT_TRUE(fs.rename(sgcl::string("/a"), sgcl::string("/b")));   // replaced, as io::rename
    EXPECT_EQ(s.disk("b"), "a");
    EXPECT_TRUE(fs.rename(sgcl::string("/a"), sgcl::string("/c")).error().is_not_found());
    ASSERT_TRUE(fs.hard_link(sgcl::string("/b"), sgcl::string("/h")));
    EXPECT_EQ(s.disk("h"), "a");
    ASSERT_TRUE(fs.mkdir_all(sgcl::string("/t/u/v")));
    ASSERT_TRUE(fs.write_file(sgcl::string("/t/u/v/w"), slice<const byte>(sgcl::string("w"))));
    ASSERT_TRUE(fs.symlink(sgcl::string("/b"), sgcl::string("/t/link")));
    EXPECT_EQ(fs.rmdir(sgcl::string("/t")).error().code(), net::errc::sftp_failure);   // not empty
    ASSERT_TRUE(fs.remove(sgcl::string("/t/link")));                                // the link, not its target
    EXPECT_TRUE(fsys::exists(s.root / "b"));
    ASSERT_TRUE(fs.remove_all(sgcl::string("/t")));
    EXPECT_FALSE(fsys::exists(s.root / "t"));
    ASSERT_TRUE(fs.remove_all(sgcl::string("/t")));   // not there: no error
    ASSERT_TRUE(fs.mkdir(sgcl::string("/empty")));
    ASSERT_TRUE(fs.remove(sgcl::string("/empty")));   // an empty directory too, as io::remove
    EXPECT_TRUE(fs.remove(sgcl::string("/none")).error().is_not_found());
    EXPECT_EQ(fs.rmdir(sgcl::string("/")).error().code(), std::errc::permission_denied);
}

// remove_all over a server's tree, a loop over the directories open since
// package 1213 (DESIGN 545, 1213; the rules lint's G2 row of client.cpp):
// 256 directories below the one named removed with their files; 257
// refused (too many levels, as a loop of links would be) before the deepest
// directory is reached, its file still there
TEST(SftpLoopback, RemoveAllAtTheLimitOfLevels) {
    Served s;
    auto& fs = s.fs;
    auto make = [&](int levels) {
        fsys::path p = s.root / "t";
        std::string rel = "/t";
        for (int i = 0; i < levels; ++i) {
            p /= "d";
            rel += "/d";
        }
        fsys::create_directories(p);
        std::ofstream(p / "f") << "deep";
        std::ofstream(s.root / "t" / "beside") << "b";
        return rel;
    };
    make(256);
    ASSERT_TRUE(fs.remove_all(sgcl::string("/t")));
    EXPECT_FALSE(fsys::exists(s.root / "t"));
    const std::string deepest = make(257);
    auto refused = fs.remove_all(sgcl::string("/t"));
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().code(), std::errc::too_many_symbolic_link_levels);
    EXPECT_EQ(text(*fs.read_text(sgcl::string(deepest + "/f"))), "deep");
    fsys::remove_all(s.root / "t");
}

TEST(SftpLoopback, NoWayOutOfTheRoot) {
    Served s;
    auto& fs = s.fs;
    const std::string secret = (s.outside / "secret").string();
    // ".." and absolute paths: the root's own
    EXPECT_TRUE(fs.stat(sgcl::string("/../outside/secret")).error().is_not_found());
    EXPECT_TRUE(fs.stat(sgcl::string("../../outside/secret")).error().is_not_found());
    EXPECT_TRUE(fs.read_file(sgcl::string(secret)).error().is_not_found());
    EXPECT_EQ(fs.real_path(sgcl::string("/../../..")), "/");
    // a symlink the client makes, pointing out: followed within the root
    ASSERT_TRUE(fs.symlink(sgcl::string(secret), sgcl::string("/abs")));
    ASSERT_TRUE(fs.symlink(sgcl::string("../outside/secret"), sgcl::string("/rel")));
    ASSERT_TRUE(fs.symlink(sgcl::string("../.."), sgcl::string("/up")));
    EXPECT_TRUE(fs.read_file(sgcl::string("/abs")).error().is_not_found());
    EXPECT_TRUE(fs.read_file(sgcl::string("/rel")).error().is_not_found());
    EXPECT_TRUE(fs.read_file(sgcl::string("/up/outside/secret")).error().is_not_found());
    EXPECT_EQ(fs.real_path(sgcl::string("/up")), "/");
    // a symlink already there pointing out (made on the server's side)
    fsys::create_symlink(s.outside, s.root / "planted");
    fsys::create_symlink(secret, s.root / "planted_file");
    EXPECT_TRUE(fs.read_file(sgcl::string("/planted/secret")).error().is_not_found());
    EXPECT_TRUE(fs.read_file(sgcl::string("/planted_file")).error().is_not_found());
    // writing through a symlink pointing out: its target is a path under the
    // root, where the directories are not, or made inside the root
    EXPECT_TRUE(fs.write_file(sgcl::string("/abs"), slice<const byte>(sgcl::string("x"))).error().is_not_found());
    ASSERT_TRUE(fs.mkdir(sgcl::string("/outside")));
    ASSERT_TRUE(fs.write_file(sgcl::string("/rel"), slice<const byte>(sgcl::string("inside"))));
    EXPECT_EQ(read_file(secret), "do not read");
    EXPECT_EQ(s.disk("outside/secret"), "inside");
    // listing and stat through them see the root's tree
    EXPECT_TRUE(fs.read_dir(sgcl::string("/planted")).error().is_not_found());
    auto up = fs.read_dir(sgcl::string("/up"));
    ASSERT_TRUE(up);
    bool sees_root_parent = false;
    for (auto& e : *up) {
        sees_root_parent |= e.name == "root";   // the served directory's own name: seen only from its parent
    }
    EXPECT_FALSE(sees_root_parent);
    // a hard link of a file outside, a rename out
    EXPECT_FALSE(fs.hard_link(sgcl::string("/planted_file"), sgcl::string("/hl")) && fsys::exists(s.root / "hl") &&
                 read_file((s.root / "hl").string()) == "do not read");
    ASSERT_TRUE(fs.write_file(sgcl::string("/mine"), slice<const byte>(sgcl::string("m"))));
    ASSERT_TRUE(fs.rename(sgcl::string("/mine"), sgcl::string("/../outside/mine")));
    EXPECT_FALSE(fsys::exists(s.outside / "mine"));
    EXPECT_TRUE(fsys::exists(s.root / "outside" / "mine"));
    // loops end
    ASSERT_TRUE(fs.symlink(sgcl::string("loop2"), sgcl::string("/loop1")));
    ASSERT_TRUE(fs.symlink(sgcl::string("loop1"), sgcl::string("/loop2")));
    auto loop = fs.stat(sgcl::string("/loop1"));
    ASSERT_FALSE(loop);
    EXPECT_TRUE(loop.error().is_not_found()) << err(loop.error());   // ELOOP as SSH_FX_NO_SUCH_FILE, as OpenSSH answers it
    // a FIFO is no file to serve
    ASSERT_EQ(::mkfifo((s.root / "fifo").c_str(), 0600), 0);
    EXPECT_FALSE(fs.open(sgcl::string("/fifo")));
    // the file outside was never touched
    EXPECT_EQ(read_file(secret), "do not read");
}

TEST(SftpLoopback, LargeFilesBothWays) {
    Served s;
    auto& fs = s.fs;
    const size_t size = 48 * 1024 * 1024 + 12345;
    auto base = s.root.parent_path();
    {
        std::ofstream out(base / "big", std::ios::binary);
        std::string block(1 << 20, 0);
        for (size_t at = 0; at < size; at += block.size()) {
            for (size_t i = 0; i < block.size(); ++i) {
                block[i] = char((at + i) * 2654435761u >> 13);
            }
            out.write(block.data(), std::streamsize(std::min(block.size(), size - at)));
        }
    }
    auto up = fs.upload(sgcl::string((base / "big").string()), sgcl::string("/big"));
    ASSERT_TRUE(up) << err(up.error());
    EXPECT_EQ(*up, size);
    EXPECT_EQ(fsys::file_size(s.root / "big"), size);
    auto down = fs.download(sgcl::string("/big"), sgcl::string((base / "back").string()));
    ASSERT_TRUE(down) << err(down.error());
    EXPECT_EQ(*down, size);
    EXPECT_TRUE(read_file((base / "big").string()) == read_file((base / "back").string()));
    auto whole = fs.read_file(sgcl::string("/big"));
    ASSERT_TRUE(whole);
    EXPECT_EQ(whole->size(), size);
    // empty files
    ASSERT_TRUE(fs.write_file(sgcl::string("/empty"), slice<const byte>()));
    EXPECT_EQ(fs.read_file(sgcl::string("/empty"))->size(), 0u);
    std::ofstream(base / "empty_local");
    EXPECT_EQ(*fs.upload(sgcl::string((base / "empty_local").string()), sgcl::string("/e2")), 0u);
    EXPECT_EQ(*fs.download(sgcl::string("/e2"), sgcl::string((base / "e3").string())), 0u);
    // errors of a transfer
    EXPECT_TRUE(fs.upload(sgcl::string((base / "none").string()), sgcl::string("/x")).error().is_not_found());
    EXPECT_TRUE(fs.download(sgcl::string("/none"), sgcl::string((base / "y").string())).error().is_not_found());
    EXPECT_TRUE(fs.upload(sgcl::string((base / "big").string()), sgcl::string("/no/dir/x")).error().is_not_found());
}

TEST(SftpLoopback, RequestsFromManyTasksAndThreads) {
    Served s;
    net::sftp::client fs = s.fs;
    for (int i = 0; i < 16; ++i) {
        std::ofstream(s.root / ("f" + std::to_string(i))) << std::string(size_t(1000 + i * 977), char('a' + i));
    }
    std::atomic<int> good{0};
    vector<thread> threads;
    for (int t = 0; t < 8; ++t) {
        threads.push_back(thread([&, t] {
            for (int i = 0; i < 16; ++i) {
                int k = (t + i) % 16;
                auto b = fs.read_text(sgcl::string("/f" + std::to_string(k)));
                if (b && text(*b) == std::string(size_t(1000 + k * 977), char('a' + k))) {
                    ++good;
                }
                (void)fs.stat(sgcl::string("/f0"));
            }
        }));
    }
    for (auto& t : threads) {
        t.join();
    }
    EXPECT_EQ(good.load(), 8 * 16);
    // in tasks
    auto task = [](net::sftp::client c, int k) -> async::task<bool> {
        auto w = co_await c.async_write_file(sgcl::string("/t" + std::to_string(k)), slice<const byte>(sgcl::string("task")));
        auto r = co_await c.async_read_text(sgcl::string("/t" + std::to_string(k)));
        co_return w && r && *r == "task";
    };
    vector<async::task<bool>> tasks;
    for (int k = 0; k < 32; ++k) {
        tasks.push_back(async::spawn(task(fs, k)));
    }
    int ok = 0;
    for (auto& t : tasks) {
        ok += t.wait() ? 1 : 0;
    }
    EXPECT_EQ(ok, 32);
}

TEST(SftpLoopback, AReadOnlyServer) {
    net::sftp::server_options o;
    o.read_only = true;
    Served s(o, "sftp_ro");
    std::ofstream(s.root / "f") << "x";
    auto& fs = s.fs;
    EXPECT_EQ(text(*fs.read_text(sgcl::string("/f"))), "x");
    EXPECT_TRUE(fs.write_file(sgcl::string("/g"), slice<const byte>(sgcl::string("y"))).error().is_permission());
    EXPECT_TRUE(fs.open(sgcl::string("/f"), io::open_flags::write).error().is_permission());
    EXPECT_TRUE(fs.remove(sgcl::string("/f")).error().is_permission());
    EXPECT_TRUE(fs.mkdir(sgcl::string("/d")).error().is_permission());
    EXPECT_TRUE(fs.rename(sgcl::string("/f"), sgcl::string("/g")).error().is_permission());
    EXPECT_TRUE(fs.chmod(sgcl::string("/f"), io::permissions(0777)).error().is_permission());
    EXPECT_TRUE(fs.symlink(sgcl::string("f"), sgcl::string("/l")).error().is_permission());
    EXPECT_EQ(read_file((s.root / "f").string()), "x");
}

TEST(SftpLoopback, AClosedSessionAndBoundaries) {
    Served s;
    net::sftp::client fs = s.fs;
    EXPECT_FALSE(net::sftp::client());
    EXPECT_FALSE(net::sftp::file());
    auto f = *fs.create(sgcl::string("/f"));
    EXPECT_EQ(*f.write(span<const byte>()), 0u);   // nothing
    vector<byte> none;
    EXPECT_EQ(*f.read(none.as_slice()), 0u);
    EXPECT_EQ(f.path(), "/f");
    ASSERT_TRUE(fs.close());
    EXPECT_TRUE(fs.is_closed());
    EXPECT_EQ(fs.stat(sgcl::string("/f")).error().code(), io::errc::closed);
    EXPECT_EQ(f.write(sgcl::string("x")).error().code(), io::errc::closed);
    ASSERT_TRUE(fs.close());   // twice: nothing
    s.fs = net::sftp::client();
    // a session over an SSH connection there is, which stays open after
    auto c = *net::ssh::client::connect(sgcl::string("127.0.0.1:" + std::to_string(s.port)), [] {
        auto o = client_options();
        o.keys = {};
        return o;
    }());
    auto fs2 = net::sftp::client::connect(c);
    ASSERT_TRUE(fs2);
    EXPECT_TRUE(fs2->stat(sgcl::string("/f")));
    ASSERT_TRUE(fs2->close());
    EXPECT_FALSE(c.is_closed());
    EXPECT_EQ(text(c.run(sgcl::string("x"))->out), "");   // the connection still serves
    // a server whose sessions are no SFTP: its silence ends the wait
    net::ssh::server silent;
    silent.host_keys = {key("ed25519")};
    silent.no_client_auth = true;
    silent.handle([](net::ssh::server_session x) {});   // ends at once
    LocalServer plain(silent);
    auto co = client_options();
    co.keys = {};
    auto c2 = *net::ssh::client::connect(plain.address(), co);
    EXPECT_FALSE(net::sftp::client::connect(c2));
    // the root not there
    net::ssh::server bad;
    bad.host_keys = {key("ed25519")};
    bad.no_client_auth = true;
    std::atomic<bool> refused{false};
    bad.handle([&refused](net::ssh::server_session x) {
        auto r = net::sftp::serve(x, sgcl::string("/no/such/root"));
        refused = !r && r.error().is_not_found();
    });
    LocalServer b(bad);
    auto o = client_options();
    o.keys = {};
    EXPECT_FALSE(net::sftp::client::connect(b.address(), o));
    EXPECT_TRUE(refused.load());
}

// A file of the server's as an io::random_source (DESIGN 783: its state's
// table; DESIGN 763 point 5 left it a missing specialization): read_at at an
// offset with the position untouched, seek, the size by the server's stat
// (stream_size, one FSTAT), the value kept past the file handle
TEST(SftpLoopback, AFileAsARandomSource) {
    Served s;
    ASSERT_TRUE(s.fs);
    std::ofstream(s.root / "r") << "0123456789";
    io::random_source rs;
    {
        auto f = s.fs.open(sgcl::string("/r"));
        ASSERT_TRUE(f) << err(f.error());
        static_assert(sgcl::req::declares<net::sftp::file, io::family::reader_at> && sgcl::req::declares<net::sftp::file, io::family::seeker>);
        rs = io::random_source(*f);
        auto size = f->stream_size();
        ASSERT_TRUE(size);
        EXPECT_EQ(*size, 10u);
        EXPECT_EQ(value_of(f->seek(0, io::seek_from::current)), 0u);   // the position untouched by the stat
    }
    vector<byte> buf(4);
    auto chars = [&](size_t n) { return std::string(reinterpret_cast<const char*>(buf.data()), n); };
    auto n = rs.read_at(span<byte>(buf), 3);
    ASSERT_TRUE(n);
    EXPECT_EQ(chars(*n), "3456");
    EXPECT_EQ(value_of(rs.stream_size()), 10u);
    EXPECT_EQ(value_of(rs.seek(2, io::seek_from::begin)), 2u);
    auto t = rs.async_read_at(slice<byte>(buf), 8).wait();
    ASSERT_TRUE(t);
    EXPECT_EQ(chars(*t), "89");
    EXPECT_EQ(value_of(rs.read_at(span<byte>(buf), 10)), 0u);   // at the end
}

// A zip and a 7z archive read from a file of the server's (DESIGN 790: the
// archives open from any io::random_source): the entries and their data as
// from(bytes) gives them, the SFTP file passed as it is (it converts) and as
// a value made of it, a task's open too; the archive holds the file's state
// past the handle
TEST(SftpLoopback, ArchivesOverAFileOfTheServer) {
    Served s;
    ASSERT_TRUE(s.fs);
    std::string big(150000, '\0');
    for (size_t i = 0; i < big.size(); ++i) {
        big[i] = char((i * 2654435761u) >> 13);
    }
    auto bytes_of = [](const std::string& t) { return span<const byte>(reinterpret_cast<const byte*>(t.data()), t.size()); };
    auto save = [&](const char* name, const slice<const byte>& d) {
        std::ofstream(s.root / name, std::ios::binary).write(reinterpret_cast<const char*>(d.data()), std::streamsize(d.size()));
    };
    {
        io::buffer out;
        compress::zip::writer w{io::writer(out)};
        ASSERT_TRUE(w.add("big.bin", bytes_of(big)));
        ASSERT_TRUE(w.add("small.txt", bytes_of("small")));
        ASSERT_TRUE(w.close());
        save("a.zip", out.data());
    }
    {
        io::buffer out;
        compress::sevenzip::writer w(out);
        ASSERT_TRUE(w.add("big.bin", bytes_of(big), {}));
        ASSERT_TRUE(w.add("small.txt", bytes_of("small"), {}));
        ASSERT_TRUE(w.close());
        save("a.7z", out.data());
    }
    auto check = [&](const auto& a) {
        EXPECT_EQ(a.entries().size(), 2u);
        auto b = a.read("big.bin");
        ASSERT_TRUE(b);
        EXPECT_TRUE(std::equal(b->begin(), b->end(), bytes_of(big).begin(), bytes_of(big).end()));
        auto t = a.read("small.txt");
        ASSERT_TRUE(t);
        EXPECT_EQ(std::string(reinterpret_cast<const char*>(t->data()), t->size()), "small");
    };
    sgcl::optional<compress::zip::archive> kept;
    {
        auto f = s.fs.open(sgcl::string("/a.zip"));
        ASSERT_TRUE(f) << err(f.error());
        auto a = compress::zip::archive::open(*f);
        ASSERT_TRUE(a) << text(a.error().message());
        check(*a);
        auto v = compress::zip::archive::open(io::random_source(*f));
        ASSERT_TRUE(v);
        check(*v);
        kept = *v;
    }
    check(*kept);   // the file's state held by the archive past the handle
    {
        auto f = s.fs.open(sgcl::string("/a.7z"));
        ASSERT_TRUE(f) << err(f.error());
        auto a = compress::sevenzip::archive::open(*f);
        ASSERT_TRUE(a) << text(a.error().message());
        check(*a);
        auto t = async::spawn([](net::sftp::file f) -> async::task<bool> {
            auto a = co_await compress::sevenzip::archive::async_open(io::random_source(f));
            if (!a) {
                co_return false;
            }
            auto r = co_await a->async_read(*a->find("small.txt"));
            co_return r && r->size() == 5;
        }(*f));
        EXPECT_TRUE(t.wait());
    }
}

// A file's synchronous primitives on the caller's memory (DESIGN 833, 834):
// read, write, read_at and write_at take a span, so a stack array and a
// std::vector pass as they are. An empty span moves nothing; a span larger
// than the file answers what the file holds; a write of 1 MiB from a
// std::vector, far past one request's 32 KiB and the channel's window,
// goes whole, and read_at into a std::vector larger than the file reads it
// back; the position moves with read and write, never with read_at and
// write_at
TEST(SftpLoopback, AFileReadsAndWritesTheCallersMemory) {
    Served s;
    ASSERT_TRUE(s.fs);
    auto f = s.fs.open(sgcl::string("/span"), io::open_flags::read | io::open_flags::write | io::open_flags::create);
    ASSERT_TRUE(f) << err(f.error());
    byte none[1];
    EXPECT_EQ(value_of(f->write(span<const byte>(none).first(0))), 0u);
    EXPECT_EQ(value_of(f->write_at(span<const byte>(none).first(0), 5)), 0u);
    EXPECT_EQ(value_of(f->read(span<byte>(none).first(0))), 0u);
    EXPECT_EQ(value_of(f->read_at(span<byte>(none).first(0), 0)), 0u);
    const char hello[] = "hello";
    EXPECT_EQ(value_of(f->write(span<const byte>(reinterpret_cast<const byte*>(hello), 5))), 5u);
    EXPECT_EQ(value_of(f->seek(0, io::seek_from::current)), 5u);
    byte stack[64];
    EXPECT_EQ(value_of(f->read_at(span<byte>(stack), 0)), 5u);   // larger than the file
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(stack), 5), "hello");
    EXPECT_EQ(value_of(f->seek(0, io::seek_from::current)), 5u);   // read_at leaves it
    EXPECT_EQ(value_of(f->write_at(span<const byte>(reinterpret_cast<const byte*>("J"), 1), 0)), 1u);
    EXPECT_EQ(value_of(f->seek(0)), 0u);
    EXPECT_EQ(value_of(f->read(span<byte>(stack))), 5u);
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(stack), 5), "Jello");
    EXPECT_EQ(value_of(f->read(span<byte>(stack))), 0u);   // the end
    constexpr size_t Total = size_t(1) << 20;
    std::vector<byte> data(Total);
    for (size_t i = 0; i < Total; ++i) {
        data[i] = byte(uint8_t(i * 131 + 7 + (i >> 12)));
    }
    EXPECT_EQ(value_of(f->write_at(span<const byte>(data), 5)), Total);
    std::vector<byte> back(Total + 100, byte(0xEE));
    size_t got = 0;
    for (;;) {
        auto n = f->read_at(span<byte>(back).subspan(got), 5 + got);
        ASSERT_TRUE(n) << err(n.error());
        if (*n == 0) {
            break;
        }
        got += *n;
    }
    EXPECT_EQ(got, Total);
    EXPECT_TRUE(std::equal(data.begin(), data.end(), back.begin()));
    EXPECT_EQ(back[Total], byte(0xEE));
    ASSERT_TRUE(f->close());
    EXPECT_EQ(s.disk("span").size(), Total + 5);
    EXPECT_EQ(s.disk("span").substr(0, 5), "Jello");
}

namespace {
    // A text of the program's (MIXINS §9): the families line and the
    // contract alone, as_string() and no slice of its own
    struct Shout {
        using families = sgcl::families<sgcl::family::text>;

        sgcl::string as_string() const {
            return sgcl::string("LOUD");
        }
    };
}

// write_file of text (RULES §4 "Text in"): a member of family::text kept as
// it is — a string, a slice of one, the program's own class — and a view or
// a literal copied into a string first; both forms, an empty text making an
// empty file. Before DESIGN 881 only the slice of bytes compiled, a literal
// did not
TEST(SftpLoopback, WriteFileTakesText) {
    static_assert(requires(const net::sftp::client& c) { c.write_file(sgcl::string("/x"), "literal"); });
    static_assert(requires(const net::sftp::client& c) { c.write_file(sgcl::string("/x"), std::string("std")); });
    static_assert(requires(const net::sftp::client& c) { c.write_file(sgcl::string("/x"), Shout()); });
    static_assert(requires(const net::sftp::client& c) { c.async_write_file(sgcl::string("/x"), "literal"); });
    Served s;
    auto& fs = s.fs;
    const sgcl::string whole("a string, its own object");
    const sgcl::string longer("a piece of a longer string");
    std::string std_text("a std::string, viewed");
    ASSERT_TRUE(fs.write_file(sgcl::string("/literal"), "a literal"));
    ASSERT_TRUE(fs.write_file(sgcl::string("/whole"), whole));
    ASSERT_TRUE(fs.write_file(sgcl::string("/piece"), longer.substr(2, 5)));
    ASSERT_TRUE(fs.write_file(sgcl::string("/std"), std_text));
    ASSERT_TRUE(fs.write_file(sgcl::string("/view"), std::string_view("a view")));
    ASSERT_TRUE(fs.write_file(sgcl::string("/shout"), Shout()));
    ASSERT_TRUE(fs.write_file(sgcl::string("/empty_text"), ""));
    ASSERT_TRUE(fs.async_write_file(sgcl::string("/async_literal"), "in a task").wait());
    ASSERT_TRUE(fs.async_write_file(sgcl::string("/async_whole"), whole).wait());
    ASSERT_TRUE(fs.async_write_file(sgcl::string("/async_shout"), Shout()).wait());
    std_text.assign("changed after the call");   // the view's text was copied at the call
    EXPECT_EQ(s.disk("literal"), "a literal");
    EXPECT_EQ(s.disk("whole"), "a string, its own object");
    EXPECT_EQ(s.disk("piece"), "piece");
    EXPECT_EQ(s.disk("std"), "a std::string, viewed");
    EXPECT_EQ(s.disk("view"), "a view");
    EXPECT_EQ(s.disk("shout"), "LOUD");
    EXPECT_EQ(s.disk("empty_text"), "");
    EXPECT_EQ(s.disk("async_literal"), "in a task");
    EXPECT_EQ(s.disk("async_whole"), "a string, its own object");
    EXPECT_EQ(s.disk("async_shout"), "LOUD");
    // the bytes' form as before: a vector of bytes, a slice of them
    vector<byte> raw(3, byte('b'));
    ASSERT_TRUE(fs.write_file(sgcl::string("/bytes"), raw));
    EXPECT_EQ(s.disk("bytes"), "bbb");
}

namespace {
    template<class B>
    concept WriteFileTakes = requires(const net::sftp::client& c, B b) { c.write_file(sgcl::string("/x"), b); };
    template<class B>
    concept AsyncWriteFileTakes = requires(const net::sftp::client& c, B b) { c.async_write_file(sgcl::string("/x"), b); };
}

// write_file's bytes (module review D3, RULES §4 "Bytes and elements in"):
// the synchronous form reads the caller's memory through a span, kept by
// nothing past the call; the task form keeps its buffer until it ends and
// takes a slice with its owner, never a span
TEST(SftpLoopback, WriteFileTakesASpanAndItsTaskASlice) {
    static_assert(WriteFileTakes<span<const byte>>);
    static_assert(WriteFileTakes<slice<const byte>>);
    static_assert(AsyncWriteFileTakes<slice<const byte>>);
    static_assert(!AsyncWriteFileTakes<span<const byte>>);
    Served s;
    auto& fs = s.fs;
    const unsigned char bytes[] = {'a', 'b', 'c', 'd', 'e', 'f', 'g', 'h'};
    const span<const byte> all(reinterpret_cast<const byte*>(bytes), sizeof bytes);
    ASSERT_TRUE(fs.write_file(sgcl::string("/empty"), all.first(0)));
    ASSERT_TRUE(fs.write_file(sgcl::string("/one"), all.first(1)));
    ASSERT_TRUE(fs.write_file(sgcl::string("/piece"), all.subspan(2, 3)));   // a piece of a larger buffer
    std::vector<unsigned char> large(300000);
    for (size_t i = 0; i < large.size(); ++i) {
        large[i] = static_cast<unsigned char>(i * 7 + 1);
    }
    ASSERT_TRUE(fs.write_file(sgcl::string("/large"), span<const byte>(reinterpret_cast<const byte*>(large.data()), large.size())));
    const sgcl::string owner("0123456789");
    const slice<const byte> whole(owner);
    ASSERT_TRUE(fs.async_write_file(sgcl::string("/async_empty"), whole.subslice(0, 0)).wait());
    ASSERT_TRUE(fs.async_write_file(sgcl::string("/async_piece"), whole.subslice(3, 4)).wait());
    EXPECT_EQ(s.disk("empty"), "");
    EXPECT_EQ(s.disk("one"), "a");
    EXPECT_EQ(s.disk("piece"), "cde");
    EXPECT_EQ(s.disk("large"), std::string(large.begin(), large.end()));
    EXPECT_EQ(s.disk("async_empty"), "");
    EXPECT_EQ(s.disk("async_piece"), "3456");
}

// A time SFTP version 3 cannot carry (uint32 seconds since 1970) is the
// calling program's mistake, refused before anything is sent (module
// review D2): the old code sent it cut to 32 bits, a time the program
// never asked for. 0 and 2^32 - 1 seconds are carried; -1 s and 2^32 s
// throw invalid_argument, from client::set_stat, set_modified and
// file::set_stat alike, their task forms at the call
TEST(SftpLoopback, ATimeOutsideVersion3IsRefused) {
    Served s;
    auto& fs = s.fs;
    ASSERT_TRUE(fs.write_file(sgcl::string("/f"), "x"));
    using std::chrono::seconds;
    const io::file_time first{seconds(0)};
    const io::file_time last{seconds(int64_t(UINT32_MAX))};
    const io::file_time before{seconds(-1)};
    const io::file_time after{seconds(int64_t(UINT32_MAX) + 1)};
    const io::file_time half_before = first - std::chrono::nanoseconds(1);   // floored: -1 s
    const sgcl::string f("/f");
    ASSERT_TRUE(fs.set_modified(f, first));
    EXPECT_EQ(fs.stat(f)->modified, first);
    ASSERT_TRUE(fs.set_modified(f, last));
    EXPECT_EQ(fs.stat(f)->modified, last);
    for (io::file_time t : {before, after, half_before}) {
        EXPECT_THROW((void)fs.set_modified(f, t), std::invalid_argument);
        EXPECT_THROW((void)fs.async_set_modified(f, t), std::invalid_argument);
        net::sftp::attributes a;
        a.modified = t;
        EXPECT_THROW((void)fs.set_stat(f, a), std::invalid_argument);
        EXPECT_THROW((void)fs.async_set_stat(f, a), std::invalid_argument);
        net::sftp::attributes b;
        b.accessed = t;
        EXPECT_THROW((void)fs.set_stat(f, b), std::invalid_argument);
        auto file = fs.open(f);
        ASSERT_TRUE(file);
        EXPECT_THROW((void)file->set_stat(a), std::invalid_argument);
        EXPECT_THROW((void)file->async_set_stat(b), std::invalid_argument);
        EXPECT_TRUE(file->close());
    }
    EXPECT_EQ(fs.stat(f)->modified, last);   // nothing sent
    try {
        (void)fs.set_modified(f, after);
    } catch (const std::invalid_argument& e) {
        EXPECT_STREQ(e.what(), "sftp::client::set_modified: a time outside what SFTP version 3 carries (1970-01-01 to 2106-02-07T06:28:15Z)");
    }
    net::sftp::attributes both;
    both.accessed = first;
    both.modified = last;
    EXPECT_TRUE(fs.set_stat(f, both));
    auto file = fs.open(f);
    ASSERT_TRUE(file);
    EXPECT_TRUE(file->set_stat(both));
    EXPECT_TRUE(file->close());
}

namespace {
    // The descriptors of this process open on the directory `dir`
    size_t descriptors_on(const fsys::path& dir) {
        const std::string want = fsys::canonical(dir).string();
        size_t n = 0;
        const int top = ::getdtablesize();
        for (int fd = 0; fd < top; ++fd) {
            struct ::stat st;
            if (::fstat(fd, &st) != 0 || !S_ISDIR(st.st_mode)) {
                continue;
            }
#ifdef __APPLE__
            char path[PATH_MAX];
            if (::fcntl(fd, F_GETPATH, path) == 0 && want == path) {
                ++n;
            }
#else
            char link[64];
            std::snprintf(link, sizeof link, "/proc/self/fd/%d", fd);
            std::error_code ec;
            if (fsys::read_symlink(link, ec).string() == want) {
                ++n;
            }
#endif
        }
        return n;
    }
}

// serve(session, root) closes the tree it opened when the session ends
// (module review D7, RULES 3.13): the root's descriptor goes back as serve
// returns, not at a later collection. Counted on the serving thread right
// after serve returned, before anything could collect the tree; the old
// code left one descriptor a session open there
TEST(SftpLoopback, ServeClosesTheTreeItOpened) {
    auto base = temp_dir("sftp_serve_close");
    const fsys::path root = base / "root";
    fsys::create_directories(root);
    struct Counts {
        std::atomic<int> sessions{0};
        std::atomic<size_t> left{0};
    };
    auto counts = make_tracked<Counts>();
    tracked_ptr<Counts> cp(std::move(counts));
    net::ssh::server srv;
    srv.host_keys = {key("ed25519")};
    srv.no_client_auth = true;
    const sgcl::string r(root.string());
    const fsys::path rp = root;
    srv.handle([r, rp, cp](net::ssh::server_session s) {
        if (s.subsystem() == "sftp") {
            (void)net::sftp::serve(s, r);
            cp->left.fetch_add(descriptors_on(rp));
            cp->sessions.fetch_add(1);
        }
    });
    auto l = *net::tcp::listen("127.0.0.1:0");
    const uint16_t port = l.local_endpoint().port();
    async::go(serve_task(srv, l));
    auto opts = client_options();
    opts.keys = {};
    constexpr int Sessions = 4;
    for (int i = 0; i < Sessions; ++i) {
        auto c = net::sftp::client::connect(sgcl::string("127.0.0.1:" + std::to_string(port)), opts);
        ASSERT_TRUE(c) << text(c.error().message());
        EXPECT_TRUE(c->write_file(sgcl::string("/f" + std::to_string(i)), "x"));
        EXPECT_TRUE(c->close());
        // this session's end waited for before the next starts, so that no
        // other session's tree is open while it counts (a generous net,
        // never the assertion)
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (cp->sessions.load() < i + 1 && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        ASSERT_EQ(cp->sessions.load(), i + 1);
    }
    EXPECT_EQ(cp->left.load(), 0u);
    srv.close();
    fsys::remove_all(base);
}

// The changed write paths under forced partial writes (RULES §7 "Network
// writes"; module review D3, 991): write_file's lent span and the task's
// slice, 4 MiB each, through a relay whose 4 KB buffer is read slowly, so
// that the ssh connection's sealed packets (the buffers grown by a wiping
// growth) are written a part at a time; every byte arrives in order
TEST(SftpLoopback, WriteFileUnderPartialWrites) {
    Served s;
    sgcl_test::SlowRelay relay(s.port);
    auto opts = client_options();
    opts.keys = {};
    auto c = net::sftp::client::connect(sgcl::string("127.0.0.1:" + std::to_string(relay.port())), opts);
    ASSERT_TRUE(c) << text(c.error().message());
    constexpr size_t Size = size_t(4) << 20;
    std::vector<unsigned char> mine(Size);
    for (size_t i = 0; i < Size; ++i) {
        mine[i] = static_cast<unsigned char>(i * 131 + 7 + (i >> 12));
    }
    ASSERT_TRUE(c->write_file(sgcl::string("/lent"), span<const byte>(reinterpret_cast<const byte*>(mine.data()), Size)));
    vector<byte> owned(reinterpret_cast<const byte*>(mine.data()), reinterpret_cast<const byte*>(mine.data()) + Size);
    ASSERT_TRUE(c->async_write_file(sgcl::string("/held"), slice<const byte>(owned)).wait());
    EXPECT_TRUE(c->close());
    EXPECT_GE(relay.relayed(), 2 * Size);
    const std::string want(mine.begin(), mine.end());
    EXPECT_TRUE(s.disk("lent") == want);
    EXPECT_TRUE(s.disk("held") == want);
}
