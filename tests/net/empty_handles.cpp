//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The handles of net on an empty handle, the functions that take one, and
// the places of net that keep a reader or a tree the program gives (DESIGN
// 782). A connection, an sftp::file, a multipart_reader and an
// smtp::message made by the default constructor, or a copy of one: operator
// bool is false (and == compares, where the type has it); every other
// operation, the forms of mixin::reader and mixin::writer included, throws
// std::logic_error("sgcl::net::<type>: an operation on an empty handle
// (default-constructed)") at the call, an async form before a task is made.
// On b593a7d4d an own operation ended in SIGSEGV (a null state read), a
// provider's sync form threw the empty io value's logic_error and its async
// form, noexcept, ended in std::terminate. The functions that take a
// connection throw the same logic_error at the call (tls::client, server
// and their async forms, socks5::client, the clients' connect and
// async_connect, jsonrpc::peer::connect, proxy_protocol::header_of); on
// b593a7d4d the noexcept ones that touched it ended in SIGSEGV or
// std::terminate, the async ones made a task. tls::state_of and
// export_keying_material keep the answers their pages give. The keepers
// (event_reader, multipart_reader, request::set_body, sigv4's chunked
// streams, sftp::serve) refuse an empty value with std::invalid_argument at
// the call; on b593a7d4d they took it (sftp::serve answered EBADF).
//
// The handles of net's lower layer that kept "a contract violation (debug
// builds assert)" until DESIGN 1100: listener, udp::socket, ssh's client,
// session, agent, server_session and private_key, mdns::responder,
// dns_sd::browser and simulated_network::host follow the same rule: on an
// empty one operator bool and == (where the type has it) work, and every
// other operation throws the logic_error at the call, an async form before a
// task is made; the functions that take such a handle and go on over it
// (agent::add of a key, the simulated network's links and partitions of a
// host) throw it too, and a host of another network given to them is
// std::invalid_argument. On acd0cebde each test ended its process with
// SIGSEGV (a null state read in an optimized build).
#include <tests/common/temp_dir.h>
#include <tests/expected_access.h>
#include <tests/source_root.h>
#include <tests/types.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/io/file.h>
#include <sgcl/io/path.h>
#include <sgcl/io/stream.h>
#include <sgcl/io/virtual_fs.h>
#include <sgcl/net/amqp/client.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/dns_server/name_server.h>
#include <sgcl/net/grpc/server.h>
#include <sgcl/net/http/server.h>
#include <sgcl/net/http/events.h>
#include <sgcl/net/http/multipart.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/imap/client.h>
#include <sgcl/net/imap/server.h>
#include <sgcl/net/jsonrpc/peer.h>
#include <sgcl/net/ldap/client.h>
#include <sgcl/net/mdns.h>
#include <sgcl/net/mqtt/broker.h>
#include <sgcl/net/mqtt/client.h>
#include <sgcl/net/nats/client.h>
#include <sgcl/net/ntp.h>
#include <sgcl/net/pop3/client.h>
#include <sgcl/net/pop3/server.h>
#include <sgcl/net/proxy_protocol.h>
#include <sgcl/net/sftp/client.h>
#include <sgcl/net/sftp/server.h>
#include <sgcl/net/sigv4.h>
#include <sgcl/net/simulated_network.h>
#include <sgcl/net/smtp/client.h>
#include <sgcl/net/smtp/server.h>
#include <sgcl/net/snmp/agent.h>
#include <sgcl/net/socket.h>
#include <sgcl/net/socks5.h>
#include <sgcl/net/socks5_server.h>
#include <sgcl/net/ssh/agent.h>
#include <sgcl/net/ssh/client.h>
#include <sgcl/net/ssh/keys.h>
#include <sgcl/net/ssh/server.h>
#include <sgcl/net/tls.h>

#include <array>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>

using namespace sgcl;

namespace {
    struct Block {
        tracked_ptr<array<byte, 8>> block = make_tracked<array<byte, 8>>();

        slice<byte> out() const {
            return slice<byte>(block, block->data(), block->size());
        }

        slice<const byte> in() const {
            return slice<const byte>(block, block->data(), block->size());
        }
    };

    template<class E, class F>
    std::string thrown(F&& f) {
        try {
            (void)f();
        } catch (const E& e) {
            return e.what();
        }
        return {};
    }

    std::string empty_message(const char* type) {
        return std::string("sgcl::net::") + type + ": an operation on an empty handle (default-constructed)";
    }

    io::writer some_writer() {
        return io::writer(io::buffer());
    }

    io::reader some_reader() {
        return io::reader(io::buffer());
    }

    // The forms of mixin::reader on an empty handle H
    template<class H>
    void expect_reader_forms(const H& h) {
        Block b;
        EXPECT_THROW((void)h.read_full(b.out()), std::logic_error);
        EXPECT_THROW((void)h.async_read_full(b.out()), std::logic_error);
        EXPECT_THROW((void)h.read_all(), std::logic_error);
        EXPECT_THROW((void)h.async_read_all(), std::logic_error);
        EXPECT_THROW((void)h.read_all_text(), std::logic_error);
        EXPECT_THROW((void)h.async_read_all_text(), std::logic_error);
        EXPECT_THROW((void)h.copy_to(some_writer()), std::logic_error);
        EXPECT_THROW((void)h.async_copy_to(some_writer()), std::logic_error);
    }
}

// The async forms throw at the call: not noexcept; operator bool and ==
// stay noexcept
static_assert(!noexcept(std::declval<const net::connection&>().async_read(std::declval<const slice<byte>&>())));
static_assert(!noexcept(std::declval<const net::connection&>().async_write("x")));
static_assert(!noexcept(std::declval<const net::connection&>().close()));
static_assert(!noexcept(std::declval<const net::connection&>().async_copy_from(std::declval<io::reader>())));
static_assert(!noexcept(std::declval<const net::connection&>().fd()));
static_assert(noexcept(bool(std::declval<const net::connection&>())));
static_assert(noexcept(std::declval<const net::connection&>() == std::declval<const net::connection&>()));
static_assert(noexcept(std::declval<const net::imap::client&>() == std::declval<const net::imap::client&>()));
static_assert(!noexcept(std::declval<const net::sftp::file&>().async_read(std::declval<const slice<byte>&>())));
static_assert(!noexcept(std::declval<const net::sftp::file&>().async_read_all()));
static_assert(!noexcept(std::declval<const net::sftp::file&>().path()));
static_assert(!noexcept(std::declval<const net::sftp::client&>().async_open(std::declval<const sgcl::string&>())));
static_assert(!noexcept(std::declval<const net::sftp::client&>().limits()));
static_assert(!noexcept(std::declval<const net::sftp::client&>().has_extension("x")));
static_assert(!noexcept(std::declval<const net::sftp::client&>().close()));
static_assert(!noexcept(std::declval<const net::sftp::client&>().is_closed()));
static_assert(noexcept(bool(std::declval<const net::sftp::client&>())));
static_assert(!noexcept(std::declval<const net::http::multipart_reader&>().async_next()));
static_assert(!noexcept(std::declval<const net::http::multipart_reader&>().async_read_all()));
static_assert(!noexcept(std::declval<const net::smtp::message&>().read(std::declval<const slice<byte>&>())));
static_assert(!noexcept(std::declval<const net::smtp::message&>().async_read_all()));
static_assert(!noexcept(net::tls::async_server(std::declval<net::connection>(), std::declval<net::tls::config>())));
static_assert(!noexcept(net::proxy_protocol::header_of(std::declval<const net::connection&>())));
static_assert(!noexcept(net::http::event_reader(std::declval<const io::reader&>())));
static_assert(!noexcept(std::declval<const net::listener&>().async_accept()));
static_assert(!noexcept(std::declval<const net::listener&>().close()));
static_assert(!noexcept(std::declval<const net::listener&>().is_closed()));
static_assert(noexcept(bool(std::declval<const net::listener&>())));
static_assert(noexcept(std::declval<const net::listener&>() == std::declval<const net::listener&>()));
static_assert(!noexcept(std::declval<const net::udp::socket&>().async_receive(std::declval<const slice<byte>&>())));
static_assert(!noexcept(std::declval<const net::udp::socket&>().async_send_to(std::declval<const slice<const byte>&>(), net::endpoint())));
static_assert(!noexcept(std::declval<const net::udp::socket&>().close()));
static_assert(!noexcept(std::declval<const net::udp::socket&>().set_deadline(time_point())));
static_assert(!noexcept(std::declval<const net::udp::socket&>().multicast_ttl()));
static_assert(noexcept(bool(std::declval<const net::udp::socket&>())));
static_assert(noexcept(std::declval<const net::udp::socket&>() == std::declval<const net::udp::socket&>()));
static_assert(!noexcept(std::declval<const net::ssh::client&>().async_run(std::declval<const sgcl::string&>())));
static_assert(!noexcept(std::declval<const net::ssh::client&>().close()));
static_assert(!noexcept(std::declval<const net::ssh::client&>().user()));
static_assert(!noexcept(std::declval<const net::ssh::session&>().async_wait()));
static_assert(!noexcept(std::declval<const net::ssh::session&>().close()));
static_assert(!noexcept(std::declval<const net::ssh::agent&>().async_list()));
static_assert(!noexcept(std::declval<const net::ssh::agent&>().close()));
static_assert(!noexcept(std::declval<const net::ssh::server_session&>().user()));
static_assert(!noexcept(std::declval<const net::ssh::server_session&>().async_agent()));
static_assert(!noexcept(std::declval<const net::ssh::private_key&>().public_key()));
static_assert(!noexcept(std::declval<const net::ssh::private_key&>().to_openssh()));
static_assert(noexcept(bool(std::declval<const net::ssh::private_key&>())));
static_assert(!noexcept(std::declval<const net::mdns::responder&>().host_name()));
static_assert(!noexcept(std::declval<const net::mdns::responder&>().async_close()));
static_assert(noexcept(std::declval<const net::mdns::responder&>() == std::declval<const net::mdns::responder&>()));
static_assert(!noexcept(std::declval<const net::dns_sd::browser&>().async_next()));
static_assert(!noexcept(std::declval<const net::dns_sd::browser&>().close()));
static_assert(!noexcept(std::declval<const net::simulated_network::host&>().address()));
static_assert(!noexcept(std::declval<const net::simulated_network::host&>().is_up()));
static_assert(noexcept(std::declval<const net::simulated_network::host&>() == std::declval<const net::simulated_network::host&>()));

