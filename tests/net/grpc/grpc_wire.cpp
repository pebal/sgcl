//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::grpc without the network: the framing of messages (the prefix, the
// limit on it, gzip, a stream fed a byte at a time), gRPC-Web's trailer frame
// and -text body, grpc-timeout both ways (PROTOCOL-HTTP2's grammar),
// grpc-message's percent-encoding, the codes and their names, the HTTP
// statuses mapped, the status read from a trailer, and metadata: its keys,
// its values, -bin in base64 with and without padding.
#include <tests/types.h>
#include <tests/common/memory_meter.h>
#include <tests/common/plain_bytes.h>
#include <src/net/grpc/channel_state.h>
#include <sgcl/net/grpc.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <stdexcept>

namespace {
    namespace gd = sgcl::net::grpc::detail;
    namespace http = sgcl::net::http;
    using namespace std::chrono_literals;

    vector<byte> bytes_of(std::string_view s) {
        vector<byte> v(s.size());
        for (size_t i = 0; i < s.size(); ++i) {
            v[i] = byte(uint8_t(s[i]));
        }
        return v;
    }

    std::string text_of(const vector<byte>& v) {
        return std::string(reinterpret_cast<const char*>(v.data()), v.size());
    }
}

// --- framing ----------------------------------------------------------------

TEST(GrpcWire_Tests, AFrameIsAPrefixAndTheMessage) {
    auto f = gd::frame(bytes_of("abc"), false);
    ASSERT_EQ(f.size(), 8u);
    EXPECT_EQ(uint8_t(f[0]), 0);
    EXPECT_EQ(uint8_t(f[4]), 3);
    EXPECT_EQ(text_of(f).substr(5), "abc");
    auto empty = gd::frame(vector<byte>(), true);   // nothing to compress: not compressed
    ASSERT_EQ(empty.size(), 5u);
    EXPECT_EQ(uint8_t(empty[0]), 0);
    auto trailer = gd::frame(bytes_of("x"), false, gd::FlagTrailer);
    EXPECT_EQ(uint8_t(trailer[0]), 0x80);
}

TEST(GrpcWire_Tests, FramesReadAByteAtATime) {
    vector<byte> stream;
    for (auto& m : {std::string("one"), std::string(""), std::string(70000, 'z')}) {
        auto f = gd::frame(bytes_of(m), false);
        for (auto b : f) {
            stream.push_back(b);
        }
    }
    gd::Deframer d;
    vector<std::string> got;
    for (size_t i = 0; i < stream.size(); ++i) {
        d.feed(span<const byte>(stream.data() + i, 1));
        for (;;) {
            auto f = d.next();
            ASSERT_TRUE(f);
            if (!*f) {
                break;
            }
            got.push_back(text_of((*f)->payload));
        }
    }
    ASSERT_EQ(got.size(), 3u);
    EXPECT_EQ(got[0], "one");
    EXPECT_EQ(got[1], "");
    EXPECT_EQ(got[2].size(), 70000u);
    EXPECT_EQ(d.pending(), 0u);
}

TEST(GrpcWire_Tests, TheLimitIsCheckedOnThePrefix) {
    gd::Deframer d(10);
    vector<byte> prefix = {byte(0), byte(0), byte(0), byte(0), byte(11)};   // 11 bytes announced, none sent
    d.feed(prefix);
    auto f = d.next();
    ASSERT_FALSE(f);
    EXPECT_EQ(f.error().code(), net::grpc::code::resource_exhausted);
    gd::Deframer exact(10);
    exact.feed(gd::frame(bytes_of("0123456789"), false));
    auto ok = exact.next();
    ASSERT_TRUE(ok);
    ASSERT_TRUE(*ok);
}

TEST(GrpcWire_Tests, APrefixAloneIsNotTakenAtItsWord) {
    // no limit, 4 GB announced and three bytes sent: waiting, nothing made of the claim
    gd::Deframer d;
    vector<byte> claim = {byte(0), byte(0xff), byte(0xff), byte(0xff), byte(0xf0), byte(1), byte(2), byte(3)};
    d.feed(claim);
    auto none = d.next();
    ASSERT_TRUE(none);
    EXPECT_FALSE(*none);
    EXPECT_EQ(d.pending(), 8u);
    EXPECT_EQ(d.room().size(), size_t(64) << 10);   // what came and 64 KB more made at a prefix, less what came
    // a message larger than that grows as it comes, fed or read straight in
    std::string big(9 * 1024 * 1024 + 7, 'q');
    big[0] = 'a';
    big[big.size() - 1] = 'z';
    auto f = gd::frame(bytes_of(big), false);
    gd::Deframer fed;
    for (size_t at = 0; at < f.size(); at += 1 << 20) {
        fed.feed(span<const byte>(f.data() + at, std::min(f.size() - at, size_t(1) << 20)));
    }
    auto one = fed.next();
    ASSERT_TRUE(one);
    ASSERT_TRUE(*one);
    EXPECT_EQ(text_of((*one)->payload), big);
    gd::Deframer direct;
    direct.feed(span<const byte>(f.data(), 5));
    size_t at = 5;
    while (at < f.size()) {
        auto r = direct.room();
        ASSERT_FALSE(r.empty());
        size_t k = std::min(r.size(), f.size() - at);
        std::copy(f.data() + at, f.data() + at + k, r.data());
        direct.taken(k);
        at += k;
    }
    EXPECT_TRUE(direct.room().empty());
    auto two = direct.next();
    ASSERT_TRUE(two);
    ASSERT_TRUE(*two);
    EXPECT_EQ(text_of((*two)->payload), big);
    EXPECT_EQ(direct.pending(), 0u);
}

