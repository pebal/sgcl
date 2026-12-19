//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net: the families of the module (DESIGN 648, 783, MIXINS.md §9): every
// member declares its family and meets its contract, a type outside the
// family does not, nor a type with the methods and no line (nominal), nor
// one with the line and not the contract; every operation of each static
// family through the form a function takes (`const req::declares<F> auto&`,
// a template parameter for transport), compiled for every member and run on
// a minimal class of the test's own with the line and the contract alone
// (the guard that a function over the family calls nothing outside it) and
// on members where a run is cheap; the handles among the members join the
// atomic protocol (req::handle); the streams of net are io's (io::family::
// reader, writer, reader_at); the forms the providers carry exist where the
// member has what they wait for; and the inputs that take any member: a
// connection copied to any writer of io; the closed lists of the protocols
// that sign (crypto's families, DESIGN 788).
#include <tests/types.h>
#include <tests/expected_access.h>
#include <sgcl/async.h>
#include <sgcl/crypto/mldsa.h>
#include <sgcl/crypto/pkcs11.h>
#include <sgcl/encoding/json.h>
#include <sgcl/io/file.h>
#include <sgcl/io/stream.h>
#include <sgcl/net/net.h>
#include <sgcl/net/dns_server.h>
#include <sgcl/net/dtls.h>
#include <sgcl/net/grpc.h>
#include <sgcl/net/http.h>
#include <sgcl/net/imap.h>
#include <sgcl/net/jsonrpc.h>
#include <sgcl/net/mqtt.h>
#include <sgcl/net/ntp.h>
#include <sgcl/net/pop3.h>
#include <sgcl/net/s3.h>
#include <sgcl/net/sftp.h>
#include <sgcl/net/smtp.h>
#include <sgcl/net/snmp.h>
#include <sgcl/net/socks5.h>
#include <sgcl/net/amqp.h>
#include <sgcl/net/ldap.h>
#include <sgcl/net/nats.h>
#include <sgcl/net/acme.h>
#include <sgcl/net/dkim.h>
#include <sgcl/net/ssh.h>

#include <array>
#include <atomic>
#include <cstring>
#include <string>
#include <tuple>
#include <utility>


// The structural questions the families' contracts answer (io/family.h): a
// type with the method, declared or not; the async half is no family
template<class T>
constexpr bool has_close = sgcl::io::family::closer::contract<std::remove_cvref_t<T>>;

template<class T>
concept has_async_close = requires(std::remove_cvref_t<T>& t) { { t.async_close() } -> std::same_as<sgcl::async::task<sgcl::expected<void, sgcl::io::error>>>; };

template<class T>
concept has_async_read = requires(std::remove_cvref_t<T>& t, const sgcl::slice<sgcl::byte>& b) { { t.async_read(b) } -> std::same_as<sgcl::async::task<sgcl::expected<size_t, sgcl::io::error>>>; };

template<class T>
concept has_async_write = requires(std::remove_cvref_t<T>& t, const sgcl::slice<const sgcl::byte>& b) { { t.async_write(b) } -> std::same_as<sgcl::async::task<sgcl::expected<size_t, sgcl::io::error>>>; };

using namespace sgcl;
using encoding::json;

namespace {
    // A type of the program's with the operations of a family, which does
    // not declare it: the nominal requirements refuse it
    struct LookAlikeListener {
    public:
        using families = sgcl::families<io::family::closer>;

        expected<net::connection, io::error> accept() const;
        async::task<expected<net::connection, io::error>> async_accept() const noexcept;
        expected<void, io::error> close() const noexcept;
        bool is_closed() const noexcept;
        net::endpoint local_endpoint() const noexcept;
    };

    // A type that lists a tag and misses its contract
    struct Liar {
        using families = sgcl::families<net::family::server, net::family::field_map>;
        void close() const noexcept;
    };

    struct LookAlikeFields {
        string get(const string& name) const;
        vector<string> get_all(const string& name) const;
        bool contains(const string& name) const;
        size_t size() const noexcept;
    };
}

// ---------------------------------------------------------------- the requirements, both ways
// Datagrams: messages whole or not at all
static_assert(sgcl::req::declares<net::udp::socket, net::family::datagram_socket>);
static_assert(sgcl::req::declares<net::dtls::connection, net::family::datagram_socket>);
static_assert(!sgcl::req::declares<net::connection, net::family::datagram_socket>);   // a stream of bytes
static_assert(!sgcl::req::declares<net::udp, net::family::datagram_socket>);          // the kind, not a socket
static_assert(!sgcl::req::declares<int, net::family::datagram_socket>);

// Listeners
static_assert(sgcl::req::declares<net::listener, net::family::listener>);
static_assert(sgcl::req::declares<net::dtls::listener, net::family::listener>);
static_assert(!sgcl::req::declares<net::connection, net::family::listener>);
static_assert(!sgcl::req::declares<net::http::websocket, net::family::listener>);     // its accept is an upgrade of one request
static_assert(!sgcl::req::declares<LookAlikeListener, net::family::listener>);        // nominal: the same methods are not the family
static_assert(net::family::listener::contract<LookAlikeListener>);                    // ... though it has them all
static_assert(!sgcl::req::declares<Liar, net::family::server> && !sgcl::req::declares<Liar, net::family::field_map>);   // the line without the contract

