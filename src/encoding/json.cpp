//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/encoding/json.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/connection_buffer.h>   // BufferKeep
#include <sgcl/core/detail/frame_stack.h>
#include <sgcl/core/detail/json_number.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/detail/lent.h>
#include <sgcl/core/detail/maker.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/detail/constraints.h>
#include <sgcl/encoding/detail/element_block.h>
#include <sgcl/encoding/detail/files.h>
#include <sgcl/encoding/detail/typed_walks.h>
#include <sgcl/encoding/detail/json_out.h>
#include <sgcl/encoding/detail/json_relaxed.h>
#include <sgcl/encoding/detail/json_text.h>
#include <sgcl/encoding/detail/kept_way.h>
#include <sgcl/encoding/detail/position.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/json.h>
#include <sgcl/encoding/mixin/document_ops.h>
#include <src/encoding/detail/held_entries.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/detail/bytes.h>
#include <sgcl/io/error.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/stream.h>
#include <sgcl/io/writer.h>
#include <src/encoding/json_state.h>
#include <src/core/detail/stack_guard.h>
#include <src/core/detail/text_simd.h>
#include <src/encoding/detail/flush_turn.h>
#include <src/encoding/detail/kept_way.h>
#include <src/encoding/detail/plain_copies.h>
#include <src/encoding/detail/kind_values.h>
#include <sgcl/core/detail/bytes.h>

