//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::amqp's codec on any bytes; the first byte picks what the rest is:
//   0  a field table: one that reads is written back and reads the same;
//      the reader's loop (package 1213) reads the table, and the bytes as
//      one value, as the calls a level did (old_table, old_value below,
//      copied from 7a884e739): the same verdict, bytes and place
//   1  the basic class's properties: the same round trip
//   2  frames: each head read, its payload as a method's arguments (the
//      domains in turn), a content header's properties
//   3  the client's reader (amqp_read_loop) on a channel, its connection's
//      reads in pieces of 1 + 13 x (third byte) bytes (at least a 1024th of
//      the input; the feed reads the frameless way, as a socket does:
//      tests/net/feed_connection.h): with the second byte even, a delivery of the rest as its
//      body in frames of 1 + 37 x (second byte / 2) bytes (at least a
//      512th), which the reader hands its consumer whole (streaming ==
//      one-shot), in a string of its own that text() gives back (DESIGN
//      1037), and keeps nothing of on the channel; odd, the rest as the
//      frames that follow a basic.deliver, the reader never past them
// The readers run on libFuzzer's own bytes (their end the input's) or a
// malloc'd block of exactly the bytes written, never a managed copy: a
// read past the end is ASan's to see.
// Built with libFuzzer (tests/fuzz/run.sh tests/net/fuzz/amqp_fuzz.cpp) or
// replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/net/amqp.h>
#include <src/net/amqp/detail/codec.h>

#include <sgcl/async.h>
#include <tests/net/feed_connection.h>
// the library's own states the test reads (DESIGN 571 point 2: src/, never installed)
#include <src/net/amqp/client_state.h>
#include <src/net/connection_state.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

namespace {
    using namespace sgcl;
    namespace ad = sgcl::net::amqp::detail;
    namespace amqp = sgcl::net::amqp;
    using amqp::field;

    // The bytes in a malloc'd block of exactly their size
    class Exact {
    public:
        explicit Exact(std::string_view s)
        : _p(static_cast<char*>(std::malloc(s.size()))), _n(s.size()) {
            std::copy_n(s.data(), s.size(), _p);
        }

        Exact(const Exact&) = delete;
        Exact& operator=(const Exact&) = delete;

        ~Exact() {
            std::free(_p);
        }

        std::string_view view() const noexcept {
            return std::string_view(_p, _n);
        }

    private:
        char* _p;
        size_t _n;
    };

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    // The reader's table and value as they were before package 1213: one
    // call a level, TableDepth levels (the value's first act, _nbits = 0,
    // is u8's own)
    field old_value(ad::AmqpReader& in, int depth);

    amqp::table old_table(ad::AmqpReader& in, int depth) {
        amqp::table out;
        std::string_view body = in.longstr();
        if (!in.ok) {
            return out;
        }
        if (depth >= ad::TableDepth) {
            in.ok = false;
            return out;
        }
        ad::AmqpReader r(body);
        while (r.ok && !r.done()) {
            string name(r.shortstr());
            field v = old_value(r, depth + 1);
            if (r.ok) {
                out.push_back({std::move(name), std::move(v)});
            }
        }
        in.ok = r.ok;
        return out;
    }

