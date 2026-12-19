//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The credential requests DESIGN 1017 C4 moved into wiping storage, each
// written from there by the frame that holds it, under forced partial
// writes (RULES 7 "Network writes"): socket buffers of 4 KB and a reader
// taking at most 4 KB at a time with a pause between, so that the write
// meets a full buffer again and again. The peer reads the request whole,
// the credential in it byte for byte, and the call succeeds: amqp's
// start-ok, mqtt's CONNECT (each over a socket pair given as the
// transport), ldap's simple and PLAIN binds (over TCP, the peer's receive
// buffer small and a password of 2 MiB, past any send buffer). And the
// payloads of DESIGN 1037 (a vector<byte> kept with its owner, a std::string
// and a span copied once): a publication of 300 000 bytes in each form,
// under the same partial writes, puts on the wire exactly the bytes each
// protocol's specification gives for it, the same for every form, as the
// string payload put before (nats's PUB, amqp's basic.publish with its
// content header and body frames, mqtt's PUBLISH).
#include <tests/types.h>
#include <sgcl/net/amqp/client.h>
#include <sgcl/net/ldap/client.h>
#include <sgcl/net/mqtt/client.h>
#include <sgcl/net/nats/client.h>
#include <sgcl/net/net.h>
#include <src/net/connection_state.h>

#include <gtest/gtest.h>

#include <chrono>
#include <cstring>
#include <string>
#include <string_view>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

using namespace sgcl;
using namespace std::chrono_literals;