#include <algorithm>
#include <bit>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::encoding {
    auto json::type() const noexcept -> kind {
        switch (_tag) {
            case Tag::null: return kind::null;
            case Tag::boolean: return kind::boolean;
            case Tag::int64:
            case Tag::uint64:
            case Tag::float64:
            case Tag::number_text: return kind::number;
            case Tag::string: return kind::string;
            case Tag::array: return kind::array;
            case Tag::object:
            case Tag::large_object: return kind::object;
        }
        return kind::null;
    }

    namespace detail {
        auto JsonAccess::array_of(json* first, size_t n) noexcept -> json {
            json j;
            j._tag = json::Tag::array;
            j._bits = n;
            if (n) {
                json* p = json_buffer<json>(n, j._ptr);
                for (size_t i = 0; i < n; ++i) {
                    Maker<json>::construct(p + i, std::move(first[i]));
                }
            }
            return j;
        }

        auto JsonAccess::object_of(json::member* first, size_t n) noexcept -> json {
            json j;
            j._tag = json::Tag::object;
            j._bits = n;
            if (n == 0) {
                return j;
            }
            tracked_ptr<const void> owner;
            json::member* p = json_buffer<json::member>(n, owner);
            for (size_t i = 0; i < n; ++i) {
                Maker<json::member>::construct(p + i, std::move(first[i]));
            }
            if (n <= SmallObject) {
                j._ptr = std::move(owner);
                return j;
            }
            size_t cap = std::bit_ceil(n * 2);
            tracked_ptr<const void> slots_owner;
            uint32_t* slots = json_buffer<uint32_t>(cap, slots_owner);
            sgcl::detail::fill_bytes(slots, 0, cap * sizeof(uint32_t));   // managed memory of numbers is not zeroed
            size_t mask = cap - 1;
            for (size_t i = 0; i < n; ++i) {
                size_t s = p[i].key.hash() & mask;
                while (slots[s]) {
                    s = (s + 1) & mask;
                }
                slots[s] = uint32_t(i + 1);
            }
            auto node = make_tracked<JsonLargeObject>();
            node->members = std::move(owner);
            node->slots = std::move(slots_owner);
            node->mask = uint32_t(mask);
            j._ptr = std::move(node);
            j._tag = json::Tag::large_object;
            return j;
        }

        size_t JsonAccess::distinct(vector<json::member>& ms, size_t from, bool keep_last) noexcept {
            size_t n = ms.size() - from;
            json::member* m = ms.data() + from;
            size_t first_dup = NotFoundIndex;
            std::vector<bool> dropped;
            auto drop = [&](size_t earlier, size_t later) {
                if (first_dup == NotFoundIndex || later < first_dup) {
                    first_dup = later;
                }
                if (keep_last) {
                    if (dropped.empty()) {
                        dropped.assign(n, false);
                    }
                    dropped[earlier] = true;
                }
            };
            if (n <= SmallObject) {
                for (size_t i = 1; i < n; ++i) {
                    auto ki = m[i].key.as_string_view();
                    for (size_t k = 0; k < i; ++k) {
                        if (m[k].key.size() == ki.size() && m[k].key.as_string_view() == ki && (dropped.empty() || !dropped[k])) {
                            drop(k, i);
                            if (!keep_last) {
                                return first_dup;
                            }
                            break;
                        }
                    }
                }
            } else {
                size_t cap = std::bit_ceil(n * 2);
                size_t mask = cap - 1;
                std::vector<uint32_t> slots(cap, 0);
                for (size_t i = 0; i < n; ++i) {
                    size_t s = m[i].key.hash() & mask;
                    for (;;) {
                        uint32_t e = slots[s];
                        if (!e) {
                            slots[s] = uint32_t(i + 1);
                            break;
                        }
                        if (m[e - 1].key == m[i].key) {
                            drop(e - 1, i);
                            if (!keep_last) {
                                return first_dup;
                            }
                            slots[s] = uint32_t(i + 1);
                            break;
                        }
                        s = (s + 1) & mask;
                    }
                }
            }
            if (first_dup != NotFoundIndex && keep_last) {
                size_t w = 0;
                for (size_t i = 0; i < n; ++i) {
                    if (!dropped[i]) {
                        if (w != i) {
                            m[w] = std::move(m[i]);
                        }
                        ++w;
                    }
                }
                ms.resize(from + w);
            }
            return first_dup == NotFoundIndex ? n : first_dup;
        }

        auto JsonAccess::number_literal(const json& j, char (&room)[NumberTextSize]) noexcept -> std::string_view {
            switch (j._tag) {
                case json::Tag::int64:
                    return std::string_view(room, encoding::detail::integer_text(room, int64_t(j._bits)));
                case json::Tag::uint64:
                    return std::string_view(room, encoding::detail::integer_text(room, j._bits));
                case json::Tag::float64:
                    return std::string_view(room, encoding::detail::number_text(room, std::bit_cast<double>(j._bits)));
                case json::Tag::number_text:
                    return j._string().as_string_view();
                default:
                    return {};
            }
        }

        void JsonAccess::write_scalar(JsonOut& out, const json& j) noexcept {
            switch (j._tag) {
                case json::Tag::null:
                    out.null();
                    break;
                case json::Tag::boolean:
                    out.boolean(j._bits != 0);
                    break;
                case json::Tag::int64:
                    out.integer(int64_t(j._bits));
                    break;
                case json::Tag::uint64:
                    out.integer(j._bits);
                    break;
                case json::Tag::float64:
                    out.floating(std::bit_cast<double>(j._bits));
                    break;
                case json::Tag::number_text:
                    out.literal(j._string().as_string_view());
                    break;
                case json::Tag::string:
                    out.quoted(j._string().as_string_view());
                    break;
                default:
                    break;
            }
        }

        NormalDecimal normal_decimal(std::string_view lit) noexcept {
            Decimal d = decimal_of(lit);
            NormalDecimal r;
            std::string all;
            all.reserve(d.integer.size() + d.fraction.size());
            all.append(d.integer);
            all.append(d.fraction);
            size_t lead = 0;
            while (lead < all.size() && all[lead] == '0') {
                ++lead;
            }
            size_t last = all.size();
            while (last > lead && all[last - 1] == '0') {
                --last;
            }
            if (lead == last) {
                return r;   // zero
            }
            r.negative = d.negative;
            r.digits = all.substr(lead, last - lead);
            r.point = int64_t(d.integer.size()) - int64_t(lead) + d.exponent;
            return r;
        }
    }

    detail::DocumentNumber json::_literal_number() const noexcept {
        return detail::json_document_number(_string().as_string_view());
    }

    string json::_text_of_value() const {
        char room[sgcl::detail::NumberTextSize];
        switch (_tag) {
            case Tag::null: return string();
            case Tag::boolean: return string(_bits ? "true" : "false");
            case Tag::int64: return string(std::string_view(room, sgcl::detail::integer_text(room, int64_t(_bits))));
            case Tag::uint64: return string(std::string_view(room, sgcl::detail::integer_text(room, _bits)));
            case Tag::float64: return string(std::string_view(room, sgcl::detail::number_text(room, std::bit_cast<double>(_bits))));
            case Tag::number_text:
            case Tag::string: return _string();
            case Tag::array:
            case Tag::object:
            case Tag::large_object: return to_string();
        }
        return string();
    }

    // inlined into its two callers: json's == is hot (hash tables, a
    // filter's ==), and a call of the walk cost two scalars 8 % more
    template<bool Counted>
    SGCL_ALWAYS_INLINE auto json::_equals_walk(const json* a, const json* b, size_t* left) noexcept -> Equal {
        // an explicit stack of the containers being compared, a level each
        // with the place of its next pair: a value built by hand may be
        // deeper than any stack of calls, and the stack holds a level, not
        // a container's every pair. The first pair is not on it: two
        // scalars compare with no allocation (a JSONPath filter's @ == 1
        // over every element allocated the stack's 16 bytes an element, D2)
        struct Level {
            const json* a;
            const json* b;
            size_t next;
        };
        std::vector<Level> todo;
        for (;;) {
            kind ka = a->type(), kb = b->type();
            if (ka != kb) {
                return Equal::no;
            }
            if constexpr (Counted) {
                // the pair, and the bytes a pair of strings compares or
                // the digits a number kept as its text is read for (each
                // side so kept, against a number of any form)
                size_t cost = 1;
                if (ka == kind::string) {
                    cost += std::min(a->_string().size(), b->_string().size()) / 64;
                } else if (ka == kind::number) {
                    cost += ((a->_tag == Tag::number_text ? a->_string().size() : 0) + (b->_tag == Tag::number_text ? b->_string().size() : 0)) / 64;
                }
                if (cost > *left) {
                    return Equal::over;
                }
                *left -= cost;
            }
            switch (ka) {
                case kind::null:
                    break;
                case kind::boolean:
                    if (a->_bits != b->_bits) {
                        return Equal::no;
                    }
                    break;
                case kind::string:
                    if (a->_string() != b->_string()) {
                        return Equal::no;
                    }
                    break;
                case kind::number: {
                    Tag ta = a->_tag, tb = b->_tag;
                    if (ta > tb) {
                        std::swap(a, b);
                        std::swap(ta, tb);
                    }
                    // ta <= tb: int64 < uint64 < float64 < number_text
                    bool same;
                    if (tb == Tag::number_text) {
                        if (ta == Tag::number_text) {
                            same = detail::normal_decimal(a->_string().as_string_view()) == detail::normal_decimal(b->_string().as_string_view());
                        } else if (ta == Tag::float64) {
                            same = b->is_double() && b->as_double(0) == std::bit_cast<double>(a->_bits);
                        } else if (ta == Tag::int64) {
                            same = b->is_int() && b->as_int(0) == int64_t(a->_bits);
                        } else {
                            same = b->is_uint() && b->as_uint(0) == a->_bits;
                        }
                    } else if (ta == tb) {
                        same = ta == Tag::float64 ? std::bit_cast<double>(a->_bits) == std::bit_cast<double>(b->_bits) : a->_bits == b->_bits;
                    } else if (tb == Tag::float64) {
                        // an integer and a double compare as doubles: what a
                        // double is written as, read back as an integer, is it
                        double d = std::bit_cast<double>(b->_bits);
                        same = (ta == Tag::int64 ? double(int64_t(a->_bits)) : double(a->_bits)) == d;
                    } else {
                        same = false;   // an int64 and an uint64 never hold the same value: the uint64 is past INT64_MAX
                    }
                    if (!same) {
                        return Equal::no;
                    }
                    break;
                }
                case kind::array:
                case kind::object:
                    if (a->_bits != b->_bits) {
                        return Equal::no;
                    }
                    if (a->_bits != 0) {
                        todo.push_back(Level{a, b, 0});
                    }
                    break;
            }
            // the next pair: the next child of the deepest level not done
            for (;;) {
                if (todo.empty()) {
                    return Equal::yes;
                }
                Level& l = todo.back();
                if (l.next == l.a->_bits) {
                    todo.pop_back();
                    continue;
                }
                const size_t i = l.next++;
                if (l.a->_tag == Tag::array) {
                    a = l.a->_elements() + i;
                    b = l.b->_elements() + i;
                } else {
                    // objects as sets of members: each of a's looked up in b
                    auto& k = l.a->_members()[i].key;
                    if constexpr (Counted) {
                        // the key's bytes hashed and compared
                        if (k.size() / 64 > *left) {
                            return Equal::over;
                        }
                        *left -= k.size() / 64;
                    }
                    size_t j = l.b->_find_index(k.as_string_view(), k.hash());
                    if (j == NotFound) {
                        return Equal::no;
                    }
                    a = &l.a->_members()[i].value;
                    b = &l.b->_members()[j].value;
                }
                break;
            }
        }
    }

    bool json::_equals(const json& o) const noexcept {
        return _equals_walk<false>(this, &o, nullptr) == Equal::yes;
    }

    namespace detail {
        optional<bool> JsonAccess::equal_within(const json& a, const json& b, size_t& left) noexcept {
            const json::Equal r = json::_equals_walk<true>(&a, &b, &left);
            if (r == json::Equal::over) {
                return nullopt;
            }
            return r == json::Equal::yes;
        }
    }

    size_t json::hash() const noexcept {
        // numbers hash by their double (equal numbers have equal doubles),
        // an array by its elements in order, an object by the sum of its
        // members' hashes, in any order; iterative, as the comparison is.
        // A container's hash is folded in when its last child is done.
        // Every step through the per-process key (KeyedHash, combine): the
        // values that share one hash cannot be made ahead (an array folded
        // by an unkeyed, invertible mix let crafted arrays share one, and a
        // table by hash, as uniqueItems keeps, compare all of them)
        struct Frame {
            const json* value;
            size_t next;
            size_t h;
        };
        const sgcl::detail::KeyedHash keyed;
        auto scalar = [&](const json& j) -> size_t {
            switch (j._tag) {
                case Tag::null:
                    return keyed(uint64_t(0x6e756c6c));
                case Tag::boolean:
                    return keyed(uint64_t(j._bits + 0x626f6f6c));
                case Tag::string:
                    return j._string().hash();
                default: {
                    if (j.is_double()) {
                        return keyed(std::bit_cast<uint64_t>(j.as_double(0) == 0 ? 0.0 : j.as_double(0)));
                    }
                    auto n = detail::normal_decimal(j._string().as_string_view());
                    return keyed(uint64_t(string::hash_of(n.digits) ^ uint64_t(n.point) ^ n.negative));
                }
            }
        };
        std::vector<Frame> stack;
        size_t result = 0;
        const json* v = this;
        for (;;) {
            size_t h;
            if (v->is_array() || v->is_object()) {
                stack.push_back(Frame{v, 0, (v->is_array() ? 0x61727261u : 0x6f626a65u) + v->_bits});
                h = 0;
                v = nullptr;
            } else {
                h = scalar(*v);
            }
            // h is the hash of the value just done (none when a container
            // was opened): fold it into its parent, and close the parents done
            bool pending = v != nullptr;
            for (;;) {
                if (stack.empty()) {
                    return pending ? h : result;
                }
                Frame& f = stack.back();
                if (pending) {
                    if (f.value->is_array()) {
                        f.h = sgcl::detail::KeyedHash::combine(f.h, h);   // in order
                    } else {
                        f.h += sgcl::detail::KeyedHash::combine(f.value->_members()[f.next - 1].key.hash(), h);   // summed: any order
                    }
                }
                if (f.next < f.value->_bits) {
                    size_t i = f.next++;
                    v = f.value->is_array() ? &f.value->_elements()[i] : &f.value->_members()[i].value;
                    break;
                }
                h = f.h;
                pending = true;
                stack.pop_back();
                result = h;
            }
        }
    }

    namespace detail {
        bool JsonCursor::fail(errc code, const char* at, std::string detail) noexcept {
            if (!failure) {
                failure = error(code, base + uint64_t(at - begin), string(detail));
            }
            return false;
        }

        bool JsonCursor::string_token(std::string_view& out) noexcept {
            const char* start = ++p;
            StringScan state;
            errc code = errc::syntax;
            auto s = scan_string(start, p, end, true, state, scratch, options.allow_invalid_utf8, code);
            if (s != ScanStatus::done) {
                return fail_string(code, p);
            }
            out = state.decoded ? std::string_view(scratch) : std::string_view(start, size_t(p - 1 - start));
            return true;
        }

        bool JsonCursor::fail_string(errc code, const char* at) noexcept {
            switch (code) {
                case errc::unexpected_end:
                    return fail(code, at, "unexpected end of input inside a string");
                case errc::invalid_escape:
                    return fail(code, at, "invalid escape sequence in a string");
                case errc::invalid_utf8:
                    return fail(code, at, "invalid UTF-8 in a string");
                default:
                    return fail(code, at, "invalid character " + char_name(at, end) + " in a string: a control character must be escaped");
            }
        }

        bool JsonCursor::number_token(std::string_view& literal, bool& plain) noexcept {
            const char* start = p;
            NumberState s = NumberState::start;
            plain = true;
            if (scan_number(p, end, true, s, plain) != ScanStatus::done) {
                if (p == end) {
                    return fail(errc::unexpected_end, p, "unexpected end of input inside a number");
                }
                return fail(errc::syntax, p, "invalid character " + char_name(p, end) + " in a number");
            }
            literal = std::string_view(start, size_t(p - start));
            return true;
        }

        bool JsonCursor::fail_range(const char* at, std::string_view literal) noexcept {
            std::string lit(literal.substr(0, 40));
            if (literal.size() > 40) {
                lit += "...";
            }
            return fail(errc::out_of_range, at, "the number " + lit + " is out of range");
        }

        JsonScratchSlot& json_scratch_slot() noexcept {
            static thread_local JsonScratchSlot slot;
            return slot;
        }

        JsonScratchLease::JsonScratchLease() noexcept {
            auto& slot = json_scratch_slot();
            if (!slot.busy) {
                if (!slot.scratch) {
                    slot.scratch.emplace(make_tracked<JsonScratch>());
                }
                slot.busy = true;
                _slot = &slot;
                _scratch = slot.scratch->get();
            } else {
                _scratch = &_own;
            }
        }

        auto JsonParser::parse(const char* begin, const char* end, uint64_t base, uint32_t max_depth) -> expected<json, error> {
            JsonCursor c(begin, end, base, _options);
            json v;
            if (!_value(c, max_depth, v)) {
                return unexpected<error>(std::move(*c.failure));
            }
            c.space();
            if (!c.at_end()) {
                c.fail(errc::syntax, c.p, "invalid character " + char_name(c.p, c.end) + " after the value");
                return unexpected<error>(std::move(*c.failure));
            }
            return v;
        }

        bool JsonParser::_value(JsonCursor& c, uint32_t max_depth, json& out) {
            struct Frame {
                bool object;
                uint32_t start;   // the first of its elements or members on the stacks
            };
            std::vector<Frame> frames;
            JsonScratchLease scratch;
            _scratch = &*scratch;
            auto& values = _scratch->values;
            auto& members = _scratch->members;
            std::vector<const char*> key_at;   // where each key of members starts, for an error
            string key;
            json v;
            for (;;) {
                // --- a value ---
                c.space();
                if (c.at_end()) {
                    return c.fail_end("a value");
                }
                bool opened = false;
                switch (*c.p) {
                    case '{':
                    case '[': {
                        bool object = *c.p == '{';
                        if (frames.size() >= max_depth) {
                            return c.fail(errc::depth_limit, c.p, "nesting deeper than " + std::to_string(max_depth));
                        }
                        ++c.p;
                        c.space();
                        if (c.at_end()) {
                            return c.fail_end(object ? "a key or '}'" : "a value or ']'");
                        }
                        if (*c.p == (object ? '}' : ']')) {
                            ++c.p;
                            v = object ? JsonAccess::object_of(nullptr, 0) : JsonAccess::array_of(nullptr, 0);
                            break;
                        }
                        frames.push_back(Frame{object, uint32_t(object ? members.size() : values.size())});
                        opened = true;
                        break;
                    }
                    case '"': {
                        std::string_view s;
                        if (!c.string_token(s)) {
                            return false;
                        }
                        v = json(string(s));
                        break;
                    }
                    case 't':
                        if (!c.word("true")) {
                            return false;
                        }
                        v = json(true);
                        break;
                    case 'f':
                        if (!c.word("false")) {
                            return false;
                        }
                        v = json(false);
                        break;
                    case 'n':
                        if (!c.word("null")) {
                            return false;
                        }
                        v = json();
                        break;
                    default:
                        if (*c.p == '-' || is_digit(*c.p)) {
                            const char* at = c.p;
                            std::string_view lit;
                            bool plain;
                            if (!c.number_token(lit, plain) || !_number(c, at, lit, plain, v)) {
                                return false;
                            }
                            break;
                        }
                        return c.fail(errc::syntax, c.p, "invalid character " + char_name(c.p, c.end) + " where a value was expected");
                }
                if (opened) {
                    if (frames.back().object) {
                        if (!_key(c, members, key_at)) {
                            return false;
                        }
                    }
                    continue;
                }
                // --- the value is v: where it goes, and what may follow ---
                for (;;) {
                    if (frames.empty()) {
                        out = std::move(v);
                        return true;
                    }
                    Frame& f = frames.back();
                    if (f.object) {
                        members.back().value = std::move(v);
                    } else {
                        values.push_back(std::move(v));
                    }
                    c.space();
                    if (c.at_end()) {
                        return c.fail_end(f.object ? "',' or '}'" : "',' or ']'");
                    }
                    if (*c.p == ',') {
                        ++c.p;
                        if (f.object && !_key(c, members, key_at)) {
                            return false;
                        }
                        break;   // the next value
                    }
                    if (*c.p != (f.object ? '}' : ']')) {
                        return c.fail(errc::syntax, c.p, "invalid character " + char_name(c.p, c.end) + (f.object ? " after an object member, expected ',' or '}'" : " after an array element, expected ',' or ']'"));
                    }
                    ++c.p;
                    if (f.object) {
                        size_t n = members.size() - f.start;
                        size_t dup = JsonAccess::distinct(members, f.start, _options.allow_duplicate_keys);
                        if (dup != n && !_options.allow_duplicate_keys) {
                            auto& k = members[f.start + dup].key;
                            return c.fail(errc::duplicate_key, key_at[f.start + dup], "duplicate key \"" + std::string(k.as_string_view()) + "\"");
                        }
                        v = JsonAccess::object_of(members.data() + f.start, members.size() - f.start);
                        members.resize(f.start);
                        key_at.resize(f.start);
                    } else {
                        v = JsonAccess::array_of(values.data() + f.start, values.size() - f.start);
                        values.resize(f.start);
                    }
                    frames.pop_back();
                }
            }
        }

        bool JsonParser::_key(JsonCursor& c, vector<json::member>& members, std::vector<const char*>& key_at) {
            c.space();
            if (c.at_end()) {
                return c.fail_end("a key");
            }
            if (*c.p != '"') {
                return c.fail(errc::syntax, c.p, "invalid character " + char_name(c.p, c.end) + " where a key was expected");
            }
            key_at.push_back(c.p);
            std::string_view k;
            if (!c.string_token(k)) {
                return false;
            }
            members.push_back(json::member{_shared_key(k), json()});
            c.space();
            if (c.at_end()) {
                return c.fail_end("':'");
            }
            if (*c.p != ':') {
                return c.fail(errc::syntax, c.p, "invalid character " + char_name(c.p, c.end) + " after an object key, expected ':'");
            }
            ++c.p;
            return true;
        }

        auto JsonParser::_shared_key(std::string_view k) -> string {
            if (k.size() > KeyCacheMax) {
                return string(k);
            }
            auto& keys = _scratch->keys;
            if (keys.empty()) {
                keys.resize(KeyTable);
            }
            size_t h = k.size();
            for (char ch : k) {
                h = h * 31 + uint8_t(ch);
            }
            auto& slot = keys[(h ^ (h >> 7)) & (KeyTable - 1)];
            if (slot.size() == k.size() && slot.as_string_view() == k) {
                return slot;
            }
            slot = string(k);
            return slot;
        }

        bool JsonParser::_number(JsonCursor& c, const char* at, std::string_view lit, bool plain, json& v) {
            if (plain) {
                auto r = integer_of(lit);
                if (r.fit == IntegerFit::int64) {
                    // -0 is the double -0.0, which an integer cannot be
                    v = r.i == 0 && lit[0] == '-' ? json(-0.0) : json(r.i);
                } else if (r.fit == IntegerFit::uint64) {
                    v = json(r.u);
                } else {
                    v = JsonAccess::number_text(string(lit));
                }
                return true;
            }
            if (_options.keep_number_text) {
                v = JsonAccess::number_text(string(lit));
                return true;
            }
            auto d = floating_of<double>(lit);
            if (!d) {
                if (_options.json5) {
                    // JavaScript's Infinity and NaN (json_relaxed.h), which
                    // a json value cannot hold; a double field can
                    return c.fail(errc::unsupported_value, at, std::string(std::isnan(json5_out_of_range(lit)) ? "NaN" : "Infinity")
                        + " has no JSON value (a typed read into a double field takes it)");
                }
                return c.fail_range(at, lit);
            }
            v = json(*d);
            return true;
        }

        void write_json(JsonOut& out, const json& root) noexcept {
            struct Frame {
                const json* value;
                size_t next;
            };
            // The open values: a vector the thread keeps from one writing
            // to the next (none of its calls writes inside another), so a
            // value's writing allocates nothing here once one has run; one
            // grown past 4096 levels is let go. (A stack of 32 levels on
            // this frame, with a branch in every step, measured 3 per cent
            // slower over a large document.)
            thread_local std::vector<Frame> kept;
            std::vector<Frame> stack;
            stack.swap(kept);
            stack.clear();
            struct GiveBack {
                std::vector<Frame>& stack;
                std::vector<Frame>& kept;
                ~GiveBack() {
                    if (stack.capacity() <= 4096) {
                        stack.clear();
                        kept.swap(stack);
                    }
                }
            } give_back{stack, kept};
            auto emit = [&](const json& v) {
                if (v.is_array() || v.is_object()) {
                    bool object = v.is_object();
                    out.begin(object);
                    if (v.empty()) {
                        out.end(object);
                    } else {
                        stack.push_back(Frame{&v, 0});
                    }
                    return;
                }
                JsonAccess::write_scalar(out, v);
            };
            emit(root);
            while (!stack.empty()) {
                Frame& f = stack.back();
                const json& v = *f.value;
                if (f.next == v.size()) {
                    out.end(v.is_object());
                    stack.pop_back();
                    continue;
                }
                size_t i = f.next++;
                if (v.is_object()) {
                    auto& m = JsonAccess::raw_members(v)[i];
                    out.key(m.key.as_string_view());
                    emit(m.value);
                } else {
                    emit(JsonAccess::raw_elements(v)[i]);
                }
            }
        }
    }

    string json::to_string(const style& s) const {
        detail::JsonOut out(s.indent, s.escape_html);
        detail::JsonLent lent(out);   // the thread's block and stack: nothing allocated but the string
        out.limit(string::max_size());
        detail::write_json(out, *this);
        if (out.too_long()) {
            throw length_error("sgcl::encoding::json: a text longer than a string can hold");
        }
        return string(out.text().view());
    }

    namespace detail {
        optional<std::vector<std::string>> pointer_tokens(std::string_view p) noexcept {
            std::vector<std::string> out;
            if (p.empty()) {
                return out;
            }
            if (p[0] != '/') {
                return nullopt;
            }
            // a token a '/': the list's room asked once (a pointer of 4 700
            // slashes grew it by doubling, old and new at once,
            // fix-fuzz-five 3)
            out.reserve(size_t(std::count(p.begin(), p.end(), '/')));
            size_t i = 1;
            std::string t;
            for (;;) {
                if (i == p.size() || p[i] == '/') {
                    out.push_back(std::move(t));
                    t.clear();
                    if (i == p.size()) {
                        return out;
                    }
                    ++i;
                    continue;
                }
                if (p[i] == '~') {
                    if (i + 1 == p.size() || (p[i + 1] != '0' && p[i + 1] != '1')) {
                        return nullopt;
                    }
                    t += p[i + 1] == '0' ? '~' : '/';
                    i += 2;
                    continue;
                }
                t += p[i++];
            }
        }

        optional<size_t> pointer_index(std::string_view t) noexcept {
            if (t.empty() || t.size() > 18 || (t.size() > 1 && t[0] == '0')) {
                return nullopt;
            }
            size_t v = 0;
            for (char c : t) {
                if (!is_digit(c)) {
                    return nullopt;
                }
                v = v * 10 + size_t(c - '0');
            }
            return v;
        }
    }

    optional<json> json::at_path(string_view pointer) const noexcept {
        auto tokens = detail::pointer_tokens(pointer);
        if (!tokens) {
            return nullopt;
        }
        const json* v = this;
        for (auto& t : *tokens) {
            if (v->is_object()) {
                size_t i = v->_find_index(t, string::hash_of(t));
                if (i == NotFound) {
                    return nullopt;
                }
                v = &v->_members()[i].value;
            } else if (v->is_array()) {
                auto i = detail::pointer_index(t);
                if (!i || *i >= v->_bits) {
                    return nullopt;
                }
                v = &v->_elements()[*i];
            } else {
                return nullopt;
            }
        }
        return *v;
    }

    json json::set(const string& key, const json& value) const noexcept {
        if (!is_object() || _bits == 0) {   // the member alone, no list of them
            member m{key, value};
            return detail::JsonAccess::object_of(&m, 1);
        }
        size_t at = _find_index(key.as_string_view(), key.empty() ? string::hash_of({}) : key.hash());
        // the members' room asked once: a copy and a push_back took the
        // copy's size, then twice it
        vector<member> ms;
        ms.reserve(_bits + (at == NotFound));
        ms.insert(ms.end(), _members(), _members() + _bits);
        if (at == NotFound) {
            ms.push_back(member{key, value});
        } else {
            ms[at].value = value;
        }
        return detail::JsonAccess::object_of(ms.data(), ms.size());
    }

    json json::erase(string_view key) const noexcept {
        size_t at = is_object() ? _find_index(key, string::hash_of(key)) : NotFound;
        if (at == NotFound) {
            return *this;
        }
        vector<member> ms;
        ms.reserve(_bits - 1);
        for (size_t i = 0; i < _bits; ++i) {
            if (i != at) {
                ms.push_back(_members()[i]);
            }
        }
        return detail::JsonAccess::object_of(ms.data(), ms.size());
    }

    json json::set_path(string_view pointer, const json& value) const noexcept {
        auto tokens = detail::pointer_tokens(pointer);
        if (!tokens) {
            return *this;
        }
        if (tokens->empty()) {
            return value;
        }
        // the containers on the way that are there, top down; then the
        // value rebuilt bottom up. From the first level that is not there
        // (a member missing, or null) every level below is a new object of
        // one member, made bottom up without a place on the chain: a
        // pointer of 4 700 one-byte tokens made as many levels, each one
        // an empty object on the chain before (fix-fuzz-five 3)
        size_t n = tokens->size();
        size_t fresh = n;   // the first level made new; n: every one is there
        vector<json> chain;
        chain.push_back(*this);
        for (size_t i = 0; i + 1 < n; ++i) {
            const json& cur = chain.back();
            auto& t = (*tokens)[i];
            if (cur.is_null()) {
                fresh = i;
                break;
            }
            json next;
            if (cur.is_object()) {
                size_t at = cur._find_index(t, string::hash_of(t));
                if (at == NotFound) {
                    fresh = i + 1;
                    break;
                }
                next = cur._members()[at].value;
            } else if (cur.is_array()) {
                auto at = detail::pointer_index(t);
                if (!at || *at >= cur._bits) {
                    return *this;
                }
                next = cur._elements()[*at];
            } else {
                return *this;
            }
            chain.push_back(std::move(next));
        }
        json result;
        if (fresh < n) {
            result = value;
            for (size_t k = n; k-- > fresh;) {   // the object of level k holds token k
                member m{string((*tokens)[k]), std::move(result)};
                result = detail::JsonAccess::object_of(&m, 1);
            }
        } else {
            const json& cur = chain.back();
            auto& t = tokens->back();
            if (cur.is_null() || cur.is_object()) {
                result = cur.set(string(t), value);
            } else if (cur.is_array()) {
                if (t == "-") {
                    result = cur.push_back(value);
                } else {
                    auto at = detail::pointer_index(t);
                    if (!at || *at > cur._bits) {
                        return *this;
                    }
                    result = *at == cur._bits ? cur.push_back(value) : cur.set(*at, value);
                }
            } else {
                return *this;
            }
            fresh = n - 1;
        }
        for (size_t i = fresh; i-- > 0;) {
            json& parent = chain[i];
            auto& t = (*tokens)[i];
            if (parent.is_array()) {
                result = parent.set(*detail::pointer_index(t), result);
            } else {
                result = parent.set(string(t), result);
            }
        }
        return result;
    }

    namespace detail {
        auto JsonPatch::fail(fault f, std::string t) noexcept -> Result {
            Result r;
            r.why = f;
            r.text = std::move(t);
            return r;
        }

        auto JsonPatch::at(const json& doc, const std::vector<std::string>& tokens, size_t n, size_t from) noexcept -> const json* {
            const json* v = &doc;
            for (size_t i = from; i < n; ++i) {
                const auto& t = tokens[i];
                if (v->is_object()) {
                    const json* next = JsonAccess::member_of(*v, t);   // by the index, not a line of every member
                    if (!next) {
                        return nullptr;
                    }
                    v = next;
                } else if (v->is_array()) {
                    auto i2 = pointer_index(t);
                    if (!i2 || *i2 >= v->size()) {
                        return nullptr;
                    }
                    v = &v->elements()[*i2];
                } else {
                    return nullptr;
                }
            }
            return v;
        }

        auto JsonPatch::change(const json& doc, const std::vector<std::string>& tokens, edit e, const json& value, const char* what) noexcept -> Result {
            if (tokens.empty()) {
                if (e == edit::remove) {
                    return fail(fault::syntax, std::string(what) + ": the whole document cannot be removed");
                }
                Result r;
                r.value = value;
                return r;
            }
            size_t n = tokens.size();
            // the containers down to the target's parent
            vector<json> chain;
            chain.push_back(doc);
            for (size_t i = 0; i + 1 < n; ++i) {
                const json& cur = chain.back();
                std::vector<std::string> one{tokens[i]};
                const json* v = at(cur, one, 1);
                if (!v) {
                    return fail(fault::missing, std::string(what) + ": no value at " + prefix(tokens, i + 1));
                }
                chain.push_back(*v);
            }
            const json& parent = chain.back();
            const std::string& last = tokens.back();
            json result;
            if (parent.is_object()) {
                bool there = parent.contains(last);
                if (e != edit::add && !there) {
                    return fail(fault::missing, std::string(what) + ": no value at " + prefix(tokens, n));
                }
                result = e == edit::remove ? parent.erase(last) : parent.set(string(last), value);   // set keeps the key: the one string made
            } else if (parent.is_array()) {
                size_t size = parent.size();
                size_t index;
                if (last == "-") {
                    if (e != edit::add) {
                        return fail(fault::range, std::string(what) + ": \"-\" names no element at " + prefix(tokens, n));
                    }
                    index = size;
                } else {
                    auto i = pointer_index(last);
                    if (!i) {
                        return fail(fault::range, std::string(what) + ": not an index of an array at " + prefix(tokens, n));
                    }
                    index = *i;
                }
                if (index > size || (e != edit::add && index == size)) {
                    return fail(fault::range, std::string(what) + ": an index past the end of the array at " + prefix(tokens, n));
                }
                vector<json> es(parent.elements().begin(), parent.elements().end());
                if (e == edit::add) {
                    es.insert(es.begin() + ptrdiff_t(index), value);
                } else if (e == edit::remove) {
                    es.erase(es.begin() + ptrdiff_t(index));
                } else {
                    es[index] = value;
                }
                result = json::array(es);
            } else {
                return fail(fault::missing, std::string(what) + ": no container at " + prefix(tokens, n - 1));
            }
            // rebuilt upward
            for (size_t i = n - 1; i-- > 0;) {
                const json& p = chain[i];
                if (p.is_array()) {
                    result = p.set(*pointer_index(tokens[i]), result);
                } else {
                    result = p.set(string(tokens[i]), result);
                }
            }
            Result r;
            r.value = std::move(result);
            return r;
        }

        auto JsonPatch::prefix(const std::vector<std::string>& tokens, size_t n) noexcept -> std::string {
            std::string s;
            for (size_t i = 0; i < n; ++i) {
                s += '/';
                for (char c : tokens[i]) {
                    if (c == '~') {
                        s += "~0";
                    } else if (c == '/') {
                        s += "~1";
                    } else {
                        s += c;
                    }
                }
            }
            return s.empty() ? std::string("\"\"") : s;
        }

        auto JsonPatchDoc::apply(const json& op) noexcept -> Result {
            if (!op.is_object()) {
                return JsonPatch::fail(fault::syntax, "an operation that is not an object");
            }
            if (!op["op"].is_string()) {
                return JsonPatch::fail(fault::syntax, "an operation without \"op\"");
            }
            auto name = op["op"].as_string();
            if (!op["path"].is_string()) {
                return JsonPatch::fail(fault::syntax, "an operation without \"path\"");
            }
            auto path_text = op["path"].as_string();
            auto path = pointer_tokens(path_text.as_string_view());
            if (!path) {
                return JsonPatch::fail(fault::syntax, "\"path\" is not a JSON Pointer: " + std::string(path_text.as_string_view()));
            }
            std::string n(name.as_string_view());
            bool has_value = op.contains("value");
            json value = op["value"];
            if (n == "add" || n == "replace" || n == "test") {
                if (!has_value) {
                    return JsonPatch::fail(fault::syntax, "a " + n + " without \"value\"");
                }
                if (n == "test") {
                    auto same = _test(*path, value);
                    if (!same) {
                        return JsonPatch::fail(fault::missing, "test: no value at " + JsonPatch::prefix(*path, path->size()));
                    }
                    if (!*same) {
                        return JsonPatch::fail(fault::test, "test: the value at " + JsonPatch::prefix(*path, path->size()) + " is not the one given");
                    }
                    return Result();
                }
                return _change(*path, n == "add" ? JsonPatch::edit::add : JsonPatch::edit::replace, value, n.c_str());
            }
            if (n == "remove") {
                return _change(*path, JsonPatch::edit::remove, json(), "remove");
            }
            if (n == "move" || n == "copy") {
                if (!op["from"].is_string()) {
                    return JsonPatch::fail(fault::syntax, "a " + n + " without \"from\"");
                }
                auto from_text = op["from"].as_string();
                auto from = pointer_tokens(from_text.as_string_view());
                if (!from) {
                    return JsonPatch::fail(fault::syntax, "\"from\" is not a JSON Pointer: " + std::string(from_text.as_string_view()));
                }
                auto moved = _get(*from);
                if (!moved) {
                    return JsonPatch::fail(fault::missing, n + ": no value at " + JsonPatch::prefix(*from, from->size()));
                }
                if (n == "copy") {
                    return _change(*path, JsonPatch::edit::add, *moved, "copy");
                }
                // a value cannot move into one of its own children
                if (from->size() < path->size() && std::equal(from->begin(), from->end(), path->begin())) {
                    return JsonPatch::fail(fault::syntax, "move: from " + JsonPatch::prefix(*from, from->size()) + " into its own child");
                }
                if (*from == *path) {
                    return Result();
                }
                auto removed = _change(*from, JsonPatch::edit::remove, json(), "move");
                if (removed.why != fault::none) {
                    return removed;
                }
                return _change(*path, JsonPatch::edit::add, *moved, "move");
            }
            return JsonPatch::fail(fault::syntax, "an unknown operation: " + n);
        }

        auto JsonPatchDoc::value() noexcept -> json {
            return _close(*_root);
        }

        void JsonPatchDoc::_open(Node& n) noexcept {
            if (n.open) {
                return;
            }
            n.open = true;
            n.clean = true;   // value still holds what it holds
            if (n.value.is_object()) {
                n.object = true;
                auto ms = n.value.members();
                n.slots.reserve(ms.size());
                n.keys.reserve(ms.size());
                n.removed.assign(ms.size(), 0);
                n.index.reserve(ms.size());
                for (const auto& m : ms) {
                    n.keys.push_back(m.key);
                    n.slots.push_back(Slot{m.value, {}});
                    n.index.emplace(n.keys.back().as_string_view(), n.keys.size() - 1);
                }
            } else {
                auto es = n.value.elements();
                n.slots.reserve(es.size());
                for (const auto& e : es) {
                    n.slots.push_back(Slot{e, {}});
                }
            }
        }

        auto JsonPatchDoc::_slot(Node& n, const std::string& token) noexcept -> Slot* {
            if (n.object) {
                auto it = n.index.find(std::string_view(token));
                return it == n.index.end() ? nullptr : &n.slots[it->second];
            }
            auto i = pointer_index(token);
            return i && *i < n.slots.size() ? &n.slots[*i] : nullptr;
        }

        auto JsonPatchDoc::_child(Slot& s) noexcept -> Node& {
            if (!s.node) {
                s.node = make_tracked<Node>();
                s.node->value = s.value;
            }
            return *s.node;
        }

        auto JsonPatchDoc::_parent(const std::vector<std::string>& tokens, size_t n, const char* what, Result& r, std::vector<Node*>& path) noexcept -> Node* {
            Node* node = _root.get();
            for (size_t i = 0; i < n; ++i) {
                Slot* s = nullptr;
                if (_container(*node)) {
                    _open(*node);
                    path.push_back(node);
                    s = _slot(*node, tokens[i]);
                }
                if (!s) {
                    r = JsonPatch::fail(fault::missing, std::string(what) + ": no value at " + JsonPatch::prefix(tokens, i + 1));
                    return nullptr;
                }
                node = &_child(*s);
            }
            if (!_container(*node)) {
                r = JsonPatch::fail(fault::missing, std::string(what) + ": no container at " + JsonPatch::prefix(tokens, n));
                return nullptr;
            }
            _open(*node);
            path.push_back(node);
            return node;
        }

        auto JsonPatchDoc::_change(const std::vector<std::string>& tokens, JsonPatch::edit e, const json& value, const char* what) noexcept -> Result {
            using edit = JsonPatch::edit;
            if (tokens.empty()) {
                if (e == edit::remove) {
                    return JsonPatch::fail(fault::syntax, std::string(what) + ": the whole document cannot be removed");
                }
                _root = make_tracked<Node>();
                _root->value = value;
                return Result();
            }
            const size_t n = tokens.size();
            std::vector<Node*> path;   // the nodes are the root's: held by it
            Result r;
            Node* parent = _parent(tokens, n - 1, what, r, path);
            if (!parent) {
                return r;
            }
            const std::string& last = tokens.back();
            if (parent->object) {
                auto it = parent->index.find(std::string_view(last));
                const bool there = it != parent->index.end();
                if (e != edit::add && !there) {
                    return JsonPatch::fail(fault::missing, std::string(what) + ": no value at " + JsonPatch::prefix(tokens, n));
                }
                if (e == edit::remove) {
                    parent->removed[it->second] = 1;
                    parent->index.erase(it);
                } else if (there) {
                    parent->slots[it->second] = Slot{value, {}};
                } else {
                    parent->keys.push_back(string(last));
                    parent->slots.push_back(Slot{value, {}});
                    parent->removed.push_back(0);
                    parent->index.emplace(parent->keys.back().as_string_view(), parent->keys.size() - 1);
                }
            } else {
                const size_t size = parent->slots.size();
                size_t index;
                if (last == "-") {
                    if (e != edit::add) {
                        return JsonPatch::fail(fault::range, std::string(what) + ": \"-\" names no element at " + JsonPatch::prefix(tokens, n));
                    }
                    index = size;
                } else {
                    auto i = pointer_index(last);
                    if (!i) {
                        return JsonPatch::fail(fault::range, std::string(what) + ": not an index of an array at " + JsonPatch::prefix(tokens, n));
                    }
                    index = *i;
                }
                if (index > size || (e != edit::add && index == size)) {
                    return JsonPatch::fail(fault::range, std::string(what) + ": an index past the end of the array at " + JsonPatch::prefix(tokens, n));
                }
                if (e == edit::add) {
                    parent->slots.insert(parent->slots.begin() + ptrdiff_t(index), Slot{value, {}});
                } else if (e == edit::remove) {
                    parent->slots.erase(parent->slots.begin() + ptrdiff_t(index));
                } else {
                    parent->slots[index] = Slot{value, {}};
                }
            }
            for (Node* p : path) {
                p->clean = false;
            }
            return Result();
        }

        auto JsonPatchDoc::_test(const std::vector<std::string>& tokens, const json& value) noexcept -> optional<bool> {
            Node* node = _root.get();
            for (size_t i = 0; i < tokens.size(); ++i) {
                if (!node->open) {
                    const json* v = JsonPatch::at(node->value, tokens, tokens.size(), i);
                    return v ? optional<bool>(*v == value) : nullopt;
                }
                Slot* s = _slot(*node, tokens[i]);
                if (!s) {
                    return nullopt;
                }
                if (!s->node) {
                    const json* v = JsonPatch::at(s->value, tokens, tokens.size(), i + 1);
                    return v ? optional<bool>(*v == value) : nullopt;
                }
                node = s->node.get();
            }
            return _equal(*node, value);
        }

        bool JsonPatchDoc::_equal(Node& top, const json& value) noexcept {
            struct Pair {
                Node* node;
                const json* value;
            };
            std::vector<Pair> todo;   // the nodes are top's: held by it
            todo.push_back(Pair{&top, &value});
            while (!todo.empty()) {
                const Pair p = todo.back();
                todo.pop_back();
                Node& n = *p.node;
                const json& v = *p.value;
                if (!n.open || n.clean) {
                    if (!(n.value == v)) {
                        return false;
                    }
                    continue;
                }
                if (n.object) {
                    if (!v.is_object() || n.index.size() != v.size()) {
                        return false;
                    }
                    for (const auto& m : v.members()) {
                        auto it = n.index.find(m.key.as_string_view());
                        if (it == n.index.end()) {
                            return false;
                        }
                        Slot& s = n.slots[it->second];
                        if (s.node) {
                            todo.push_back(Pair{s.node.get(), &m.value});
                        } else if (!(s.value == m.value)) {
                            return false;
                        }
                    }
                } else {
                    if (!v.is_array() || n.slots.size() != v.size()) {
                        return false;
                    }
                    auto es = v.elements();
                    for (size_t i = 0; i < n.slots.size(); ++i) {
                        Slot& s = n.slots[i];
                        if (s.node) {
                            todo.push_back(Pair{s.node.get(), &es[i]});
                        } else if (!(s.value == es[i])) {
                            return false;
                        }
                    }
                }
            }
            return true;
        }

        auto JsonPatchDoc::_get(const std::vector<std::string>& tokens) noexcept -> optional<json> {
            Node* node = _root.get();
            for (size_t i = 0; i < tokens.size(); ++i) {
                if (!node->open) {
                    const json* v = JsonPatch::at(node->value, tokens, tokens.size(), i);
                    return v ? optional<json>(*v) : nullopt;
                }
                Slot* s = _slot(*node, tokens[i]);
                if (!s) {
                    return nullopt;
                }
                if (!s->node) {
                    const json* v = JsonPatch::at(s->value, tokens, tokens.size(), i + 1);
                    return v ? optional<json>(*v) : nullopt;
                }
                node = s->node.get();
            }
            return _close(*node);
        }

        auto JsonPatchDoc::_close(Node& top) noexcept -> json {
            if (!top.open || top.clean) {
                return top.value;
            }
            struct Frame {
                Node* node;
                size_t next;
            };
            std::vector<Frame> stack;   // the nodes are top's: held by it
            stack.push_back(Frame{&top, 0});
            while (!stack.empty()) {
                Node& n = *stack.back().node;
                size_t& next = stack.back().next;
                Node* dirty = nullptr;
                while (next < n.slots.size() && !dirty) {
                    const size_t i = next++;
                    Node* c = n.slots[i].node.get();
                    if (c && c->open && !c->clean && !(n.object && n.removed[i])) {
                        dirty = c;
                    }
                }
                if (dirty) {
                    stack.push_back(Frame{dirty, 0});
                    continue;
                }
                auto of = [](const Slot& s) -> const json& { return s.node ? s.node->value : s.value; };
                if (n.object) {
                    vector<json::member> ms;
                    ms.reserve(n.index.size());
                    for (size_t i = 0; i < n.slots.size(); ++i) {
                        if (!n.removed[i]) {
                            ms.push_back(json::member{n.keys[i], of(n.slots[i])});
                        }
                    }
                    n.value = JsonAccess::object_of(ms.data(), ms.size());
                } else {
                    vector<json> es;
                    es.reserve(n.slots.size());
                    for (const Slot& s : n.slots) {
                        es.push_back(of(s));
                    }
                    n.value = JsonAccess::array_of(es.data(), es.size());
                }
                n.clean = true;
                stack.pop_back();
            }
            return top.value;
        }
    }

    json json::erase_path(string_view pointer) const noexcept {
        auto tokens = detail::pointer_tokens(pointer);
        if (!tokens || tokens->empty()) {
            return *this;
        }
        auto r = detail::JsonPatch::change(*this, *tokens, detail::JsonPatch::edit::remove, json(), "remove");
        return r.why == detail::JsonPatch::fault::none ? r.value : *this;
    }

    string json::path_of(std::initializer_list<string> tokens) noexcept {
        std::vector<std::string> ts;
        for (const auto& t : tokens) {
            ts.emplace_back(t.as_string_view());
        }
        if (ts.empty()) {
            return string();
        }
        return string(detail::JsonPatch::prefix(ts, ts.size()));
    }

    expected<json, json::error> json::patch(const json& operations) const noexcept {
        if (!operations.is_array()) {
            error e(errc::syntax, 0, string("a JSON Patch that is not an array"));
            detail::ErrorAccess::without_place(e);
            return unexpected<error>(std::move(e));
        }
        detail::JsonPatchDoc doc(*this);
        auto ops = operations.elements();
        for (size_t i = 0; i < ops.size(); ++i) {
            auto r = doc.apply(ops[i]);
            if (r.why != detail::JsonPatch::fault::none) {
                errc code = r.why == detail::JsonPatch::fault::syntax ? errc::syntax
                          : r.why == detail::JsonPatch::fault::missing ? errc::missing_field
                          : r.why == detail::JsonPatch::fault::range ? errc::out_of_range
                                                                     : errc::type_mismatch;
                error e(code, 0, string(r.text));
                detail::ErrorAccess::without_place(e);
                e.set_path(string("/" + std::to_string(i)));
                return unexpected<error>(std::move(e));
            }
        }
        return doc.value();
    }

    json json::merge_patch(const json& patch) const noexcept {
        // RFC 7396 §2 without recursion: a frame for each object of the
        // patch, the members merged so far and their places by key (a
        // patch of n members into an object of m costs n + m, not n·m), a
        // member a null takes out marked, and left out once, when the
        // frame closes
        struct Frame {
            json patch;
            size_t next;
            vector<member> out;
            std::vector<uint8_t> removed;   // out[i] taken out
            detail::KeyIndex index;         // out's keys (views of the keys out holds): their places
            size_t place;                   // its member's place among the parent's
        };
        if (!patch.is_object()) {
            return patch;
        }
        vector<Frame> stack;
        auto open = [&](const json& target, const json& p, size_t place) {
            stack.push_back(Frame{p, 0, {}, {}, {}, place});
            Frame& f = stack.back();
            if (target.is_object()) {
                for (const auto& m : target.members()) {
                    f.out.push_back(m);
                }
                for (size_t i = 0; i < f.out.size(); ++i) {
                    f.index.insert(f.out[i].key.as_string_view(), i);
                }
            }
            f.removed.assign(f.out.size(), 0);
        };
        open(*this, patch, 0);
        json result;
        while (!stack.empty()) {
            Frame& f = stack.back();
            auto pm = f.patch.members();
            if (f.next == pm.size()) {
                size_t kept = 0;
                for (size_t i = 0; i < f.out.size(); ++i) {
                    if (!f.removed[i]) {
                        if (kept != i) {
                            f.out[kept] = f.out[i];
                        }
                        ++kept;
                    }
                }
                json made = kept == 0 ? object({}) : detail::JsonAccess::object_of(f.out.data(), kept);
                const size_t place = f.place;
                stack.pop_back();
                if (stack.empty()) {
                    result = made;
                } else {
                    stack.back().out[place].value = made;
                }
                continue;
            }
            // the keys of an object differ, so no member of the patch meets
            // one an earlier member took out
            const member& m = pm[f.next++];
            const size_t* found = f.index.find(m.key.as_string_view());
            if (m.value.is_null()) {
                if (found) {
                    f.removed[*found] = 1;
                }
                continue;
            }
            size_t at;
            if (found) {
                at = *found;
            } else {
                f.out.push_back(member{m.key, json()});
                f.removed.push_back(0);
                at = f.out.size() - 1;
                f.index.insert(f.out[at].key.as_string_view(), at);
            }
            if (!m.value.is_object()) {
                f.out[at].value = m.value;
                continue;
            }
            // an object merges into the member's value (an object; anything
            // else, or none, as {}), which comes back to this place
            const json target = f.out[at].value;
            open(target, m.value, at);
        }
        return result;
    }

    json json::diff(const json& from, const json& to) noexcept {
        builder ops;
        bool any = false;
        auto op = [&](const char* name, const std::string& path, const json* value) {
            builder o;
            o.set("op", json(name));
            o.set("path", json(string(path)));
            if (value) {
                o.set("value", *value);
            }
            ops.push_back(o.build());
            any = true;
        };
        auto escape = [](const string& key) {
            std::string s = "/";
            for (char c : key.as_string_view()) {
                if (c == '~') {
                    s += "~0";
                } else if (c == '/') {
                    s += "~1";
                } else {
                    s += c;
                }
            }
            return s;
        };
        // the places of the pairs: each its parent's and the segment below
        // it, a path written out only for an operation (a pair's path kept
        // whole cost its depth for each element of a deep array: n·depth)
        struct Place {
            size_t parent;
            std::string segment;
        };
        std::vector<Place> places;
        places.push_back(Place{size_t(-1), std::string()});
        auto path_of = [&](size_t at) {
            std::vector<size_t> chain;
            for (size_t i = at; i != size_t(-1); i = places[i].parent) {
                chain.push_back(i);
            }
            std::string path;
            for (size_t k = chain.size(); k-- > 0;) {
                path += places[chain[k]].segment;
            }
            return path;
        };
        // pairs to compare, with their place
        struct Pair {
            json a;
            json b;
            size_t place;
        };
        vector<Pair> todo;
        todo.push_back(Pair{from, to, 0});
        // a pair that needs no look inside: one value shared (one buffer), or
        // two equal values that are no containers (containers are not
        // compared whole, at every level: a change at the bottom of a deep
        // pair cost depth times its size; their children are, each once)
        auto settled = [](const json& a, const json& b) noexcept {
            if (a._tag == b._tag && a._bits == b._bits && a._ptr == b._ptr) {
                return true;
            }
            const bool both = (a.is_object() && b.is_object()) || (a.is_array() && b.is_array());
            return !both && a == b && a.type() == b.type();
        };
        while (!todo.empty()) {
            Pair p = todo.back();
            todo.pop_back();
            // the places of the pairs done are no one's parents any more: a
            // pair's place is the last of the pending ones' and their
            // parents', so places holds the pending pairs and the depth
            places.resize(p.place + 1);
            if (settled(p.a, p.b)) {
                continue;
            }
            // the pair's path, written when an operation needs it, once
            std::string here;
            bool written = false;
            auto at = [&]() -> const std::string& {
                if (!written) {
                    here = path_of(p.place);
                    written = true;
                }
                return here;
            };
            if (p.a.is_object() && p.b.is_object()) {
                for (const auto& m : p.a.members()) {
                    if (!p.b.contains(m.key)) {
                        op("remove", at() + escape(m.key), nullptr);
                    }
                }
                for (const auto& m : p.b.members()) {
                    if (!p.a.contains(m.key)) {
                        op("add", at() + escape(m.key), &m.value);
                    }
                }
                // the members of both, last first so the operations come in order
                auto bm = p.b.members();
                for (size_t i = bm.size(); i-- > 0;) {
                    if (p.a.contains(bm[i].key)) {
                        const json& was = p.a[bm[i].key];
                        if (!settled(was, bm[i].value)) {
                            places.push_back(Place{p.place, escape(bm[i].key)});
                            todo.push_back(Pair{was, bm[i].value, places.size() - 1});
                        }
                    }
                }
                continue;
            }
            if (p.a.is_array() && p.b.is_array()) {
                size_t na = p.a.size(), nb = p.b.size();
                size_t common = na < nb ? na : nb;
                // the tail first: removed from the end, or added after the end
                for (size_t i = na; i-- > nb;) {
                    op("remove", at() + "/" + std::to_string(i), nullptr);
                }
                for (size_t i = na; i < nb; ++i) {
                    op("add", at() + "/-", &p.b.elements()[i]);
                }
                for (size_t i = common; i-- > 0;) {
                    if (!settled(p.a.elements()[i], p.b.elements()[i])) {
                        places.push_back(Place{p.place, "/" + std::to_string(i)});
                        todo.push_back(Pair{p.a.elements()[i], p.b.elements()[i], places.size() - 1});
                    }
                }
                continue;
            }
            op("replace", at(), &p.b);
        }
        return any ? ops.build() : array({});
    }

    namespace detail {
        void KeySeen::report(BlockReport& r) const noexcept {
            _entries.report(r);
            _bytes.report(r);
            _levels.report(r);
            _tables.report(r);
        }

        bool KeySeen::insert(std::string_view key) noexcept {
            auto& l = _levels.back();
            size_t count = _entries.size() - l.first;
            size_t h = 0;
            if (count < SmallObject) {
                for (size_t i = l.first; i < _entries.size(); ++i) {
                    if (_entries[i].size == key.size() && _key(i) == key) {
                        return false;
                    }
                }
            } else {
                h = string::hash_of(key);
                size_t mask = l.table_size - 1;
                const uint32_t* table = _tables.data() + l.table_at;
                for (size_t s = h & mask; uint32_t e = table[s]; s = (s + 1) & mask) {
                    size_t i = l.first + e - 1;
                    if (_entries[i].hash == h && _key(i) == key) {
                        return false;
                    }
                }
            }
            _entries.push_back(Entry{_bytes.size(), key.size(), h});
            _bytes.append(key.data(), key.size());
            if (count + 1 == SmallObject) {
                for (size_t i = l.first; i < _entries.size(); ++i) {
                    _entries[i].hash = string::hash_of(_key(i));
                }
                _rebuild(l, 64);
            } else if (count + 1 > SmallObject) {
                if ((count + 1) * 2 > l.table_size) {
                    _rebuild(l, l.table_size * 2);
                } else {
                    _place(l, _entries.size() - 1);
                }
            }
            return true;
        }

        void KeySeen::_place(const Level& l, size_t i) noexcept {
            uint32_t* table = _tables.data() + l.table_at;
            size_t mask = l.table_size - 1;
            size_t s = _entries[i].hash & mask;
            while (table[s]) {
                s = (s + 1) & mask;
            }
            table[s] = uint32_t(i - l.first + 1);
        }

        // The table of the object open last (the last in _tables) made
        // again at `size` slots, zeroed, its entries placed
        void KeySeen::_rebuild(Level& l, size_t size) noexcept {
            _tables.truncate(l.table_at);
            _tables.resize(l.table_at + size, 0);
            l.table_size = size;
            for (size_t i = l.first; i < _entries.size(); ++i) {
                _place(l, i);
            }
        }

        JsonRelaxedSource::JsonRelaxedSource(const string& t, const json::options& o) noexcept
        : text(t), _mode(relaxed_mode(o)), _max(o.max_token_size), _whole(true) {
            _translate();
        }

        auto JsonRelaxedSource::read(span<byte> out) -> expected<size_t, io::error> {
            if (!_whole) {
                io::limit_reader whole(_in, _bound());
                auto all = whole.read_all_text();
                if (!all) {
                    return unexpected<io::error>(all.error());
                }
                _received(std::move(*all));
            }
            if (failed) {
                return unexpected<io::error>(to_io_error(*failed, "json"));
            }
            return _serve(out);
        }

        auto JsonRelaxedSource::async_read(slice<byte> out) -> async::task<expected<size_t, io::error>> {
            if (!_whole) {
                io::limit_reader whole(_in, _bound());
                auto all = co_await whole.async_read_all_text();
                if (!all) {
                    co_return unexpected<io::error>(all.error());
                }
                _received(std::move(*all));
            }
            if (failed) {
                co_return unexpected<io::error>(to_io_error(*failed, "json"));
            }
            co_return _serve(out);
        }

        uint64_t JsonRelaxedSource::_bound() const noexcept {
            return uint64_t(_max) < UINT64_MAX ? uint64_t(_max) + 1 : UINT64_MAX;
        }

        void JsonRelaxedSource::_received(string all) {
            _whole = true;
            if (all.size() > _max) {
                failed = error(errc::out_of_range, _max, string("a JSONC or JSON5 text longer than options.max_token_size (" + std::to_string(_max) + " bytes)"));
                return;
            }
            text = std::move(all);
            _translate();
        }

        void JsonRelaxedSource::_translate() noexcept {
            error e;
            std::string translated;   // the translator's working text, copied once into the managed one
            if (!json_relax(text.as_string_view(), _mode, translated, map, e)) {
                failed = std::move(e.locate(text));
                return;
            }
            strict = string(translated);
        }

        size_t JsonRelaxedSource::_serve(span<byte> out) noexcept {
            const size_t k = std::min(out.size(), strict.size() - _at);
            sgcl::detail::copy_bytes(out.data(), strict.data() + _at, k);
            _at += k;
            return k;
        }
    }

    async::task<expected<json, json::error>> json::async_parse(io::reader in, options o) noexcept {
        detail::JsonReaderState r(in, o);   // in this frame: no handle made
        r.make_counted();   // a task's frame: the collector destroys it (DESIGN 1418)
        auto v = co_await r.co_read({});
        bool more = v ? co_await r.co_more({}) : false;
        if (v && !more && !r.last_error()) {
            co_return std::move(*v);
        }
        co_return unexpected<error>(r._whole_error(bool(v)));
    }

    namespace detail {
        void ErrorPath::key(std::string_view k) noexcept {
            std::string e;
            for (char c : k) {
                if (c == '~') {
                    e += "~0";
                } else if (c == '/') {
                    e += "~1";
                } else {
                    e += c;
                }
            }
            _segments.push_back(std::move(e));
        }

        auto ErrorPath::text() const noexcept -> string {
            std::string t;
            for (auto it = _segments.rbegin(); it != _segments.rend(); ++it) {
                t += '/';
                t += *it;
            }
            return string(t);
        }

        const char* found_kind(const char* p, const char* end) noexcept {
            if (p == end) {
                return "the end of the input";
            }
            switch (*p) {
                case '{': return "an object";
                case '[': return "an array";
                case '"': return "a string";
                case 't':
                case 'f': return "a boolean";
                case 'n': return "null";
                default: return "a number";
            }
        }

        bool skip_value(JsonCursor& c, uint32_t max_depth, TagNotes* notes) noexcept {
            std::vector<bool> stack;   // the objects (true) and arrays open
            std::vector<const char*> opened;   // the '{' of the objects open, for the notes
            KeySeen keys;
            bool unique = !c.options.allow_duplicate_keys;
            for (;;) {
                c.space();
                if (c.at_end()) {
                    return c.fail_end("a value");
                }
                char ch = *c.p;
                if (ch == '{' || ch == '[') {
                    if (stack.size() >= max_depth) {
                        return c.fail(errc::depth_limit, c.p, "nesting deeper than " + std::to_string(max_depth));
                    }
                    bool object = ch == '{';
                    const char* bracket = c.p;
                    ++c.p;
                    c.space();
                    if (!c.at_end() && *c.p == (object ? '}' : ']')) {
                        ++c.p;
                    } else {
                        stack.push_back(object);
                        if (object) {
                            if (unique) {
                                keys.open();
                            }
                            if (notes) {
                                opened.push_back(bracket);
                            }
                            goto key;
                        }
                        continue;
                    }
                } else if (ch == '"') {
                    std::string_view s;
                    if (!c.string_token(s)) {
                        return false;
                    }
                } else if (ch == 't' || ch == 'f' || ch == 'n') {
                    if (!c.word(ch == 't' ? "true" : ch == 'f' ? "false" : "null")) {
                        return false;
                    }
                } else if (ch == '-' || is_digit(ch)) {
                    std::string_view lit;
                    bool plain;
                    if (!c.number_token(lit, plain)) {
                        return false;
                    }
                } else {
                    return c.fail(errc::syntax, c.p, "invalid character " + char_name(c.p, c.end) + " where a value was expected");
                }
                // after a value
                for (;;) {
                    if (stack.empty()) {
                        return true;
                    }
                    bool object = stack.back();
                    c.space();
                    if (c.at_end()) {
                        return c.fail_end(object ? "',' or '}'" : "',' or ']'");
                    }
                    if (*c.p == ',') {
                        ++c.p;
                        if (object) {
                            goto key;
                        }
                        break;
                    }
                    if (*c.p != (object ? '}' : ']')) {
                        return c.fail(errc::syntax, c.p, "invalid character " + char_name(c.p, c.end) + (object ? " after an object member, expected ',' or '}'" : " after an array element, expected ',' or ']'"));
                    }
                    ++c.p;
                    if (object && unique) {
                        keys.close();
                    }
                    if (object && notes) {
                        opened.pop_back();
                    }
                    stack.pop_back();
                }
                continue;
            key:
                c.space();
                if (c.at_end()) {
                    return c.fail_end("a key");
                }
                if (*c.p != '"') {
                    return c.fail(errc::syntax, c.p, "invalid character " + char_name(c.p, c.end) + " where a key was expected");
                }
                {
                    const char* at = c.p;
                    std::string_view k;
                    if (!c.string_token(k)) {
                        return false;
                    }
                    if (unique && !keys.insert(k)) {
                        return c.fail(errc::duplicate_key, at, "duplicate key \"" + std::string(k) + "\"");
                    }
                    if (notes && k == notes->tag) {
                        // the last one, which wins when a key may be given
                        // twice (else a second one failed above)
                        notes->at.insert_or_assign(opened.back(), at);
                    }
                }
                c.space();
                if (c.at_end()) {
                    return c.fail_end("':'");
                }
                if (*c.p != ':') {
                    return c.fail(errc::syntax, c.p, "invalid character " + char_name(c.p, c.end) + " after an object key, expected ':'");
                }
                ++c.p;
            }
        }

        namespace {
            // What a level by calls below CallLevels says where the thread's
            // stack runs short (the frames take every other level)
            constexpr const char* ReaderNetWords =
                "nesting too deep for the thread's stack (read by calls: the elements of a vector, a deque or a list of values or of a list of pointers, or a setter's value with none of its own to make)";
            constexpr const char* WriterNetWords = "nesting too deep for the thread's stack (in a set, a map or a getter's value, written by calls)";
            constexpr const char* CountChangedWords = "the program's code changed the count of a container being read (a setter)";

            // Elements whose writing runs none of the program's code (a
            // number, a bool, a string): a container of them is written by
            // its own iteration, which nothing can change meanwhile
            SGCL_INLINE_HOT bool plain_elements(const ValueOps* e) noexcept {
                switch (e->kind) {
                    case ValueKind::boolean:
                    case ValueKind::signed_integer:
                    case ValueKind::unsigned_integer:
                    case ValueKind::floating:
                    case ValueKind::string:
                        return true;
                    default:
                        return false;
                }
            }

            // A sequence in place the frames read element by element, by
            // its index: a vector's or a deque's of pointers (each element's
            // object made where the element lies and held while it is read;
            // a program's own container's clear and adds are followed by the
            // frames' more(), which finds its place again: DESIGN 1568).
            // Every other one in place is read by the calls' code inside its
            // own read_elements
            SGCL_INLINE_HOT bool by_index(const ValueOps* seq) noexcept {
                return seq->element_of && seq->inner()->kind == ValueKind::pointer;
            }
        }

        bool JsonTypedReader::value(void* p, const ValueOps* ops, const FieldOptions& opt, uint32_t depth) {
            if (depth >= _calls) [[unlikely]] {
                if (!_within) {
                    return _by_frames(p, ops, opt, depth);
                }
                if (sgcl::detail::stack_low()) {
                    return _c.fail(errc::depth_limit, _c.p, ReaderNetWords);
                }
            }
            _c.space();
            if (_c.at_end()) {
                return _c.fail_end("a value");
            }
            // through optionals and pointers without a frame each, the way
            // passing each (an optional's value by its link, an object a
            // pointer leads to an anchor: DESIGN 1528)
            while (ops->kind == ValueKind::optional || ops->kind == ValueKind::pointer) {
                if (*_c.p == 'n') {
                    return _null(p, ops);
                }
                void* object = ops->emplace(p);
                if (ops->kind == ValueKind::optional) {
                    _way.pass(KeptWay::Optional, p, object, ops, 0);
                } else {
                    _way.anchor(object);
                }
                p = object;
                ops = ops->inner();
            }
            if (*_c.p == 'n' && ops->kind != ValueKind::json && ops->kind != ValueKind::custom_json) {
                return _null(p, ops);
            }
            if (!views.empty()) [[unlikely]] {
                if (const MapperTable* t = views.find(ops)) {
                    // rules-lint: ok calls for the first CallLevels (32) levels, _by_frames below them: 7.2 KB of a 128 KB stack at 512 levels (EncodingRecursionRows.JsonTypedWalksAtTheirLimitOnASmallStack); a sequence read inside its own read_elements and what lies below it by calls behind sgcl::detail::stack_low() (KeptPlaces.ReadersThroughVectorsOnASmallStack)
                    return _viewed(p, ops, t, opt, depth);
                }
            }
            switch (ops->kind) {
                case ValueKind::sequence:
                case ValueKind::set:
                    return _sequence(p, ops, opt, depth);
                case ValueKind::fixed:
                case ValueKind::tuple:
                    // rules-lint: ok calls for the first CallLevels (32) levels, _by_frames below them: 7.2 KB of a 128 KB stack at 512 levels (EncodingRecursionRows.JsonTypedWalksAtTheirLimitOnASmallStack); a sequence read inside its own read_elements and what lies below it by calls behind sgcl::detail::stack_low() (KeptPlaces.ReadersThroughVectorsOnASmallStack)
                    return _fixed(p, ops, opt, depth);
                case ValueKind::map:
                    return _map(p, ops, opt, depth);
                case ValueKind::record:
                    // rules-lint: ok calls for the first CallLevels (32) levels, _by_frames below them: 7.2 KB of a 128 KB stack at 512 levels (EncodingRecursionRows.JsonTypedWalksAtTheirLimitOnASmallStack); a sequence read inside its own read_elements and what lies below it by calls behind sgcl::detail::stack_low() (KeptPlaces.ReadersThroughVectorsOnASmallStack)
                    return _record(p, ops, depth, {});
                case ValueKind::variant:
                    return _variant(p, ops, opt, depth);
                default:
                    return _leaf(p, ops, opt, depth);
            }
        }

        bool JsonTypedReader::_record(void* p, const ValueOps* ops, uint32_t depth, std::string_view ignore, const MapperTable* given) {
            if (*_c.p != '{') {
                return _mismatch(ops);
            }
            // the record's place, found again before a member where the
            // program's code ran since (its describe, a setter, a from_text
            // below): what it lay in emptied, a std::logic_error
            const KeptWay::Place here = _way.place(p);
            uint32_t seen = _ran;
            RecordFrame& r = _frame(depth);
            if (!_record_begin(p, ops, depth, r, given)) {
                return false;
            }
            while (!r.done) {
                int got = _member_key(r, ignore);
                if (got < 0) {
                    return false;
                }
                if (got == 1) {
                    _c.space();
                    if (_ran != seen) [[unlikely]] {
                        p = _found_again(here);
                        seen = _ran;
                    } else {
                        _way.back_to(here.links);
                    }
                    const MapperEntry& e = r.info();
                    if (!(e.flags & (SetsThrough | Viewed)) && !e.constraint) [[likely]] {
                        // rules-lint: ok calls for the first CallLevels (32) levels, _by_frames below them: 7.2 KB of a 128 KB stack at 512 levels (EncodingRecursionRows.JsonTypedWalksAtTheirLimitOnASmallStack); a sequence read inside its own read_elements and what lies below it by calls behind sgcl::detail::stack_low() (KeptPlaces.ReadersThroughVectorsOnASmallStack)
                        if (!value(e.at(p), e.ops, r.options, depth + 1)) {
                            path.key(e.name);
                            return false;
                        }
                    } else if (!_member_value(p, r, e, depth)) {
                        path.key(e.name);
                        return false;
                    }
                } else if (!skip_value(_c, _max > depth ? _max - depth : 0)) {
                    return false;
                }
                if (!_member_end(r)) {
                    return false;
                }
            }
            return _record_end(r);
        }

        auto JsonTypedReader::_frame(uint32_t depth) noexcept -> RecordFrame& {
            while (_frames.size() <= depth) {
                _frames.push_back(std::make_unique<RecordFrame>());
            }
            return *_frames[depth];
        }

        SGCL_NOINLINE bool JsonTypedReader::_record_begin(void* p, const ValueOps* ops, uint32_t depth, RecordFrame& r, const MapperTable* given) {
            if (!_open(depth)) {
                return false;
            }
            if (given) {
                r.table = given;
            } else {
                if (ops->per_object) {
                    ++_ran;   // its describe, the program's code, run on the object
                }
                r.table = record_table(p, ops, views, _lists, depth);
            }
            if (!r.table) {
                return _c.fail(errc::unsupported_value, _c.p, no_view_message(ops));
            }
            r.seen.assign(r.table->count, false);
            r.next = 0;
            r.unique = !_c.options.allow_duplicate_keys;
            if (r.unique) {
                _keys.open();
            }
            ++_c.p;
            _c.space();
            r.done = !_c.at_end() && *_c.p == '}';
            if (r.done) {
                ++_c.p;
            }
            return true;
        }

        SGCL_NOINLINE bool JsonTypedReader::_record_end(RecordFrame& r) noexcept {
            if (r.unique) {
                _keys.close();
            }
            const MapperTable& list = *r.table;
            for (size_t f = 0; f < list.size(); ++f) {
                if (!r.seen[f] && (list[f].flags & Required) && !(list[f].flags & NoSet)) {
                    _c.fail(errc::missing_field, _c.p - 1, "missing field");
                    path.key(list[f].name);
                    return false;
                }
            }
            return true;
        }

        SGCL_NOINLINE int JsonTypedReader::_member_key(RecordFrame& r, std::string_view ignore) noexcept {
            _c.space();
            if (_c.at_end()) {
                _c.fail_end("a key");
                return -1;
            }
            if (*_c.p != '"') {
                _c.fail(errc::syntax, _c.p, "invalid character " + char_name(_c.p, _c.end) + " where a key was expected");
                return -1;
            }
            const char* at = _c.p;
            std::string_view k;
            if (!_c.string_token(k)) {
                return -1;
            }
            if (r.unique && !_keys.insert(k)) {
                _c.fail(errc::duplicate_key, at, "duplicate key \"" + std::string(k) + "\"");
                return -1;
            }
            const MapperTable& list = *r.table;
            const uint32_t f = list.find_from(r.next, k);
            const bool known = f < list.count && !(list.entries[f].flags & NoSet);
            const bool tag = ignore.data() != nullptr && k == ignore;
            if (!known && !tag && _c.options.reject_unknown_fields) {
                _c.fail(errc::unknown_field, at, "unknown field \"" + std::string(k) + "\"");
                path.key(k);
                return -1;
            }
            if (!_colon()) {
                return -1;
            }
            if (known) {
                r.field = f;
                r.next = f + 1;
                r.seen[f] = true;
                r.options = FieldOptions{&list, &list.entries[f]};
            }
            return known ? 1 : 0;
        }

        SGCL_NOINLINE bool JsonTypedReader::_member_end(RecordFrame& r) noexcept {
            _c.space();
            if (_c.at_end()) {
                return _c.fail_end("',' or '}'");
            }
            if (*_c.p == ',') {
                ++_c.p;
                return true;
            }
            if (*_c.p != '}') {
                return _c.fail(errc::syntax, _c.p, "invalid character " + char_name(_c.p, _c.end) + " after an object member, expected ',' or '}'");
            }
            ++_c.p;
            r.done = true;
            return true;
        }

        SGCL_NOINLINE bool JsonTypedReader::_null(void* p, const ValueOps* ops) {
            if (!_c.word("null")) {
                return false;
            }
            if (ops->kind == ValueKind::optional || ops->kind == ValueKind::pointer) {
                ops->reset(p);
            } else if (ops->clear) {
                ops->clear(p);
            } else {
                // a type without a default value (no default constructor): null is none of its values
                return _c.fail(errc::type_mismatch, _c.p - 4, std::string("expected ") + ops->name + ", found null");
            }
            return true;
        }

        SGCL_NOINLINE bool JsonTypedReader::_member_value(void* p, RecordFrame& r, const MapperEntry& e, uint32_t depth) {
            const char* at = _c.p;
            const MapperTable& t = *r.table;
            const FieldOptions opt = r.options;
            ViewScope scope(views, t, e);
            std::string refused;
            // the object a setter is given (and the member a constraint
            // reads) still where it was once the value is read
            const KeptWay::Place here = _way.place(p);
            const uint32_t seen = _ran;
            auto fill = [&](void* v, const ValueOps* o) -> bool {
                if (!value(v, o, opt, depth + 1)) {
                    return false;
                }
                if (_ran != seen) [[unlikely]] {
                    _stays(here, p);
                }
                if (e.constraint) [[unlikely]] {
                    // min, max, length, pattern, one_of: once the field is
                    // read. A text type's to_text or a program container's
                    // count it calls is the program's code: the object a
                    // setter is given asked again (DESIGN 1543)
                    std::string why;
                    bool ran = false;
                    const bool holds = constraint_holds(t, *FieldAccess::constraint(t, e), v, o, why, ran);
                    if (ran) [[unlikely]] {
                        ++_ran;
                        _stays(here, p);
                    }
                    if (!holds) {
                        _c.fail(errc::invalid_value, at, why);
                        return false;
                    }
                }
                return true;
            };
            const int s = fill_entry(t, e, p, fill, refused);
            if (e.flags & SetsThrough) {
                ++_ran;   // the setter, the program's code
            }
            if (s == SetRefused) {
                return _c.fail(errc::invalid_value, at, refused.empty() ? std::string("the value was refused") : refused);
            }
            return s == SetDone;
        }

        SGCL_NOINLINE bool JsonTypedReader::_viewed(void* p, const ValueOps* ops, const MapperTable* t, const FieldOptions& opt, uint32_t depth) {
            const bool object = *_c.p == '{';
            if (value_form_takes_json(*t) || (t->value_form && t->value_form->set && (!object || !t->count))) {
                return _value_form(p, ops, t, opt, depth);
            }
            if (ops->kind == ValueKind::record) {
                return _record(p, ops, depth, {});
            }
            if (object && t->count) {
                if (entries_kind(ops)) {
                    // a pair, a tuple, a container: an object read as a
                    // record of the view's entries, the type plain below,
                    // as the writer writes it (DESIGN 1528)
                    ViewScope plain(views, ops);
                    return _record(p, ops, depth, {}, t);
                }
                return _representation(p, ops, t, depth);
            }
            ViewScope plain(views, ops);
            // rules-lint: ok calls for the first CallLevels (32) levels, _by_frames below them: 7.2 KB of a 128 KB stack at 512 levels (EncodingRecursionRows.JsonTypedWalksAtTheirLimitOnASmallStack); a sequence read inside its own read_elements and what lies below it by calls behind sgcl::detail::stack_low() (KeptPlaces.ReadersThroughVectorsOnASmallStack)
            return value(p, ops, opt, depth);
        }

        SGCL_NOINLINE bool JsonTypedReader::_value_form(void* p, const ValueOps* ops, const MapperTable* t, const FieldOptions& opt, uint32_t depth) {
            const char* at = _c.p;
            ViewScope plain(views, ops);
            std::string refused;
            const KeptWay::Place here = _way.place(p);
            const uint32_t seen = _ran;
            auto fill = [&](void* v, const ValueOps* o) -> bool {
                if (!value(v, o, opt, depth)) {
                    return false;
                }
                if (_ran != seen) [[unlikely]] {
                    _stays(here, p);   // the object its setter is given
                }
                return true;
            };
            const int s = fill_value_form(*t->value_form, p, fill, refused);
            ++_ran;   // the value form's setter, the program's code
            if (s == SetRefused) {
                return _c.fail(errc::invalid_value, at, refused.empty() ? std::string("the value was refused") : refused);
            }
            return s == SetDone;
        }

        SGCL_NOINLINE bool JsonTypedReader::_representation(void* p, const ValueOps* ops, const MapperTable* t, uint32_t depth) {
            if (!_open(depth)) {
                return false;
            }
            const char* start = _c.p;
            ++_c.p;
            _c.space();
            if (_c.at_end()) {
                return _c.fail_end("a key");
            }
            if (*_c.p != '"') {
                return _c.fail(errc::type_mismatch, start, "one representation expected, got none");
            }
            std::string_view k;
            if (!_c.string_token(k)) {
                return false;
            }
            const std::string key(k);
            if (!_colon()) {
                return false;
            }
            const uint32_t f = t->find(key);
            if (f == t->count || (t->entries[f].flags & NoSet)) {
                return _c.fail(errc::unknown_field, start, "\"" + key.substr(0, 40) + "\" is none of the representations");
            }
            const MapperEntry& e = t->entries[f];
            const FieldOptions opt{t, &e};
            const char* at = _c.p;
            std::string refused;
            {
                ViewScope plain(views, ops);
                const KeptWay::Place here = _way.place(p);
                const uint32_t seen = _ran;
                auto fill = [&](void* v, const ValueOps* o) -> bool {
                    if (!value(v, o, opt, depth + 1)) {
                        return false;
                    }
                    if (_ran != seen) [[unlikely]] {
                        _stays(here, p);   // the object its setter is given
                    }
                    return true;
                };
                const int s = fill_entry(*t, e, p, fill, refused);
                if (e.flags & SetsThrough) {
                    ++_ran;
                }
                if (s == SetRefused) {
                    _c.fail(errc::invalid_value, at, refused.empty() ? std::string("the value was refused") : refused);
                    path.key(key);
                    return false;
                }
                if (s != SetDone) {
                    path.key(key);
                    return false;
                }
            }
            _c.space();
            if (_c.at_end()) {
                return _c.fail_end("'}'");
            }
            if (*_c.p == ',') {
                ++_c.p;
                _c.space();
                std::string_view other;
                if (_c.at_end() || *_c.p != '"' || !_c.string_token(other)) {
                    return _c.failure ? false : _c.fail(errc::syntax, _c.p, "a key expected");
                }
                return _c.fail(errc::type_mismatch, start, "one representation expected, got " + key + ", " + std::string(other.substr(0, 40)));
            }
            if (*_c.p != '}') {
                return _c.fail(errc::syntax, _c.p, "invalid character " + char_name(_c.p, _c.end) + " after an object member, expected ',' or '}'");
            }
            ++_c.p;
            return true;
        }

        SGCL_NOINLINE bool JsonTypedReader::_leaf(void* p, const ValueOps* ops, const FieldOptions& opt, uint32_t depth) {
            char ch = *_c.p;
            if (ch == 'n' && ops->kind != ValueKind::json && ops->kind != ValueKind::custom_json) {
                return _null(p, ops);
            }
            switch (ops->kind) {
                case ValueKind::boolean:
                    return _boolean(p, ops, opt);
                case ValueKind::signed_integer:
                case ValueKind::unsigned_integer:
                case ValueKind::floating:
                    return _number(p, ops, opt);
                case ValueKind::enumeration:
                    if (opt.name_count()) {
                        return _named(p, ops, opt);
                    }
                    return _number(p, ops, opt);
                case ValueKind::string:
                case ValueKind::text: {
                    if (ch != '"') {
                        return _mismatch(ops);
                    }
                    const char* at = _c.p;
                    std::string_view s;
                    if (!_c.string_token(s)) {
                        return false;
                    }
                    if (ops->kind == ValueKind::text) {
                        ++_ran;   // its from_text, the program's code
                    }
                    if (!ops->set_text(p, s)) {
                        return _c.fail(errc::type_mismatch, at, "\"" + std::string(s.substr(0, 40)) + "\" is not a valid value of the field");
                    }
                    return true;
                }
                case ValueKind::json:
                case ValueKind::custom_json: {
                    const char* at = _c.p;
                    JsonParser parser(_c.options);
                    json j;
                    if (!parser._value(_c, _max > depth ? _max - depth : 0, j)) {
                        return false;
                    }
                    if (ops->kind == ValueKind::custom_json) {
                        ++_ran;   // its from_json, the program's code
                    }
                    if (!ops->from_json(p, j)) {
                        return _c.fail(errc::type_mismatch, at, "the value is not one the field's from_json takes");
                    }
                    return true;
                }
                default:
                    return _mismatch(ops);
            }
        }

        bool JsonTypedReader::_boolean(void* p, const ValueOps* ops, const FieldOptions& opt) {
            char ch = *_c.p;
            if (opt.as_string()) {
                if (ch != '"') {
                    return _mismatch(ops);
                }
                const char* at = _c.p;
                std::string_view s;
                if (!_c.string_token(s)) {
                    return false;
                }
                if (s != "true" && s != "false") {
                    return _c.fail(errc::type_mismatch, at, "expected \"true\" or \"false\"");
                }
                ops->set_bool(p, s == "true");
                return true;
            }
            if (ch != 't' && ch != 'f') {
                return _mismatch(ops);
            }
            if (!_c.word(ch == 't' ? "true" : "false")) {
                return false;
            }
            ops->set_bool(p, ch == 't');
            return true;
        }

        bool JsonTypedReader::_number(void* p, const ValueOps* ops, const FieldOptions& opt) {
            const char* at = _c.p;
            std::string_view lit;
            if (opt.as_string()) {
                if (*_c.p != '"') {
                    return _mismatch(ops);
                }
                if (!_c.string_token(lit)) {
                    return false;
                }
            } else {
                if (*_c.p != '-' && !is_digit(*_c.p)) {
                    return _mismatch(ops);
                }
                bool plain;
                if (!_c.number_token(lit, plain)) {
                    return false;
                }
            }
            switch (ops->set_literal(p, lit)) {
                case 0:
                    return true;
                case 1:
                    return _c.fail(errc::type_mismatch, at, "expected " + std::string(ops->name) + ", found " + std::string(lit.substr(0, 40)));
                default:
                    if (_c.options.json5 && ops->kind == ValueKind::floating) {
                        ops->set_double(p, json5_out_of_range(lit));   // Infinity, NaN (json_relaxed.h)
                        return true;
                    }
                    return _c.fail(errc::out_of_range, at, "the number " + std::string(lit.substr(0, 40)) + " is out of the field's range");
            }
        }

        bool JsonTypedReader::_named(void* p, const ValueOps* ops, const FieldOptions& opt) {
            if (*_c.p != '"') {
                return _c.fail(errc::type_mismatch, _c.p, std::string("expected a name, found ") + found_kind(_c.p, _c.end));
            }
            const char* at = _c.p;
            std::string_view s;
            if (!_c.string_token(s)) {
                return false;
            }
            size_t i = opt.index_of(s);
            if (i == opt.name_count() || !ops->set_int(p, int64_t(i))) {
                return _c.fail(errc::type_mismatch, at, "\"" + std::string(s.substr(0, 40)) + "\" is none of the field's names");
            }
            return true;
        }

        bool JsonTypedReader::_sequence(void* p, const ValueOps* ops, const FieldOptions& opt, uint32_t depth) {
            if (*_c.p != '[') {
                return _mismatch(ops);
            }
            if (!_open(depth)) {
                return false;
            }
            ++_c.p;
            // core writes into the container after each element and at the
            // end: its place found again first where the program's code ran
            // (an element's setter or from_text, the container's own
            // operations), and found where core holds it (DESIGN 1528)
            Elements e{this, ops->inner(), &opt, depth + 1, p, _way.place(p), _ran, adds_run_code(ops), !runs_no_code(ops->inner(), views)};
            auto more = [](void* ctx) -> bool {
                auto& e = *static_cast<Elements*>(ctx);
                JsonTypedReader& self = *e.self;
                if (e.program) {
                    ++self._ran;   // the container's clear or its last add
                }
                if (self._ran != e.seen) [[unlikely]] {
                    self._stays(e.here, e.container);
                    e.seen = self._ran;
                }
                auto& c = self._c;
                c.space();
                if (c.at_end()) {
                    c.fail_end(e.first ? "a value or ']'" : "',' or ']'");
                    return false;
                }
                if (*c.p == ']') {
                    ++c.p;
                    return false;
                }
                if (!e.first) {
                    if (*c.p != ',') {
                        c.fail(errc::syntax, c.p, "invalid character " + char_name(c.p, c.end) + " after an array element, expected ',' or ']'");
                        return false;
                    }
                    ++c.p;
                }
                e.first = false;
                return true;
            };
            auto read = [](void* ctx, void* v) -> bool {
                auto& e = *static_cast<Elements*>(ctx);
                JsonTypedReader& self = *e.self;
                if (e.anchored) {
                    self._way.anchor(v);   // the element core made apart
                }
                if (!self.value(v, e.inner, *e.opt, e.depth)) {
                    self.path.index(e.index);
                    return false;
                }
                self._way.back_to(e.here.links);
                if (self._ran != e.seen) [[unlikely]] {
                    self._stays(e.here, e.container);
                    e.seen = self._ran;
                }
                ++e.index;
                return true;
            };
            // core's test after the program's code that no more() follows (a
            // program's container built apart or gathered: its constructor,
            // its adds returning a new container, the assignment into the
            // target; DESIGN 1568): the container's place found again, gone
            // a logic_error, as more() finds it
            auto check = [](void* ctx) -> bool {
                auto& e = *static_cast<Elements*>(ctx);
                JsonTypedReader& self = *e.self;
                ++self._ran;
                self._stays(e.here, e.container);
                e.seen = self._ran;
                return true;
            };
            return ops->read_elements(p, &e, more, read, e.program ? +check : nullptr) && !_c.failure;
        }

        bool JsonTypedReader::_fixed(void* p, const ValueOps* ops, const FieldOptions& opt, uint32_t depth) {
            if (*_c.p != '[') {
                return _mismatch(ops);
            }
            if (!_open(depth)) {
                return false;
            }
            const char* at = _c.p;
            ++_c.p;
            size_t n = ops->fixed_count;
            auto wrong_count = [&] {
                return _c.fail(errc::type_mismatch, at, "expected an array of " + std::to_string(n) + " elements");
            };
            const KeptWay::Place here = _way.place(p);
            uint32_t seen = _ran;
            for (size_t i = 0; i < n; ++i) {
                if (_ran != seen) [[unlikely]] {
                    p = _found_again(here);
                    seen = _ran;
                } else {
                    _way.back_to(here.links);
                }
                _c.space();
                if (_c.at_end()) {
                    return _c.fail_end("a value");
                }
                if (*_c.p == ']') {
                    return wrong_count();
                }
                if (i) {
                    if (*_c.p != ',') {
                        return _c.fail(errc::syntax, _c.p, "invalid character " + char_name(_c.p, _c.end) + " after an array element, expected ',' or ']'");
                    }
                    ++_c.p;
                }
                const ValueOps* eo = nullptr;
                void* ep = ops->element(p, i, &eo);
                // rules-lint: ok calls for the first CallLevels (32) levels, _by_frames below them: 7.2 KB of a 128 KB stack at 512 levels (EncodingRecursionRows.JsonTypedWalksAtTheirLimitOnASmallStack); a sequence read inside its own read_elements and what lies below it by calls behind sgcl::detail::stack_low() (KeptPlaces.ReadersThroughVectorsOnASmallStack)
                if (!value(ep, eo, ops->kind == ValueKind::fixed ? opt : FieldOptions{}, depth + 1)) {
                    path.index(i);
                    return false;
                }
            }
            _c.space();
            if (_c.at_end()) {
                return _c.fail_end("']'");
            }
            if (*_c.p != ']') {
                return *_c.p == ',' ? wrong_count() : _c.fail(errc::syntax, _c.p, "invalid character " + char_name(_c.p, _c.end) + " after an array element, expected ']'");
            }
            ++_c.p;
            return true;
        }

        bool JsonTypedReader::_map(void* p, const ValueOps* ops, const FieldOptions& opt, uint32_t depth) {
            if (*_c.p != '{') {
                return _mismatch(ops);
            }
            if (!_open(depth)) {
                return false;
            }
            ++_c.p;
            // as a sequence's: the map's place found again before core
            // writes into it (its last entry's _put, its assignment at the
            // end), a key's from_text counted between next() and read()
            Entries e{this, ops->inner(), &opt, depth + 1, p, _way.place(p), _ran, adds_run_code(ops), !runs_no_code(ops->inner(), views), key_runs_code(ops->key()), {}, nullptr, !_c.options.allow_duplicate_keys};
            if (e.unique) {
                _keys.open();
            }
            auto next = [](void* ctx, std::string_view& key) -> bool {
                auto& e = *static_cast<Entries*>(ctx);
                JsonTypedReader& self = *e.self;
                if (e.program) {
                    ++self._ran;
                }
                if (self._ran != e.seen) [[unlikely]] {
                    self._stays(e.here, e.container);
                    e.seen = self._ran;
                }
                auto& c = self._c;
                c.space();
                if (c.at_end()) {
                    c.fail_end(e.first ? "a key or '}'" : "',' or '}'");
                    return false;
                }
                if (*c.p == '}') {
                    ++c.p;
                    return false;
                }
                if (!e.first) {
                    if (*c.p != ',') {
                        c.fail(errc::syntax, c.p, "invalid character " + char_name(c.p, c.end) + " after an object member, expected ',' or '}'");
                        return false;
                    }
                    ++c.p;
                    c.space();
                }
                e.first = false;
                if (c.at_end() || *c.p != '"') {
                    c.fail(c.at_end() ? errc::unexpected_end : errc::syntax, c.p, c.at_end() ? "unexpected end of input, expected a key" : "invalid character " + char_name(c.p, c.end) + " where a key was expected");
                    return false;
                }
                e.key_at = c.p;
                std::string_view k;
                if (!c.string_token(k)) {
                    return false;
                }
                if (e.unique && !e.self->_keys.insert(k)) {
                    c.fail(errc::duplicate_key, e.key_at, "duplicate key \"" + std::string(k) + "\"");
                    return false;
                }
                e.key.assign(k);
                if (!e.self->_colon()) {
                    return false;
                }
                key = e.key;
                return true;
            };
            auto read = [](void* ctx, void* v) -> bool {
                auto& e = *static_cast<Entries*>(ctx);
                JsonTypedReader& self = *e.self;
                std::string key = e.key;
                if (e.key_code) {
                    ++self._ran;   // the key's from_text, before this value
                }
                if (e.anchored) {
                    self._way.anchor(v);
                }
                if (!self.value(v, e.inner, *e.opt, e.depth)) {
                    self.path.key(key);
                    return false;
                }
                self._way.back_to(e.here.links);
                if (self._ran != e.seen) [[unlikely]] {
                    self._stays(e.here, e.container);
                    e.seen = self._ran;
                }
                return true;
            };
            auto status = ops->read_entries(p, &e, next, read);
            if (status == EntryStatus::bad_key) {
                return _c.fail(errc::type_mismatch, e.key_at, "\"" + e.key.substr(0, 40) + "\" is not a key of the map's type");
            }
            if (status != EntryStatus::done || _c.failure) {
                return false;   // the read stops: the levels open stay with it, as a record's do
            }
            if (e.unique) {
                _keys.close();   // the map's level: every level opened inside it was closed by its own read
            }
            return true;
        }

        bool JsonTypedReader::_variant(void* p, const ValueOps* ops, const FieldOptions& opt, uint32_t depth) {
            void* ap = nullptr;
            const ValueOps* ao = nullptr;
            if (!_alternative(p, ops, opt, depth, ap, ao)) {
                return false;
            }
            _way.pass(KeptWay::Alternative, p, ap, ops, ops->index(p));
            return _record(ap, ao, depth, opt.tag());
        }

        SGCL_NOINLINE void* JsonTypedReader::_found_again(const KeptWay::Place& here) {
            const void* q = _way.again(here);
            if (!q) {
                read_gone();
            }
            return const_cast<void*>(q);
        }

        SGCL_NOINLINE void JsonTypedReader::_stays(const KeptWay::Place& here, const void* p) {
            if (_way.again(here) != p) {
                read_gone();
            }
        }

        SGCL_NOINLINE bool JsonTypedReader::_alternative(void* p, const ValueOps* ops, const FieldOptions& opt, uint32_t depth, void*& ap, const ValueOps*& ao) {
            if (!opt.tag()) {
                return _c.fail(errc::unsupported_value, _c.p, "a variant field without tagged()");
            }
            if (*_c.p != '{') {
                return _mismatch(ops);
            }
            // the tag first, wherever it is among the members (the scan
            // stops at it: a tag written first, as stringify writes it,
            // costs no pass over the rest, which in a variant of variants
            // would be a pass per level); then the members again, as the
            // alternative's. With allow_duplicate_keys the last tag wins,
            // as the last of any key does: the scan goes on to the end
            const char* start = _c.p;
            std::string_view tag(opt.tag());
            const char* tag_at = nullptr;   // the tag's value
            const char* noted = _noted(tag, start);
            const bool last_wins = _c.options.allow_duplicate_keys && !noted;
            if (noted) {
                _c.p = noted;   // a scan of a level above passed over this object: its (last) tag is there
            } else {
                ++_c.p;
                _c.space();
            }
            bool first = true;
            while (!_c.at_end() && *_c.p != '}') {
                if (!first) {
                    if (*_c.p != ',') {
                        return _c.fail(errc::syntax, _c.p, "invalid character " + char_name(_c.p, _c.end) + " after an object member, expected ',' or '}'");
                    }
                    ++_c.p;
                    _c.space();
                }
                first = false;
                if (_c.at_end() || *_c.p != '"') {
                    return _c.at_end() ? _c.fail_end("a key") : _c.fail(errc::syntax, _c.p, "invalid character " + char_name(_c.p, _c.end) + " where a key was expected");
                }
                std::string_view k;
                if (!_c.string_token(k)) {
                    return false;
                }
                bool is_tag = k == tag;
                if (!_colon()) {
                    return false;
                }
                _c.space();
                if (is_tag) {
                    tag_at = _c.p;
                    if (!last_wins) {
                        break;   // a tag given twice is the record's to refuse (its keys are checked)
                    }
                }
                if (!skip_value(_c, _max > depth ? _max - depth : 0, &_notes(tag))) {
                    return false;
                }
                _c.space();
            }
            if (!tag_at) {
                _c.fail(errc::missing_field, _c.p, "missing field");
                path.key(tag);
                return false;
            }
            // the name of the alternative, at the tag (the last one, when
            // the last wins)
            _c.p = tag_at;
            std::string_view name;
            if (_c.at_end() || *_c.p != '"') {
                return _c.fail(errc::type_mismatch, _c.p, "expected the name of an alternative, found " + std::string(found_kind(_c.p, _c.end)));
            }
            if (!_c.string_token(name)) {
                return false;
            }
            const size_t which = opt.index_of(name);
            if (which == opt.name_count() || which >= ops->alternatives) {
                _c.fail(errc::type_mismatch, tag_at, "\"" + std::string(name.substr(0, 40)) + "\" is none of the alternatives");
                path.key(tag);
                return false;
            }
            _c.p = start;
            ap = ops->emplace_alternative(p, which, &ao);
            if (ao->kind != ValueKind::record) {
                return _c.fail(errc::unsupported_value, start, "a variant's alternative with no describe()");
            }
            return true;
        }

        namespace {
            // The writer inside a container or a getter it writes by calls:
            // what lies below by calls too, until the scope ends
            class WithinCalls {
            public:
                explicit WithinCalls(bool& within) noexcept : _flag(within), _was(within) {
                    within = true;
                }
                ~WithinCalls() {
                    _flag = _was;
                }
                WithinCalls(const WithinCalls&) = delete;
                WithinCalls& operator=(const WithinCalls&) = delete;

            private:
                bool& _flag;
                bool _was;
            };

            // Whether the key type of the map at p refuses `key`: asked of the
            // map's own reading of one entry, whose value's reading refuses at
            // once, so the map is left as it was (its reading builds a map of
            // its own and assigns it only at the end)
            bool key_refused(const ValueOps* ops, void* p, std::string_view key) {
                struct Probe {
                    const std::string_view* key;
                    bool given;
                } probe{&key, false};
                const EntryStatus st = ops->read_entries(p, &probe, [](void* c, std::string_view& k) {
                    auto& x = *static_cast<Probe*>(c);
                    if (x.given) {
                        return false;
                    }
                    x.given = true;
                    k = *x.key;
                    return true;
                }, [](void*, void*) { return false; });
                return st == EntryStatus::bad_key;
            }
        }

        SGCL_NOINLINE void JsonTypedReader::_count(const char* at, uint32_t depth) {
            // One value's structure, read as skip_value reads it, but for
            // what a frame needs: the elements or members begun in each
            // container that is not empty (one, and one more after each
            // comma), by the place of its bracket, in the order of the text.
            // Its keys are not checked for duplicates: where the text is
            // wrong the pass stops, and the frames reading it, whose tokens
            // are the same, stop there or before. The counts of the value
            // read before are no longer asked (the frames ask at the cursor,
            // which has passed them) and go. A bracket at the depth the walk
            // refuses (`_open`: depth, that of `at` and the containers open
            // here, at max_depth) ends the pass: the walk stops there or
            // before, and what lies past is not read
            _counts.clear();
            _count_base = at;
            JsonCursor c(at, _c.end, _c.base, _c.options);
            std::vector<size_t> open;   // the containers open: their counts' places
            std::vector<bool> object;
            for (;;) {
                c.space();
                if (c.at_end()) {
                    break;
                }
                const char ch = *c.p;
                if (ch == '{' || ch == '[') {
                    if (depth + open.size() >= _max) {
                        goto stop;
                    }
                    const char* bracket = c.p;
                    ++c.p;
                    c.space();
                    if (!c.at_end() && *c.p == (ch == '{' ? '}' : ']')) {
                        ++c.p;
                    } else {
                        open.push_back(_counts.size());
                        object.push_back(ch == '{');
                        _counts.push_back(Count{bracket, 1});
                        if (ch == '{') {
                            goto key;
                        }
                        continue;
                    }
                } else if (ch == '"') {
                    std::string_view t;
                    if (!c.string_token(t)) {
                        break;
                    }
                } else if (ch == 't' || ch == 'f' || ch == 'n') {
                    if (!c.word(ch == 't' ? "true" : ch == 'f' ? "false" : "null")) {
                        break;
                    }
                } else if (ch == '-' || is_digit(ch)) {
                    std::string_view lit;
                    bool plain;
                    if (!c.number_token(lit, plain)) {
                        break;
                    }
                } else {
                    break;
                }
                // after a value
                for (;;) {
                    if (open.empty()) {
                        _counted = c.p;
                        return;
                    }
                    c.space();
                    if (c.at_end()) {
                        goto stop;
                    }
                    const bool obj = object.back();
                    if (*c.p == ',') {
                        ++c.p;
                        ++_counts[open.back()].n;
                        if (obj) {
                            goto key;
                        }
                        break;
                    }
                    if (*c.p != (obj ? '}' : ']')) {
                        goto stop;
                    }
                    ++c.p;
                    open.pop_back();
                    object.pop_back();
                }
                continue;
            key:
                c.space();
                if (c.at_end() || *c.p != '"') {
                    break;
                }
                {
                    std::string_view k;
                    if (!c.string_token(k)) {
                        break;
                    }
                }
                c.space();
                if (c.at_end() || *c.p != ':') {
                    break;
                }
                ++c.p;
            }
        stop:
            _counted = c.p;
        }

        int JsonTypedReader::_miscounted(const char* at) noexcept {
            // never: the pass and the frames read one text with the same
            // tokens. Should they ever differ, the read stops here rather
            // than write past the elements made
            assert(false);
            (void)_c.fail(errc::syntax, at, "the container's elements were counted otherwise than read");
            return -1;
        }

        size_t JsonTypedReader::_elements(const char* at, uint32_t depth) {
            const char* q = skip_space(at + 1, _c.end);
            if (q != _c.end && *q == (*at == '[' ? ']' : '}')) {
                return 0;
            }
            if (at < _count_base || at >= _counted) {
                _count(at, depth);
            }
            auto it = std::lower_bound(_counts.begin(), _counts.end(), at, [](const Count& x, const char* a) { return x.at < a; });
            // the pass counted every container it passed over, and this one
            // lies inside what it passed over (a pass from `at` counts `at`)
            assert(it != _counts.end() && it->at == at);
            return it != _counts.end() && it->at == at ? it->n : 0;
        }

        SGCL_NOINLINE bool JsonTypedReader::_by_frames(void* p, const ValueOps* ops, const FieldOptions& opt, uint32_t depth) {
            // The calls' walk, a level a frame, reading the text in the order
            // the calls read it and failing where and as they fail. A frame
            // points at its value, which the caller's T holds: a record's
            // fields in place; a vector or a deque of pointers made of its
            // count of null ones first, each then stored by its index, the
            // count read again before (a setter that changed it fails the
            // read), its object held while it is read; a vector, a deque or a
            // list of values by value and a list of pointers read inside the
            // container's own read_elements by the calls' code (each element
            // made apart, added whole); a set, an
            // immutable sequence and a map's values made apart in a managed
            // block this walk holds, read there and moved in whole at the
            // end (a map's keys by their places in the text, read again
            // then; a key its key type refuses refused where the map's own
            // call refuses it, before its value is read). A failure leaves
            // what the calls' failure leaves: nothing the program sees, its T
            // dropped; its path is what the calls' way out gives it
            if (depth > _calls && sgcl::detail::stack_low()) {
                return _c.fail(errc::depth_limit, _c.p, ReaderNetWords);
            }
            // Commit: what the calls do once a value is read, under the
            // frames of the value: a field's constraint checked, a setter's
            // value given to it, the views pushed for it taken back, a
            // representation's object closed
            enum Kind : uint8_t { Record, Elements, Staged, Fixed, Entries, Commit };
            struct Frame {
                void* p;                   // Commit: the object a setter is given the value
                const ValueOps* ops;       // the container's; Commit: the value's
                RecordFrame* r;            // Record: the reader's frame of its depth
                FieldOptions opt;          // what the elements are read with; Commit: the entry
                const char* tag;           // Record: a variant's tag, the description's (nullptr: none); Commit: a representation's key
                void* staged;              // Staged, Entries: the block; Commit: the value
                const char* bracket;       // its '[' or '{' (the words of a wrong count); Commit: where the value began
                const char* open;          // Commit: a representation's '{'
                const MapperAccessor* a;   // Commit: the setter (nullptr: the value read in place)
                size_t next;
                size_t n;
                size_t base;               // Entries: the first of its keys' places
                uint32_t depth;
                uint32_t holds;            // the objects its value's pointers lead to, held last in held (below its block or value)
                Kind kind;
                uint8_t views;             // Commit: the views pushed for the value
                bool first;                // no element or member read yet
                bool after;                // Record: a member's value read, its end next
                bool unique;               // Entries: its keys checked
                bool child;                // a value of its own under way
                bool made;                 // Commit: its value made apart, held last in held
                bool check;                // Commit: the entry's constraint checked
                bool program;              // Elements, Staged, Entries: filling it runs the program's code (adds_run_code)
                KeptWay::Place place;      // p's place, found again where the program's code ran since ran (DESIGN 1528)
                uint32_t ran;
            };
            sgcl::detail::FrameStack<Frame, 8> frames;
            std::vector<const char*> keys;            // the places of the keys of the maps open
            vector<tracked_ptr<const void>> held;     // the blocks, values and objects of the frames open, each until it is moved in or its frame ends
            // An object a pointer is given is held while its value is read,
            // counted among the holds of the frame the value pushes first: a
            // frame past the first eight lies in memory the collector does
            // not read, and the program's code run meanwhile (a setter given
            // its parent earlier and kept) may let go of the pointer
            uint32_t pending = 0;
            auto push = [&](Kind k, void* fp, const ValueOps* fo, const FieldOptions& eo, size_t n, uint32_t d) -> Frame& {
                Frame& f = frames.push();
                f = Frame{fp, fo, nullptr, eo, {}, nullptr, nullptr, nullptr, nullptr, 0, n, 0, d, pending, k, 0, true, false, false, false, false, false, false, _way.place(fp), _ran};
                pending = 0;
                return f;
            };
            // A frame come back to: its place found again where the program's
            // code ran since it was taken (a Commit's member, read in place,
            // with it), else the way back at its level (DESIGN 1528)
            auto resume = [&](Frame& f) {
                if (f.ran == _ran) [[likely]] {
                    _way.back_to(f.place.links);
                    return;
                }
                char* q = static_cast<char*>(_found_again(f.place));
                if (f.kind == Commit && !f.made && f.staged) {
                    f.staged = q + (static_cast<char*>(f.staged) - static_cast<char*>(f.p));
                }
                f.p = q;
                f.ran = _ran;
            };
            // the key at `at` (its quote), read again: its text, valid until the next
            JsonCursor again(_c.begin, _c.end, _c.base, _c.options);
            auto key_at = [&](const char* at) -> std::string_view {
                again.p = at;
                std::string_view k;
                (void)again.string_token(k);   // read once before: well formed
                return k;
            };
            // A value read through a setter (its value made apart and given
            // to it at the Commit, or the member's place the setter names),
            // under an entry's view, with a constraint: its Commit pushed
            // under it, the value's own place and operations in vp and vo.
            // false: no frame can take it (a setter with no value of its
            // own to make), the calls read it
            auto commit = [&](void* object, const MapperTable& t, const MapperEntry& e, void*& vp, const ValueOps*& vo, const ValueOps* plain) -> bool {
                const MapperAccessor* a = nullptr;
                bool made = false;
                if (!(e.flags & SetsThrough)) {
                    vp = e.at(object);
                    vo = e.ops;
                } else {
                    const MapperAccessor& setter = t.accessors[e.accessor - 1];
                    vo = setter.value_ops;
                    if (setter.set_place) {
                        vp = const_cast<void*>(setter.set_place(setter.set_fn, object));
                    } else if (setter.make && setter.set_from) {
                        tracked_ptr<void> v = setter.make();
                        vp = v.get();
                        held.push_back(v);
                        made = true;
                        a = &setter;
                    } else {
                        return false;
                    }
                }
                // a representation's entry under the type plainly (plain), a
                // field's under the entry's view
                uint8_t pushed = 0;
                if (plain) {
                    pushed = views.push(plain, nullptr) ? 1 : 0;
                } else if (e.flags & Viewed) {
                    const MapperAccessor& v = t.accessors[e.accessor - 1];
                    pushed = views.push(v.view_of, v.view) ? 1 : 0;
                }
                Frame& c = push(Commit, object, vo, FieldOptions{&t, &e}, 0, 0);
                c.staged = vp;
                c.bracket = _c.p;
                c.a = a;
                c.views = pushed;
                c.made = made;
                c.check = e.constraint != 0;
                if (made) {
                    _way.anchor(vp);   // the value made apart, held
                }
                return true;
            };
            auto start_value = [&](void* vp, const ValueOps* vo, FieldOptions vopt, uint32_t d) -> int {
            again_value:
                _c.space();
                if (_c.at_end()) {
                    (void)_c.fail_end("a value");
                    return -1;
                }
                while (vo->kind == ValueKind::optional || vo->kind == ValueKind::pointer) {
                    if (*_c.p == 'n') {
                        return _null(vp, vo) ? 0 : -1;
                    }
                    void* object = vo->emplace(vp);
                    if (vo->kind == ValueKind::pointer) {
                        held.emplace_back(vo->pointer_of(vp));
                        ++pending;
                        _way.anchor(object);
                    } else {
                        _way.pass(KeptWay::Optional, vp, object, vo, 0);
                    }
                    vp = object;
                    vo = vo->inner();
                }
                if (*_c.p == 'n' && vo->kind != ValueKind::json && vo->kind != ValueKind::custom_json) {
                    return _null(vp, vo) ? 0 : -1;
                }
                if (!views.empty()) [[unlikely]] {
                    if (const MapperTable* t = views.find(vo)) {
                        // as _viewed: a value form, a record of the view's
                        // fields (the record frame finds the view's table), a
                        // representation, or the type plainly
                        const bool object = *_c.p == '{';
                        if (value_form_takes_json(*t) || (t->value_form && t->value_form->set && (!object || !t->count))) {
                            const MapperAccessor& a = *t->value_form;
                            if (!a.make || !a.set_from) {
                                return _viewed(vp, vo, t, vopt, d) ? 0 : -1;
                            }
                            const uint8_t pushed = views.push(vo, nullptr) ? 1 : 0;
                            tracked_ptr<void> v = a.make();
                            held.push_back(v);
                            Frame& c = push(Commit, vp, a.value_ops, vopt, 0, d);
                            c.staged = v.get();
                            c.bracket = _c.p;
                            c.a = &a;
                            c.views = pushed;
                            c.made = true;
                            _way.anchor(v.get());
                            vp = v.get();
                            vo = a.value_ops;
                            goto again_value;
                        }
                        if (vo->kind != ValueKind::record) {
                            if (object && t->count && entries_kind(vo)) {
                                // a pair, a tuple, a container: an object read
                                // as a record of the view's entries, the type
                                // plain below, as the calls read it (DESIGN 1528)
                                const uint8_t pushed = views.push(vo, nullptr) ? 1 : 0;
                                if (pushed) {
                                    push(Commit, vp, vo, vopt, 0, d).views = pushed;
                                }
                                RecordFrame& r = _frame(d);
                                if (!_record_begin(vp, vo, d, r, t)) {
                                    return -1;
                                }
                                Frame& f = push(Record, vp, vo, FieldOptions{}, 0, d);
                                f.r = &r;
                                f.tag = nullptr;
                                return 1;
                            }
                            if (object && t->count) {
                                // a representation: an object of one key, the
                                // entry's value read as a field's, then '}'
                                if (!_open(d)) {
                                    return -1;
                                }
                                const char* open = _c.p;
                                ++_c.p;
                                _c.space();
                                if (_c.at_end()) {
                                    (void)_c.fail_end("a key");
                                    return -1;
                                }
                                if (*_c.p != '"') {
                                    (void)_c.fail(errc::type_mismatch, open, "one representation expected, got none");
                                    return -1;
                                }
                                const char* key = _c.p;
                                std::string_view k;
                                if (!_c.string_token(k)) {
                                    return -1;
                                }
                                const uint32_t f = t->find(k);
                                if (!_colon()) {
                                    return -1;
                                }
                                if (f == t->count || (t->entries[f].flags & NoSet)) {
                                    (void)_c.fail(errc::unknown_field, open, "\"" + std::string(key_at(key).substr(0, 40)) + "\" is none of the representations");
                                    return -1;
                                }
                                const MapperEntry& e = t->entries[f];
                                void* ep = nullptr;
                                const ValueOps* eo = nullptr;
                                if (!commit(vp, *t, e, ep, eo, vo)) {
                                    // never: core gives every setter a place or a value to make
                                    (void)_c.fail(errc::unsupported_value, _c.p, "a representation's setter with no value of its own");
                                    return -1;
                                }
                                Frame& c = frames.top();
                                c.check = false;   // a representation's entry: its value alone, as the calls read it
                                c.tag = key;
                                c.open = open;
                                c.depth = d;
                                c.child = true;
                                vp = ep;
                                vo = eo;
                                vopt = FieldOptions{t, &e};
                                ++d;
                                goto again_value;
                            }
                            const uint8_t pushed = views.push(vo, nullptr) ? 1 : 0;
                            if (pushed) {
                                push(Commit, vp, vo, vopt, 0, d).views = pushed;
                            }
                            goto again_value;
                        }
                    }
                }
                auto record = [&](void* rp, const ValueOps* ro, const char* tag, const MapperTable* given) -> int {
                    if (*_c.p != '{') {
                        (void)_mismatch(ro);
                        return -1;
                    }
                    RecordFrame& r = _frame(d);
                    const KeptWay::Place rplace = _way.place(rp);
                    const uint32_t seen = _ran;
                    if (!_record_begin(rp, ro, d, r, given)) {
                        return -1;
                    }
                    if (_ran != seen) [[unlikely]] {
                        rp = _found_again(rplace);   // after its describe
                    }
                    Frame& f = push(Record, rp, ro, FieldOptions{}, 0, d);
                    f.r = &r;
                    f.tag = tag;
                    return 1;
                };
                switch (vo->kind) {
                    case ValueKind::sequence:
                    case ValueKind::set: {
                        if (*_c.p != '[') {
                            (void)_mismatch(vo);
                            return -1;
                        }
                        if (vo->in_place && !by_index(vo)) {
                            // a vector's, a deque's or a list's values by
                            // value, a list's pointers: read inside the
                            // container's own read_elements by the calls'
                            // code, each element made apart and added whole
                            // (core gives such a container no block to stage
                            // its elements in, nor an element made apart), so
                            // that no place inside the program's container is
                            // kept while a setter of the program runs; what
                            // lies below by calls too, a level asking for the
                            // stack left
                            WithinCalls w(_within);
                            return _sequence(vp, vo, vopt, d) ? 0 : -1;
                        }
                        if (!_open(d)) {
                            return -1;
                        }
                        const char* bracket = _c.p;
                        const size_t n = _elements(bracket, d);
                        ++_c.p;
                        if (vo->in_place) {
                            // a vector's or a deque's pointers: n null ones
                            // (no code of the program runs), each then stored
                            // by its index, the count read again before (the
                            // object a pointer leads to is held while it is
                            // read: no place of the container is kept)
                            // (in place: core gives the point after its
                            // clear and each add to more(), which for a
                            // program's own container counts its code and
                            // finds its place again before core's next add,
                            // gone a logic_error; DESIGN 1568)
                            struct Fill {
                                JsonTypedReader* self;
                                KeptWay::Place place;
                                const void* p;
                                size_t left;
                                bool program;
                            } fill{this, _way.place(vp), vp, n, adds_run_code(vo)};
                            (void)vo->read_elements(vp, &fill, [](void* c) {
                                auto& x = *static_cast<Fill*>(c);
                                if (x.program) [[unlikely]] {
                                    ++x.self->_ran;   // the container's clear or its last add
                                    x.self->_stays(x.place, x.p);
                                }
                                return x.left-- > 0;
                            }, [](void*, void*) { return true; }, nullptr);
                            Frame& f = push(Elements, vp, vo, vopt, n, d);
                            f.bracket = bracket;
                            f.program = fill.program;
                            return 1;
                        }
                        tracked_ptr<const void> owner;
                        void* block = vo->stage(n, owner);
                        held.push_back(owner);
                        Frame& f = push(Staged, vp, vo, vopt, n, d);
                        f.staged = block;
                        f.bracket = bracket;
                        f.program = adds_run_code(vo);
                        return 1;
                    }
                    case ValueKind::fixed:
                    case ValueKind::tuple: {
                        if (*_c.p != '[') {
                            (void)_mismatch(vo);
                            return -1;
                        }
                        if (!_open(d)) {
                            return -1;
                        }
                        const char* bracket = _c.p;
                        ++_c.p;
                        push(Fixed, vp, vo, vo->kind == ValueKind::fixed ? vopt : FieldOptions{}, vo->fixed_count, d).bracket = bracket;
                        return 1;
                    }
                    case ValueKind::map: {
                        if (*_c.p != '{') {
                            (void)_mismatch(vo);
                            return -1;
                        }
                        if (!_open(d)) {
                            return -1;
                        }
                        const char* bracket = _c.p;
                        const size_t n = _elements(bracket, d);
                        ++_c.p;
                        Frame& f = push(Entries, vp, vo, vopt, n, d);
                        f.bracket = bracket;
                        f.program = adds_run_code(vo);
                        f.unique = !_c.options.allow_duplicate_keys;
                        if (f.unique) {
                            _keys.open();
                        }
                        f.base = keys.size();
                        tracked_ptr<const void> owner;
                        f.staged = vo->stage(n, owner);
                        held.push_back(owner);
                        return 1;
                    }
                    case ValueKind::record:
                        return record(vp, vo, nullptr, nullptr);
                    case ValueKind::variant: {
                        void* ap = nullptr;
                        const ValueOps* ao = nullptr;
                        if (!_alternative(vp, vo, vopt, d, ap, ao)) {
                            return -1;
                        }
                        _way.pass(KeptWay::Alternative, vp, ap, vo, vo->index(vp));
                        return record(ap, ao, vopt.tag(), nullptr);
                    }
                    default:
                        return _leaf(vp, vo, vopt, d) ? 0 : -1;
                }
            };
            // the next element of an array: 1, an element; 0, its ']'; -1, a failure
            auto more = [&](Frame& f) -> int {
                _c.space();
                if (_c.at_end()) {
                    (void)_c.fail_end(f.first ? "a value or ']'" : "',' or ']'");
                    return -1;
                }
                if (*_c.p == ']') {
                    ++_c.p;
                    return 0;
                }
                if (!f.first) {
                    if (*_c.p != ',') {
                        (void)_c.fail(errc::syntax, _c.p, "invalid character " + char_name(_c.p, _c.end) + " after an array element, expected ',' or ']'");
                        return -1;
                    }
                    ++_c.p;
                }
                f.first = false;
                return 1;
            };
            // a value read whole lets go of what it held at once, one that
            // failed leaves it to the walk's end
            auto start = [&](void* vp, const ValueOps* vo, FieldOptions vopt, uint32_t d) -> int {
                const int r = start_value(vp, vo, vopt, d);
                if (r == 0) {
                    for (; pending; --pending) {
                        held.pop_back();
                    }
                }
                return r;
            };
            // a frame's value whole: what it held let go of, the frame popped
            auto end_frame = [&](Frame& f) {
                for (; f.holds; --f.holds) {
                    held.pop_back();
                }
                frames.pop();
            };
            int s = start(p, ops, opt, depth);
            while (s >= 0 && !frames.empty()) {
                Frame& f = frames.top();
                f.child = false;
                resume(f);
                switch (f.kind) {
                    case Record: {
                        RecordFrame& r = *f.r;
                        if (f.after) {
                            f.after = false;
                            if (!_member_end(r)) {
                                s = -1;
                                break;
                            }
                        }
                        if (r.done) {
                            if (!_record_end(r)) {
                                s = -1;
                                break;
                            }
                            end_frame(f);
                            break;
                        }
                        const int got = _member_key(r, f.tag ? std::string_view(f.tag) : std::string_view());
                        if (got < 0) {
                            s = -1;
                            break;
                        }
                        f.after = true;
                        if (got == 0) {
                            if (!skip_value(_c, _max > f.depth ? _max - f.depth : 0)) {
                                s = -1;
                            }
                            break;
                        }
                        _c.space();
                        const MapperEntry& e = r.info();
                        f.child = true;
                        if (!(e.flags & (SetsThrough | Viewed)) && !e.constraint) [[likely]] {
                            s = start(e.at(f.p), e.ops, r.options, f.depth + 1);
                        } else {
                            // through its setter, view or constraint: its
                            // Commit under its value's frames
                            void* vp = nullptr;
                            const ValueOps* vo = nullptr;
                            if (commit(f.p, *r.table, e, vp, vo, nullptr)) {
                                frames.top().depth = f.depth + 1;
                                s = start(vp, vo, r.options, f.depth + 1);
                            } else if (!_member_value(f.p, r, e, f.depth)) {
                                s = -1;
                            }
                        }
                        break;
                    }
                    case Commit: {
                        // the value read: its constraint, its setter, its
                        // views, a representation's '}', as the calls end it
                        if (f.check) {
                            std::string why;
                            bool ran = false;
                            const bool holds = constraint_holds(*f.opt.list, *FieldAccess::constraint(*f.opt.list, *f.opt.info), f.staged, f.ops, why, ran);
                            if (ran) [[unlikely]] {
                                ++_ran;     // its to_text or its count, the program's code (DESIGN 1543)
                                resume(f);  // the object the setter is given found again
                            }
                            if (!holds) {
                                (void)_c.fail(errc::invalid_value, f.bracket, why);
                                s = -1;
                                break;
                            }
                        }
                        if (f.a) {
                            std::string refused;
                            ++_ran;   // the setter, the program's code
                            if (f.a->set_from(f.a->set_fn, f.p, f.staged, &refused) == SetRefused) {
                                (void)_c.fail(errc::invalid_value, f.bracket, refused.empty() ? std::string("the value was refused") : refused);
                                if (f.tag) {
                                    path.key(key_at(f.tag));
                                }
                                s = -1;
                                break;
                            }
                        }
                        if (f.made) {
                            held.pop_back();
                            f.made = false;
                        }
                        for (; f.views; --f.views) {
                            views.pop();
                        }
                        if (f.open) {
                            _c.space();
                            if (_c.at_end()) {
                                (void)_c.fail_end("'}'");
                                s = -1;
                                break;
                            }
                            if (*_c.p == ',') {
                                ++_c.p;
                                _c.space();
                                std::string_view other;
                                if (_c.at_end() || *_c.p != '"' || !_c.string_token(other)) {
                                    if (!_c.failure) {
                                        (void)_c.fail(errc::syntax, _c.p, "a key expected");
                                    }
                                    s = -1;
                                    break;
                                }
                                const std::string key(key_at(f.tag));
                                (void)_c.fail(errc::type_mismatch, f.open, "one representation expected, got " + key + ", " + std::string(other.substr(0, 40)));
                                s = -1;
                                break;
                            }
                            if (*_c.p != '}') {
                                (void)_c.fail(errc::syntax, _c.p, "invalid character " + char_name(_c.p, _c.end) + " after an object member, expected ',' or '}'");
                                s = -1;
                                break;
                            }
                            ++_c.p;
                        }
                        end_frame(f);
                        break;
                    }
                    case Elements:
                    case Staged: {
                        const int m = more(f);
                        if (m < 0) {
                            s = -1;
                            break;
                        }
                        if (m == 0) {
                            assert(f.next == f.n);   // the count's pass read the same tokens
                            if (f.kind == Elements) {
                                if (f.ops->count(f.p) != f.n) [[unlikely]] {
                                    (void)_c.fail(errc::unsupported_value, _c.p - 1, CountChangedWords);
                                    s = -1;
                                    break;
                                }
                            } else if (f.ops->take_checked) [[unlikely]] {
                                // a program's own container: its clear, each
                                // add and a container built apart its code,
                                // the place found again after each before
                                // core touches it again (DESIGN 1564)
                                struct Look {
                                    JsonTypedReader* self;
                                    Frame* f;
                                } look{this, &f};
                                (void)f.ops->take_checked(f.p, f.staged, f.next, &look, [](void* c) {
                                    auto& x = *static_cast<Look*>(c);
                                    ++x.self->_ran;
                                    x.self->_stays(x.f->place, x.f->p);   // gone: std::logic_error
                                    x.f->ran = x.self->_ran;
                                    return true;
                                });
                                held.pop_back();
                            } else {
                                f.ops->take(f.p, f.staged, f.next);   // the library's or std's container: its adds run none of the program's code but an element's comparison or hash (core's limit)
                                held.pop_back();
                            }
                            if (f.program) {
                                ++_ran;   // its count, its add or its comparison, the program's code
                            }
                            end_frame(f);
                            break;
                        }
                        if (f.next == f.n) [[unlikely]] {
                            s = _miscounted(f.bracket);
                            break;
                        }
                        const size_t i = f.next++;
                        f.child = true;
                        void* ep;
                        if (f.kind == Elements) {
                            if (f.ops->count(f.p) != f.n) [[unlikely]] {
                                (void)_c.fail(errc::unsupported_value, _c.p, CountChangedWords);
                                s = -1;
                                break;
                            }
                            if (f.program) [[unlikely]] {
                                ++_ran;   // its count, the program's code
                                resume(f);
                            }
                            const ValueOps* eo = nullptr;
                            ep = const_cast<void*>(f.ops->element_of(f.p, i, &eo));
                        } else {
                            ep = static_cast<char*>(f.staged) + i * f.ops->stage_stride;
                            _way.anchor(ep);   // in the block the walk holds
                        }
                        s = start(ep, f.ops->inner(), f.opt, f.depth + 1);
                        break;
                    }
                    case Fixed: {
                        const size_t i = f.next;
                        auto wrong_count = [&] {
                            (void)_c.fail(errc::type_mismatch, f.bracket, "expected an array of " + std::to_string(f.n) + " elements");
                            return -1;
                        };
                        _c.space();
                        if (i == f.n) {
                            if (_c.at_end()) {
                                (void)_c.fail_end("']'");
                                s = -1;
                                break;
                            }
                            if (*_c.p != ']') {
                                s = *_c.p == ',' ? wrong_count() : (_c.fail(errc::syntax, _c.p, "invalid character " + char_name(_c.p, _c.end) + " after an array element, expected ']'"), -1);
                                break;
                            }
                            ++_c.p;
                            end_frame(f);
                            break;
                        }
                        if (_c.at_end()) {
                            (void)_c.fail_end("a value");
                            s = -1;
                            break;
                        }
                        if (*_c.p == ']') {
                            s = wrong_count();
                            break;
                        }
                        if (i) {
                            if (*_c.p != ',') {
                                (void)_c.fail(errc::syntax, _c.p, "invalid character " + char_name(_c.p, _c.end) + " after an array element, expected ',' or ']'");
                                s = -1;
                                break;
                            }
                            ++_c.p;
                        }
                        ++f.next;
                        const ValueOps* eo = nullptr;
                        void* ep = f.ops->element(f.p, i, &eo);
                        f.child = true;
                        s = start(ep, eo, f.opt, f.depth + 1);
                        break;
                    }
                    case Entries: {
                        _c.space();
                        if (_c.at_end()) {
                            (void)_c.fail_end(f.first ? "a key or '}'" : "',' or '}'");
                            s = -1;
                            break;
                        }
                        if (*_c.p == '}') {
                            ++_c.p;
                            assert(f.next == f.n);   // the count's pass read the same tokens
                            using KeyAt = decltype(key_at);
                            // core makes each key again (its from_text) and puts
                            // it into a map of its own between two calls of the
                            // key callback, then assigns the map after the last:
                            // where that runs the program's code, the map is
                            // found where core holds it at each call, before
                            // core goes on and before its assignment (DESIGN 1528)
                            struct Keys {
                                KeyAt* read;
                                const char* const* at;
                                size_t n;
                                size_t i;
                                JsonTypedReader* self;
                                Frame* f;
                            } ks{&key_at, keys.data() + f.base, f.next, 0, this, &f};
                            const EntryStatus st = f.ops->take_entries(f.p, &ks, [](void* c, std::string_view& k) {
                                auto& x = *static_cast<Keys*>(c);
                                if ((x.i || !x.f->ops->own_iteration) && x.f->program) [[unlikely]] {
                                    // the last key's from_text, its put; before the
                                    // first, a program's own map's default
                                    // constructor: the program's code. Gone, it
                                    // throws: a false would have core assign the
                                    // map (DESIGN 1562, 1564)
                                    ++x.self->_ran;
                                    x.self->_stays(x.f->place, x.f->p);
                                    x.f->ran = x.self->_ran;
                                }
                                if (x.i == x.n) {
                                    return false;
                                }
                                k = (*x.read)(x.at[x.i++]);
                                return true;
                            }, f.staged);
                            (void)st;   // every key asked of the key type before its value was read
                            if (f.program) {
                                ++_ran;   // after the last key's ask: a program's map's own assignment
                            }
                            keys.resize(f.base);
                            held.pop_back();
                            if (f.unique) {
                                _keys.close();
                            }
                            end_frame(f);
                            break;
                        }
                        if (!f.first) {
                            if (*_c.p != ',') {
                                (void)_c.fail(errc::syntax, _c.p, "invalid character " + char_name(_c.p, _c.end) + " after an object member, expected ',' or '}'");
                                s = -1;
                                break;
                            }
                            ++_c.p;
                            _c.space();
                        }
                        f.first = false;
                        if (_c.at_end() || *_c.p != '"') {
                            (void)_c.fail(_c.at_end() ? errc::unexpected_end : errc::syntax, _c.p, _c.at_end() ? "unexpected end of input, expected a key" : "invalid character " + char_name(_c.p, _c.end) + " where a key was expected");
                            s = -1;
                            break;
                        }
                        const char* at = _c.p;
                        std::string_view k;
                        if (!_c.string_token(k)) {
                            s = -1;
                            break;
                        }
                        if (f.unique && !_keys.insert(k)) {
                            (void)_c.fail(errc::duplicate_key, at, "duplicate key \"" + std::string(k) + "\"");
                            s = -1;
                            break;
                        }
                        // the colon reads no string: k (the text's, or an escaped
                        // one in the cursor's scratch) stays as it is
                        if (!_colon()) {
                            s = -1;
                            break;
                        }
                        // then asked of the map's own reading with a reading of
                        // its value that refuses at once (the map unchanged),
                        // where the calls' map converts the key next() gave
                        if (f.ops->key()->kind != ValueKind::string) {
                            const bool refused = key_refused(f.ops, f.p, k);
                            if (f.program) {
                                ++_ran;   // the key's from_text, the map's own operations
                            }
                            if (refused) {
                                (void)_c.fail(errc::type_mismatch, at, "\"" + std::string(k.substr(0, 40)) + "\" is not a key of the map's type");
                                s = -1;
                                break;
                            }
                        }
                        if (f.next == f.n) [[unlikely]] {
                            s = _miscounted(f.bracket);
                            break;
                        }
                        keys.push_back(at);
                        const size_t i = f.next++;
                        f.child = true;
                        void* vp = static_cast<char*>(f.staged) + i * f.ops->stage_stride;
                        _way.anchor(vp);   // in the block the walk holds
                        s = start(vp, f.ops->inner(), f.opt, f.depth + 1);
                        break;
                    }
                }
            }
            if (s >= 0) {
                return true;
            }
            for (size_t k = frames.size(); k-- > 0;) {
                Frame& f = frames.at(k);
                if (f.kind == Commit) {
                    // its views taken back, as the calls' scopes take them;
                    // a representation's key on the path of its value
                    for (; f.views; --f.views) {
                        views.pop();
                    }
                    if (f.child && f.tag) {
                        path.key(key_at(f.tag));
                    }
                    continue;
                }
                if (!f.child) {
                    continue;
                }
                switch (f.kind) {
                    case Record:
                        path.key(f.r->info().name);
                        break;
                    case Entries:
                        path.key(key_at(keys[f.base + f.next - 1]));
                        break;
                    default:
                        path.index(f.next - 1);
                        break;
                }
            }
            return false;
        }

        auto JsonTypedReader::_notes(std::string_view tag) noexcept -> TagNotes& {
            for (auto& n : _tag_notes) {
                if (n.tag == tag) {
                    return n;
                }
            }
            _tag_notes.push_back(TagNotes{std::string(tag), {}});
            return _tag_notes.back();
        }

        // The tests' hook (typed_walks.h): one definition, in the library
        constinit bool typed_walks_by_frames = false;

        bool JsonTypedWriter::value(const void* p, const ValueOps* ops, const FieldOptions& opt, uint32_t depth) {
            if (depth >= _calls) [[unlikely]] {
                if (!_within) {
                    return _by_frames(p, ops, opt, depth);
                }
                if (sgcl::detail::stack_low()) {
                    return _fail(errc::unsupported_value, WriterNetWords);
                }
            }
            if (_out.failed()) {
                _out.let_go_levels();   // stopped before: the levels given back, as the core's entries do (DESIGN 1418, round 3)
                return false;
            }
            while (ops->kind == ValueKind::optional || ops->kind == ValueKind::pointer) {
                if (!ops->has_value(p)) {
                    _out.null();
                    return true;
                }
                const void* v = ops->value(p);
                _pass_way(p, v, ops);
                p = v;
                ops = ops->inner();
            }
            if (!views.empty()) [[unlikely]] {
                if (const MapperTable* t = views.find(ops)) {
                    // rules-lint: ok calls for the first CallLevels (32) levels, _by_frames below them: 8.4 KB of a 128 KB stack at 512 levels (EncodingRecursionRows.JsonTypedWalksAtTheirLimitOnASmallStack); a set's, a map's, a list's level and what lies below it by calls behind sgcl::detail::stack_low(), 0.8 KB a record and its map (JsonWriterThroughMapsOnASmallStack)
                    return _viewed(p, ops, t, opt, depth);
                }
            }
            switch (ops->kind) {
                case ValueKind::record:
                    return _record(p, ops, depth);
                case ValueKind::sequence:
                case ValueKind::set:
                case ValueKind::fixed:
                    // calls for the first CallLevels (32) levels, _by_frames below them: 8.4 KB of a 128 KB stack at 512 levels (EncodingRecursionRows.JsonTypedWalksAtTheirLimitOnASmallStack); a set's, a map's, a list's level and what lies below it by calls behind sgcl::detail::stack_low(), 0.8 KB a record and its map (JsonWriterThroughMapsOnASmallStack)
                    return _sequence(p, ops, opt, depth);
                case ValueKind::tuple:
                    // rules-lint: ok calls for the first CallLevels (32) levels, _by_frames below them: 8.4 KB of a 128 KB stack at 512 levels (EncodingRecursionRows.JsonTypedWalksAtTheirLimitOnASmallStack); a set's, a map's, a list's level and what lies below it by calls behind sgcl::detail::stack_low(), 0.8 KB a record and its map (JsonWriterThroughMapsOnASmallStack)
                    return _tuple(p, ops, depth);
                case ValueKind::map:
                    // a hash map written sorted straight to its own walk: no
                    // frame of _map's on the stack a level
                    return ops->hashed && _style.sort_keys ? _sorted_map(p, ops, opt, depth) : _map(p, ops, opt, depth);
                case ValueKind::variant:
                    return _variant(p, ops, opt, depth);
                default:
                    return _scalar(p, ops, opt);
            }
        }

        SGCL_NOINLINE bool JsonTypedWriter::_by_frames(const void* p, const ValueOps* ops, const FieldOptions& opt, uint32_t depth) {
            // The calls' walk, a level a frame: a record's entries, the
            // elements of a fixed array, of a tuple and of a vector or a deque
            // by their index (the count read again at each: a vector that a
            // callback shrinks is written to its end, never past it); a set's,
            // a map's, a list's and another sequence's elements inside the
            // container's own iteration, by calls. What the calls write the
            // frames write, in the same order, and a failure's path is what
            // the calls' way out gives it: a segment a frame whose value failed
            if (depth > _calls && sgcl::detail::stack_low()) {
                return _fail(errc::unsupported_value, WriterNetWords);
            }
            // Commit: what the calls do once a value is written, under the
            // frames of the value: the views pushed for it taken back, a
            // getter's value held for it let go
            enum Kind : uint8_t { Fields, Fixed, Tuple, Commit };
            struct Frame {
                KeptWay::Place place;      // the record's or the container's place, kept as the way to it
                const MapperTable* t;      // Fields: the table
                const ValueOps* ops;       // Fixed, Tuple: the container's
                FieldOptions opt;          // what the elements are written with
                size_t next;               // the entry or element to write next
                size_t at;                 // the one being written (the path of a failure)
                size_t n;
                uint32_t depth;
                uint32_t holds;            // what its value holds, last in held: the objects its pointers lead to, a getter's value
                Kind kind;
                uint8_t views;             // Commit: the views pushed for the value
                bool child;                // a value of its own under way
                bool moved;                // its place to find again: the value before may have run the program's code
                bool standard;             // Fixed: a std vector's or deque's, its elements found again outside noexcept (the closed list's second class)
            };
            sgcl::detail::FrameStack<Frame, 8> frames;
            // No element's place is kept across a callback (a getter, a
            // to_json) or another thread's work: a vector's and a deque's
            // elements are found by their index when they are written, a
            // set's, a map's and a list's (whose own iteration alone keeps an
            // element another actor may erase) inside that iteration. Nor is
            // an object a pointer leads to kept by its place alone: held here
            // while its value is written (a frame past the first eight lies
            // in memory the collector does not read, and the program's code
            // run meanwhile may let go of the pointer that led to it, where
            // the calls' place of the object lay on the stack, which it
            // scans); the frame the value pushes first counts it among its
            // holds, which its end lets go of
            vector<tracked_ptr<const void>> held;   // the getters' values and the pointers' objects of the frames open, each until its value is written
            uint32_t pending = 0;                    // held for the value under way, before its first frame
            auto push = [&](Kind k, const void* fp, const MapperTable* ft, const ValueOps* fo, const FieldOptions& eo, size_t n, uint32_t d) -> Frame& {
                Frame& f = frames.push();
                f = Frame{_way.place(fp), ft, fo, eo, 0, 0, n, d, pending, k, 0, false, false, false};
                pending = 0;
                return f;
            };
            // The value a getter or a value form gives, for a frame: its
            // place (a member a pointer names), or a copy held in a managed
            // object until it is written; nullptr when it can be neither (a
            // value that cannot be copied: written inside the getter's call)
            auto got = [&](const MapperAccessor& a, const void* object, bool& kept) -> const void* {
                kept = false;
                if (a.get_place) {
                    return a.get_place(a.get_fn, object);
                }
                if (a.hold) {
                    tracked_ptr<const void> v = a.hold(a.get_fn, object);
                    const void* place = v.get();
                    held.push_back(v);
                    _way.anchor(place);   // held: it stays where it is
                    kept = true;
                    return place;
                }
                return nullptr;
            };
            // a value: written whole (0), its frame pushed (1), failed (-1)
            auto start_value = [&](const void* vp, const ValueOps* vo, FieldOptions vopt, uint32_t d) -> int {
            again_value:
                if (_out.failed()) {
                    _out.let_go_levels();
                    return -1;
                }
                while (vo->kind == ValueKind::optional || vo->kind == ValueKind::pointer) {
                    if (!vo->has_value(vp)) {
                        _out.null();
                        return 0;
                    }
                    const void* v = vo->value(vp);
                    if (vo->kind == ValueKind::pointer) {
                        held.emplace_back(vo->pointer_of(vp));
                        ++pending;
                        _way.anchor(v);   // held: it stays where it is
                    } else if (!runs_no_code(vo->inner(), views)) {
                        _way.pass(KeptWay::Optional, vp, v, vo, 0);
                    }
                    vp = v;
                    vo = vo->inner();
                }
                const MapperTable* t = nullptr;
                // a view's value form: its value, of its type plainly, as
                // _value_form writes it
                auto value_form = [&](const MapperTable& vt) -> int {
                    bool kept = false;
                    const void* v = got(*vt.value_form, vp, kept);
                    if (!v) {
                        WithinCalls w(_within);
                        return _value_form(vp, vo, &vt, d) ? 0 : -1;
                    }
                    const uint8_t pushed = views.push(vo, nullptr) ? 1 : 0;
                    if (pushed || kept) {
                        Frame& c = push(Commit, vp, nullptr, nullptr, vopt, 0, d);
                        c.views = pushed;
                        c.holds += kept ? 1 : 0;   // the getter's value, above the pointers' objects
                    }
                    vp = v;
                    vo = vt.value_form->value_ops;
                    vopt = FieldOptions{};
                    return 1;
                };
                if (!views.empty()) [[unlikely]] {
                    t = views.find(vo);
                    if (t && writes_value_form(*t)) {
                        const int r = value_form(*t);
                        if (r <= 0) {
                            return r;   // failed, or written inside the getter's call
                        }
                        goto again_value;
                    }
                    if (t && vo->kind != ValueKind::record) {
                        // the type plainly over its own value, or its
                        // representations as an object of their entries
                        const uint8_t pushed = views.push(vo, nullptr) ? 1 : 0;
                        if (pushed) {
                            push(Commit, vp, nullptr, nullptr, vopt, 0, d).views = pushed;
                        }
                        const MapperEntry* first = first_readable(*t);
                        if (first && !entries_kind(vo)) {
                            // a scalar: the representation written, as the
                            // calls decide it (written_representation)
                            first = written_representation(*t, _way, _way.place(vp), vp);
                        }
                        if (!first) {
                            goto again_value;   // as the calls: the value as its kind writes it
                        }
                        if (!_open(d)) {
                            return -1;
                        }
                        _out.begin(true);
                        Frame& fields = push(Fields, vp, t, nullptr, FieldOptions{}, t->count, d);
                        if (!entries_kind(vo)) {
                            // a scalar: its first readable representation
                            // alone (DESIGN 1538)
                            fields.next = size_t(first - t->entries);
                            fields.n = fields.next + 1;
                        }
                        return 1;
                    }
                }
                switch (vo->kind) {
                    case ValueKind::record:
                        if (!_open(d)) {
                            return -1;
                        }
                        if (!t) {
                            const KeptWay::Place here = _way.place(vp);
                            t = record_table(vp, vo, views, *_frames, d);
                            if (!t) {
                                (void)_fail(errc::unsupported_value, no_view_message(vo));
                                return -1;
                            }
                            if (vo->per_object) [[unlikely]] {
                                vp = _way.again_or_throw(here);   // its describe() took away what it lay in: a std::logic_error
                            }
                            if (writes_value_form(*t)) [[unlikely]] {
                                const int r = value_form(*t);
                                if (r <= 0) {
                                    return r;
                                }
                                goto again_value;
                            }
                        }
                        _out.begin(true);
                        push(Fields, vp, t, nullptr, FieldOptions{}, t->count, d);
                        return 1;
                    case ValueKind::sequence:
                    case ValueKind::set:
                    case ValueKind::fixed: {
                        const ContainerClass cls = vo->kind == ValueKind::fixed || !vo->in_place || !vo->element_of ? ContainerClass::program : container_class(vo);
                        if (vo->kind == ValueKind::fixed || cls != ContainerClass::program) {
                            // a fixed array, a vector, a deque of the closed
                            // list (the library's, or std's: its second
                            // class): by index
                            if (!_open(d)) {
                                return -1;
                            }
                            _out.begin(false);
                            push(Fixed, vp, nullptr, vo, vopt, vo->kind == ValueKind::fixed ? vo->fixed_count : vo->count(vp), d).standard = cls == ContainerClass::standard;
                            return 1;
                        }
                        // a set, a list, a sequence not in place, a program's
                        // own range (any container not on the closed list):
                        // inside its own iteration, by calls, which alone
                        // keeps an element another actor may erase (a
                        // concurrent or a weak container's, a list's that a
                        // callback erases); its nesting bounded by the
                        // thread's stack (stack_low below the first levels)
                        WithinCalls w(_within);
                        return _sequence(vp, vo, vopt, d) ? 0 : -1;
                    }
                    case ValueKind::tuple:
                        if (!_open(d)) {
                            return -1;
                        }
                        _out.begin(false);
                        push(Tuple, vp, nullptr, vo, FieldOptions{}, vo->fixed_count, d);
                        return 1;
                    case ValueKind::map: {
                        // inside its own iteration, as a set
                        WithinCalls w(_within);
                        return (vo->hashed && _style.sort_keys ? _sorted_map(vp, vo, vopt, d) : _map(vp, vo, vopt, d)) ? 0 : -1;
                    }
                    case ValueKind::variant: {
                        if (!vopt.tag()) {
                            (void)_fail(errc::unsupported_value, "a variant field without tagged()");
                            return -1;
                        }
                        const size_t i = vo->index(vp);
                        if (i >= vopt.name_count()) {
                            (void)_fail(errc::unsupported_value, "the variant's alternative " + std::to_string(i) + " has no name");
                            return -1;
                        }
                        const ValueOps* ao = nullptr;
                        const void* ap = vo->alternative(vp, &ao);
                        if (!ap || ao->kind != ValueKind::record) {
                            (void)_fail(errc::unsupported_value, "a variant's alternative with no describe()");
                            return -1;
                        }
                        if (!_open(d)) {
                            return -1;
                        }
                        // the link first: a describe() of the alternative's
                        // own is the program's code, after which it is found
                        // again through the variant
                        _way.pass(KeptWay::Alternative, vp, ap, vo, i);
                        const KeptWay::Place here = _way.place(ap);
                        const MapperTable* at = record_table(ap, ao, views, *_frames, d);
                        if (!at) {
                            (void)_fail(errc::unsupported_value, no_view_message(ao));
                            return -1;
                        }
                        if (ao->per_object) [[unlikely]] {
                            ap = _way.again_or_throw(here);
                        }
                        _out.begin(true);
                        _out.key(vopt.tag());
                        _out.quoted(vopt.name(i));
                        push(Fields, ap, at, nullptr, FieldOptions{}, at->count, d);
                        return 1;
                    }
                    default:
                        return _scalar(vp, vo, vopt) ? 0 : -1;
                }
            };
            // a value written whole lets go of what it held at once, one
            // that failed leaves it to the walk's end
            auto start = [&](const void* vp, const ValueOps* vo, FieldOptions vopt, uint32_t d) -> int {
                const int r = start_value(vp, vo, vopt, d);
                if (r == 0) {
                    for (; pending; --pending) {
                        held.pop_back();
                    }
                }
                return r;
            };
            int s = start(p, ops, opt, depth);
            while (s >= 0 && !frames.empty()) {
                Frame& f = frames.top();
                f.child = false;
                const void* fp = nullptr;
                if (f.next != f.n && f.kind != Commit) {
                    if (f.moved) {
                        // the value before may have run the program's code:
                        // its place found again (gone: a std::logic_error)
                        f.moved = false;
                        fp = _way.again_or_throw(f.place);
                    } else {
                        _way.back_to(f.place.links);   // the links its value before passed
                        fp = _way.at(f.place);
                    }
                }
                if (f.next == f.n) {
                    // the frame's value whole
                    if (f.kind == Commit) {
                        for (; f.views; --f.views) {
                            views.pop();
                        }
                    } else {
                        _out.end(f.kind == Fields);
                    }
                    for (; f.holds; --f.holds) {
                        held.pop_back();
                    }
                    frames.pop();
                    continue;
                }
                const size_t i = f.next++;
                f.at = i;
                switch (f.kind) {
                    case Fields: {
                        const MapperEntry& e = f.t->entries[i];
                        const void* v = nullptr;
                        const ValueOps* vo = e.ops;
                        bool kept = false;
                        if (e.flags & (NoGet | GetsThrough | Viewed)) [[unlikely]] {
                            if (e.flags & NoGet) {
                                continue;
                            }
                            if (e.flags & GetsThrough) {
                                const MapperAccessor& a = f.t->accessors[e.accessor - 1];
                                f.moved = !a.get_place;   // the program's getter ran
                                v = got(a, fp, kept);
                                vo = a.value_ops;
                                if (!v) {
                                    // a value that cannot be copied: inside
                                    // the getter's call, by calls below it
                                    WithinCalls w(_within);
                                    if (!_field(fp, *f.t, e, f.depth)) {
                                        s = -1;   // its path given by _field
                                    }
                                    continue;
                                }
                            } else {
                                v = e.at(fp);
                            }
                        } else {
                            v = e.at(fp);
                        }
                        if (e.flags & OmitEmpty) [[unlikely]] {
                            const bool empty = vo->is_empty(v);
                            if (!kept && !empty_runs_no_code(vo)) {
                                // the type's own empty() or == over a place in
                                // the record (a member, a getter's member): the
                                // program's code, after which the record is
                                // found again and the place taken from it
                                fp = _way.again_or_throw(f.place);
                                v = (e.flags & GetsThrough) ? f.t->accessors[e.accessor - 1].get_place(f.t->accessors[e.accessor - 1].get_fn, fp) : e.at(fp);
                            }
                            if (empty) {
                                if (kept) {
                                    held.pop_back();
                                }
                                continue;
                            }
                        }
                        _out.key(e.name);
                        uint8_t pushed = 0;
                        if (e.flags & Viewed) {
                            const MapperAccessor& a = f.t->accessors[e.accessor - 1];
                            pushed = views.push(a.view_of, a.view) ? 1 : 0;
                        }
                        f.child = true;
                        f.moved = f.moved || !runs_no_code(vo, views);
                        if (pushed || kept) {
                            Frame& c = push(Commit, v, nullptr, nullptr, FieldOptions{}, 0, f.depth + 1);
                            c.views = pushed;
                            c.holds = kept ? 1 : 0;
                        }
                        s = start(v, vo, FieldOptions{f.t, &e}, f.depth + 1);
                        break;
                    }
                    case Fixed:
                    case Tuple: {
                        const bool by_index = f.kind == Fixed && f.ops->kind != ValueKind::fixed;   // a vector's, a deque's
                        if (by_index && i >= f.ops->count(fp)) [[unlikely]] {
                            f.next = f.n;   // shrunk by a callback meanwhile: written to its end
                            continue;
                        }
                        const ValueOps* eo = nullptr;
                        const void* ep = f.ops->element_of(fp, i, &eo);
                        f.child = true;
                        f.moved = !runs_no_code(eo, views);
                        if (by_index && f.moved) {
                            _way.pass(f.standard ? KeptWay::StandardElement : KeptWay::Element, fp, ep, f.ops, i);   // the way to it for what its writing calls; none for a number or a text
                        }
                        s = start(ep, eo, f.kind == Fixed ? f.opt : FieldOptions{}, f.depth + 1);
                        break;
                    }
                    case Commit:
                        break;   // never: a Commit has no elements (next == n)
                }
            }
            if (s >= 0) {
                return true;
            }
            // the path of the failure: the frames under way, the innermost
            // first; the views of the Commits taken back, as the calls'
            // scopes take them
            for (size_t k = frames.size(); k-- > 0;) {
                Frame& f = frames.at(k);
                if (f.kind == Commit) {
                    for (; f.views; --f.views) {
                        views.pop();
                    }
                    continue;
                }
                if (!f.child) {
                    continue;
                }
                if (f.kind == Fields) {
                    path.key(f.t->entries[f.at].name);
                } else {
                    path.index(f.at);
                }
            }
            return false;
        }

        SGCL_NOINLINE bool JsonTypedWriter::_scalar(const void* p, const ValueOps* ops, const FieldOptions& opt) {
            switch (ops->kind) {
                case ValueKind::boolean: {
                    bool b = ops->get_bool(p);
                    if (opt.as_string()) {
                        _out.quoted(b ? "true" : "false");
                    } else {
                        _out.boolean(b);
                    }
                    return true;
                }
                case ValueKind::floating:
                    if (!std::isfinite(ops->get_double(p))) {
                        return _fail(errc::unsupported_value, std::isnan(ops->get_double(p)) ? "NaN is not a JSON number" : "an infinity is not a JSON number");
                    }
                    [[fallthrough]];
                case ValueKind::signed_integer:
                case ValueKind::unsigned_integer: {
                    char buf[NumberTextSize];
                    size_t n = ops->number_text(p, buf);
                    if (opt.as_string()) {
                        _out.quoted(std::string_view(buf, n));
                    } else {
                        _out.literal(std::string_view(buf, n));
                    }
                    return true;
                }
                case ValueKind::enumeration: {
                    if (opt.name_count()) {
                        int64_t i = ops->get_int(p);
                        if (i < 0 || uint64_t(i) >= opt.name_count()) {
                            return _fail(errc::unsupported_value, "the value " + std::to_string(i) + " has no name");
                        }
                        _out.quoted(opt.name(size_t(i)));
                        return true;
                    }
                    char buf[NumberTextSize];
                    size_t n = ops->number_text(p, buf);
                    if (opt.as_string()) {
                        _out.quoted(std::string_view(buf, n));   // quoted(): as the readers take it
                    } else {
                        _out.literal(std::string_view(buf, n));
                    }
                    return true;
                }
                case ValueKind::string:
                case ValueKind::text: {
                    auto t = ops->get_text(p);
                    _out.quoted(t.as_string_view());
                    return true;
                }
                case ValueKind::json:
                case ValueKind::custom_json: {
                    json j = ops->to_json(p);
                    write_json(_out, j);
                    return !_out.failed();
                }
                default:
                    return false;
            }
        }

        // The state of a list's, a set's or another sequence's walk, on the
        // frame of _sequence: its own iteration's (each element by its
        // position, the iteration keeping it while the container stays) or
        // the held walk's (_held_elements)
        struct JsonTypedWriter::SequenceWalk {
            JsonTypedWriter* self;
            const ValueOps* inner;
            const FieldOptions* opt;
            uint32_t depth;
            uint32_t links;
            bool anchor;
            size_t index;
            size_t skip;
            const void* container;
            const ValueOps* ops;
            KeptWay::Place place;
        };

        SGCL_NOINLINE bool JsonTypedWriter::_sequence(const void* p, const ValueOps* ops, const FieldOptions& opt, uint32_t depth) {
            if (!_open(depth)) {
                return false;
            }
            if (written_from_copies(p, ops, views)) [[unlikely]] {
                // std's iteration holds no element the program's code may erase
                if (const int r = _copied(p, ops, opt, depth); r >= 0) {
                    return r == 1;
                }
            }
            if (ops->hashed && _style.sort_keys) {
                return _sorted_set(p, ops, opt, depth);
            }
            _out.begin(false);
            // by index only a vector or a deque of the closed list (the
            // library's, found again without the program's code; std's, the
            // second class, found again outside any noexcept function), and
            // only where its elements' writing may run the program's code:
            // a sequence of numbers or texts asks nothing of the list
            const bool sequence_by_index = ops->kind == ValueKind::sequence && ops->in_place && ops->element_of && !runs_no_code(ops->inner(), views);
            const ContainerClass cls = sequence_by_index ? container_class(ops) : ContainerClass::program;
            const bool indexed = ops->kind == ValueKind::fixed || cls != ContainerClass::program;
            if (indexed && (!plain_elements(ops->inner()) || !views.empty()) && (ops->kind == ValueKind::fixed ? ops->fixed_count : ops->count(p)) && _elements_run_code(p, ops, depth)) {
                // a vector, a deque, a fixed array whose elements' writing
                // may run the program's code (a getter, a to_text): by
                // index, the place of the container found again after each
                // element, a vector's count read again: written to its end,
                // never past it, as the frames write it. One of elements
                // that run none (plain records, numbers and texts with no
                // view of the call over their type) goes by its iteration,
                // which nothing changes meanwhile, with no way kept
                return _indexed(p, ops, opt, depth, cls == ContainerClass::standard);
            }
            SequenceWalk ctx{this, ops->inner(), &opt, depth + 1, _way.size(), !indexed && !runs_no_code(ops->inner(), views), 0, 0, p, ops, _way.place(p)};
            if (!indexed && elements_held(ops) && value_runs_code(ctx.inner, views)) {
                // a set's or a list's of the library's node containers whose
                // elements' writing may run the program's code: each node
                // held, never the container's own iteration, which would step
                // from a node the code erased (package 1576)
                if (!_held_elements(p, ctx)) {
                    return false;
                }
                _out.end(false);
                return true;
            }
            // a list's, a set's or another sequence's elements inside its
            // own iteration, each by its position (the iteration keeps it
            // while the container stays). The program's code an element
            // runs may move the container itself
            // (the element of a vector it lies in, the vector grown): the
            // container's place found again after each such element, and
            // where it moved, its iteration (over what it was) stopped and
            // taken up in the container where it now lies, past the
            // elements written, where it is of the library's list; a hashed
            // one, whose copy need not keep the order, one not of the
            // library's list (its iteration is code the library does not
            // know: a program's, an iterator's, an allocator's pointer's),
            // or one gone, a std::logic_error
            for (;;) {
                bool ok = ops->for_each(p, &ctx, [](void* c, const void* e) -> bool {
                    auto& x = *static_cast<SequenceWalk*>(c);
                    if (x.skip) {
                        --x.skip;   // written before the container moved
                        return true;
                    }
                    if (x.anchor) {
                        // the iteration's element, found again by its
                        // position where its code moves the container
                        x.self->_way.pass_iterated(KeptWay::Iterated, x.container, e, x.ops, x.index);
                    }
                    if (!x.self->value(e, x.inner, *x.opt, x.depth)) {
                        x.self->path.index(x.index);
                        return false;
                    }
                    x.self->_way.back_to(x.links);
                    ++x.index;
                    return !x.anchor || x.self->_container_stays(x.container, x.place);
                });
                if (ok) {
                    break;
                }
                if (ctx.container == p) {
                    return false;   // an element failed
                }
                // moved: taken up where it lies now, past what was written
                if (!found_by_position(ops)) [[unlikely]] {
                    KeptWay::gone();
                }
                p = ctx.container;
                ctx.skip = ctx.index;
            }
            _out.end(false);
            return true;
        }

        SGCL_NOINLINE int JsonTypedWriter::_copied(const void* p, const ValueOps* ops, const FieldOptions& opt, uint32_t depth) {
            // the elements copied by core's plain walk, which runs nothing
            // of the program's, then written from the copies with no
            // iterator of std's alive: what the container held when the
            // write began, whatever the program's code does to it meanwhile
            // (DESIGN 1564)
            PlainCopies copies;
            if (!copies.gather(p, ops)) [[unlikely]] {
                return -1;   // not every part plain: the container's own iteration
            }
            if (ops->hashed && _style.sort_keys) {
                return _sorted_set(p, ops, opt, depth, &copies) ? 1 : 0;
            }
            _out.begin(false);
            const uint32_t links = _way.size();
            for (size_t i = 0; i < copies.size(); ++i) {
                const void* e = copies.at(i);
                _way.anchor(e);   // the writer's own copy: it stays where it is
                if (!value(e, copies.ops(), opt, depth + 1)) {
                    path.index(i);
                    return 0;
                }
                _way.back_to(links);
            }
            _out.end(false);
            return 1;
        }

        // A held element's way (KeptWay::HeldEntry), out of line: a held
        // walk's loop keeps none of the way's own registers across the
        // element's code (the depth on a small stack, DESIGN 1502)
        SGCL_NOINLINE static void json_pass_held(KeptWay& way, const void* container, const void* e, const ValueOps* ops, const void* node) {
            way.pass_held(container, e, ops, node);
        }

        SGCL_NOINLINE bool JsonTypedWriter::_held_elements(const void* p, SequenceWalk& x) {
            // every element's node held from the start (walk_held_elements);
            // before an element is given, the node asked whether it is still
            // linked where the container lies (erased meanwhile: passed over,
            // never read); the element's way its node (KeptWay::HeldEntry), so
            // that a level under it that finds its place again after the
            // program's code finds the element erased (gone); after it, the
            // container found again and the node asked again (its own code
            // erased it: gone, DESIGN 1514). Each read of x after the
            // element's code, never kept in this frame across it
            return walk_held_elements(_held_store, p, x.ops, true, [&](const void*) {
                return _way.again_or_throw(x.place);
            }, [] {
                KeptWay::gone();
            }, [&](const void* e, const void* node, const void* container) {
                json_pass_held(_way, container, e, x.ops, node);
                if (!value(e, x.inner, *x.opt, x.depth)) {
                    // the element gone meanwhile: the walk's std::logic_error;
                    // else its index into the path
                    const void* now = _way.again(x.place);
                    if (!now || !x.ops->held_in(now, node)) [[unlikely]] {
                        KeptWay::gone();
                    }
                    path.index(x.index);
                    return false;
                }
                _way.back_to(x.links);
                ++x.index;
                return true;
            });
        }

        bool JsonTypedWriter::_container_stays(const void*& container, const KeptWay::Place& place) {
            // the container found again after an element's code: gone, a
            // std::logic_error; moved, false with its new place
            const void* now = _way.again_or_throw(place);
            if (now == container) [[likely]] {
                return true;
            }
            container = now;
            return false;
        }

        SGCL_NOINLINE bool JsonTypedWriter::_indexed(const void* p, const ValueOps* ops, const FieldOptions& opt, uint32_t depth, bool standard) {
            const KeptWay::Place here = _way.place(p);
            const bool fixed = ops->kind == ValueKind::fixed;
            const size_t n = fixed ? ops->fixed_count : ops->count(p);
            for (size_t i = 0; i < n; ++i) {
                if (i) {
                    // the element before may have run the program's code:
                    // what the container lay in gone is a std::logic_error
                    p = _way.again_or_throw(here);
                    if (!fixed && i >= ops->count(p)) {
                        break;   // shrunk meanwhile: written to its end
                    }
                }
                const ValueOps* eo = nullptr;
                const void* ep = ops->element_of(p, i, &eo);
                if (!fixed) {
                    _way.pass(standard ? KeptWay::StandardElement : KeptWay::Element, p, ep, ops, i);
                }
                // calls for the first CallLevels (32) levels, _by_frames below them: 8.4 KB of a 128 KB stack at 512 levels (EncodingRecursionRows.JsonTypedWalksAtTheirLimitOnASmallStack); a set's, a map's, a list's level and what lies below it by calls behind sgcl::detail::stack_low(), 0.8 KB a record and its map (JsonWriterThroughMapsOnASmallStack)
                if (!value(ep, eo, opt, depth + 1)) {
                    path.index(i);
                    return false;
                }
            }
            _way.back_to(here.links);
            _out.end(false);
            return true;
        }

        SGCL_NOINLINE bool JsonTypedWriter::_elements_run_code(const void* p, const ValueOps* ops, uint32_t depth) {
            const ValueOps* eo = nullptr;
            const void* e = ops->element_of(p, 0, &eo);
            if (runs_no_code(eo, views)) {
                return false;
            }
            if (eo->kind != ValueKind::record || eo->per_object) {
                return true;
            }
            const MapperTable* t = record_table(e, eo, views, *_frames, depth + 1);
            return !t || !plain_record(*t, views);
        }

        SGCL_NOINLINE bool JsonTypedWriter::_tuple(const void* p, const ValueOps* ops, uint32_t depth) {
            if (!_open(depth)) {
                return false;
            }
            _out.begin(false);
            const KeptWay::Place here = _way.place(p);
            bool moved = false;
            for (size_t i = 0; i < ops->fixed_count; ++i) {
                if (moved) {
                    p = _way.again_or_throw(here);   // what the tuple lay in gone: a std::logic_error
                }
                const ValueOps* eo = nullptr;
                const void* ep = ops->element_of(p, i, &eo);
                // rules-lint: ok calls for the first CallLevels (32) levels, _by_frames below them: 8.4 KB of a 128 KB stack at 512 levels (EncodingRecursionRows.JsonTypedWalksAtTheirLimitOnASmallStack); a set's, a map's, a list's level and what lies below it by calls behind sgcl::detail::stack_low(), 0.8 KB a record and its map (JsonWriterThroughMapsOnASmallStack)
                if (!value(ep, eo, FieldOptions{}, depth + 1)) {
                    path.index(i);
                    return false;
                }
                moved = !runs_no_code(eo, views);
            }
            _way.back_to(here.links);
            _out.end(false);
            return true;
        }

        SGCL_NOINLINE bool JsonTypedWriter::_map(const void* p, const ValueOps* ops, const FieldOptions& opt, uint32_t depth) {
            if (!_open(depth)) {
                return false;
            }
            if (ops->hashed && _style.sort_keys) {
                return _sorted_map(p, ops, opt, depth);
            }
            _out.begin(true);
            if ((!runs_no_code(ops->inner(), views) || !runs_no_code(ops->key())) && walked_held(ops)) {
                // the program's code runs for the entries: each node held
                if (!_held_map(p, ops, opt, depth)) {
                    return false;
                }
                _out.end(true);
                return true;
            }
            // a map no code of the program runs for, or one core holds no
            // entry of (a map of std's or the program's own, a flat map, a
            // key of its own JSON): the entries inside the map's own
            // iteration, where code that erases the entry it stands on or
            // grows the map is core's limit (DESIGN 1558); the map moved by
            // an entry's code taken up where it lies now, past the entries
            // written, as _sequence takes up a list (a hashed map written
            // unsorted, whose copy need not keep the order, or one gone: a
            // std::logic_error)
            struct Ctx {
                JsonTypedWriter* self;
                const ValueOps* inner;
                const FieldOptions* opt;
                uint32_t depth;
                uint32_t links;
                bool anchor;
                bool key_code;   // a key's text the program's (to_text), which the map's iteration runs before the entry is given
                size_t index;
                size_t skip;
                const void* container;
                const ValueOps* ops;
                KeptWay::Place place;
            } ctx{this, ops->inner(), &opt, depth + 1, _way.size(), !runs_no_code(ops->inner(), views), !runs_no_code(ops->key()), 0, 0, p, ops, _way.place(p)};
            // a map of std's whose values run the program's code: from
            // copies of its entries made first, in its own order, never on
            // std's own iteration, which would step from a node the code
            // erased (package 1576)
            if (written_by_keys(p, ops, views)) [[unlikely]] {
                if (const int r = _copied_entries(p, ops, opt, depth); r >= 0) {
                    if (r == 0) {
                        return false;
                    }
                    _out.end(true);
                    return true;
                }
            }
            size_t resumed = SIZE_MAX;
            for (;;) {
                bool ok = ops->for_each_entry_in(p, &ctx, [](void* c, std::string_view k, const void* v) -> bool {
                    auto& x = *static_cast<Ctx*>(c);
                    if (x.skip) {
                        // written before the map moved; the key's text the
                        // iteration ran for it may have moved the map
                        // again: the iteration ends, the guard below throws
                        if (x.key_code && !x.self->_container_stays(x.container, x.place)) {
                            return false;
                        }
                        --x.skip;
                        return true;
                    }
                    if (x.key_code && !x.self->_container_stays(x.container, x.place)) {
                        return false;   // moved by its key's text: the entry from the map where it lies now
                    }
                    x.self->_out.key(k);
                    if (x.anchor) {
                        x.self->_way.pass_iterated(KeptWay::IteratedEntry, x.container, v, x.ops, x.index);   // by its position, as _sequence's
                    }
                    if (!x.self->value(v, x.inner, *x.opt, x.depth)) {
                        x.self->path.key(k);
                        return false;
                    }
                    x.self->_way.back_to(x.links);
                    ++x.index;
                    return !x.anchor || x.self->_container_stays(x.container, x.place);
                }, EntryOrder::unsorted);
                if (ok) {
                    break;
                }
                if (ctx.container == p) {
                    return false;
                }
                if (ops->hashed || container_class(ops) != ContainerClass::library || ctx.index == resumed) [[unlikely]] {
                    KeptWay::gone();   // a hashed map's copy need not keep the order; a map not of the library's list is iterated by code the library does not know; or moved again before an entry was written
                }
                p = ctx.container;
                ctx.skip = resumed = ctx.index;
            }
            _out.end(true);
            return true;
        }

        SGCL_NOINLINE int JsonTypedWriter::_copied_entries(const void* p, const ValueOps* ops, const FieldOptions& opt, uint32_t depth) {
            // the entries copied by core's plain walk, which runs nothing of
            // the program's for a map of std's but a key's text of its own
            // type (as the map's own iteration runs it), then written from
            // the copies in the map's own order with no iterator of std's
            // alive, each a place of the writer's own (DESIGN 1564's sets'
            // form, package 1576): what the map held when its writing began
            PlainEntries es;
            if (!es.gather(p, ops)) [[unlikely]] {
                return -1;   // a value the copy cannot take: the map's own iteration
            }
            const ValueOps* inner = ops->inner();
            const uint32_t links = _way.size();
            for (size_t i = 0; i < es.size(); ++i) {
                const std::string_view k = es.key(i);
                const void* v = es.value(i);
                _out.key(k);
                _way.anchor(v);   // the writer's own copy: it stays where it is
                if (!value(v, inner, opt, depth + 1)) {
                    path.key(k);
                    return 0;
                }
                _way.back_to(links);
            }
            return 1;
        }

        SGCL_NOINLINE bool JsonTypedWriter::_held_map(const void* p, const ValueOps* ops, const FieldOptions& opt, uint32_t depth) {
            // every entry's node held from the start (held_begin); before
            // an entry is given, the map found again where the program's
            // code ran since (gone: a std::logic_error; moved: where it lies
            // now) and the node asked whether it is still linked (erased
            // meanwhile: passed over, its key and value never read); a key's
            // text the program's (to_text) asked first, and the node again
            // after it. The value's way: its node from the map (HeldEntry),
            // so that a level under it that finds its place again after the
            // program's code finds the entry erased (gone)
            const ValueOps* inner = ops->inner();
            const bool value_code = !runs_no_code(inner, views);
            const KeptWay::Place place = _way.place(p);
            const uint32_t links = _way.size();
            return walk_held(_held_store, p, ops, value_code, nullptr, [&](const void*) {
                return _way.again_or_throw(place);
            }, [] {
                KeptWay::gone();
            }, [&](std::string_view k, const void* v, const void* node, const void* map) {
                _out.key(k);
                if (value_code) {
                    _way.pass_held(map, v, ops, node);
                }
                if (!value(v, inner, opt, depth + 1)) {
                    // the entry gone meanwhile (erased, the map moved by a
                    // copy): the walk's std::logic_error; else its key's text
                    // into the path, the walk's copy (the program's code may
                    // have re-keyed the node through its handle, freeing the
                    // characters it had)
                    const void* now = _way.again(place);
                    if (!now || !ops->held_in(now, node)) [[unlikely]] {
                        KeptWay::gone();
                    }
                    path.key(k);
                    return false;
                }
                _way.back_to(links);
                return true;
            });
        }

        // The scratch of the hashed maps written sorted, lent by the thread
        // to the outermost (one call's memory, freed or given back when it
        // returns: RULES 3.6 d): 32 bytes an entry, its key's text, and the
        // text of one map's entries once more while they are moved into
        // order. The maps open keep theirs one above the other: a map's
        // entries and keys lie above those of the map around it, each
        // entry pushed once its value is written, so the inner maps' are
        // gone by then
        struct JsonTypedWriter::MapScratch {
            // An entry written where it lies: its key's text in keys, its
            // bytes in the text from `from` (after the comma before it) to `to`
            struct Entry {
                size_t key;
                size_t key_size;
                size_t from;
                size_t to;
            };

            // A map open: where its entries and keys begin, its text's first
            // byte (after the '{'), what its values are written with
            struct Open {
                size_t first;
                size_t keys;
                size_t start;
                const ValueOps* inner;
                const FieldOptions* opt;
                uint32_t depth;
                uint32_t links;   // the way's links under its entries
                const void* container;    // the map, its operations and its place: found again after an entry's code
                const ValueOps* ops;
                KeptWay::Place place;
                bool copied;              // its entries the writer's copies (a map of std's by written_by_keys): no place of the map kept
            };

            ScratchVector<Entry> entries;
            ScratchVector<char> keys;
            ScratchVector<char> moved;
            ScratchVector<Open> open;

            template<class F>
            friend void lent_each(MapScratch& s, F&& f) noexcept {
                f(s.entries);
                f(s.keys);
                f(s.moved);
                f(s.open);
            }
        };

        bool JsonTypedWriter::_sorted_map_lent(const void* p, const ValueOps* ops, const FieldOptions& opt, uint32_t depth) {
            Lent<MapScratch> scratch;
            _map_scratch = &*scratch;
            struct Reset {
                MapScratch*& at;

                ~Reset() {
                    at = nullptr;
                }
            } reset{_map_scratch};
            // rules-lint: ok once a walk: _sorted_map_lent lends the scratch and calls back, which then finds it
            return _sorted_map(p, ops, opt, depth);
        }

        bool JsonTypedWriter::_sorted_map(const void* p, const ValueOps* ops, const FieldOptions& opt, uint32_t depth) {
            if (!_open(depth)) {
                return false;
            }
            if (!_map_scratch) {
                // rules-lint: ok once a walk: _sorted_map_lent lends the scratch and calls back, which then finds it
                return _sorted_map_lent(p, ops, opt, depth);
            }
            MapScratch& s = *_map_scratch;
            _out.begin(true);
            s.open.push_back(MapScratch::Open{s.entries.size(), s.keys.size(), _out.text().size(), ops->inner(), &opt, depth + 1, _way.size(), p, ops, _way.place(p), false});
            if ((!runs_no_code(ops->inner(), views) || !runs_no_code(ops->key())) && walked_held(ops)) {
                return _map_close(_held_staged(p, ops) && !_out.failed());   // the program's code runs for the entries: each node held
            }
            // no code of the program, or a map core holds no entry of: the
            // map's own iteration (DESIGN 1558); a map of std's whose values
            // run the program's code from copies of its entries made first,
            // as _map takes it (package 1576), each staged and put in the
            // order of the keys' texts as every entry is
            if (written_by_keys(p, ops, views)) [[unlikely]] {
                if (const int r = _sorted_copied(p, ops); r >= 0) {
                    return _map_close(r == 1 && !_out.failed());
                }
            }
            const bool ok = ops->for_each_entry_in(p, this, [](void* c, std::string_view k, const void* v) -> bool {
                return static_cast<JsonTypedWriter*>(c)->_staged_entry(k, v);
            }, EntryOrder::unsorted);
            return _map_close(ok && !_out.failed());
        }

        SGCL_NOINLINE int JsonTypedWriter::_sorted_copied(const void* p, const ValueOps* ops) {
            PlainEntries es;
            if (!es.gather(p, ops)) [[unlikely]] {
                return -1;
            }
            _map_scratch->open.back().copied = true;
            return es.each(this, [](void* c, std::string_view k, const void* v) -> bool {
                return static_cast<JsonTypedWriter*>(c)->_staged_entry(k, v);
            }) ? 1 : 0;
        }

        SGCL_NOINLINE bool JsonTypedWriter::_held_staged(const void* p, const ValueOps* ops) {
            // as _held_map, each entry staged where it is written (the
            // key's text copied into the scratch before the value runs)
            const bool value_code = !runs_no_code(ops->inner(), views);
            const KeptWay::Place place = _way.place(p);
            return walk_held(_held_store, p, ops, value_code, nullptr, [&](const void*) {
                return _way.again_or_throw(place);
            }, [] {
                KeptWay::gone();
            }, [&](std::string_view k, const void* v, const void* node, const void* map) {
                return _staged_write(k, v, map, value_code ? node : nullptr);
            });
        }

        bool JsonTypedWriter::_staged_entry(std::string_view k, const void* v) {
            MapScratch& s = *_map_scratch;
            const MapScratch::Open& m = s.open.back();
            if (!m.copied && !runs_no_code(m.ops->key()) && _way.again_or_throw(m.place) != m.container) [[unlikely]] {
                KeptWay::gone();   // moved by its key's text (to_text), which the iteration ran: over what it was
            }
            const size_t i = s.entries.size();
            // the key's text copied: the map's own goes with the iteration
            // (an entry the program's code erases); the entry pushed before
            // its value, whose maps push theirs above it and take them back
            s.entries.push_back(MapScratch::Entry{s.keys.size(), k.size(), _out.text().size() + (i == m.first ? 0 : 1), 0});   // past the comma key() writes first
            s.keys.append(k.data(), k.data() + k.size());
            const ValueOps* inner = m.inner;
            const FieldOptions& opt = *m.opt;
            const uint32_t depth = m.depth;
            if (m.copied) {
                _way.anchor(v);   // the writer's own copy: it stays where it is
            } else if (!runs_no_code(inner, views)) {
                // the iteration's entry by its position: the map moved by
                // the program's code finds nothing (a hashed map's copy need
                // not keep the order), a std::logic_error
                _way.pass_iterated(KeptWay::IteratedEntry, m.container, v, m.ops, i - m.first);
            }
            _out.key(k);
            // nothing of this frame but the entry's index lives across the
            // value: the scratch found again through the writer, the key's
            // text in it
            if (!value(v, inner, opt, depth)) {
                return _staged_failed(i);
            }
            MapScratch& t = *_map_scratch;
            const MapScratch::Open& o = t.open.back();
            _way.back_to(o.links);
            t.entries[i].to = _out.text().size();
            if (!o.copied && !runs_no_code(o.inner, views) && _way.again_or_throw(o.place) != o.container) [[unlikely]] {
                // the map moved by the entry's code (the element of a vector
                // it lies in, the vector grown): its iteration is over what
                // it was, and a hashed map's copy need not keep its order
                KeptWay::gone();
            }
            return true;
        }

        bool JsonTypedWriter::_staged_write(std::string_view k, const void* v, const void* container, const void* node) {
            MapScratch& s = *_map_scratch;
            const MapScratch::Open& m = s.open.back();
            const size_t i = s.entries.size();
            // the key's text copied: the map's own goes with the iteration
            // (an entry the program's code erases); the entry pushed before
            // its value, whose maps push theirs above it and take them back
            s.entries.push_back(MapScratch::Entry{s.keys.size(), k.size(), _out.text().size() + (i == m.first ? 0 : 1), 0});   // past the comma key() writes first
            s.keys.append(k.data(), k.data() + k.size());
            const ValueOps* inner = m.inner;
            const FieldOptions& opt = *m.opt;
            const uint32_t depth = m.depth;
            if (node) {
                // the value runs the program's code: by its node, found in
                // the map where it lies now; erased, or the map moved by a
                // copy, its value is gone
                _way.pass_held(container, v, m.ops, node);
            }
            _out.key(k);
            // nothing of this frame but the entry's index lives across the
            // value: the scratch found again through the writer, the key's
            // text in it
            if (!value(v, inner, opt, depth)) {
                return _staged_failed(i);
            }
            MapScratch& t = *_map_scratch;
            const MapScratch::Open& o = t.open.back();
            _way.back_to(o.links);
            t.entries[i].to = _out.text().size();
            return true;
        }

        bool JsonTypedWriter::_staged_failed(size_t i) {
            const MapScratch& s = *_map_scratch;
            const MapScratch::Entry& e = s.entries[i];
            path.key(std::string_view(s.keys.data() + e.key, e.key_size));
            return false;
        }

        bool JsonTypedWriter::_map_close(bool ok) {
            MapScratch& s = *_map_scratch;
            const MapScratch::Open m = s.open.back();
            s.open.pop_back();
            if (ok) {
                _map_order(m.start, m.first);
            }
            s.entries.resize(m.first);
            s.keys.resize(m.keys);
            if (!ok) {
                return false;
            }
            _out.end(true);
            return true;
        }

        void JsonTypedWriter::_map_order(size_t start, size_t first) {
            MapScratch& s = *_map_scratch;
            MapScratch::Entry* const begin = s.entries.begin() + first;
            MapScratch::Entry* const end = s.entries.end();
            const char* keys = s.keys.data();
            auto key_of = [keys](const MapScratch::Entry& e) { return std::string_view(keys + e.key, e.key_size); };
            auto before = [&](const MapScratch::Entry& a, const MapScratch::Entry& b) { return key_of(a) < key_of(b); };
            if (std::is_sorted(begin, end, before)) {
                return;   // the text as written: a map of one entry, or one whose iteration gave its keys in order
            }
            std::sort(begin, end, before);   // a map's keys' texts are distinct
            // the entries' bytes in their new order, a comma between each
            // two, into the place they filled: the same bytes
            char* text = _out.text().mutable_data();
            const size_t size = _out.text().size() - start;
            s.moved.clear();
            s.moved.reserve(size);
            for (const MapScratch::Entry* e = begin; e != end; ++e) {
                if (e != begin) {
                    s.moved.push_back(',');
                }
                s.moved.append(text + e->from, text + e->to);
            }
            assert(s.moved.size() == size);
            copy_bytes(text + start, s.moved.data(), size);
        }

        SGCL_NOINLINE bool JsonTypedWriter::_variant(const void* p, const ValueOps* ops, const FieldOptions& opt, uint32_t depth) {
            if (!opt.tag()) {
                return _fail(errc::unsupported_value, "a variant field without tagged()");
            }
            size_t i = ops->index(p);
            if (i >= opt.name_count()) {
                return _fail(errc::unsupported_value, "the variant's alternative " + std::to_string(i) + " has no name");
            }
            const ValueOps* ao = nullptr;
            const void* ap = ops->alternative(p, &ao);
            if (!ap || ao->kind != ValueKind::record) {
                return _fail(errc::unsupported_value, "a variant's alternative with no describe()");
            }
            if (!_open(depth)) {
                return false;
            }
            // the link first: an alternative described object by object
            // runs its describe() (the program's code), after which it is
            // found again through the variant, as a getter's change below
            _way.pass(KeptWay::Alternative, p, ap, ops, i);
            const KeptWay::Place here = _way.place(ap);
            const MapperTable* t = record_table(ap, ao, views, *_frames, depth);
            if (!t) {
                return _fail(errc::unsupported_value, no_view_message(ao));
            }
            if (ao->per_object) [[unlikely]] {
                ap = _way.again_or_throw(here);
            }
            _out.begin(true);
            _out.key(opt.tag());
            _out.quoted(opt.name(i));
            return _fields(ap, *t, depth);   // its end too: a call in the tail, no frame of this level's under the entries
        }

        bool JsonTypedWriter::_sorted_set(const void* p, const ValueOps* ops, const FieldOptions& opt, uint32_t depth, PlainCopies* copies) {
            struct Element {
                size_t from;
                size_t size;
            };
            struct Once {
                std::vector<Element> elements;
                JsonOut text;
                const ValueOps* inner;
                const FieldOptions* opt;
                const json::style* style;
                uint32_t max;
                uint32_t depth;
                FieldFrames* frames;
                const ViewSet* views;
                KeptWay* way;
                ErrorPath failed;   // the path inside the element that could not be written
                const void* set;    // the set, its operations and its place: found again after an element's code
                const ValueOps* ops;
                KeptWay::Place place;
                bool copied;        // the elements are the writer's copies (_copied): nothing to find again
                const void* node;   // the element's node, where the set's nodes are held (walk_held_elements), or null
            } once{{}, JsonOut(0, false, true), copies ? copies->ops() : ops->inner(), &opt, &_style, _max, depth + 1, _frames, &views, &_way, {}, p, ops, _way.place(p), copies != nullptr, nullptr};
            JsonLent lent(once.text);
            const ElementFn each = [](void* c, const void* e) -> bool {
                auto& x = *static_cast<Once*>(c);
                const size_t from = x.text.text().size();
                JsonTypedWriter w(x.text, *x.style, x.max, *x.way, x.frames);
                w.views.inherit(*x.views);
                const uint32_t links = x.way->size();
                if (x.copied) {
                    x.way->anchor(e);   // the writer's own copy: it stays where it is
                } else if (x.node) {
                    x.way->pass_held(x.set, e, x.ops, x.node);   // by its node: erased, gone
                } else {
                    x.way->pass_iterated(KeptWay::Iterated, x.set, e, x.ops, x.elements.size());   // by its position: the set moved finds nothing
                }
                const bool ok = w.value(e, x.inner, *x.opt, x.depth);
                x.way->back_to(links);
                if (ok && !x.copied && !x.node && !runs_no_code(x.inner, *x.views) && x.way->again_or_throw(x.place) != x.set) [[unlikely]] {
                    KeptWay::gone();   // the set moved by the element's code: its iteration is over what it was
                }   // a held set moved with its nodes is walked on where it lies (walk_held_elements)
                const size_t to = x.text.text().size();
                const size_t end = ok && to > from ? to - 1 : to;   // without its newline (a failed one has none)
                x.elements.push_back(Element{from, end - from});
                if (!ok) {
                    x.failed = std::move(w.path);
                }
                return ok;
            };
            if (copies) {
                for (size_t i = 0; i < copies->size() && each(&once, copies->at(i)); ++i) {
                }
            } else if (elements_held(ops) && value_runs_code(once.inner, views)) {
                // a set of the library's whose elements' writing may run the
                // program's code: each node held, never the set's own
                // iteration, which would step from a node the code erased
                // (package 1576)
                (void)walk_held_elements(_held_store, p, ops, true, [&](const void*) {
                    return _way.again_or_throw(once.place);
                }, [] {
                    KeptWay::gone();
                }, [&](const void* e, const void* node, const void* set) {
                    once.node = node;
                    once.set = set;   // where the set lies now
                    return each(&once, e);
                });
            } else {
                ops->for_each(p, &once, each);
            }
            auto all = once.text.text().view();
            auto text_of = [&](const Element& e) { return all.substr(e.from, e.size); };
            if (once.text.failed()) {
                // the failing element, the last written: its index in
                // the order of the texts written
                const std::string_view bad = text_of(once.elements.back());
                size_t index = 0;
                for (size_t i = 0; i + 1 < once.elements.size(); ++i) {
                    index += text_of(once.elements[i]) < bad;
                }
                _out.fail(once.text.code(), once.text.detail());
                path = std::move(once.failed);
                path.index(index);
                return false;
            }
            std::sort(once.elements.begin(), once.elements.end(), [&](const Element& a, const Element& b) {
                return text_of(a) < text_of(b);
            });
            _out.begin(false);
            if (_out.indent() == 0 && !_out.escape_html()) {
                for (auto& e : once.elements) {
                    _out.literal(text_of(e));
                }
            } else {
                for (auto& e : once.elements) {
                    _out.laid_out(text_of(e));   // into the text, its limit weighed as it grows
                }
            }
            _out.end(false);
            return true;
        }

        void JsonTypedWriter::_pass_way(const void* p, const void* v, const ValueOps* ops) {
            // the way to the levels below: an object a pointer leads to
            // stays where it is, an optional's value is found again through
            // the optional (the level that called takes it back); none to a
            // value whose writing runs no code of the program's
            if (runs_no_code(ops->inner(), views)) {
                return;
            }
            if (ops->kind == ValueKind::pointer) {
                _way.anchor(v);
            } else {
                _way.pass(KeptWay::Optional, p, v, ops, 0);
            }
        }

        bool JsonTypedWriter::_record_by_object(const void* p, const ValueOps* ops, uint32_t depth) {
            const KeptWay::Place here = _way.place(p);
            const MapperTable* t = record_table(p, ops, views, *_frames, depth);
            if (!t) {
                return _fail(errc::unsupported_value, no_view_message(ops));
            }
            p = _way.again_or_throw(here);   // its describe() took away what it lay in: a std::logic_error
            if (writes_value_form(*t)) [[unlikely]] {
                return _value_form(p, ops, t, depth);
            }
            _out.begin(true);
            return _fields(p, *t, depth);   // its end too: a call in the tail, no frame of this level's under the entries
        }

        bool JsonTypedWriter::_record(const void* p, const ValueOps* ops, uint32_t depth) {
            if (!_open(depth)) {
                return false;
            }
            if (ops->per_object) [[unlikely]] {
                return _record_by_object(p, ops, depth);   // its describe() is the program's code
            }
            const MapperTable* t = record_table(p, ops, views, *_frames, depth);
            if (!t) {
                return _fail(errc::unsupported_value, no_view_message(ops));
            }
            if (writes_value_form(*t)) [[unlikely]] {
                return _value_form(p, ops, t, depth);
            }
            _out.begin(true);
            return _fields(p, *t, depth);   // its end too: a call in the tail, no frame of this level's under the entries
        }

        bool JsonTypedWriter::_fields(const void* p, const MapperTable& t, uint32_t depth) {
            // The record's place found again after an entry whose writing
            // may have run the program's code (a getter, a value of a kind
            // other than a number, a string, an enum, or of such a kind
            // under a view of the call; an emptiness test of the type's
            // own): it may have moved what the record lies in (a vector
            // grown) or taken it away (an element erased, an optional
            // emptied), which is a std::logic_error
            const KeptWay::Place here = _way.place(p);
            bool moved = false;
            for (const MapperEntry& f : t) {
                if (moved) [[unlikely]] {
                    p = _way.again_or_throw(here);
                    moved = false;
                }
                if (f.flags & (NoGet | GetsThrough | Viewed)) [[unlikely]] {
                    if (!(f.flags & NoGet)) {
                        if (!_field(p, t, f, depth)) {
                            return false;
                        }
                        moved = true;
                    }
                    continue;
                }
                const void* v = f.at(p);
                if (f.flags & OmitEmpty) [[unlikely]] {
                    const bool own = !empty_runs_no_code(f.ops);   // the type's own empty() or ==: the program's code
                    const bool empty = f.ops->is_empty(v);
                    if (own) {
                        p = _way.again_or_throw(here);
                        v = f.at(p);
                    }
                    if (empty) {
                        continue;
                    }
                }
                _out.key(f.name);
                FieldOptions fo{&t, &f};
                if (!value(v, f.ops, fo, depth + 1)) {
                    path.key(f.name);
                    return false;
                }
                moved = !runs_no_code(f.ops, views);
            }
            _out.end(true);
            return true;
        }


        SGCL_NOINLINE bool JsonTypedWriter::_viewed(const void* p, const ValueOps* ops, const MapperTable* t, const FieldOptions& opt, uint32_t depth) {
            if (writes_value_form(*t)) {
                return _value_form(p, ops, t, depth);
            }
            if (ops->kind == ValueKind::record) {
                if (!_open(depth)) {
                    return false;
                }
                _out.begin(true);
                return _fields(p, *t, depth);   // its end too: a call in the tail, no frame of this level's under the entries
            }
            ViewScope plain(views, ops);
            const MapperEntry* first = first_readable(*t);
            if (first && !entries_kind(ops)) {
                // a scalar: the representation written, as the frames
                // decide it (written_representation)
                first = written_representation(*t, _way, _way.place(p), p);
            }
            if (!first) {
                // no named entries, a view whose entries all write only, or
                // a scalar whose readable representations omit_empty all
                // takes out: the value as its kind writes it, which the
                // reader takes back (DESIGN 1528, 1538)
                // rules-lint: ok calls for the first CallLevels (32) levels, _by_frames below them: 8.4 KB of a 128 KB stack at 512 levels (EncodingRecursionRows.JsonTypedWalksAtTheirLimitOnASmallStack); a set's, a map's, a list's level and what lies below it by calls behind sgcl::detail::stack_low(), 0.8 KB a record and its map (JsonWriterThroughMapsOnASmallStack)
                return value(p, ops, opt, depth);
            }
            if (!_open(depth)) {
                return false;
            }
            _out.begin(true);
            if (entries_kind(ops)) {
                return _fields(p, *t, depth);   // its end too: a call in the tail, no frame of this level's under the entries
            }
            // a scalar: the object of the representation written alone, the
            // others not written; its reader takes exactly one (DESIGN 1538).
            // A member's value is written whole: written_representation
            // found it not empty
            if (first->flags & (GetsThrough | Viewed)) {
                if (!_field(p, *t, *first, depth)) {
                    return false;
                }
            } else {
                _out.key(first->name);
                const FieldOptions fo{t, first};
                // rules-lint: ok calls for the first CallLevels (32) levels, _by_frames below them: 8.4 KB of a 128 KB stack at 512 levels (EncodingRecursionRows.JsonTypedWalksAtTheirLimitOnASmallStack); a set's, a map's, a list's level and what lies below it by calls behind sgcl::detail::stack_low(), 0.8 KB a record and its map (JsonWriterThroughMapsOnASmallStack)
                if (!value(first->at(p), first->ops, fo, depth + 1)) {
                    path.key(first->name);
                    return false;
                }
            }
            _out.end(true);
            return true;
        }

        SGCL_NOINLINE bool JsonTypedWriter::_value_form(const void* p, const ValueOps* ops, const MapperTable* t, uint32_t depth) {
            ViewScope plain(views, ops);
            const MapperAccessor& a = *t->value_form;
            const bool member = a.get_place;   // a member's place: found again with the record's
            if (!member && a.hold && !runs_no_code(a.value_ops, views)) {
                // a value whose writing runs the program's code held as a
                // copy: a getter's reference into its object would be a
                // place in it
                const tracked_ptr<const void> held = a.hold(a.get_fn, p);
                _way.anchor(held.get());
                return value(held.get(), a.value_ops, FieldOptions{}, depth);
            }
            auto emit = [&](const void* v, const ValueOps* o) -> bool {
                if (!member) {
                    _way.anchor(v);   // the getter's value: its call keeps it
                }
                return value(v, o, FieldOptions{}, depth);
            };
            return emit_value_form(*t->value_form, p, emit);
        }

        SGCL_NOINLINE bool JsonTypedWriter::_field(const void* p, const MapperTable& t, const MapperEntry& f, uint32_t depth) {
            ViewScope scope(views, t, f);
            const FieldOptions fo{&t, &f};
            const MapperAccessor* a = (f.flags & GetsThrough) ? &t.accessors[f.accessor - 1] : nullptr;
            const bool member = !a || a->get_place;   // found again with the record's place
            if (!member && a->hold && !runs_no_code(a->value_ops, views)) {
                // a value whose writing runs the program's code held as a
                // copy: a getter's reference into its object would be a
                // place in it
                const tracked_ptr<const void> held = a->hold(a->get_fn, p);
                const void* v = held.get();
                if ((f.flags & OmitEmpty) && a->value_ops->is_empty(v)) {
                    return true;
                }
                _way.anchor(v);
                _out.key(f.name);
                if (!value(v, a->value_ops, fo, depth + 1)) {
                    path.key(f.name);
                    return false;
                }
                return true;
            }
            // a member's place, whose omit_empty test of the type's own runs
            // the program's code: the record found again after it and the
            // member's place taken again from it
            const KeptWay::Place here = _way.place(p);
            bool tested = false;
            bool again = false;
            auto emit = [&](const void* v, const ValueOps* o) -> bool {
                if ((f.flags & OmitEmpty) && !tested) {
                    if (member && !empty_runs_no_code(o)) {
                        again = !o->is_empty(v);
                        return true;
                    }
                    if (o->is_empty(v)) {
                        return true;
                    }
                }
                if (!member) {
                    _way.anchor(v);   // the getter's value: its call keeps it
                }
                _out.key(f.name);
                if (!value(v, o, fo, depth + 1)) {
                    path.key(f.name);
                    return false;
                }
                return true;
            };
            if (!emit_entry(t, f, p, emit)) {
                return false;
            }
            if (!again) {
                return true;
            }
            tested = true;
            return emit_entry(t, f, _way.again_or_throw(here), emit);
        }

        bool JsonDomReader::value(void* p, const ValueOps* ops, const FieldOptions& opt, const json& j, uint32_t depth) {
            if (depth >= _calls) [[unlikely]] {
                if (!_within) {
                    return _by_frames(p, ops, opt, j, depth);
                }
                if (sgcl::detail::stack_low()) {
                    return _fail(errc::depth_limit, ReaderNetWords);
                }
            }
            while (ops->kind == ValueKind::optional || ops->kind == ValueKind::pointer) {
                if (j.is_null()) {
                    ops->reset(p);
                    return true;
                }
                void* object = ops->emplace(p);
                if (ops->kind == ValueKind::optional) {
                    _way.pass(KeptWay::Optional, p, object, ops, 0);   // DESIGN 1528
                } else {
                    _way.anchor(object);
                }
                p = object;
                ops = ops->inner();
            }
            if (j.is_null() && ops->kind != ValueKind::json && ops->kind != ValueKind::custom_json) {
                if (!ops->clear) {
                    // a type without a default value (no default constructor): null is none of its values
                    return _mismatch(ops, j);
                }
                ops->clear(p);
                return true;
            }
            if (!views.empty()) [[unlikely]] {
                if (const MapperTable* t = views.find(ops)) {
                    // rules-lint: ok calls for the first CallLevels (32) levels, _by_frames below them: 9.9 KB of a 128 KB stack at 512 levels (EncodingRecursionRows.JsonTypedWalksAtTheirLimitOnASmallStack)
                    return _viewed(p, ops, t, opt, j, depth);
                }
            }
            switch (ops->kind) {
                case ValueKind::record:
                    if (!j.is_object()) {
                        return _mismatch(ops, j);
                    }
                    // rules-lint: ok calls for the first CallLevels (32) levels, _by_frames below them: 9.9 KB of a 128 KB stack at 512 levels (EncodingRecursionRows.JsonTypedWalksAtTheirLimitOnASmallStack)
                    return _record(p, ops, j, depth, {});
                case ValueKind::sequence:
                case ValueKind::set:
                    return _sequence(p, ops, opt, j, depth);
                case ValueKind::fixed:
                case ValueKind::tuple:
                    // rules-lint: ok calls for the first CallLevels (32) levels, _by_frames below them: 9.9 KB of a 128 KB stack at 512 levels (EncodingRecursionRows.JsonTypedWalksAtTheirLimitOnASmallStack)
                    return _fixed(p, ops, opt, j, depth);
                case ValueKind::map:
                    return _map(p, ops, opt, j, depth);
                case ValueKind::variant:
                    return _variant(p, ops, opt, j, depth);
                default:
                    return _scalar(p, ops, opt, j);
            }
        }

        SGCL_NOINLINE bool JsonDomReader::_by_frames(void* p, const ValueOps* ops, const FieldOptions& opt, const json& j, uint32_t depth) {
            // The calls' walk, a level a frame. A frame points at its json
            // in the tree the caller holds (as<T>'s *this: unchanged while it
            // is read) and at its value, which the caller's T holds: a
            // record's fields in place; a vector or a deque of pointers made
            // of j.size() null ones first, each then stored by its index, the
            // count read again before; a vector, a deque or a list of values
            // by value and a list of pointers read inside the container's own
            // read_elements by the calls' code; a set, an immutable sequence and a map's values made apart in a
            // managed block this walk holds, read there and moved in whole
            // at the end (a map's keys taken from the tree then, the first
            // its key type refuses found before any value is read and refused
            // after the values before it, as the map's own call refuses it).
            // A failure leaves what the calls' failure leaves: nothing the
            // program sees, its T dropped; its path is what the calls' way
            // out gives it
            if (depth > _calls && sgcl::detail::stack_low()) {
                return _fail(errc::depth_limit, ReaderNetWords);
            }
            // Commit: what the calls do once a value is read, under the
            // frames of the value: a setter's value given to it, the views
            // pushed for it taken back
            enum Kind : uint8_t { Fields, Elements, Staged, Fixed, Entries, Commit };
            struct Frame {
                void* p;                   // Commit: the object a setter is given the value
                const ValueOps* ops;       // the container's (Fields: its record's)
                const json* j;
                const MapperTable* t;      // Fields: the table
                FieldOptions opt;          // what the elements are read with
                const char* tag;           // Fields: a variant's tag, the description's (nullptr: none)
                void* staged;              // Staged, Entries: the block; Commit: the value
                const MapperAccessor* a;   // Commit: the setter (nullptr: the value read in place)
                const json::member* rep;   // Commit: a representation's member
                size_t next;
                size_t at;
                size_t n;                  // the elements to read (Entries: before the first refused key)
                size_t base;               // Fields: the first of its seen marks
                uint32_t find;             // Fields: where the next key is looked for first
                uint32_t depth;
                uint32_t holds;            // the objects its value's pointers lead to, held last in held (below its block or value)
                Kind kind;
                uint8_t views;             // Commit: the views pushed for the value
                bool child;
                bool made;                 // Commit: its value made apart, held last in held
                bool check;                // Commit: the entry's constraint checked
                bool program;              // Elements, Staged, Entries: filling it runs the program's code (adds_run_code)
                KeptWay::Place place;      // p's place, found again where the program's code ran since ran (DESIGN 1528)
                uint32_t ran;
            };
            sgcl::detail::FrameStack<Frame, 8> frames;
            std::vector<uint8_t> seen;
            vector<tracked_ptr<const void>> held;   // the blocks, values and objects of the frames open, each until it is moved in or its frame ends
            // An object a pointer is given is held while its value is read,
            // counted among the holds of the frame the value pushes first, as
            // the reader of the text holds it
            uint32_t pending = 0;
            auto push = [&](Kind k, void* fp, const ValueOps* fo, const json* fj, const FieldOptions& eo, size_t n, uint32_t d) -> Frame& {
                Frame& f = frames.push();
                f = Frame{fp, fo, fj, nullptr, eo, {}, nullptr, nullptr, nullptr, 0, 0, n, 0, 0, d, pending, k, 0, false, false, false, false, _way.place(fp), _ran};
                pending = 0;
                return f;
            };
            // A frame come back to: its place found again where the program's
            // code ran since it was taken, as the typed reader's frames
            auto resume = [&](Frame& f) {
                if (f.ran == _ran) [[likely]] {
                    _way.back_to(f.place.links);
                    return;
                }
                char* q = static_cast<char*>(_found_again(f.place));
                if (f.kind == Commit && !f.made && f.staged) {
                    f.staged = q + (static_cast<char*>(f.staged) - static_cast<char*>(f.p));
                }
                f.p = q;
                f.ran = _ran;
            };
            // A value read through a setter (made apart and given to it at
            // the Commit, or at the member's place the setter names), under
            // an entry's view or the type plainly (plain): its Commit
            // pushed, the value's own place and operations in vp and vo.
            // false: no frame can take it, the calls read it
            auto commit = [&](void* object, const MapperTable& t, const MapperEntry& e, void*& vp, const ValueOps*& vo, const ValueOps* plain) -> bool {
                const MapperAccessor* a = nullptr;
                bool made = false;
                if (!(e.flags & SetsThrough)) {
                    vp = e.at(object);
                    vo = e.ops;
                } else {
                    const MapperAccessor& setter = t.accessors[e.accessor - 1];
                    vo = setter.value_ops;
                    if (setter.set_place) {
                        vp = const_cast<void*>(setter.set_place(setter.set_fn, object));
                    } else if (setter.make && setter.set_from) {
                        tracked_ptr<void> v = setter.make();
                        vp = v.get();
                        held.push_back(v);
                        made = true;
                        a = &setter;
                    } else {
                        return false;
                    }
                }
                uint8_t pushed = 0;
                if (plain) {
                    pushed = views.push(plain, nullptr) ? 1 : 0;
                } else if (e.flags & Viewed) {
                    const MapperAccessor& v = t.accessors[e.accessor - 1];
                    pushed = views.push(v.view_of, v.view) ? 1 : 0;
                }
                Frame& c = push(Commit, object, vo, nullptr, FieldOptions{&t, &e}, 0, 0);
                c.staged = vp;
                c.a = a;
                c.views = pushed;
                c.made = made;
                c.check = e.constraint != 0;
                if (made) {
                    _way.anchor(vp);   // the value made apart, held
                }
                return true;
            };
            auto start_value = [&](void* vp, const ValueOps* vo, FieldOptions vopt, const json* vjp, uint32_t d) -> int {
            again_value:
                const json& vj = *vjp;
                while (vo->kind == ValueKind::optional || vo->kind == ValueKind::pointer) {
                    if (vj.is_null()) {
                        vo->reset(vp);
                        return 0;
                    }
                    void* object = vo->emplace(vp);
                    if (vo->kind == ValueKind::pointer) {
                        held.emplace_back(vo->pointer_of(vp));
                        ++pending;
                        _way.anchor(object);
                    } else {
                        _way.pass(KeptWay::Optional, vp, object, vo, 0);
                    }
                    vp = object;
                    vo = vo->inner();
                }
                if (vj.is_null() && vo->kind != ValueKind::json && vo->kind != ValueKind::custom_json) {
                    if (!vo->clear) {
                        return _mismatch(vo, vj) ? 0 : -1;
                    }
                    vo->clear(vp);
                    return 0;
                }
                if (!views.empty()) [[unlikely]] {
                    if (const MapperTable* t = views.find(vo)) {
                        // as _viewed: a value form, a record of the view's
                        // fields (the record frame finds the view's table), the
                        // type plainly, or a representation
                        const bool form = value_form_takes_json(*t) || (t->value_form && t->value_form->set && (!vj.is_object() || !t->count));
                        if (form) {
                            const MapperAccessor& a = *t->value_form;
                            if (!a.make || !a.set_from) {
                                return _viewed(vp, vo, t, vopt, vj, d) ? 0 : -1;
                            }
                            const uint8_t pushed = views.push(vo, nullptr) ? 1 : 0;
                            tracked_ptr<void> v = a.make();
                            held.push_back(v);
                            Frame& c = push(Commit, vp, a.value_ops, nullptr, vopt, 0, d);
                            c.staged = v.get();
                            c.a = &a;
                            c.views = pushed;
                            c.made = true;
                            _way.anchor(v.get());
                            vp = v.get();
                            vo = a.value_ops;
                            goto again_value;
                        }
                        if (vo->kind != ValueKind::record) {
                            if (!vj.is_object() || !t->count || entries_kind(vo)) {
                                const uint8_t pushed = views.push(vo, nullptr) ? 1 : 0;
                                if (pushed) {
                                    push(Commit, vp, vo, nullptr, vopt, 0, d).views = pushed;
                                }
                                if (vj.is_object() && t->count) {
                                    // a pair, a tuple, a container: an object
                                    // read as a record of the view's entries,
                                    // the type plain below (DESIGN 1528)
                                    if (!_open(d)) {
                                        return -1;
                                    }
                                    Frame& f = push(Fields, vp, vo, &vj, FieldOptions{}, vj.size(), d);
                                    f.t = t;
                                    f.tag = nullptr;
                                    f.base = seen.size();
                                    seen.resize(seen.size() + t->size(), 0);
                                    return 1;
                                }
                                goto again_value;
                            }
                            // a representation: an object of exactly one key
                            if (vj.size() != 1) {
                                std::string got;
                                for (auto& m : vj.members()) {
                                    got += got.empty() ? "" : ", ";
                                    got += std::string(m.key.as_string_view().substr(0, 40));
                                }
                                (void)_fail(errc::type_mismatch, "one representation expected, got " + (got.empty() ? std::string("none") : got));
                                return -1;
                            }
                            const json::member& m = JsonAccess::raw_members(vj)[0];
                            const uint32_t f = t->find(m.key.as_string_view());
                            if (f == t->count || (t->entries[f].flags & NoSet)) {
                                (void)_fail(errc::unknown_field, "\"" + std::string(m.key.as_string_view().substr(0, 40)) + "\" is none of the representations");
                                return -1;
                            }
                            const MapperEntry& e = t->entries[f];
                            void* ep = nullptr;
                            const ValueOps* eo = nullptr;
                            if (!commit(vp, *t, e, ep, eo, vo)) {
                                // never: core gives every setter a place or a value to make
                                (void)_fail(errc::unsupported_value, "a representation's setter with no value of its own");
                                return -1;
                            }
                            Frame& c = frames.top();
                            c.check = false;   // a representation's entry: its value alone, as parse<T> reads it
                            c.rep = &m;
                            c.depth = d;
                            c.child = true;
                            vp = ep;
                            vo = eo;
                            vopt = FieldOptions{t, &e};
                            vjp = &m.value;
                            ++d;
                            goto again_value;
                        }
                    }
                }
                auto record = [&](void* rp, const ValueOps* ro, const char* tag) -> int {
                    if (!_open(d)) {
                        return -1;
                    }
                    const KeptWay::Place rplace = _way.place(rp);
                    const MapperTable* t = record_table(rp, ro, views, _frames, d);
                    if (!t) {
                        (void)_fail(errc::unsupported_value, no_view_message(ro));
                        return -1;
                    }
                    if (ro->per_object) [[unlikely]] {
                        ++_ran;   // its describe, the program's code
                        rp = _found_again(rplace);
                    }
                    Frame& f = push(Fields, rp, ro, &vj, FieldOptions{}, vj.size(), d);
                    f.t = t;
                    f.tag = tag;
                    f.base = seen.size();
                    seen.resize(seen.size() + t->size(), 0);
                    return 1;
                };
                switch (vo->kind) {
                    case ValueKind::record:
                        if (!vj.is_object()) {
                            return _mismatch(vo, vj) ? 0 : -1;
                        }
                        return record(vp, vo, nullptr);
                    case ValueKind::sequence:
                    case ValueKind::set: {
                        if (!vj.is_array()) {
                            return _mismatch(vo, vj) ? 0 : -1;
                        }
                        if (vo->in_place && !by_index(vo)) {
                            // values by value, a list's pointers: inside the
                            // container's own read_elements by the calls'
                            // code, as the typed reader's frames read them
                            WithinCalls w(_within);
                            return _sequence(vp, vo, vopt, vj, d) ? 0 : -1;
                        }
                        if (!_open(d)) {
                            return -1;
                        }
                        const size_t n = vj.size();
                        if (vo->in_place) {
                            // a vector's or a deque's pointers: n null ones,
                            // each stored by its index, the count read again
                            // (more() as the typed reader's: a program's
                            // own container's place found again after its
                            // clear and each add; DESIGN 1568)
                            struct Fill {
                                JsonDomReader* self;
                                KeptWay::Place place;
                                const void* p;
                                size_t left;
                                bool program;
                            } fill{this, _way.place(vp), vp, n, adds_run_code(vo)};
                            (void)vo->read_elements(vp, &fill, [](void* c) {
                                auto& x = *static_cast<Fill*>(c);
                                if (x.program) [[unlikely]] {
                                    ++x.self->_ran;   // the container's clear or its last add
                                    x.self->_stays(x.place, x.p);
                                }
                                return x.left-- > 0;
                            }, [](void*, void*) { return true; }, nullptr);
                            push(Elements, vp, vo, &vj, vopt, n, d).program = fill.program;
                            return 1;
                        }
                        tracked_ptr<const void> owner;
                        void* block = vo->stage(n, owner);
                        held.push_back(owner);
                        Frame& f = push(Staged, vp, vo, &vj, vopt, n, d);
                        f.staged = block;
                        f.program = adds_run_code(vo);
                        return 1;
                    }
                    case ValueKind::fixed:
                    case ValueKind::tuple:
                        if (!vj.is_array()) {
                            return _mismatch(vo, vj) ? 0 : -1;
                        }
                        if (vj.size() != vo->fixed_count) {
                            (void)_fail(errc::type_mismatch, "expected an array of " + std::to_string(vo->fixed_count) + " elements");
                            return -1;
                        }
                        if (!_open(d)) {
                            return -1;
                        }
                        push(Fixed, vp, vo, &vj, vo->kind == ValueKind::fixed ? vopt : FieldOptions{}, vo->fixed_count, d);
                        return 1;
                    case ValueKind::map: {
                        if (!vj.is_object()) {
                            return _mismatch(vo, vj) ? 0 : -1;
                        }
                        if (!_open(d)) {
                            return -1;
                        }
                        const json::member* ms = JsonAccess::raw_members(vj);
                        size_t good = vj.size();
                        const bool program = adds_run_code(vo);
                        if (vo->key()->kind != ValueKind::string) {
                            // the first key the key type refuses, each asked
                            // of the map's own reading with a reading of its
                            // value that refuses at once (the map unchanged);
                            // the map's place found again after the keys'
                            // from_text, the program's code (DESIGN 1528)
                            const KeptWay::Place vplace = _way.place(vp);
                            for (size_t i = 0; i < good; ++i) {
                                if (key_refused(vo, vp, ms[i].key.as_string_view())) {
                                    good = i;
                                }
                                if (program) [[unlikely]] {
                                    ++_ran;
                                    vp = _found_again(vplace);
                                }
                            }
                        }
                        tracked_ptr<const void> owner;
                        void* block = vo->stage(vj.size(), owner);
                        held.push_back(owner);
                        Frame& f = push(Entries, vp, vo, &vj, vopt, good, d);
                        f.staged = block;
                        f.program = program;
                        return 1;
                    }
                    case ValueKind::variant: {
                        if (!vopt.tag()) {
                            (void)_fail(errc::unsupported_value, "a variant field without tagged()");
                            return -1;
                        }
                        if (!vj.is_object()) {
                            return _mismatch(vo, vj) ? 0 : -1;
                        }
                        std::string_view tag(vopt.tag());
                        auto& tj = vj[tag];
                        if (tj.is_null()) {
                            path.key(tag);
                            (void)_fail(errc::missing_field, "missing field");
                            return -1;
                        }
                        const string name = detail::string_or(tj);
                        const size_t i = tj.is_string() ? vopt.index_of(name.as_string_view()) : vopt.name_count();
                        if (i == vopt.name_count() || i >= vo->alternatives) {
                            path.key(tag);
                            (void)_fail(errc::type_mismatch, "none of the alternatives");
                            return -1;
                        }
                        const ValueOps* ao = nullptr;
                        void* ap = vo->emplace_alternative(vp, i, &ao);
                        if (ao->kind != ValueKind::record) {
                            (void)_fail(errc::unsupported_value, "a variant's alternative with no describe()");
                            return -1;
                        }
                        _way.pass(KeptWay::Alternative, vp, ap, vo, i);
                        return record(ap, ao, vopt.tag());
                    }
                    default:
                        return _scalar(vp, vo, vopt, vj) ? 0 : -1;
                }
            };
            // a value read whole lets go of what it held at once, one that
            // failed leaves it to the walk's end
            auto start = [&](void* vp, const ValueOps* vo, FieldOptions vopt, const json* vjp, uint32_t d) -> int {
                const int r = start_value(vp, vo, vopt, vjp, d);
                if (r == 0) {
                    for (; pending; --pending) {
                        held.pop_back();
                    }
                }
                return r;
            };
            int s = start(p, ops, opt, &j, depth);
            while (s >= 0 && !frames.empty()) {
                Frame& f = frames.top();
                f.child = false;
                resume(f);
                if (f.next == f.n) {
                    // the frame's value whole
                    switch (f.kind) {
                        case Fields: {
                            const MapperTable& list = *f.t;
                            for (size_t k = 0; k < list.size(); ++k) {
                                if (!seen[f.base + k] && (list[k].flags & Required) && !(list[k].flags & NoSet)) {
                                    path.key(list[k].name);
                                    (void)_fail(errc::missing_field, "missing field");
                                    s = -1;
                                    break;
                                }
                            }
                            seen.resize(f.base);
                            break;
                        }
                        case Elements:
                            if (f.ops->count(f.p) != f.n) [[unlikely]] {
                                (void)_fail(errc::unsupported_value, CountChangedWords);
                                s = -1;
                            }
                            break;
                        case Staged:
                            if (f.ops->take_checked) [[unlikely]] {
                                // a program's own container: its clear, each
                                // add and a container built apart its code,
                                // the place found again after each (DESIGN 1564)
                                struct Look {
                                    JsonDomReader* self;
                                    Frame* f;
                                } look{this, &f};
                                (void)f.ops->take_checked(f.p, f.staged, f.n, &look, [](void* c) {
                                    auto& x = *static_cast<Look*>(c);
                                    ++x.self->_ran;
                                    x.self->_stays(x.f->place, x.f->p);   // gone: std::logic_error
                                    x.f->ran = x.self->_ran;
                                    return true;
                                });
                            } else {
                                f.ops->take(f.p, f.staged, f.n);   // the library's or std's container: its adds run none of the program's code but an element's comparison or hash (core's limit)
                            }
                            held.pop_back();
                            if (f.program) {
                                ++_ran;   // its add or its comparison, the program's code
                            }
                            break;
                        case Entries: {
                            if (f.n < f.j->size()) {
                                path.key(JsonAccess::raw_members(*f.j)[f.n].key.as_string_view());
                                (void)_fail(errc::type_mismatch, "not a key of the map's type");
                                s = -1;
                                break;
                            }
                            // as json::parse's frames: the map found where core
                            // holds it at each call of the key callback after a
                            // key whose making or putting runs the program's
                            // code, and before core's assignment (DESIGN 1528)
                            struct Keys {
                                const json::member* ms;
                                size_t n;
                                size_t i;
                                JsonDomReader* self;
                                Frame* f;
                            } keys{JsonAccess::raw_members(*f.j), f.n, 0, this, &f};
                            const EntryStatus st = f.ops->take_entries(f.p, &keys, [](void* c, std::string_view& k) {
                                auto& x = *static_cast<Keys*>(c);
                                if ((x.i || !x.f->ops->own_iteration) && x.f->program) [[unlikely]] {
                                    // the last key's from_text, its put; before the
                                    // first, a program's own map's default
                                    // constructor: the program's code. Gone, it
                                    // throws (DESIGN 1562, 1564)
                                    ++x.self->_ran;
                                    x.self->_stays(x.f->place, x.f->p);
                                    x.f->ran = x.self->_ran;
                                }
                                if (x.i == x.n) {
                                    return false;
                                }
                                k = x.ms[x.i++].key.as_string_view();
                                return true;
                            }, f.staged);
                            (void)st;   // every key read before (a refused one found above)
                            held.pop_back();
                            if (f.program) {
                                ++_ran;   // after the last key's ask: a program's map's own assignment
                            }
                            break;
                        }
                        case Fixed:
                            break;
                        case Commit:
                            // the value read: its constraint, its setter given
                            // it, its views taken back, as the calls end it
                            if (f.check) {
                                std::string why;
                                bool ran = false;
                                const bool holds = constraint_holds(*f.opt.list, *FieldAccess::constraint(*f.opt.list, *f.opt.info), f.staged, f.ops, why, ran);
                                if (ran) [[unlikely]] {
                                    ++_ran;     // its to_text or its count, the program's code (DESIGN 1543)
                                    resume(f);  // the object the setter is given found again
                                }
                                if (!holds) {
                                    (void)_fail(errc::invalid_value, why);
                                    s = -1;
                                    break;
                                }
                            }
                            if (f.a) {
                                std::string refused;
                                ++_ran;   // the setter, the program's code
                                if (f.a->set_from(f.a->set_fn, f.p, f.staged, &refused) == SetRefused) {
                                    (void)_fail(errc::invalid_value, refused.empty() ? std::string("the value was refused") : refused);
                                    if (f.rep) {
                                        path.key(f.rep->key.as_string_view());
                                    }
                                    s = -1;
                                    break;
                                }
                            }
                            if (f.made) {
                                held.pop_back();
                                f.made = false;
                            }
                            for (; f.views; --f.views) {
                                views.pop();
                            }
                            break;
                    }
                    if (s < 0) {
                        break;
                    }
                    for (; f.holds; --f.holds) {
                        held.pop_back();
                    }
                    frames.pop();
                    continue;
                }
                const size_t i = f.next++;
                f.at = i;
                switch (f.kind) {
                    case Fields: {
                        const json::member& m = JsonAccess::raw_members(*f.j)[i];
                        const std::string_view k = m.key.as_string_view();
                        const MapperTable& list = *f.t;
                        const uint32_t x = list.find_from(f.find, k);
                        if (x < list.count && !(list[x].flags & NoSet)) {
                            f.find = x + 1;
                            seen[f.base + x] = 1;
                            const MapperEntry& e = list[x];
                            f.child = true;
                            if (!(e.flags & (SetsThrough | Viewed)) && !e.constraint) [[likely]] {
                                s = start(e.at(f.p), e.ops, FieldOptions{&list, &e}, &m.value, f.depth + 1);
                            } else {
                                // through its setter, view or constraint: its
                                // Commit under its value's frames
                                void* vp = nullptr;
                                const ValueOps* vo = nullptr;
                                if (commit(f.p, list, e, vp, vo, nullptr)) {
                                    frames.top().depth = f.depth + 1;
                                    s = start(vp, vo, FieldOptions{&list, &e}, &m.value, f.depth + 1);
                                } else if (!_entry(f.p, list, e, m.value, f.depth)) {
                                    s = -1;
                                }
                            }
                        } else if (!(f.tag && k == std::string_view(f.tag)) && options && options->reject_unknown_fields) {
                            (void)_unknown_field(k);
                            s = -1;
                        }
                        break;
                    }
                    case Elements: {
                        f.child = true;
                        if (f.ops->count(f.p) != f.n) [[unlikely]] {
                            (void)_fail(errc::unsupported_value, CountChangedWords);
                            s = -1;
                            break;
                        }
                        if (f.program) [[unlikely]] {
                            ++_ran;   // its count, the program's code
                            resume(f);
                        }
                        const ValueOps* eo = nullptr;
                        s = start(const_cast<void*>(f.ops->element_of(f.p, i, &eo)), f.ops->inner(), f.opt, &(*f.j)[i], f.depth + 1);
                        break;
                    }
                    case Staged: {
                        f.child = true;
                        void* ep = static_cast<char*>(f.staged) + i * f.ops->stage_stride;
                        _way.anchor(ep);   // in the block the walk holds
                        s = start(ep, f.ops->inner(), f.opt, &(*f.j)[i], f.depth + 1);
                        break;
                    }
                    case Fixed: {
                        const ValueOps* eo = nullptr;
                        void* ep = f.ops->element(f.p, i, &eo);
                        f.child = true;
                        s = start(ep, eo, f.opt, &(*f.j)[i], f.depth + 1);
                        break;
                    }
                    case Entries: {
                        f.child = true;
                        void* ep = static_cast<char*>(f.staged) + i * f.ops->stage_stride;
                        _way.anchor(ep);   // in the block the walk holds
                        s = start(ep, f.ops->inner(), f.opt, &JsonAccess::raw_members(*f.j)[i].value, f.depth + 1);
                        break;
                    }
                    case Commit:
                        break;   // never: a Commit has no elements (next == n)
                }
            }
            if (s >= 0) {
                return true;
            }
            for (size_t k = frames.size(); k-- > 0;) {
                Frame& f = frames.at(k);
                if (f.kind == Commit) {
                    // its views taken back, as the calls' scopes take them;
                    // a representation's key on the path of its value
                    for (; f.views; --f.views) {
                        views.pop();
                    }
                    if (f.child && f.rep) {
                        path.key(f.rep->key.as_string_view());
                    }
                    continue;
                }
                if (!f.child) {
                    continue;
                }
                if (f.kind == Fields || f.kind == Entries) {
                    path.key(JsonAccess::raw_members(*f.j)[f.at].key.as_string_view());
                } else {
                    path.index(f.at);
                }
            }
            return false;
        }

        SGCL_NOINLINE bool JsonDomReader::_scalar(void* p, const ValueOps* ops, const FieldOptions& opt, const json& j) {
            switch (ops->kind) {
                case ValueKind::boolean:
                    if (opt.as_string()) {
                        const string s = detail::string_or(j);
                        if (!j.is_string() || (s.as_string_view() != "true" && s.as_string_view() != "false")) {
                            return _fail(errc::type_mismatch, "expected \"true\" or \"false\"");
                        }
                        ops->set_bool(p, s.as_string_view() == "true");
                        return true;
                    }
                    if (j.type() != json::kind::boolean) {
                        return _mismatch(ops, j);
                    }
                    ops->set_bool(p, j.as_bool(false));
                    return true;
                case ValueKind::enumeration:
                    if (opt.name_count()) {
                        if (!j.is_string()) {
                            return _mismatch(ops, j);
                        }
                        auto s = j.as_string();
                        size_t i = opt.index_of(s.as_string_view());
                        if (i == opt.name_count() || !ops->set_int(p, int64_t(i))) {
                            return _fail(errc::type_mismatch, "\"" + std::string(s.as_string_view().substr(0, 40)) + "\" is none of the field's names");
                        }
                        return true;
                    }
                    [[fallthrough]];
                case ValueKind::signed_integer:
                case ValueKind::unsigned_integer:
                case ValueKind::floating: {
                    // the literal as a view: of the json's own string,
                    // of its number's text, or of a number written on
                    // the stack; no allocation for a field
                    char room[NumberTextSize];
                    std::string_view lit;
                    string text;
                    if (opt.as_string()) {
                        if (!j.is_string()) {
                            return _mismatch(ops, j);
                        }
                        text = j.as_string();
                        lit = text.as_string_view();
                    } else {
                        if (!j.is_number()) {
                            return _mismatch(ops, j);
                        }
                        lit = JsonAccess::number_literal(j, room);
                    }
                    switch (ops->set_literal(p, lit)) {
                        case 0:
                            return true;
                        case 1:
                            return _fail(errc::type_mismatch, "expected " + std::string(ops->name) + ", found " + std::string(lit.substr(0, 40)));
                        default:
                            return _fail(errc::out_of_range, "the number " + std::string(lit.substr(0, 40)) + " is out of the field's range");
                    }
                }
                case ValueKind::string:
                case ValueKind::text: {
                    if (!j.is_string()) {
                        return _mismatch(ops, j);
                    }
                    auto s = j.as_string();
                    if (ops->kind == ValueKind::text) {
                        ++_ran;   // its from_text, the program's code
                    }
                    if (!ops->set_text(p, s.as_string_view())) {
                        return _fail(errc::type_mismatch, "\"" + std::string(s.as_string_view().substr(0, 40)) + "\" is not a valid value of the field");
                    }
                    return true;
                }
                case ValueKind::json:
                case ValueKind::custom_json:
                    if (ops->kind == ValueKind::custom_json) {
                        ++_ran;   // its from_json, the program's code
                    }
                    if (!ops->from_json(p, j)) {
                        return _fail(errc::type_mismatch, "the value is not one the field's from_json takes");
                    }
                    return true;
                default:
                    break;
            }
            return _mismatch(ops, j);
        }

        SGCL_NOINLINE bool JsonDomReader::_sequence(void* p, const ValueOps* ops, const FieldOptions& opt, const json& j, uint32_t depth) {
            if (!j.is_array()) {
                return _mismatch(ops, j);
            }
            if (!_open(depth)) {
                return false;
            }
            // core writes into the container after each element and at the
            // end: its place found again first where the program's code ran
            // (as the typed reader's, DESIGN 1528)
            struct Ctx {
                JsonDomReader* self;
                const ValueOps* inner;
                const FieldOptions* opt;
                const json* array;
                uint32_t depth;
                size_t index;
                void* container;
                KeptWay::Place here;
                uint32_t seen;
                bool program;
                bool anchored;
            } ctx{this, ops->inner(), &opt, &j, depth + 1, 0, p, _way.place(p), _ran, adds_run_code(ops), !runs_no_code(ops->inner(), views)};
            return ops->read_elements(p, &ctx, [](void* c) -> bool {
                auto& x = *static_cast<Ctx*>(c);
                JsonDomReader& self = *x.self;
                if (x.program) {
                    ++self._ran;
                }
                if (self._ran != x.seen) [[unlikely]] {
                    self._stays(x.here, x.container);
                    x.seen = self._ran;
                }
                return x.index < x.array->size();
            }, [](void* c, void* v) -> bool {
                auto& x = *static_cast<Ctx*>(c);
                JsonDomReader& self = *x.self;
                if (x.anchored) {
                    self._way.anchor(v);
                }
                if (!self.value(v, x.inner, *x.opt, (*x.array)[x.index], x.depth)) {
                    self.path.index(x.index);
                    return false;
                }
                self._way.back_to(x.here.links);
                if (self._ran != x.seen) [[unlikely]] {
                    self._stays(x.here, x.container);
                    x.seen = self._ran;
                }
                ++x.index;
                return true;
            }, ctx.program ? +[](void* c) -> bool {
                // core's test after the program's code no more() follows (its
                // container built apart or gathered; DESIGN 1568)
                auto& x = *static_cast<Ctx*>(c);
                JsonDomReader& self = *x.self;
                ++self._ran;
                self._stays(x.here, x.container);
                x.seen = self._ran;
                return true;
            } : nullptr);
        }

        SGCL_NOINLINE bool JsonDomReader::_fixed(void* p, const ValueOps* ops, const FieldOptions& opt, const json& j, uint32_t depth) {
            if (!j.is_array()) {
                return _mismatch(ops, j);
            }
            if (j.size() != ops->fixed_count) {
                return _fail(errc::type_mismatch, "expected an array of " + std::to_string(ops->fixed_count) + " elements");
            }
            if (!_open(depth)) {
                return false;
            }
            const KeptWay::Place here = _way.place(p);
            uint32_t seen = _ran;
            for (size_t i = 0; i < ops->fixed_count; ++i) {
                if (_ran != seen) [[unlikely]] {
                    p = _found_again(here);
                    seen = _ran;
                } else {
                    _way.back_to(here.links);
                }
                const ValueOps* eo = nullptr;
                void* ep = ops->element(p, i, &eo);
                // rules-lint: ok calls for the first CallLevels (32) levels, _by_frames below them: 9.9 KB of a 128 KB stack at 512 levels (EncodingRecursionRows.JsonTypedWalksAtTheirLimitOnASmallStack)
                if (!value(ep, eo, ops->kind == ValueKind::fixed ? opt : FieldOptions{}, j[i], depth + 1)) {
                    path.index(i);
                    return false;
                }
            }
            return true;
        }

        SGCL_NOINLINE bool JsonDomReader::_map(void* p, const ValueOps* ops, const FieldOptions& opt, const json& j, uint32_t depth) {
            if (!j.is_object()) {
                return _mismatch(ops, j);
            }
            if (!_open(depth)) {
                return false;
            }
            struct Ctx {
                JsonDomReader* self;
                const ValueOps* inner;
                const FieldOptions* opt;
                const json* object;
                uint32_t depth;
                size_t index;
                void* container;
                KeptWay::Place here;
                uint32_t seen;
                bool program;
                bool anchored;
                bool key_code;
            } ctx{this, ops->inner(), &opt, &j, depth + 1, 0, p, _way.place(p), _ran, adds_run_code(ops), !runs_no_code(ops->inner(), views), key_runs_code(ops->key())};
            auto status = ops->read_entries(p, &ctx, [](void* c, std::string_view& k) -> bool {
                auto& x = *static_cast<Ctx*>(c);
                JsonDomReader& self = *x.self;
                if (x.program) {
                    ++self._ran;
                }
                if (self._ran != x.seen) [[unlikely]] {
                    self._stays(x.here, x.container);
                    x.seen = self._ran;
                }
                if (x.index == x.object->size()) {
                    return false;
                }
                k = JsonAccess::raw_members(*x.object)[x.index].key.as_string_view();
                return true;
            }, [](void* c, void* v) -> bool {
                auto& x = *static_cast<Ctx*>(c);
                JsonDomReader& self = *x.self;
                auto& m = JsonAccess::raw_members(*x.object)[x.index];
                if (x.key_code) {
                    ++self._ran;   // the key's from_text, before this value
                }
                if (x.anchored) {
                    self._way.anchor(v);
                }
                if (!self.value(v, x.inner, *x.opt, m.value, x.depth)) {
                    self.path.key(m.key.as_string_view());
                    return false;
                }
                self._way.back_to(x.here.links);
                if (self._ran != x.seen) [[unlikely]] {
                    self._stays(x.here, x.container);
                    x.seen = self._ran;
                }
                ++x.index;
                return true;
            });
            if (status == EntryStatus::bad_key) {
                path.key(JsonAccess::raw_members(j)[ctx.index].key.as_string_view());
                return _fail(errc::type_mismatch, "not a key of the map's type");
            }
            return status == EntryStatus::done;
        }

        SGCL_NOINLINE bool JsonDomReader::_variant(void* p, const ValueOps* ops, const FieldOptions& opt, const json& j, uint32_t depth) {
            if (!opt.tag()) {
                return _fail(errc::unsupported_value, "a variant field without tagged()");
            }
            if (!j.is_object()) {
                return _mismatch(ops, j);
            }
            std::string_view tag(opt.tag());
            auto& t = j[tag];
            if (t.is_null()) {
                path.key(tag);
                return _fail(errc::missing_field, "missing field");
            }
            const string name = detail::string_or(t);
            size_t i = t.is_string() ? opt.index_of(name.as_string_view()) : opt.name_count();
            if (i == opt.name_count() || i >= ops->alternatives) {
                path.key(tag);
                return _fail(errc::type_mismatch, "none of the alternatives");
            }
            const ValueOps* ao = nullptr;
            void* ap = ops->emplace_alternative(p, i, &ao);
            if (ao->kind != ValueKind::record) {
                return _fail(errc::unsupported_value, "a variant's alternative with no describe()");
            }
            _way.pass(KeptWay::Alternative, p, ap, ops, i);
            return _record(ap, ao, j, depth, tag);
        }

        SGCL_NOINLINE void* JsonDomReader::_found_again(const KeptWay::Place& here) {
            const void* q = _way.again(here);
            if (!q) {
                read_gone();
            }
            return const_cast<void*>(q);
        }

        SGCL_NOINLINE void JsonDomReader::_stays(const KeptWay::Place& here, const void* p) {
            if (_way.again(here) != p) {
                read_gone();
            }
        }

        SGCL_NOINLINE bool JsonDomReader::_fail(errc code, std::string detail) noexcept {
            if (!failure) {
                failure = error(code, 0, string(detail));
            }
            return false;
        }

        bool JsonDomReader::_record(void* p, const ValueOps* ops, const json& j, uint32_t depth, std::string_view ignore, const MapperTable* given) {
            if (!_open(depth)) {
                return false;
            }
            // the record's place, found again before a member where the
            // program's code ran since (DESIGN 1528)
            const KeptWay::Place here = _way.place(p);
            uint32_t ran = _ran;
            if (ops->per_object && !given) {
                ++_ran;   // its describe, the program's code
            }
            const MapperTable* t = given ? given : record_table(p, ops, views, _frames, depth);
            if (!t) {
                return _fail(errc::unsupported_value, no_view_message(ops));
            }
            const MapperTable& list = *t;
            std::vector<bool> seen(list.size(), false);
            uint32_t next = 0;
            for (auto& m : j.members()) {
                auto k = m.key.as_string_view();
                const uint32_t f = list.find_from(next, k);
                if (f < list.count && !(list[f].flags & NoSet)) {
                    next = f + 1;
                    seen[f] = true;
                    if (_ran != ran) [[unlikely]] {
                        p = _found_again(here);
                        ran = _ran;
                    } else {
                        _way.back_to(here.links);
                    }
                    const MapperEntry& e = list[f];
                    if (!(e.flags & (SetsThrough | Viewed)) && !e.constraint) [[likely]] {
                        FieldOptions fo{&list, &e};
                        // rules-lint: ok calls for the first CallLevels (32) levels, _by_frames below them: 9.9 KB of a 128 KB stack at 512 levels (EncodingRecursionRows.JsonTypedWalksAtTheirLimitOnASmallStack)
                        if (!value(e.at(p), e.ops, fo, m.value, depth + 1)) {
                            path.key(k);
                            return false;
                        }
                    } else if (!_entry(p, list, e, m.value, depth)) {
                        path.key(k);
                        return false;
                    }
                } else if (!(ignore.data() != nullptr && k == ignore) && options && options->reject_unknown_fields) {   // {}: no tag
                    return _unknown_field(k);
                }
            }
            for (size_t f = 0; f < list.size(); ++f) {
                if (!seen[f] && (list[f].flags & Required) && !(list[f].flags & NoSet)) {
                    path.key(list[f].name);
                    return _fail(errc::missing_field, "missing field");
                }
            }
            return true;
        }

        SGCL_NOINLINE bool JsonDomReader::_entry(void* p, const MapperTable& list, const MapperEntry& e, const json& v, uint32_t depth) {
            ViewScope scope(views, list, e);
            const FieldOptions fo{&list, &e};
            std::string refused;
            const KeptWay::Place here = _way.place(p);
            const uint32_t seen = _ran;
            auto fill = [&](void* x, const ValueOps* o) -> bool {
                if (!value(x, o, fo, v, depth + 1)) {
                    return false;
                }
                if (_ran != seen) [[unlikely]] {
                    _stays(here, p);   // the object its setter is given, the member a constraint reads
                }
                if (e.constraint) [[unlikely]] {
                    // min, max, length, pattern, one_of: once the field is
                    // read, before a setter is given it, as parse<T> checks
                    // it; the program's code it calls (a to_text, a count)
                    // followed by the object asked again (DESIGN 1543)
                    std::string why;
                    bool ran = false;
                    const bool holds = constraint_holds(list, *FieldAccess::constraint(list, e), x, o, why, ran);
                    if (ran) [[unlikely]] {
                        ++_ran;
                        _stays(here, p);
                    }
                    if (!holds) {
                        return _fail(errc::invalid_value, why);
                    }
                }
                return true;
            };
            const int s = fill_entry(list, e, p, fill, refused);
            if (e.flags & SetsThrough) {
                ++_ran;   // the setter
            }
            if (s == SetRefused) {
                return _fail(errc::invalid_value, refused.empty() ? std::string("the value was refused") : refused);
            }
            return s == SetDone;
        }

        SGCL_NOINLINE bool JsonDomReader::_viewed(void* p, const ValueOps* ops, const MapperTable* t, const FieldOptions& opt, const json& j, uint32_t depth) {
            const bool object = j.is_object();
            if (value_form_takes_json(*t) || (t->value_form && t->value_form->set && (!object || !t->count))) {
                ViewScope plain(views, ops);
                std::string refused;
                const KeptWay::Place here = _way.place(p);
                const uint32_t seen = _ran;
                auto fill = [&](void* v, const ValueOps* o) -> bool {
                    if (!value(v, o, opt, j, depth)) {
                        return false;
                    }
                    if (_ran != seen) [[unlikely]] {
                        _stays(here, p);
                    }
                    return true;
                };
                const int s = fill_value_form(*t->value_form, p, fill, refused);
                ++_ran;   // the value form's setter
                if (s == SetRefused) {
                    return _fail(errc::invalid_value, refused.empty() ? std::string("the value was refused") : refused);
                }
                return s == SetDone;
            }
            if (ops->kind == ValueKind::record) {
                if (!object) {
                    return _mismatch(ops, j);
                }
                return _record(p, ops, j, depth, {});
            }
            ViewScope plain(views, ops);
            if (!object || !t->count) {
                // rules-lint: ok calls for the first CallLevels (32) levels, _by_frames below them: 9.9 KB of a 128 KB stack at 512 levels (EncodingRecursionRows.JsonTypedWalksAtTheirLimitOnASmallStack)
                return value(p, ops, opt, j, depth);
            }
            if (entries_kind(ops)) {
                // a pair, a tuple, a container: an object read as a record of
                // the view's entries, the type plain below (DESIGN 1528)
                return _record(p, ops, j, depth, {}, t);
            }
            // a representation: an object of exactly one key
            if (j.size() != 1) {
                std::string got;
                for (auto& m : j.members()) {
                    got += got.empty() ? "" : ", ";
                    got += std::string(m.key.as_string_view().substr(0, 40));
                }
                return _fail(errc::type_mismatch, "one representation expected, got " + (got.empty() ? std::string("none") : got));
            }
            const auto& m = JsonAccess::raw_members(j)[0];
            const uint32_t f = t->find(m.key.as_string_view());
            if (f == t->count || (t->entries[f].flags & NoSet)) {
                return _fail(errc::unknown_field, "\"" + std::string(m.key.as_string_view().substr(0, 40)) + "\" is none of the representations");
            }
            const MapperEntry& e = t->entries[f];
            const FieldOptions fo{t, &e};
            std::string refused;
            const KeptWay::Place here = _way.place(p);
            const uint32_t seen = _ran;
            auto fill = [&](void* v, const ValueOps* o) -> bool {
                if (!value(v, o, fo, m.value, depth + 1)) {
                    return false;
                }
                if (_ran != seen) [[unlikely]] {
                    _stays(here, p);
                }
                return true;
            };
            const int s = fill_entry(*t, e, p, fill, refused);
            if (e.flags & SetsThrough) {
                ++_ran;
            }
            if (s != SetDone) {
                path.key(m.key.as_string_view());
                if (s == SetRefused) {
                    return _fail(errc::invalid_value, refused.empty() ? std::string("the value was refused") : refused);
                }
                return false;
            }
            return true;
        }
    }
}

