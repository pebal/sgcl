//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The secret surface of net::sftp under the watch (package 1601; RULES 3.17,
// section 13 point 3; net_secret_watch.h, net_ssh_watch.h): an SFTP client of
// the library against the library's SFTP server inside a server of the
// library's SSH, over the simulated network. Each connect form (an address
// with a password, an address with a key, an SSH client there is, each in
// both forms), each serving form (a directory and a tree in memory, by the
// task handler and the blocking one), every operation of the client and of a
// file in both forms, and the close of each. What passes is the SSH
// transport's: the password and the key of the login, the host's key, and
// what the exchange's probe tells (K, the exponent, every IV, key and MAC
// key); the files' bytes are no secret. Each searched in the blocks freed on
// any thread during the road and its collection, and in the managed pages.
#include <sgcl/io/fs.h>
#include <sgcl/io/virtual_fs.h>
#include <sgcl/net/sftp/client.h>
#include <sgcl/net/sftp/server.h>
#include <sgcl/net/socket.h>
#include <sgcl/net/ssh.h>
#include <tests/crypto/net_ssh_watch.h>

#include <gtest/gtest.h>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <string>
#include <string_view>

using namespace sgcl;
using namespace secret_watch;
using namespace ssh_watch;
namespace sftp = sgcl::net::sftp;

namespace {
    // The login's password: text that shares no piece of twelve bytes with
    // anything else the case writes
    constexpr std::string_view Password = "Vb4#nK8!Tq2-Wz6m_Hs9";

    // The task form of the serving: the user "disk" served a directory, any
    // other the tree in memory; a session that is no SFTP ended
    async::task<> serve_task(ssh::server_session s, string root, io::fs tree) {
        if (s.subsystem().as_string_view() != "sftp") {
            (void)co_await s.async_exit(1);
            co_return;
        }
        if (s.user().as_string_view() == "disk") {
            (void)co_await sftp::async_serve(s, root);
        } else {
            (void)co_await sftp::async_serve(s, tree);
        }
    }

    // A server whose logins are a key of the user's and the password
    void configure(ssh::server& srv, const ssh::private_key& host_key, const ssh::public_key& user_key) {
        srv.host_keys = {host_key};
        srv.check_password = [](const string&, string_view pw) {
            return pw == Password;
        };
        srv.check_public_key = [user_key](const string&, const ssh::public_key& key) {
            return key == user_key;
        };
        srv.penalties = nullopt;
        srv.on_error = [](const string&) {
        };
    }