// A prefix alone, which anyone can send, costs what came and 64 KB more, not
// its length: fifty streams' prefixes of 4 MB (the default limit) with
// nothing after them take under 10 MB, not 200 MB (net-msg 10). A message
// here whole with its prefix is still sized at once, to its length
TEST(GrpcWire_Tests, FiftyPrefixesAloneTakeLittle) {
    const vector<byte> prefix = {byte(0), byte(0), byte(0x40), byte(0), byte(0)};   // 4 MB announced
    size_t made = 0;
    for (int i = 0; i < 50; ++i) {
        gd::Deframer d(size_t(4) << 20);
        d.feed(prefix);
        auto none = d.next();
        ASSERT_TRUE(none);
        EXPECT_FALSE(*none);
        EXPECT_EQ(d.pending(), 5u);
        made += d.room().size();
    }
    EXPECT_LT(made, size_t(10) << 20);
    EXPECT_EQ(made, 50 * (size_t(64) << 10));
    // the limit's own size, here whole: one payload of its length
    std::string whole(size_t(4) << 20, 'w');
    whole.back() = 'z';
    gd::Deframer d(size_t(4) << 20);
    d.feed(gd::frame(bytes_of(whole), false));
    auto f = d.next();
    ASSERT_TRUE(f);
    ASSERT_TRUE(*f);
    EXPECT_EQ((*f)->payload.size(), whole.size());
    EXPECT_EQ(text_of((*f)->payload), whole);
    EXPECT_EQ(d.pending(), 0u);
    // a prefix with a few bytes after it: what came and 64 KB more, never past the length
    gd::Deframer small;
    vector<byte> three = {byte(0), byte(0), byte(0), byte(0), byte(10), byte(1), byte(2), byte(3)};
    small.feed(three);
    EXPECT_EQ(small.room().size(), 7u);
}

// Messages taken one by one as they come, the way a call reads them, make no
// room of a queue each: a 5-byte frame costs its payload's buffer, not a
// block of 4 KB that the queue let go when it was empty again (grpc_frame
// fuzz 2026-10-15: 12 KB a frame with the harness's two round trips). A
// burst of frames comes out in its order and leaves the reader as it was.
TEST(GrpcWire_Tests, MessagesTakenOneByOneMakeNoRoomEach) {
    gd::Deframer d;
    const vector<byte> one = gd::frame(bytes_of("x"), false);
    // the first message makes what a reader keeps (its list's room)
    d.feed(one);
    ASSERT_TRUE(d.next().value());
    memory_meter m;
    for (int i = 0; i < 1000; ++i) {
        d.feed(one);
        auto f = d.next();
        ASSERT_TRUE(f);
        ASSERT_TRUE(*f);
        ASSERT_EQ((*f)->payload.size(), 1u);
        auto none = d.next();
        ASSERT_TRUE(none);
        ASSERT_FALSE(*none);
    }
    m.stop();
    if (memory_meter::managed_counted) {
        // the payload's buffer of one byte (its size class, under 64 bytes
        // with the sanitizer's redzone): 4 KB and more a message before
        EXPECT_LE(m.managed().allocated_bytes, size_t(1000) * 64) << m.describe();
    }
    // a burst: 100 frames in one feed, taken in order, then one more alone
    vector<byte> burst;
    for (int i = 0; i < 100; ++i) {
        const vector<byte> f = gd::frame(bytes_of(std::string(size_t(i % 7), char('a' + i % 26))), false);
        burst.insert(burst.end(), f.begin(), f.end());
    }
    d.feed(burst);
    for (int i = 0; i < 100; ++i) {
        auto f = d.next();
        ASSERT_TRUE(f);
        ASSERT_TRUE(*f);
        EXPECT_EQ(text_of((*f)->payload), std::string(size_t(i % 7), char('a' + i % 26)));
    }
    auto empty = d.next();
    ASSERT_TRUE(empty);
    EXPECT_FALSE(*empty);
    d.feed(one);
    auto last = d.next();
    ASSERT_TRUE(last);
    ASSERT_TRUE(*last);
    EXPECT_EQ(text_of((*last)->payload), "x");
    EXPECT_EQ(d.pending(), 0u);
}

