//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/amqp/types.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/net/amqp/types.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/zone.h>
#include <src/net/detail/payload.h>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::net::amqp {
    optional<vector<field>> field::as_array() const {
        if (_kind != kind::array) {
            return nullopt;
        }
        return _nest->items;
    }

    optional<table> field::as_table() const {
        if (_kind != kind::table) {
            return nullopt;
        }
        return _nest->entries;
    }

    namespace detail {
        bool AmqpCompare::scalar_equal(const field& x, const field& y) noexcept {
            switch (x._kind) {
                case field::kind::none: return true;
                case field::kind::float32: case field::kind::float64: return x._d == y._d;
                case field::kind::decimal: return x._scale == y._scale && x._i == y._i;
                case field::kind::string: case field::kind::bytes: return x._s == y._s;
                default: return x._i == y._i;
            }
        }

        bool AmqpCompare::equal(const field& a, const field& b) {
            frames.clear();
            if (!_child(a, b)) {
                return false;
            }
            while (!frames.empty()) {
                Frame& f = frames[frames.size() - 1];
                const size_t count = f.table ? f.a->entries.size() : f.a->items.size();
                if (f.next == count) {
                    frames.resize(frames.size() - 1);
                    continue;
                }
                const size_t i = f.next++;
                if (f.table) {
                    const auto& x = f.a->entries[i];
                    const auto& y = f.b->entries[i];
                    if (!(x.first == y.first) || !_child(x.second, y.second)) {   // f may move: not used again
                        return false;
                    }
                } else if (!_child(f.a->items[i], f.b->items[i])) {
                    return false;
                }
            }
            return true;
        }

        bool AmqpCompare::_child(const field& x, const field& y) {
            if (x._kind != y._kind) {
                return false;
            }
            if (x._kind == field::kind::array) {
                if (x._nest->items.size() != y._nest->items.size()) {
                    return false;
                }
                frames.push_back({x._nest.get(), y._nest.get(), 0, false});
                return true;
            }
            if (x._kind == field::kind::table) {
                if (x._nest->entries.size() != y._nest->entries.size()) {
                    return false;
                }
                frames.push_back({x._nest.get(), y._nest.get(), 0, true});
                return true;
            }
            return scalar_equal(x, y);
        }
    }

    bool operator==(const field& a, const field& b) noexcept {
        if (a._kind != b._kind) {
            return false;
        }
        if (a._kind != field::kind::array && a._kind != field::kind::table) {
            return detail::AmqpCompare::scalar_equal(a, b);
        }
        detail::AmqpCompare c;
        return c.equal(a, b);
    }
}

namespace sgcl::inline v1::net::amqp {
    field::field() noexcept {   // none: 'V'
    }

    field::field(bool v) noexcept
    : _kind(kind::boolean), _i(v) {
    }

    field::field(int32_t v) noexcept
    : _kind(kind::int32), _i(v) {
    }

    field::field(int64_t v) noexcept
    : _kind(kind::int64), _i(v) {
    }

    field::field(double v) noexcept
    : _kind(kind::float64), _d(v) {
    }

    field::field(const char* v)
    : _kind(kind::string), _s(v) {
    }

    field::field(const string& v) noexcept
    : _kind(kind::string), _s(v) {
    }

    field field::float32(float v) noexcept {
        field f;
        f._kind = kind::float32;
        f._d = v;
        return f;
    }

    field field::decimal(uint8_t scale, int32_t value) noexcept {
        field f(kind::decimal, value);
        f._scale = scale;
        return f;
    }

    // A field keeps its bytes in a string of its own (a table's values are
    // small): the whole of a string shared, anything else copied once
    field field::_bytes(const slice<const byte>& v) noexcept {
        field f(net::detail::payload_text(v));
        f._kind = kind::bytes;
        return f;
    }

    field field::bytes(span<const byte> v) noexcept {
        field f{string(v)};
        f._kind = kind::bytes;
        return f;
    }

    field field::bytes(string_view v) noexcept {
        field f{string(v)};
        f._kind = kind::bytes;
        return f;
    }

    auto field::as_bytes() const noexcept -> optional<slice<const byte>> {
        if (_kind != kind::string && _kind != kind::bytes) {
            return nullopt;
        }
        return slice<const byte>(_s);
    }

    auto delivery::text() const -> string {
        return net::detail::payload_text(body);
    }

    auto returned::text() const -> string {
        return net::detail::payload_text(body);
    }

    auto field::as_bool() const noexcept -> optional<bool> {
        if (_kind != kind::boolean) {
            return nullopt;
        }
        return _i != 0;
    }

    auto field::as_int() const noexcept -> optional<int64_t> {
        switch (_kind) {
            case kind::int8: case kind::uint8: case kind::int16: case kind::uint16: case kind::int32: case kind::uint32: case kind::int64:
                return _i;
            default:
                return nullopt;
        }
    }

    auto field::as_double() const noexcept -> optional<double> {
        if (_kind == kind::float32 || _kind == kind::float64) {
            return _d;
        }
        if (_kind == kind::decimal) {
            double d = double(_i);
            for (uint8_t i = 0; i < _scale; ++i) {
                d /= 10;
            }
            return d;
        }
        if (auto i = as_int()) {
            return double(*i);
        }
        return nullopt;
    }

    auto field::as_string() const noexcept -> optional<string> {
        if (_kind != kind::string && _kind != kind::bytes) {
            return nullopt;
        }
        return _s;
    }

    auto field::as_timestamp() const noexcept -> optional<time::datetime> {
        if (_kind != kind::timestamp) {
            return nullopt;
        }
        return time::datetime::from_unix(_i, time::zone::utc());
    }

    field::field(kind k, int64_t v) noexcept
    : _kind(k), _i(v) {
    }

    field::field(const vector<field>& items)
    : _kind(kind::array), _nest(make_tracked<detail::AmqpNest>()) {
        _nest->items = items;
    }

    field::field(const table& t)
    : _kind(kind::table), _nest(make_tracked<detail::AmqpNest>()) {
        _nest->entries = t;
    }

    optional<field> find(const table& t, string_view name) {
        for (auto& [n, v] : t) {
            if (n == name) {
                return v;
            }
        }
        return nullopt;
    }
}