    field old_value(ad::AmqpReader& in, int depth) {
        if (depth >= ad::TableDepth) {
            in.ok = false;
            return field();
        }
        switch (char(in.u8())) {
            case 'V': return field();
            case 't': return field(in.u8() != 0);
            case 'b': return field::int8(int8_t(in.u8()));
            case 'B': return field::uint8(in.u8());
            case 's': return field::int16(int16_t(in.u16()));
            case 'u': return field::uint16(in.u16());
            case 'I': return field(int32_t(in.u32()));
            case 'i': return field::uint32(in.u32());
            case 'l': return field(int64_t(in.u64()));
            case 'L': return field(int64_t(in.u64()));
            case 'f': return field::float32(std::bit_cast<float>(in.u32()));
            case 'd': return field(std::bit_cast<double>(in.u64()));
            case 'D': {
                uint8_t scale = in.u8();
                int32_t v = int32_t(in.u32());
                if (scale > 9) {
                    in.ok = false;
                    return field();
                }
                return field::decimal(scale, v);
            }
            case 'S': return field(string(in.longstr()));
            case 'x': return field::bytes(string(in.longstr()));
            case 'T': return field::timestamp(ad::amqp_time(in.u64()));
            case 'A': {
                std::string_view body = in.longstr();
                vector<field> items;
                ad::AmqpReader r(body);
                while (in.ok && r.ok && !r.done()) {
                    field v = old_value(r, depth + 1);
                    if (r.ok) {
                        items.push_back(std::move(v));
                    }
                }
                in.ok = in.ok && r.ok;
                return field(items);
            }
            case 'F': return field(old_table(in, depth + 1));
            default:
                in.ok = false;
                return field();
        }
    }

    void against_old(std::string_view bytes) {
        {
            ad::AmqpReader r(bytes), o(bytes);
            auto t = r.table();
            auto u = old_table(o, 0);
            check(r.ok == o.ok);
            if (r.ok) {
                std::string a, b;
                ad::AmqpWriter wa(a), wb(b);
                wa.table(t);
                wb.table(u);
                check(a == b && r.rest().size() == o.rest().size());
            }
        }
        ad::AmqpReader r(bytes), o(bytes);
        field v = r.value(0);
        field u = old_value(o, 0);
        check(r.ok == o.ok);
        if (r.ok) {
            std::string a, b;
            ad::AmqpWriter wa(a), wb(b);
            wa.value(v);
            wb.value(u);
            check(a == b && r.rest().size() == o.rest().size());
        }
    }

    void table(std::string_view bytes) {
        against_old(bytes);
        ad::AmqpReader r(bytes);
        auto t = r.table();
        if (!r.ok) {
            return;
        }
        std::string out;
        ad::AmqpWriter w(out);
        w.table(t);
        Exact again(out);
        ad::AmqpReader r2(again.view());
        auto t2 = r2.table();
        check(r2.ok && r2.done());
        std::string out2;   // compared as bytes: a NaN is not equal to itself
        ad::AmqpWriter w2(out2);
        w2.table(t2);
        check(out2 == out);
        // == walks both (a loop over their tables and arrays); a NaN makes
        // them unequal, so the answer is not checked
        (void)(amqp::field(t) == amqp::field(t2));
    }

    void properties(std::string_view bytes) {
        ad::AmqpReader r(bytes);
        auto p = r.properties();
        if (!r.ok) {
            return;
        }
        std::string out;
        ad::AmqpWriter w(out);
        w.properties(p);
        Exact again(out);
        ad::AmqpReader r2(again.view());
        auto p2 = r2.properties();
        check(r2.ok && r2.done());
        std::string out2;
        ad::AmqpWriter w2(out2);
        w2.properties(p2);
        check(out2 == out);
    }

    // basic.deliver on channel 1
    void deliver(std::string& out) {
        size_t at = ad::amqp_method_begin(out, 1, ad::m::basic_deliver);
        ad::AmqpWriter w(out);
        w.shortstr("fuzz");
        w.u64(1);
        w.bit(false);
        w.shortstr("ex");
        w.shortstr("rk");
        w.finish();
        ad::amqp_frame_end(out, at);
    }