// A reader fed before it has taken every frame (a backlog that never
// empties) keeps a list of what waits, not of every frame it ever read: the
// taken frames are dropped from the front once they are half the list
// (review of fuzz-mem: 100 000 messages kept 13.7 MB of moved-from frames).
// Empty payloads, so that the list is all a message could cost; its order
// is checked by the payloads' numbers.
TEST(GrpcWire_Tests, AReaderFedBeforeItTakesAllKeepsWhatWaits) {
    gd::Deframer d;
    const vector<byte> empty = gd::frame(bytes_of(""), false);
    for (int i = 0; i < 3; ++i) {
        d.feed(empty);   // three waiting before the first is taken
    }
    memory_meter m;
    for (int i = 0; i < 10000; ++i) {
        d.feed(empty);
        auto f = d.next();
        ASSERT_TRUE(f);
        ASSERT_TRUE(*f);
        ASSERT_EQ((*f)->payload.size(), 0u);
    }
    m.stop();
    if (memory_meter::managed_counted) {
        // the list's one growth past its first frames: 352 bytes in the
        // sanitizer's Debug build; it grew with every message before,
        // 1 354 128 bytes for its 10 003 frames
        EXPECT_LE(m.managed().allocated_bytes, size_t(4096)) << m.describe();
    }
    // the order kept: numbered frames through a backlog of three
    gd::Deframer n;
    int fed = 0, taken = 0;
    auto feed_one = [&] {
        n.feed(gd::frame(bytes_of(std::to_string(fed++)), false));
    };
    for (int i = 0; i < 3; ++i) {
        feed_one();
    }
    for (int i = 0; i < 1000; ++i) {
        feed_one();
        auto f = n.next();
        ASSERT_TRUE(f);
        ASSERT_TRUE(*f);
        ASSERT_EQ(text_of((*f)->payload), std::to_string(taken++));
    }
    while (true) {
        auto f = n.next();
        ASSERT_TRUE(f);
        if (!*f) {
            break;
        }
        ASSERT_EQ(text_of((*f)->payload), std::to_string(taken++));
    }
    EXPECT_EQ(taken, fed);
}

TEST(GrpcWire_Tests, GzipBothWays) {
    std::string big(5000, 'a');
    auto f = gd::frame(bytes_of(big), true);
    EXPECT_EQ(uint8_t(f[0]), gd::FlagCompressed);
    EXPECT_LT(f.size(), 200u);
    gd::Deframer without;
    without.feed(f);
    auto refused = without.next();   // compressed on a stream with no grpc-encoding
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().code(), net::grpc::code::internal);
    gd::Deframer with;
    with.set_gzip(true);
    with.feed(f);
    auto got = with.next();
    ASSERT_TRUE(got);
    ASSERT_TRUE(*got);
    EXPECT_EQ(text_of((*got)->payload), big);
    // a bomb: small on the wire, over the limit inflated
    gd::Deframer bounded(1000);
    bounded.set_gzip(true);
    bounded.feed(f);
    auto bomb = bounded.next();
    ASSERT_FALSE(bomb);
    EXPECT_EQ(bomb.error().code(), net::grpc::code::resource_exhausted);
    // not gzip at all
    vector<byte> junk = gd::frame(bytes_of("not gzip"), false);
    junk[0] = byte(gd::FlagCompressed);
    gd::Deframer broken;
    broken.set_gzip(true);
    broken.feed(junk);
    auto bad = broken.next();
    ASSERT_FALSE(bad);
    EXPECT_EQ(bad.error().code(), net::grpc::code::internal);
}

// --- gRPC-Web ----------------------------------------------------------------

TEST(GrpcWire_Tests, TheWebTrailerBothWays) {
    http::headers t;
    t.set("grpc-status", "0");
    t.set("Grpc-Message", "ok");
    auto f = gd::web_trailer(t);
    EXPECT_EQ(uint8_t(f[0]), 0x80);
    EXPECT_EQ(text_of(f).substr(5), "grpc-status: 0\r\ngrpc-message: ok\r\n");
    gd::Deframer d;
    d.feed(f);
    auto got = d.next();
    ASSERT_TRUE(got);
    ASSERT_TRUE(*got);
    auto back = gd::parse_web_trailer((*got)->payload);
    ASSERT_TRUE(back);
    EXPECT_EQ(back->get("grpc-status"), "0");
    EXPECT_EQ(back->get("grpc-message"), "ok");
    auto lf = gd::parse_web_trailer(bytes_of("GRPC-STATUS:5\nx:  y  \n\n"));
    ASSERT_TRUE(lf);
    EXPECT_EQ(lf->get("grpc-status"), "5");
    EXPECT_EQ(lf->get("x"), "y");
    EXPECT_FALSE(gd::parse_web_trailer(bytes_of("no colon\r\n")));
    EXPECT_FALSE(gd::parse_web_trailer(bytes_of(":empty name\r\n")));
    EXPECT_FALSE(gd::parse_web_trailer(bytes_of("bad name: v\r\n")));
}