TEST(NetEmptyHandles_Tests, AnEmptyConnectionThrowsLogicError) {
    Block b;
    auto [x, y] = net::connection::in_memory();
    net::connection c;
    const net::connection copy = c;
    EXPECT_FALSE(c);
    EXPECT_FALSE(copy);
    EXPECT_TRUE(c == copy);
    EXPECT_FALSE(c == x);
    EXPECT_EQ(thrown<std::logic_error>([&] { return copy.read(b.out()); }), empty_message("connection"));
    EXPECT_EQ(thrown<std::logic_error>([&] { return copy.async_copy_from(some_reader()); }), empty_message("connection"));
    EXPECT_EQ(thrown<std::logic_error>([&] { return x.copy_to(copy); }), empty_message("connection"));   // the other side empty
    io::file none;
    EXPECT_EQ(thrown<std::logic_error>([&] { return copy.read_from(none); }), empty_message("connection"));   // this one first
    for (const net::connection& h : {c, copy}) {
        EXPECT_THROW((void)h.read(b.out()), std::logic_error);
        EXPECT_THROW((void)h.async_read(b.out()), std::logic_error);
        EXPECT_THROW((void)h.read_line(), std::logic_error);
        EXPECT_THROW((void)h.async_read_line(), std::logic_error);
        EXPECT_THROW(h.set_max_line(10), std::logic_error);
        EXPECT_THROW((void)h.max_line(), std::logic_error);
        EXPECT_THROW((void)h.write(b.in()), std::logic_error);
        EXPECT_THROW((void)h.async_write(b.in()), std::logic_error);
        EXPECT_THROW((void)h.write(string("x")), std::logic_error);
        EXPECT_THROW((void)h.async_write(string("x")), std::logic_error);
        EXPECT_THROW((void)h.write("x"), std::logic_error);
        EXPECT_THROW((void)h.async_write("x"), std::logic_error);
        EXPECT_THROW((void)h.read_from(none), std::logic_error);
        EXPECT_THROW((void)h.async_read_from(none), std::logic_error);
        EXPECT_THROW((void)h.copy_to(some_writer()), std::logic_error);
        EXPECT_THROW((void)h.async_copy_to(some_writer()), std::logic_error);
        EXPECT_THROW((void)h.copy_to(y), std::logic_error);
        EXPECT_THROW((void)h.async_copy_to(y), std::logic_error);
        EXPECT_THROW((void)h.copy_from(some_reader()), std::logic_error);
        EXPECT_THROW((void)h.async_copy_from(some_reader()), std::logic_error);
        EXPECT_THROW((void)h.close(), std::logic_error);
        EXPECT_THROW((void)h.async_close(), std::logic_error);
        EXPECT_THROW((void)h.close_write(), std::logic_error);
        EXPECT_THROW((void)h.async_close_write(), std::logic_error);   // at the call, before a task is made
        EXPECT_THROW((void)h.is_closed(), std::logic_error);
        EXPECT_THROW((void)h.fd(), std::logic_error);
        EXPECT_THROW((void)h.send_descriptors(b.in(), slice<const int>()), std::logic_error);
        EXPECT_THROW((void)h.async_send_descriptors(b.in(), slice<const int>()), std::logic_error);
        EXPECT_THROW((void)h.receive_descriptors(b.out()), std::logic_error);
        EXPECT_THROW((void)h.async_receive_descriptors(b.out()), std::logic_error);
        EXPECT_THROW((void)h.local_endpoint(), std::logic_error);
        EXPECT_THROW((void)h.remote_endpoint(), std::logic_error);
        EXPECT_THROW((void)h.path(), std::logic_error);
        EXPECT_THROW(h.set_deadline(time_point()), std::logic_error);
        EXPECT_THROW(h.set_read_deadline(time_point()), std::logic_error);
        EXPECT_THROW(h.set_write_deadline(time_point()), std::logic_error);
        EXPECT_THROW((void)h.read_deadline(), std::logic_error);
        EXPECT_THROW((void)h.write_deadline(), std::logic_error);
        EXPECT_THROW((void)h.set_no_delay(true), std::logic_error);
        EXPECT_THROW((void)h.set_keep_alive(std::chrono::seconds(1)), std::logic_error);
        EXPECT_THROW((void)h.peer_credentials(), std::logic_error);
        expect_reader_forms(h);
    }
    // a connection assigned one later works
    c = x;
    ASSERT_TRUE(c);
    EXPECT_FALSE(c.is_closed());
    (void)x.close();
    (void)y.close();
}

TEST(NetEmptyHandles_Tests, AnEmptySftpFileThrowsLogicError) {
    Block b;
    net::sftp::file f;
    const net::sftp::file copy = f;
    EXPECT_FALSE(f);
    EXPECT_FALSE(copy);
    EXPECT_EQ(thrown<std::logic_error>([&] { return copy.read(b.out()); }), empty_message("sftp::file"));
    EXPECT_EQ(thrown<std::logic_error>([&] { return copy.async_read_all(); }), empty_message("sftp::file"));
    for (const net::sftp::file& h : {f, copy}) {
        EXPECT_THROW((void)h.read(b.out()), std::logic_error);
        EXPECT_THROW((void)h.async_read(b.out()), std::logic_error);
        EXPECT_THROW((void)h.write(b.in()), std::logic_error);
        EXPECT_THROW((void)h.async_write(b.in()), std::logic_error);
        EXPECT_THROW((void)h.write("x"), std::logic_error);
        EXPECT_THROW((void)h.write(byte(1)), std::logic_error);
        EXPECT_THROW((void)h.async_write("x"), std::logic_error);
        EXPECT_THROW((void)h.async_write(byte(1)), std::logic_error);
        EXPECT_THROW((void)h.read_at(b.out(), 0), std::logic_error);
        EXPECT_THROW((void)h.async_read_at(b.out(), 0), std::logic_error);
        EXPECT_THROW((void)h.write_at(b.in(), 0), std::logic_error);
        EXPECT_THROW((void)h.async_write_at(b.in(), 0), std::logic_error);
        EXPECT_THROW((void)h.seek(0), std::logic_error);
        EXPECT_THROW((void)h.tell(), std::logic_error);
        EXPECT_THROW((void)h.stream_size(), std::logic_error);
        EXPECT_THROW((void)h.rewind(), std::logic_error);
        EXPECT_THROW((void)h.stat(), std::logic_error);
        EXPECT_THROW((void)h.async_stat(), std::logic_error);
        EXPECT_THROW((void)h.set_stat(net::sftp::attributes()), std::logic_error);
        EXPECT_THROW((void)h.async_set_stat(net::sftp::attributes()), std::logic_error);
        EXPECT_THROW((void)h.truncate(0), std::logic_error);
        EXPECT_THROW((void)h.async_truncate(0), std::logic_error);
        EXPECT_THROW((void)h.sync(), std::logic_error);
        EXPECT_THROW((void)h.async_sync(), std::logic_error);
        EXPECT_THROW((void)h.close(), std::logic_error);
        EXPECT_THROW((void)h.async_close(), std::logic_error);
        EXPECT_THROW((void)h.is_closed(), std::logic_error);
        EXPECT_THROW((void)h.path(), std::logic_error);
        EXPECT_THROW((void)h.copy_from(some_reader()), std::logic_error);
        EXPECT_THROW((void)h.async_copy_from(some_reader()), std::logic_error);
        expect_reader_forms(h);
    }
}