namespace sgcl::inline v1::encoding {
    namespace detail {
        // never constructed and never written: a zeroed json is null
        constinit const JsonNullBytes json_null_bytes = {};

        JsonPatchDoc::JsonPatchDoc(const json& doc) noexcept
        : _root(make_tracked<Node>()) {
            _root->value = doc;
        }

        bool JsonTypedReader::_mismatch(const ValueOps* ops) noexcept {
            return _c.fail(errc::type_mismatch, _c.p, std::string("expected ") + ops->name + ", found " + found_kind(_c.p, _c.end));
        }

        SGCL_NOINLINE bool JsonTypedWriter::_fail(errc code, std::string detail) noexcept {
            _out.fail(code, std::move(detail));
            return false;
        }

        SGCL_NOINLINE bool JsonDomReader::_mismatch(const ValueOps* ops, const json& j) noexcept {
            static constexpr const char* Kinds[] = {"null", "a boolean", "a number", "a string", "an array", "an object"};
            return _fail(errc::type_mismatch, std::string("expected ") + ops->name + ", found " + Kinds[size_t(j.type())]);
        }

        SGCL_NOINLINE bool JsonDomReader::_unknown_field(std::string_view k) noexcept {
            path.key(k);
            return _fail(errc::unknown_field, "unknown field \"" + std::string(k) + "\"");
        }

    }
}