TEST(GrpcWire_Tests, TheTextBodyInGroupsOfFour) {
    // two chunks each padded, as a server that flushes twice sends them
    vector<byte> message = gd::frame(bytes_of("hi"), false);
    vector<byte> trailer = gd::web_trailer(http::headers().set("grpc-status", "0"));
    auto a = gd::web_text(message);
    auto b = gd::web_text(trailer);
    vector<byte> all = a;
    for (auto x : b) {
        all.push_back(x);
    }
    for (size_t step : {size_t(1), size_t(3), size_t(7), all.size()}) {
        gd::TextDecoder td;
        vector<byte> out;
        for (size_t at = 0; at < all.size(); at += step) {
            size_t n = std::min(step, all.size() - at);
            ASSERT_TRUE(td.feed(span<const byte>(all.data() + at, n), out));
        }
        EXPECT_EQ(td.pending(), 0u);
        vector<byte> want = message;
        for (auto x : trailer) {
            want.push_back(x);
        }
        EXPECT_EQ(text_of(out), text_of(want));
    }
    gd::TextDecoder bad;
    vector<byte> out;
    EXPECT_FALSE(bad.feed(bytes_of("ab*d"), out));
    gd::TextDecoder spaced;
    ASSERT_TRUE(spaced.feed(bytes_of("aG\r\nk="), out));
    EXPECT_EQ(text_of(out), "hi");
}

// --- grpc-timeout, grpc-message, the codes ---------------------------------

TEST(GrpcWire_Tests, TimeoutsRead) {
    EXPECT_EQ(gd::parse_timeout("1H"), duration(1h));
    EXPECT_EQ(gd::parse_timeout("2M"), duration(2min));
    EXPECT_EQ(gd::parse_timeout("3S"), duration(3s));
    EXPECT_EQ(gd::parse_timeout("4m"), duration(4ms));
    EXPECT_EQ(gd::parse_timeout("5u"), duration(5us));
    EXPECT_EQ(gd::parse_timeout("6n"), duration(6ns));
    EXPECT_EQ(gd::parse_timeout("99999999H"), duration(99999999h));
    EXPECT_EQ(gd::parse_timeout("0n"), duration::zero());
    for (const char* bad : {"", "S", "1", "1s", "1x", "123456789S", "-1S", "1.5S", " 1S", "1S "}) {
        EXPECT_FALSE(gd::parse_timeout(bad)) << bad;
    }
}

TEST(GrpcWire_Tests, TimeoutsWrittenInTheFinestUnitThatHoldsThem) {
    EXPECT_EQ(gd::encode_timeout(1ns), "1n");
    EXPECT_EQ(gd::encode_timeout(99999999ns), "99999999n");
    EXPECT_EQ(gd::encode_timeout(100ms), "100000u");
    EXPECT_EQ(gd::encode_timeout(100001ns), "100001n");
    EXPECT_EQ(gd::encode_timeout(2min), "120000m");
    EXPECT_EQ(gd::encode_timeout(30h), "108000S");
    EXPECT_EQ(gd::encode_timeout(duration::zero()), "1n");   // never sent as none
    EXPECT_EQ(gd::encode_timeout(duration(std::chrono::nanoseconds(100000000001))), "100001m");   // rounded up
    for (duration d : {duration(1500ms), duration(7h), duration(std::chrono::nanoseconds(123456789123))}) {
        auto back = gd::parse_timeout(gd::encode_timeout(d).as_string_view());
        ASSERT_TRUE(back);
        EXPECT_GE(*back, d);
    }
}

TEST(GrpcWire_Tests, MessagesPercentEncoded) {
    EXPECT_EQ(gd::encode_message("plain text"), "plain text");
    EXPECT_EQ(gd::encode_message("100%"), "100%25");
    EXPECT_EQ(gd::encode_message("a\nb"), "a%0Ab");
    EXPECT_EQ(gd::encode_message("zł"), "z%C5%82");
    EXPECT_EQ(gd::decode_message("z%C5%82"), "zł");
    EXPECT_EQ(gd::decode_message("%zz%4"), "%zz%4");   // kept as it is where it is not two digits
    EXPECT_EQ(gd::decode_message("%41%62"), "Ab");
    std::string all;
    for (int c = 0; c < 256; ++c) {
        all += char(c);
    }
    EXPECT_EQ(std::string(gd::decode_message(gd::encode_message(all).as_string_view()).as_string_view()), all);
}