// Servers
static_assert(sgcl::req::declares<net::dns::name_server, net::family::server>);
static_assert(sgcl::req::declares<net::grpc::server, net::family::server>);
static_assert(sgcl::req::declares<net::http::server, net::family::server>);
static_assert(sgcl::req::declares<net::imap::server, net::family::server>);
static_assert(sgcl::req::declares<net::mqtt::broker, net::family::server>);
static_assert(sgcl::req::declares<net::ntp::server, net::family::server>);
static_assert(sgcl::req::declares<net::pop3::server, net::family::server>);
static_assert(sgcl::req::declares<net::smtp::server, net::family::server>);
static_assert(sgcl::req::declares<net::snmp::agent, net::family::server>);
static_assert(sgcl::req::declares<net::socks5::server, net::family::server>);
static_assert(sgcl::req::declares<net::ssh::server, net::family::server>);
static_assert(!sgcl::req::declares<net::s3::server, net::family::server>);            // a handler of an http::server's requests: it serves no address
static_assert(!sgcl::req::declares<net::http::client, net::family::server>);
static_assert(!sgcl::req::declares<net::listener, net::family::server>);

// Transports: kinds of stream socket
static_assert(sgcl::req::declares<net::tcp, net::family::transport>);
static_assert(sgcl::req::declares<net::unix_domain, net::family::transport>);
static_assert(!sgcl::req::declares<net::udp, net::family::transport>);                // datagrams: bind, no listen of connections
static_assert(!sgcl::req::declares<net::ssh::client, net::family::transport>);        // a session's connect and listen, not a kind of socket

// Field maps
static_assert(sgcl::req::declares<net::http::headers, net::family::field_map>);
static_assert(sgcl::req::declares<net::grpc::metadata, net::family::field_map>);
static_assert(sgcl::req::declares<net::query_params, net::family::field_map>);
static_assert(!sgcl::req::declares<net::url, net::family::field_map>);
static_assert(!sgcl::req::declares<vector<pair<string, string>>, net::family::field_map>);
static_assert(!sgcl::req::declares<LookAlikeFields, net::family::field_map>);

// Message bodies
static_assert(sgcl::req::declares<net::http::request, net::family::message_body>);
static_assert(sgcl::req::declares<net::http::response, net::family::message_body>);
static_assert(sgcl::req::declares<net::s3::object, net::family::message_body>);
static_assert(!sgcl::req::declares<net::smtp::message, net::family::message_body>);   // a stream of the message, with no body() of its own
static_assert(!sgcl::req::declares<io::reader, net::family::message_body>);

// The requirements ask the type as given: a reference or a const one alike
static_assert(sgcl::req::declares<const net::http::server&, net::family::server>);
static_assert(sgcl::req::declares<net::http::headers&, net::family::field_map>);

// ---------------------------------------------------------------- the streams of net are io's
static_assert(sgcl::req::declares<net::connection, io::family::reader> && sgcl::req::declares<net::connection, io::family::writer>);
static_assert(has_async_read<net::connection> && has_async_write<net::connection>);
static_assert(sgcl::req::declares<net::connection, io::family::reader> && sgcl::req::declares<net::connection, io::family::writer>);
static_assert(sgcl::req::declares<net::http::response_writer, io::family::writer>);
static_assert(sgcl::req::declares<const net::http::response_writer&, io::family::writer>);   // a handle: its write is const
static_assert(sgcl::req::declares<net::http::response_writer, io::family::writer>);
static_assert(!sgcl::req::declares<net::http::response_writer, io::family::reader>);
static_assert(!has_async_write<net::http::response_writer>);   // a task flushes; the body is buffered
static_assert(sgcl::req::declares<net::sftp::file, io::family::reader_at> && sgcl::req::declares<net::sftp::file, io::family::writer_at>);
static_assert(sgcl::req::declares<net::sftp::file, io::family::reader_at> && sgcl::req::declares<net::sftp::file, io::family::writer_at>);
static_assert(!sgcl::req::declares<net::connection, io::family::reader_at>);                 // a stream, read where it is

// ---------------------------------------------------------------- what the mixins carry, where it applies
// serve_tls exists where the server has async_serve_tls; shutdown where it
// has async_shutdown; serve(listener) where it serves a listener; the
// default address of a server that has one stays
template<class S>
constexpr bool has_serve_tls = requires(const S& s, const string& a, const net::tls::config& c) { s.serve_tls(a, c); };

template<class S>
constexpr bool has_shutdown = requires(const S& s) { s.shutdown(); };

template<class S>
constexpr bool serves_listener = requires(const S& s, const net::listener& l) { s.serve(l); };

static_assert(has_serve_tls<net::http::server> && has_serve_tls<net::grpc::server> && has_serve_tls<net::dns::name_server>);
static_assert(has_serve_tls<net::imap::server> && has_serve_tls<net::mqtt::broker> && has_serve_tls<net::pop3::server> && has_serve_tls<net::smtp::server>);
static_assert(!has_serve_tls<net::socks5::server> && !has_serve_tls<net::ssh::server> && !has_serve_tls<net::ntp::server> && !has_serve_tls<net::snmp::agent>);
static_assert(has_shutdown<net::http::server> && has_shutdown<net::grpc::server> && has_shutdown<net::dns::name_server> && has_shutdown<net::ssh::server>);
static_assert(!has_shutdown<net::ntp::server> && !has_shutdown<net::snmp::agent>);   // datagrams: close() ends them
static_assert(serves_listener<net::http::server> && serves_listener<net::dns::name_server> && serves_listener<net::socks5::server>);
static_assert(!serves_listener<net::ntp::server> && !serves_listener<net::snmp::agent>);
static_assert(requires(const net::dns::name_server& s) { s.serve(); s.serve(net::udp::socket()); });
static_assert(requires(const net::ntp::server& s) { s.serve(); });

// set_deadline: both directions, from the mixin
static_assert(requires(const net::udp::socket& s, const net::dtls::connection& d) { s.set_deadline(time_point()); d.set_deadline(time_point()); });