// An empty sftp::client (default-constructed, a copy of one, one moved
// from) throws logic_error from every operation, the task forms at the
// call (module review D4); the old code read through its null state
TEST(NetEmptyHandles_Tests, AnEmptySftpClientThrowsLogicError) {
    net::sftp::client c;
    const net::sftp::client copy = c;
    net::sftp::client from;
    const net::sftp::client moved = std::move(from);
    EXPECT_FALSE(c);
    EXPECT_FALSE(copy);
    EXPECT_FALSE(moved);
    const sgcl::string p("/x");
    const unsigned char raw[] = {'x'};
    const span<const byte> bytes(reinterpret_cast<const byte*>(raw), 1);
    const sgcl::string text("x");
    const slice<const byte> owned(text);
    EXPECT_EQ(thrown<std::logic_error>([&] { return copy.stat(p); }), empty_message("sftp::client"));
    EXPECT_EQ(thrown<std::logic_error>([&] { return copy.async_open(p); }), empty_message("sftp::client"));
    EXPECT_EQ(thrown<std::logic_error>([&] { return copy.limits(); }), empty_message("sftp::client"));
    for (const net::sftp::client& h : {c, copy, moved, from}) {
        EXPECT_THROW((void)h.open(p), std::logic_error);
        EXPECT_THROW((void)h.async_open(p), std::logic_error);
        EXPECT_THROW((void)h.create(p), std::logic_error);
        EXPECT_THROW((void)h.async_create(p), std::logic_error);
        EXPECT_THROW((void)h.stat(p), std::logic_error);
        EXPECT_THROW((void)h.async_stat(p), std::logic_error);
        EXPECT_THROW((void)h.lstat(p), std::logic_error);
        EXPECT_THROW((void)h.async_lstat(p), std::logic_error);
        EXPECT_THROW((void)h.exists(p), std::logic_error);
        EXPECT_THROW((void)h.async_exists(p), std::logic_error);
        EXPECT_THROW((void)h.set_stat(p, net::sftp::attributes()), std::logic_error);
        EXPECT_THROW((void)h.async_set_stat(p, net::sftp::attributes()), std::logic_error);
        EXPECT_THROW((void)h.chmod(p, io::permissions(0644)), std::logic_error);
        EXPECT_THROW((void)h.async_chmod(p, io::permissions(0644)), std::logic_error);
        EXPECT_THROW((void)h.set_modified(p, io::file_time()), std::logic_error);
        EXPECT_THROW((void)h.async_set_modified(p, io::file_time()), std::logic_error);
        EXPECT_THROW((void)h.read_dir(p), std::logic_error);
        EXPECT_THROW((void)h.async_read_dir(p), std::logic_error);
        EXPECT_THROW((void)h.mkdir(p), std::logic_error);
        EXPECT_THROW((void)h.async_mkdir(p), std::logic_error);
        EXPECT_THROW((void)h.mkdir_all(p), std::logic_error);
        EXPECT_THROW((void)h.async_mkdir_all(p), std::logic_error);
        EXPECT_THROW((void)h.rmdir(p), std::logic_error);
        EXPECT_THROW((void)h.async_rmdir(p), std::logic_error);
        EXPECT_THROW((void)h.remove(p), std::logic_error);
        EXPECT_THROW((void)h.async_remove(p), std::logic_error);
        EXPECT_THROW((void)h.remove_all(p), std::logic_error);
        EXPECT_THROW((void)h.async_remove_all(p), std::logic_error);
        EXPECT_THROW((void)h.rename(p, p), std::logic_error);
        EXPECT_THROW((void)h.async_rename(p, p), std::logic_error);
        EXPECT_THROW((void)h.symlink(p, p), std::logic_error);
        EXPECT_THROW((void)h.async_symlink(p, p), std::logic_error);
        EXPECT_THROW((void)h.hard_link(p, p), std::logic_error);
        EXPECT_THROW((void)h.async_hard_link(p, p), std::logic_error);
        EXPECT_THROW((void)h.read_link(p), std::logic_error);
        EXPECT_THROW((void)h.async_read_link(p), std::logic_error);
        EXPECT_THROW((void)h.real_path(p), std::logic_error);
        EXPECT_THROW((void)h.async_real_path(p), std::logic_error);
        EXPECT_THROW((void)h.home_dir(), std::logic_error);
        EXPECT_THROW((void)h.async_home_dir(), std::logic_error);
        EXPECT_THROW((void)h.stat_fs(p), std::logic_error);
        EXPECT_THROW((void)h.async_stat_fs(p), std::logic_error);
        EXPECT_THROW((void)h.read_file(p), std::logic_error);
        EXPECT_THROW((void)h.async_read_file(p), std::logic_error);
        EXPECT_THROW((void)h.read_text(p), std::logic_error);
        EXPECT_THROW((void)h.async_read_text(p), std::logic_error);
        EXPECT_THROW((void)h.write_file(p, bytes), std::logic_error);
        EXPECT_THROW((void)h.write_file(p, text), std::logic_error);
        EXPECT_THROW((void)h.write_file(p, std::string_view("x")), std::logic_error);
        EXPECT_THROW((void)h.async_write_file(p, owned), std::logic_error);
        EXPECT_THROW((void)h.async_write_file(p, text), std::logic_error);
        EXPECT_THROW((void)h.async_write_file(p, std::string_view("x")), std::logic_error);
        EXPECT_THROW((void)h.upload(p, p), std::logic_error);
        EXPECT_THROW((void)h.async_upload(p, p), std::logic_error);
        EXPECT_THROW((void)h.download(p, p), std::logic_error);
        EXPECT_THROW((void)h.async_download(p, p), std::logic_error);
        EXPECT_THROW((void)h.limits(), std::logic_error);
        EXPECT_THROW((void)h.has_extension("statvfs@openssh.com"), std::logic_error);
        EXPECT_THROW((void)h.close(), std::logic_error);
        EXPECT_THROW((void)h.is_closed(), std::logic_error);
    }
}

TEST(NetEmptyHandles_Tests, AnEmptyMultipartReaderThrowsLogicError) {
    Block b;
    net::http::multipart_reader m;
    const net::http::multipart_reader copy = m;
    EXPECT_FALSE(m);
    EXPECT_FALSE(copy);
    EXPECT_EQ(thrown<std::logic_error>([&] { return copy.next(); }), empty_message("http::multipart_reader"));
    EXPECT_EQ(thrown<std::logic_error>([&] { return copy.async_read_all(); }), empty_message("http::multipart_reader"));
    for (const net::http::multipart_reader& h : {m, copy}) {
        EXPECT_THROW((void)h.next(), std::logic_error);
        EXPECT_THROW((void)h.async_next(), std::logic_error);
        EXPECT_THROW((void)h.read(b.out()), std::logic_error);
        EXPECT_THROW((void)h.async_read(b.out()), std::logic_error);
        expect_reader_forms(h);
    }
}

TEST(NetEmptyHandles_Tests, AnEmptySmtpMessageThrowsLogicError) {
    Block b;
    net::smtp::message m;
    const net::smtp::message copy = m;
    EXPECT_FALSE(m);
    EXPECT_FALSE(copy);
    EXPECT_EQ(thrown<std::logic_error>([&] { return copy.size(); }), empty_message("smtp::message"));
    EXPECT_EQ(thrown<std::logic_error>([&] { return copy.async_read_all(); }), empty_message("smtp::message"));
    for (const net::smtp::message& h : {m, copy}) {
        EXPECT_THROW((void)h.envelope(), std::logic_error);
        EXPECT_THROW((void)h.read(b.out()), std::logic_error);
        EXPECT_THROW((void)h.async_read(b.out()), std::logic_error);
        EXPECT_THROW((void)h.size(), std::logic_error);
        EXPECT_THROW((void)h.bytes(), std::logic_error);
        EXPECT_THROW((void)h.sender_verdict(), std::logic_error);
        EXPECT_THROW((void)h.email(), std::logic_error);
        EXPECT_THROW((void)h.email(encoding::email::limits()), std::logic_error);
        expect_reader_forms(h);
    }
}

// The functions that take a connection: an empty one throws its
// logic_error at the call, the async forms before a task is made
TEST(NetEmptyHandles_Tests, TheFunctionsOfAConnectionThrowAtTheCall) {
    const net::connection c;
    const std::string m = empty_message("connection");
    EXPECT_EQ(thrown<std::logic_error>([&] { return net::tls::client(c, net::tls::config()); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return net::tls::async_client(c, net::tls::config()); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return net::tls::server(c, net::tls::config()); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return net::tls::async_server(c, net::tls::config()); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return net::socks5::client(c, string("example.com:80")); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return net::socks5::async_client(c, string("example.com:80")); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return net::socks5::client(c, string("example.com:80"), net::socks5::options()); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return net::socks5::async_client(c, string("example.com:80"), net::socks5::options()); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return net::imap::client::connect(c, {}); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return net::imap::client::async_connect(c, {}); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return net::ldap::client::connect(c, {}); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return net::ldap::client::async_connect(c, {}); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return net::nats::client::connect(c, {}); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return net::nats::client::async_connect(c, {}); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return net::ssh::client::connect(c, {}); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return net::ssh::client::async_connect(c, {}); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return net::amqp::client::connect(c, string("amqp://x"), {}); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return net::amqp::client::async_connect(c, string("amqp://x"), {}); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return net::pop3::client::connect(c, {}); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return net::pop3::client::async_connect(c, {}); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return net::mqtt::client::connect(c, {}); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return net::mqtt::client::async_connect(c, {}); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return net::jsonrpc::peer::connect(c); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return net::jsonrpc::peer::connect(c, net::jsonrpc::peer::options()); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return net::proxy_protocol::header_of(c); }), m);
    // the answers the pages give: nullopt, EINVAL
    EXPECT_FALSE(net::tls::state_of(c).has_value());
    auto k = net::tls::export_keying_material(c, string("label"), slice<const byte>(), 32);
    ASSERT_FALSE(k);
    EXPECT_EQ(k.error().code(), std::make_error_code(std::errc::invalid_argument));
}

// What keeps a reader or a tree the program gives refuses an empty one at
// the call
TEST(NetEmptyHandles_Tests, AnEmptyValueIsRefusedWhereItIsKept) {
    const io::reader r;
    EXPECT_EQ(thrown<std::invalid_argument>([&] { return net::http::event_reader(r); }), "sgcl::net::http::event_reader: an empty reader");
    EXPECT_EQ(thrown<std::invalid_argument>([&] { return net::http::multipart_reader(r, string("b")); }), "sgcl::net::http::multipart_reader: an empty reader");
    EXPECT_EQ(thrown<std::invalid_argument>([&] { return net::http::multipart_reader(r, string("b"), net::http::multipart_reader::limits()); }),
              "sgcl::net::http::multipart_reader: an empty reader");
    net::http::request q(string("POST"), string("http://example.com/"));
    EXPECT_EQ(thrown<std::invalid_argument>([&] { return &q.set_body(r); }), "sgcl::net::http::request::set_body: an empty reader");
    const crypto::secret_text key("k");
    EXPECT_EQ(thrown<std::invalid_argument>([&] { return net::sigv4::chunked_reader(r, net::sigv4::verified(), key); }), "sgcl::net::sigv4::chunked_reader: an empty reader");
    EXPECT_EQ(thrown<std::invalid_argument>([&] { return net::sigv4::chunked_writer(r, string(), net::sigv4::credentials(), net::sigv4::options()); }),
              "sgcl::net::sigv4::chunked_writer: an empty reader");
    const net::ssh::server_session s;
    EXPECT_EQ(thrown<std::invalid_argument>([&] { return net::sftp::serve(s, io::fs()); }), "sgcl::net::sftp::serve: an empty fs");
    EXPECT_EQ(thrown<std::invalid_argument>([&] { return net::sftp::async_serve(s, io::fs()); }), "sgcl::net::sftp::serve: an empty fs");
}

