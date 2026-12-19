//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The handles of the messaging and RPC modules on an empty handle (DESIGN
// 777, 782, 1017 C3): amqp's client, channel and consumer, nats's client and
// subscription, ldap's client, jsonrpc's client and peer, grpc's channel,
// client_call and context, snmp's client and trap_receiver. A handle made by
// the default constructor, a copy of one, or one moved from (a move copies
// the word: the same empty handle): operator bool is false and == compares;
// every other operation throws std::logic_error("sgcl::net::<module>::<type>:
// an operation on an empty handle (default-constructed)") at the call, an
// async form before a task is made. On b47e0c8d2 each of them but mqtt's
// ended in SIGSEGV (a null state read; the module review's probe P2).
#include <tests/types.h>
#include <sgcl/net/amqp/client.h>
#include <sgcl/net/grpc/channel.h>
#include <sgcl/net/grpc/server.h>
#include <sgcl/net/jsonrpc/client.h>
#include <sgcl/net/jsonrpc/peer.h>
#include <sgcl/net/ldap/client.h>
#include <sgcl/net/nats/client.h>
#include <sgcl/net/snmp/client.h>
#include <sgcl/net/snmp/notification.h>

#include <gtest/gtest.h>

#include <stdexcept>
#include <string>
#include <utility>

using namespace sgcl;

namespace {
    std::string empty_message(const char* type) {
        return std::string("sgcl::net::") + type + ": an operation on an empty handle (default-constructed)";
    }

    template<class F>
    std::string thrown(F&& f) {
        try {
            (void)f();
        } catch (const std::logic_error& e) {
            return e.what();
        }
        return {};
    }

    // The empty handle, a copy of it and one moved from: every form f
    // runs on each throws the type's logic_error with its message
    template<class H, class F>
    void expect_every_form(const char* type, F&& f) {
        const H none;
        const H copy = none;
        H source;
        const H moved = std::move(source);
        EXPECT_FALSE(none);
        EXPECT_FALSE(copy);
        EXPECT_FALSE(moved);
        EXPECT_FALSE(source);   // a move copies the word: still the same (empty) handle
        for (const H* h : {&none, &copy, &moved}) {
            f(*h, [type](auto&& call) { EXPECT_EQ(thrown(call), empty_message(type)); });
        }
    }

    template<class H>
    void expect_equal_empties() {
        const H a;
        const H b = a;
        EXPECT_TRUE(a == b);
        EXPECT_TRUE(a == H());
    }

    using bytes = vector<byte>;
}

// noexcept goes where an empty handle throws; operator bool and == keep it
static_assert(!noexcept(std::declval<const net::amqp::client&>().async_close()));
static_assert(!noexcept(std::declval<const net::amqp::channel&>().id()));
static_assert(!noexcept(std::declval<const net::amqp::consumer&>().async_receive()));
static_assert(!noexcept(std::declval<const net::nats::client&>().close()));
static_assert(!noexcept(std::declval<const net::nats::subscription&>().dropped()));
static_assert(!noexcept(std::declval<const net::ldap::client&>().is_tls()));
static_assert(!noexcept(std::declval<const net::jsonrpc::client&>().async_call(string("m"))));
static_assert(!noexcept(std::declval<const net::jsonrpc::peer&>().close()));
static_assert(!noexcept(std::declval<const net::grpc::context&>().method()));
static_assert(!noexcept(std::declval<const net::snmp::client&>().close()));
static_assert(!noexcept(std::declval<const net::snmp::trap_receiver&>().dropped()));
static_assert(noexcept(bool(std::declval<const net::ldap::client&>())));
static_assert(noexcept(std::declval<const net::nats::client&>() == std::declval<const net::nats::client&>()));
// the shapes of close() (DESIGN 1021): a client of a peer reports, a server does not
static_assert(std::same_as<decltype(std::declval<const net::amqp::client&>().close()), expected<void, io::error>>);
static_assert(std::same_as<decltype(std::declval<const net::snmp::trap_receiver&>().close()), void>);
static_assert(std::same_as<decltype(std::declval<const net::grpc::channel&>().close()), void>);