namespace sgcl::inline v1::encoding {
    auto json::builder::build() noexcept -> json {
        json out;
        if (_mode == Mode::object) {
            detail::JsonAccess::distinct(_members, 0, true);
            out = detail::JsonAccess::object_of(_members.data(), _members.size());
        } else {
            out = detail::JsonAccess::array_of(_elements.data(), _elements.size());
        }
        _empty();
        return out;
    }

    namespace detail {
        auto JsonReaderState::_step() noexcept -> Step {
            if (_error) {
                return Step::failed;
            }
            for (;;) {
                if (_pending != Pending::none) {
                    return _resume();
                }
                size_t i = size_t(detail::skip_space(_d + _pos, _d + _n) - _d);
                _pos = i;
                if (i == _n) {
                    if (!_eof) {
                        return Step::more;
                    }
                    if (_expect == Expect::top) {
                        _let_go_room();   // the work done: the working blocks given back (RULES 3.6 e)
                        return Step::end;
                    }
                    return _fail(errc::unexpected_end, i, "unexpected end of input, expected " + _expected());
                }
                char c = _d[i];
                switch (_expect) {
                    case Expect::after_value: {
                        bool object = _stack.back();
                        if (c == ',') {
                            ++_pos;
                            _expect = object ? Expect::key : Expect::value;
                            continue;
                        }
                        if (c == (object ? '}' : ']')) {
                            return _close(object);
                        }
                        return _fail(errc::syntax, i, "invalid character " + detail::quoted_byte(uint8_t(c)) + (object ? " after an object member, expected ',' or '}'" : " after an array element, expected ',' or ']'"));
                    }
                    case Expect::colon:
                        if (c == ':') {
                            ++_pos;
                            _expect = Expect::value;
                            continue;
                        }
                        return _fail(errc::syntax, i, "invalid character " + detail::quoted_byte(uint8_t(c)) + " after an object key, expected ':'");
                    case Expect::first_key:
                        if (c == '}') {
                            return _close(true);
                        }
                        [[fallthrough]];
                    case Expect::key:
                        if (c != '"') {
                            return _fail(errc::syntax, i, "invalid character " + detail::quoted_byte(uint8_t(c)) + " where a key was expected");
                        }
                        _begin(Pending::key);
                        continue;
                    case Expect::first_value:
                        if (c == ']') {
                            return _close(false);
                        }
                        [[fallthrough]];
                    case Expect::value:
                    case Expect::top:
                        switch (c) {
                            case '{':
                            case '[': {
                                if (_stack.size() >= _options.max_depth) {
                                    return _fail(errc::depth_limit, i, "nesting deeper than " + std::to_string(_options.max_depth));
                                }
                                bool object = c == '{';
                                _stack.push_back(object);
                                if (object && !_options.allow_duplicate_keys) {
                                    _keys.open();
                                }
                                _expect = object ? Expect::first_key : Expect::first_value;
                                _token(object ? token::kind::begin_object : token::kind::begin_array, i, 1);
                                ++_pos;
                                return Step::token;
                            }
                            case '"':
                                _begin(Pending::string);
                                continue;
                            case 't':
                            case 'f':
                            case 'n':
                                _begin(Pending::word);
                                continue;
                            default:
                                if (c == '-' || detail::is_digit(c)) {
                                    _begin(Pending::number);
                                    continue;
                                }
                                return _fail(errc::syntax, i, "invalid character " + detail::quoted_byte(uint8_t(c)) + " where a value was expected");
                        }
                }
            }
        }

