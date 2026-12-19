//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/encoding/cbor.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/json_number.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/detail/maker.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/encoding/detail/item_stream.h>
#include <sgcl/encoding/detail/utf8_check.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/hex.h>
#include <sgcl/encoding/json.h>
#include <sgcl/io/reader.h>
#include <sgcl/math/big_integer.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/layout.h>
#include <sgcl/time/zone.h>

#include <sgcl/encoding/cbor.h>
#include <cmath>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace sgcl::inline v1::encoding {
    cbor cbor::simple(uint8_t value) {
        if (value >= 20 && value < 32) {
            throw invalid_argument("sgcl::encoding::cbor::simple: 20 to 31 are not simple values of their own");
        }
        cbor c;
        c._kind = kind::simple;
        c._bits = value;
        return c;
    }

    cbor cbor::bytes(span<const byte> b) noexcept {
        cbor c;
        c._kind = kind::bytes;
        c._ptr = string(std::string_view(reinterpret_cast<const char*>(b.data()), b.size())).as_slice().owner();
        return c;
    }

    cbor cbor::extension(int8_t type, span<const byte> data) noexcept {
        cbor c = bytes(data);
        c._kind = kind::extension;
        c._bits = uint64_t(int64_t(type));
        return c;
    }

    slice<const byte> cbor::as_bytes(const slice<const byte>& fallback) const noexcept {
        if (_kind != kind::bytes && _kind != kind::extension) {
            return fallback;
        }
        return slice<const byte>(_string().as_slice());
    }

    string cbor::_text_of_value() const {
        char room[sgcl::detail::NumberTextSize];
        switch (_kind) {
            case kind::null:
            case kind::undefined: return string();
            case kind::boolean: return string(_bits ? "true" : "false");
            case kind::integer:
                if (_aux == 0) {
                    return string(std::string_view(room, sgcl::detail::integer_text(room, _bits)));
                }
                if (_bits == UINT64_MAX) {
                    return string("-18446744073709551616");   // -2^64: past every 64-bit type
                }
                room[0] = '-';
                return string(std::string_view(room, 1 + sgcl::detail::integer_text(room + 1, _bits + 1)));
            case kind::floating: {
                const double d = std::bit_cast<double>(_bits);
                if (std::isnan(d)) {
                    return string("NaN");
                }
                if (std::isinf(d)) {
                    return string(d < 0 ? "-Infinity" : "Infinity");
                }
                return string(std::string_view(room, sgcl::detail::number_text(room, d)));
            }
            case kind::text: return _string();
            default: return to_string();
        }
    }

    auto cbor::as_simple() const noexcept -> optional<uint8_t> {
        if (_kind != kind::simple) {
            return nullopt;
        }
        return uint8_t(_bits);
    }

    cbor cbor::content() const noexcept {
        if (_kind != kind::tag) {
            return cbor();
        }
        return *static_cast<const cbor*>(_ptr.get());
    }

    namespace detail {
        auto CborAccess::array_of(tracked_ptr<const void> owner, size_t n) noexcept -> cbor {
            cbor c;
            c._kind = cbor::kind::array;
            c._bits = n;
            c._ptr = std::move(owner);
            return c;
        }

        auto CborAccess::map_of(tracked_ptr<const void> owner, size_t n) noexcept -> cbor {
            cbor c;
            c._kind = cbor::kind::map;
            c._bits = n;
            c._ptr = std::move(owner);
            return c;
        }

        auto CborAccess::integer(uint64_t argument, bool negative) noexcept -> cbor {
            cbor c;
            c._kind = cbor::kind::integer;
            c._bits = argument;
            c._aux = negative;
            return c;
        }

        auto CborAccess::of_string(cbor::kind k, const string& s) noexcept -> cbor {
            cbor c;
            c._kind = k;
            c._ptr = s.as_slice().owner();
            return c;
        }

        auto CborAccess::simple(uint64_t v) noexcept -> cbor {
            cbor c;
            switch (v) {
                case 20: return cbor(false);
                case 21: return cbor(true);
                case 22: return cbor();
                case 23: return cbor::undefined();
                default:
                    c._kind = cbor::kind::simple;
                    c._bits = v;
                    return c;
            }
        }

        auto CborAccess::map_from(vector<cbor>& values, size_t first, size_t pairs, const cbor::options& o, size_t start,
                                              CborHashMemo* memo) noexcept -> expected<cbor, error> {
        if (pairs == 0) {
            return CborAccess::map_of(nullptr, 0);
        }
        tracked_ptr<const void> owner;
        cbor::member* ms = json_buffer<cbor::member>(pairs, owner);
        for (size_t i = 0; i < pairs; ++i) {
            Maker<cbor::member>::construct(ms + i, cbor::member{std::move(values[first + 2 * i]), std::move(values[first + 2 * i + 1])});
        }
        if (pairs > 1) {
            // a key given twice: found by a table of the keys' hashes
            // (open addressing, twice the pairs at least)
            size_t cap = std::bit_ceil(pairs * 2);
            uint32_t local[128];
            std::vector<uint32_t> heap;
            uint32_t* slots = local;
            if (cap > 128) {
                heap.assign(cap, 0);
                slots = heap.data();
            } else {
                std::fill_n(local, cap, 0u);
            }
            size_t mask = cap - 1;
            std::vector<bool> dropped;
            // each key's hash taken once and kept beside its slot: the
            // keys compared whole only when their hashes are equal (in
            // place up to 64 pairs, as the slots are: no allocation for
            // the maps most documents hold)
            uint64_t local_hashes[64];
            std::vector<uint64_t> heap_hashes;
            uint64_t* hashes = local_hashes;
            if (pairs > 64) {
                heap_hashes.resize(pairs);
                hashes = heap_hashes.data();
            }
            for (size_t i = 0; i < pairs; ++i) {
                hashes[i] = hash_of(ms[i].key, memo);
            }
            for (size_t i = 0; i < pairs; ++i) {
                size_t sl = size_t(hashes[i]) & mask;
                bool dup = false;
                while (uint32_t e = slots[sl]) {
                    if (hashes[e - 1] == hashes[i] && ms[e - 1].key == ms[i].key) {
                        if (!o.allow_duplicate_keys) {
                            return unexpected<error>(error(errc::duplicate_key, start, string("a key given twice in a map: ") + ms[i].key.to_string()));
                        }
                        // the last one wins, in the place of the first
                        ms[e - 1].value = ms[i].value;
                        if (dropped.empty()) {
                            dropped.assign(pairs, false);
                        }
                        dropped[i] = true;
                        dup = true;
                        break;
                    }
                    sl = (sl + 1) & mask;
                }
                if (!dup) {
                    slots[sl] = uint32_t(i + 1);
                }
            }
            if (!dropped.empty()) {
                if (memo) {
                    memo->clear();   // the buffers of the keys dropped may be freed: their addresses no longer name them
                }
                vector<cbor::member> kept;
                for (size_t i = 0; i < pairs; ++i) {
                    if (!dropped[i]) {
                        kept.push_back(ms[i]);
                    }
                }
                return CborAccess::map_of(CborAccess::buffer_moved(kept.data(), kept.size()), kept.size());
            }
        }
        return CborAccess::map_of(std::move(owner), pairs);
        }

        bool cbor_half(double d, uint16_t& out) noexcept {
            float f = float(d);
            if (double(f) != d && !std::isnan(d)) {
                return false;
            }
            uint32_t x = std::bit_cast<uint32_t>(f);
            uint16_t sign = uint16_t((x >> 16) & 0x8000);
            int exp = int((x >> 23) & 0xFF);
            uint32_t mant = x & 0x7FFFFF;
            if (exp == 0xFF) {
                if (mant) {
                    out = 0x7E00;   // NaN: the one quiet NaN of half precision
                    return true;
                }
                out = uint16_t(sign | 0x7C00);
                return true;
            }
            if (exp == 0 && mant == 0) {
                out = sign;
                return true;
            }
            int e = exp - 127;
            if (e >= -14 && e <= 15) {
                if (mant & 0x1FFF) {
                    return false;
                }
                out = uint16_t(sign | uint16_t((e + 15) << 10) | uint16_t(mant >> 13));
                return true;
            }
            if (e >= -24 && e < -14) {
                // subnormal: the implicit one and the mantissa shifted
                uint32_t full = mant | 0x800000;
                int shift = 13 + (-14 - e);
                if (full & ((1u << shift) - 1)) {
                    return false;
                }
                out = uint16_t(sign | uint16_t(full >> shift));
                return true;
            }
            return false;
        }

        double cbor_from_half(uint16_t h) noexcept {
            int exp = (h >> 10) & 0x1F;
            int mant = h & 0x3FF;
            double v;
            if (exp == 0) {
                v = std::ldexp(mant, -24);
            } else if (exp != 31) {
                v = std::ldexp(mant + 1024, exp - 25);
            } else {
                v = mant == 0 ? INFINITY : NAN;
            }
            return (h & 0x8000) ? -v : v;
        }

        void CborWriter::head(uint8_t major, uint64_t arg) noexcept {
            uint8_t m = uint8_t(major << 5);
            if (arg < 24) {
                out += char(m | arg);
            } else if (arg <= 0xFF) {
                out += char(m | 24);
                out += char(arg);
            } else if (arg <= 0xFFFF) {
                out += char(m | 25);
                put(arg, 2);
            } else if (arg <= 0xFFFFFFFFull) {
                out += char(m | 26);
                put(arg, 4);
            } else {
                out += char(m | 27);
                put(arg, 8);
            }
        }

        void CborWriter::floating(double d) noexcept {
            uint16_t h;
            if (cbor_half(d, h)) {
                out += char(0xF9);
                put(h, 2);
            } else if (double(float(d)) == d) {
                out += char(0xFA);
                put(std::bit_cast<uint32_t>(float(d)), 4);
            } else {
                out += char(0xFB);
                put(std::bit_cast<uint64_t>(d), 8);
            }
        }
    }

    cbor::cbor(const math::big_integer& v) noexcept {
        _kind = kind::integer;
        if (v.sign() >= 0) {
            if (v.bit_length() <= 64) {
                auto b = v.to_bytes();
                uint64_t x = 0;
                for (auto c : b) {
                    x = x << 8 | uint8_t(c);
                }
                _bits = x;
                return;
            }
            *this = tagged(2, bytes(v.to_bytes()));
            return;
        }
        // -1 - v, the argument of major type 1
        math::big_integer n = -v - math::big_integer(1);
        if (n.bit_length() <= 64) {
            auto b = n.to_bytes();
            uint64_t x = 0;
            for (auto c : b) {
                x = x << 8 | uint8_t(c);
            }
            _bits = x;
            _aux = 1;
            return;
        }
        *this = tagged(3, bytes(n.to_bytes()));
    }

    cbor cbor::array(std::initializer_list<cbor> elements) noexcept {
        if (elements.size() == 0) {
            return detail::CborAccess::array_of(nullptr, 0);
        }
        return detail::CborAccess::array_of(detail::CborAccess::buffer(elements.begin(), elements.size()), elements.size());
    }

    cbor cbor::array(const vector<cbor>& elements) noexcept {
        if (elements.empty()) {
            return detail::CborAccess::array_of(nullptr, 0);
        }
        return detail::CborAccess::array_of(detail::CborAccess::buffer(elements.data(), elements.size()), elements.size());
    }

    cbor cbor::map(std::initializer_list<member> members) noexcept {
        if (members.size() == 0) {
            return detail::CborAccess::map_of(nullptr, 0);
        }
        return detail::CborAccess::map_of(detail::CborAccess::buffer(members.begin(), members.size()), members.size());
    }

    cbor cbor::map(const vector<member>& members) noexcept {
        if (members.empty()) {
            return detail::CborAccess::map_of(nullptr, 0);
        }
        return detail::CborAccess::map_of(detail::CborAccess::buffer(members.data(), members.size()), members.size());
    }

    cbor cbor::tagged(uint64_t number, const cbor& content) noexcept {
        cbor c;
        c._kind = kind::tag;
        c._bits = number;
        c._ptr = detail::CborAccess::buffer(&content, 1);
        return c;
    }

    cbor cbor::epoch_time(const time::datetime& t) noexcept {
        int64_t ns = t.unix_nano();
        if (ns % 1000000000 == 0) {
            return tagged(1, cbor(t.unix_seconds()));
        }
        return tagged(1, cbor(double(t.unix_seconds()) + double(t.nanosecond()) / 1e9));
    }

    slice<const cbor::member> cbor::members() const noexcept {
        if (_kind != kind::map || _bits == 0) {
            return slice<const member>();
        }
        return slice<const member>(_ptr, _members(), size_t(_bits));
    }

    size_t cbor::_find(const cbor& key) const noexcept {
        if (_kind != kind::map) {
            return size_t(-1);
        }
        const member* m = _members();
        for (size_t i = 0; i < _bits; ++i) {
            if (m[i].key == key) {
                return i;
            }
        }
        return size_t(-1);
    }

    cbor cbor::set(const cbor& key, const cbor& value) const noexcept {
        if (_kind == kind::array) {
            if (key._kind != kind::integer || !key.is_uint() || key.as_uint(0) > _bits) {
                return *this;
            }
            const uint64_t i = key.as_uint(0);
            vector<cbor> v(elements().begin(), elements().end());
            if (i == _bits) {
                v.push_back(value);
            } else {
                v[size_t(i)] = value;
            }
            return array(v);
        }
        if (_kind != kind::map) {
            return *this;
        }
        vector<member> v(members().begin(), members().end());
        size_t i = _find(key);
        if (i == size_t(-1)) {
            v.push_back(member{key, value});
        } else {
            v[i].value = value;
        }
        return map(v);
    }

    cbor cbor::erase(const cbor& key) const noexcept {
        if (_kind == kind::array) {
            if (key._kind != kind::integer || !key.is_uint() || key.as_uint(0) >= _bits) {
                return *this;
            }
            vector<cbor> v(elements().begin(), elements().end());
            v.erase(v.begin() + ptrdiff_t(key.as_uint(0)));
            return array(v);
        }
        size_t i = _find(key);
        if (i == size_t(-1)) {
            return *this;
        }
        vector<member> v(members().begin(), members().end());
        v.erase(v.begin() + ptrdiff_t(i));
        return map(v);
    }

    cbor cbor::push_back(const cbor& value) const noexcept {
        if (_kind == kind::null) {
            return array({value});
        }
        if (_kind != kind::array) {
            return *this;
        }
        vector<cbor> v(elements().begin(), elements().end());
        v.push_back(value);
        return array(v);
    }

    optional<math::big_integer> cbor::as_big_integer() const noexcept {
        if (_kind == kind::integer) {
            math::big_integer m(_bits);
            return _aux ? -m - math::big_integer(1) : m;
        }
        if (_kind == kind::tag && (_bits == 2 || _bits == 3)) {
            const cbor c = content();
            if (c.type() != kind::bytes) {
                return nullopt;
            }
            auto m = math::big_integer::from_bytes(c.as_bytes());
            return _bits == 2 ? m : -m - math::big_integer(1);
        }
        return nullopt;
    }

    optional<time::datetime> cbor::as_time() const noexcept {
        if (_kind == kind::extension && int8_t(_bits) == -1) {
            // MessagePack's timestamp: 32 bits of seconds; 30 of nanoseconds
            // and 34 of seconds; 32 of nanoseconds and 64 of signed seconds
            auto d = _string();
            auto p = reinterpret_cast<const uint8_t*>(d.data());
            auto word = [&](size_t at, size_t n) {
                uint64_t v = 0;
                for (size_t i = 0; i < n; ++i) {
                    v = v << 8 | p[at + i];
                }
                return v;
            };
            int64_t seconds;
            uint64_t ns;
            if (d.size() == 4) {
                seconds = int64_t(word(0, 4));
                ns = 0;
            } else if (d.size() == 8) {
                uint64_t w = word(0, 8);
                ns = w >> 34;
                seconds = int64_t(w & 0x3FFFFFFFFull);
            } else if (d.size() == 12) {
                ns = word(0, 4);
                seconds = int64_t(word(4, 8));
            } else {
                return nullopt;
            }
            if (ns > 999999999) {
                return nullopt;
            }
            if (seconds > -9223372036 && seconds < 9223372036) {
                return time::datetime::from_unix_nano(seconds * 1000000000 + int64_t(ns), time::zone::utc());
            }
            return time::datetime::from_unix(seconds, time::zone::utc());
        }
        if (_kind != kind::tag) {
            return nullopt;
        }
        cbor c = content();
        if (_bits == 0) {
            if (!c.is_string()) {
                return nullopt;
            }
            auto t = time::datetime::parse(c.as_string(), time::rfc3339);
            if (!t) {
                return nullopt;
            }
            return *t;
        }
        if (_bits == 1) {
            if (c.type() == kind::integer && c.is_int()) {
                return time::datetime::from_unix(c.as_int(0), time::zone::utc());
            }
            if (c.type() == kind::floating) {
                double d = c.as_double(0);
                if (!std::isfinite(d)) {
                    return nullopt;
                }
                double s = std::floor(d);
                if (s < -9.2e18 || s > 9.2e18) {
                    return time::datetime::from_unix(s < 0 ? INT64_MIN : INT64_MAX, time::zone::utc());
                }
                int64_t ns = int64_t(std::llround((d - s) * 1e9));
                int64_t secs = int64_t(s);
                if (secs > -9223372036 && secs < 9223372036) {
                    return time::datetime::from_unix_nano(secs * 1000000000 + ns, time::zone::utc());
                }
                return time::datetime::from_unix(secs, time::zone::utc());
            }
            if (c.type() == kind::integer) {
                return time::datetime::from_unix(detail::CborAccess::negative(c) ? INT64_MIN : INT64_MAX, time::zone::utc());
            }
        }
        return nullopt;
    }

    optional<pair<math::big_integer, int64_t>> cbor::as_decimal() const noexcept {
        if (_kind != kind::tag || _bits != 4) {
            return nullopt;
        }
        cbor c = content();
        if (c.type() != kind::array || c.size() != 2) {
            return nullopt;
        }
        auto m = c[1].as_big_integer();
        if (!c[0].is_int() || !m || c[0].type() != kind::integer) {
            return nullopt;
        }
        return pair<math::big_integer, int64_t>(*m, c[0].as_int(0));
    }

    bool cbor::_equals(const cbor& top) const noexcept {
        // two scalars (a map's key looked for by _find) compared where they
        // are, no stack made
        if (_kind != top._kind) {
            return false;
        }
        if (_kind != kind::array && _kind != kind::map && _kind != kind::tag) {
            return _leaf_equals(*this, top);
        }
        detail::CborHashMemo memo;   // the hashes of container keys, by their buffers: each taken once a comparison
        return _equals(top, memo);
    }

    bool cbor::_equals(const cbor& top, detail::CborHashMemo& memo) const noexcept {
        // The pairs to compare on one stack. A map's member whose key is a
        // container (or any member of a map of more than 16) is matched by
        // asking whether two keys are equal: a query of its own, a frame on
        // top of the asking one with its pairs above the asker's, answered
        // when they are done, not a call (keys nest inside keys as deep as
        // the value). A frame's matching resumes with the answer.
        using Pair = pair<const cbor*, const cbor*>;
        struct Frame {
            size_t base;           // the query's pairs: todo from here
            size_t hashes;         // the big maps' sorted hashes it made: from here
            const cbor* a;         // a map being matched against b (null: none)
            const cbor* b;
            size_t i;              // a's member being matched
            size_t k;              // its candidate among b's members (or in hashes)
            size_t end;            // the candidates' end
            size_t sorted;         // a big map's (hash, member) pairs in hashes from here; SIZE_MAX: a small map
            uint64_t h;            // a small map's container key's hash
        };
        auto container = [](const cbor& c) noexcept {
            return c._kind == kind::array || c._kind == kind::map || c._kind == kind::tag;
        };
        std::vector<Pair> todo;
        std::vector<Frame> frames;
        std::vector<pair<uint64_t, size_t>> hashes;
        frames.push_back(Frame{0, 0, nullptr, nullptr, 0, 0, 0, SIZE_MAX, 0});
        todo.push_back({this, &top});
        int answer = -1;   // the last query's answer to the frame below it: 1 equal, 0 not, -1 none
        for (;;) {
            Frame& f = frames.back();
            bool result = true;
            if (f.a) {
                // the members of f.a matched in order: each against b's
                // candidates, the first equal one taken
                const member* am = f.a->_members();
                const member* bm = f.b->_members();
                const cbor* ask_a = nullptr;
                const cbor* ask_b = nullptr;
                for (;;) {
                    if (answer == 1) {
                        const size_t j = f.sorted == SIZE_MAX ? f.k : hashes[f.k].second;
                        todo.push_back({&am[f.i].value, &bm[j].value});
                        ++f.i;
                        f.k = SIZE_MAX;
                    } else if (answer == 0) {
                        ++f.k;
                    }
                    answer = -1;
                    if (f.i == f.a->_bits) {
                        break;
                    }
                    const cbor& key = am[f.i].key;
                    if (f.k == SIZE_MAX) {
                        // the member's candidates
                        if (f.sorted != SIZE_MAX) {
                            const uint64_t h = detail::CborAccess::hash_of(key, &memo);
                            auto from = hashes.begin() + std::ptrdiff_t(f.sorted);
                            auto lo = std::lower_bound(from, hashes.end(), pair<uint64_t, size_t>(h, 0));
                            auto hi = std::upper_bound(lo, hashes.end(), pair<uint64_t, size_t>(h, SIZE_MAX));
                            f.k = size_t(lo - hashes.begin());
                            f.end = size_t(hi - hashes.begin());
                        } else if (!container(key)) {
                            const size_t j = f.b->_find(key);
                            if (j == size_t(-1)) {
                                result = false;
                                break;
                            }
                            todo.push_back({&am[f.i].value, &bm[j].value});
                            ++f.i;
                            continue;
                        } else {
                            f.k = 0;
                            f.end = f.b->_bits;
                            f.h = detail::CborAccess::hash_of(key, &memo);
                        }
                    }
                    // the next candidate: b's key of the member's kind and
                    // hash (a small map), or of its hash (a big one, in the
                    // order of b's members: the first equal one is taken)
                    const cbor* found = nullptr;
                    for (; f.k < f.end; ++f.k) {
                        if (f.sorted != SIZE_MAX) {
                            found = &bm[hashes[f.k].second].key;
                            break;
                        }
                        const cbor& c = bm[f.k].key;
                        if (c._kind == key._kind && detail::CborAccess::hash_of(c, &memo) == f.h) {
                            found = &c;
                            break;
                        }
                    }
                    if (!found) {
                        result = false;
                        break;
                    }
                    if (found->_kind != key._kind || !container(key)) {
                        answer = found->_kind == key._kind && _leaf_equals(*found, key) ? 1 : 0;   // scalars, or kinds apart: answered here
                        continue;
                    }
                    ask_a = found;
                    ask_b = &key;
                    break;
                }
                if (ask_a) {
                    frames.push_back(Frame{todo.size(), hashes.size(), nullptr, nullptr, 0, 0, 0, SIZE_MAX, 0});
                    todo.push_back({ask_a, ask_b});
                    continue;
                }
                if (result) {
                    hashes.resize(f.hashes);   // a big map's pairs given back (none was made above them)
                    f.a = nullptr;
                }
            }
            while (result && todo.size() > f.base) {
                auto [a, b] = todo.back();
                todo.pop_back();
                if (a->_kind != b->_kind) {
                    result = false;
                    break;
                }
                if (container(*a) && a->_ptr && a->_ptr.get() == b->_ptr.get() && a->_bits == b->_bits) {
                    continue;   // one container (a copy of the value): equal, not walked
                }
                switch (a->_kind) {
                    case kind::array: {
                        if (a->_bits != b->_bits) {
                            result = false;
                            break;
                        }
                        // scalars compared here, containers onto the stack
                        const cbor* ae = a->_elements();
                        const cbor* be = b->_elements();
                        for (size_t i = 0; i < a->_bits; ++i) {
                            if (ae[i]._kind != be[i]._kind) {
                                result = false;
                                break;
                            }
                            if (container(ae[i])) {
                                todo.push_back({ae + i, be + i});
                            } else if (!_leaf_equals(ae[i], be[i])) {
                                result = false;
                                break;
                            }
                        }
                        break;
                    }
                    case kind::map:
                        if (a->_bits != b->_bits) {
                            result = false;
                            break;
                        }
                        f.a = a;
                        f.b = b;
                        f.i = 0;
                        f.k = SIZE_MAX;
                        f.sorted = SIZE_MAX;
                        if (a->_bits > 16) {
                            // b's keys by their hashes: each of a's keys
                            // compared whole only with b's of its hash (a scan
                            // of b for each key was quadratic, and a key that
                            // is a map compared with every key of b)
                            f.sorted = hashes.size();
                            const member* bm = b->_members();
                            for (size_t j = 0; j < b->_bits; ++j) {
                                hashes.push_back({detail::CborAccess::hash_of(bm[j].key, &memo), j});
                            }
                            std::sort(hashes.begin() + std::ptrdiff_t(f.sorted), hashes.end());
                        }
                        // a small map's container keys: compared whole only
                        // with b's keys of their kind and hash (each of 16
                        // nearly equal keys compared whole with the others was
                        // 144^levels for 16^levels values)
                        break;
                    case kind::tag:
                        if (a->_bits != b->_bits) {
                            result = false;
                            break;
                        }
                        todo.push_back({a->_elements(), b->_elements()});
                        break;
                    default:
                        result = _leaf_equals(*a, *b);
                        break;
                }
                if (f.a) {
                    break;   // the map's members matched first, then the pairs go on
                }
            }
            if (result && f.a) {
                continue;
            }
            // the query ends
            todo.resize(f.base);
            hashes.resize(f.hashes);
            frames.pop_back();
            if (frames.empty()) {
                return result;
            }
            answer = result ? 1 : 0;
        }
    }

    bool cbor::_leaf_equals(const cbor& a, const cbor& b) noexcept {
        switch (a._kind) {
            case kind::null:
            case kind::undefined:
                return true;
            case kind::boolean:
            case kind::simple:
                return a._bits == b._bits;
            case kind::integer:
                return a._bits == b._bits && a._aux == b._aux;
            case kind::floating: {
                double x = std::bit_cast<double>(a._bits), y = std::bit_cast<double>(b._bits);
                return a._bits == b._bits || (std::isnan(x) && std::isnan(y));
            }
            case kind::bytes:
            case kind::text:
            case kind::extension:
                return a._bits == b._bits && a._string() == b._string();
            default:
                return false;
        }
    }

    namespace detail {
        uint64_t CborAccess::hash_of(const cbor& top, CborHashMemo* memo) noexcept {
            using kind = cbor::kind;
            const sgcl::detail::KeyedHash keyed;
            auto scalar = [&](const cbor& c) -> uint64_t {
                uint64_t x = (uint64_t(c._kind) << 8 | c._aux) * 0x9E3779B97F4A7C15ull;
                if (c._kind == kind::floating) {
                    const double d = std::bit_cast<double>(c._bits);
                    x ^= std::isnan(d) ? 0x7FF8000000000000ull : c._bits;   // every NaN one value
                } else if (c._kind == kind::bytes || c._kind == kind::text || c._kind == kind::extension) {
                    x ^= c._string().hash() + c._bits;   // the text's hash is keyed already
                } else {
                    x ^= c._bits;
                }
                return keyed(x);
            };
            auto container = [](const cbor& c) noexcept {
                return c._kind == kind::array || c._kind == kind::map || c._kind == kind::tag;
            };
            if (!container(top)) {
                return scalar(top);
            }
            struct Frame {
                const cbor* c;
                size_t next;       // the child to hash next: an element, a map's key then its value
                size_t count;
                uint64_t acc;
                uint64_t key;      // a map's key's hash, while its value is hashed
            };
            std::vector<Frame> stack;
            uint64_t done = 0;     // the hash of the value finished last
            // a scalar's hash, or a container's taken from memo, into done
            // (false); else the container's frame pushed (true)
            auto start = [&](const cbor* c) -> bool {
                if (!container(*c)) {
                    done = scalar(*c);
                    return false;
                }
                if (memo && c->_ptr) {
                    if (auto it = memo->find(c->_ptr.get()); it != memo->end()) {
                        done = it->second;
                        return false;
                    }
                }
                const uint64_t seed = keyed((uint64_t(c->_kind) << 8) * 0x9E3779B97F4A7C15ull ^ c->_bits);
                const size_t count = c->_kind == kind::array ? size_t(c->_bits) : c->_kind == kind::map ? size_t(c->_bits) * 2 : 1;
                stack.push_back(Frame{c, 0, count, c->_kind == kind::map ? 0 : seed, 0});
                return true;
            };
            // a child's hash into the frame that holds it
            auto absorb = [&](Frame& f, uint64_t h) {
                if (f.c->_kind != kind::map) {
                    f.acc = sgcl::detail::KeyedHash::combine(f.acc, h);   // in order: (a, b) is not (b, a)
                } else if ((f.next - 1) % 2 == 0) {
                    f.key = h;
                } else {
                    f.acc += sgcl::detail::KeyedHash::combine(f.key, h);   // in any order; a value swapped between keys is another sum
                }
            };
            start(&top);
            while (!stack.empty()) {
                Frame& f = stack.back();
                const cbor* c = f.c;
                if (f.next == f.count) {
                    uint64_t h = f.acc;
                    if (c->_kind == kind::map) {
                        h = sgcl::detail::KeyedHash::combine(keyed((uint64_t(kind::map) << 8) * 0x9E3779B97F4A7C15ull ^ c->_bits), f.acc);
                    }
                    if (memo && c->_ptr) {
                        memo->emplace(c->_ptr.get(), h);
                    }
                    stack.pop_back();
                    done = h;
                    if (!stack.empty()) {
                        absorb(stack.back(), h);
                    }
                    continue;
                }
                const size_t i = f.next++;
                const cbor* child = c->_kind == kind::array ? c->_elements() + i
                                  : c->_kind == kind::map   ? (i % 2 == 0 ? &c->_members()[i / 2].key : &c->_members()[i / 2].value)
                                                            : c->_elements();
                if (!start(child)) {
                    absorb(stack.back(), done);   // f may have moved: the frame is the last one still
                }
            }
            return done;
        }

        void CborWriter::write(const cbor& top, bool sort_keys) {
            // One pass, no recursion. A map whose keys are sorted (§4.2.1) is
            // written in its own order with the places of its members kept;
            // once whole, its members are put in the order of their keys'
            // bytes where they lie, so every byte moves once a sorted map
            // that holds it, and no key is encoded twice
            struct Frame {
                const cbor* items;            // an array's elements, a tag's content
                const cbor::member* members;  // a map's
                size_t n;
                size_t at;
                size_t region;                // where a sorted map's members start in out
                std::vector<size_t> places;   // each member's key, then its value
            };
            std::vector<Frame> stack;
            auto one = [&](const cbor& c) {
                switch (c.type()) {
                    case cbor::kind::null: out += char(0xF6); break;
                    case cbor::kind::undefined: out += char(0xF7); break;
                    case cbor::kind::boolean: out += char(CborAccess::bits(c) ? 0xF5 : 0xF4); break;
                    case cbor::kind::simple: head(7, CborAccess::bits(c)); break;
                    case cbor::kind::integer: head(CborAccess::negative(c) ? 1 : 0, CborAccess::bits(c)); break;
                    case cbor::kind::floating: floating(c.as_double(0)); break;
                    case cbor::kind::bytes:
                    case cbor::kind::text: {
                        auto s = CborAccess::text(c);
                        head(c.type() == cbor::kind::bytes ? 2 : 3, s.size());
                        out.append(s.data(), s.size());
                        break;
                    }
                    case cbor::kind::array:
                        head(4, c.size());
                        if (c.size()) {
                            stack.push_back({CborAccess::elements(c), nullptr, c.size(), 0, 0, {}});
                        }
                        break;
                    case cbor::kind::map:
                        head(5, c.size());
                        if (c.size()) {
                            stack.push_back({nullptr, CborAccess::members(c), c.size(), 0, out.size(), {}});
                        }
                        break;
                    case cbor::kind::tag:
                        head(6, c.tag());
                        stack.push_back({CborAccess::elements(c), nullptr, 1, 0, 0, {}});
                        break;
                    case cbor::kind::extension:
                        throw invalid_argument("sgcl::encoding::cbor::to_bytes: a MessagePack extension, which CBOR has not");
                }
            };
            one(top);
            std::string moved;
            while (!stack.empty()) {
                Frame& f = stack.back();
                if (f.items) {
                    if (f.at == f.n) {
                        stack.pop_back();
                        continue;
                    }
                    const cbor& c = f.items[f.at++];
                    one(c);
                    continue;
                }
                if (f.at == 2 * f.n) {
                    if (sort_keys && f.n > 1) {
                        f.places.push_back(out.size());
                        size_t n = f.n;
                        std::vector<size_t> order(n);
                        for (size_t i = 0; i < n; ++i) {
                            order[i] = i;
                        }
                        const char* base = out.data();
                        auto key = [&](size_t i) {
                            return std::string_view(base + f.places[2 * i], f.places[2 * i + 1] - f.places[2 * i]);
                        };
                        std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return key(a) < key(b); });
                        moved.assign(out, f.region, out.size() - f.region);
                        size_t w = f.region;
                        for (size_t i : order) {
                            size_t from = f.places[2 * i] - f.region;
                            size_t len = f.places[2 * i + 2] - f.places[2 * i];
                            out.replace(w, len, moved, from, len);
                            w += len;
                        }
                    }
                    stack.pop_back();
                    continue;
                }
                if (sort_keys) {
                    f.places.push_back(out.size());
                }
                const cbor::member& m = f.members[f.at / 2];
                const cbor& c = f.at % 2 == 0 ? m.key : m.value;
                ++f.at;
                one(c);
            }
        }
    }

    vector<byte> cbor::to_bytes() const {
        return to_bytes(preferred);
    }

    vector<byte> cbor::to_bytes(const style& s) const {
        detail::CborWriter w;
        w.write(*this, s.sort_keys);
        vector<byte> out;
        sgcl::detail::VectorOverwrite::resize(out, w.out.size());
        sgcl::detail::copy_bytes(out.data(), w.out.data(), w.out.size());
        return out;
    }

    namespace detail {
        auto CborParser::run() noexcept -> expected<cbor, error> {
            struct Frame {
                uint8_t major;          // 4 array, 5 map, 6 tag
                bool indefinite;
                uint64_t left;          // items still to come (twice the pairs of a map)
                uint64_t tag;
                size_t first;           // where its items start in the values
                size_t start;           // its offset, for the error
            };
            std::vector<Frame> stack;
            vector<cbor> values;        // the items read, waiting for their container
            for (;;) {
                // the end of the containers that are complete
                while (!stack.empty()) {
                    Frame& f = stack.back();
                    if (f.indefinite) {
                        if (_at < _n && _p[_at] == 0xFF) {
                            if (f.major == 5 && (values.size() - f.first) % 2) {
                                return _fail(errc::syntax, _at, "a map of indefinite length ending after a key without its value");
                            }
                            ++_at;
                        } else {
                            break;
                        }
                    } else if (f.left) {
                        break;
                    }
                    Frame done = f;
                    stack.pop_back();
                    auto r = _close(done.major, done.tag, values, done.first, done.start);
                    if (!r) {
                        return unexpected<error>(std::move(r.error()));
                    }
                    values.resize(done.first);
                    values.push_back(std::move(*r));
                    _count(stack);
                }
                if (stack.empty() && !values.empty()) {
                    break;
                }
                // one item
                size_t start = _at;
                if (_at >= _n) {
                    return _fail(errc::unexpected_end, _at, "unexpected end of input");
                }
                uint8_t ib = _p[_at++];
                uint8_t major = ib >> 5, info = ib & 31;
                uint64_t arg = 0;
                bool indefinite = false;
                if (info < 24) {
                    arg = info;
                } else if (info <= 27) {
                    size_t k = size_t(1) << (info - 24);
                    if (_n - _at < k) {
                        return _fail(errc::unexpected_end, _at, "unexpected end of input inside an argument");
                    }
                    for (size_t i = 0; i < k; ++i) {
                        arg = arg << 8 | _p[_at + i];
                    }
                    _at += k;
                } else if (info == 31 && major >= 2 && major <= 5) {
                    indefinite = true;
                } else {
                    return _fail(errc::syntax, start, info == 31 ? "a break where no indefinite length ends" : "the reserved additional information 28 to 30");
                }
                switch (major) {
                    case 0:
                    case 1:
                        values.push_back(CborAccess::integer(arg, major == 1));
                        break;
                    case 2:
                    case 3: {
                        if (!indefinite) {
                            if (arg > _n - _at) {
                                return _fail(errc::unexpected_end, start, "a string longer than the input");
                            }
                            std::string_view v(reinterpret_cast<const char*>(_p + _at), size_t(arg));
                            _at += size_t(arg);
                            if (major == 3 && !_o.allow_invalid_utf8 && !utf8_text_valid(v.data(), v.data() + v.size())) {
                                return _fail(errc::invalid_utf8, start, "invalid UTF-8 in a text string");
                            }
                            values.push_back(CborAccess::of_string(major == 2 ? cbor::kind::bytes : cbor::kind::text, string(v)));
                            break;
                        }
                        std::string s;
                        if (indefinite) {
                            // chunks of the same major type, definite, until a break
                            for (;;) {
                                if (_at >= _n) {
                                    return _fail(errc::unexpected_end, _at, "unexpected end of input inside a string of indefinite length");
                                }
                                if (_p[_at] == 0xFF) {
                                    ++_at;
                                    break;
                                }
                                size_t cs = _at;
                                uint8_t cb = _p[_at++];
                                if ((cb >> 5) != major || (cb & 31) == 31) {
                                    return _fail(errc::syntax, cs, "a chunk of a string of indefinite length that is not a definite string of its type");
                                }
                                uint64_t len;
                                if (!_argument(cb & 31, len, cs)) {
                                    return unexpected<error>(std::move(_e));
                                }
                                if (len > _n - _at) {
                                    return _fail(errc::unexpected_end, cs, "a string longer than the input");
                                }
                                s.append(reinterpret_cast<const char*>(_p + _at), size_t(len));
                                _at += size_t(len);
                            }
                        } else {
                            if (arg > _n - _at) {
                                return _fail(errc::unexpected_end, start, "a string longer than the input");
                            }
                            s.assign(reinterpret_cast<const char*>(_p + _at), size_t(arg));
                            _at += size_t(arg);
                        }
                        if (major == 3 && !_o.allow_invalid_utf8 && !utf8_text_valid(s.data(), s.data() + s.size())) {
                            return _fail(errc::invalid_utf8, start, "invalid UTF-8 in a text string");
                        }
                        values.push_back(CborAccess::of_string(major == 2 ? cbor::kind::bytes : cbor::kind::text, string(s)));
                        break;
                    }
                    case 4:
                    case 5:
                    case 6: {
                        if (stack.size() + 1 > _o.max_depth) {
                            return _fail(errc::depth_limit, start, "items nested deeper than max_depth");
                        }
                        uint64_t items = major == 6 ? 1 : major == 5 ? arg * 2 : arg;
                        // each item takes a byte at least: a count past the
                        // input is refused before anything is held
                        if (!indefinite && major != 6 && (arg > _n - _at || (major == 5 && arg > (_n - _at) / 2))) {
                            return _fail(errc::unexpected_end, start, "more items than the input holds");
                        }
                        stack.push_back({major, indefinite, items, arg, values.size(), start});
                        continue;
                    }
                    case 7:
                        if (info < 24) {
                            values.push_back(CborAccess::simple(arg));
                        } else if (info == 24) {
                            if (arg < 32) {
                                return _fail(errc::syntax, start, "a simple value under 32 in two bytes");
                            }
                            values.push_back(CborAccess::simple(arg));
                        } else if (info == 25) {
                            values.push_back(cbor(cbor_from_half(uint16_t(arg))));
                        } else if (info == 26) {
                            values.push_back(cbor(double(std::bit_cast<float>(uint32_t(arg)))));
                        } else if (info == 27) {
                            values.push_back(cbor(std::bit_cast<double>(arg)));
                        }
                        break;
                }
                _count(stack);
            }
            if (_at != _n) {
                return _fail(errc::syntax, _at, "bytes after the value");
            }
            return std::move(values[0]);
        }

        bool CborParser::_argument(uint8_t info, uint64_t& arg, size_t start) noexcept {
            arg = 0;
            if (info < 24) {
                arg = info;
                return true;
            }
            if (info > 27) {
                _e = error(errc::syntax, start, string("the reserved additional information 28 to 30"));
                return false;
            }
            size_t k = size_t(1) << (info - 24);
            if (_n - _at < k) {
                _e = error(errc::unexpected_end, _at, string("unexpected end of input inside an argument"));
                return false;
            }
            for (size_t i = 0; i < k; ++i) {
                arg = arg << 8 | _p[_at + i];
            }
            _at += k;
            return true;
        }

        auto CborParser::_close(uint8_t major, uint64_t tag, vector<cbor>& values, size_t first, size_t start) noexcept -> expected<cbor, error> {
            size_t n = values.size() - first;
            if (major == 6) {
                return cbor::tagged(tag, values[first]);
            }
            if (major == 4) {
                if (n == 0) {
                    return CborAccess::array_of(nullptr, 0);
                }
                return CborAccess::array_of(CborAccess::buffer_moved(values.data() + first, n), n);
            }
            return CborAccess::map_from(values, first, n / 2, _o, start, &_memo);
        }
    }

    expected<cbor, cbor::error> cbor::parse(span<const byte> bytes) noexcept {
        return parse(bytes, options());
    }

    expected<cbor, cbor::error> cbor::parse(span<const byte> bytes, const options& o) noexcept {
        return detail::CborParser(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size(), o).run();
    }

    expected<cbor, cbor::error> cbor::parse(const io::reader& in) {
        return parse(in, options());
    }

    expected<cbor, cbor::error> cbor::parse(const io::reader& in, const options& o) {
        auto bytes = detail::read_item(in, detail::CborItemScan(o.max_depth), o.max_size);
        if (!bytes) {
            return unexpected<error>(std::move(bytes.error()));
        }
        return parse(*bytes, o);
    }

    async::task<expected<cbor, cbor::error>> cbor::async_parse(io::reader in, options o) noexcept {
        auto bytes = co_await detail::async_read_item(std::move(in), detail::CborItemScan(o.max_depth), o.max_size);
        if (!bytes) {
            co_return unexpected<error>(std::move(bytes.error()));
        }
        co_return parse(*bytes, o);
    }

    cbor cbor::from_json(const json& top) noexcept {
        struct Frame {
            const json* src;
            size_t next;
            vector<cbor> items;          // an array's elements, a map's values
        };
        vector<Frame> stack;
        cbor result;
        auto scalar = [](const json& j, bool& container) -> cbor {
            container = false;
            switch (j.type()) {
                case json::kind::null: return cbor();
                case json::kind::boolean: return cbor(j.as_bool(false));
                case json::kind::number:
                    if (j.is_int()) {
                        return cbor(j.as_int(0));
                    }
                    if (j.is_uint()) {
                        return cbor(j.as_uint(0));
                    }
                    // an integer past 64 bits kept as its literal: a bignum
                    if (auto t = j.number_text()) {
                        if (auto b = math::big_integer::parse(*t)) {
                            return cbor(*b);
                        }
                    }
                    if (j.is_double()) {
                        return cbor(j.as_double(0));
                    }
                    return cbor();
                case json::kind::string: return cbor(j.as_string());
                default:
                    container = true;
                    return cbor();
            }
        };
        bool container;
        cbor first = scalar(top, container);
        if (!container) {
            return first;
        }
        // a frame's items reserved at their count, the value's own (the
        // fuzzing's 1 120 bytes of a thousand items: grown by doubling, then
        // copied, they cost three times the elements, fix-fuzz-five 3), and
        // moved into the container made of them
        auto open = [&stack](const json* src) {
            stack.push_back(Frame{src, 0, {}});
            stack.back().items.reserve(src->size());
        };
        open(&top);
        while (!stack.empty()) {
            Frame& f = stack.back();
            size_t n = f.src->size();
            if (f.next == n) {
                cbor made;
                if (n == 0) {
                    made = f.src->type() == json::kind::array ? detail::CborAccess::array_of(nullptr, 0) : detail::CborAccess::map_of(nullptr, 0);
                } else if (f.src->type() == json::kind::array) {
                    made = detail::CborAccess::array_of(detail::CborAccess::buffer_moved(f.items.data(), n), n);
                } else {
                    vector<member> ms;
                    ms.reserve(n);
                    auto src = f.src->members();
                    for (size_t i = 0; i < n; ++i) {
                        ms.push_back(member{cbor(src[i].key), std::move(f.items[i])});
                    }
                    made = detail::CborAccess::map_of(detail::CborAccess::buffer_moved(ms.data(), n), n);
                }
                stack.pop_back();
                if (stack.empty()) {
                    result = made;
                } else {
                    stack.back().items.push_back(std::move(made));
                }
                continue;
            }
            const json& child = f.src->type() == json::kind::array ? f.src->elements()[f.next] : f.src->members()[f.next].value;
            ++f.next;
            cbor c = scalar(child, container);
            if (container) {
                open(&child);   // f is gone past here
            } else {
                f.items.push_back(std::move(c));
            }
        }
        return result;
    }

    json cbor::to_json() const noexcept {
        struct Frame {
            const cbor* src;
            size_t next;
            uint64_t hint;               // the tag 21, 22 or 23 over it
            vector<json> items;
        };
        vector<Frame> stack;
        json result;
        auto scalar = [](const cbor& c, uint64_t hint, bool& container) -> json {
            container = false;
            switch (c.type()) {
                case kind::boolean: return json(c.as_bool(false));
                case kind::integer:
                    if (c.is_int()) {
                        return json(c.as_int(0));
                    }
                    if (c.is_uint()) {
                        return json(c.as_uint(0));
                    }
                    return json::parse(c.as_big_integer()->to_string()).value_or(json(c.as_double(0)));
                case kind::floating: {
                    double d = c.as_double(0);
                    return std::isfinite(d) ? json(d) : json();
                }
                case kind::text: return json(c.as_string());
                case kind::bytes:
                case kind::extension: {
                    auto b = c.as_bytes();
                    return json(hint == 23 ? hex::encode(b) : hint == 22 ? base64::standard.encode(b) : base64::raw_url.encode(b));
                }
                case kind::tag:
                    if (c.tag() == 2 || c.tag() == 3) {
                        if (auto big = c.as_big_integer()) {
                            return json::parse(big->to_string()).value_or(json());
                        }
                    }
                    container = true;
                    return json();
                case kind::array:
                case kind::map:
                    container = true;
                    return json();
                default:
                    return json();
            }
        };
        bool container;
        json first = scalar(*this, 0, container);
        if (!container) {
            return first;
        }
        // a frame's items reserved at their count, the value's own, and an
        // array's moved into the json made of them (json::array copied
        // them twice, by doubling: the fuzzing's 1 120 bytes of a thousand
        // items cost five times the elements, fix-fuzz-five 3)
        auto open = [&stack](const cbor* src, uint64_t hint) {
            stack.push_back(Frame{src, 0, hint, {}});
            stack.back().items.reserve(src->type() == kind::tag ? 1 : src->size());
        };
        open(this, 0);
        while (!stack.empty()) {
            Frame& f = stack.back();
            const cbor& src = *f.src;
            size_t n = src.type() == kind::tag ? 1 : src.size();
            if (f.next == n) {
                json made;
                if (src.type() == kind::tag) {
                    made = std::move(f.items[0]);
                } else if (src.type() == kind::array) {
                    made = detail::JsonAccess::array_of(f.items.data(), n);
                } else {
                    json::builder b;
                    auto ms = src.members();
                    for (size_t i = 0; i < n; ++i) {
                        const cbor& key = ms[i].key;
                        b.set(key.is_string() ? key.as_string() : key.to_string(), f.items[i]);
                    }
                    made = n ? b.build() : json::object({});
                }
                stack.pop_back();
                if (stack.empty()) {
                    result = made;
                } else {
                    stack.back().items.push_back(std::move(made));
                }
                continue;
            }
            const cbor* child = src.type() == kind::tag ? src._elements() : src.type() == kind::array ? src._elements() + f.next : &src._members()[f.next].value;
            ++f.next;
            uint64_t hint = src.type() == kind::tag && src.tag() >= 21 && src.tag() <= 23 ? src.tag() : f.hint;
            json j = scalar(*child, hint, container);
            if (container) {
                open(child, hint);   // f is gone past here
            } else {
                f.items.push_back(std::move(j));
            }
        }
        return result;
    }

    namespace detail {
        void cbor_number(std::string& s, double d) noexcept {
            if (std::isnan(d)) {
                s += "NaN";
                return;
            }
            if (std::isinf(d)) {
                s += d < 0 ? "-Infinity" : "Infinity";
                return;
            }
            char room[NumberTextSize];
            size_t n = number_text(room, d);
            std::string t(room, n);
            // a float always shows itself one: 1.0, 1.0e+300
            size_t e = t.find('e');
            std::string mantissa = e == std::string::npos ? t : t.substr(0, e);
            if (mantissa.find('.') == std::string::npos) {
                mantissa += ".0";
            }
            s += mantissa;
            if (e != std::string::npos) {
                s += t.substr(e);
            }
        }

        void cbor_text(std::string& s, std::string_view v) noexcept {
            static constexpr char digits[] = "0123456789abcdef";
            s += '"';
            for (char ch : v) {
                auto c = uint8_t(ch);
                if (c == '"' || c == '\\') {
                    s += '\\';
                    s += ch;
                } else if (c < 0x20) {
                    s += "\\u00";
                    s += digits[c >> 4];
                    s += digits[c & 15];
                } else {
                    s += ch;
                }
            }
            s += '"';
        }
    }

    string cbor::to_string() const {
        std::string s;
        struct Frame {
            const cbor* items;
            const member* members;
            size_t n;
            size_t at;
            char close;
            bool is_map;
        };
        std::vector<Frame> stack;
        auto one = [&](const cbor& c) {
            switch (c._kind) {
                case kind::null: s += "null"; break;
                case kind::undefined: s += "undefined"; break;
                case kind::boolean: s += c._bits ? "true" : "false"; break;
                case kind::simple: s += "simple(" + std::to_string(c._bits) + ")"; break;
                case kind::integer:
                    if (c._aux) {
                        if (c._bits == UINT64_MAX) {
                            s += "-18446744073709551616";
                        } else {
                            s += "-" + std::to_string(c._bits + 1);
                        }
                    } else {
                        s += std::to_string(c._bits);
                    }
                    break;
                case kind::floating: detail::cbor_number(s, std::bit_cast<double>(c._bits)); break;
                case kind::bytes:
                case kind::extension: {
                    if (c._kind == kind::extension) {
                        s += "extension(" + std::to_string(int8_t(c._bits)) + ", ";
                    }
                    static constexpr char digits[] = "0123456789abcdef";
                    s += "h'";
                    for (char ch : c._string().as_string_view()) {
                        s += digits[uint8_t(ch) >> 4];
                        s += digits[uint8_t(ch) & 15];
                    }
                    s += "'";
                    if (c._kind == kind::extension) {
                        s += ")";
                    }
                    break;
                }
                case kind::text: detail::cbor_text(s, c._string().as_string_view()); break;
                case kind::array:
                    s += '[';
                    stack.push_back({c._elements(), nullptr, size_t(c._bits), 0, ']', false});
                    break;
                case kind::map:
                    s += '{';
                    stack.push_back({nullptr, c._members(), size_t(c._bits), 0, '}', true});
                    break;
                case kind::tag:
                    s += std::to_string(c._bits) + "(";
                    stack.push_back({c._elements(), nullptr, 1, 0, ')', false});
                    break;
            }
        };
        one(*this);
        while (!stack.empty()) {
            Frame& f = stack.back();
            if (!f.is_map) {
                if (f.at == f.n) {
                    s += f.close;
                    stack.pop_back();
                    continue;
                }
                if (f.at) {
                    s += ", ";
                }
                const cbor& c = f.items[f.at++];
                one(c);
            } else {
                if (f.at == 2 * f.n) {
                    s += '}';
                    stack.pop_back();
                    continue;
                }
                bool key = f.at % 2 == 0;
                if (key && f.at) {
                    s += ", ";
                } else if (!key) {
                    s += ": ";
                }
                const member& m = f.members[f.at / 2];
                ++f.at;
                one(key ? m.key : m.value);
            }
        }
        return string(s);
    }
}

