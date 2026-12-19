//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/net/amqp/types.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/detail/os.h>   // SGCL_NOINLINE
#include <sgcl/core/detail/small_vector.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/zone.h>

#include <bit>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

// AMQP 0-9-1's wire (§4.2): frames, the domains of the methods' arguments,
// field tables, the basic class's properties. Written into a std::string,
// read from a view with a flag that a short read sets
namespace sgcl::inline v1::net::amqp::detail {
    inline constexpr uint8_t FrameMethod = 1;
    inline constexpr uint8_t FrameHeader = 2;
    inline constexpr uint8_t FrameBody = 3;
    inline constexpr uint8_t FrameHeartbeat = 8;
    inline constexpr uint8_t FrameEnd = 0xCE;
    inline constexpr std::string_view ProtocolHeader{"AMQP\x00\x00\x09\x01", 8};
    inline constexpr uint32_t FrameMin = 4096;   // the smallest frame_max either side may ask (§4.2.3)
    inline constexpr int TableDepth = 32;        // tables in tables: past it the frame is malformed

    // The classes and methods (§1.9 and RabbitMQ's extensions)
    namespace m {
        inline constexpr uint32_t id(uint16_t c, uint16_t i) noexcept {
            return uint32_t(c) << 16 | i;
        }
        inline constexpr uint32_t connection_start = id(10, 10), connection_start_ok = id(10, 11), connection_secure = id(10, 20),
                                  connection_secure_ok = id(10, 21), connection_tune = id(10, 30), connection_tune_ok = id(10, 31),
                                  connection_open = id(10, 40), connection_open_ok = id(10, 41), connection_close = id(10, 50),
                                  connection_close_ok = id(10, 51), connection_blocked = id(10, 60), connection_unblocked = id(10, 61);
        inline constexpr uint32_t channel_open = id(20, 10), channel_open_ok = id(20, 11), channel_flow = id(20, 20), channel_flow_ok = id(20, 21),
                                  channel_close = id(20, 40), channel_close_ok = id(20, 41);
        inline constexpr uint32_t exchange_declare = id(40, 10), exchange_declare_ok = id(40, 11), exchange_delete = id(40, 20),
                                  exchange_delete_ok = id(40, 21);
        inline constexpr uint32_t queue_declare = id(50, 10), queue_declare_ok = id(50, 11), queue_bind = id(50, 20), queue_bind_ok = id(50, 21),
                                  queue_purge = id(50, 30), queue_purge_ok = id(50, 31), queue_delete = id(50, 40), queue_delete_ok = id(50, 41),
                                  queue_unbind = id(50, 50), queue_unbind_ok = id(50, 51);
        inline constexpr uint32_t basic_qos = id(60, 10), basic_qos_ok = id(60, 11), basic_consume = id(60, 20), basic_consume_ok = id(60, 21),
                                  basic_cancel = id(60, 30), basic_cancel_ok = id(60, 31), basic_publish = id(60, 40), basic_return = id(60, 50),
                                  basic_deliver = id(60, 60), basic_get = id(60, 70), basic_get_ok = id(60, 71), basic_get_empty = id(60, 72),
                                  basic_ack = id(60, 80), basic_reject = id(60, 90), basic_recover_async = id(60, 100), basic_recover = id(60, 110),
                                  basic_recover_ok = id(60, 111), basic_nack = id(60, 120);
        inline constexpr uint32_t confirm_select = id(85, 10), confirm_select_ok = id(85, 11);
    }

    // The arguments of a method written in their order; consecutive bits
    // packed into an octet, the first the lowest (§4.2.5.2)
    class AmqpWriter {
    public:
        explicit AmqpWriter(std::string& out) noexcept
        : _out(out) {
        }

        void u8(uint8_t v) {
            _flush_bits();
            _out += char(v);
        }

        void u16(uint16_t v) {
            _flush_bits();
            char b[2] = {char(v >> 8), char(v)};
            _out.append(b, 2);
        }