TEST(NetMessagingEmptyHandles_Tests, AnEmptyAmqpClientThrowsLogicError) {
    expect_equal_empties<net::amqp::client>();
    expect_every_form<net::amqp::client>("amqp::client", [](const net::amqp::client& c, auto expect) {
        expect([&] { return c.open_channel(); });
        expect([&] { return c.async_open_channel(); });
        expect([&] { return c.blocked(); });
        expect([&] { return c.close(); });
        expect([&] { return c.async_close(); });
    });
}

TEST(NetMessagingEmptyHandles_Tests, AnEmptyAmqpChannelThrowsLogicError) {
    expect_equal_empties<net::amqp::channel>();
    expect_every_form<net::amqp::channel>("amqp::channel", [](const net::amqp::channel& ch, auto expect) {
        expect([&] { return ch.declare_exchange("x"); });
        expect([&] { return ch.async_declare_exchange("x"); });
        expect([&] { return ch.delete_exchange("x"); });
        expect([&] { return ch.async_delete_exchange("x"); });
        expect([&] { return ch.declare_queue("q"); });
        expect([&] { return ch.async_declare_queue("q"); });
        expect([&] { return ch.bind_queue("q", "x", "k"); });
        expect([&] { return ch.async_bind_queue("q", "x", "k"); });
        expect([&] { return ch.unbind_queue("q", "x", "k"); });
        expect([&] { return ch.async_unbind_queue("q", "x", "k"); });
        expect([&] { return ch.purge_queue("q"); });
        expect([&] { return ch.async_purge_queue("q"); });
        expect([&] { return ch.delete_queue("q"); });
        expect([&] { return ch.async_delete_queue("q"); });
        expect([&] { return ch.qos(1); });
        expect([&] { return ch.async_qos(1); });
        expect([&] { return ch.confirm(); });
        expect([&] { return ch.async_confirm(); });
        expect([&] { return ch.publish("", "q", "body"); });
        expect([&] { return ch.async_publish("", "q", "body"); });
        expect([&] { return ch.consume("q"); });
        expect([&] { return ch.async_consume("q"); });
        expect([&] { return ch.get("q"); });
        expect([&] { return ch.async_get("q"); });
        expect([&] { return ch.ack(1); });
        expect([&] { return ch.async_ack(1); });
        expect([&] { return ch.nack(1); });
        expect([&] { return ch.async_nack(1); });
        expect([&] { return ch.reject(1); });
        expect([&] { return ch.async_reject(1); });
        expect([&] { return ch.receive_returned(); });
        expect([&] { return ch.async_receive_returned(); });
        expect([&] { return ch.try_receive_returned(); });
        expect([&] { return ch.close(); });
        expect([&] { return ch.async_close(); });
        expect([&] { return ch.id(); });
    });
}

TEST(NetMessagingEmptyHandles_Tests, AnEmptyAmqpConsumerThrowsLogicError) {
    expect_equal_empties<net::amqp::consumer>();
    expect_every_form<net::amqp::consumer>("amqp::consumer", [](const net::amqp::consumer& c, auto expect) {
        expect([&] { return c.receive(); });
        expect([&] { return c.async_receive(); });
        expect([&] { return c.try_receive(); });
        expect([&] { return c.tag(); });
        expect([&] { return c.cancel(); });
        expect([&] { return c.async_cancel(); });
    });
}

TEST(NetMessagingEmptyHandles_Tests, AnEmptyNatsClientThrowsLogicError) {
    expect_equal_empties<net::nats::client>();
    expect_every_form<net::nats::client>("nats::client", [](const net::nats::client& c, auto expect) {
        const net::nats::message m("a.b", "data");
        expect([&] { return c.publish("a.b", "data"); });
        expect([&] { return c.async_publish("a.b", "data"); });
        expect([&] { return c.publish(m); });
        expect([&] { return c.async_publish(m); });
        expect([&] { return c.subscribe("a.b"); });
        expect([&] { return c.async_subscribe("a.b"); });
        expect([&] { return c.request("a.b", "data"); });
        expect([&] { return c.async_request("a.b", "data"); });
        expect([&] { return c.request(m); });
        expect([&] { return c.async_request(m); });
        expect([&] { return c.respond(m, "data"); });
        expect([&] { return c.async_respond(m, "data"); });   // a message without a reply subject: the empty client first
        expect([&] { return c.flush(); });
        expect([&] { return c.async_flush(); });
        expect([&] { return c.drain(); });
        expect([&] { return c.async_drain(); });
        expect([&] { return c.close(); });
        expect([&] { return c.server_id(); });
        expect([&] { return c.max_payload(); });
    });
}

