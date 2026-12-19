//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// An expected of a member of family::bytes passed whole to a function or
// constructor that keeps the member's bytes (DESIGN 1078, 1079): the bytes
// are kept as the member form keeps them, with their owner, no copy, as
// `f(*e)` keeps them; before 1079 the expected converted to the span form and
// was copied once (DESIGN 1011). Shown here for every pair whose result
// holds the bytes: codec's frames (decode_frames, gif, png and webp), the
// archives of zip and 7z (from, each arity), compound_file::read, the
// messages of mqtt and nats, and amqp's bytes field (an expected<string>
// shared). The expected is passed as a named object and as a temporary; the
// source and the expected are gone, a collection runs, and the buffer the
// value owned is still alive and read where it lies (a copy would leave it
// unreachable). The clients' forms are shown over their test servers
// (tests/net/{mqtt,nats,amqp}/payload.cpp). This file compiles on the code
// before 1079 too, where every check of a kept buffer fails.
#include <tests/types.h>

#include <sgcl/codec/decode.h>
#include <sgcl/codec/gif.h>
#include <sgcl/codec/png.h>
#include <sgcl/codec/webp.h>
#include <sgcl/compress/sevenzip.h>
#include <sgcl/compress/zip.h>
#include <sgcl/core/collector.h>
#include <sgcl/core/weak_ptr.h>
#include <sgcl/encoding/compound_file.h>
#include <sgcl/io/file.h>
#include <sgcl/io/stream.h>
#include <sgcl/net/amqp/types.h>
#include <sgcl/net/mqtt/types.h>
#include <sgcl/net/nats/types.h>

#include <cstring>
#include <string>

using namespace sgcl;

namespace {
    using bytes_result = expected<vector<byte>, io::error>;

    // An expected of a vector of its own holding a copy of `file`, as
    // io::read_file gives one: the value's buffer and its bytes noted
    bytes_result read_into(const vector<byte>& file, weak_ptr<const void>& buffer, const byte*& bytes) {
        bytes_result r = vector<byte>(from_range, file);
        buffer = r->as_slice().owner();
        bytes = r->data();
        return r;
    }

    vector<byte> bytes_of(const std::string& s) {
        vector<byte> v;
        v.resize(s.size());
        std::memcpy(v.data(), s.data(), s.size());
        return v;
    }

    // Three canvases of 6x4, four colours, as frames
    vector<codec::frame> canvases() {
        static constexpr uint8_t colors[4][3] = {{200, 30, 30}, {30, 200, 30}, {30, 30, 200}, {240, 240, 240}};
        vector<codec::frame> out;
        for (uint32_t k = 0; k < 3; ++k) {
            codec::image im(6, 4, codec::pixel_format::rgba8);
            for (uint32_t y = 0; y < 4; ++y) {
                auto row = im.row(y);
                for (uint32_t x = 0; x < 6; ++x) {
                    const auto& c = colors[(x + y + k) % 4];
                    row[x * 4 + 0] = byte(c[0]);
                    row[x * 4 + 1] = byte(c[1]);
                    row[x * 4 + 2] = byte(c[2]);
                    row[x * 4 + 3] = byte(255);
                }
            }
            out.push_back({im, duration(std::chrono::milliseconds(100))});
        }
        return out;
    }

    size_t frames_read(const expected<codec::frames, codec::error>& f) {
        if (!f) {
            return 0;
        }
        codec::frames clip = *f;
        size_t n = 0;
        for (;;) {
            auto next = clip.next();
            if (!next || !*next) {
                return next ? n : 0;
            }
            ++n;
        }
    }

    vector<byte> zip_file() {
        io::buffer b;
        compress::zip::writer w{io::writer(b)};
        EXPECT_TRUE(w.add(string("a.txt"), span<const byte>(bytes_of("kept").as_span())));
        EXPECT_TRUE(w.close());
        return vector<byte>(from_range, b.data());
    }

    vector<byte> sevenzip_file() {
        io::buffer b;
        compress::sevenzip::writer w(b, compress::sevenzip::options{.level = 1});
        EXPECT_TRUE(w.add("a.txt", span<const byte>(bytes_of("kept").as_span())));
        EXPECT_TRUE(w.close());
        return vector<byte>(from_range, b.data());
    }