        auto JsonReaderState::_expected() const noexcept -> std::string {
            switch (_expect) {
                case Expect::after_value: return _stack.back() ? "',' or '}'" : "',' or ']'";
                case Expect::colon: return "':'";
                case Expect::first_key: return "a key or '}'";
                case Expect::key: return "a key";
                case Expect::first_value: return "a value or ']'";
                default: return "a value";
            }
        }

        auto JsonReaderState::_close(bool object) noexcept -> Step {
            _token(object ? token::kind::end_object : token::kind::end_array, _pos, 1);
            ++_pos;
            _stack.pop_back();
            if (object && !_options.allow_duplicate_keys) {
                _keys.close();
            }
            if (_stack.empty()) [[unlikely]] {
                // a value ended, an array's too, whose objects' keys stay in
                // the blocks until here: their room past the keep given back
                // (RULES 3.6 e)
                _keys.clear_keeping(sgcl::detail::BufferKeep);
            }
            _value_done();
            return Step::token;
        }

        auto JsonReaderState::_resume() noexcept -> Step {
            const char* end = _d + _n;
            switch (_pending) {
                case Pending::string:
                case Pending::key: {
                    const char* start = _d + _pos + 1;
                    const char* p = _d + _tok_pos;
                    errc code = errc::syntax;
                    auto s = detail::scan_string(start, p, end, _eof, _sscan, _scratch, _options.allow_invalid_utf8, code);
                    _tok_pos = size_t(p - _d);
                    if (s == detail::ScanStatus::more) {
                        return Step::more;
                    }
                    if (s == detail::ScanStatus::failed) {
                        _pending = Pending::none;
                        return _fail_string(code, _tok_pos);
                    }
                    bool key = _pending == Pending::key;
                    _pending = Pending::none;
                    size_t from = _pos + 1;
                    size_t n = _tok_pos - 1 - from;
                    if (_sscan.decoded) {
                        _token(key ? token::kind::key : token::kind::string, 0, _scratch.size(), true);
                    } else {
                        _token(key ? token::kind::key : token::kind::string, from, n);
                    }
                    if (key && !_options.allow_duplicate_keys) {
                        std::string_view k = _sscan.decoded ? std::string_view(_scratch.data(), _scratch.size()) : std::string_view(_d + from, n);
                        if (!_keys.insert(k)) {
                            return _fail(errc::duplicate_key, _pos, "duplicate key \"" + std::string(k) + "\"");
                        }
                        if (!_keys_bounded()) {
                            return _fail(errc::out_of_range, _pos, _keys_too_many());
                        }
                    }
                    _pos = _tok_pos;
                    if (key) {
                        _expect = Expect::colon;
                    } else {
                        _value_done();
                    }
                    return Step::token;
                }
                case Pending::number: {
                    const char* p = _d + _tok_pos;
                    auto s = detail::scan_number(p, end, _eof, _nstate, _plain);
                    _tok_pos = size_t(p - _d);
                    if (s == detail::ScanStatus::more) {
                        return Step::more;
                    }
                    _pending = Pending::none;
                    if (s == detail::ScanStatus::failed) {
                        if (p == end) {
                            return _fail(errc::unexpected_end, _tok_pos, "unexpected end of input inside a number");
                        }
                        return _fail(errc::syntax, _tok_pos, "invalid character " + detail::quoted_byte(uint8_t(*p)) + " in a number");
                    }
                    _token(token::kind::number, _pos, _tok_pos - _pos);
                    _pos = _tok_pos;
                    _value_done();
                    return Step::token;
                }
                case Pending::word: {
                    char c = _d[_pos];
                    std::string_view word = c == 't' ? "true" : c == 'f' ? "false" : "null";
                    const char* p = _d + _pos;
                    auto s = detail::scan_word(p, end, _eof, word);
                    if (s == detail::ScanStatus::more) {
                        return Step::more;
                    }
                    _pending = Pending::none;
                    size_t at = size_t(p - _d);
                    if (s == detail::ScanStatus::failed) {
                        if (p == end) {
                            return _fail(errc::unexpected_end, at, "unexpected end of input inside the literal " + std::string(word));
                        }
                        return _fail(errc::syntax, at, "invalid character " + detail::quoted_byte(uint8_t(*p)) + " in the literal " + std::string(word));
                    }
                    _token(c == 'n' ? token::kind::null : token::kind::boolean, _pos, word.size());
                    _pos = at;
                    _value_done();
                    return Step::token;
                }
                default:
                    return Step::failed;
            }
        }