namespace sgcl::inline v1::encoding {
    cbor cbor::undefined() noexcept {
        cbor c;
        c._kind = kind::undefined;
        return c;
    }

    cbor cbor::operator[](string_view key) const noexcept {
        // what _find(cbor(string(key))) finds, without the node: a text
        // key of these characters (_equals of two texts)
        if (_kind != kind::map) {
            return cbor();
        }
        const member* m = _members();
        for (size_t i = 0; i < _bits; ++i) {
            const cbor& k = m[i].key;
            if (k._kind == kind::text && k._bits == 0 && k._string().as_string_view() == key) {
                return m[i].value;
            }
        }
        return cbor();
    }

    namespace detail {
        auto CborAccess::extension_of(int8_t type, const string& data) noexcept -> cbor {
            cbor c = of_string(cbor::kind::extension, data);
            c._bits = uint64_t(int64_t(type));
            return c;
        }

        void CborWriter::put(uint64_t v, int n) noexcept {
            for (int i = n - 1; i >= 0; --i) {
                out += char(uint8_t(v >> (8 * i)));
            }
        }
    }

    cbor cbor::_at(const cbor& key) const noexcept {
        size_t i = _find(key);
        return i == size_t(-1) ? cbor() : _members()[i].value;
    }
}

namespace sgcl::inline v1::encoding {
    async::task<expected<cbor, cbor::error>> cbor::async_parse(io::reader in) noexcept {
        return async_parse(std::move(in), options());
    }
}