    // Every operation of the client and of a file, the blocking forms, under
    // `dir` (made here, removed at the end); a local file to upload and the
    // place of the download
    void blocking(const sftp::client& c, const string& dir, const string& local_up, const string& local_down) {
        EXPECT_TRUE((bool)c);
        EXPECT_FALSE(c.is_closed());
        EXPECT_TRUE(c.home_dir().has_value());
        EXPECT_TRUE(c.real_path(string(".")).has_value());
        (void)c.limits();
        (void)c.has_extension("statvfs@openssh.com");
        const string a(std::string(dir.as_string_view()) + "/a");
        const string t(std::string(dir.as_string_view()) + "/t");
        const string e(std::string(dir.as_string_view()) + "/x/y/z");
        const string moved(std::string(dir.as_string_view()) + "/moved");
        const string linked(std::string(dir.as_string_view()) + "/linked");
        const string hard(std::string(dir.as_string_view()) + "/hard");
        const string up(std::string(dir.as_string_view()) + "/up");
        ASSERT_TRUE(c.mkdir(dir).has_value());
        EXPECT_TRUE(c.mkdir_all(e).has_value());
        const unsigned char bytes[] = {1, 2, 3, 4, 5, 6, 7, 8};
        EXPECT_TRUE(c.write_file(a, span<const byte>(reinterpret_cast<const byte*>(bytes), sizeof bytes)).has_value());
        EXPECT_TRUE(c.write_file(t, string_view("a text of the case")).has_value());
        EXPECT_TRUE(c.write_file(t, string("a string of the case")).has_value());
        EXPECT_TRUE(c.write_file(t, expected<string, io::error>(string("an expected text"))).has_value());
        EXPECT_TRUE(c.read_file(a).has_value());
        EXPECT_TRUE(c.read_text(t).has_value());
        EXPECT_TRUE(c.stat(a).has_value());
        EXPECT_TRUE(c.lstat(a).has_value());
        EXPECT_TRUE(c.exists(a).has_value());
        EXPECT_TRUE(c.set_stat(a, sftp::attributes{.mode = io::permissions(0640)}).has_value());
        EXPECT_TRUE(c.chmod(a, io::permissions(0644)).has_value());
        (void)c.set_modified(a, io::file_time(std::chrono::seconds(1700000000)));
        EXPECT_TRUE(c.read_dir(dir).has_value());
        EXPECT_TRUE(c.rename(t, moved).has_value());
        (void)c.symlink(a, linked);   // a tree in memory may have none: an error, no secret either way
        (void)c.read_link(linked);
        (void)c.hard_link(a, hard);
        (void)c.stat_fs(dir);
        auto f = c.create(std::string(dir.as_string_view()) + "/f");
        ASSERT_TRUE(f.has_value());
        EXPECT_TRUE((bool)*f);
        EXPECT_FALSE(f->path().empty());
        EXPECT_TRUE(f->write(span<const byte>(reinterpret_cast<const byte*>(bytes), sizeof bytes)).has_value());
        EXPECT_TRUE(f->write_at(span<const byte>(reinterpret_cast<const byte*>(bytes), 4), 8).has_value());
        (void)f->sync();   // fsync@openssh.com: a tree in memory may refuse it
        EXPECT_TRUE(f->close().has_value());
        EXPECT_TRUE(f->is_closed());
        auto g = c.open(std::string(dir.as_string_view()) + "/f", io::open_flags::read | io::open_flags::write);
        ASSERT_TRUE(g.has_value());
        unsigned char back[16];
        EXPECT_TRUE(g->read(span<byte>(reinterpret_cast<byte*>(back), sizeof back)).has_value());
        EXPECT_TRUE(g->read_at(span<byte>(reinterpret_cast<byte*>(back), 4), 2).has_value());
        EXPECT_TRUE(g->seek(0, io::seek_from::end).has_value());
        EXPECT_TRUE(g->stream_size().has_value());
        EXPECT_TRUE(g->stat().has_value());
        EXPECT_TRUE(g->set_stat(sftp::attributes{.mode = io::permissions(0600)}).has_value());
        EXPECT_TRUE(g->truncate(4).has_value());
        EXPECT_TRUE(g->close().has_value());
        EXPECT_TRUE(c.upload(local_up, up).has_value());
        EXPECT_TRUE(c.download(up, local_down).has_value());
        EXPECT_TRUE(c.remove(up).has_value());
        EXPECT_TRUE(c.rmdir(e).has_value());
        EXPECT_TRUE(c.remove_all(dir).has_value());
        sftp::file none;
        EXPECT_FALSE((bool)none);
    }