// The mail clients (DESIGN 1006 D3, as 782 for the handles above): a
// default-constructed client, a copy of it and one moved from (a move copies
// the word: the same empty client) throw the logic_error of an empty handle
// from every operation but operator bool and ==, an async form before a task
// is made. On ff915754e each read its null state: SIGSEGV
static_assert(!noexcept(std::declval<const net::smtp::client&>().has("SIZE")));
static_assert(!noexcept(std::declval<const net::smtp::client&>().async_noop()));
static_assert(!noexcept(std::declval<const net::smtp::client&>().close()));
static_assert(!noexcept(std::declval<const net::pop3::client&>().has("TOP")));
static_assert(!noexcept(std::declval<const net::pop3::client&>().async_status()));
static_assert(!noexcept(std::declval<const net::pop3::client&>().close()));
static_assert(!noexcept(std::declval<const net::imap::client&>().is_tls()));
static_assert(!noexcept(std::declval<const net::imap::client&>().async_noop()));
static_assert(!noexcept(std::declval<const net::imap::client&>().close()));
static_assert(noexcept(bool(std::declval<const net::smtp::client&>())));
static_assert(noexcept(bool(std::declval<const net::pop3::client&>())));
static_assert(noexcept(bool(std::declval<const net::imap::client&>())));

TEST(NetEmptyHandles_Tests, AnEmptySmtpClientThrowsLogicError) {
    net::smtp::client c;
    const net::smtp::client copy = c;
    net::smtp::client moved = c;
    const net::smtp::client after = std::move(moved);
    EXPECT_FALSE(c);
    EXPECT_TRUE(c == copy);
    const std::string m = empty_message("smtp::client");
    EXPECT_EQ(thrown<std::logic_error>([&] { return c.has("SIZE"); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return c.async_noop(); }), m);
    const encoding::email mail;
    const net::smtp::envelope e;
    for (const net::smtp::client& h : {c, copy, moved, after}) {
        EXPECT_FALSE(h);
        EXPECT_THROW((void)h.send(mail), std::logic_error);
        EXPECT_THROW((void)h.async_send(mail), std::logic_error);
        EXPECT_THROW((void)h.send(mail, e), std::logic_error);
        EXPECT_THROW((void)h.async_send(mail, e), std::logic_error);
        EXPECT_THROW((void)h.send(e, string("data")), std::logic_error);
        EXPECT_THROW((void)h.async_send(e, string("data")), std::logic_error);
        EXPECT_THROW((void)h.verify("a@example.com"), std::logic_error);
        EXPECT_THROW((void)h.async_verify("a@example.com"), std::logic_error);
        EXPECT_THROW((void)h.reset(), std::logic_error);
        EXPECT_THROW((void)h.async_reset(), std::logic_error);
        EXPECT_THROW((void)h.noop(), std::logic_error);
        EXPECT_THROW((void)h.async_noop(), std::logic_error);
        EXPECT_THROW((void)h.quit(), std::logic_error);
        EXPECT_THROW((void)h.async_quit(), std::logic_error);
        EXPECT_THROW((void)h.close(), std::logic_error);
        EXPECT_THROW((void)h.greeting(), std::logic_error);
        EXPECT_THROW((void)h.capabilities(), std::logic_error);
        EXPECT_THROW((void)h.has("SIZE"), std::logic_error);
        EXPECT_THROW((void)h.extension("SIZE"), std::logic_error);
        EXPECT_THROW((void)h.max_size(), std::logic_error);
        EXPECT_THROW((void)h.is_tls(), std::logic_error);
    }
}

TEST(NetEmptyHandles_Tests, AnEmptyPop3ClientThrowsLogicError) {
    net::pop3::client c;
    const net::pop3::client copy = c;
    net::pop3::client moved = c;
    const net::pop3::client after = std::move(moved);
    EXPECT_FALSE(c);
    EXPECT_TRUE(c == copy);
    const std::string m = empty_message("pop3::client");
    EXPECT_EQ(thrown<std::logic_error>([&] { return c.has("TOP"); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return c.async_list(); }), m);
    for (const net::pop3::client& h : {c, copy, moved, after}) {
        EXPECT_FALSE(h);
        EXPECT_THROW((void)h.greeting(), std::logic_error);
        EXPECT_THROW((void)h.capabilities(), std::logic_error);
        EXPECT_THROW((void)h.has("TOP"), std::logic_error);
        EXPECT_THROW((void)h.is_tls(), std::logic_error);
        EXPECT_THROW((void)h.status(), std::logic_error);
        EXPECT_THROW((void)h.async_status(), std::logic_error);
        EXPECT_THROW((void)h.list(), std::logic_error);
        EXPECT_THROW((void)h.async_list(), std::logic_error);
        EXPECT_THROW((void)h.list(1), std::logic_error);
        EXPECT_THROW((void)h.async_list(1), std::logic_error);
        EXPECT_THROW((void)h.retrieve(1), std::logic_error);
        EXPECT_THROW((void)h.async_retrieve(1), std::logic_error);
        EXPECT_THROW((void)h.retrieve(vector<uint32_t>{1, 2}), std::logic_error);
        EXPECT_THROW((void)h.async_retrieve(vector<uint32_t>{1, 2}), std::logic_error);
        EXPECT_THROW((void)h.top(1, 5), std::logic_error);
        EXPECT_THROW((void)h.async_top(1, 5), std::logic_error);
        EXPECT_THROW((void)h.remove(1), std::logic_error);
        EXPECT_THROW((void)h.async_remove(1), std::logic_error);
        EXPECT_THROW((void)h.reset(), std::logic_error);
        EXPECT_THROW((void)h.async_reset(), std::logic_error);
        EXPECT_THROW((void)h.noop(), std::logic_error);
        EXPECT_THROW((void)h.async_noop(), std::logic_error);
        EXPECT_THROW((void)h.quit(), std::logic_error);
        EXPECT_THROW((void)h.async_quit(), std::logic_error);
        EXPECT_THROW((void)h.close(), std::logic_error);
    }
}