TEST(NetMessagingEmptyHandles_Tests, AnEmptyNatsSubscriptionThrowsLogicError) {
    expect_equal_empties<net::nats::subscription>();
    expect_every_form<net::nats::subscription>("nats::subscription", [](const net::nats::subscription& s, auto expect) {
        expect([&] { return s.receive(); });
        expect([&] { return s.async_receive(); });
        expect([&] { return s.try_receive(); });
        expect([&] { return s.subject(); });
        expect([&] { return s.queue_group(); });
        expect([&] { return s.dropped(); });
        expect([&] { return s.unsubscribe(); });
        expect([&] { return s.async_unsubscribe(); });
    });
}

TEST(NetMessagingEmptyHandles_Tests, AnEmptyLdapClientThrowsLogicError) {
    expect_equal_empties<net::ldap::client>();
    expect_every_form<net::ldap::client>("ldap::client", [](const net::ldap::client& c, auto expect) {
        expect([&] { return c.bind("cn=a", "pw"); });
        expect([&] { return c.async_bind("cn=a", crypto::secret_text("pw")); });
        expect([&] { return c.bind("cn=a", ""); });   // an unauthenticated bind: the empty client first
        expect([&] { return c.bind_plain("u", "pw"); });
        expect([&] { return c.async_bind_plain("u", crypto::secret_text("pw")); });
        expect([&] { return c.bind_external(); });
        expect([&] { return c.async_bind_external(); });
        expect([&] { return c.who_am_i(); });
        expect([&] { return c.async_who_am_i(); });
        expect([&] { return c.start_tls(); });
        expect([&] { return c.async_start_tls(); });
        expect([&] { return c.search(net::ldap::search_request{}); });
        expect([&] { return c.async_search(net::ldap::search_request{}); });
        expect([&] { return c.search("dc=x", "(cn=*)"); });
        expect([&] { return c.async_search("dc=x", "(cn=*)"); });
        expect([&] { return c.add(net::ldap::entry{}); });
        expect([&] { return c.async_add(net::ldap::entry{}); });
        expect([&] { return c.modify("cn=a", {}); });
        expect([&] { return c.async_modify("cn=a", {}); });
        expect([&] { return c.remove("cn=a"); });
        expect([&] { return c.async_remove("cn=a"); });
        expect([&] { return c.rename("cn=a", "cn=b"); });
        expect([&] { return c.async_rename("cn=a", "cn=b"); });
        expect([&] { return c.compare("cn=a", "cn", "a"); });
        expect([&] { return c.async_compare("cn=a", "cn", "a"); });
        expect([&] { return c.extended("1.2.3"); });
        expect([&] { return c.async_extended("1.2.3"); });
        expect([&] { return c.unbind(); });
        expect([&] { return c.async_unbind(); });
        expect([&] { return c.close(); });
        expect([&] { return c.is_tls(); });
    });
}

TEST(NetMessagingEmptyHandles_Tests, AnEmptyJsonrpcClientThrowsLogicError) {
    expect_equal_empties<net::jsonrpc::client>();
    expect_every_form<net::jsonrpc::client>("jsonrpc::client", [](const net::jsonrpc::client& c, auto expect) {
        expect([&] { return c.call("m"); });
        expect([&] { return c.async_call("m"); });
        expect([&] { return c.notify("m"); });
        expect([&] { return c.async_notify("m"); });
        expect([&] { return c.batch({{"m"}}); });
        expect([&] { return c.async_batch({{"m"}}); });
        expect([&] { return c.batch({}); });   // an empty batch: the empty client first
    });
}

TEST(NetMessagingEmptyHandles_Tests, AnEmptyJsonrpcPeerThrowsLogicError) {
    expect_equal_empties<net::jsonrpc::peer>();
    expect_every_form<net::jsonrpc::peer>("jsonrpc::peer", [](const net::jsonrpc::peer& p, auto expect) {
        expect([&] { return p.call("m"); });
        expect([&] { return p.async_call("m"); });
        expect([&] { return p.notify("m"); });
        expect([&] { return p.async_notify("m"); });
        expect([&] { return p.batch({{"m"}}); });
        expect([&] { return p.async_batch({{"m"}}); });
        expect([&] { return p.wait(); });
        expect([&] { return p.async_wait(); });
        expect([&] { return p.close(); });
    });
}