namespace {
    void small_buffers(int fd) {
        int bytes = 4096;
        ::setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &bytes, sizeof(bytes));
        ::setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &bytes, sizeof(bytes));
    }

    net::connection wrap(int fd) {
        net::detail::prepare_socket(fd);
        return net::detail::ConnectionAccess::make(
            tracked_ptr<net::detail::ConnImpl>(make_tracked<net::detail::SocketConn>(fd, false, net::endpoint(), net::endpoint(), sgcl::string("pair"))));
    }

    // A pair of connections whose buffers are small
    std::pair<net::connection, net::connection> small_pair() {
        int p[2];
        EXPECT_EQ(::socketpair(AF_UNIX, SOCK_STREAM, 0, p), 0);
        small_buffers(p[0]);
        small_buffers(p[1]);
        return {wrap(p[0]), wrap(p[1])};
    }

    // A password of n characters, a different one at every place of 64
    std::string password_of(size_t n) {
        std::string p(n, 'a');
        for (size_t i = 0; i < n; ++i) {
            p[i] = char('A' + (i * 7 + i / 64) % 26);
        }
        return p;
    }

    span<const byte> span_of(std::string_view s) {
        return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
    }

    // The slow reader: exactly n bytes into `to`, at most 4 KB a read, a
    // pause of 1 ms after each
    bool slow_read(const net::connection& c, uint8_t* to, size_t n) {
        size_t got = 0;
        while (got < n) {
            auto r = c.read(span<byte>(reinterpret_cast<byte*>(to + got), std::min<size_t>(4096, n - got)));
            if (!r || *r == 0) {
                return false;
            }
            got += *r;
            std::this_thread::sleep_for(1ms);
        }
        return true;
    }

    // Exactly n bytes, read slowly, as a std::string
    std::string read_exactly(const net::connection& c, size_t n) {
        std::string out(n, '\0');
        return slow_read(c, reinterpret_cast<uint8_t*>(out.data()), n) ? out : std::string();
    }

    // One line, CRLF included, read slowly a byte at a time past the first
    std::string read_line(const net::connection& c) {
        std::string line;
        while (line.size() < 2 || line.compare(line.size() - 2, 2, "\r\n") != 0) {
            char ch = 0;
            auto r = c.read(span<byte>(reinterpret_cast<byte*>(&ch), 1));
            if (!r || *r == 0) {
                return line;
            }
            line += ch;
        }
        return line;
    }

    // The payload of the wire tests: 300 000 bytes, each place its own
    std::string wire_payload() {
        std::string p(300000, '\0');
        for (size_t i = 0; i < p.size(); ++i) {
            p[i] = char((i * 31 + i / 251) & 0xFF);
        }
        return p;
    }

    // f(publish) once for each form of the payload: a vector<byte> (the
    // family, kept), a std::string (the view, copied), a span (copied)
    template<class F>
    void each_wire_form(const std::string& payload, F f) {
        vector<byte> v(payload.size());
        std::memcpy(v.data(), payload.data(), payload.size());
        f("vector<byte>", [&](auto send) { return send(v); });
        f("std::string", [&](auto send) { return send(payload); });
        f("span", [&](auto send) { return send(span_of(payload)); });
    }

    bool holds(const std::vector<uint8_t>& in, size_t n, const std::string& text) {
        return std::string_view(reinterpret_cast<const char*>(in.data()), n).find(text) != std::string_view::npos;
    }

    std::string method_frame(std::string_view payload, uint16_t channel = 0) {
        std::string f("\x01", 1);
        f += char(channel >> 8);
        f += char(channel);
        const uint32_t size = uint32_t(payload.size());
        f += char(size >> 24);
        f += char(size >> 16);
        f += char(size >> 8);
        f += char(size);
        f += payload;
        f += '\xCE';
        return f;
    }

    // One AMQP frame read slowly, whole: its class and method
    uint32_t read_frame(const net::connection& c, std::vector<uint8_t>& in, size_t& n) {
        n = 0;
        if (!slow_read(c, in.data(), 7)) {
            return 0;
        }
        const size_t size = size_t(in[3]) << 24 | size_t(in[4]) << 16 | size_t(in[5]) << 8 | in[6];
        if (7 + size + 1 > in.size() || !slow_read(c, in.data() + 7, size + 1)) {
            return 0;
        }
        n = 7 + size + 1;
        return in[0] == 1 && size >= 4 ? uint32_t(in[7]) << 24 | uint32_t(in[8]) << 16 | uint32_t(in[9]) << 8 | in[10] : 0;
    }

    // One BER element read slowly, whole: its size
    size_t read_ber(const net::connection& c, std::vector<uint8_t>& in) {
        if (!slow_read(c, in.data(), 2)) {
            return 0;
        }
        size_t len = in[1];
        size_t head = 2;
        if (len & 0x80) {
            const size_t k = len & 0x7F;
            if (k == 0 || k > 3 || !slow_read(c, in.data() + 2, k)) {
                return 0;
            }
            len = 0;
            for (size_t i = 0; i < k; ++i) {
                len = len << 8 | in[2 + i];
            }
            head += k;
        }
        if (head + len > in.size() || !slow_read(c, in.data() + head, len)) {
            return 0;
        }
        return head + len;
    }

    // An ldap bind through a peer whose receive buffer is small and reads
    // slowly; true when the request came whole with the password and the
    // bind succeeded
    template<class Bind>
    bool ldap_bind_slowly(const std::string& password, Bind bind) {
        auto l = net::tcp::listen("127.0.0.1:0");
        if (!l) {
            return false;
        }
        net::ldap::client::options o;
        o.security = net::ldap::security::none;
        o.timeout = 60s;   // a net, not a measure
        auto connecting = async::spawn(net::ldap::client::async_connect(sgcl::string("ldap://127.0.0.1:" + std::to_string(l->local_endpoint().port())), o));
        auto served = l->accept();
        auto c = connecting.wait();
        if (!served || !c) {
            return false;
        }
        small_buffers(served->fd());
        served->set_read_deadline(sgcl::clock::now() + 60s);
        auto binding = async::spawn(bind(*c));
        std::vector<uint8_t> in(password.size() + 4096);
        const size_t n = read_ber(*served, in);
        const bool whole = n && holds(in, n, password);
        const size_t head = in[1] & 0x80 ? 2 + (in[1] & 0x7F) : 2;
        const uint8_t id = n && in[head] == 0x02 && in[head + 1] == 1 ? in[head + 2] : 0;
        const uint8_t done[] = {0x30, 0x0C, 0x02, 0x01, id, 0x61, 0x07, 0x0A, 0x01, 0x00, 0x04, 0x00, 0x04, 0x00};   // bindResponse, success
        (void)served->write(span<const byte>(reinterpret_cast<const byte*>(done), sizeof done));
        auto bound = binding.wait();
        (void)c->close();
        (void)served->close();
        (void)l->close();
        return whole && bound.has_value();
    }
}