TEST(NetEmptyHandles_Tests, AnEmptyImapClientThrowsLogicError) {
    namespace imap = net::imap;
    imap::client c;
    const imap::client copy = c;
    imap::client moved = c;
    const imap::client after = std::move(moved);
    EXPECT_FALSE(c);
    EXPECT_TRUE(c == copy);   // == by state identity (DESIGN 1006 item 2): two empty clients are equal, without a throw
    EXPECT_TRUE(after == c);
    const std::string m = empty_message("imap::client");
    EXPECT_EQ(thrown<std::logic_error>([&] { return c.is_tls(); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return c.async_noop(); }), m);
    const string box("INBOX");
    const imap::sequence_set uids;
    const vector<string> flags = {string("\\Seen")};
    for (const imap::client& h : {c, copy, moved, after}) {
        EXPECT_FALSE(h);
        EXPECT_THROW((void)h.capabilities(), std::logic_error);
        EXPECT_THROW((void)h.has("IDLE"), std::logic_error);
        EXPECT_THROW((void)h.server_id(), std::logic_error);
        EXPECT_THROW((void)h.is_tls(), std::logic_error);
        EXPECT_THROW((void)h.is_compressed(), std::logic_error);
        EXPECT_THROW((void)h.noop(), std::logic_error);
        EXPECT_THROW((void)h.async_noop(), std::logic_error);
        EXPECT_THROW((void)h.logout(), std::logic_error);
        EXPECT_THROW((void)h.async_logout(), std::logic_error);
        EXPECT_THROW((void)h.close(), std::logic_error);
        EXPECT_THROW((void)h.is_closed(), std::logic_error);
        EXPECT_THROW((void)h.enable({string("IMAP4rev2")}), std::logic_error);
        EXPECT_THROW((void)h.async_enable({string("IMAP4rev2")}), std::logic_error);
        EXPECT_THROW((void)h.list(), std::logic_error);
        EXPECT_THROW((void)h.list(box, imap::list_options()), std::logic_error);
        EXPECT_THROW((void)h.async_list(), std::logic_error);
        EXPECT_THROW((void)h.async_list(box, imap::list_options()), std::logic_error);
        EXPECT_THROW((void)h.status(box), std::logic_error);
        EXPECT_THROW((void)h.async_status(box), std::logic_error);
        EXPECT_THROW((void)h.create(box), std::logic_error);
        EXPECT_THROW((void)h.async_create(box), std::logic_error);
        EXPECT_THROW((void)h.remove(box), std::logic_error);
        EXPECT_THROW((void)h.async_remove(box), std::logic_error);
        EXPECT_THROW((void)h.rename(box, string("Old")), std::logic_error);
        EXPECT_THROW((void)h.async_rename(box, string("Old")), std::logic_error);
        EXPECT_THROW((void)h.subscribe(box), std::logic_error);
        EXPECT_THROW((void)h.async_subscribe(box), std::logic_error);
        EXPECT_THROW((void)h.unsubscribe(box), std::logic_error);
        EXPECT_THROW((void)h.async_unsubscribe(box), std::logic_error);
        EXPECT_THROW((void)h.select(box), std::logic_error);
        EXPECT_THROW((void)h.select(box, imap::select_options()), std::logic_error);
        EXPECT_THROW((void)h.async_select(box), std::logic_error);
        EXPECT_THROW((void)h.async_select(box, imap::select_options()), std::logic_error);
        EXPECT_THROW((void)h.examine(box), std::logic_error);
        EXPECT_THROW((void)h.async_examine(box), std::logic_error);
        EXPECT_THROW((void)h.unselect(), std::logic_error);
        EXPECT_THROW((void)h.async_unselect(), std::logic_error);
        EXPECT_THROW((void)h.close_mailbox(), std::logic_error);
        EXPECT_THROW((void)h.async_close_mailbox(), std::logic_error);
        EXPECT_THROW((void)h.mailbox(), std::logic_error);
        EXPECT_THROW((void)h.fetch(uids), std::logic_error);
        EXPECT_THROW((void)h.fetch(uids, imap::fetch_options()), std::logic_error);
        EXPECT_THROW((void)h.async_fetch(uids), std::logic_error);
        EXPECT_THROW((void)h.async_fetch(uids, imap::fetch_options()), std::logic_error);
        EXPECT_THROW((void)h.fetch_message(1), std::logic_error);
        EXPECT_THROW((void)h.async_fetch_message(1), std::logic_error);
        EXPECT_THROW((void)h.search(), std::logic_error);
        EXPECT_THROW((void)h.search(string("ALL")), std::logic_error);
        EXPECT_THROW((void)h.async_search(), std::logic_error);
        EXPECT_THROW((void)h.async_search(string("ALL")), std::logic_error);
        EXPECT_THROW((void)h.count(), std::logic_error);
        EXPECT_THROW((void)h.async_count(), std::logic_error);
        EXPECT_THROW((void)h.sort(vector<imap::order>()), std::logic_error);
        EXPECT_THROW((void)h.async_sort(vector<imap::order>()), std::logic_error);
        EXPECT_THROW((void)h.threads(), std::logic_error);
        EXPECT_THROW((void)h.async_threads(), std::logic_error);
        EXPECT_THROW((void)h.store(uids, imap::store_mode::add, flags), std::logic_error);
        EXPECT_THROW((void)h.async_store(uids, imap::store_mode::add, flags), std::logic_error);
        EXPECT_THROW((void)h.add_flags(uids, flags), std::logic_error);
        EXPECT_THROW((void)h.async_add_flags(uids, flags), std::logic_error);
        EXPECT_THROW((void)h.remove_flags(uids, flags), std::logic_error);
        EXPECT_THROW((void)h.async_remove_flags(uids, flags), std::logic_error);
        EXPECT_THROW((void)h.set_flags(uids, flags), std::logic_error);
        EXPECT_THROW((void)h.async_set_flags(uids, flags), std::logic_error);
        EXPECT_THROW((void)h.copy(uids, box), std::logic_error);
        EXPECT_THROW((void)h.async_copy(uids, box), std::logic_error);
        EXPECT_THROW((void)h.move(uids, box), std::logic_error);
        EXPECT_THROW((void)h.async_move(uids, box), std::logic_error);
        EXPECT_THROW((void)h.expunge(), std::logic_error);
        EXPECT_THROW((void)h.expunge(uids), std::logic_error);
        EXPECT_THROW((void)h.async_expunge(), std::logic_error);
        EXPECT_THROW((void)h.async_expunge(uids), std::logic_error);
        EXPECT_THROW((void)h.append(box, string("Subject: x\r\n\r\nbody\r\n")), std::logic_error);
        EXPECT_THROW((void)h.async_append(box, string("Subject: x\r\n\r\nbody\r\n")), std::logic_error);
        EXPECT_THROW((void)h.idle(std::chrono::milliseconds(1)), std::logic_error);
        EXPECT_THROW((void)h.idle(async::stop_token(), std::chrono::milliseconds(1)), std::logic_error);
        EXPECT_THROW((void)h.async_idle(std::chrono::milliseconds(1)), std::logic_error);
        EXPECT_THROW((void)h.async_idle(async::stop_token(), std::chrono::milliseconds(1)), std::logic_error);
        EXPECT_THROW((void)h.namespaces(), std::logic_error);
        EXPECT_THROW((void)h.async_namespaces(), std::logic_error);
        EXPECT_THROW((void)h.quota(), std::logic_error);
        EXPECT_THROW((void)h.async_quota(), std::logic_error);
        EXPECT_THROW((void)h.command(string("NOOP")), std::logic_error);
        EXPECT_THROW((void)h.async_command(string("NOOP")), std::logic_error);
        EXPECT_THROW((void)h.fetch_unseen(), std::logic_error);
        EXPECT_THROW((void)h.async_fetch_unseen(), std::logic_error);
    }
}

// DESIGN 1100: net::listener, as net::connection beside it in one header
TEST(NetEmptyHandles_Tests, AnEmptyListenerThrowsLogicError) {
    auto live = net::tcp::listen("127.0.0.1:0");
    ASSERT_TRUE(live);
    net::listener l;
    const net::listener copy = l;
    net::listener moved = l;
    const net::listener after = std::move(moved);
    EXPECT_FALSE(l);
    EXPECT_TRUE(l == copy);
    EXPECT_FALSE(l == *live);
    const std::string m = empty_message("listener");
    EXPECT_EQ(thrown<std::logic_error>([&] { return l.accept(); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return l.async_accept(); }), m);   // at the call, no task made
    for (const net::listener& h : {l, copy, moved, after}) {
        EXPECT_FALSE(h);
        EXPECT_THROW((void)h.accept(), std::logic_error);
        EXPECT_THROW((void)h.async_accept(), std::logic_error);
        EXPECT_THROW((void)h.close(), std::logic_error);
        EXPECT_THROW((void)h.is_closed(), std::logic_error);
        EXPECT_THROW((void)h.local_endpoint(), std::logic_error);
        EXPECT_THROW((void)h.path(), std::logic_error);
    }
    // a listener assigned one later works
    l = *live;
    ASSERT_TRUE(l);
    EXPECT_FALSE(l.is_closed());
    EXPECT_TRUE(live->close());
}

// DESIGN 1100: udp::socket, its provider's set_deadline included
TEST(NetEmptyHandles_Tests, AnEmptyUdpSocketThrowsLogicError) {
    Block b;
    auto live = net::udp::bind("127.0.0.1:0");
    ASSERT_TRUE(live);
    net::udp::socket s;
    const net::udp::socket copy = s;
    net::udp::socket moved = s;
    const net::udp::socket after = std::move(moved);
    EXPECT_FALSE(s);
    EXPECT_TRUE(s == copy);
    EXPECT_FALSE(s == *live);
    const std::string m = empty_message("udp::socket");
    EXPECT_EQ(thrown<std::logic_error>([&] { return s.send(b.in()); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return s.async_receive_from(b.out()); }), m);
    const net::endpoint to = live->local_endpoint();
    const net::ip_address group = value_of(net::ip_address::parse("239.255.77.1"));
    const net::ip_address source = value_of(net::ip_address::parse("127.0.0.1"));
    for (const net::udp::socket& h : {s, copy, moved, after}) {
        EXPECT_FALSE(h);
        EXPECT_THROW((void)h.receive_from(b.out()), std::logic_error);
        EXPECT_THROW((void)h.async_receive_from(b.out()), std::logic_error);
        EXPECT_THROW((void)h.send_to(b.in(), to), std::logic_error);
        EXPECT_THROW((void)h.async_send_to(b.in(), to), std::logic_error);
        EXPECT_THROW((void)h.receive(b.out()), std::logic_error);
        EXPECT_THROW((void)h.async_receive(b.out()), std::logic_error);
        EXPECT_THROW((void)h.send(b.in()), std::logic_error);
        EXPECT_THROW((void)h.async_send(b.in()), std::logic_error);
        EXPECT_THROW((void)h.close(), std::logic_error);
        EXPECT_THROW((void)h.is_closed(), std::logic_error);
        EXPECT_THROW((void)h.local_endpoint(), std::logic_error);
        EXPECT_THROW((void)h.remote_endpoint(), std::logic_error);
        EXPECT_THROW(h.set_deadline(time_point()), std::logic_error);
        EXPECT_THROW(h.set_read_deadline(time_point()), std::logic_error);
        EXPECT_THROW(h.set_write_deadline(time_point()), std::logic_error);
        EXPECT_THROW((void)h.read_deadline(), std::logic_error);
        EXPECT_THROW((void)h.write_deadline(), std::logic_error);
        EXPECT_THROW((void)h.join_group(group), std::logic_error);
        EXPECT_THROW((void)h.leave_group(group), std::logic_error);
        EXPECT_THROW((void)h.join_source_group(group, source), std::logic_error);
        EXPECT_THROW((void)h.leave_source_group(group, source), std::logic_error);
        EXPECT_THROW((void)h.set_multicast_interface(net::network_interface()), std::logic_error);
        EXPECT_THROW((void)h.set_multicast_ttl(1), std::logic_error);
        EXPECT_THROW((void)h.set_multicast_ttl(-1), std::logic_error);   // the empty handle before the argument
        EXPECT_THROW((void)h.multicast_ttl(), std::logic_error);
        EXPECT_THROW((void)h.set_multicast_loopback(true), std::logic_error);
        EXPECT_THROW((void)h.multicast_loopback(), std::logic_error);
    }
    s = *live;
    ASSERT_TRUE(s);
    EXPECT_FALSE(s.is_closed());
    EXPECT_TRUE(live->close());
}