// text() and bytes() of a body: the async form's result, its module's error
static_assert(std::same_as<decltype(std::declval<const net::http::request&>().text()), expected<string, io::error>>);
static_assert(std::same_as<decltype(std::declval<const net::http::response&>().bytes()), expected<vector<byte>, io::error>>);
static_assert(std::same_as<decltype(std::declval<const net::s3::object&>().text()), expected<string, net::s3::error>>);

namespace {
    std::string text_of(const io::buffer& b) {
        auto t = b.text();
        return std::string(t.data(), t.size());
    }

    // The far end of a pair in memory writes `data` and ends the stream
    async::task<> send_then_close(net::connection c, string data) {
        if (!data.empty()) {
            (void)co_await c.async_write(data);
        }
        (void)co_await c.async_close();
    }
}

// ---------------------------------------------------------------- copy_to: any writer of io
// A connection to its end into a writer that is not a connection: a
// buffer, a callable that cannot fail, one that keeps its own count
// (mutable, given as an lvalue), and the empty stream (0, nothing written)
TEST(NetFamilies_Tests, ACopyToAnyWriter) {
    {
        auto [a, b] = net::connection::in_memory();
        auto sender = async::spawn(send_then_close(a, string("hello, buffer")));
        io::buffer out;
        auto n = b.copy_to(out);
        ASSERT_TRUE(n);
        EXPECT_EQ(*n, 13u);
        EXPECT_EQ(text_of(out), "hello, buffer");
        sender.wait();
    }
    {
        auto [a, b] = net::connection::in_memory();
        auto sender = async::spawn(send_then_close(a, string("to a callable")));
        std::string got;
        auto n = b.copy_to([&got](span<const byte> d) { got.append(reinterpret_cast<const char*>(d.data()), d.size()); });
        ASSERT_TRUE(n);
        EXPECT_EQ(*n, 13u);
        EXPECT_EQ(got, "to a callable");
        sender.wait();
    }
    {
        auto [a, b] = net::connection::in_memory();
        auto sender = async::spawn(send_then_close(a, string("counted")));
        size_t calls = 0;
        auto counting = [&calls, seen = size_t(0)](span<const byte> d) mutable -> expected<size_t, io::error> {
            ++calls;
            seen += d.size();
            return d.size();
        };
        auto n = b.copy_to(std::move(counting));   // a callable: copied into a managed object of its own
        ASSERT_TRUE(n);
        EXPECT_EQ(*n, 7u);
        EXPECT_GE(calls, 1u);
        sender.wait();
    }
    {
        auto [a, b] = net::connection::in_memory();
        auto sender = async::spawn(send_then_close(a, string()));
        io::buffer out;
        auto n = b.copy_to(out);
        ASSERT_TRUE(n);
        EXPECT_EQ(*n, 0u);
        EXPECT_TRUE(out.empty());
        sender.wait();
    }
}

// A writer that fails part way: the copy stops there with the writer's
// error; what was read past it is not taken back
TEST(NetFamilies_Tests, ACopyToAWriterThatFails) {
    auto [a, b] = net::connection::in_memory();
    auto sender = async::spawn(send_then_close(a, string("first, then a failure")));
    auto refusing = [](span<const byte>) -> expected<size_t, io::error> {
        return io::detail::fail(io::error(std::make_error_code(std::errc::no_space_on_device), "write", "refusing"));
    };
    auto n = b.copy_to(std::move(refusing));
    ASSERT_FALSE(n);
    EXPECT_EQ(n.error().code(), std::make_error_code(std::errc::no_space_on_device));
    (void)b.close();
    sender.wait();
}

// A connection given is the library's own loop, as before: an echo of one
// pair into another, read whole at the far end
TEST(NetFamilies_Tests, ACopyToAConnection) {
    auto [a, b] = net::connection::in_memory();
    auto [c, d] = net::connection::in_memory();
    auto sender = async::spawn(send_then_close(a, string("through two pairs")));
    auto reader = async::spawn([](net::connection d) -> async::task<expected<string, io::error>> {
        co_return co_await d.async_read_all_text();
    }(d));
    auto n = b.copy_to(c);
    ASSERT_TRUE(n);
    EXPECT_EQ(*n, 17u);
    ASSERT_TRUE(c.close());
    auto got = reader.wait();
    ASSERT_TRUE(got);
    EXPECT_EQ(std::string(got->data(), got->size()), "through two pairs");
    sender.wait();
}

// The async form into a writer that is not a connection, and into one
// that is; the task holds a copy of the handle it was called on, so the
// handle may go before the task is awaited
TEST(NetFamilies_Tests, AnAsyncCopyToAnyWriter) {
    auto [a, b] = net::connection::in_memory();
    auto sender = async::spawn(send_then_close(a, string("async into a buffer")));
    io::buffer out;
    async::task<expected<size_t, io::error>> copying;
    {
        net::connection source = b;
        copying = async::spawn(source.async_copy_to(out));
    }
    b = net::connection();
    auto n = copying.wait();
    ASSERT_TRUE(n);
    EXPECT_EQ(*n, 19u);
    EXPECT_EQ(text_of(out), "async into a buffer");
    sender.wait();

    auto [p, q] = net::connection::in_memory();
    auto [r, s] = net::connection::in_memory();
    auto sender2 = async::spawn(send_then_close(p, string("async into a pair")));
    auto reader = async::spawn([](net::connection s) -> async::task<expected<string, io::error>> {
        co_return co_await s.async_read_all_text();
    }(s));
    auto m = async::spawn(q.async_copy_to(r)).wait();
    ASSERT_TRUE(m);
    EXPECT_EQ(*m, 17u);
    ASSERT_TRUE(r.close());
    auto got = reader.wait();
    ASSERT_TRUE(got);
    EXPECT_EQ(std::string(got->data(), got->size()), "async into a pair");
    sender2.wait();
}

