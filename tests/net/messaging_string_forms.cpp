//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The text forms of the messaging and RPC modules (amqp, nats, mqtt,
// jsonrpc, ldap, webdav, snmp, the dns server, grpc; DESIGN 962, 990; the
// payloads of amqp, nats and mqtt are bytes since DESIGN 1037,
// tests/net/messaging_payload_bytes.cpp): what
// only reads its text takes a string_view, so every text a caller holds
// passes as it is — a literal, a pointer, a std::string, a view, a string, a
// piece of one, a text of the program's with a view — and a text built per
// call (a document node, a class with as_string() alone) passes through its
// as_string(), spelled at the call. What keeps its text (a message's topic
// or subject, a field, a method's name, a URL a client keeps, the
// synchronous entries over a coroutine that takes its text by value, an
// error's description) stays const string&, which takes every text but a
// std::string_view, whose copy is spelled at the call, string(sv) (DESIGN
// 985). ldap's escapes keep const string& too: a value with nothing to
// escape is given back as the same object. The project's arc,
// encoding::sgcl_arc, is the arc of the enterprise number SNMP's engine ids
// carry (DESIGN 983).
#include <sgcl/async.h>
#include <sgcl/core/mixin/text.h>
#include <sgcl/encoding/asn1.h>
#include <sgcl/encoding/json.h>
#include <sgcl/net/amqp.h>
#include <sgcl/net/dns_server.h>
#include <sgcl/net/grpc.h>
#include <sgcl/net/jsonrpc.h>
#include <sgcl/net/ldap.h>
#include <sgcl/net/mqtt.h>
#include <sgcl/net/nats.h>
#include <sgcl/net/snmp.h>
#include <sgcl/net/webdav.h>
#include <src/net/snmp/detail/notification.h>
#include <tests/common/text_kinds.h>
#include <tests/expected_access.h>
#include <tests/types.h>

#include <cstddef>
#include <string>
#include <string_view>
#include <type_traits>

namespace {
    namespace amqp = sgcl::net::amqp;
    using dns = sgcl::net::dns;
    namespace grpc = sgcl::net::grpc;
    namespace http = sgcl::net::http;
    namespace jsonrpc = sgcl::net::jsonrpc;
    namespace ldap = sgcl::net::ldap;
    namespace mqtt = sgcl::net::mqtt;
    namespace nats = sgcl::net::nats;
    namespace snmp = sgcl::net::snmp;
    namespace webdav = sgcl::net::webdav;

    struct Viewed : mixin::text<Viewed> {   // a text of the program's with a view
        using families = sgcl::families<family::text>;
        char chars[16] = "Mail";
        string_view as_string_view() const noexcept { return chars; }
    };

    struct Built : mixin::text<Built> {   // a text built per call: no view
        using families = sgcl::families<family::text>;
        string as_string() const { return string("Mail"); }
    };

    // ---- the forms that only read their text: every text, nothing built ----
    template<class A>
    concept ReadsMessaging = requires(const amqp::table& t, const nats::message& n, const A& a) {
        amqp::find(t, a);
        n.header(a);
    };   // the payloads of amqp, nats and mqtt are bytes: tests/net/messaging_payload_bytes.cpp (DESIGN 1037)

    template<class A>
    concept ReadsDirectory = requires(jsonrpc::methods& m, const ldap::entry& e, const webdav::client& w, const A& a) {
        m.remove(a);
        e.get(a); e.get_all(a);
        webdav::client(a); webdav::client(a, webdav::client_options()); webdav::client(a, http::client());
        webdav::server(a); webdav::server(a, webdav::server_options());
        snmp::value::text(a);
    };

    template<class A>
    concept ReadsDns = requires(const dns::blocklist& b, const dns::name_server& ns, const dns::zone& z, const vector<dns::record>& records, const A& a) {
        dns::blocklist::parse(a); dns::blocklist::load(a); b.contains(a); b.match(a);
        ns.erase_zone(a); ns.find_zone(a); ns.flush_cache(a);
        dns::zone(a, records); dns::zone::parse(a); dns::zone::parse(a, a); dns::zone::load(a); dns::zone::load(a, a);
        z.find(a, dns::type::a);
    };

    template<class A>
    concept ReadsMetadata = requires(grpc::metadata& m, const grpc::metadata& c, const A& a) {
        c.get(a); c.get_all(a); c.binary(a); c.contains(a); m.erase(a);   // the lookups; the keys of add, set, add_binary, set_binary kept
    };

    template<template<class> class C>
    constexpr bool every_text = C<const char*>::value && C<char*>::value && C<char[8]>::value && C<std::string>::value
                             && C<std::string_view>::value && C<string>::value && C<string_slice>::value && C<Viewed>::value;

    template<template<class> class C>
    constexpr bool nothing_built = !C<Built>::value && !C<encoding::json>::value && !C<int*>::value;

    template<class A> struct RM { static constexpr bool value = ReadsMessaging<A>; };
    template<class A> struct RD { static constexpr bool value = ReadsDirectory<A>; };
    template<class A> struct RN { static constexpr bool value = ReadsDns<A>; };
    template<class A> struct RG { static constexpr bool value = ReadsMetadata<A>; };