// DESIGN 1100: ssh's client and session
TEST(NetEmptyHandles_Tests, AnEmptySshClientAndSessionThrowLogicError) {
    Block b;
    net::ssh::client c;
    const net::ssh::client ccopy = c;
    net::ssh::client cmoved = c;
    const net::ssh::client cafter = std::move(cmoved);
    EXPECT_FALSE(c);
    EXPECT_EQ(thrown<std::logic_error>([&] { return c.run("true"); }), empty_message("ssh::client"));
    EXPECT_EQ(thrown<std::logic_error>([&] { return c.async_open_session(); }), empty_message("ssh::client"));
    for (const net::ssh::client& h : {c, ccopy, cmoved, cafter}) {
        EXPECT_FALSE(h);
        EXPECT_THROW((void)h.run("true"), std::logic_error);
        EXPECT_THROW((void)h.async_run("true"), std::logic_error);
        EXPECT_THROW((void)h.open_session(), std::logic_error);
        EXPECT_THROW((void)h.async_open_session(), std::logic_error);
        EXPECT_THROW((void)h.dial("127.0.0.1:1"), std::logic_error);
        EXPECT_THROW((void)h.async_dial("127.0.0.1:1"), std::logic_error);
        EXPECT_THROW((void)h.listen("127.0.0.1:0"), std::logic_error);
        EXPECT_THROW((void)h.async_listen("127.0.0.1:0"), std::logic_error);
        EXPECT_THROW((void)h.serve_socks5("127.0.0.1:0"), std::logic_error);
        EXPECT_THROW((void)h.async_serve_socks5(string("127.0.0.1:0")), std::logic_error);
        EXPECT_THROW((void)h.serve_socks5(net::listener()), std::logic_error);
        EXPECT_THROW((void)h.async_serve_socks5(net::listener()), std::logic_error);
        EXPECT_THROW((void)h.keepalive(), std::logic_error);
        EXPECT_THROW((void)h.async_keepalive(), std::logic_error);
        EXPECT_THROW((void)h.wait(), std::logic_error);
        EXPECT_THROW((void)h.async_wait(), std::logic_error);
        EXPECT_THROW((void)h.close(), std::logic_error);
        EXPECT_THROW((void)h.is_closed(), std::logic_error);
        EXPECT_THROW((void)h.host_key(), std::logic_error);
        EXPECT_THROW((void)h.server_version(), std::logic_error);
        EXPECT_THROW((void)h.user(), std::logic_error);
    }
    net::ssh::session s;
    const net::ssh::session scopy = s;
    net::ssh::session smoved = s;
    const net::ssh::session safter = std::move(smoved);
    EXPECT_FALSE(s);
    EXPECT_EQ(thrown<std::logic_error>([&] { return s.exec("true"); }), empty_message("ssh::session"));
    EXPECT_EQ(thrown<std::logic_error>([&] { return s.async_wait(); }), empty_message("ssh::session"));
    for (const net::ssh::session& h : {s, scopy, smoved, safter}) {
        EXPECT_FALSE(h);
        EXPECT_THROW((void)h.set_env("A", "b"), std::logic_error);
        EXPECT_THROW((void)h.async_set_env("A", "b"), std::logic_error);
        EXPECT_THROW((void)h.request_pty(), std::logic_error);
        EXPECT_THROW((void)h.async_request_pty(), std::logic_error);
        EXPECT_THROW((void)h.exec("true"), std::logic_error);
        EXPECT_THROW((void)h.async_exec("true"), std::logic_error);
        EXPECT_THROW((void)h.shell(), std::logic_error);
        EXPECT_THROW((void)h.async_shell(), std::logic_error);
        EXPECT_THROW((void)h.subsystem("sftp"), std::logic_error);
        EXPECT_THROW((void)h.async_subsystem("sftp"), std::logic_error);
        EXPECT_THROW((void)h.window_change(80, 24), std::logic_error);
        EXPECT_THROW((void)h.async_window_change(80, 24), std::logic_error);
        EXPECT_THROW((void)h.signal("TERM"), std::logic_error);
        EXPECT_THROW((void)h.async_signal("TERM"), std::logic_error);
        EXPECT_THROW((void)h.input(), std::logic_error);
        EXPECT_THROW((void)h.output(), std::logic_error);
        EXPECT_THROW((void)h.error_output(), std::logic_error);
        EXPECT_THROW((void)h.close_input(), std::logic_error);
        EXPECT_THROW((void)h.async_close_input(), std::logic_error);
        EXPECT_THROW((void)h.wait(), std::logic_error);
        EXPECT_THROW((void)h.async_wait(), std::logic_error);
        EXPECT_THROW((void)h.close(), std::logic_error);
    }
    (void)b;
}

// DESIGN 1100: ssh's agent and private key; the agent's add of an empty key
// throws the key's logic_error at the call
TEST(NetEmptyHandles_Tests, AnEmptySshAgentAndPrivateKeyThrowLogicError) {
    Block b;
    net::ssh::agent a;
    const net::ssh::agent acopy = a;
    net::ssh::agent amoved = a;
    const net::ssh::agent aafter = std::move(amoved);
    EXPECT_FALSE(a);
    EXPECT_EQ(thrown<std::logic_error>([&] { return a.async_list(); }), empty_message("ssh::agent"));
    const net::ssh::public_key pub;
    const net::ssh::private_key key = net::ssh::private_key::generate();
    for (const net::ssh::agent& h : {a, acopy, amoved, aafter}) {
        EXPECT_FALSE(h);
        EXPECT_THROW((void)h.list(), std::logic_error);
        EXPECT_THROW((void)h.async_list(), std::logic_error);
        EXPECT_THROW((void)h.sign(pub, span<const byte>(b.in().data(), b.in().size())), std::logic_error);
        EXPECT_THROW((void)h.async_sign(pub, b.in()), std::logic_error);
        EXPECT_THROW((void)h.add(key), std::logic_error);
        EXPECT_THROW((void)h.async_add(key), std::logic_error);
        EXPECT_THROW((void)h.remove(pub), std::logic_error);
        EXPECT_THROW((void)h.async_remove(pub), std::logic_error);
        EXPECT_THROW((void)h.remove_all(), std::logic_error);
        EXPECT_THROW((void)h.async_remove_all(), std::logic_error);
        EXPECT_THROW((void)h.close(), std::logic_error);
    }
    net::ssh::private_key k;
    const net::ssh::private_key kcopy = k;
    net::ssh::private_key kmoved = k;
    const net::ssh::private_key kafter = std::move(kmoved);
    EXPECT_FALSE(k);
    EXPECT_EQ(thrown<std::logic_error>([&] { return k.public_key(); }), empty_message("ssh::private_key"));
    sgcl_test::TempDir dir("sgcl-ek", "/tmp");   // a socket's path is at most 103 bytes
    const std::string path = dir.str() + "/id";
    for (const net::ssh::private_key& h : {k, kcopy, kmoved, kafter}) {
        EXPECT_FALSE(h);
        EXPECT_THROW((void)h.public_key(), std::logic_error);
        EXPECT_THROW((void)h.type(), std::logic_error);
        EXPECT_THROW((void)h.comment(), std::logic_error);
        EXPECT_THROW((void)h.with_comment("x"), std::logic_error);
        EXPECT_THROW((void)h.to_openssh(), std::logic_error);
        EXPECT_THROW((void)h.save(path), std::logic_error);
        EXPECT_THROW((void)h.sign(span<const byte>(b.in().data(), b.in().size())), std::logic_error);
    }
    EXPECT_FALSE(std::filesystem::exists(path));   // nothing written
    // an agent that holds a connection (to a listener of the test's) given
    // an empty key: the key's logic_error at the call, nothing sent
    auto at = io::path::join(sgcl::string(dir.str()), sgcl::string("agent.sock"));
    auto l = net::unix_domain::listen(at);
    ASSERT_TRUE(l) << l.error().message();
    auto live = net::ssh::agent::connect(at);
    ASSERT_TRUE(live) << live.error().message();
    EXPECT_EQ(thrown<std::logic_error>([&] { return live->add(k); }), empty_message("ssh::private_key"));
    EXPECT_EQ(thrown<std::logic_error>([&] { return live->async_add(k); }), empty_message("ssh::private_key"));
    EXPECT_TRUE(live->close());
    EXPECT_TRUE(l->close());
}

// DESIGN 1100: the session a server gives its handler
TEST(NetEmptyHandles_Tests, AnEmptySshServerSessionThrowsLogicError) {
    net::ssh::server_session s;
    const net::ssh::server_session copy = s;
    net::ssh::server_session moved = s;
    const net::ssh::server_session after = std::move(moved);
    EXPECT_FALSE(s);
    EXPECT_EQ(thrown<std::logic_error>([&] { return s.user(); }), empty_message("ssh::server_session"));
    EXPECT_EQ(thrown<std::logic_error>([&] { return s.async_exit(0); }), empty_message("ssh::server_session"));
    for (const net::ssh::server_session& h : {s, copy, moved, after}) {
        EXPECT_FALSE(h);
        EXPECT_THROW((void)h.user(), std::logic_error);
        EXPECT_THROW((void)h.kind(), std::logic_error);
        EXPECT_THROW((void)h.forced_command(), std::logic_error);
        EXPECT_THROW((void)h.command(), std::logic_error);
        EXPECT_THROW((void)h.subsystem(), std::logic_error);
        EXPECT_THROW((void)h.pty(), std::logic_error);
        EXPECT_THROW((void)h.window_changes(), std::logic_error);
        EXPECT_THROW((void)h.env(), std::logic_error);
        EXPECT_THROW((void)h.last_signal(), std::logic_error);
        EXPECT_THROW((void)h.stop(), std::logic_error);
        EXPECT_THROW((void)h.remote_endpoint(), std::logic_error);
        EXPECT_THROW((void)h.input(), std::logic_error);
        EXPECT_THROW((void)h.output(), std::logic_error);
        EXPECT_THROW((void)h.error_output(), std::logic_error);
        EXPECT_THROW((void)h.exit(0), std::logic_error);
        EXPECT_THROW((void)h.async_exit(0), std::logic_error);
        EXPECT_THROW((void)h.exit_signal("TERM"), std::logic_error);
        EXPECT_THROW((void)h.async_exit_signal("TERM"), std::logic_error);
        EXPECT_THROW((void)h.agent(), std::logic_error);
        EXPECT_THROW((void)h.async_agent(), std::logic_error);
    }
}