        void u32(uint32_t v) {
            _flush_bits();
            char b[4] = {char(v >> 24), char(v >> 16), char(v >> 8), char(v)};
            _out.append(b, 4);
        }

        void u64(uint64_t v) {
            u32(uint32_t(v >> 32));
            u32(uint32_t(v));
        }

        // A shortstr: 255 bytes at most. A longer one is cut and cut()
        // says so: the method that wrote it refuses to send it (a name cut
        // short would name another queue, exchange or vhost)
        void shortstr(std::string_view s) {
            _flush_bits();
            size_t n = s.size() > 255 ? 255 : s.size();
            _cut |= s.size() > 255;
            _out += char(n);
            _out.append(s.data(), n);
        }

        // Whether a shortstr written was past 255 bytes
        bool cut() const noexcept {
            return _cut;
        }

        void longstr(std::string_view s) {
            u32(uint32_t(s.size()));
            _out.append(s.data(), s.size());
        }

        SGCL_API void bit(bool v);

        // A table; tables and arrays in it written by a loop over a stack of
        // their own, not a call a level: a table the program builds nests as
        // deep as it likes (DESIGN 545)
        void table(const amqp::table& t) {
            Nests nests;
            _open_table(nests, t);
            _write(nests);
        }

        void value(const field& v) {
            if (v._kind == field::kind::array || v._kind == field::kind::table) {
                Nests nests;
                _open(nests, v);
                _write(nests);
                return;
            }
            _scalar(v);
        }

        // The basic class's properties: the flags, then the ones present
        // (§4.2.6.1; content-type is bit 15)
        SGCL_API void properties(const amqp::properties& p);

        void finish() {
            _flush_bits();
        }

    private:
        void _flush_bits() {
            if (_nbits) {
                _out += char(_bits);
                _bits = 0;
                _nbits = 0;
            }
        }

        void _patch32(size_t at, uint32_t v) noexcept {
            _out[at] = char(v >> 24);
            _out[at + 1] = char(v >> 16);
            _out[at + 2] = char(v >> 8);
            _out[at + 3] = char(v);
        }

        // A table or an array being written: its items, the next one, and
        // where its length goes
        struct Nest {
            const pair<string, field>* entries;   // a table's; null for an array
            const field* items;                   // an array's
            size_t next;
            size_t count;
            size_t at;
        };

        // The nests open, the first 16 in the object
        using Nests = sgcl::detail::SmallVector<Nest, 16>;

        void _open_table(Nests& nests, const amqp::table& t) {
            _flush_bits();
            size_t at = _out.size();
            u32(0);
            nests.push_back({t.data(), nullptr, 0, t.size(), at});
        }

        // An array's or a table's tag and length, the length patched when
        // its last item is written. The value's items are read in place:
        // the caller's value holds them, and nothing changes them
        void _open(Nests& nests, const field& v) {
            if (v._kind == field::kind::table) {
                _out += 'F';
                _open_table(nests, v._nest->entries);
                return;
            }
            _out += 'A';
            size_t at = _out.size();
            u32(0);
            nests.push_back({nullptr, v._nest->items.data(), 0, v._nest->items.size(), at});
        }

        // The items of the open nests, depth first, each nest's length
        // patched as it ends
        void _write(Nests& nests) {
            while (!nests.empty()) {
                Nest& n = nests[nests.size() - 1];
                if (n.next == n.count) {
                    _patch32(n.at, uint32_t(_out.size() - n.at - 4));
                    nests.resize(nests.size() - 1);
                    continue;
                }
                const field* v;
                if (n.entries) {
                    const auto& e = n.entries[n.next++];
                    shortstr(e.first.as_string_view());
                    v = &e.second;
                } else {
                    v = &n.items[n.next++];
                }
                if (v->_kind == field::kind::array || v->_kind == field::kind::table) {
                    _open(nests, *v);   // n may move: not used again
                } else {
                    _scalar(*v);
                }
            }
        }