TEST(GrpcWire_Tests, CodesAndTheirNames) {
    EXPECT_EQ(net::grpc::to_string(net::grpc::code::ok), "OK");
    EXPECT_EQ(net::grpc::to_string(net::grpc::code::unauthenticated), "UNAUTHENTICATED");
    EXPECT_EQ(net::grpc::to_string(net::grpc::code(17)), "CODE(17)");
    EXPECT_EQ(int(net::grpc::code::unavailable), 14);
    net::grpc::error none;
    EXPECT_EQ(none.code(), net::grpc::code::unknown);
    EXPECT_EQ(none.message(), "UNKNOWN");
    net::grpc::error e(net::grpc::code::not_found, "gone", bytes_of("raw"));
    EXPECT_EQ(e.message(), "NOT_FOUND: gone");
    EXPECT_EQ(e.description(), "gone");
    EXPECT_EQ(text_of(e.details()), "raw");
}

TEST(GrpcWire_Tests, HttpStatusesMapped) {
    EXPECT_EQ(gd::code_of_http(400), net::grpc::code::internal);
    EXPECT_EQ(gd::code_of_http(401), net::grpc::code::unauthenticated);
    EXPECT_EQ(gd::code_of_http(403), net::grpc::code::permission_denied);
    EXPECT_EQ(gd::code_of_http(404), net::grpc::code::unimplemented);
    for (int s : {429, 502, 503, 504}) {
        EXPECT_EQ(gd::code_of_http(s), net::grpc::code::unavailable);
    }
    EXPECT_EQ(gd::code_of_http(500), net::grpc::code::unknown);
}

TEST(GrpcWire_Tests, TheStatusOfATrailer) {
    http::headers ok;
    ok.set("grpc-status", "0");
    EXPECT_TRUE(gd::status_of(ok));
    http::headers err;
    err.set("grpc-status", "7").set("grpc-message", "no%20way").set("grpc-status-details-bin", "AQI");
    auto e = gd::status_of(err);
    ASSERT_FALSE(e);
    EXPECT_EQ(e.error().code(), net::grpc::code::permission_denied);
    EXPECT_EQ(e.error().description(), "no way");
    EXPECT_EQ(e.error().details().size(), 2u);
    for (const char* bad : {"", "x", "1234", "-1"}) {
        http::headers h;
        h.set("grpc-status", bad);
        auto r = gd::status_of(h);
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code(), net::grpc::code::internal);
    }
    http::headers missing;
    EXPECT_EQ(gd::status_of(missing).error().code(), net::grpc::code::internal);
    http::headers big;
    big.set("grpc-status", "99");
    EXPECT_EQ(gd::status_of(big).error().code(), net::grpc::code::unknown);
}

// --- metadata -----------------------------------------------------------------

TEST(GrpcWire_Tests, MetadataKeysAndValues) {
    net::grpc::metadata m;
    EXPECT_TRUE(m.empty());
    m.add("User-Agent-Extra", "x").add("user-agent-extra", "y");
    EXPECT_EQ(m.size(), 2u);
    EXPECT_EQ(*m.get("USER-AGENT-EXTRA"), "x");
    EXPECT_EQ(m.get_all("user-agent-extra").size(), 2u);
    m.set("user-agent-extra", "z");
    EXPECT_EQ(m.size(), 1u);
    EXPECT_TRUE(m.contains("user-agent-extra"));
    m.erase("user-agent-extra");
    EXPECT_FALSE(m.contains("user-agent-extra"));
    EXPECT_FALSE(m.get("missing"));
    EXPECT_THROW(m.add("", "v"), std::invalid_argument);
    EXPECT_THROW(m.add("a b", "v"), std::invalid_argument);
    EXPECT_THROW(m.add("a:b", "v"), std::invalid_argument);
    EXPECT_THROW(m.add("k", "line\nbreak"), std::invalid_argument);
    EXPECT_THROW(m.add("k", "ż"), std::invalid_argument);
    EXPECT_THROW(m.add("k-bin", "text"), std::invalid_argument);
    EXPECT_THROW(m.add_binary("k", bytes_of("x")), std::invalid_argument);
    EXPECT_TRUE(m.empty());   // nothing added by the refusals
    net::grpc::metadata copy = m;
    copy.add("a", "1");
    EXPECT_TRUE(m.empty());   // a value: the copy is apart
}