// DESIGN 1100: multicast DNS's responder and DNS-SD's browser
TEST(NetEmptyHandles_Tests, AnEmptyMdnsResponderAndBrowserThrowLogicError) {
    net::mdns::responder r;
    const net::mdns::responder rcopy = r;
    net::mdns::responder rmoved = r;
    const net::mdns::responder rafter = std::move(rmoved);
    EXPECT_FALSE(r);
    EXPECT_TRUE(r == rcopy);
    EXPECT_EQ(thrown<std::logic_error>([&] { return r.host_name(); }), empty_message("mdns::responder"));
    EXPECT_EQ(thrown<std::logic_error>([&] { return r.async_close(); }), empty_message("mdns::responder"));
    net::dns_sd::service svc;
    svc.name = "x";
    svc.type = "_http._tcp";
    svc.port = 80;
    for (const net::mdns::responder& h : {r, rcopy, rmoved, rafter}) {
        EXPECT_FALSE(h);
        EXPECT_THROW((void)h.host_name(), std::logic_error);
        EXPECT_THROW((void)h.publish(svc), std::logic_error);
        EXPECT_THROW((void)h.async_publish(svc), std::logic_error);
        EXPECT_THROW((void)h.remove("x", "_http._tcp"), std::logic_error);
        EXPECT_THROW((void)h.async_remove("x", "_http._tcp"), std::logic_error);
        EXPECT_THROW((void)h.services(), std::logic_error);
        EXPECT_THROW(h.close(), std::logic_error);
        EXPECT_THROW((void)h.async_close(), std::logic_error);
    }
    net::dns_sd::browser w;
    const net::dns_sd::browser wcopy = w;
    net::dns_sd::browser wmoved = w;
    const net::dns_sd::browser wafter = std::move(wmoved);
    EXPECT_FALSE(w);
    EXPECT_TRUE(w == wcopy);
    EXPECT_EQ(thrown<std::logic_error>([&] { return w.async_next(); }), empty_message("dns_sd::browser"));
    for (const net::dns_sd::browser& h : {w, wcopy, wmoved, wafter}) {
        EXPECT_FALSE(h);
        EXPECT_THROW((void)h.next(), std::logic_error);
        EXPECT_THROW((void)h.async_next(), std::logic_error);
        EXPECT_THROW(h.close(), std::logic_error);
    }
}

namespace {
    async::task<int> one() {
        co_return 1;
    }
}

// DESIGN 1100: a host of a simulated network, and the network's functions
// given an empty host or one of another network
TEST(NetEmptyHandles_Tests, AnEmptySimulatedHostThrowsLogicError) {
    net::simulated_network sim;
    net::simulated_network other;
    const net::simulated_network::host a = sim.add_host("a");
    const net::simulated_network::host foreign = other.add_host("b");
    net::simulated_network::host h;
    const net::simulated_network::host copy = h;
    net::simulated_network::host moved = h;
    const net::simulated_network::host after = std::move(moved);
    EXPECT_FALSE(h);
    EXPECT_TRUE(h == copy);
    EXPECT_FALSE(h == a);
    const std::string m = empty_message("simulated_network::host");
    EXPECT_EQ(thrown<std::logic_error>([&] { return h.address(); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return h.run(one()); }), m);   // at the call, the task given not started
    for (const net::simulated_network::host& e : {h, copy, moved, after}) {
        EXPECT_FALSE(e);
        EXPECT_THROW((void)e.name(), std::logic_error);
        EXPECT_THROW((void)e.address(), std::logic_error);
        EXPECT_THROW((void)e.run(one()), std::logic_error);
        EXPECT_THROW(e.crash(), std::logic_error);
        EXPECT_THROW(e.crash(io::crash_kind::process), std::logic_error);
        EXPECT_THROW(e.restart(), std::logic_error);
        EXPECT_THROW((void)e.is_up(), std::logic_error);
        EXPECT_EQ(thrown<std::logic_error>([&] { sim.set_link(a, e, {}); return 0; }), m);
        EXPECT_EQ(thrown<std::logic_error>([&] { sim.set_link(e, a, {}, {}); return 0; }), m);
        EXPECT_EQ(thrown<std::logic_error>([&] { sim.partition(a, e); return 0; }), m);
        EXPECT_EQ(thrown<std::logic_error>([&] { sim.partition_one_way(e, a); return 0; }), m);
        EXPECT_EQ(thrown<std::logic_error>([&] { sim.isolate(e); return 0; }), m);
        EXPECT_EQ(thrown<std::logic_error>([&] { sim.heal(a, e); return 0; }), m);
        EXPECT_EQ(thrown<std::logic_error>([&] { sim.heal(e); return 0; }), m);
    }
    // a host of another network: std::invalid_argument, nothing changed
    const std::string not_ours = "simulated_network: a host of another network";
    EXPECT_EQ(thrown<std::invalid_argument>([&] { sim.set_link(a, foreign, {}); return 0; }), not_ours);
    EXPECT_EQ(thrown<std::invalid_argument>([&] { sim.set_link(foreign, a, {}, {}); return 0; }), not_ours);
    EXPECT_EQ(thrown<std::invalid_argument>([&] { sim.partition(foreign, a); return 0; }), not_ours);
    EXPECT_EQ(thrown<std::invalid_argument>([&] { sim.partition_one_way(a, foreign); return 0; }), not_ours);
    EXPECT_EQ(thrown<std::invalid_argument>([&] { sim.isolate(foreign); return 0; }), not_ours);
    EXPECT_EQ(thrown<std::invalid_argument>([&] { sim.heal(foreign, a); return 0; }), not_ours);
    EXPECT_EQ(thrown<std::invalid_argument>([&] { sim.heal(foreign); return 0; }), not_ours);
    // the hosts of the network still work
    EXPECT_TRUE(a.is_up());
    sim.isolate(a);
    sim.heal(a);
    EXPECT_EQ(foreign.name(), "b");
}

// DESIGN 1100, fix round 1: an empty key given to an ssh server's host_keys
// or a client's options::keys is the key's logic_error at the call of serve
// or connect, before a task is made; on 8440961d4 the server's noexcept
// async_serve ended the process (std::terminate, rc 134) and the client's
// connect made its task, the throw coming at the await
static_assert(!noexcept(std::declval<const net::ssh::server&>().async_serve(std::declval<const sgcl::string&>())));
static_assert(!noexcept(net::ssh::client::async_connect(std::declval<sgcl::string>(), std::declval<net::ssh::client::options>())));
static_assert(!noexcept(net::ssh::client::async_connect(std::declval<sgcl::string>(), std::declval<net::ssh::config>(), std::declval<net::ssh::client::options>())));

TEST(NetEmptyHandles_Tests, AnEmptySshKeyThrowsAtTheCallOfServeAndConnect) {
    const std::string m = empty_message("ssh::private_key");
    net::ssh::server srv;
    srv.host_keys = {net::ssh::private_key::generate(), net::ssh::private_key()};   // the empty one after a good one
    srv.no_client_auth = true;
    auto l = net::tcp::listen("127.0.0.1:0");
    ASSERT_TRUE(l);
    EXPECT_EQ(thrown<std::logic_error>([&] { return srv.async_serve(string("127.0.0.1:0")); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return srv.async_serve(*l); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return srv.serve(string("127.0.0.1:0")); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return srv.serve(*l); }), m);
    EXPECT_FALSE(l->is_closed());   // nothing served it
    EXPECT_TRUE(l->close());
    srv.close();
    net::ssh::client::options o;
    o.keys = {net::ssh::private_key()};
    o.agent = false;
    o.insecure_ignore_host_key = true;
    auto [a, b] = net::connection::in_memory();
    EXPECT_EQ(thrown<std::logic_error>([&] { return net::ssh::client::async_connect(string("127.0.0.1:1"), o); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return net::ssh::client::connect(string("127.0.0.1:1"), o); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return net::ssh::client::async_connect(a, o); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return net::ssh::client::connect(a, o); }), m);
    EXPECT_FALSE(a.is_closed());   // the transport not taken
    EXPECT_EQ(thrown<std::logic_error>([&] { return net::ssh::client::async_connect(string("host"), net::ssh::config(), o); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return net::ssh::client::connect(string("host"), net::ssh::config(), o); }), m);
    (void)a.close();
    (void)b.close();
}

