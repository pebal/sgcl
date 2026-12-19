//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The memory survey, part 2 (DESIGN 558): B10, a PUBLISH's payload copied
// on its way through the codec (twice when a packet is decoded into a
// message, three times when a message is encoded for a subscriber, as the
// broker does it for each one: broker_publish_bytes is mqtt_publish_of then
// mqtt_encode), measured on the test thread per payload byte; and the MQTT
// part of B17, the client's read buffer keeping the largest packet's
// capacity, read through a link of the test's own (detail::MqttLink: the
// reader hands its buffer to fill(), which notes its capacity). Fixed by
// close-net: the payload a view of the packet's bytes, a PUBLISH written
// once into a string of its exact size, the buffer given back when read out.
#include <src/net/mqtt/detail/messages.h>
#include <tests/types.h>
#include <tests/common/memory_meter.h>
#include <sgcl/net/mqtt.h>
// the library's own states the test reads (DESIGN 571 point 2: src/, never installed)
#include <src/net/mqtt/client_state.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

using namespace sgcl;

namespace {
    namespace md = sgcl::net::mqtt::detail;
    namespace mqtt = sgcl::net::mqtt;

    // A message of n bytes of payload, QoS 0, to "survey/t"
    mqtt::message mqtt_survey_message(size_t n) {
        mqtt::message m;
        m.topic = sgcl::string("survey/t");
        m.payload = vector<byte>(n);
        return m;
    }

    // Its PUBLISH (MQTT 5)
    std::string mqtt_survey_publish(size_t n) {
        md::MqttPacket p;
        p.type = md::packet::publish;
        p.qos = 0;
        p.topic = "survey/t";
        const std::string payload(n, 'q');   // the packet's payload views it
        p.payload = payload;
        return md::mqtt_encode(p, 5);
    }

    void mqtt_survey_print(const char* what, const memory_linearity::Result& r) {
        std::printf("memory-survey B10 %s: input=%zu peak=%zu allocated=%zu input_k=%zu peak_k=%zu allocated_k=%zu peak_per_unit=%.3f allocated_per_unit=%.3f\n", what, r.n,
                    r.at_n.peak_bytes, r.at_n.allocated_bytes, r.n * r.o.factor, r.at_kn.peak_bytes, r.at_kn.allocated_bytes, r.peak_per_unit, r.allocated_per_unit);
    }

    // A link whose reads are the pieces given, in order (a fill never
    // crosses a piece's end), then the end; the capacity of the reader's
    // buffer noted at each fill (before it appends), at the first fill of
    // each piece and at the end
    class MqttSurveyLink final : public md::MqttLink {
    public:
        using families = sgcl::families<io::family::closer>;

    public:
        explicit MqttSurveyLink(std::vector<std::string> pieces)
        : piece_capacity(pieces.size(), 0)
        , _pieces(std::move(pieces)) {
        }

        std::vector<size_t> piece_capacity;
        size_t end_capacity = 0;
        size_t largest_capacity = 0;
        bool ended = false;

        async::task<expected<size_t, io::error>> fill(sgcl::detail::CountedString& buf) noexcept override {
            largest_capacity = std::max(largest_capacity, buf.capacity());
            if (_piece >= _pieces.size()) {
                ended = true;
                end_capacity = buf.capacity();
                co_return size_t(0);
            }
            if (_at == 0) {
                piece_capacity[_piece] = buf.capacity();
            }
            const std::string& p = _pieces[_piece];
            const size_t n = std::min<size_t>(16384, p.size() - _at);   // a read of the stream link's block (MqttBlock)
            buf.append(p.data() + _at, n);
            _at += n;
            if (_at == p.size()) {
                ++_piece;
                _at = 0;
            }
            co_return n;
        }

        async::task<expected<void, io::error>> send(span<const byte>) noexcept override {
            co_return expected<void, io::error>();
        }

        expected<void, io::error> close() noexcept override {
            return {};
        }

        void read_deadline(time_point) noexcept override {
        }

        net::endpoint remote() const noexcept override {
            return net::endpoint();
        }

    private:
        std::vector<std::string> _pieces;
        size_t _piece = 0;
        size_t _at = 0;
    };
}

// memory survey B10: measured 3.0 B per payload byte (encode) on 675b0e0e2; fixed by close-net
// A message of n bytes encoded as the PUBLISH a subscriber gets (the
// broker's broker_publish_bytes: mqtt_publish_of, then mqtt_encode): today
// mqtt_publish_of copies the payload into MqttPacket::payload, the body's
// writer appends it to its own string and mqtt_finish appends that to the
// packet's string, the three alive together: about 3 bytes held and 3
// allocated per payload byte. The fix (part 1) writes the PUBLISH straight
// from the message into one string of its exact size: 1 byte per payload
// byte, plus the allocator's rounding of a large block (macOS rounds a
// block past 128 KiB up to its 16 KiB page: under 7% at 256 KiB, the
// second size here) and the header's few bytes: at most 1.25. n = 64 KiB,
// then 256 KiB. Counted: the test thread's unmanaged memory (the codec's
// strings), in Release and Debug.
TEST(MqttMemorySurvey, B10_APublishIsEncodedWithThreeCopies) {
    auto r = memory_linearity::measure([](size_t n) { return mqtt_survey_message(n); },
                                       [](const mqtt::message& m) { return md::mqtt_encode(md::mqtt_publish_of(m), 5); },
                                       memory_linearity::Options{.n = 64 * 1024, .peak_per_unit = 1.25, .allocated_per_unit = 1.25, .which = memory_linearity::memory::unmanaged});
    if (r.skipped) {
        GTEST_SKIP() << r.reason;
    }
    mqtt_survey_print("encode", r);
    EXPECT_TRUE(r.ok) << r.describe();
}