        auto JsonReaderState::_fail_string(errc code, size_t at) noexcept -> Step {
            switch (code) {
                case errc::unexpected_end:
                    return _fail(code, at, "unexpected end of input inside a string");
                case errc::invalid_escape:
                    return _fail(code, at, "invalid escape sequence in a string");
                case errc::invalid_utf8:
                    return _fail(code, at, "invalid UTF-8 in a string");
                default:
                    return _fail(code, at, "invalid character " + detail::quoted_byte(uint8_t(_d[at])) + " in a string: a control character must be escaped");
            }
        }

        auto JsonReaderState::_fail(errc code, size_t at, std::string detail) noexcept -> Step {
            _set_error(error(code, _base + at, string(detail)), at);
            return Step::failed;
        }

        auto JsonReaderState::_whole_error(bool read) noexcept -> const error& {
            if (!_error) {
                if (read) {
                    _fail(errc::syntax, _pos, "invalid character " + detail::char_name(_d + _pos, _d + _n) + " after the value");
                } else {
                    _fail(errc::unexpected_end, _pos, "unexpected end of input, expected a value");
                }
            }
            return *_error;
        }

        void JsonReaderState::_set_error(error e, size_t at) noexcept {
            if (_error) {
                return;
            }
            // the work ended: the keys' and the levels' blocks given back (RULES
            // 3.6 e), depth() answering from here what it answered before
            _error_depth = uint32_t(_stack.size());
            _keys.let_go();
            _stack.clear_keeping(0);
            if (_relaxed) [[unlikely]] {
                // the error of the translation, or one of the strict text
                // at its place in the text as written
                _error = _relaxed->failed ? *_relaxed->failed : detail::json_relaxed_error(std::move(e), _relaxed->map, _relaxed->text);
                return;
            }
            auto p = detail::position_of(std::string_view(_d, _n), at);
            uint32_t line = _lines + p.line;
            uint32_t column = p.line == 1 ? _column + p.column : p.column;
            e.set_position(line, column);
            _error = std::move(e);
        }