    // A content of `body` on channel 1 in body frames of `frame` bytes
    // (amqp_content's frames, of any size: it raises frame_max to 4096)
    void content(std::string& out, std::string_view body, size_t frame) {
        size_t at = out.size();
        const char h[7] = {char(ad::FrameHeader), 0, 1, 0, 0, 0, 0};
        out.append(h, 7);
        ad::AmqpWriter w(out);
        w.u16(60);
        w.u16(0);
        w.u64(body.size());
        w.properties(amqp::properties{});
        ad::amqp_frame_end(out, at);
        for (size_t off = 0; off < body.size(); off += frame) {
            const size_t n = std::min(frame, body.size() - off);
            const size_t b = out.size();
            const char bh[7] = {char(ad::FrameBody), 0, 1, 0, 0, 0, 0};
            out.append(bh, 7);
            out.append(body.data() + off, n);
            ad::amqp_frame_end(out, b);
        }
    }

    void reader(std::string_view text) {
        if (text.size() < 2) {
            return;
        }
        const bool built = text[0] % 2 == 0;
        const std::string_view rest = text.substr(2);
        // at most ~512 frames and ~1024 reads: a large input in frames and
        // reads of one byte each would only cost time (a timeout under ASan)
        const size_t frame = std::max<size_t>(1 + size_t(uint8_t(text[0]) / 2) * 37, rest.size() / 512);
        const size_t piece = std::max<size_t>(1 + size_t(uint8_t(text[1])) * 13, rest.size() / 1024);
        std::string bytes;
        deliver(bytes);
        if (built) {
            content(bytes, rest, frame);
        } else {
            bytes.append(rest);
        }
        tracked_ptr s = make_tracked<ad::AmqpConnState>();
        s->conn = net::detail::ConnectionAccess::make(tracked_ptr<net::detail::ConnImpl>(make_tracked<sgcl_test::FeedConnection>(bytes, piece)));
        s->server = string("fuzz");
        tracked_ptr ch = make_tracked<ad::AmqpChannelState>();
        ch->id = 1;
        ch->conn = s;
        s->channels[uint16_t(1)] = ch;
        tracked_ptr consumer = make_tracked<ad::AmqpConsumerState>(size_t(4));
        consumer->tag = string("fuzz");
        ch->consumers[string("fuzz")] = consumer;
        ad::amqp_read_loop(s, {}).wait();
        if (built) {
            auto d = consumer->incoming.try_receive();   // the delivery, queued before the end of the input ended the channel
            check(d && d->body.size() == rest.size() && std::equal(rest.begin(), rest.end(), reinterpret_cast<const char*>(d->body.data())));
            check(rest.empty() || d->text().data() == reinterpret_cast<const char*>(d->body.data()));   // a body received is a string of its own: text() is that string, no copy
            check(ch->body.capacity() == 0);
        }
        check(ch->body.capacity() <= ch->body.declared());
    }

    void frames(std::string_view bytes) {
        for (int i = 0; i < 64; ++i) {
            uint8_t type = 0;
            uint16_t channel = 0;
            uint32_t size = 0;
            if (!ad::amqp_frame_head(bytes, type, channel, size) || bytes.size() < size_t(size) + 8) {
                return;
            }
            std::string_view payload = bytes.substr(7, size);
            bytes.remove_prefix(size_t(size) + 8);
            ad::AmqpReader r(payload);
            if (type == ad::FrameHeader) {
                (void)r.u16();
                (void)r.u16();
                (void)r.u64();
                (void)r.properties();
                continue;
            }
            (void)r.u32();
            // the domains in the order the payload's bytes pick
            for (int k = 0; k < 16 && r.ok && !r.done(); ++k) {
                switch (k % 6) {
                    case 0: (void)r.shortstr(); break;
                    case 1: (void)r.u16(); break;
                    case 2: (void)r.bit(); break;
                    case 3: (void)r.longstr(); break;
                    case 4: (void)r.table(); break;
                    case 5: (void)r.u64(); break;
                }
            }
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1) {
        return 0;
    }
    std::string_view text(reinterpret_cast<const char*>(data + 1), size - 1);
    switch (data[0] % 4) {
        case 0: table(text); break;
        case 1: properties(text); break;
        case 2: frames(text); break;
        case 3: reader(text); break;
    }
    return 0;
}