    // ---- the forms that keep their text: const string& ----
    template<class A>
    concept KeepsText = requires(const amqp::channel& ch, const nats::client& nc, const mqtt::client& mc, jsonrpc::methods& m, const ldap::client& lc,
                                 const webdav::client& w, const snmp::agent& ag, const dns::name_server& ns, const grpc::server& gs, grpc::metadata& md, const A& a) {
        amqp::field(a); ch.publish(a, a, "b"); ch.declare_queue(a); ch.consume(a);                        // kept in the field; the coroutines' texts
        nats::message(a, "d"); nc.publish(a, "d"); nc.subscribe(a); nc.request(a, "d");                   // kept in the message; the coroutine's
        mqtt::message(a, "p"); mc.publish(a, "p"); mc.subscribe(a); mc.unsubscribe(a);                    // the topic kept; the filters the tasks'
        m.add(a, [](const encoding::json&) -> expected<encoding::json, jsonrpc::error> { return encoding::json(); });   // the name a key of the table
        m.handle(a); jsonrpc::client(a); jsonrpc::error(1, a);                                             // the coroutine's text; the URL; the message
        ldap::dn_escape(a); ldap::filter_escape(a);                                                       // the same object when nothing is escaped
        lc.search(a, a); lc.remove(a); lc.bind(a, "secret");                                              // the coroutines' texts
        w.list(a); w.read(a); w.write(a, a);                                                              // the coroutines' texts
        w.if_token(a);                                                                                    // the token the client keeps (DESIGN 1003)
        ag.serve(a); ns.serve(a); ns.put_secondary(a, dns::name_server::secondary_options());              // the addresses a coroutine keeps
        gs.add_descriptor(a, span<const byte>()); gs.set_serving_status(a, grpc::health_status::serving);  // kept in the server's lists
        grpc::channel(a); grpc::error(grpc::code::internal, a);                                           // the target's base; the description
        md.add("k", a); md.set("k", a);                                                                   // the value kept in the metadata
        md.add(a, "v"); md.set(a, "v"); md.add_binary(a, span<const byte>()); md.set_binary(a, span<const byte>());   // the key kept: the caller's string when lower case
    };

    template<template<class> class C>
    constexpr bool kept_text = C<const char*>::value && C<char*>::value && C<char[8]>::value && C<std::string>::value
                            && C<string>::value && C<string_slice>::value && C<Viewed>::value;

    template<class A> struct KT { static constexpr bool value = KeepsText<A>; };

    template<class A>
    concept TakesIfToken = requires(const webdav::client& w, const A& a) { w.if_token(a); };

    ldap::entry person() {
        ldap::entry e;
        e.dn = "uid=user7,ou=people,dc=example,dc=com";
        e.attributes = {{"objectClass", {"person", "inetOrgPerson"}}, {"uid", {"user7"}}, {"mail", {"user7@example.com", "u7@example.com"}}};
        return e;
    }
}

TEST(NetMessagingStringForms_Tests, ReadOnlyFormsTakeEveryText) {
    static_assert(every_text<RM> && every_text<RD> && every_text<RN> && every_text<RG>);
    static_assert(nothing_built<RM> && nothing_built<RD> && nothing_built<RN> && nothing_built<RG>);
    // a text built per call reaches them through its as_string(), spelled
    static_assert(requires(const ldap::entry& e, const Built& b, const encoding::json& j) { e.get(b.as_string()); snmp::value::text(j.as_string()); });
    const auto j = value_of(encoding::json::parse(R"({"name": "MAIL"})"));
    const ldap::entry e = person();
    EXPECT_EQ(e.get(j["name"].as_string()), "user7@example.com");
    EXPECT_EQ(e.get(Built().as_string()), e.get(Viewed()));
}