    // The same through the task forms
    async::task<bool> tasks(sftp::client c, string dir, string local_up, string local_down) {
        bool ok = true;
        auto check = [&ok](bool b) {
            ok = ok && b;
        };
        const string a(std::string(dir.as_string_view()) + "/a");
        const string t(std::string(dir.as_string_view()) + "/t");
        const string e(std::string(dir.as_string_view()) + "/x/y/z");
        const string moved(std::string(dir.as_string_view()) + "/moved");
        const string linked(std::string(dir.as_string_view()) + "/linked");
        const string hard(std::string(dir.as_string_view()) + "/hard");
        const string up(std::string(dir.as_string_view()) + "/up");
        check((co_await c.async_home_dir()).has_value());
        check((co_await c.async_real_path(string("."))).has_value());
        check((co_await c.async_mkdir(dir)).has_value());
        check((co_await c.async_mkdir_all(e)).has_value());
        vector<byte> bytes(8);
        for (size_t i = 0; i < bytes.size(); ++i) {
            bytes[i] = byte(i + 1);
        }
        check((co_await c.async_write_file(a, slice<const byte>(bytes.as_slice()))).has_value());
        check((co_await c.async_write_file(t, string_view("a text of the case"))).has_value());
        check((co_await c.async_write_file(t, string("a string of the case"))).has_value());
        check((co_await c.async_write_file(t, expected<string, io::error>(string("an expected text")))).has_value());
        check((co_await c.async_read_file(a)).has_value());
        check((co_await c.async_read_text(t)).has_value());
        check((co_await c.async_stat(a)).has_value());
        check((co_await c.async_lstat(a)).has_value());
        check((co_await c.async_exists(a)).has_value());
        check((co_await c.async_set_stat(a, sftp::attributes{.mode = io::permissions(0640)})).has_value());
        check((co_await c.async_chmod(a, io::permissions(0644))).has_value());
        (void)co_await c.async_set_modified(a, io::file_time(std::chrono::seconds(1700000000)));
        check((co_await c.async_read_dir(dir)).has_value());
        check((co_await c.async_rename(t, moved)).has_value());
        (void)co_await c.async_symlink(a, linked);
        (void)co_await c.async_read_link(linked);
        (void)co_await c.async_hard_link(a, hard);
        (void)co_await c.async_stat_fs(dir);
        auto f = co_await c.async_create(string(std::string(dir.as_string_view()) + "/f"));
        if (!f) {
            co_return false;
        }
        check((co_await f->async_write(slice<const byte>(bytes.as_slice()))).has_value());
        check((co_await f->async_write_at(slice<const byte>(bytes.as_slice()).first(4), 8)).has_value());
        (void)co_await f->async_sync();
        check((co_await f->async_close()).has_value());
        auto g = co_await c.async_open(string(std::string(dir.as_string_view()) + "/f"), io::open_flags::read | io::open_flags::write);
        if (!g) {
            co_return false;
        }
        vector<byte> back(16);
        check((co_await g->async_read(back.as_slice())).has_value());
        check((co_await g->async_read_at(back.as_slice().first(4), 2)).has_value());
        check((co_await g->async_stat()).has_value());
        check((co_await g->async_set_stat(sftp::attributes{.mode = io::permissions(0600)})).has_value());
        check((co_await g->async_truncate(4)).has_value());
        check((co_await g->async_close()).has_value());
        check((co_await c.async_upload(local_up, up)).has_value());
        check((co_await c.async_download(up, local_down)).has_value());
        check((co_await c.async_remove(up)).has_value());
        check((co_await c.async_rmdir(e)).has_value());
        check((co_await c.async_remove_all(dir)).has_value());
        co_return ok;
    }
}