// copy_from, which the connection has from io's mixin: a reader to its
// end written to the connection
TEST(NetFamilies_Tests, ACopyFromAnyReader) {
    auto [a, b] = net::connection::in_memory();
    auto reader = async::spawn([](net::connection b) -> async::task<expected<string, io::error>> {
        co_return co_await b.async_read_all_text();
    }(b));
    io::buffer in(string("from a buffer"));
    auto n = a.copy_from(in);
    ASSERT_TRUE(n);
    EXPECT_EQ(*n, 13u);
    ASSERT_TRUE(a.close());
    auto got = reader.wait();
    ASSERT_TRUE(got);
    EXPECT_EQ(std::string(got->data(), got->size()), "from a buffer");
}

namespace {
    // The forms of io's mixins asked of a const object and of a mutable one
    // (requires-expressions: true where the form can be called)
    template<class T>
    constexpr bool ConstCopyFrom = requires(const T& t, io::buffer& b) { t.copy_from(b); };

    template<class T>
    constexpr bool ConstAsyncCopyFrom = requires(const T& t, net::connection& c) { t.async_copy_from(c); };

    template<class T>
    constexpr bool ConstReadFull = requires(const T& t, slice<byte> s) { t.read_full(s); };

    template<class T>
    constexpr bool ConstAsyncReadFull = requires(const T& t, slice<byte> s) { t.async_read_full(s); };

    template<class T>
    constexpr bool ConstReadAll = requires(const T& t) { t.read_all(); t.read_all_text(); };

    template<class T>
    constexpr bool ConstCopyTo = requires(const T& t, io::buffer& b) { t.copy_to(b); };

    template<class T>
    constexpr bool ConstWriteText = requires(const T& t) { t.write("x"); t.write(byte{1}); };

    template<class T>
    constexpr bool MutableCopyFrom = requires(T& t, io::buffer& b) { t.copy_from(b); };

    template<class T>
    constexpr bool MutableReadFull = requires(T& t, slice<byte> s) { t.read_full(s); };

    template<class T>
    constexpr bool MutableWriteText = requires(T& t) { t.write("x"); t.write(byte{1}); };

    // A stream of the program's that is its own state: its read and write
    // change the object, so they are not const
    struct OwnState
    : io::mixin::reader<OwnState>
    , io::mixin::writer<OwnState> {
    public:
        using families = sgcl::families<io::family::reader, io::family::writer>;

        using io::mixin::writer<OwnState>::write;

        expected<size_t, io::error> read(span<byte>) noexcept {
            return size_t(0);
        }

        expected<size_t, io::error> write(span<const byte> data) noexcept {
            written += data.size();
            return data.size();
        }

        size_t written = 0;
    };
}

// DESIGN 665: io's mixins give a handle (a connection, a response writer, a
// file: its read and write are const, moving the state, not the handle) their
// forms on a const handle too, and a stream that is its own state (a
// limit_reader, a type of the program's with mutable read and write) only on
// a mutable one. copy_from through a const connection and a const writer
TEST(NetFamilies_Tests, TheMixinsFormsOnAConstHandle) {
    EXPECT_TRUE(ConstCopyFrom<net::connection>);
    EXPECT_TRUE(ConstAsyncCopyFrom<net::connection>);
    EXPECT_TRUE(ConstCopyFrom<net::http::response_writer>);
    EXPECT_TRUE(ConstCopyFrom<io::file>);
    EXPECT_TRUE(ConstReadFull<io::file>);
    EXPECT_TRUE(ConstAsyncReadFull<io::file>);
    EXPECT_TRUE(ConstReadAll<io::file>);
    EXPECT_TRUE(ConstCopyTo<io::file>);
    EXPECT_TRUE(ConstWriteText<io::file>);
    EXPECT_TRUE(ConstCopyFrom<net::sftp::file>);
    EXPECT_TRUE(ConstReadFull<net::sftp::file>);
    EXPECT_FALSE(ConstReadFull<io::limit_reader>);
    EXPECT_TRUE(MutableReadFull<io::limit_reader>);
    EXPECT_FALSE(ConstCopyFrom<OwnState>);
    EXPECT_FALSE(ConstReadFull<OwnState>);
    EXPECT_FALSE(ConstWriteText<OwnState>);
    EXPECT_TRUE(MutableCopyFrom<OwnState>);
    EXPECT_TRUE(MutableReadFull<OwnState>);
    EXPECT_TRUE(MutableWriteText<OwnState>);

    // the program's stream still works through the mutable forms
    sgcl::tracked_ptr<OwnState> own = make_tracked<OwnState>();
    io::buffer in(string("abc"));
    auto copied = own->copy_from(in);
    ASSERT_TRUE(copied);
    EXPECT_EQ(*copied, 3u);
    EXPECT_EQ(own->written, 3u);

    // a const connection: copy_from where the form is there (a generic lambda,
    // so that the test also compiles where it is not, and fails)
    auto [a, b] = net::connection::in_memory();
    auto reader = async::spawn([](net::connection b) -> async::task<expected<string, io::error>> {
        co_return co_await b.async_read_all_text();
    }(b));
    const net::connection& held = a;
    io::buffer source(string("through a const handle"));
    int sent = [&](const auto& c) {
        if constexpr (requires { c.copy_from(source); }) {
            auto n = c.copy_from(source);
            return n ? int(*n) : -1;
        } else {
            return -2;
        }
    }(held);
    EXPECT_EQ(sent, 22);
    ASSERT_TRUE(a.close());
    auto got = reader.wait();
    ASSERT_TRUE(got);
    EXPECT_EQ(std::string(got->data(), got->size()), sent == 22 ? "through a const handle" : "");

    // a const response writer
    net::http::response_recorder rec;
    auto w = rec.writer();
    const net::http::response_writer& writer = w;
    io::buffer body(string("body"));
    int taken = [&](const auto& x) {
        if constexpr (requires { x.copy_from(body); }) {
            auto n = x.copy_from(body);
            return n ? int(*n) : -1;
        } else {
            return -2;
        }
    }(writer);
    EXPECT_EQ(taken, 4);
    EXPECT_EQ(std::string(rec.body().as_string_view()), taken == 4 ? "body" : "");
}