TEST(GrpcWire_Tests, BinaryMetadataInBase64) {
    net::grpc::metadata m;
    m.add_binary("trace-bin", bytes_of(std::string("\x00\xff\x10", 3)));
    EXPECT_EQ(*m.get("trace-bin"), "AP8Q");
    EXPECT_EQ(text_of(*m.binary("trace-bin")), std::string("\x00\xff\x10", 3));
    m.set_binary("one-bin", bytes_of("a"));
    EXPECT_EQ(*m.get("one-bin"), "YQ");   // without padding
    // bytes with no owner: a span of the caller's array, read at the call
    const std::array<byte, 3> raw = {byte(0x00), byte(0xff), byte(0x10)};
    m.set_binary("One-Bin", raw);
    EXPECT_EQ(m.get_all("one-bin").size(), 1u);   // the key lowered, its value replaced
    EXPECT_EQ(*m.get("one-bin"), "AP8Q");
    m.set_binary("one-bin", span<const byte>());   // empty bytes: an empty value (RFC 4648 §10)
    EXPECT_EQ(*m.get("one-bin"), "");
    EXPECT_TRUE(m.binary("one-bin")->empty());
    EXPECT_THROW(m.set_binary("one", raw), std::invalid_argument);   // not a -bin key
    EXPECT_THROW(m.set_binary("", raw), std::invalid_argument);
    // read either way: padded, unpadded
    EXPECT_EQ(text_of(*gd::decode_binary("YQ==")), "a");
    EXPECT_EQ(text_of(*gd::decode_binary("YQ")), "a");
    EXPECT_FALSE(gd::decode_binary("!!"));
    EXPECT_FALSE(m.binary("absent-bin"));
}

// A key the program writes in capitals is taken lower (PROTOCOL-HTTP2:
// Custom-Metadata keys are lower case); a received name already lower case
// is shared, one in capitals lowered
TEST(GrpcWire_Tests, KeysTakenLowerBothWays) {
    net::grpc::metadata m;
    m.add("X-Trace", "1").set("x-ID", "2").add_binary("Raw-BIN", bytes_of("a"));
    EXPECT_EQ(*m.get("x-trace"), "1");
    EXPECT_EQ(*m.get("x-id"), "2");
    EXPECT_EQ(*m.get("raw-bin"), "YQ");
    EXPECT_THROW(m.add("K-BIN", "v"), std::invalid_argument);   // a -bin key in capitals is a -bin key: bytes only
    EXPECT_THROW(m.set_binary("K-BIM", bytes_of("a")), std::invalid_argument);
    EXPECT_THROW(m.add("x\x80", "v"), std::invalid_argument);   // a byte past ASCII
    EXPECT_THROW(m.add("x@", "v"), std::invalid_argument);       // the characters around the capitals
    EXPECT_THROW(m.add("x[", "v"), std::invalid_argument);
    EXPECT_THROW(m.add("x`", "v"), std::invalid_argument);
    EXPECT_THROW(m.add("x{", "v"), std::invalid_argument);
    EXPECT_THROW(m.add("k", std::string("a\x7f", 2)), std::invalid_argument);   // DEL, past printable ASCII
    EXPECT_THROW(m.add("k", std::string("a\x1f", 2)), std::invalid_argument);
    EXPECT_EQ(m.size(), 3u);
    m.add("k", " ~");   // the ends of printable ASCII
    EXPECT_EQ(*m.get("k"), " ~");
    http::headers h;
    h.add("x-low", "1").add("X-Up", "2");
    auto r = gd::MetadataAccess::from(h);
    EXPECT_EQ(*r.get("x-low"), "1");
    EXPECT_EQ(*r.get("x-up"), "2");
    EXPECT_EQ(r.get_all("x-up").size(), 1u);
}

// A key is kept text (RULES §4, DESIGN 990): a lower-case key is the
// caller's string itself, stored without a copy; a key with capitals is
// stored lowered, a new string
TEST(GrpcWire_Tests, AKeptKeyIsTheCallersString) {
    const string user("x-user");
    const string raw_key("x-raw-bin");
    const string caps("X-Up");
    const string value("ann");
    net::grpc::metadata a;
    a.add(user, value);
    EXPECT_EQ((*a.begin()).first.data(), user.data());
    EXPECT_EQ((*a.begin()).second.data(), value.data());   // the value kept as the caller's too
    net::grpc::metadata s;
    s.set(user, value);
    EXPECT_EQ((*s.begin()).first.data(), user.data());
    net::grpc::metadata b;
    b.add_binary(raw_key, bytes_of("a"));
    EXPECT_EQ((*b.begin()).first.data(), raw_key.data());
    net::grpc::metadata sb;
    sb.set_binary(raw_key, bytes_of("a"));
    EXPECT_EQ((*sb.begin()).first.data(), raw_key.data());
    net::grpc::metadata c;
    c.add(caps, value);
    EXPECT_EQ((*c.begin()).first, "x-up");
    EXPECT_NE((*c.begin()).first.data(), caps.data());
    EXPECT_EQ(caps, "X-Up");   // the caller's string left as it was
    // a literal, a std::string and a piece are keys too
    net::grpc::metadata k;
    k.add("x-a", value).add(std::string("x-b"), value).add(string("x-c-d").as_slice(0, 3), value);
    EXPECT_EQ(k.size(), 3u);
    EXPECT_EQ(*k.get("x-c"), "ann");
}