TEST(MessagingPartialWrites, AmqpStartOk) {
    const std::string password = password_of(256 * 1024);
    auto [a, b] = small_pair();
    b.set_read_deadline(sgcl::clock::now() + 60s);
    net::amqp::client::options o;
    o.user = sgcl::string("alice");
    o.password = crypto::secret_text(std::string_view(password));
    o.timeout = 60s;
    auto connecting = async::spawn(net::amqp::client::async_connect(a, sgcl::string("amqp://127.0.0.1/"), o));
    std::vector<uint8_t> in(password.size() + 8192);
    ASSERT_TRUE(slow_read(b, in.data(), 8));
    ASSERT_TRUE(b.write(span_of(method_frame(std::string_view("\x00\x0A\x00\x0A\x00\x09\x00\x00\x00\x00\x00\x00\x00\x05PLAIN\x00\x00\x00\x05" "en_US", 28)))));
    size_t n = 0;
    ASSERT_EQ(read_frame(b, in, n), 0x000A000Bu);
    EXPECT_TRUE(holds(in, n, std::string(1, '\0') + "alice" + std::string(1, '\0') + password));
    ASSERT_TRUE(b.write(span_of(method_frame(std::string_view("\x00\x0A\x00\x1E\x00\x00\x00\x02\x00\x00\x00\x00", 12)))));
    uint32_t m = 0;
    while ((m = read_frame(b, in, n)) != 0x000A0028u && m != 0) {
    }
    ASSERT_EQ(m, 0x000A0028u);
    ASSERT_TRUE(b.write(span_of(method_frame(std::string_view("\x00\x0A\x00\x29\x00", 5)))));
    auto c = connecting.wait();
    ASSERT_TRUE(c) << std::string(c.error().message().as_string_view());
    auto closing = async::spawn(c->async_close());
    while ((m = read_frame(b, in, n)) != 0x000A0032u && m != 0) {
    }
    (void)b.write(span_of(method_frame(std::string_view("\x00\x0A\x00\x33", 4))));
    EXPECT_TRUE(closing.wait());
    (void)b.close();
}

TEST(MessagingPartialWrites, MqttConnect) {
    const std::string password = password_of(65535);   // MQTT's longest (1.5.6)
    auto [a, b] = small_pair();
    b.set_read_deadline(sgcl::clock::now() + 60s);
    net::mqtt::client::options o;
    o.user = sgcl::string("alice");
    o.password = crypto::secret_text(std::string_view(password));
    o.timeout = 60s;
    auto connecting = async::spawn(net::mqtt::client::async_connect(a, o));
    std::vector<uint8_t> in(password.size() + 4096);
    ASSERT_TRUE(slow_read(b, in.data(), 2));
    ASSERT_EQ(in[0], 0x10);   // CONNECT
    size_t len = in[1] & 0x7F;
    size_t head = 2;
    for (unsigned shift = 7; in[head - 1] & 0x80; shift += 7) {
        ASSERT_LT(head, 5u);
        ASSERT_TRUE(slow_read(b, in.data() + head, 1));
        len |= size_t(in[head] & 0x7F) << shift;
        ++head;
    }
    ASSERT_LE(head + len, in.size());
    ASSERT_TRUE(slow_read(b, in.data() + head, len));
    EXPECT_TRUE(holds(in, head + len, std::string("\xFF\xFF", 2) + password));   // its length, then the password, at the packet's end
    ASSERT_TRUE(b.write(span_of(std::string_view("\x20\x03\x00\x00\x00", 5))));   // CONNACK v5, success
    auto c = connecting.wait();
    ASSERT_TRUE(c) << std::string(c.error().message().as_string_view());
    (void)c->close();
    (void)b.close();
}

TEST(MessagingPartialWrites, LdapBinds) {
    const std::string password = password_of(2 * 1024 * 1024);
    EXPECT_TRUE(ldap_bind_slowly(password, [&](const net::ldap::client& c) {
        return c.async_bind(sgcl::string("cn=admin,dc=example,dc=com"), crypto::secret_text(std::string_view(password)));
    }));
    EXPECT_TRUE(ldap_bind_slowly(password, [&](const net::ldap::client& c) {
        return c.async_bind_plain(sgcl::string("alice"), crypto::secret_text(std::string_view(password)));
    }));
}