        auto JsonReaderState::_result(Step s) noexcept -> optional<token> {
            if (s != Step::token) {
                return nullopt;
            }
            if (_text_scratch) {
                if (!_scratch.size()) {
                    return optional<token>(std::in_place, token::Made(), _kind);
                }
                return optional<token>(std::in_place, token::Made(), _kind, _scratch.owner(), _scratch.data(), _scratch.size());
            }
            if (!_text_size) {
                return optional<token>(std::in_place, token::Made(), _kind);
            }
            return optional<token>(std::in_place, token::Made(), _kind, _owner, _d + _text_from, _text_size);
        }

        auto JsonReaderState::_room() noexcept -> slice<byte> {
            if (_pos > 0) {
                auto gone = std::string_view(_d, _pos);
                auto nl = gone.rfind('\n');
                if (nl == std::string_view::npos) {
                    _column += uint32_t(detail::position_of(gone, gone.size()).column - 1);
                } else {
                    _lines += uint32_t(std::count(gone.begin(), gone.end(), '\n'));
                    _column = uint32_t(detail::position_of(gone.substr(nl + 1), gone.size()).column - 1);
                }
                _block.drop_front(_pos);
                _base += _pos;
                _tok_pos -= _pos;
                _ext_pos -= std::min(_ext_pos, _pos);
                _pos = 0;
            }
            if (_block.size() > _options.max_token_size) {   // a token or a value of a stream longer than the bound (the block holds it from its first byte): memory from the network is not unbounded
                _refresh();
                _set_error(error(errc::out_of_range, _base, string("a token longer than options.max_token_size (" + std::to_string(_options.max_token_size) + " bytes)")), 0);
                return slice<byte>();
            }
            if (_block.size() == _block.capacity()) {
                _block.reserve(_block.capacity() + 1);
            }
            _refresh();
            return slice<byte>(_block.owner(), reinterpret_cast<byte*>(_block.data() + _block.size()), _block.capacity() - _block.size());
        }