// ---------------------------------------------------------------- what the mixins carry
// set_deadline of a socket of datagrams: both directions at once; none again
TEST(NetFamilies_Tests, ADatagramSocketsDeadline) {
    auto u = net::udp::bind("127.0.0.1:0");
    ASSERT_TRUE(u);
    const time_point t = clock::now() + std::chrono::seconds(30);
    u->set_deadline(t);
    EXPECT_EQ(u->read_deadline(), t);
    EXPECT_EQ(u->write_deadline(), t);
    u->set_deadline(time_point());
    EXPECT_EQ(u->read_deadline(), time_point());
    EXPECT_EQ(u->write_deadline(), time_point());
    ASSERT_TRUE(u->close());
}

// empty() of a field map: a default-constructed one, one with a field, one
// emptied by erase, a query moved from
TEST(NetFamilies_Tests, AFieldMapsEmpty) {
    net::http::headers h;
    EXPECT_TRUE(h.empty());
    h.add("A", "1");
    EXPECT_FALSE(h.empty());
    h.erase("A");
    EXPECT_TRUE(h.empty());

    net::grpc::metadata m;
    EXPECT_TRUE(m.empty());
    m.add("a", "1");
    EXPECT_FALSE(m.empty());
    m.erase("a");
    EXPECT_TRUE(m.empty());

    net::query_params q;
    EXPECT_TRUE(q.empty());
    ASSERT_TRUE(q.add("a", "1"));
    EXPECT_FALSE(q.empty());
    net::query_params taken = std::move(q);
    EXPECT_FALSE(taken.empty());
    EXPECT_TRUE(q.empty());   // NOLINT(bugprone-use-after-move): a list moved from is empty
    taken.erase("a");
    EXPECT_TRUE(taken.empty());
}

// grpc's async_shutdown, which the family's shape asks for (shutdown() is
// the mixin's, waiting for it): a server with no calls in progress ends
// at once, its serve with server_closed
TEST(NetFamilies_Tests, AGrpcServersAsyncShutdown) {
    net::grpc::server s;
    auto l = net::tcp::listen("127.0.0.1:0");
    ASSERT_TRUE(l);
    auto serving = async::spawn(s.async_serve(*l));
    async::spawn(s.async_shutdown()).wait();
    auto r = serving.wait();
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), net::errc::server_closed);
    s.shutdown();   // a second time: nothing to wait for
}

// ---------------------------------------------------------------- every operation through the form a function takes (MIXINS.md §9)
// A function over a static family takes the full class and calls the
// contract's operations by name. Each below is compiled for every member
// (the addresses taken further down) and run on a minimal class of the
// test's own that has the line and the contract alone, so that a function
// written against the family calls nothing outside it; the members' own
// runs where a run is cheap follow.
namespace {
    io::error refused(const char* op) {
        return io::error(std::make_error_code(std::errc::operation_not_supported), op);
    }

    template<class T>
    requires sgcl::req::declares<T, net::family::transport>
    int transport_ops(const string& address) {
        int n = 0;
        n += bool(T::connect(address));
        n += bool(T::async_connect(address).wait());
        n += bool(T::listen(address));
        n += bool(T::async_listen(address).wait());
        return n;
    }

    int listener_ops(const sgcl::req::declares<net::family::listener> auto& l) {
        int n = l.is_closed() ? 1 : 0;
        (void)l.local_endpoint();
        n += bool(l.close());
        n += l.is_closed() ? 1 : 0;
        n += bool(l.accept());                    // a closed listener: the io::error
        n += bool(l.async_accept().wait());
        return n;
    }

    int datagram_ops(const sgcl::req::declares<net::family::datagram_socket> auto& u) {
        const time_point t = clock::now() + std::chrono::seconds(30);
        u.set_read_deadline(t);
        u.set_write_deadline(t);
        int n = (u.read_deadline() == t) + (u.write_deadline() == t);
        (void)u.local_endpoint();
        n += bool(u.close());
        n += u.is_closed() ? 1 : 0;
        vector<byte> buffer(4);
        n += bool(u.receive(span<byte>(buffer)));   // closed: the io::error
        n += bool(u.async_receive(buffer.as_slice()).wait());
        n += bool(u.send(span<const byte>(buffer)));
        n += bool(u.async_send(slice<const byte>(buffer.as_slice())).wait());
        (void)u.remote_endpoint();
        return n;
    }

    // serve until the task closes it: 1 a serve that ended well, 2 one
    // that ended with server_closed (Go's ErrServerClosed), 0 another error
    int server_ops(const sgcl::req::declares<net::family::server> auto& s, const string& address) {
        auto served = async::spawn(s.async_serve(address));
        async::sleep(20 * millisecond).wait();
        s.close();
        auto r = served.wait();
        return r ? 1 : r.error().code() == net::errc::server_closed ? 2 : 0;
    }

    string body_ops(const sgcl::req::declares<net::family::message_body> auto& m) {
        io::reader r = m.body();
        auto bytes = m.async_bytes().wait();
        auto text = m.async_text().wait();
        (void)r;
        return (bytes ? string("b") : bytes.error().message()) + "|" + (text ? *text : text.error().message());
    }