// A received metadata's name: the headers' iteration copies a piece of the
// received block (HTTP/2's hpack keeps every name a piece of one block
// string) into a string of its own, and the metadata keeps that copy, no
// second one; a name that is a whole string of its own is shared
TEST(GrpcWire_Tests, AReceivedNameIsCopiedOnceOutOfItsBlock) {
    const string block("x-lowannx-otherbob");
    http::headers h;
    http::detail::HeadersAccess::add(h, block.as_slice(0, 5), block.as_slice(5, 3));
    http::detail::HeadersAccess::add(h, block.as_slice(8, 7), block.as_slice(15, 3));
    auto m = gd::MetadataAccess::from(h);
    ASSERT_EQ(m.size(), 2u);
    const char* lo = block.data();
    const char* hi = block.data() + block.size();
    for (auto f : m) {
        const char* at = f.first.data();
        EXPECT_TRUE(at < lo || at >= hi) << f.first.as_string_view();   // a copy, not the block's piece
    }
    EXPECT_EQ(*m.get("x-low"), "ann");
    EXPECT_EQ(*m.get("x-other"), "bob");
    const string name("x-whole");
    const string value("1");
    http::headers w;
    http::detail::HeadersAccess::add(w, name.as_slice(), value.as_slice());
    auto mw = gd::MetadataAccess::from(w);
    ASSERT_EQ(mw.size(), 1u);
    EXPECT_EQ((*mw.begin()).first.data(), name.data());   // a whole string shared
}

TEST(GrpcWire_Tests, ReservedKeysNeitherSentNorGiven) {
    http::headers h;
    h.set("content-type", "application/grpc").set("te", "trailers").set("grpc-timeout", "1S");
    h.set(":path", "/x").set("x-user", "ann").set("Grpc-Encoding", "gzip").set("accept-encoding", "gzip");
    auto m = gd::MetadataAccess::from(h);
    EXPECT_EQ(m.size(), 1u);
    EXPECT_EQ(*m.get("x-user"), "ann");
    http::headers out;
    net::grpc::metadata mine;
    mine.add("x-a", "1");
    gd::MetadataAccess::fields(mine).add("grpc-status", "0");   // a reserved key that got in
    gd::MetadataAccess::into(mine, out);
    EXPECT_EQ(out.size(), 1u);
}

// A streaming call's request body read synchronously into the caller's
// memory (DESIGN 833, 834): each request framed as the protocol says (a
// flag byte 0, the length in four bytes big-endian, the message: gRPC over
// HTTP/2, "Length-Prefixed-Message"), read into a stack array of 64 larger
// than a frame (one frame a read: what is pending), into one of 3 smaller
// than a frame (the rest pending), an empty span with bytes pending
// answering 0 and taking none; the channel closed is the body's end
TEST(GrpcWire_Tests, ARequestStreamReadsIntoTheCallersMemory) {
    tracked_ptr core = make_tracked<gd::CallCore>();
    core->ch = make_tracked<gd::ChannelState>();
    async::channel<vector<byte>> requests(4);
    ASSERT_TRUE(requests.send(bytes_of("abc")).wait());
    ASSERT_TRUE(requests.send(bytes_of("defgh")).wait());
    requests.close();
    gd::RequestStream<vector<byte>> rs(core, requests);
    byte stack[64];
    auto n = rs.read(span<byte>(stack));
    ASSERT_TRUE(n);
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(stack), *n), std::string("\0\0\0\0\3abc", 8));
    byte small[3];
    n = rs.read(span<byte>(small));
    ASSERT_TRUE(n);
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(small), *n), std::string("\0\0\0", 3));
    n = rs.read(span<byte>(small).first(0));
    ASSERT_TRUE(n);
    EXPECT_EQ(*n, 0u);
    n = rs.read(span<byte>(stack));
    ASSERT_TRUE(n);
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(stack), *n), std::string("\0\5defgh", 7));
    n = rs.read(span<byte>(stack));
    ASSERT_TRUE(n);
    EXPECT_EQ(*n, 0u);   // the channel closed: the end
}