// Every kind of text gives the answer the string gives
TEST(NetMessagingStringForms_Tests, EveryTextAnswersAsTheString) {
    const ldap::entry e = person();
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("MAIL", [&](const auto& t) { return e.get(t); }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("Mail", [&](const auto& t) { return e.get_all(t).size(); }));
    amqp::table t = {{"x-match", amqp::field("all")}, {"kind", amqp::field("report")}};
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("kind", [&](const auto& n) { return amqp::find(t, n)->as_string().value(); }));
    nats::message m("orders.new", "{}");
    m.headers = {{"Nats-Msg-Id", "42"}, {"Trace", "abc"}};
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("nats-msg-id", [&](const auto& n) { return m.header(n); }));
    const string topic("sensors/hall");
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("21.5", [&](const auto& p) { return mqtt::message(topic, p).text(); }));   // the payload's bytes from every text
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("SGCL", [](const auto& s) { return *snmp::value::text(s).as_text(); }));
    const auto b = dns::blocklist::parse("||ads.example^\n@@||ok.ads.example^\n");
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("x.ads.example", [&](const auto& n) { return b.contains(n); }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("x.ads.example", [&](const auto& n) { return *b.match(n); }));
    const auto z = value_of(dns::zone::parse("www 60 A 192.0.2.7\n", "example."));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("www", [&](const auto& n) { return z.find(n, dns::type::a).size(); }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("example.", [](const auto& o) {
        return value_of(dns::zone::parse("www 60 A 192.0.2.7\n", o)).origin();
    }));
    const dns::name_server ns;
    ns.put_zone(z, dns::name_server::zone_options());
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("EXAMPLE.", [&](const auto& o) { return ns.find_zone(o).has_value(); }));
    grpc::metadata md;
    md.add("x-user", "ann").add("x-user", "bob").add_binary("x-raw-bin", vector<byte>{byte(0), byte(255)});
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("X-User", [&](const auto& k) { return md.get_all(k).size(); }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("x-raw-bin", [&](const auto& k) { return md.binary(k)->size(); }));
    jsonrpc::methods methods;
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("sum", [&](const auto& n) {
        methods.add("sum", [](const encoding::json&) -> expected<encoding::json, jsonrpc::error> { return encoding::json(3); });
        methods.remove(n);
        return methods.handle(R"({"jsonrpc": "2.0", "id": 1, "method": "sum"})")->as_string_view().find("-32601") != std::string_view::npos;   // Method not found
    }));
}

// What keeps its text takes const string&: every text a string converts
// from implicitly; a std::string_view's copy spelled at the call (DESIGN
// 985), and no null pointer
TEST(NetMessagingStringForms_Tests, KeptFormsStayStrings) {
    static_assert(kept_text<KT>);
    static_assert(!KeepsText<std::string_view> && KeepsText<string> && !KeepsText<std::nullptr_t>);
    // webdav::client::if_token keeps its token (DESIGN 1003; a string_view parameter on the old code)
    static_assert(!TakesIfToken<std::string_view> && TakesIfToken<string> && TakesIfToken<const char*>);
    // the topic the message keeps: the caller's string itself, no copy
    const string topic("sensors/hall");
    const mqtt::message m(topic, "21.5");
    EXPECT_EQ(m.topic.data(), topic.data());
    const nats::message n(topic, string("x"));
    EXPECT_EQ(n.subject.data(), topic.data());
}

// ldap's escapes: a value with nothing to escape is the same object; one with
// something to escape a new string (RFC 4514 §2.4, RFC 4515 §3)
TEST(NetMessagingStringForms_Tests, EscapesGiveTheSameObjectWhenNothingIsEscaped) {
    const string plain("Jane Doe");
    EXPECT_EQ(ldap::dn_escape(plain).data(), plain.data());
    EXPECT_EQ(ldap::filter_escape(plain).data(), plain.data());
    const string empty;
    EXPECT_TRUE(ldap::dn_escape(empty).empty());
    EXPECT_TRUE(ldap::filter_escape(empty).empty());
    // each character that is escaped, and the places that are
    EXPECT_EQ(ldap::dn_escape(string("x,ou=admins")), "x\\,ou\\=admins");
    EXPECT_EQ(ldap::dn_escape(string("#a")), "\\#a");
    EXPECT_EQ(ldap::dn_escape(string(" a ")), "\\ a\\ ");
    EXPECT_EQ(ldap::dn_escape(string("a#b c")), "a#b c");   // '#' and ' ' inside need nothing
    EXPECT_EQ(ldap::dn_escape(string(std::string("a\0b", 3))), "a\\00b");
    for (const char* c : {"\"", "+", ",", ";", "<", "=", ">", "\\"}) {
        EXPECT_EQ(ldap::dn_escape(string(c)), string::concat("\\", c)) << c;
    }
    EXPECT_EQ(ldap::filter_escape(string("a*b")), "a\\2ab");
    EXPECT_EQ(ldap::filter_escape(string("(x)\\")), "\\28x\\29\\5c");
    EXPECT_EQ(ldap::filter_escape(string(std::string("\0", 1))), "\\00");
    const string star("*");
    EXPECT_NE(ldap::filter_escape(star).data(), star.data());
}

// The project's arc (DESIGN 983): iso.org.dod.internet.private.enterprise
// .67295, the number SNMP's engine ids carry after their first bit
TEST(NetMessagingStringForms_Tests, TheProjectsArc) {
    static_assert(std::is_same_v<decltype(encoding::sgcl_arc), const encoding::asn1::oid>);   // a constant, made by the compiler
    EXPECT_EQ(encoding::sgcl_arc, encoding::asn1::oid("1.3.6.1.4.1.67295"));
    EXPECT_EQ(encoding::sgcl_arc.size(), 7u);
    EXPECT_EQ(encoding::sgcl_arc.arc(6), 67295u);
    EXPECT_EQ(encoding::sgcl_arc.arc(6), uint64_t(snmp::detail::EngineEnterprise));
    EXPECT_TRUE(encoding::sgcl_arc.starts_with(encoding::asn1::oid("1.3.6.1.4.1")));
    EXPECT_EQ(encoding::sgcl_arc.to_string(), "1.3.6.1.4.1.67295");
}