    string events_ops(const sgcl::req::declares<net::family::event_stream_reader> auto& e) {
        auto first = e.next();
        auto second = e.async_next().wait();
        (void)e.retry();
        return string(e.last_event_id()) + (first ? "+" : "-") + (second ? "+" : "-");
    }

    size_t fields_ops(sgcl::req::declares<net::family::field_map> auto& f) {
        f.add("a", "1");
        f.add("b", "2");
        f.set("a", "3");
        size_t n = f.contains("a") ? 1 : 0;
        (void)f.get("a");
        for (auto it = f.begin(); it != f.end(); ++it) {
            n += string((*it).first) == "b" ? 10 : 0;
            (void)string((*it).second);
        }
        f.erase("b");
        return n + 100 * f.size();
    }

    int caller_ops(const sgcl::req::declares<net::family::jsonrpc_caller> auto& c) {
        int n = 0;
        n += bool(c.async_call("m", json::array({json(1)})).wait());
        n += bool(c.async_notify("m", json()).wait());
        n += bool(c.async_batch(vector<net::jsonrpc::batch_entry>{net::jsonrpc::batch_entry{.method = "m"}}).wait());
        return n;
    }

    // The minimal classes: the line and the contract alone
    struct MinTransport {
        using families = sgcl::families<net::family::transport>;
        static expected<net::connection, io::error> connect(const string&) { return unexpected(refused("connect")); }
        static async::task<expected<net::connection, io::error>> async_connect(const string&) { co_return unexpected(refused("connect")); }
        static expected<net::listener, io::error> listen(const string&) { return unexpected(refused("listen")); }
        static async::task<expected<net::listener, io::error>> async_listen(const string&) { co_return unexpected(refused("listen")); }
    };

    struct MinConnection {
        int id = 0;
    };

    struct MinListener {
        using families = sgcl::families<net::family::listener>;
        tracked_ptr<std::atomic<bool>> closed = make_tracked<std::atomic<bool>>(false);
        expected<MinConnection, io::error> accept() const {
            if (*closed) {
                return unexpected(refused("accept"));
            }
            return MinConnection{1};
        }
        async::task<expected<MinConnection, io::error>> async_accept() const { co_return accept(); }
        expected<void, io::error> close() const { *closed = true; return {}; }
        bool is_closed() const { return *closed; }
        net::endpoint local_endpoint() const { return net::endpoint(); }
    };

    struct MinDatagram {
        using families = sgcl::families<net::family::datagram_socket>;
        tracked_ptr<std::array<time_point, 2>> deadlines = make_tracked<std::array<time_point, 2>>();
        expected<size_t, io::error> receive(span<byte>) const { return unexpected(refused("receive")); }
        async::task<expected<size_t, io::error>> async_receive(slice<byte> b) const { co_return receive(span<byte>(b)); }
        expected<size_t, io::error> send(span<const byte> b) const { return b.size(); }
        async::task<expected<size_t, io::error>> async_send(slice<const byte> b) const { co_return send(span<const byte>(b)); }
        expected<void, io::error> close() const { return {}; }
        bool is_closed() const { return true; }
        net::endpoint local_endpoint() const { return net::endpoint(); }
        net::endpoint remote_endpoint() const { return net::endpoint(); }
        void set_read_deadline(time_point t) const { (*deadlines)[0] = t; }
        void set_write_deadline(time_point t) const { (*deadlines)[1] = t; }
        time_point read_deadline() const { return (*deadlines)[0]; }
        time_point write_deadline() const { return (*deadlines)[1]; }
    };

    struct MinServer {
        using families = sgcl::families<net::family::server>;
        tracked_ptr<async::event> stop = make_tracked<async::event>();
        async::task<expected<void, io::error>> async_serve(const string&) const {
            co_await *stop;
            co_return expected<void, io::error>();
        }
        void close() const { stop->set(); }
    };

    struct MinBody {
        using families = sgcl::families<net::family::message_body>;
        io::reader body() const { return io::reader(io::buffer(sgcl::string("body"))); }
        async::task<expected<vector<byte>, io::error>> async_bytes() const { co_return vector<byte>(4); }
        async::task<expected<string, io::error>> async_text() const { co_return string("body"); }
    };

    // the two shapes of a reader of events: a stream that ends, a source that reconnects
    struct MinEndingEvents {
        using families = sgcl::families<net::family::event_stream_reader>;
        expected<optional<net::http::event>, io::error> next() const { return optional<net::http::event>(); }
        async::task<expected<optional<net::http::event>, io::error>> async_next() const { co_return next(); }
        string last_event_id() const { return "e"; }
        optional<duration> retry() const { return nullopt; }
    };

    struct MinSourceEvents {
        using families = sgcl::families<net::family::event_stream_reader>;
        expected<net::http::event, io::error> next() const { return net::http::event{}; }
        async::task<expected<net::http::event, io::error>> async_next() const { co_return next(); }
        string last_event_id() const { return "s"; }
        duration retry() const { return 3 * second; }
    };

    struct MinFields {
        using families = sgcl::families<net::family::field_map>;
        vector<pair<string, string>> list;
        optional<string> get(string_view n) const {
            for (const auto& f : list) {
                if (f.first == n) {
                    return f.second;
                }
            }
            return nullopt;
        }
        bool contains(string_view n) const { return bool(get(n)); }
        void set(const string& n, const string& v) { erase(n); add(n, v); }
        void add(const string& n, const string& v) { list.push_back({n, v}); }
        void erase(string_view n) {
            vector<pair<string, string>> kept;
            for (const auto& f : list) {
                if (f.first != n) {
                    kept.push_back(f);
                }
            }
            list = kept;
        }
        size_t size() const { return list.size(); }
        auto begin() const { return list.begin(); }
        auto end() const { return list.end(); }
    };