// A streaming call's request waiting to be read into the body is counted
// plain memory (DESIGN 1402): the collector's wake rule counts it while it
// waits, and it is given back once it is read out, not left to the sweep. A
// message of 1 MiB read in two parts: the count holds its frame (the
// message and its prefix of 5 bytes) after the first part and nothing of
// it after the second. At c3b67f3ab the frame was a managed vector replaced
// at the next message, never counted as plain memory (it fails there)
TEST(GrpcWire_Tests, ARequestStreamGivesBackEachMessageOnceRead) {
    tracked_ptr core = make_tracked<gd::CallCore>();
    core->ch = make_tracked<gd::ChannelState>();
    async::channel<vector<byte>> requests(4);
    const size_t size = size_t(1) << 20;
    ASSERT_TRUE(requests.send(vector<byte>(size, byte(7))).wait());
    requests.close();
    gd::RequestStream<vector<byte>> rs(core, requests);
    std::vector<byte> out(size + 5);
    // the count is shared: other threads' words brought to it meanwhile (a
    // step of 64 KB at most each, plain_bytes.h) move it under the test; with
    // a test before this one leaving its connections' ends to run on, 576 B
    // did, and with eight such programs at once about 68 KB, more than a step
    // (DESIGN 1412). The slack is a quarter of the block, which a block kept
    // whole (1 MiB) still breaks
    const size_t step = size / 4;
    const size_t start = counted_plain_bytes();
    auto n = rs.read(span<byte>(out.data(), 1000));
    ASSERT_TRUE(n);
    EXPECT_EQ(*n, 1000u);
    const size_t held = counted_plain_bytes();
    EXPECT_GE(held + step, start + size + 5);
    n = rs.read(span<byte>(out.data() + 1000, out.size() - 1000));
    ASSERT_TRUE(n);
    EXPECT_EQ(*n, size + 5 - 1000);
    const size_t after = counted_plain_bytes();
    EXPECT_LE(after + size, held + step);   // the frame's block given back
    EXPECT_EQ(out[0], byte(0));
    EXPECT_EQ(out[5], byte(7));
    EXPECT_EQ(out[size + 4], byte(7));
    n = rs.read(span<byte>(out.data(), out.size()));
    ASSERT_TRUE(n);
    EXPECT_EQ(*n, 0u);   // the channel closed: the end
}

// The request stream closed in the middle of a message (DESIGN 1412: the
// HTTP client closes a call's request body at its exchange's end): the
// message's framed block given back at once, a read after it
// io::errc::closed, a second close nothing more. Before the package the
// stream had no close and kept the block to the sweep
TEST(GrpcWire_Tests, ARequestStreamClosedGivesBackItsMessage) {
    tracked_ptr core = make_tracked<gd::CallCore>();
    core->ch = make_tracked<gd::ChannelState>();
    async::channel<vector<byte>> requests(4);
    const size_t size = size_t(1) << 20;
    ASSERT_TRUE(requests.send(vector<byte>(size, byte(7))).wait());
    gd::RequestStream<vector<byte>> rs(core, requests);
    static_assert(req::declares<gd::RequestStream<vector<byte>>, io::family::closer>);
    std::vector<byte> out(1000);
    const size_t step = size / 4;   // other threads' steps meanwhile, as above
    const size_t start = counted_plain_bytes();
    auto n = rs.read(span<byte>(out.data(), out.size()));
    ASSERT_TRUE(n);
    EXPECT_EQ(*n, 1000u);
    const size_t held = counted_plain_bytes();
    EXPECT_GE(held + step, start + size);   // the message framed, its first 1000 bytes read out
    ASSERT_TRUE(rs.close());
    EXPECT_LE(counted_plain_bytes() + size, held + step);   // the block given back at the close
    auto after = rs.read(span<byte>(out.data(), out.size()));
    ASSERT_FALSE(after);
    EXPECT_TRUE(after.error().code() == io::errc::closed);
    EXPECT_TRUE(rs.close());   // once more: nothing to give back
    requests.close();
}

// A message a frame's length (four bytes, PROTOCOL-HTTP2's
// Length-Prefixed-Message) cannot carry, 4 GiB or more, is refused with
// the error of a message past max_send, before anything is written, also
// where max_send is 0 (no limit of the program's): at c3b67f3ab such a
// message was framed with its length cut to 32 bits (it does not compile
// there: the limit did not exist). Tested at the limit by the check itself,
// the size every sending path compares against (a test cannot hold 4 GiB)
TEST(GrpcWire_Tests, AMessageTheLengthCannotCarryIsRefused) {
    static_assert(gd::MaxFrameBody == 0xFFFFFFFFu);
    static_assert(gd::send_limit(0) == gd::MaxFrameBody);
    static_assert(gd::send_limit(1) == 1);
    static_assert(gd::send_limit(size_t(4) << 20) == size_t(4) << 20);
    static_assert(gd::send_limit(size_t(0xFFFFFFFFu)) == gd::MaxFrameBody);
    if constexpr (sizeof(size_t) > 4) {
        static_assert(gd::send_limit(size_t(gd::MaxFrameBody) + 1) == gd::MaxFrameBody);
        static_assert(gd::send_limit(SIZE_MAX) == gd::MaxFrameBody);
        const uint64_t largest = 0xFFFFFFFFu;
        EXPECT_FALSE(largest > gd::send_limit(0));       // 4 GiB - 1: framed
        EXPECT_TRUE(largest + 1 > gd::send_limit(0));    // 4 GiB: refused
        EXPECT_TRUE(largest + 1 > gd::send_limit(SIZE_MAX));
    }
    EXPECT_TRUE(uint64_t(101) > gd::send_limit(100));    // max_send as before
    EXPECT_FALSE(uint64_t(100) > gd::send_limit(100));
}
