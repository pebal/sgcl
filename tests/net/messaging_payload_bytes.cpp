//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The payloads of amqp, nats and mqtt are bytes (DESIGN 1037, 1022). Every
// sending function, the message constructors of nats and mqtt and
// amqp::field::bytes take the payload in four declarations: a member of
// family::bytes, kept with its owner, no copy (a string, a string_slice, a
// vector<byte>, a dynamic_array<byte>, a slice<const byte>, a class of the
// program); a span<const byte>, copied once; a string_view (a literal, a char
// array, a char pointer, a std::string, a std::string_view), copied once into a
// byte buffer; std::nullptr_t, deleted (nullptr, 0 and NULL refused). A
// message's field is a slice<const byte>; text() gives the owner's own string
// when the payload is the whole of one, a copy otherwise. The live forms (the
// sending functions over a server) are in each module's tests
// (tests/net/nats/payload.cpp, tests/net/amqp/payload.cpp,
// tests/net/mqtt/payload.cpp) and the bytes on the wire in
// tests/net/messaging_partial_writes.cpp.
#include <sgcl/async.h>
#include <sgcl/core/array.h>
#include <sgcl/core/collector.h>
#include <sgcl/core/dynamic_array.h>
#include <sgcl/core/mixin/text.h>
#include <sgcl/core/weak_ptr.h>
#include <sgcl/encoding/json.h>
#include <sgcl/net/amqp.h>
#include <sgcl/net/mqtt.h>
#include <sgcl/net/nats.h>
#include <tests/types.h>

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace {
    namespace amqp = sgcl::net::amqp;
    namespace mqtt = sgcl::net::mqtt;
    namespace nats = sgcl::net::nats;

    // a class of the program that declares family::bytes with an as_slice()
    // of its own: its payload kept with its owner, the vector's buffer
    struct Blob {
        using families = sgcl::families<family::bytes>;
        vector<byte> bytes;
        span<const byte> as_span() const noexcept { return bytes.as_span(); }
        slice<const byte> as_slice() const noexcept { return bytes.as_slice(); }
    };

    // one with as_span() alone: its bytes copied once, the copy spelled by
    // the slice's explicit constructor inside the library's form
    struct Inline {
        using families = sgcl::families<family::bytes>;
        byte bytes[4] = {byte(1), byte(2), byte(3), byte(4)};
        span<const byte> as_span() const noexcept { return span<const byte>(bytes, 4); }
    };

    // the right methods and no declaration: no member (MIXINS 2)
    struct Undeclared {
        vector<byte> bytes;
        span<const byte> as_span() const noexcept { return bytes.as_span(); }
        slice<const byte> as_slice() const noexcept { return bytes.as_slice(); }
    };

    // a text built per call: as_string() alone, no bytes of its own
    struct Built : mixin::text<Built> {
        using families = sgcl::families<family::text>;
        string as_string() const { return string("built"); }
    };

    // Every declaration that takes a payload, each call unambiguous
    template<class A>
    concept TakesPayload = requires(const nats::client& nc, const amqp::channel& ch, const mqtt::client& mc, const nats::message& to, const string& s,
                                    const A& a) {
        nats::message(s, a);
        mqtt::message(s, a); mqtt::message(s, a, mqtt::qos::at_least_once, true);
        amqp::field::bytes(a);
        nc.publish(s, a); nc.async_publish(s, a);
        nc.request(s, a); nc.request(s, a, duration()); nc.async_request(s, a); nc.async_request(s, a, duration());
        nc.respond(to, a); nc.async_respond(to, a);
        ch.publish(s, s, a); ch.publish(s, s, a, amqp::properties(), amqp::publish_options());
        ch.async_publish(s, s, a); ch.async_publish(s, s, a, amqp::properties(), amqp::publish_options());
        mc.publish(s, a); mc.publish(s, a, mqtt::qos::exactly_once, true);
        mc.async_publish(s, a); mc.async_publish(s, a, mqtt::qos::at_least_once);
    };

    template<class A> struct TP { static constexpr bool value = TakesPayload<A>; };

    // Each declaration alone takes the empty braces: none does, the
    // deleted std::nullptr_t form beside the span's making them ambiguous
    template<class C>
    concept PublishesBraces = requires(const C& c, const string& s) { c.publish(s, {}); };

    // A null pointer constant as the payload, in every declaration: refused
    // (the deleted std::nullptr_t form; before, mqtt took nullptr and 0 as
    // an empty view and read through a null pointer at run time)
    template<class C>
    concept TakesNullConstants = requires(const C& c, const string& s, const nats::message& to) {
        c.publish(s, nullptr);
    } || requires(const C& c, const string& s) { c.publish(s, 0); } || requires(const C& c, const string& s) { c.publish(s, NULL); }
      || requires(const C& c, const string& s) { c.async_publish(s, nullptr); } || requires(const C& c, const string& s) { c.async_publish(s, 0); };

    template<class N>
    concept MakesNullMessages = requires(const string& s) { N(s, nullptr); } || requires(const string& s) { N(s, 0); } || requires(const string& s) { N(s, NULL); };

    template<class F>
    concept NullBytesField = requires { F::bytes(nullptr); } || requires { F::bytes(0); } || requires { F::bytes(NULL); };

    template<class C>
    concept NatsTakesNull = requires(const C& c, const string& s, const nats::message& to) { c.request(s, nullptr); } || requires(const C& c, const string& s) { c.request(s, 0); }
                         || requires(const C& c, const nats::message& to) { c.respond(to, nullptr); } || requires(const C& c, const nats::message& to) { c.async_respond(to, 0); }
                         || requires(const C& c, const string& s) { c.async_request(s, NULL); };

    template<class C>
    concept AmqpTakesNull = requires(const C& c, const string& s) { c.publish(s, s, nullptr); } || requires(const C& c, const string& s) { c.publish(s, s, 0); }
                         || requires(const C& c, const string& s) { c.async_publish(s, s, NULL); };

    template<class E>
    concept ExpectedOfMessages = requires { typename expected<nats::message, E>; typename expected<mqtt::message, E>; } && std::is_copy_constructible_v<expected<nats::message, E>> &&
                                 std::is_copy_constructible_v<expected<mqtt::message, E>>;

    vector<byte> bytes_of(std::string_view s) {
        vector<byte> v;
        v.resize(s.size());
        if (!s.empty()) {
            std::memcpy(v.data(), s.data(), s.size());
        }
        return v;
    }

    std::string_view chars(const slice<const byte>& b) {
        return std::string_view(reinterpret_cast<const char*>(b.data()), b.size());
    }

    const byte* first(const string& s) {
        return reinterpret_cast<const byte*>(s.data());
    }
}