    vector<byte> compound_file_bytes() {
        encoding::compound_file_writer w;
        EXPECT_TRUE(w.add_stream("s", bytes_of(std::string(5000, 'k'))));
        return w.to_bytes().value();
    }

    // The bytes of `file`, given to `call` as an expected passed whole
    // (named, or a temporary), the source and the expected gone before a
    // collection: whether the buffer the value owned is still alive while
    // the result is held, and `check` of the result after the collection
    template<class R, class Call, class Check>
    bool keeps_the_buffer(const vector<byte>& file, bool temporary, Call call, Check check) {
        weak_ptr<const void> buffer;
        optional<R> held;
        off_frame([&] {
            const byte* bytes = nullptr;
            if (temporary) {
                held.emplace(call(read_into(file, buffer, bytes)));
            } else {
                const bytes_result e = read_into(file, buffer, bytes);
                held.emplace(call(e));
            }
        });
        collector::clear_stack();
        collector::force_collect(true);
        const bool alive = !buffer.expired();
        bool read = false;
        off_frame([&] { read = check(*held); });
        EXPECT_TRUE(read);
        held.reset();
        collector::clear_stack();
        collector::force_collect(true);
        EXPECT_TRUE(buffer.expired());
        return alive;
    }

    using frames_result = expected<codec::frames, codec::error>;
}

TEST(ExpectedKept_Tests, CodecFramesKeepTheValuesBuffer) {
    const vector<byte> gif = codec::gif::encode(canvases(), {.dither = false}).value();
    const vector<byte> apng = codec::png::encode(canvases()).value();
    const vector<byte> webp = codec::webp::encode(canvases(), {.lossless = true}).value();
    auto three = [](const frames_result& f) { return frames_read(f) == 3; };
    for (bool temporary : {false, true}) {
        EXPECT_TRUE(keeps_the_buffer<frames_result>(gif, temporary, [](auto&& e) { return codec::decode_frames(std::forward<decltype(e)>(e)); }, three))
            << temporary;
        EXPECT_TRUE(keeps_the_buffer<frames_result>(apng, temporary, [](auto&& e) { return codec::decode_frames(std::forward<decltype(e)>(e)); }, three))
            << temporary;
        EXPECT_TRUE(keeps_the_buffer<frames_result>(gif, temporary, [](auto&& e) { return codec::gif::frames(std::forward<decltype(e)>(e)); }, three))
            << temporary;
        EXPECT_TRUE(keeps_the_buffer<frames_result>(apng, temporary, [](auto&& e) { return codec::png::frames(std::forward<decltype(e)>(e)); }, three))
            << temporary;
        EXPECT_TRUE(keeps_the_buffer<frames_result>(webp, temporary, [](auto&& e) { return codec::webp::frames(std::forward<decltype(e)>(e)); }, three))
            << temporary;
    }
}

TEST(ExpectedKept_Tests, ArchivesKeepTheValuesBuffer) {
    using zip_result = expected<compress::zip::archive, compress::error>;
    using sevenzip_result = expected<compress::sevenzip::archive, compress::error>;
    const vector<byte> z = zip_file();
    const vector<byte> s = sevenzip_file();
    auto one_zip = [](const zip_result& a) {
        if (!a || a->entries().size() != 1) {
            return false;
        }
        auto r = a->reader("a.txt");
        auto all = r ? r->read_all() : expected<vector<byte>, io::error>(unexpected(io::error()));
        return all && string(*all) == "kept";
    };
    auto one_7z = [](const sevenzip_result& a) {
        if (!a || a->entries().size() != 1) {
            return false;
        }
        auto all = a->read("a.txt");
        return all && string(*all) == "kept";
    };
    const compress::limits l;
    const compress::zip::options zo;
    const compress::sevenzip::options so;
    for (bool temporary : {false, true}) {
        EXPECT_TRUE(keeps_the_buffer<zip_result>(z, temporary, [](auto&& e) { return compress::zip::archive::from(std::forward<decltype(e)>(e)); }, one_zip));
        EXPECT_TRUE(keeps_the_buffer<zip_result>(z, temporary, [&](auto&& e) { return compress::zip::archive::from(std::forward<decltype(e)>(e), l); }, one_zip));
        EXPECT_TRUE(keeps_the_buffer<zip_result>(z, temporary, [&](auto&& e) { return compress::zip::archive::from(std::forward<decltype(e)>(e), zo); }, one_zip));
        EXPECT_TRUE(keeps_the_buffer<sevenzip_result>(s, temporary, [](auto&& e) { return compress::sevenzip::archive::from(std::forward<decltype(e)>(e)); }, one_7z));
        EXPECT_TRUE(keeps_the_buffer<sevenzip_result>(s, temporary, [&](auto&& e) { return compress::sevenzip::archive::from(std::forward<decltype(e)>(e), l); },
                                                      one_7z));
        EXPECT_TRUE(keeps_the_buffer<sevenzip_result>(s, temporary, [&](auto&& e) { return compress::sevenzip::archive::from(std::forward<decltype(e)>(e), so); },
                                                      one_7z));
    }
}