        // A value that holds no values: its tag and its bytes
        void _scalar(const field& v) {
            using K = field::kind;
            switch (v.type()) {
                case K::none: _out += 'V'; break;
                case K::boolean: _out += 't'; u8(*v.as_bool()); break;
                case K::int8: _out += 'b'; u8(uint8_t(*v.as_int())); break;
                case K::uint8: _out += 'B'; u8(uint8_t(*v.as_int())); break;
                case K::int16: _out += 's'; u16(uint16_t(*v.as_int())); break;
                case K::uint16: _out += 'u'; u16(uint16_t(*v.as_int())); break;
                case K::int32: _out += 'I'; u32(uint32_t(*v.as_int())); break;
                case K::uint32: _out += 'i'; u32(uint32_t(*v.as_int())); break;
                case K::int64: _out += 'l'; u64(uint64_t(*v.as_int())); break;
                case K::float32: {
                    _out += 'f';
                    u32(std::bit_cast<uint32_t>(float(*v.as_double())));
                    break;
                }
                case K::float64: {
                    _out += 'd';
                    u64(std::bit_cast<uint64_t>(*v.as_double()));
                    break;
                }
                case K::decimal: _out += 'D'; u8(v.scale()); u32(uint32_t(v._i)); break;
                case K::string: _out += 'S'; longstr(v.as_string()->as_string_view()); break;
                case K::bytes: _out += 'x'; longstr(v.as_string()->as_string_view()); break;
                case K::timestamp: _out += 'T'; u64(uint64_t(v.as_timestamp()->unix_seconds())); break;
                case K::array: case K::table: break;   // _open's
            }
        }

        std::string& _out;
        uint8_t _bits = 0;
        int _nbits = 0;
        bool _cut = false;
    };

    // A timestamp's seconds as a datetime: past the ±292 years a datetime
    // holds, its last second (a broker's u64 may say anything)
    inline time::datetime amqp_time(uint64_t seconds) noexcept {
        constexpr int64_t Limit = 9223372035;
        int64_t v = int64_t(seconds);
        v = v > Limit ? Limit : v < -Limit ? -Limit : v;
        return time::datetime::from_unix(v, time::zone::utc());
    }

    // The arguments read in their order; a read past the end clears ok and
    // gives zero or empty from then on
    class AmqpReader {
    public:
        explicit AmqpReader(std::string_view b) noexcept
        : _b(b) {
        }

        bool ok = true;

        bool done() const noexcept {
            return _at == _b.size();
        }

        uint8_t u8() noexcept {
            _nbits = 0;
            if (_at >= _b.size()) {
                ok = false;
                return 0;
            }
            return uint8_t(_b[_at++]);
        }

        uint16_t u16() noexcept {
            _nbits = 0;
            if (_b.size() - _at < 2) {
                return _short();
            }
            uint16_t v = uint16_t(uint8_t(_b[_at]) << 8 | uint8_t(_b[_at + 1]));
            _at += 2;
            return v;
        }

        uint32_t u32() noexcept {
            _nbits = 0;
            if (_b.size() - _at < 4) {
                return _short();
            }
            uint32_t v = uint32_t(uint8_t(_b[_at])) << 24 | uint32_t(uint8_t(_b[_at + 1])) << 16 | uint32_t(uint8_t(_b[_at + 2])) << 8 | uint8_t(_b[_at + 3]);
            _at += 4;
            return v;
        }

        uint64_t u64() noexcept {
            uint64_t hi = u32();
            return hi << 32 | u32();
        }

        std::string_view shortstr() noexcept {
            size_t n = u8();
            return _take(n);
        }

        std::string_view longstr() noexcept {
            size_t n = u32();
            return _take(n);
        }

        SGCL_API bool bit() noexcept;