TEST(NetMessagingEmptyHandles_Tests, AnEmptyGrpcChannelThrowsLogicError) {
    expect_equal_empties<net::grpc::channel>();
    expect_every_form<net::grpc::channel>("grpc::channel", [](const net::grpc::channel& ch, auto expect) {
        const bytes request;
        expect([&] { return ch.call<bytes, bytes>("/a.B/C", request); });
        expect([&] { return ch.async_call<bytes, bytes>("/a.B/C", request); });
        expect([&] { return ch.server_stream<bytes, bytes>("/a.B/C", request); });
        expect([&] { return ch.client_stream<bytes, bytes>("/a.B/C"); });
        expect([&] { return ch.bidi_stream<bytes, bytes>("/a.B/C"); });
        expect([&] {
            ch.close();
            return 0;
        });
    });
}

TEST(NetMessagingEmptyHandles_Tests, AnEmptyGrpcClientCallThrowsLogicError) {
    using call = net::grpc::client_call<bytes, bytes>;
    expect_every_form<call>("grpc::client_call", [](const call& c, auto expect) {
        expect([&] { return c.requests(); });
        expect([&] { return c.responses(); });
        expect([&] { return c.header(); });
        expect([&] { return c.async_header(); });
        expect([&] { return c.finish(); });
        expect([&] { return c.async_finish(); });
        expect([&] { return c.response(); });
        expect([&] { return c.async_response(); });
        expect([&] { return c.trailer(); });
        expect([&] {
            c.cancel();
            return 0;
        });
    });
}

TEST(NetMessagingEmptyHandles_Tests, AnEmptyGrpcContextThrowsLogicError) {
    expect_every_form<net::grpc::context>("grpc::context", [](const net::grpc::context& ctx, auto expect) {
        expect([&] { return ctx.method(); });
        expect([&] { return ctx.metadata(); });
        expect([&] { return ctx.stop(); });
        expect([&] { return ctx.deadline(); });
        expect([&] { return ctx.peer(); });
        expect([&] { return ctx.request(); });
        expect([&] {
            ctx.set_header(net::grpc::metadata());
            return 0;
        });
        expect([&] {
            ctx.set_trailer(net::grpc::metadata());
            return 0;
        });
        expect([&] {
            ctx.set_compress(true);
            return 0;
        });
    });
}

TEST(NetMessagingEmptyHandles_Tests, AnEmptySnmpClientThrowsLogicError) {
    expect_equal_empties<net::snmp::client>();
    expect_every_form<net::snmp::client>("snmp::client", [](const net::snmp::client& c, auto expect) {
        const net::snmp::oid name("1.3.6.1.2.1.1.1.0");
        const vector<net::snmp::oid> names{name};
        expect([&] { return c.get(name); });
        expect([&] { return c.async_get(name); });
        expect([&] { return c.get(names); });
        expect([&] { return c.async_get(names); });
        expect([&] { return c.get_next(names); });
        expect([&] { return c.async_get_next(names); });
        expect([&] { return c.get_bulk(names, 0, 10); });
        expect([&] { return c.async_get_bulk(names, 0, 10); });
        expect([&] { return c.walk(name); });
        expect([&] { return c.async_walk(name); });
        expect([&] { return c.walk(name, [](const net::snmp::variable&) { return true; }); });
        expect([&] { return c.async_walk(name, [](const net::snmp::variable&) { return true; }); });
        expect([&] { return c.set({}); });
        expect([&] { return c.async_set({}); });
        expect([&] { return c.close(); });
        expect([&] { return c.agent(); });
        expect([&] { return c.engine_id(); });
    });
}

TEST(NetMessagingEmptyHandles_Tests, AnEmptySnmpTrapReceiverThrowsLogicError) {
    expect_equal_empties<net::snmp::trap_receiver>();
    expect_every_form<net::snmp::trap_receiver>("snmp::trap_receiver", [](const net::snmp::trap_receiver& r, auto expect) {
        expect([&] { return r.receive(); });
        expect([&] { return r.async_receive(); });
        expect([&] {
            r.close();
            return 0;
        });
        expect([&] { return r.local_endpoint(); });
        expect([&] { return r.dropped(); });
        expect([&] { return r.engine_id(); });
    });
}