    // MinFields with the lookups of before the views: by a const string&
    struct StringKeyedFields {
        using families = sgcl::families<net::family::field_map>;
        vector<pair<string, string>> list;
        optional<string> get(const string&) const { return nullopt; }
        bool contains(const string&) const { return false; }
        void set(const string& n, const string& v) { add(n, v); }
        void add(const string& n, const string& v) { list.push_back({n, v}); }
        void erase(const string&) {}
        size_t size() const { return list.size(); }
        auto begin() const { return list.begin(); }
        auto end() const { return list.end(); }
    };

    struct MinCaller {
        using families = sgcl::families<net::family::jsonrpc_caller>;
        async::task<expected<json, io::error>> async_call(const string&, const json& p) const { co_return p; }
        async::task<expected<void, io::error>> async_notify(const string&, const json&) const { co_return expected<void, io::error>(); }
        async::task<expected<vector<expected<json, io::error>>, io::error>> async_batch(const vector<net::jsonrpc::batch_entry>& e) const {
            co_return vector<expected<json, io::error>>(e.size(), expected<json, io::error>(json()));
        }
    };
}

static_assert(sgcl::req::declares<MinTransport, net::family::transport>);
static_assert(sgcl::req::declares<MinListener, net::family::listener>);
static_assert(sgcl::req::declares<MinDatagram, net::family::datagram_socket>);
static_assert(sgcl::req::declares<MinServer, net::family::server>);
static_assert(sgcl::req::declares<MinBody, net::family::message_body>);
static_assert(sgcl::req::declares<MinEndingEvents, net::family::event_stream_reader>);
static_assert(sgcl::req::declares<MinSourceEvents, net::family::event_stream_reader>);
static_assert(sgcl::req::declares<MinFields, net::family::field_map>);
// the lookups read a view (DESIGN 973): a class whose get, contains or erase
// takes a const string& meets the contract no more (a view converts to a
// string only explicitly, DESIGN 985), whatever its line says
static_assert(!net::family::field_map::contract<StringKeyedFields> && !sgcl::req::declares<StringKeyedFields, net::family::field_map>);
static_assert(sgcl::req::declares<MinCaller, net::family::jsonrpc_caller>);

// every function compiled for every member (the forms the library's classes take)
[[maybe_unused]] static constexpr auto every_member_compiles = std::make_tuple(
    &transport_ops<net::tcp>, &transport_ops<net::unix_domain>,
    &listener_ops<net::listener>, &listener_ops<net::dtls::listener>,
    &datagram_ops<net::udp::socket>, &datagram_ops<net::dtls::connection>,
    &server_ops<net::dns::name_server>, &server_ops<net::grpc::server>, &server_ops<net::http::server>, &server_ops<net::imap::server>,
    &server_ops<net::mqtt::broker>, &server_ops<net::ntp::server>, &server_ops<net::pop3::server>, &server_ops<net::smtp::server>,
    &server_ops<net::snmp::agent>, &server_ops<net::socks5::server>, &server_ops<net::ssh::server>,
    &body_ops<net::http::request>, &body_ops<net::http::response>, &body_ops<net::s3::object>,
    &events_ops<net::http::event_reader>, &events_ops<net::http::event_source>,
    &fields_ops<net::http::headers>, &fields_ops<net::grpc::metadata>, &fields_ops<net::query_params>,
    &caller_ops<net::jsonrpc::client>, &caller_ops<net::jsonrpc::peer>);

// the handles among the members join the atomic protocol (atomic<H>, atomic_ref<H>)
static_assert(sgcl::req::handle<net::udp::socket> && sgcl::req::handle<net::dtls::connection>);
static_assert(sgcl::req::handle<net::listener> && sgcl::req::handle<net::dtls::listener>);
static_assert(sgcl::req::handle<net::grpc::server>);
static_assert(sgcl::req::handle<net::jsonrpc::client> && sgcl::req::handle<net::jsonrpc::peer>);
static_assert(sgcl::req::handle<net::http::event_reader> && sgcl::req::handle<net::http::event_source>);
static_assert(sgcl::req::handle<net::s3::object>);
static_assert(sgcl::req::handle<net::imap::memory_backend> && sgcl::req::handle<net::imap::maildir_backend>);
// the messaging and RPC clients (DESIGN 1017 D4); on b47e0c8d2 none of these held
static_assert(sgcl::req::handle<net::amqp::client> && sgcl::req::handle<net::amqp::channel>);
static_assert(sgcl::req::handle<net::nats::client> && sgcl::req::handle<net::mqtt::client>);
static_assert(sgcl::req::handle<net::ldap::client> && sgcl::req::handle<net::grpc::channel>);
static_assert(sgcl::req::handle<net::snmp::client> && sgcl::req::handle<net::snmp::trap_receiver>);

namespace {
    struct GrpcHolder {
        net::grpc::channel ch;
    };
}

// A cycle through the one callback these handles keep (DoD 10, DESIGN 1017
// D4): the program's object holds a grpc channel whose credentials hook
// holds the object back. Nothing of either survives a collection. The other
// handles of D4 (amqp, nats, mqtt, ldap, snmp) keep no callback of the
// program: their states cannot reach back to it
TEST(NetFamilies_Tests, AGrpcChannelWhoseCredentialsHoldItsHolderIsCollected) {
    weak_ptr<GrpcHolder> holder_gone;
    off_frame([&] {
        tracked_ptr<GrpcHolder> holder = make_tracked<GrpcHolder>();
        net::grpc::channel::options o;
        o.credentials = [holder]() -> async::task<expected<crypto::secret_text, net::grpc::error>> {
            co_return crypto::secret_text();
        };
        holder->ch = net::grpc::channel("http://127.0.0.1:1", o);
        EXPECT_TRUE(bool(holder->ch));
        holder_gone = holder;
    });
    collector::force_collect(true);
    EXPECT_TRUE(holder_gone.expired());
}