        // A table, and the tables and arrays in it read by a loop over the
        // ones open, not a call a level (DESIGN 545, 1213): TableDepth (32)
        // levels, past them the frame is malformed, as before (a table's
        // value one level, the table in it another)
        amqp::table table(int depth = 0) {
            amqp::table out;
            std::string_view body = longstr();
            if (!ok) {
                return out;
            }
            if (depth >= TableDepth) {
                ok = false;
                return out;
            }
            // the entries at this level read here, a nested value's by value()
            // and its loop (no frames for the common, flat table)
            AmqpReader r(body);
            while (r.ok && !r.done()) {
                string name(r.shortstr());
                field v = r.value(depth + 1);
                if (r.ok) {
                    out.push_back({std::move(name), std::move(v)});
                }
            }
            ok = r.ok;
            return out;
        }

        field value(int depth) {
            if (depth < TableDepth && _at < _b.size() && (_b[_at] == 'A' || _b[_at] == 'F')) {
                return _nest_value(depth);
            }
            char k;
            std::string_view body;
            return _head(depth, k, body);   // a scalar, or none that reads: made in the caller's place
        }

        SGCL_API amqp::properties properties();

        std::string_view rest() noexcept {
            auto r = _b.substr(_at);
            _at = _b.size();
            return r;
        }

    private:
        uint32_t _short() noexcept {
            ok = false;
            _at = _b.size();
            return 0;
        }

        // A value's tag and, for one that holds no values, the value: its
        // tag returned ('A' or 'F' with the nest's bytes in body, ' ' for a
        // scalar), 0 when it does not read. depth is the value's: past
        // TableDepth, or a table past it, the frame is malformed
        field _head(int depth, char& kind, std::string_view& body) {
            kind = 0;
            _nbits = 0;
            if (depth >= TableDepth) {
                ok = false;
                return field();
            }
            kind = ' ';   // a scalar, unless the cases below say otherwise
            switch (char(u8())) {
                case 'V': return field();
                case 't': return field(u8() != 0);
                case 'b': return field::int8(int8_t(u8()));
                case 'B': return field::uint8(u8());
                case 's': return field::int16(int16_t(u16()));
                case 'u': return field::uint16(u16());
                case 'I': return field(int32_t(u32()));
                case 'i': return field::uint32(u32());
                case 'l': return field(int64_t(u64()));
                case 'L': return field(int64_t(u64()));   // 0-9-1's own uint64: RabbitMQ never writes it
                case 'f': return field::float32(std::bit_cast<float>(u32()));
                case 'd': return field(std::bit_cast<double>(u64()));
                case 'D': {
                    uint8_t scale = u8();
                    int32_t x = int32_t(u32());
                    if (scale > 9) {
                        ok = false;
                        kind = 0;
                        return field();
                    }
                    return field::decimal(scale, x);
                }
                case 'S': return field(string(longstr()));
                case 'x': return field::bytes(string(longstr()));
                case 'T': return field::timestamp(amqp_time(u64()));
                case 'A':
                    body = longstr();
                    kind = ok ? 'A' : 0;
                    return field();
                case 'F':
                    body = longstr();
                    if (!ok || depth + 1 >= TableDepth) {
                        ok = false;
                        kind = 0;
                        return field();
                    }
                    kind = 'F';
                    return field();
                default:
                    ok = false;
                    kind = 0;
                    return field();
            }
        }

        // An array or a table as a value, read by the loop of _nests
        SGCL_NOINLINE field _nest_value(int depth) {
            char k;
            std::string_view body;
            (void)_head(depth, k, body);
            if (k == 'A') {
                vector<field> items;
                _nests(body, false, depth, nullptr, &items);
                return field(items);
            }
            if (k == 'F') {
                amqp::table t;
                _nests(body, true, depth + 1, &t, nullptr);
                return field(t);
            }
            return field();
        }