TEST(ExpectedKept_Tests, CompoundFileKeepsTheValuesBuffer) {
    using result = expected<encoding::compound_file, encoding::error>;
    const vector<byte> f = compound_file_bytes();
    auto one_stream = [](const result& c) {
        if (!c) {
            return false;
        }
        auto s = c->stream("s");
        return s && s->size() == 5000 && (*s)[4999] == byte('k');
    };
    for (bool temporary : {false, true}) {
        EXPECT_TRUE(keeps_the_buffer<result>(f, temporary, [](auto&& e) { return encoding::compound_file::read(std::forward<decltype(e)>(e)); }, one_stream));
    }
}

// The messages keep the payload where the value has it: the message's data()
// is the value's, and stays alive with the message
TEST(ExpectedKept_Tests, MessagesKeepTheValuesBuffer) {
    const vector<byte> payload = bytes_of(std::string(3000, 'm'));
    auto all_m = [](const auto& m) {
        const auto& p = [&]() -> const slice<const byte>& {
            if constexpr (requires { m.payload; }) {
                return m.payload;
            } else {
                return m.data;
            }
        }();
        return p.size() == 3000 && p[0] == byte('m') && p[2999] == byte('m');
    };
    for (bool temporary : {false, true}) {
        EXPECT_TRUE(keeps_the_buffer<net::mqtt::message>(payload, temporary,
                                                         [](auto&& e) { return net::mqtt::message("t", std::forward<decltype(e)>(e)); }, all_m));
        EXPECT_TRUE(keeps_the_buffer<net::nats::message>(payload, temporary,
                                                         [](auto&& e) { return net::nats::message("s", std::forward<decltype(e)>(e)); }, all_m));
    }
    // the data() of the message is the value's
    weak_ptr<const void> buffer;
    const byte* bytes = nullptr;
    const bytes_result e = read_into(payload, buffer, bytes);
    const net::mqtt::message m("t", e);
    EXPECT_EQ(m.payload.data(), e->data());
    const net::nats::message n("s", e);
    EXPECT_EQ(n.data.data(), e->data());
    const net::mqtt::message t("t", read_into(payload, buffer, bytes), net::mqtt::qos::at_least_once, true);
    EXPECT_EQ(t.payload.data(), bytes);
    EXPECT_EQ(t.qos, net::mqtt::qos::at_least_once);
    EXPECT_TRUE(t.retain);
    const net::nats::message u("s", read_into(payload, buffer, bytes));
    EXPECT_EQ(u.data.data(), bytes);
}

// amqp's bytes field of an expected<string> whole shares the string, as
// field::bytes(*e) does; a vector<byte> is copied either way (the field keeps
// a whole string only)
TEST(ExpectedKept_Tests, AmqpBytesFieldSharesAStringWhole) {
    const string s(std::string(100, 'x'));
    const expected<string, io::error> e = s;
    const auto f = net::amqp::field::bytes(e);
    ASSERT_TRUE(f.as_bytes());
    EXPECT_EQ(reinterpret_cast<const char*>(f.as_bytes()->data()), s.data());
    const auto g = net::amqp::field::bytes(expected<string, io::error>(s));
    ASSERT_TRUE(g.as_bytes());
    EXPECT_EQ(reinterpret_cast<const char*>(g.as_bytes()->data()), s.data());
}