        void JsonReaderState::_received(const expected<size_t, io::error>& r) noexcept {
            if (_error) {
                return;
            }
            if (!r) {
                _set_error(error(r.error(), _base + _n), _n);
                return;
            }
            if (*r == 0) {
                _eof = true;
            } else {
                _block.resize(_block.size() + *r);
            }
            _refresh();
        }

        auto JsonReaderState::_to_value() noexcept -> Step {
            if (_error) {
                return Step::failed;
            }
            if (_pending != Pending::none) {
                return _fail(errc::syntax, _pos, "a value read in the middle of a token");
            }
            for (;;) {
                size_t i = size_t(detail::skip_space(_d + _pos, _d + _n) - _d);
                _pos = i;
                if (i == _n) {
                    if (!_eof) {
                        return Step::more;
                    }
                    if (_expect == Expect::top) {
                        return Step::end;
                    }
                    return _fail(errc::unexpected_end, i, "unexpected end of input, expected " + _expected());
                }
                char c = _d[i];
                switch (_expect) {
                    case Expect::after_value:
                        if (c == ',') {
                            ++_pos;
                            _expect = _stack.back() ? Expect::key : Expect::value;
                            continue;
                        }
                        return _fail(errc::syntax, i, "invalid character " + detail::quoted_byte(uint8_t(c)) + " where a value was expected");
                    case Expect::colon:
                        if (c == ':') {
                            ++_pos;
                            _expect = Expect::value;
                            continue;
                        }
                        return _fail(errc::syntax, i, "invalid character " + detail::quoted_byte(uint8_t(c)) + " after an object key, expected ':'");
                    case Expect::first_key:
                    case Expect::key:
                        if (c != '"') {
                            return _fail(errc::syntax, i, "invalid character " + detail::quoted_byte(uint8_t(c)) + " where a key was expected");
                        }
                        _ext_started = false;
                        return Step::token;
                    default:
                        if (c == ']' || c == '}') {
                            return _fail(errc::syntax, i, "invalid character " + detail::quoted_byte(uint8_t(c)) + " where a value was expected");
                        }
                        _ext_started = false;
                        return Step::token;
                }
            }
        }

        auto JsonReaderState::_extent() noexcept -> Step {
            namespace text_simd = sgcl::detail::text_simd;
            if (!_ext_started) {
                _ext_started = true;
                char c = _d[_pos];
                _ext_pos = _pos + 1;
                _ext_depth = 0;
                _ext_escape = false;
                _ext_in_string = c == '"';
                _ext_kind = c == '{' || c == '[' ? 2 : c == '"' ? 1 : 0;
                if (_ext_kind == 2) {
                    _ext_depth = 1;
                    if (_stack.size() + 1 > _options.max_depth) {
                        return _fail(errc::depth_limit, _pos, "nesting deeper than " + std::to_string(_options.max_depth));
                    }
                }
            }
            size_t i = _ext_pos;
            if (_ext_kind == 0) {
                while (i < _n) {
                    char c = _d[i];
                    if (detail::is_json_space(c) || c == ',' || c == ']' || c == '}' || c == ':' || c == '[' || c == '{' || c == '"') {
                        break;
                    }
                    ++i;
                }
                if (i == _n && !_eof) {
                    _ext_pos = i;
                    return Step::more;
                }
                _ext_end = i;
                return Step::token;
            }
            while (i < _n) {
                if (_ext_in_string) {
                    if (_ext_escape) {
                        _ext_escape = false;
                        ++i;
                        continue;
                    }
                    const char* q = text_simd::find_first_of(_d + i, _d + _n, text_simd::small_set('"', '\\'));
                    i = size_t(q - _d);
                    if (i == _n) {
                        break;
                    }
                    ++i;
                    if (*q == '\\') {
                        _ext_escape = true;
                        continue;
                    }
                    _ext_in_string = false;
                    if (_ext_kind == 1) {
                        _ext_end = i;
                        return Step::token;
                    }
                    continue;
                }
                // the bytes outside strings that the extent looks at, sixteen a step
                i = size_t(text_simd::find_first_of(_d + i, _d + _n, text_simd::small_set('"', '{', '[', '}', ']')) - _d);
                if (i == _n) {
                    break;
                }
                char c = _d[i++];
                if (c == '"') {
                    _ext_in_string = true;
                } else if (c == '{' || c == '[') {
                    if (_stack.size() + ++_ext_depth > _options.max_depth) {
                        return _fail(errc::depth_limit, i - 1, "nesting deeper than " + std::to_string(_options.max_depth));
                    }
                } else if (c == '}' || c == ']') {
                    if (--_ext_depth == 0) {
                        _ext_end = i;
                        return Step::token;
                    }
                }
            }
            if (_eof) {
                _ext_end = _n;
                return Step::token;
            }
            _ext_pos = i;
            return Step::more;
        }

        optional<json> JsonReaderState::_parse_extent() {
            detail::JsonParser parser(_options);
            bool key = _expect == Expect::key || _expect == Expect::first_key;
            auto r = parser.parse(_d + _pos, _d + _ext_end, _base + _pos, _options.max_depth - uint32_t(_stack.size()));
            if (!r) {
                _set_error(std::move(r.error()), size_t(r.error().offset() - _base));
                return nullopt;
            }
            if (key) {
                const string name = detail::string_or(*r);
                if (!_options.allow_duplicate_keys && !_keys.insert(name.as_string_view())) {
                    _fail(errc::duplicate_key, _pos, "duplicate key \"" + std::string(name.as_string_view()) + "\"");
                    return nullopt;
                }
                if (!_options.allow_duplicate_keys && !_keys_bounded()) {
                    _fail(errc::out_of_range, _pos, _keys_too_many());
                    return nullopt;
                }
                _expect = Expect::colon;
            } else {
                _value_done();
            }
            _pos = _ext_end;
            return std::move(*r);
        }

        auto JsonReaderState::next() -> optional<token> {
            for (;;) {
                Step s = _step();
                if (s == Step::more) {
                    if (!_fill()) {
                        return nullopt;
                    }
                    continue;
                }
                return _result(s);
            }
        }

        auto JsonReaderState::co_next(tracked_ptr<JsonReaderState> keep) noexcept -> async::task<optional<token>> {
            (void)keep;   // the handle's word: the state lives while the task runs
            for (;;) {
                Step s = _step();
                if (s == Step::more) {
                    auto room = _room();
                    _received(co_await _in.async_read(room));
                    if (_error) {
                        co_return nullopt;
                    }
                    continue;
                }
                co_return _result(s);
            }
        }

        bool JsonReaderState::more() {
            for (;;) {
                if (auto m = _more_step()) {
                    return *m;
                }
                if (!_fill()) {
                    return false;
                }
            }
        }

        auto JsonReaderState::co_more(tracked_ptr<JsonReaderState> keep) noexcept -> async::task<bool> {
            (void)keep;   // the handle's word: the state lives while the task runs
            for (;;) {
                if (auto m = _more_step()) {
                    co_return *m;
                }
                auto room = _room();
                _received(co_await _in.async_read(room));
                if (_error) {
                    co_return false;
                }
            }
        }

        optional<json> JsonReaderState::read() {
            for (Step s;;) {
                s = _to_value();
                if (s == Step::more) {
                    if (!_fill()) {
                        return nullopt;
                    }
                    continue;
                }
                if (s != Step::token) {
                    return nullopt;
                }
                break;
            }
            for (;;) {
                Step s = _extent();
                if (s == Step::more) {
                    if (!_fill()) {
                        return nullopt;
                    }
                    continue;
                }
                if (s != Step::token) {
                    return nullopt;
                }
                return _parse_extent();
            }
        }

        async::task<optional<json>> JsonReaderState::co_read(tracked_ptr<JsonReaderState> keep) noexcept {
            (void)keep;   // the handle's word: the state lives while the task runs
            for (;;) {
                Step s = _to_value();
                if (s == Step::more) {
                    auto room = _room();
                    _received(co_await _in.async_read(room));
                    if (_error) {
                        co_return nullopt;
                    }
                    continue;
                }
                if (s != Step::token) {
                    co_return nullopt;
                }
                break;
            }
            for (;;) {
                Step s = _extent();
                if (s == Step::more) {
                    auto room = _room();
                    _received(co_await _in.async_read(room));
                    if (_error) {
                        co_return nullopt;
                    }
                    continue;
                }
                if (s != Step::token) {
                    co_return nullopt;
                }
                co_return _parse_extent();
            }
        }

        bool JsonReaderState::skip() {
            size_t depth = 0;
            bool started = false;
            for (;;) {
                Step s = _step();
                if (s == Step::more) {
                    if (!_fill()) {
                        return false;
                    }
                    continue;
                }
                if (s != Step::token) {
                    return false;
                }
                if (!started) {
                    if (!_skip_start(s, depth)) {
                        return false;
                    }
                    started = true;
                }
                if (_skipped(depth)) {
                    return true;
                }
            }
        }

        auto JsonReaderState::co_skip(tracked_ptr<JsonReaderState> keep) noexcept -> async::task<bool> {
            (void)keep;   // the handle's word: the state lives while the task runs
            size_t depth = 0;
            bool started = false;
            for (;;) {
                Step s = _step();
                if (s == Step::more) {
                    auto room = _room();
                    _received(co_await _in.async_read(room));
                    if (_error) {
                        co_return false;
                    }
                    continue;
                }
                if (s != Step::token) {
                    co_return false;
                }
                if (!started) {
                    if (!_skip_start(s, depth)) {
                        co_return false;
                    }
                    started = true;
                }
                if (_skipped(depth)) {
                    co_return true;
                }
            }
        }

        auto JsonReaderState::_more_step() noexcept -> optional<bool> {
            if (_error) {
                return false;
            }
            size_t i = size_t(detail::skip_space(_d + _pos, _d + _n) - _d);
            _pos = i;
            if (i == _n) {
                if (!_eof) {
                    return nullopt;
                }
                return false;
            }
            if (_stack.empty()) {
                return true;
            }
            return _d[i] != ']' && _d[i] != '}';
        }

        void JsonReaderState::_relax(const string& text) noexcept {
            _relaxed = make_tracked<JsonRelaxedSource>(text, _options);
            if (_relaxed->failed) {
                _error = *_relaxed->failed;
                _text = string();
                return;
            }
            _text = _relaxed->strict;   // shared: the translation was copied once, into the managed string
            _relaxed->strict = string();
        }

    }

    namespace detail {
        // The typed reads' steps (JsonReaderAccess, json.h)
        auto JsonReaderAccess::typed_step(JsonReaderState& s) noexcept -> Typed {
            using Step = JsonReaderState::Step;
            if (!s._typed_value) {
                Step v = s._to_value();
                if (v == Step::more) {
                    return Typed::more;
                }
                if (v != Step::token) {
                    return Typed::stop;
                }
                s._typed_value = true;
            }
            Step e = s._extent();
            if (e == Step::more) {
                return Typed::more;
            }
            s._typed_value = false;
            return e == Step::token ? Typed::ready : Typed::stop;
        }

        slice<byte> JsonReaderAccess::room(JsonReaderState& s) noexcept {
            return s._room();
        }

        bool JsonReaderAccess::received(JsonReaderState& s, const expected<size_t, io::error>& r) noexcept {
            s._received(r);
            return !s._error;
        }

        const io::reader& JsonReaderAccess::source(const JsonReaderState& s) noexcept {
            return s._in;
        }

        bool JsonReaderAccess::typed_done(JsonReaderState& s, const JsonTyped& t) {
            using Expect = JsonReaderState::Expect;
            bool key = s._expect == Expect::key || s._expect == Expect::first_key;
            const JsonExtent e{s._d + s._pos, s._d + s._ext_end, s._base + s._pos, &s._options, s._options.max_depth - uint32_t(s._stack.size())};
            json::error failure;
            if (!t.parse(t.out, e, t.view, failure)) {
                const size_t at = size_t(failure.offset() - s._base);
                s._set_error(std::move(failure), at);
                return false;
            }
            if (key) {
                // a key read as a T is checked for a key given twice, and weighs
                // against max_token_size, as next() and read() check one
                if (!s._options.allow_duplicate_keys) {
                    JsonParser parser(s._options);
                    auto k = parser.parse(s._d + s._pos, s._d + s._ext_end, s._base + s._pos, 1);
                    if (k && k->is_string()) {
                        const string name = k->as_string();
                        if (!s._keys.insert(name.as_string_view())) {
                            s._fail(errc::duplicate_key, s._pos, "duplicate key \"" + std::string(name.as_string_view()) + "\"");
                            return false;
                        }
                        if (!s._keys_bounded()) {
                            s._fail(errc::out_of_range, s._pos, s._keys_too_many());
                            return false;
                        }
                    }
                }
                s._expect = Expect::colon;
            } else {
                s._value_done();
            }
            s._pos = s._ext_end;
            return true;
        }

        bool JsonReaderAccess::read_typed(JsonReaderState& s, const JsonTyped& t) {
            for (;;) {
                Typed step = typed_step(s);
                if (step == Typed::more) {
                    if (!s._fill()) {
                        return false;
                    }
                    continue;
                }
                if (step == Typed::stop) {
                    return false;
                }
                return typed_done(s, t);
            }
        }

        void JsonReaderAccess::report(const JsonReaderState& s, BlockReport& r) noexcept {
            s._stack.report(r);
            s._keys.report(r);
        }

        auto JsonReaderAccess::parse_typed(const io::reader& in, const json::options& o, const JsonTyped& t) -> expected<void, json::error> {
            JsonReaderState r(in, o);   // on this stack: no handle made
            bool v = read_typed(r, t);
            if (v && !r.more() && !r._error) {
                return {};
            }
            return unexpected<json::error>(r._whole_error(v));
        }

        auto JsonReaderAccess::async_parse_typed(io::reader in, json::options o, JsonTyped t) noexcept -> async::task<expected<void, json::error>> {
            JsonReaderState r(in, o);   // in this frame: no handle made
            r.make_counted();   // a task's frame: the collector destroys it (DESIGN 1418)
            bool v = false;
            for (;;) {
                Typed step = typed_step(r);
                if (step == Typed::more) {
                    auto room = r._room();
                    r._received(co_await r._in.async_read(room));
                    if (r._error) {
                        break;
                    }
                    continue;
                }
                if (step == Typed::ready) {
                    v = typed_done(r, t);
                }
                break;
            }
            bool more = v ? co_await r.co_more({}) : false;
            if (v && !more && !r._error) {
                co_return expected<void, json::error>();
            }
            co_return unexpected<json::error>(r._whole_error(v));
        }

        // The state of json::writer: the core its inline writes touch, and
        // the stream, the stage of a task's write and the stream's error
        struct JsonWriterState final : JsonWriterCore {
            JsonWriterState(const io::writer& o, const json::style& s) noexcept
            : JsonWriterCore(s), sink(o) {
                out.make_counted();   // the text and the levels in counted plain memory (TextBlock, ElementBlock; DESIGN 1418)
            }

            optional<io::error> check() noexcept {
                if (error) {
                    return error;
                }
                if (out.failed()) {
                    error = io::error(make_error_code(out.code()), string("json: " + out.detail()));
                    out.let_go_levels();   // a mistake ended the work: the levels given back (RULES 3.6 e; DESIGN 1418, round 3)
                    return error;
                }
                return nullopt;
            }

            // The stream failed for good: what was gathered is let go, and the
            // writing stops as at a mistake, so that nothing more is gathered
            // for a flush that would never write it
            void stop() noexcept {
                out.fail(errc::io, "the stream failed");
                out.text().clear_keeping(0);
                out.let_go_levels();   // the work ended: the levels' block given back too (RULES 3.6 e)
            }

            span<const byte> pending() noexcept {
                auto& t = out.text();
                return span<const byte>(reinterpret_cast<const byte*>(t.data()), t.size());
            }

            // One flush at a time, in order (DESIGN 879): with no task's
            // write in flight, one load of the turn's count and the flush;
            // else the turn waited for, so the text gathered since that
            // write is sent after it, and its failure answered
            expected<void, io::error> flush() {
                if (!turn.idle()) [[unlikely]] {
                    return flush_in_turn();
                }
                return send();
            }

            SGCL_NOINLINE expected<void, io::error> flush_in_turn() {
                if (!turn.enter()) {
                    turn.wait();
                }
                FlushTurn::Held held(turn);
                return send();
            }

            expected<void, io::error> send() {
                if (auto e = check()) {
                    return io::detail::fail(*e);
                }
                if (!out.text().empty()) {
                    auto w = sink.write(pending());
                    if (!w) {
                        error = w.error();
                        stop();
                        return io::detail::fail(w);
                    }
                    out.text().clear_keeping(sgcl::config::io_buffer_size);   // the room past an io block given back (DESIGN 561 (2), 870)
                    out.shrink_keeping(sgcl::config::io_buffer_size);         // and the levels' (DESIGN 879)
                }
                return {};
            }

            // keep: the handle's word, holding the state while the task runs.
            // The turn held for the whole flush, waited for when a write of
            // an earlier task's flush is in flight (DESIGN 879)
            async::task<expected<void, io::error>> co_flush(tracked_ptr<JsonWriterCore> keep) noexcept {
                (void)keep;
                const bool first = turn.enter();
                FlushTurn::Held held(turn);
                if (!first) [[unlikely]] {
                    (void)co_await turn.acquire();
                }
                if (auto e = check()) {
                    co_return io::detail::fail(*e);
                }
                if (!out.text().empty()) {
                    // a copy the write's slice holds: the stream may write on the
                    // pool, past the frame of a task let go of (io::detail::AsyncStage);
                    // what was staged let go of before the write, so what is
                    // written meanwhile is all a later flush finds (DESIGN 879),
                    // the room past an io block given back (DESIGN 561 (2), 870)
                    const slice<const byte> staged = stage.stage(pending());
                    out.text().clear_keeping(sgcl::config::io_buffer_size);
                    out.shrink_keeping(sgcl::config::io_buffer_size);
                    auto w = co_await sink.async_write(staged);
                    stage.done();
                    if (!w) {
                        error = w.error();
                        stop();
                        co_return io::detail::fail(w);
                    }
                }
                co_return expected<void, io::error>();
            }

            io::writer sink;
            io::detail::AsyncStage stage;   // the text a task's write is given
            optional<io::error> error;
            FlushTurn turn;                 // one flush at a time, in order
        };

        SGCL_INLINE_HOT JsonWriterState& writer_state(JsonWriterCore& c) noexcept {
            return static_cast<JsonWriterState&>(c);
        }
    }

    // --- the handles ---

    json::reader::reader(const string& text) noexcept
    : reader(text, options()) {
    }

    json::reader::reader(const string& text, const options& o) noexcept
    : _s(make_tracked<detail::JsonReaderState>(text, o)) {
        _s->make_counted();   // a handle's state: the collector destroys it (DESIGN 1418)
    }

    json::reader::reader(const io::reader& in)
    : reader(in, options()) {
    }

    json::reader::reader(const io::reader& in, const options& o)
    : _s(make_tracked<detail::JsonReaderState>(io::detail::kept(in, "encoding::json::reader", "reader"), o)) {
        _s->make_counted();   // a handle's state: the collector destroys it (DESIGN 1418)
    }

    auto json::reader::last_error() const -> const optional<error>& {
        return _held()->last_error();
    }

    uint64_t json::reader::offset() const {
        return _held()->offset();
    }

    uint32_t json::reader::depth() const {
        return _held()->depth();
    }

    auto json::reader::next() const -> optional<token> {
        return _held()->next();
    }

    auto json::reader::async_next() const -> async::task<optional<token>> {
        auto& s = _held();
        return s->co_next(s);
    }

    bool json::reader::more() const {
        return _held()->more();
    }

    auto json::reader::async_more() const -> async::task<bool> {
        auto& s = _held();
        return s->co_more(s);
    }

    optional<json> json::reader::read() const {
        return _held()->read();
    }

    auto json::reader::async_read() const -> async::task<optional<json>> {
        auto& s = _held();
        return s->co_read(s);
    }

    bool json::reader::skip() const {
        return _held()->skip();
    }

    auto json::reader::async_skip() const -> async::task<bool> {
        auto& s = _held();
        return s->co_skip(s);
    }

    expected<json, json::error> json::parse(const io::reader& in, const options& o) {
        detail::JsonReaderState r(in, o);   // on this stack: no handle made
        auto v = r.read();
        if (v && !r.more() && !r.last_error()) {
            return std::move(*v);
        }
        return unexpected<error>(r._whole_error(bool(v)));
    }

    json::writer::writer(const io::writer& out)
    : writer(out, style()) {
    }

    json::writer::writer(const io::writer& out, const style& s)
    : _s(make_tracked<detail::JsonWriterState>(io::detail::kept(out, "encoding::json::writer", "writer"), s)) {
    }

    auto json::writer::flush() const -> expected<void, io::error> {
        return detail::writer_state(_core()).flush();
    }

    auto json::writer::async_flush() const -> async::task<expected<void, io::error>> {
        auto& s = io::detail::held(_s, "encoding::json::writer");
        return detail::writer_state(*s).co_flush(s);
    }
}

namespace sgcl::inline v1::encoding {
    expected<json, json::error> json::parse(string_view text) noexcept {
        return parse(text, options());
    }

    expected<json, json::error> json::parse(const io::reader& in) {
        return parse(in, options());
    }

    async::task<expected<json, json::error>> json::async_parse(const io::reader& in) noexcept {
        return async_parse(in, options());
    }

    expected<void, json::error> json::save(string_view path) const {
        return detail::save_text(path, to_string());
    }
}