TEST(NetFamilies_Tests, EveryOperationOnTheMinimalClasses) {
    EXPECT_EQ(transport_ops<MinTransport>("x"), 0);
    EXPECT_EQ(listener_ops(MinListener()), 2);   // closed after close(), the accepts refused
    EXPECT_EQ(datagram_ops(MinDatagram()), 6);   // the deadlines, close, closed, the two sends
    EXPECT_EQ(server_ops(MinServer(), ":0"), 1);
    EXPECT_EQ(body_ops(MinBody()), "b|body");
    EXPECT_EQ(events_ops(MinEndingEvents()), "e++");
    EXPECT_EQ(events_ops(MinSourceEvents()), "s++");
    MinFields f;
    EXPECT_EQ(fields_ops(f), 111u);
    EXPECT_EQ(caller_ops(MinCaller()), 3);
}

TEST(NetFamilies_Tests, EveryOperationOnTheMembers) {
    // transport: a listener on loopback, then a connection to it
    {
        auto l = net::tcp::listen("127.0.0.1:0");
        ASSERT_TRUE(l);
        const string at = l->local_endpoint().to_string();
        EXPECT_EQ(transport_ops<net::tcp>(at), 2);   // the two connects; the second listen on the port refused
        EXPECT_EQ(listener_ops(*l), 2);              // closed after close(), the accepts refused
    }
    // a socket of datagrams, closed half way
    {
        auto u = net::udp::bind("127.0.0.1:0");
        ASSERT_TRUE(u);
        EXPECT_EQ(datagram_ops(*u), 4);   // the two deadlines, close, closed; nothing sent or received on a closed socket
    }
    // a server: served until closed
    {
        net::http::server s;
        EXPECT_EQ(server_ops(s, "127.0.0.1:0"), 2);   // closed: server_closed
    }
    // the field maps
    {
        net::http::headers h;
        net::grpc::metadata m;
        net::query_params q;
        EXPECT_EQ(fields_ops(h), 111u);
        EXPECT_EQ(fields_ops(m), 111u);
        EXPECT_EQ(fields_ops(q), 111u);
    }
    // a reader of events over a stream that ends
    {
        tracked_ptr b = make_tracked<io::buffer>(sgcl::string("id: 7\ndata: a\n\n"));
        net::http::event_reader r{io::reader(b)};
        EXPECT_EQ(events_ops(r), "7++");   // the event, then the end (an expected holding none)
    }
}

// The closed lists of net's protocols that sign (DESIGN 647, 788): TLS, DKIM,
// ACME and SSH take the full class of a signing key with the kinds they
// write an algorithm for; every listed kind passes, another kind of the
// module and a program's member of crypto::family::signer do not compile
// (ssh::private_key::from_key's run: tests/net/ssh/units.cpp)
namespace {
    struct ProgramSigner {
        using families = sgcl::families<crypto::family::signer>;
        vector<byte> sign(span<const byte> message) const;
    };

    template<class K>
    constexpr bool tls_takes = requires(const crypto::x509::chain& c, const K& k) { net::tls::identity::from_key(c, k); };

    template<class K>
    constexpr bool dkim_takes = requires(const string& d, const K& k) { net::dkim::signer::from_key(d, d, k); };

    template<class K>
    constexpr bool acme_takes = requires(const K& k) { net::acme::account_key::from_key(k); };

    template<class K>
    constexpr bool ssh_takes = requires(const K& k) { net::ssh::private_key::from_key(k); };

    static_assert(req::declares<ProgramSigner, crypto::family::signer>);
    static_assert(!tls_takes<ProgramSigner> && !dkim_takes<ProgramSigner> && !acme_takes<ProgramSigner> && !ssh_takes<ProgramSigner>);
    static_assert(tls_takes<crypto::ed25519::private_key> && tls_takes<crypto::ed448::private_key> && tls_takes<crypto::p256::private_key>
                  && tls_takes<crypto::p384::private_key> && tls_takes<crypto::p521::private_key> && tls_takes<crypto::rsa::private_key>
                  && tls_takes<crypto::pkcs11::private_key>);
    static_assert(!tls_takes<crypto::x25519::private_key> && !tls_takes<crypto::mldsa44::private_key> && !tls_takes<crypto::p256::ecdh_key>
                  && !tls_takes<net::ssh::private_key>);
    static_assert(dkim_takes<crypto::rsa::private_key> && dkim_takes<crypto::ed25519::private_key> && dkim_takes<crypto::pkcs11::private_key>);
    static_assert(!dkim_takes<crypto::p256::private_key> && !dkim_takes<crypto::ed448::private_key> && !dkim_takes<net::ssh::private_key>);
    static_assert(acme_takes<crypto::p256::private_key> && acme_takes<crypto::p384::private_key> && acme_takes<crypto::ed25519::private_key>
                  && acme_takes<crypto::rsa::private_key>);
    static_assert(!acme_takes<crypto::p521::private_key> && !acme_takes<crypto::pkcs11::private_key> && !acme_takes<crypto::ed448::private_key>);
    static_assert(ssh_takes<crypto::ed25519::private_key> && ssh_takes<crypto::p256::private_key> && ssh_takes<crypto::p384::private_key>
                  && ssh_takes<crypto::p521::private_key> && ssh_takes<crypto::rsa::private_key>);
    static_assert(!ssh_takes<crypto::pkcs11::private_key> && !ssh_takes<crypto::ed448::private_key>);
}