// DESIGN 1100, fix round 2: a function that takes an empty listener, socket,
// ssh client or server session and goes on over it throws the handle's
// logic_error at the call, before a task is made, and keeps nothing of it.
// On b9549882b tls::listen(listener(), config) returned a live TLS listener
// whose accept loop threw into async::on_unhandled (std::terminate, rc 134);
// a server's serve kept the empty listener or socket in its state, the serve
// throwing only at its await, and the server's close() then threw half-way,
// leaving the connections it holds open; the sftp forms and serve_socks5 made
// their tasks, the throw coming at the await
static_assert(!noexcept(std::declval<const net::http::server&>().async_serve(std::declval<const net::listener&>())));
static_assert(!noexcept(std::declval<const net::grpc::server&>().async_serve(std::declval<const net::listener&>())));
static_assert(!noexcept(std::declval<const net::smtp::server&>().async_serve(std::declval<const net::listener&>())));
static_assert(!noexcept(std::declval<const net::pop3::server&>().async_serve(std::declval<const net::listener&>())));
static_assert(!noexcept(std::declval<const net::imap::server&>().async_serve(std::declval<const net::listener&>())));
static_assert(!noexcept(std::declval<const net::mqtt::broker&>().async_serve(std::declval<const net::listener&>())));
static_assert(!noexcept(std::declval<const net::socks5::server&>().async_serve(std::declval<const net::listener&>())));
static_assert(!noexcept(std::declval<const net::ssh::server&>().async_serve(std::declval<const net::listener&>())));
static_assert(!noexcept(std::declval<const net::ntp::server&>().async_serve(std::declval<const net::udp::socket&>())));
static_assert(!noexcept(std::declval<const net::ntp::server&>().async_serve_key_exchange(std::declval<const net::listener&>())));
static_assert(!noexcept(std::declval<const net::snmp::agent&>().async_serve(std::declval<const net::udp::socket&>())));
static_assert(!noexcept(std::declval<const net::dns::name_server&>().async_serve(std::declval<const net::udp::socket&>())));
static_assert(!noexcept(std::declval<const net::dns::name_server&>().async_serve(std::declval<const net::listener&>())));
static_assert(!noexcept(std::declval<const net::ssh::client&>().async_serve_socks5(std::declval<net::listener>())));
static_assert(!noexcept(net::sftp::client::async_connect(std::declval<net::ssh::client>())));
static_assert(!noexcept(net::sftp::client::async_connect(std::declval<sgcl::string>(), std::declval<net::ssh::client::options>())));
static_assert(!noexcept(net::sftp::async_serve(std::declval<net::ssh::server_session>(), std::declval<sgcl::string>())));
static_assert(!noexcept(net::sftp::async_serve(std::declval<net::ssh::server_session>(), std::declval<io::fs>())));

namespace {
    std::string tls_testdata(const char* name) {
        std::ifstream in(source_root() / "tests/net/tls_testdata" / name);
        std::stringstream s;
        s << in.rdbuf();
        return s.str();
    }

    // Reads from c until `text` has come, or the read fails or ends
    bool read_until(const net::connection& c, std::string_view text) {
        std::string got;
        std::array<byte, 512> buffer{};
        while (got.find(text) == std::string::npos) {
            auto n = c.read(span<byte>(buffer.data(), buffer.size()));
            if (!n || *n == 0) {
                return false;
            }
            got.append(reinterpret_cast<const char*>(buffer.data()), *n);
        }
        return true;
    }
}

TEST(NetEmptyHandles_Tests, TlsAndProxyListenOverAnEmptyListenerThrowAtTheCall) {
    const std::string m = empty_message("listener");
    net::tls::config c;
    c.identities = {net::tls::identity(sgcl::string(tls_testdata("ecdsa.pem")), sgcl::string(tls_testdata("ecdsa.key")).as_span())};
    EXPECT_EQ(thrown<std::logic_error>([&] { return net::tls::listen(net::listener(), c); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return net::tls::listen(net::listener(), net::tls::config()); }), m);   // before the config's checks
    EXPECT_EQ(thrown<std::logic_error>([&] { return net::proxy_protocol::listen(net::listener()); }), m);
    net::proxy_protocol::options o;
    o.required = true;   // options it takes: the listener is what it refuses
    EXPECT_EQ(thrown<std::logic_error>([&] { return net::proxy_protocol::listen(net::listener(), o); }), m);
}

// A serve given an empty listener or socket throws at the call and keeps
// nothing: close() then returns, ends the serve of a live listener (socket)
// with server_closed and closes what it held, the HTTP connection it was
// keeping alive included (the client reads its end, 0)
TEST(NetEmptyHandles_Tests, AServeOfAnEmptyListenerKeepsNothing) {
    net::http::server srv;
    srv.route("GET /", [](net::http::request, net::http::response_writer) -> async::task<> { co_return; });
    auto good = net::tcp::listen("127.0.0.1:0");
    ASSERT_TRUE(good);
    auto served = async::spawn(srv.async_serve(*good));
    auto peer = net::tcp::connect(sgcl::string("127.0.0.1:" + std::to_string(good->local_endpoint().port())));
    ASSERT_TRUE(peer) << peer.error().message().as_string_view();
    peer->set_deadline(sgcl::clock::now() + std::chrono::seconds(30));   // a net (RULES, tests under load), not a measure
    ASSERT_TRUE(peer->write(std::string_view("GET / HTTP/1.1\r\nHost: a\r\n\r\n")));
    ASSERT_TRUE(read_until(*peer, "\r\n\r\n"));   // answered: the server keeps the connection alive
    EXPECT_EQ(thrown<std::logic_error>([&] { return srv.serve(net::listener()); }), empty_message("listener"));
    EXPECT_EQ(thrown<std::logic_error>([&] { return srv.async_serve(net::listener()); }), empty_message("listener"));
    EXPECT_NO_THROW(srv.close());
    auto r = served.wait();
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), net::errc::server_closed);
    EXPECT_TRUE(good->is_closed());
    std::array<byte, 16> buffer{};
    auto n = peer->read(span<byte>(buffer.data(), buffer.size()));
    ASSERT_TRUE(n) << n.error().message().as_string_view();   // a timeout: the server left it open
    EXPECT_EQ(*n, 0u);
    (void)peer->close();

    net::ntp::server time_server;
    auto sock = net::udp::bind(sgcl::string("127.0.0.1:0"));
    ASSERT_TRUE(sock);
    auto serving = async::spawn(time_server.async_serve(*sock));
    net::ntp::options patient;
    patient.timeout = std::chrono::seconds(30);   // a net, not a measure
    auto q = net::ntp::query(sock->local_endpoint().to_string(), patient);
    ASSERT_TRUE(q) << q.error().message().as_string_view();   // the socket is served
    EXPECT_EQ(thrown<std::logic_error>([&] { return time_server.serve(net::udp::socket()); }), empty_message("udp::socket"));
    EXPECT_EQ(thrown<std::logic_error>([&] { return time_server.async_serve(net::udp::socket()); }), empty_message("udp::socket"));
    EXPECT_EQ(thrown<std::logic_error>([&] { return time_server.serve_key_exchange(net::listener()); }), empty_message("listener"));
    EXPECT_EQ(thrown<std::logic_error>([&] { return time_server.async_serve_key_exchange(net::listener()); }), empty_message("listener"));
    EXPECT_NO_THROW(time_server.close());
    auto t = serving.wait();
    ASSERT_FALSE(t);
    EXPECT_EQ(t.error().code(), net::errc::server_closed);
    EXPECT_TRUE(sock->is_closed());
}

// sftp over an empty ssh client or server session, and serve_socks5 over an
// empty listener (of a connected client): the logic_error at the call
TEST(NetEmptyHandles_Tests, SftpAndServeSocks5OverAnEmptyHandleThrowAtTheCall) {
    EXPECT_EQ(thrown<std::logic_error>([&] { return net::sftp::client::async_connect(net::ssh::client()); }), empty_message("ssh::client"));
    EXPECT_EQ(thrown<std::logic_error>([&] { return net::sftp::client::connect(net::ssh::client()); }), empty_message("ssh::client"));
    {
        // an empty key in the options (fix round 3): at the call, as ssh::client::connect's own, before anything is
        // sent (no server listens on port 1: a connect that went on would fail with its own error, not throw)
        net::ssh::client::options ko;
        ko.keys = {net::ssh::private_key()};
        ko.agent = false;
        EXPECT_EQ(thrown<std::logic_error>([&] { return net::sftp::client::async_connect(sgcl::string("127.0.0.1:1"), ko); }), empty_message("ssh::private_key"));
        EXPECT_EQ(thrown<std::logic_error>([&] { return net::sftp::client::connect(sgcl::string("127.0.0.1:1"), ko); }), empty_message("ssh::private_key"));
    }
    const net::ssh::server_session s;
    sgcl_test::TempDir dir("sgcl-sftp");
    const sgcl::string root(dir.str());   // a directory there is: the session is what is refused
    const std::string m = empty_message("ssh::server_session");
    EXPECT_EQ(thrown<std::logic_error>([&] { return net::sftp::serve(s, root); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return net::sftp::async_serve(s, root); }), m);
    const io::fs tree = io::memory_fs();
    EXPECT_EQ(thrown<std::logic_error>([&] { return net::sftp::serve(s, tree); }), m);
    EXPECT_EQ(thrown<std::logic_error>([&] { return net::sftp::async_serve(s, tree); }), m);

    net::ssh::server srv;
    srv.host_keys = {net::ssh::private_key::generate()};
    srv.no_client_auth = true;
    auto l = net::tcp::listen("127.0.0.1:0");
    ASSERT_TRUE(l);
    auto served = async::spawn(srv.async_serve(*l));
    net::ssh::client::options o;
    o.user = "user";
    o.agent = false;
    o.insecure_ignore_host_key = true;
    o.timeout = std::chrono::seconds(30);   // a net, not a measure
    auto c = net::ssh::client::connect(sgcl::string("127.0.0.1:" + std::to_string(l->local_endpoint().port())), o);
    ASSERT_TRUE(c) << c.error().message().as_string_view();
    EXPECT_EQ(thrown<std::logic_error>([&] { return c->async_serve_socks5(net::listener()); }), empty_message("listener"));
    EXPECT_EQ(thrown<std::logic_error>([&] { return c->serve_socks5(net::listener()); }), empty_message("listener"));
    EXPECT_TRUE(c->close());
    srv.close();
    (void)served.wait();
}