// NATS: PUB <subject> <#bytes>\r\n<payload>\r\n (the protocol's
// documentation, "PUB"), the same bytes for every form
TEST(MessagingPartialWrites, NatsPublishPutsTheProtocolsBytes) {
    const std::string payload = wire_payload();
    auto [a, b] = small_pair();
    b.set_read_deadline(sgcl::clock::now() + 60s);
    net::nats::client::options o;
    o.timeout = 60s;
    auto connecting = async::spawn(net::nats::client::async_connect(a, o));
    ASSERT_TRUE(b.write(span_of("INFO {\"server_id\":\"W\",\"max_payload\":1048576,\"headers\":true}\r\n")));
    ASSERT_EQ(read_line(b).rfind("CONNECT ", 0), 0u);
    ASSERT_EQ(read_line(b), "PING\r\n");
    ASSERT_TRUE(b.write(span_of("PONG\r\n")));
    auto c = connecting.wait();
    ASSERT_TRUE(c) << std::string(c.error().message().as_string_view());
    const std::string want = "PUB wire " + std::to_string(payload.size()) + "\r\n" + payload + "\r\n";
    each_wire_form(payload, [&](const char* what, auto with) {
        auto sending = async::spawn(with([&](const auto& p) { return c->async_publish("wire", p); }));
        EXPECT_EQ(read_exactly(b, want.size()), want) << what;
        EXPECT_TRUE(sending.wait()) << what;
        auto sync = std::thread([&] { (void)with([&](const auto& p) { return c->publish("wire", p); }); });
        EXPECT_EQ(read_exactly(b, want.size()), want) << what;
        sync.join();
    });
    (void)c->close();
    (void)b.close();
}

// AMQP 0-9-1: basic.publish (§1.8.3.7) on channel 1, its content header
// (§4.2.6: class 60, weight 0, the body size, no property flags) and the body
// in frames of frame_max - 8 bytes (§4.2.3; 131072 offered and asked for)
TEST(MessagingPartialWrites, AmqpPublishPutsTheProtocolsBytes) {
    const std::string payload = wire_payload();
    auto [a, b] = small_pair();
    b.set_read_deadline(sgcl::clock::now() + 60s);
    net::amqp::client::options o;
    o.timeout = 60s;
    o.heartbeat = duration();
    auto connecting = async::spawn(net::amqp::client::async_connect(a, sgcl::string("amqp://127.0.0.1/"), o));
    std::vector<uint8_t> in(payload.size() + 8192);
    ASSERT_TRUE(slow_read(b, in.data(), 8));
    ASSERT_TRUE(b.write(span_of(method_frame(std::string_view("\x00\x0A\x00\x0A\x00\x09\x00\x00\x00\x00\x00\x00\x00\x05PLAIN\x00\x00\x00\x05" "en_US", 28)))));
    size_t n = 0;
    ASSERT_EQ(read_frame(b, in, n), 0x000A000Bu);
    ASSERT_TRUE(b.write(span_of(method_frame(std::string_view("\x00\x0A\x00\x1E\x00\x00\x00\x02\x00\x00\x00\x00", 12)))));   // tune: frame_max 131072
    uint32_t m = 0;
    while ((m = read_frame(b, in, n)) != 0x000A0028u && m != 0) {
    }
    ASSERT_EQ(m, 0x000A0028u);
    ASSERT_TRUE(b.write(span_of(method_frame(std::string_view("\x00\x0A\x00\x29\x00", 5)))));
    auto c = connecting.wait();
    ASSERT_TRUE(c) << std::string(c.error().message().as_string_view());
    auto opening = async::spawn(c->async_open_channel());
    ASSERT_EQ(read_frame(b, in, n), 0x0014000Au);   // channel.open
    ASSERT_TRUE(b.write(span_of(method_frame(std::string_view("\x00\x14\x00\x0B\x00\x00\x00\x00", 8), 1))));   // channel.open-ok
    auto ch = opening.wait();
    ASSERT_TRUE(ch) << std::string(ch.error().message().as_string_view());
    std::string want = method_frame(std::string_view("\x00\x3C\x00\x28\x00\x00\x00\x02q1\x00", 11), 1);   // reserved, exchange "", routing key "q1", bits 0
    auto u64 = [](uint64_t v) {
        std::string s;
        for (int i = 7; i >= 0; --i) {
            s += char(v >> (8 * i));
        }
        return s;
    };
    auto frame = [&](char type, std::string_view body) {
        std::string f(1, type);
        f += std::string("\x00\x01", 2);
        f += u64(body.size()).substr(4);
        f += body;
        f += '\xCE';
        return f;
    };
    want += frame('\x02', std::string("\x00\x3C\x00\x00", 4) + u64(payload.size()) + std::string("\x00\x00", 2));
    for (size_t off = 0; off < payload.size(); off += 131072 - 8) {
        want += frame('\x03', std::string_view(payload).substr(off, 131072 - 8));
    }
    each_wire_form(payload, [&](const char* what, auto with) {
        auto sending = async::spawn(with([&](const auto& p) { return ch->async_publish("", "q1", p); }));
        EXPECT_EQ(read_exactly(b, want.size()), want) << what;
        EXPECT_TRUE(sending.wait()) << what;
        auto sync = std::thread([&] { (void)with([&](const auto& p) { return ch->publish("", "q1", p); }); });
        EXPECT_EQ(read_exactly(b, want.size()), want) << what;
        sync.join();
    });
    auto closing = async::spawn(c->async_close());
    while ((m = read_frame(b, in, n)) != 0x000A0032u && m != 0) {
    }
    (void)b.write(span_of(method_frame(std::string_view("\x00\x0A\x00\x33", 4))));
    EXPECT_TRUE(closing.wait());
    (void)b.close();
}