// Every argument the shape names reaches exactly one declaration (a call
// that two take is ambiguous and does not compile); nullptr, 0, NULL and the
// empty braces are refused, as are a text built per call, a class with the
// right methods and no declaration, and containers of char
TEST(MessagingPayloadBytes_Tests, EveryArgumentTakesOneDeclaration) {
    static_assert(TakesPayload<string> && TakesPayload<string_slice> && TakesPayload<vector<byte>> && TakesPayload<dynamic_array<byte>>);
    static_assert(TakesPayload<slice<const byte>> && TakesPayload<Blob> && TakesPayload<Inline> && TakesPayload<array<byte, 16>>);
    static_assert(TakesPayload<span<const byte>> && TakesPayload<std::vector<std::byte>> && TakesPayload<slice<byte>>);
    static_assert(TP<char[6]>::value && TP<const char*>::value && TP<char*>::value && TakesPayload<std::string> && TakesPayload<std::string_view>);
    static_assert(!TakesPayload<std::nullptr_t> && !TakesPayload<int> && !TakesPayload<decltype(NULL)> && !TakesPayload<long>);
    static_assert(!TakesPayload<Built> && !TakesPayload<encoding::json> && !TakesPayload<Undeclared>);
    static_assert(!TakesPayload<vector<char>> && !TakesPayload<std::vector<unsigned char>>);
    static_assert(!PublishesBraces<nats::client> && !PublishesBraces<mqtt::client>);
    static_assert(!TakesNullConstants<nats::client> && !TakesNullConstants<mqtt::client> && !NatsTakesNull<nats::client> && !AmqpTakesNull<amqp::channel>);
    static_assert(!MakesNullMessages<nats::message> && !MakesNullMessages<mqtt::message> && !NullBytesField<amqp::field>);
    // the same concepts accept a payload in its place: they test the null constant, nothing else
    static_assert(requires(const nats::client& nc, const mqtt::client& mc, const amqp::channel& ch, const string& s) { nc.publish(s, ""); mc.publish(s, ""); ch.publish(s, s, ""); });
    // a text built per call is passed through its as_string(), spelled at the call
    static_assert(requires(const nats::client& nc, const Built& b, const encoding::json& j) { nc.publish("s", b.as_string()); nc.publish("s", j.as_string()); });
    // expected<message, E> compiles for both message types: the family
    // constructor's constraint starts with ListsFamilies (DESIGN 1037 point 3)
    static_assert(ExpectedOfMessages<io::error>);
    static_assert(sizeof(nats::message) == 80 && sizeof(mqtt::message) == 144 && sizeof(amqp::delivery) == 200 && sizeof(amqp::returned) == 184);
}

