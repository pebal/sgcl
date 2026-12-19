//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A client's close() where the workers cannot start (DESIGN 1130): the close
// ends the session through one walk of wakes (mqtt_end: every publication
// waiting for its acknowledgement, the receivers, the end), which stopped at
// the first wake that threw (rule 5 of async: the workers stopped and their
// start refused) and left the publications after it waiting for good. Now
// the walk finishes and the first error is thrown after it, the close done
// all the same. A broker's publish() on a program's thread routes the
// message to every session through one walk of wakes of the sessions'
// writers (broker_route), which stopped at the first wake that threw and
// never gave the message to the sessions after it; now it finishes the walk
// and throws the first error after it
#include <tests/types.h>
#include <tests/common/eventually.h>
#include <tests/common/refused_start.h>
#include <sgcl/core/thread.h>
#include <sgcl/net/mqtt/client.h>
#include <tests/net/mqtt/helpers.h>

#include <array>
#include <atomic>
#include <system_error>

namespace {
    namespace mqtt = sgcl::net::mqtt;

    // The far end read on a thread of its own until the test closes it: the
    // in-memory pipe hands a write over to a read, so the client's writes
    // (its CONNECT, its requests) go through while nobody answers them
    struct Drain {
        net::connection far;
        std::atomic<size_t> received = {0};   // the bytes the client wrote
        sgcl::thread reader;

        explicit Drain(const net::connection& c)
        : far(c), reader([c, this] {
            std::array<byte, 512> buf;
            while (auto n = c.read(span<byte>(buf))) {
                received += *n;
            }
        }) {
        }

        Drain(const Drain&) = delete;
        Drain& operator=(const Drain&) = delete;

        ~Drain() {
            (void)far.close();
            reader.join();
        }
    };

    async::task<bool> publish_fails(mqtt::client c, std::atomic<int>* waiting) {
        ++*waiting;
        auto r = co_await c.async_publish(sgcl::string("t"), sgcl::string("x"), mqtt::qos::at_least_once);
        co_return !r;
    }
}

TEST(MqttRefusedWakes, ACloseWhereTheWorkersCannotStartEndsEveryPublication) {
    auto [near, far] = net::connection::in_memory();
    Drain drain(far);
    sgcl::thread server([far] {   // the CONNACK, handed over to the connect's read: v5, accepted, no session, no properties
        const uint8_t connack[] = {0x20, 0x03, 0x00, 0x00, 0x00};
        (void)far.write(span<const byte>(reinterpret_cast<const byte*>(connack), sizeof connack));
    });
    mqtt::client::options o;
    o.timeout = duration::zero();   // no acknowledgement's timeout: only the close ends a publication
    auto c = mqtt::client::connect(near, o);
    server.join();
    ASSERT_TRUE(c) << c.error().message();
    const size_t connected = drain.received.load();   // the CONNECT
    std::atomic<int> waiting = {0};   // nobody acknowledges: both publications wait for their PUBACK
    auto p1 = async::spawn(publish_fails(*c, &waiting));
    auto p2 = async::spawn(publish_fails(*c, &waiting));
    // both PUBLISH packets written (v5, QoS 1, topic "t", payload "x": 9 bytes each): each waits for its PUBACK
    ASSERT_TRUE(test_wait::eventually([&] { return waiting.load() == 2 && drain.received.load() >= connected + 18; }));
    int threw = 0;
    {
        sgcl_test::RefusedStart refused;
        try {
            (void)c->close();
        } catch (const std::system_error&) {
            ++threw;   // rule 5 of async: the close done all the same, its first refused wake thrown after it
        }
        EXPECT_GE(sgcl_test::refused_starts.load(), 1) << "the close woke nobody: the case was not reached";
    }
    EXPECT_EQ(threw, 1);
    (void)async::scheduler::workers();
    EXPECT_TRUE(test_wait::eventually([&] { return p1.done() && p2.done(); })) << "a publication the close's walk skipped was never woken";
    if (p1.done() && p2.done()) {
        EXPECT_TRUE(p1.wait());
        EXPECT_TRUE(p2.wait());
    }
    async::scheduler::stop();
}

TEST(MqttRefusedWakes, ABrokersPublishWhereTheWorkersCannotStartReachesEverySession) {
    mqtt_test::Broker b;
    auto x = b.connect();
    auto y = b.connect();
    ASSERT_TRUE(x.subscribe(sgcl::string("t")));
    ASSERT_TRUE(y.subscribe(sgcl::string("t")));
    int threw = 0;
    {
        sgcl_test::RefusedStart refused;   // the workers stopped after the sessions' steps: each writer waits for a message
        try {
            EXPECT_TRUE(b.b.publish(mqtt::message("t", "1")));
        } catch (const std::system_error&) {
            ++threw;   // rule 5 of async: the message given to every session, the first refused wake thrown after
        }
        EXPECT_GE(sgcl_test::refused_starts.load(), 1) << "the publish woke nobody: the case was not reached";
    }
    EXPECT_EQ(threw, 1);
    (void)async::scheduler::workers();
    auto mx = mqtt_test::next(x);
    auto my = mqtt_test::next(y);
    ASSERT_TRUE(mx && my) << "a session the publish's walk skipped never got the message";
    EXPECT_EQ(mqtt_test::str(mx->text()), "1");
    EXPECT_EQ(mqtt_test::str(my->text()), "1");
}