// memory survey B10: measured 2.0 B per payload byte (decode, Debug) on 675b0e0e2; fixed by close-net
// A PUBLISH of n bytes of payload decoded into the message a subscriber or
// the broker's router takes (mqtt_decode, then mqtt_message_of, as the
// client's reader and the broker do): today mqtt_decode copies the payload
// into MqttPacket::payload (unmanaged) and mqtt_message_of copies it again
// into the message's managed vector: 2 bytes held and allocated per payload
// byte. The fix (part 1) decodes the payload as a view of the packet's
// bytes and builds the message once: 1 byte (the message's own payload),
// plus the rounding of large blocks as above: at most 1.25. n = 64 KiB, then
// 256 KiB. Counted: the test thread's unmanaged and managed memory summed
// (managed in Debug only: the test skips itself in Release).
TEST(MqttMemorySurvey, B10_APublishIsDecodedWithTwoCopies) {
    {
        // the packet the measured call decodes reads whole, its payload back
        const std::string bytes = mqtt_survey_publish(1000);
        size_t header = 0, total = 0;
        ASSERT_EQ(md::mqtt_frame(bytes, header, total), 1);
        ASSERT_EQ(total, bytes.size());
        md::MqttPacket p;
        uint8_t reason = 0;
        ASSERT_TRUE(md::mqtt_decode(uint8_t(bytes[0]), std::string_view(bytes).substr(header, total - header), 5, p, reason));
        EXPECT_EQ(md::mqtt_message_of(p.topic, p.payload, p.qos, p.retain, p.props).payload.size(), 1000u);
    }
    auto r = memory_linearity::measure([](size_t n) { return mqtt_survey_publish(n); },
                                       [](const std::string& bytes) {
                                           size_t header = 0, total = 0;
                                           (void)md::mqtt_frame(bytes, header, total);   // whole: gen made it
                                           md::MqttPacket p;
                                           uint8_t reason = 0;
                                           (void)md::mqtt_decode(uint8_t(bytes[0]), std::string_view(bytes).substr(header, total - header), 5, p, reason);   // checked once above
                                           return md::mqtt_message_of(p.topic, p.payload, p.qos, p.retain, p.props);
                                       },
                                       memory_linearity::Options{.n = 64 * 1024, .peak_per_unit = 1.25, .allocated_per_unit = 1.25});
    if (r.skipped) {
        GTEST_SKIP() << r.reason;
    }
    mqtt_survey_print("decode", r);
    EXPECT_TRUE(r.ok) << r.describe();
}

// memory survey B17: measured 8.4 MB read buffer kept after one 8 MiB packet on 675b0e0e2; fixed by close-net
// The client's reader (detail::mqtt_read_loop) given a PUBLISH of 8 MiB,
// then three of 100 bytes in a read of their own, then the end. Its buffer
// (a std::string the reader hands to MqttLink::fill) grew by 16 KiB fills
// to >= 8 MiB and is only erased from the front: it keeps >= 8 MiB while
// the small packets come and at the end. The fix swaps it for an empty one
// when it is read out and its capacity is past 1 MiB: the reader then holds
// at most 1 MiB. Counted: the buffer's capacity as fill() sees it (on the
// reader's thread; the value is read on the test thread after the end).
TEST(MqttMemorySurvey, B17_TheReadBufferKeepsTheLargestPacket) {
    constexpr size_t N = size_t(8) << 20;
    const std::string small = mqtt_survey_publish(100) + mqtt_survey_publish(100) + mqtt_survey_publish(100);
    tracked_ptr link = make_tracked<MqttSurveyLink>(std::vector<std::string>{mqtt_survey_publish(N), small});
    tracked_ptr s = make_tracked<md::MqttClientState>(size_t(16));
    s->link = tracked_ptr<md::MqttLink>(link);
    md::mqtt_read_loop(s, sgcl::detail::CountedString()).wait();
    ASSERT_TRUE(link->ended);
    const size_t after_big = link->piece_capacity[1];
    const size_t retained = link->end_capacity;
    std::printf("memory-survey B17 mqtt: input=%zu packet=%zu capacity_after_big=%zu retained=%zu largest=%zu bound=%d\n", N + small.size(), N, after_big, retained,
                link->largest_capacity, 1 << 20);
    EXPECT_LE(after_big, size_t(1) << 20);
    EXPECT_LE(retained, size_t(1) << 20);
}