// Four SFTP clients, one of each connect form, against both SSH servers'
// serving forms (the task handler's async_serve of a directory and of a tree,
// the blocking handler's serve of both), every operation in both forms; the
// clients and the SSH connections they were made over closed. The login's
// password and key, the host's key, K and every derived key nowhere
TEST(NetSftpSecretsWatch_Tests, ClientsServersAndFilesLeaveNoSecretBehind) {
    Network n;
    ssh::private_key user_key = ssh::private_key::generate();
    ssh::private_key host_key = ssh::private_key::generate();
    const auto root = sgcl_test::temp_root() / "sgcl_sftp_watch_root";
    const auto local = sgcl_test::temp_root() / "sgcl_sftp_watch_local";
    std::filesystem::remove_all(root);
    std::filesystem::remove_all(local);
    std::filesystem::create_directories(root);
    std::filesystem::create_directories(local);
    const string up((local / "up").string());
    const string down((local / "down").string());
    {
        std::FILE* f = std::fopen((local / "up").string().c_str(), "wb");
        ASSERT_NE(f, nullptr);
        std::fputs("a local file of the case, uploaded and downloaded", f);
        std::fclose(f);
    }
    Known k;
    add_key(k, "user key", user_key);
    add_key(k, "host key", host_key);
    k.add("password", Password);
    size_t told = 0;
    size_t clients = 0;
    bool async_ok = false;
    bool async_ok2 = false;
    const Outcome o = run(k, false, [&] {
        KexHeard::start();
        const string r(root.string());
        const io::fs tree = io::memory_fs();
        ssh::server by_task;
        configure(by_task, host_key, user_key.public_key());
        by_task.handle([r, tree](ssh::server_session s) {
            return serve_task(s, r, tree);
        });
        ssh::server by_thread;
        configure(by_thread, host_key, user_key.public_key());
        by_thread.handle([r, tree](ssh::server_session s) {
            if (s.subsystem().as_string_view() != "sftp") {
                (void)s.exit(1);
            } else if (s.user().as_string_view() == "disk") {
                (void)sftp::serve(s, r);
            } else {
                (void)sftp::serve(s, tree);
            }
        });
        Served a(by_task);
        Served b(by_thread);
        // an address and a password; the tree, by the task handler
        auto with_password = options("tree");
        with_password.password = crypto::secret_text(Password);
        auto c1 = sftp::client::connect(a.address(), with_password);
        ASSERT_TRUE(c1.has_value()) << c1.error().message().as_string_view();
        blocking(*c1, string("/one"), up, down);
        EXPECT_TRUE(c1->close().has_value());
        EXPECT_TRUE(c1->is_closed());
        ++clients;
        // an address and a key, the task form; the directory, by the
        // blocking handler
        auto with_key = options("disk");
        with_key.keys = {user_key};
        auto c2 = async::spawn(sftp::client::async_connect(b.address(), with_key)).wait();
        ASSERT_TRUE(c2.has_value()) << c2.error().message().as_string_view();
        async_ok = async::spawn(tasks(*c2, string("/two"), up, down)).wait();
        EXPECT_TRUE(c2->close().has_value());
        ++clients;
        // an SSH client there is: the directory by the task handler, the
        // tree by the blocking one
        auto s3 = ssh::client::connect(a.address(), with_key);
        ASSERT_TRUE(s3.has_value());
        auto c3 = sftp::client::connect(*s3);
        ASSERT_TRUE(c3.has_value()) << c3.error().message().as_string_view();
        blocking(*c3, string("/three"), up, down);
        EXPECT_TRUE(c3->close().has_value());
        (void)s3->close();
        ++clients;
        auto as_tree = options("tree");
        as_tree.keys = {user_key};
        auto s4 = ssh::client::connect(b.address(), as_tree);
        ASSERT_TRUE(s4.has_value());
        auto c4 = async::spawn(sftp::client::async_connect(*s4)).wait();
        ASSERT_TRUE(c4.has_value()) << c4.error().message().as_string_view();
        async_ok2 = async::spawn(tasks(*c4, string("/four"), up, down)).wait();
        EXPECT_TRUE(c4->close().has_value());
        (void)s4->close();
        ++clients;
        sftp::client none;
        EXPECT_FALSE((bool)none);
        a.close();
        b.close();
        user_key.close();
        host_key.close();
        told = KexHeard::stop(k, "key exchanges");
    });
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::remove_all(local, ec);
    EXPECT_EQ(clients, 4u);
    EXPECT_TRUE(async_ok);
    EXPECT_TRUE(async_ok2);
    EXPECT_GE(told, 4u * 4);
    expect_clean("sftp::client, sftp::file and sftp::serve", k, o);
}