// A member of the family is kept with its owner, no copy: the payload's
// first byte is the argument's own, for each member, in both message
// constructors; amqp's field keeps a whole string as it is
TEST(MessagingPayloadBytes_Tests, AMemberIsKeptWithItsOwner) {
    const string s("{\"id\":42}");
    const string_slice piece = s.as_slice(1, 4);
    vector<byte> v = bytes_of("vector");
    dynamic_array<byte> d(3);
    d[0] = byte('d');
    const slice<const byte> sl = v.as_slice();
    const Blob blob{bytes_of("blob")};
    auto same = [](const slice<const byte>& kept, const byte* at, size_t n) { return kept.data() == at && kept.size() == n; };
    EXPECT_TRUE(same(nats::message("x", s).data, first(s), s.size()));
    EXPECT_TRUE(same(mqtt::message("x", s).payload, first(s), s.size()));
    EXPECT_TRUE(same(nats::message("x", piece).data, first(s) + 1, 4));
    EXPECT_TRUE(same(mqtt::message("x", piece).payload, first(s) + 1, 4));
    EXPECT_TRUE(same(nats::message("x", v).data, v.data(), v.size()));
    EXPECT_TRUE(same(mqtt::message("x", v, mqtt::qos::at_least_once, true).payload, v.data(), v.size()));
    EXPECT_TRUE(same(nats::message("x", d).data, d.data(), 3));
    EXPECT_TRUE(same(mqtt::message("x", d).payload, d.data(), 3));
    EXPECT_TRUE(same(nats::message("x", sl).data, v.data(), v.size()));
    EXPECT_TRUE(same(mqtt::message("x", sl).payload, v.data(), v.size()));
    EXPECT_TRUE(same(nats::message("x", blob).data, blob.bytes.data(), 4));
    EXPECT_TRUE(same(mqtt::message("x", blob).payload, blob.bytes.data(), 4));
    // the owner is the argument's: the message holds it
    EXPECT_EQ(nats::message("x", s).data.owner(), slice<const byte>(s).owner());
    // amqp's field keeps its bytes in a string of its own (a table's values
    // are small): a whole string shared, anything else copied once
    const amqp::field f = amqp::field::bytes(s);
    ASSERT_TRUE(f.as_bytes());
    EXPECT_TRUE(same(*f.as_bytes(), first(s), s.size()));
    EXPECT_EQ(f.type(), amqp::field::kind::bytes);
    const amqp::field fv = amqp::field::bytes(v);
    EXPECT_NE(fv.as_bytes()->data(), v.data());
    EXPECT_EQ(chars(*fv.as_bytes()), "vector");
    EXPECT_EQ(chars(*amqp::field::bytes(piece).as_bytes()), "\"id\"");
    EXPECT_EQ(chars(*amqp::field("text").as_bytes()), "text");   // a string field's bytes too
    EXPECT_FALSE(amqp::field(int32_t(7)).as_bytes());
    EXPECT_FALSE(amqp::field().as_bytes());
}

// A span and a text without an owner are copied once, into a byte buffer
// of their size class (TheCopyTakesItsSizeClass): text() of such a message copies them again (the
// received message's payload is a string, whose text() is free)
TEST(MessagingPayloadBytes_Tests, ASpanOrATextIsCopiedOnce) {
    const std::string std_text("hello");
    const std::string_view view(std_text);
    const std::vector<std::byte> std_bytes = {std::byte(0), std::byte(0xFF), std::byte(7)};
    const span<const byte> sp(std_bytes.data(), std_bytes.size());
    const nats::message a("x", std_text), b("x", view), c("x", sp), d("x", "hello");
    for (const nats::message* m : {&a, &b, &d}) {
        EXPECT_EQ(chars(m->data), "hello");
        EXPECT_NE(m->data.data(), reinterpret_cast<const byte*>(std_text.data()));
        EXPECT_EQ(m->text(), "hello");
        EXPECT_NE(m->text().data(), reinterpret_cast<const char*>(m->data.data()));   // bytes, not a string: text() copies
    }
    ASSERT_EQ(c.data.size(), 3u);
    EXPECT_NE(c.data.data(), sp.data());
    EXPECT_EQ(std::memcmp(c.data.data(), sp.data(), 3), 0);
    EXPECT_NE(c.text().data(), reinterpret_cast<const char*>(c.data.data()));   // bytes, not a string: text() copies
    const Inline in;
    const mqtt::message e("t", in);
    ASSERT_EQ(e.payload.size(), 4u);
    EXPECT_NE(e.payload.data(), in.bytes);
    EXPECT_EQ(e.payload[3], byte(4));
    // a slice<byte>, a buffer its holder writes into, reaches the span: copied
    vector<byte> w = bytes_of("ab");
    const nats::message f("x", slice<byte>(w.as_slice()));
    EXPECT_NE(f.data.data(), w.data());
    EXPECT_EQ(chars(f.data), "ab");
    // an embedded NUL goes through the view whole; a char array reads to its NUL, as std does
    const std::string with_nul("a\0b", 3);
    EXPECT_EQ(mqtt::message("t", with_nul).payload.size(), 3u);
    EXPECT_EQ(nats::message("x", std::string_view(with_nul)).data.size(), 3u);
    const char arr[8] = "ab";
    EXPECT_EQ(nats::message("x", arr).data.size(), 2u);
}