// MQTT 5: PUBLISH of QoS 0 (§3.3): 0x30, the remaining length (a variable
// byte integer, §1.5.5), the topic as a UTF-8 string (§1.5.4), the
// properties' length 0, the payload; no alias (the CONNACK allows none)
TEST(MessagingPartialWrites, MqttPublishPutsTheProtocolsBytes) {
    const std::string payload = wire_payload();
    auto [a, b] = small_pair();
    b.set_read_deadline(sgcl::clock::now() + 60s);
    net::mqtt::client::options o;
    o.timeout = 60s;
    o.keep_alive = duration();
    auto connecting = async::spawn(net::mqtt::client::async_connect(a, o));
    std::vector<uint8_t> in(4096);
    ASSERT_TRUE(slow_read(b, in.data(), 2));
    ASSERT_EQ(in[0], 0x10);   // CONNECT
    size_t len = in[1] & 0x7F;
    size_t head = 2;
    for (unsigned shift = 7; in[head - 1] & 0x80; shift += 7) {
        ASSERT_TRUE(slow_read(b, in.data() + head, 1));
        len |= size_t(in[head] & 0x7F) << shift;
        ++head;
    }
    ASSERT_TRUE(slow_read(b, in.data() + head, len));
    ASSERT_TRUE(b.write(span_of(std::string_view("\x20\x03\x00\x00\x00", 5))));   // CONNACK v5, success
    auto c = connecting.wait();
    ASSERT_TRUE(c) << std::string(c.error().message().as_string_view());
    const size_t remaining = 2 + 4 + 1 + payload.size();   // topic "wire", properties' length, payload
    std::string want(1, '\x30');
    for (size_t r = remaining;;) {
        const uint8_t byte_of = uint8_t(r & 0x7F);
        r >>= 7;
        want += char(byte_of | (r ? 0x80 : 0));
        if (!r) {
            break;
        }
    }
    want += std::string("\x00\x04wire\x00", 7);
    want += payload;
    each_wire_form(payload, [&](const char* what, auto with) {
        auto sending = async::spawn(with([&](const auto& p) { return c->async_publish("wire", p); }));
        EXPECT_EQ(read_exactly(b, want.size()), want) << what;
        EXPECT_TRUE(sending.wait()) << what;
        auto sync = std::thread([&] { (void)with([&](const auto& p) { return c->publish("wire", p); }); });
        EXPECT_EQ(read_exactly(b, want.size()), want) << what;
        sync.join();
    });
    (void)c->close();
    (void)b.close();
}