        // A nest's bytes read into its container (out for a table, items for
        // an array), each nest in it by a frame of its own: a frame is the
        // part of body a nest's bytes not yet read take (offsets, no view)
        // and the depth of its values less one; the containers of the nests
        // open below the first wait in the walk's lists, managed (they hold
        // the values read), the names of their entries beside them. A nest
        // that does not read clears ok
        SGCL_NOINLINE void _nests(std::string_view body, bool is_table, int depth, amqp::table* out, vector<field>* items) {
            struct Nest {
                size_t at;
                size_t end;
                int depth;
                bool table;
            };
            sgcl::detail::SmallVector<Nest, 16> nests;
            vector<amqp::table> tables;        // the tables open below the first
            vector<vector<field>> arrays;      // the arrays open below the first
            vector<string> names;              // a nest's name in the table around it
            nests.push_back({0, body.size(), depth, is_table});
            for (;;) {
                Nest& n = nests[nests.size() - 1];
                const bool first = nests.size() == 1;
                if (n.at == n.end) {
                    // the nest read: a value of the one around it
                    const bool was_table = n.table;
                    nests.resize(nests.size() - 1);
                    if (nests.empty()) {
                        return;
                    }
                    field f = was_table ? field(tables.back()) : field(arrays.back());
                    if (was_table) {
                        tables.pop_back();
                    } else {
                        arrays.pop_back();
                    }
                    const Nest& p = nests[nests.size() - 1];
                    const bool around_first = nests.size() == 1;
                    if (p.table) {
                        (around_first ? *out : tables.back()).push_back({std::move(names.back()), std::move(f)});
                        names.pop_back();
                    } else {
                        (around_first ? *items : arrays.back()).push_back(std::move(f));
                    }
                    continue;
                }
                AmqpReader r(body.substr(n.at, n.end - n.at));   // the nest's next entry or item
                string name = n.table ? string(r.shortstr()) : string();   // constructed, never assigned: the values' words stored once
                char k;
                std::string_view inner;
                field v = r._head(n.depth + 1, k, inner);
                if (!r.ok) {
                    ok = false;
                    return;
                }
                n.at += r._at;
                if (k == 'A' || k == 'F') {
                    if (n.table) {
                        names.push_back(std::move(name));
                    }
                    if (k == 'A') {
                        arrays.push_back(vector<field>());
                    } else {
                        tables.push_back(amqp::table());
                    }
                    const int d = k == 'A' ? n.depth + 1 : n.depth + 2;
                    const size_t from = inner.empty() ? 0 : size_t(inner.data() - body.data());   // inner lies in body
                    nests.push_back({from, from + inner.size(), d, k == 'F'});   // n is not used again
                    continue;
                }
                if (n.table) {
                    (first ? *out : tables.back()).push_back({std::move(name), std::move(v)});
                } else {
                    (first ? *items : arrays.back()).push_back(std::move(v));
                }
            }
        }

        SGCL_API std::string_view _take(size_t n) noexcept;

        std::string_view _b;
        size_t _at = 0;
        uint8_t _bits = 0;
        int _nbits = 0;
    };

    // A frame's head at the buffer's front: 1 with its type, channel and
    // payload's size, 0 when fewer than 7 bytes wait
    SGCL_API int amqp_frame_head(std::string_view b, uint8_t& type, uint16_t& channel, uint32_t& size) noexcept;

    // A method frame: the head left for its size, the class and method,
    // the arguments by the writer, then finished
    SGCL_API size_t amqp_method_begin(std::string& out, uint16_t channel, uint32_t method);

    SGCL_API void amqp_frame_end(std::string& out, size_t at);

    // What amqp_content made: the content, or why it is not to be sent
    enum class AmqpContent { ok, too_long, too_big };

    // A message's content after its method: the header frame, then body
    // frames of at most frame_max - 8 bytes each (frame_max counts the
    // whole frame, §4.2.3; FrameMin at least, 0 the largest). too_long
    // when a property's shortstr was past 255 bytes, too_big when the
    // header frame (its properties, a headers table) is past frame_max: the
    // content is not to be sent, the broker would end the connection for it
    SGCL_API AmqpContent amqp_content(std::string& out, uint16_t channel, const amqp::properties& p, std::string_view body, uint32_t frame_max);

    inline void amqp_heartbeat(std::string& out) {
        static constexpr char hb[8] = {char(FrameHeartbeat), 0, 0, 0, 0, 0, 0, char(FrameEnd)};
        out.append(hb, 8);
    }
}