// text(): the owner's own string when the payload is the whole of one, a
// copy otherwise (a piece, a vector's bytes)
TEST(MessagingPayloadBytes_Tests, TextIsTheStringItselfOrACopy) {
    const string s("payload");
    EXPECT_EQ(nats::message("x", s).text().data(), s.data());
    EXPECT_EQ(mqtt::message("x", s).text().data(), s.data());
    amqp::delivery dl;
    dl.body = s;
    EXPECT_EQ(dl.text().data(), s.data());
    amqp::returned rt;
    rt.body = s;
    EXPECT_EQ(rt.text().data(), s.data());
    const string_slice piece = s.as_slice(0, 3);
    const string t = nats::message("x", piece).text();
    EXPECT_EQ(t, "pay");
    EXPECT_NE(t.data(), s.data());
    const vector<byte> v = bytes_of("bytes");
    EXPECT_EQ(mqtt::message("x", v).text(), "bytes");
    // empty: an empty string, no owner
    EXPECT_TRUE(nats::message("x", "").data.empty());
    EXPECT_TRUE(nats::message("x", "").text().empty());
    EXPECT_FALSE(mqtt::message("x", string()).payload.owner());
    EXPECT_TRUE(amqp::delivery().text().empty());
    // one byte
    EXPECT_EQ(mqtt::message("x", "1").payload.size(), 1u);
    EXPECT_EQ(nats::message("x", span<const byte>(v.data(), 1)).text(), "b");
    // the fields compare as bytes; correlation data is a slice too, shared by a copy
    mqtt::message m("x", s);
    m.correlation_data = v;
    const mqtt::message copy = m;
    EXPECT_EQ(copy.correlation_data.data(), v.data());
    EXPECT_EQ(copy, m);
    EXPECT_EQ(nats::message("x", s), nats::message("x", "payload"));
    EXPECT_NE(nats::message("x", s), nats::message("x", "Payload"));
}

// A kept piece holds its owner: the whole object lives as long as the
// message; a vector<byte> is shared, not a snapshot. The stack is scanned
// conservatively (tests/types.h), so everything that reads the string's
// address runs in a frame of its own: the string made and the message made
// of it, the message read and emptied, and each look at the weak pointer
// (expired() reads the target's address, which UBSan's checks keep in a
// slot of the frame). Made in this test's frame, a word of the string left
// there kept it alive after the message let it go (the undefined-behaviour
// sanitizer's optimized build, in the default and in a random order of
// tests_net; the collector named the word, DESIGN 1114).
TEST(MessagingPayloadBytes_Tests, AKeptPieceHoldsItsOwner) {
    weak_ptr<const void> owner;
    nats::message m;
    off_frame([&] {
        const string big(std::string(1 << 16, 'x'));
        owner = weak_ptr<const void>(slice<const byte>(big).owner());
        m = nats::message("x", big.as_slice(10, 2));
    });
    auto alive = [&] {
        bool a = false;
        off_frame([&] { a = !owner.expired(); });
        return a;
    };
    collector::clear_stack();
    collector::force_collect(true);
    EXPECT_TRUE(alive());   // the message holds the whole string
    off_frame([&] { EXPECT_EQ(m.text(), "xx"); });
    off_frame([&] { m = nats::message(); });
    collector::clear_stack();
    collector::force_collect(true);
    EXPECT_FALSE(alive());
    vector<byte> v = bytes_of("abc");
    const mqtt::message shared("t", v);
    v[0] = byte('z');
    EXPECT_EQ(shared.text(), "zbc");   // shared: the vector's later writes seen
}

// Another thread: a message made on this thread, its sender's objects let
// go, a collection, then read on another thread
TEST(MessagingPayloadBytes_Tests, AMessageReadOnAnotherThread) {
    async::channel<nats::message> to_nats(1);
    async::channel<mqtt::message> to_mqtt(1);
    async::channel<amqp::delivery> to_amqp(1);
    auto reader = async::spawn([](async::channel<nats::message> n, async::channel<mqtt::message> q, async::channel<amqp::delivery> a) -> async::task<std::string> {
        auto x = co_await n.receive();
        auto y = co_await q.receive();
        auto z = co_await a.receive();
        co_return x && y && z ? std::string((*x).text().as_string_view()) + "|" + std::string((*y).text().as_string_view()) + "|" +
                                    std::string((*z).text().as_string_view())
                              : std::string();
    }(to_nats, to_mqtt, to_amqp));
    {
        vector<byte> v = bytes_of("from a vector");
        const string s("from a string");
        amqp::delivery d;
        d.body = string("from a delivery").as_slice(5, 10);
        ASSERT_TRUE(to_nats.send(nats::message("x", v)).wait());
        ASSERT_TRUE(to_mqtt.send(mqtt::message("t", s.as_slice(5, 8))).wait());
        ASSERT_TRUE(to_amqp.send(d).wait());
    }
    collector::force_collect(true);
    EXPECT_EQ(reader.wait(), "from a vector|a string|a delivery");
}

namespace {
    // Every managed byte reachable after a full collection
    size_t live_managed() {
        size_t n = 0;
        for (auto& s : collector::get_type_statistics()) {
            n += s.live_bytes;
        }
        return n;
    }

    // The block one payload takes: `copies` payloads made and held, the
    // live bytes they add after a full collection, a copy's share (the
    // holder reserved before the count)
    template<class F>
    double block_of(size_t copies, F make) {
        vector<slice<const byte>> held;
        held.reserve(copies);
        collector::force_collect(true);
        const size_t before = live_managed();
        for (size_t i = 0; i < copies; ++i) {
            held.push_back(make());
        }
        collector::force_collect(true);
        const size_t after = live_managed();
        return double(after > before ? after - before : 0) / double(copies);
    }
}

// A span's or a text's copy is a byte buffer of its size class: never a
// vector's growth, but not its exact size either. The classes are core's
// (the byte arrays': by about a third and a half again up to a page, then
// granules of 64 KiB), so the block is at most about 1.55 times the bytes
// below 32 752 bytes, at most twice them from there to 128 KiB (32807 bytes
// take one granule and 65711 two), and the bytes and one granule above (1 MiB
// takes 17 granules). Printed by this test, the block of a copy (span and
// view alike): 1000 B 1024; 1025 B 1360; 1400 B 2048; 2800 B 4096; 5500 B
// 8192; 6000 B 8192; 32807 B 65536; 40000 B 65536; 65711 B 131072; 1 MiB
// 1114112. A member of the family adds nothing of its size (no copy)
TEST(MessagingPayloadBytes_Tests, TheCopyTakesItsSizeClass) {
    const std::string text(size_t(1) << 20, 'p');
    const vector<byte> v = bytes_of(text);
    for (size_t n : {size_t(1000), size_t(1025), size_t(1400), size_t(2800), size_t(5500), size_t(6000), size_t(32807), size_t(40000),
                     size_t(65711), size_t(1) << 20}) {
        const size_t copies = n < 65536 ? 32 : 4;
        const std::string_view view(text.data(), n);
        const double by_view = block_of(copies, [&] { return nats::message("x", view).data; });
        const double by_span = block_of(copies, [&] { return mqtt::message("t", span<const byte>(v.data(), n)).payload; });
        std::printf("payload copy of %zu B: block %.0f (view), %.0f (span), %.3f the bytes\n", n, by_view, by_span, by_view / double(n));
        // the bound the comment above states, by the size's band
        const double most = n < 32768 ? 1.55 * double(n) : (n < 131072 ? 2.0 * double(n) : double(n) + 65536.0);
        EXPECT_GE(by_view, double(n)) << n;
        EXPECT_LE(by_view, most) << n;
        EXPECT_GE(by_span, double(n)) << n;
        EXPECT_LE(by_span, most) << n;
    }
    // a member: the message holds the member's own owner, nothing copied
    const string kept(text);
    EXPECT_LE(block_of(4, [&] { return nats::message("x", kept).data; }), 64.0);
    EXPECT_LE(block_of(4, [&] { return mqtt::message("t", v).payload; }), 64.0);
}
