//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/encoding/yaml.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/json_number.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/detail/files.h>
#include <sgcl/encoding/detail/json_text.h>
#include <sgcl/encoding/detail/utf8_check.h>
#include <sgcl/encoding/detail/yaml_scanner.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/json.h>
#include <sgcl/encoding/mixin/document_ops.h>
#include <sgcl/io/reader.h>

#include <sgcl/encoding/yaml.h>
#include <src/core/detail/text_simd.h>
#include <src/encoding/mixin/document_ops.h>
#include <cmath>
#include <charconv>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <utility>
#include <vector>

namespace sgcl::inline v1::encoding {
    string yaml::as_string() const {
        switch (_kind) {
            case kind::null: return string();
            case kind::sequence:
            case kind::mapping: return to_string();
            default: return _text();
        }
    }

    namespace detail {
        auto YamlAccess::scalar(yaml::kind k, const string& text) noexcept -> yaml {
            return yaml(k, text);
        }

        auto YamlAccess::collection(yaml::kind k, tracked_ptr<const void> owner, size_t n) noexcept -> yaml {
            yaml y;
            y._kind = k;
            y._bits = n;
            y._ptr = std::move(owner);
            return y;
        }

        auto YamlAccess::with_tag(const yaml& v, const string& tag) noexcept -> yaml {
            if (tag.empty()) {
                return v;
            }
            yaml y = v;
            auto node = make_tracked<YamlTagged>();
            node->tag = tag;
            node->payload = v._payload();
            y._ptr = std::move(node);
            y._flags |= yaml::Tagged;
            return y;
        }

        bool yaml_digits(std::string_view s, size_t from, bool (*ok)(char)) noexcept {
            if (from >= s.size()) {
                return false;
            }
            for (size_t i = from; i < s.size(); ++i) {
                if (!ok(s[i])) {
                    return false;
                }
            }
            return true;
        }

        yaml::kind yaml_resolve(std::string_view s) noexcept {
            if (s.empty() || s == "~" || s == "null" || s == "Null" || s == "NULL") {
                return yaml::kind::null;
            }
            if (s == "true" || s == "True" || s == "TRUE" || s == "false" || s == "False" || s == "FALSE") {
                return yaml::kind::boolean;
            }
            auto dec = [](char c) { return c >= '0' && c <= '9'; };
            size_t sign = (s[0] == '-' || s[0] == '+') ? 1 : 0;
            if (yaml_digits(s, sign, dec)) {
                return yaml::kind::integer;
            }
            if (s.size() > 2 && s[0] == '0' && s[1] == 'o' && yaml_digits(s, 2, [](char c) { return c >= '0' && c <= '7'; })) {
                return yaml::kind::integer;
            }
            if (s.size() > 2 && s[0] == '0' && s[1] == 'x'
                && yaml_digits(s, 2, [](char c) { return (c >= '0' && c <= '9') || ((c | 32) >= 'a' && (c | 32) <= 'f'); })) {
                return yaml::kind::integer;
            }
            std::string_view r = s.substr(sign);
            if (r == ".inf" || r == ".Inf" || r == ".INF" || (sign == 0 && (s == ".nan" || s == ".NaN" || s == ".NAN"))) {
                return yaml::kind::floating;
            }
            // [-+]?(\.[0-9]+|[0-9]+(\.[0-9]*)?)([eE][-+]?[0-9]+)?
            size_t i = 0;
            size_t int_digits = 0, frac_digits = 0;
            while (i < r.size() && dec(r[i])) {
                ++i;
                ++int_digits;
            }
            if (i < r.size() && r[i] == '.') {
                ++i;
                while (i < r.size() && dec(r[i])) {
                    ++i;
                    ++frac_digits;
                }
                if (int_digits == 0 && frac_digits == 0) {
                    return yaml::kind::string;
                }
            } else if (int_digits == 0) {
                return yaml::kind::string;
            }
            if (i < r.size() && (r[i] == 'e' || r[i] == 'E')) {
                ++i;
                if (i < r.size() && (r[i] == '-' || r[i] == '+')) {
                    ++i;
                }
                size_t exp = 0;
                while (i < r.size() && dec(r[i])) {
                    ++i;
                    ++exp;
                }
                if (exp == 0) {
                    return yaml::kind::string;
                }
            }
            return i == r.size() ? yaml::kind::floating : yaml::kind::string;
        }

        bool yaml_integer(std::string_view s, bool& negative, uint64_t& magnitude) noexcept {
            negative = false;
            size_t i = 0;
            int base = 10;
            if (s.size() > 2 && s[0] == '0' && (s[1] == 'o' || s[1] == 'x')) {
                base = s[1] == 'o' ? 8 : 16;
                i = 2;
            } else if (!s.empty() && (s[0] == '-' || s[0] == '+')) {
                negative = s[0] == '-';
                i = 1;
            }
            unsigned __int128 v = 0;
            for (; i < s.size(); ++i) {
                char c = s[i];
                int d = c >= '0' && c <= '9' ? c - '0' : (c | 32) - 'a' + 10;
                v = v * unsigned(base) + unsigned(d);
                if (v >> 64) {
                    return false;
                }
            }
            magnitude = uint64_t(v);
            return true;
        }

        // The value of a float's text s; t its digits without the sign, a
        // lone point given its 0 (empty for .inf and .nan), a std::string
        // built per call
        optional<double> yaml_float(std::string_view s, std::string& t) noexcept {
            size_t i = 0;
            bool negative = false;
            if (!s.empty() && (s[0] == '-' || s[0] == '+')) {
                negative = s[0] == '-';
                i = 1;
            }
            std::string_view r = s.substr(i);
            if (r == ".inf" || r == ".Inf" || r == ".INF") {
                return negative ? -INFINITY : INFINITY;
            }
            if (r == ".nan" || r == ".NaN" || r == ".NAN") {
                return NAN;
            }
            if (!r.empty() && r[0] == '.') {
                t += '0';
            }
            for (size_t k = 0; k < r.size(); ++k) {
                t += r[k];
                if (r[k] == '.' && (k + 1 == r.size() || !(r[k + 1] >= '0' && r[k + 1] <= '9'))) {
                    t += '0';
                }
            }
            double d = 0;
            auto res = std::from_chars(t.data(), t.data() + t.size(), d);
            if (res.ec == std::errc::result_out_of_range) {
                // past a double: zero when the value is below the least
                // one (0.000...1 has no exponent, 1000...0e-10 a negative
                // one), the infinity of its sign when it is above the most
                d = underflows(t) ? 0.0 : INFINITY;
            } else if (res.ec != std::errc() || res.ptr != t.data() + t.size()) {
                return nullopt;   // not a number, or only its start one ("0x10": the 0)
            }
            return negative ? -d : d;
        }

        double yaml_wide_integer(std::string_view s) noexcept {
            const unsigned bits = s[1] == 'x' ? 4 : 3;
            uint64_t top = 0;
            size_t tail = 0;   // the digits after the first 61 to 64 bits
            bool sticky = false;
            for (size_t i = 2; i < s.size(); ++i) {
                const char c = s[i];
                const unsigned d = c >= '0' && c <= '9' ? unsigned(c - '0') : unsigned((c | 32) - 'a' + 10);
                if (top >> 60 == 0) {
                    top = top << bits | d;
                } else {
                    ++tail;
                    sticky |= d != 0;
                }
            }
            // past 2^1024 the double is infinite all the same
            const int64_t shift = int64_t(std::min<size_t>(tail, 4096)) * bits;
            return std::ldexp(double(top | uint64_t(sticky)), int(shift));
        }

        std::string yaml_decimal_text(std::string_view t) noexcept {
            std::string out;
            size_t i = 0;
            if (!t.empty() && (t[0] == '-' || t[0] == '+')) {
                if (t[0] == '-') {
                    out += '-';
                }
                i = 1;
            }
            while (i + 1 < t.size() && t[i] == '0') {
                ++i;
            }
            out.append(t.substr(i));
            return out;
        }

        std::string yaml_wide_text(std::string_view t) noexcept {
            if (!(t.size() > 2 && t[0] == '0' && (t[1] == 'x' || t[1] == 'o'))) {
                return yaml_decimal_text(t);
            }
            if (t[1] == 'o') {
                std::string bits;   // most significant first
                bits.reserve((t.size() - 2) * 3);
                for (size_t i = 2; i < t.size(); ++i) {
                    const unsigned d = unsigned(t[i] - '0');
                    bits += char('0' + ((d >> 2) & 1));
                    bits += char('0' + ((d >> 1) & 1));
                    bits += char('0' + (d & 1));
                }
                const size_t one = bits.find('1');
                if (one == std::string::npos) {
                    return "0x0";
                }
                const size_t n = bits.size() - one;
                std::string out = "0x";
                out.reserve(2 + (n + 3) / 4);
                size_t i = one;
                unsigned nibble = 0;
                size_t lead = n % 4 ? n % 4 : 4;   // the bits of the first hexadecimal digit
                static constexpr char Hex[] = "0123456789abcdef";
                for (; i < bits.size(); ++i) {
                    nibble = nibble << 1 | unsigned(bits[i] - '0');
                    if (--lead == 0) {
                        out += Hex[nibble];
                        nibble = 0;
                        lead = 4;
                    }
                }
                return out;
            }
            std::string out(t.substr(0, 2));
            size_t i = 2;
            while (i + 1 < t.size() && t[i] == '0') {
                ++i;
            }
            for (; i < t.size(); ++i) {
                out += t[i] >= 'A' && t[i] <= 'F' ? char(t[i] | 32) : t[i];
            }
            return out;
        }

        std::string yaml_float_text(double d) noexcept {
            if (std::isnan(d)) {
                return ".nan";
            }
            if (std::isinf(d)) {
                return d < 0 ? "-.inf" : ".inf";
            }
            char room[NumberTextSize];
            std::string t(room, number_text(room, d));
            if (t.find_first_of(".e") == std::string::npos) {
                t += ".0";
            }
            return t;
        }
    }

    yaml yaml::tagged(const string& tag, const yaml& value) noexcept {
        yaml plain = value;
        if (plain._flags & Tagged) {
            plain._ptr = value._payload();
            plain._flags &= uint8_t(~Tagged);
        }
        return detail::YamlAccess::with_tag(plain, tag);
    }

    const tracked_ptr<const void>& yaml::_payload() const noexcept {
        if (_flags & Tagged) {
            return static_cast<const detail::YamlTagged*>(_ptr.get())->payload;
        }
        return _ptr;
    }

    string yaml::tag() const noexcept {
        if (_flags & Tagged) {
            return static_cast<const detail::YamlTagged*>(_ptr.get())->tag;
        }
        return string();
    }

    string yaml::text() const noexcept {
        if (_kind == kind::sequence || _kind == kind::mapping) {
            return string();
        }
        return _text();
    }

    slice<const yaml> yaml::elements() const noexcept {
        if (_kind != kind::sequence || _bits == 0) {
            return slice<const yaml>();
        }
        return slice<const yaml>(_payload(), _elements(), size_t(_bits));
    }

    slice<const yaml::member> yaml::members() const noexcept {
        if (_kind != kind::mapping || _bits == 0) {
            return slice<const member>();
        }
        return slice<const member>(_payload(), _members(), size_t(_bits));
    }

    size_t yaml::_find(const yaml& key) const noexcept {
        if (_kind != kind::mapping) {
            return size_t(-1);
        }
        const member* m = _members();
        // a key that is a collection compared by its hash first: == only
        // with a member of its hash (a full == with every member multiplied
        // through keys of keys), the hashes of the members' collections
        // kept for this lookup
        const bool collection = key._kind == kind::sequence || key._kind == kind::mapping;
        std::unordered_map<const void*, size_t> memo;
        const size_t h = collection ? key._hash(&memo) : 0;
        for (size_t i = 0; i < _bits; ++i) {
            if (collection && (m[i].key._kind != key._kind || m[i].key._hash(&memo) != h)) {
                continue;
            }
            if (m[i].key == key) {
                return i;
            }
        }
        return size_t(-1);
    }

    yaml yaml::set(const yaml& key, const yaml& value) const noexcept {
        if (_kind == kind::sequence) {
            if (key._kind != kind::integer || !key.is_uint() || key.as_uint(0) > _bits) {
                return *this;
            }
            const uint64_t i = key.as_uint(0);
            vector<yaml> v(elements().begin(), elements().end());
            if (i == _bits) {
                v.push_back(value);
            } else {
                v[size_t(i)] = value;
            }
            return detail::YamlAccess::with_tag(sequence(v), tag());
        }
        if (_kind != kind::mapping) {
            return *this;
        }
        vector<member> v(members().begin(), members().end());
        size_t i = _find(key);
        if (i == size_t(-1)) {
            v.push_back(member{key, value});
        } else {
            v[i].value = value;
        }
        return detail::YamlAccess::with_tag(mapping(v), tag());
    }

    yaml yaml::erase(const yaml& key) const noexcept {
        if (_kind == kind::sequence) {
            if (key._kind != kind::integer || !key.is_uint() || key.as_uint(0) >= _bits) {
                return *this;
            }
            vector<yaml> v(elements().begin(), elements().end());
            v.erase(v.begin() + ptrdiff_t(key.as_uint(0)));
            return detail::YamlAccess::with_tag(sequence(v), tag());
        }
        size_t i = _find(key);
        if (i == size_t(-1)) {
            return *this;
        }
        vector<member> v(members().begin(), members().end());
        v.erase(v.begin() + ptrdiff_t(i));
        return detail::YamlAccess::with_tag(mapping(v), tag());
    }

    yaml yaml::push_back(const yaml& value) const noexcept {
        if (_kind == kind::null) {
            return sequence({value});
        }
        if (_kind != kind::sequence) {
            return *this;
        }
        vector<yaml> v(elements().begin(), elements().end());
        v.push_back(value);
        return detail::YamlAccess::with_tag(sequence(v), tag());
    }

    namespace detail {
        // A number of the core schema's kind k and text t: an integer by its
        // sign and magnitude, past 64 bits an integer past 64 bits with its
        // nearest double (0x and 0o by their bits, a decimal as a float); a
        // float's decimal the integer it is, else its double rounded
        // (9007199254740993.5 is no integer whole, DESIGN 720). Past a
        // double's range the infinity of its sign, as the value reads
        // (tests/encoding/text_repairs.cpp: by their magnitude)
        DocumentNumber yaml_number(yaml::kind k, std::string_view t) noexcept {
            if (k != yaml::kind::integer && k != yaml::kind::floating) {
                return {};
            }
            std::string digits;
            if (k == yaml::kind::floating) {
                if (auto d = yaml_float(t, digits)) {
                    if (digits.empty() || !std::isfinite(*d)) {
                        return DocumentNumber::of_double(*d);   // .inf, .nan; past a double's range: infinity, as the value reads
                    }
                    return decimal_document_number(t[0] == '-', digits, *d);
                }
                // an integer's text under !!float (0x10, 0o20): the integer
                // it writes, as a decimal text of that value reads (DESIGN
                // 720: the text decides), its double the nearest
            }
            bool negative;
            uint64_t m;
            if (yaml_integer(t, negative, m)) {
                return DocumentNumber::of_magnitude(negative, m);
            }
            if (t.size() > 2 && t[0] == '0' && (t[1] == 'x' || t[1] == 'o')) {
                return DocumentNumber::of_wide_integer(yaml_wide_integer(t));
            }
            digits.clear();
            auto d = yaml_float(t, digits);
            if (!d) {
                return {};
            }
            return DocumentNumber::of_wide_integer(*d);   // a decimal integer past 64 bits
        }
    }

    detail::DocumentNumber yaml::_number() const noexcept {
        if (_kind == kind::boolean) {
            auto t = _text();
            return detail::DocumentNumber::of_bool(!t.empty() && (t[0] == 't' || t[0] == 'T'));
        }
        return detail::yaml_number(_kind, _text().as_string_view());
    }

    detail::DocumentNumber yaml::_read_number(std::string_view text) noexcept {
        return detail::yaml_number(detail::yaml_resolve(text), text);
    }

    bool yaml::_equals(const yaml& top) const noexcept {
        if (_kind != top._kind) {
            return false;
        }
        if (_kind == kind::string && !((_flags | top._flags) & Tagged)) {
            return _text() == top._text();   // the most common question, a key's: no stack
        }
        std::vector<pair<const yaml*, const yaml*>> todo{{this, &top}};
        std::unordered_map<const void*, size_t> memo;   // the hashes of the keys that are collections, for this ==
        while (!todo.empty()) {
            auto [a, b] = todo.back();
            todo.pop_back();
            if (a->_kind != b->_kind || a->tag() != b->tag()) {
                return false;
            }
            // one node shared (an alias, a copy): equal without a look inside
            if (a->_ptr.get() == b->_ptr.get() && a->_bits == b->_bits && a->_flags == b->_flags) {
                continue;
            }
            switch (a->_kind) {
                case kind::null:
                    break;
                case kind::boolean:
                    if (a->as_bool(false) != b->as_bool(false)) {
                        return false;
                    }
                    break;
                case kind::integer: {
                    bool na, nb;
                    uint64_t ma, mb;
                    bool fa = detail::yaml_integer(a->_text().as_string_view(), na, ma), fb = detail::yaml_integer(b->_text().as_string_view(), nb, mb);
                    if (fa != fb) {
                        return false;
                    }
                    if (fa) {
                        if (ma != mb || (na != nb && ma != 0)) {
                            return false;
                        }
                    } else if (a->_text() != b->_text() && detail::yaml_wide_text(a->_text().as_string_view()) != detail::yaml_wide_text(b->_text().as_string_view())) {
                        return false;   // past 64 bits: +18446744073709551616 is 018446744073709551616
                    }
                    break;
                }
                case kind::floating: {
                    double x = a->as_double(0), y = b->as_double(0);
                    if (!(x == y || (std::isnan(x) && std::isnan(y)))) {
                        return false;
                    }
                    break;
                }
                case kind::string:
                    if (a->_text() != b->_text()) {
                        return false;
                    }
                    break;
                case kind::sequence:
                    if (a->_bits != b->_bits) {
                        return false;
                    }
                    for (size_t i = 0; i < a->_bits; ++i) {
                        todo.push_back({a->_elements() + i, b->_elements() + i});
                    }
                    break;
                case kind::mapping: {
                    if (a->_bits != b->_bits) {
                        return false;
                    }
                    const size_t n = size_t(a->_bits);
                    const member* ma = a->_members();
                    const member* mb = b->_members();
                    if (ma == mb) {
                        break;   // one buffer: the same members
                    }
                    // each key of a matched to the keys of b of its hash
                    // (kept for this ==, collections hashed once however
                    // deep they are met): one of them is pushed with its
                    // value to compare below, without a call of == of its
                    // own (a == of every candidate key, of every level of
                    // keys of keys, multiplied: 16 keys a level, 136 key
                    // comparisons a level); == of its own only when several
                    // keys of b share the hash
                    std::vector<size_t> hb(n);
                    for (size_t j = 0; j < n; ++j) {
                        hb[j] = mb[j].key._hash(&memo);
                    }
                    std::unordered_multimap<size_t, size_t, sgcl::detail::KeyedHash> index;
                    if (n > 16) {
                        index.reserve(n);
                        for (size_t j = 0; j < n; ++j) {
                            index.emplace(hb[j], j);
                        }
                    }
                    for (size_t i = 0; i < n; ++i) {
                        const member& m = ma[i];
                        const size_t h = m.key._hash(&memo);
                        size_t first = size_t(-1);
                        size_t count = 0;
                        if (n > 16) {
                            auto [lo, hi] = index.equal_range(h);
                            for (auto it = lo; it != hi; ++it) {
                                first = count++ ? first : it->second;
                            }
                        } else {
                            for (size_t j = 0; j < n; ++j) {
                                if (hb[j] == h) {
                                    first = count++ ? first : j;
                                }
                            }
                        }
                        if (count == 0) {
                            return false;   // no key of its hash: none equal
                        }
                        if (count == 1) {
                            // the only key of its hash: equal or none is
                            todo.push_back({&m.key, &mb[first].key});
                            todo.push_back({&m.value, &mb[first].value});
                            continue;
                        }
                        const yaml* found = nullptr;
                        for (size_t j = 0; j < n && !found; ++j) {
                            // rules-lint: ok several keys of b of one keyed hash: equal keys a program put in one mapping (yaml::mapping keeps them), never a parse's (refused or replaced; unequal keys collide by 2^-64 under the per-process key), so the input does not choose this depth
                            if (hb[j] == h && mb[j].key == m.key) {
                                found = &mb[j].value;
                            }
                        }
                        if (!found) {
                            return false;
                        }
                        todo.push_back({&m.value, found});
                    }
                    break;
                }
            }
        }
        return true;
    }

    size_t yaml::_hash(std::unordered_map<const void*, size_t>* memo) const noexcept {
        auto scalar = [](const yaml& y) -> uint64_t {
            uint64_t x = uint64_t(y._kind) * 0x9E3779B97F4A7C15ull + y.tag().hash();
            switch (y._kind) {
                case kind::boolean:
                    return x ^ uint64_t(y.as_bool(false));
                case kind::integer: {
                    bool n;
                    uint64_t m;
                    if (detail::yaml_integer(y._text().as_string_view(), n, m)) {
                        return x ^ (n && m ? ~m + 1 : m);
                    }
                    return x ^ string::hash_of(detail::yaml_wide_text(y._text().as_string_view()));
                }
                case kind::floating: {
                    double d = y.as_double(0);
                    return x ^ (std::isnan(d) ? 0x7FF8000000000000ull : std::bit_cast<uint64_t>(d == 0 ? 0.0 : d));
                }
                case kind::string:
                    return x ^ y._text().hash();
                default:
                    return x;
            }
        };
        const sgcl::detail::KeyedHash keyed;
        // a leaf through the key; a string's text hash is keyed already
        // (the per-process key of sgcl::string): not twice, on the path of
        // every key of a parse
        auto leaf = [&](const yaml& y) noexcept -> uint64_t {
            return y._kind == kind::string ? scalar(y) : uint64_t(keyed(scalar(y)));
        };
        if (_kind != kind::sequence && _kind != kind::mapping) {
            return size_t(leaf(*this));
        }
        // One collection being hashed: its next child, the hash so far (a
        // sequence's running mix, a mapping's sum) and a member's key's
        // hash while its value is hashed
        struct Frame {
            const yaml* y;
            size_t next;
            uint64_t acc;
            uint64_t key;
        };
        auto collection = [&](const yaml& y) noexcept {
            return (y._kind == kind::sequence || y._kind == kind::mapping) && y._bits != 0;
        };
        auto start = [&](const yaml& y) noexcept -> Frame {
            return Frame{&y, 0, y._kind == kind::sequence ? uint64_t(keyed(scalar(y) ^ y._bits)) : 0, 0};
        };
        auto finish = [&](const Frame& f) noexcept -> uint64_t {
            const yaml& y = *f.y;
            return y._kind == kind::sequence ? f.acc : uint64_t(keyed(scalar(y) ^ (f.acc + y._bits)));
        };
        if (!collection(*this)) {
            return size_t(finish(start(*this)));
        }
        if (memo) {
            auto found = memo->find(_ptr.get());
            if (found != memo->end()) {
                return found->second;
            }
        }
        std::vector<Frame> stack;
        stack.push_back(start(*this));
        for (;;) {
            Frame& f = stack.back();
            const yaml& y = *f.y;
            const size_t children = y._kind == kind::sequence ? size_t(y._bits) : size_t(y._bits) * 2;
            uint64_t h;
            if (f.next == children) {
                h = finish(f);
                if (memo) {
                    memo->emplace(y._ptr.get(), size_t(h));
                }
                stack.pop_back();
                if (stack.empty()) {
                    return size_t(h);
                }
            } else {
                const yaml& c = y._kind == kind::sequence ? y._elements()[f.next]
                                : (f.next & 1) ? y._members()[f.next / 2].value : y._members()[f.next / 2].key;
                if (collection(c)) {
                    const size_t* known = nullptr;
                    if (memo) {
                        auto found = memo->find(c._ptr.get());
                        known = found == memo->end() ? nullptr : &found->second;
                    }
                    if (!known) {
                        stack.push_back(start(c));   // f may move: not used again before the child ends
                        continue;
                    }
                    h = *known;
                } else if (c._kind == kind::sequence || c._kind == kind::mapping) {
                    h = finish(start(c));
                } else {
                    h = leaf(c);
                }
            }
            // h is the hash of the child of the frame now on top
            Frame& p = stack.back();
            const yaml& py = *p.y;
            if (py._kind == kind::sequence) {
                p.acc = sgcl::detail::KeyedHash::combine(p.acc, h);   // in order: [a, b] and [b, a] differ
            } else if ((p.next & 1) == 0) {
                p.key = h;
            } else {
                // the pair mixed, then summed: {a: 1, b: 2} and {a: 2, b: 1}
                // differ (31·k + v summed is one sum for both)
                p.acc += sgcl::detail::KeyedHash::combine(p.key, h);
            }
            ++p.next;
        }
    }

    namespace detail {
        auto YamlParser::all() noexcept -> expected<vector<yaml>, error> {
            vector<yaml> docs;
            const YamlToken* t;
            YamlToken tok;
            if (!_next(tok)) {   // the stream's start
                return _failure();
            }
            for (;;) {
                bool directives = false;
                _handles.clear();
                for (;;) {
                    if (!_peek(t)) {
                        return _failure();
                    }
                    if (t->type == YamlTok::version_directive) {
                        if (_saw_version) {
                            return _fail(errc::syntax, t->at, "a second %YAML directive in one document");
                        }
                        _saw_version = true;
                    } else if (t->type == YamlTok::tag_directive) {
                        if (_handles.count(t->value)) {
                            return _fail(errc::syntax, t->at, "a %TAG directive of a handle given twice");
                        }
                        _handles[t->value] = t->suffix;
                    } else {
                        break;
                    }
                    directives = true;
                    _next(tok);
                }
                _saw_version = false;
                if (t->type == YamlTok::stream_end) {
                    if (directives) {
                        return _fail(errc::syntax, t->at, "directives without a document after them");
                    }
                    break;
                }
                bool explicit_start = false;
                if (t->type == YamlTok::document_start) {
                    explicit_start = true;
                    _next(tok);
                    if (!_peek(t)) {
                        return _failure();
                    }
                } else if (directives) {
                    return _fail(errc::syntax, t->at, "directives not followed by '---'");
                } else if (t->type == YamlTok::document_end) {
                    _next(tok);
                    continue;
                }
                yaml node;
                if (t->type == YamlTok::document_start || t->type == YamlTok::document_end || t->type == YamlTok::stream_end
                    || t->type == YamlTok::version_directive || t->type == YamlTok::tag_directive) {
                    if (!explicit_start) {
                        continue;
                    }
                } else {
                    size_t size;
                    if (!_node(true, false, 0, node, size)) {
                        return _failure();
                    }
                }
                if (!_peek(t)) {
                    return _failure();
                }
                if (t->type == YamlTok::document_end) {
                    while (t->type == YamlTok::document_end) {
                        _next(tok);
                        if (!_peek(t)) {
                            return _failure();
                        }
                    }
                } else if (t->type != YamlTok::document_start && t->type != YamlTok::stream_end) {
                    return _fail(errc::syntax, t->at, "more after the document's node, which ends it");
                }
                _anchors.clear();
                docs.push_back(node);
            }
            return docs;
        }

        bool YamlParser::_peek(const YamlToken*& t) noexcept {
            if (_failed) {
                return false;
            }
            if (!_s.peek(t)) {
                _e = _s.failure();
                _failed = true;
                return false;
            }
            return true;
        }

        bool YamlParser::_next(YamlToken& t) noexcept {
            if (_failed) {
                return false;
            }
            if (!_s.next(t)) {
                _e = _s.failure();
                _failed = true;
                return false;
            }
            return true;
        }

        auto YamlParser::_fail(errc code, size_t at, const char* text) noexcept -> unexpected<error> {
            if (!_failed) {
                _failed = true;
                _e = error(code, at, string(text));
            }
            return _failure();
        }

        bool YamlParser::_error(errc code, size_t at, const char* text) noexcept {
            if (!_failed) {
                _failed = true;
                _e = error(code, at, string(text));
            }
            return false;
        }

        bool YamlParser::_resolve_tag(const YamlToken& t, std::string& out) noexcept {
            if (t.value.empty()) {
                out = t.suffix;   // verbatim
                return true;
            }
            if (t.value == "!" && t.suffix.empty()) {
                out = "!";
                return true;
            }
            auto h = _handles.find(t.value);
            if (h != _handles.end()) {
                // a prefix of a %TAG written into each node of its handle:
                // weighed as aliases are (a node per 64 bytes), so that a
                // long prefix on many nodes does not write a terabyte
                _add(_alias_nodes, h->second.size() / 64);
                if (_alias_nodes > _o.max_alias_nodes) {
                    return _error(errc::limit_exceeded, t.at, "more nodes reached through aliases and tag prefixes than max_alias_nodes");
                }
                out = h->second + t.suffix;
            } else if (t.value == "!") {
                out = "!" + t.suffix;
            } else if (t.value == "!!") {
                out = std::string(Core) + t.suffix;
            } else {
                return _error(errc::syntax, t.at, "a tag of a handle no %TAG directive gives");
            }
            return true;
        }

        bool YamlParser::_scalar(const YamlToken& t, const std::string& tag, bool has_tag, yaml& out) noexcept {
            const std::string& v = t.value;
            yaml::kind k;
            if (!has_tag) {
                k = t.style == YamlStyle::plain ? yaml_resolve(v) : yaml::kind::string;
                out = YamlAccess::scalar(k, string(v));
                return true;
            }
            if (tag == "!") {
                out = YamlAccess::scalar(yaml::kind::string, string(v));
                return true;
            }
            if (tag.compare(0, Core.size(), Core) == 0) {
                std::string_view name = std::string_view(tag).substr(Core.size());
                yaml::kind resolved = yaml_resolve(v);
                if (name == "str") {
                    k = yaml::kind::string;
                } else if (name == "null") {
                    if (resolved != yaml::kind::null) {
                        return _error(errc::type_mismatch, t.at, "a !!null scalar that is not null");
                    }
                    k = resolved;
                } else if (name == "bool") {
                    if (resolved != yaml::kind::boolean) {
                        return _error(errc::type_mismatch, t.at, "a !!bool scalar that is not true or false");
                    }
                    k = resolved;
                } else if (name == "int") {
                    if (resolved != yaml::kind::integer) {
                        return _error(errc::type_mismatch, t.at, "an !!int scalar that is not an integer");
                    }
                    k = resolved;
                } else if (name == "float") {
                    if (resolved != yaml::kind::floating && resolved != yaml::kind::integer) {
                        return _error(errc::type_mismatch, t.at, "a !!float scalar that is not a number");
                    }
                    k = yaml::kind::floating;
                } else if (name == "seq" || name == "map") {
                    return _error(errc::type_mismatch, t.at, "a !!seq or !!map tag on a scalar");
                } else {
                    k = t.style == YamlStyle::plain ? yaml_resolve(v) : yaml::kind::string;
                    out = YamlAccess::with_tag(YamlAccess::scalar(k, string(v)), string(tag));
                    return true;
                }
                out = YamlAccess::scalar(k, string(v));
                return true;
            }
            // an application's tag: kept, the plain text read by the core schema all the same
            k = t.style == YamlStyle::plain ? yaml_resolve(v) : yaml::kind::string;
            out = YamlAccess::with_tag(YamlAccess::scalar(k, string(v)), string(tag));
            return true;
        }

        bool YamlParser::_collection_tag(yaml& node, std::string_view tag, bool has_tag, size_t at) noexcept {
            if (!has_tag || tag == "!") {
                return true;
            }
            if (tag.starts_with(Core)) {
                std::string_view name = tag.substr(Core.size());
                if ((name == "seq" && node.is_sequence()) || (name == "map" && node.is_mapping())) {
                    return true;
                }
                if (name == "seq" || name == "map" || name == "str" || name == "int" || name == "float" || name == "bool" || name == "null") {
                    return _error(errc::type_mismatch, at, "a core tag of another kind on a collection");
                }
            }
            node = YamlAccess::with_tag(node, string(tag));
            return true;
        }

        bool YamlParser::_node(bool block, bool indentless, uint32_t depth, yaml& out, size_t& size) noexcept {
            const size_t floor = _open.size();
            yaml v;
            size_t s = 1;
            int step = _start(block, indentless, depth, v, s);
            while (step != 0 && _open.size() > floor) {
                if (step == 2 && !_deliver(v, s)) {
                    return false;
                }
                step = _step(v, s);
            }
            if (step == 0) {
                return false;
            }
            out = v;
            size = s;
            return true;
        }

        int YamlParser::_start(bool block, bool indentless, uint32_t depth, yaml& out, size_t& size) noexcept {
            const YamlToken* t;
            YamlToken tok;
            std::string anchor, tag;
            bool has_anchor = false, has_tag = false;
            size_t at = 0;
            for (;;) {
                if (!_peek(t)) {
                    return 0;
                }
                if (t->type == YamlTok::anchor && !has_anchor) {
                    _next(tok);
                    anchor = tok.value;
                    has_anchor = true;
                } else if (t->type == YamlTok::tag && !has_tag) {
                    _next(tok);
                    if (!_resolve_tag(tok, tag)) {
                        return 0;
                    }
                    has_tag = true;
                } else {
                    break;
                }
            }
            at = t->at;
            size = 1;
            // an anchored node's height: the deepest it reaches, counted
            // from here (restored after it, the deeper of the two kept)
            const uint32_t outer_deepest = _deepest;
            if (has_anchor) {
                _deepest = depth;
            }
            switch (t->type) {
                case YamlTok::alias: {
                    if (has_anchor || has_tag) {
                        _error(errc::syntax, t->at, "an alias with properties");
                        return 0;
                    }
                    _next(tok);
                    auto a = _anchors.find(string(tok.value));
                    if (a == _anchors.end()) {
                        _error(errc::syntax, tok.at, "an alias of no anchor before it");
                        return 0;
                    }
                    // its node here is as deep as it is plus where it stands:
                    // max_depth holds for the graph a reader walks (and the
                    // text written of it, which reads back with the same
                    // options), not only for the text's own nesting
                    const Anchored& to = a->second;
                    if (uint64_t(depth) + to.height > _o.max_depth) {
                        _error(errc::depth_limit, tok.at, "collections nested deeper than max_depth through an alias");
                        return 0;
                    }
                    _deepest = std::max<uint32_t>(_deepest, depth + to.height);
                    // its nodes weigh their indentation as written out at
                    // every place: one node more per 32 levels of the
                    // deepest of them (two spaces a level, 64 bytes a node)
                    const size_t levels = size_t(depth) + to.height;
                    const size_t weight = to.size > size_t(-1) / (1 + levels / 32) ? size_t(-1) : to.size * (1 + levels / 32);
                    _add(_alias_nodes, weight);
                    if (_alias_nodes > _o.max_alias_nodes) {
                        _error(errc::limit_exceeded, tok.at, "more nodes reached through aliases than max_alias_nodes");
                        return 0;
                    }
                    out = to.node;
                    size = to.size;
                    return 2;
                }
                case YamlTok::scalar:
                    _next(tok);
                    if (!_scalar(tok, tag, has_tag, out)) {
                        return 0;
                    }
                    // its text weighs too: an alias of a long scalar
                    // writes it out again (a node per 64 bytes)
                    _add(size, tok.value.size() / 64);
                    break;
                case YamlTok::flow_sequence_start:
                case YamlTok::flow_mapping_start:
                case YamlTok::block_sequence_start:
                case YamlTok::block_mapping_start:
                case YamlTok::block_entry: {
                    if (t->type == YamlTok::block_entry && !indentless) {
                        goto empty;
                    }
                    if ((t->type == YamlTok::block_sequence_start || t->type == YamlTok::block_mapping_start) && !block) {
                        _error(errc::syntax, t->at, "a block collection inside a flow collection");
                        return 0;
                    }
                    if (depth + 1 > _o.max_depth) {
                        _error(errc::depth_limit, t->at, "collections nested deeper than max_depth");
                        return 0;
                    }
                    _deepest = std::max<uint32_t>(_deepest, depth + 1);
                    Open f;
                    f.kind = t->type == YamlTok::flow_sequence_start    ? Collection::flow_sequence
                           : t->type == YamlTok::flow_mapping_start     ? Collection::flow_mapping
                           : t->type == YamlTok::block_sequence_start   ? Collection::block_sequence
                           : t->type == YamlTok::block_mapping_start    ? Collection::block_mapping
                                                                        : Collection::indentless_sequence;
                    if (f.kind != Collection::indentless_sequence) {
                        _next(tok);   // the collection's start
                    }
                    f.has_anchor = has_anchor;
                    f.has_tag = has_tag;
                    f.depth = depth + 1;
                    f.outer_deepest = outer_deepest;
                    f.at = at;
                    f.props = _props.size();
                    f.anchor_size = anchor.size();
                    if (has_anchor || has_tag) {
                        _props += anchor;
                        _props += tag;
                    }
                    _level(_open.size(), f.kind == Collection::block_mapping || f.kind == Collection::flow_mapping);
                    _open.push_back(f);
                    return 1;
                }
                default:
                empty:
                    // an empty node: null, or the empty string of its tag
                    if (!has_anchor && !has_tag && !_ends_node(t->type)) {
                        _error(errc::syntax, t->at, "a token where a node was expected");
                        return 0;
                    }
                    {
                        YamlToken e;
                        e.type = YamlTok::scalar;
                        e.at = t->at;
                        if (!_scalar(e, tag, has_tag, out)) {
                            return 0;
                        }
                    }
                    break;
            }
            _add(size, tag.size() / 64);   // a tag is written with each alias of its node
            if (has_anchor) {
                _anchors.insert_or_assign(string(anchor), Anchored{out, size, _deepest - depth});
                _deepest = std::max(outer_deepest, _deepest);
            }
            return 2;
        }

        int YamlParser::_maybe_start(bool block, bool indentless, uint32_t depth, yaml& out, size_t& size) noexcept {
            const YamlToken* t;
            if (!_peek(t)) {
                return 0;
            }
            bool ends = _ends_node(t->type) && !(indentless && t->type == YamlTok::block_entry);
            if (ends) {
                out = yaml();
                size = 1;
                return 2;
            }
            return _start(block, indentless, depth, out, size);
        }

        // The levels whose slots and frames a deep document takes room for
        // once past the first 8: the default max_depth's and the top's
        static constexpr size_t YamlRoomLevels = 513;

        void YamlParser::_level(size_t level, bool mapping) {
            if (_elements_at.size() <= level) {
                if (level == 8) {
                    // past the first levels: room for as many as the default
                    // max_depth and the text allow (a level takes 2 bytes of
                    // it at least, "[]" or "- "), a constant whatever limit
                    // the options raise, past it the arrays grow as a push
                    // grows them
                    const size_t room = std::min<size_t>({size_t(_o.max_depth) + 1, YamlRoomLevels, _text.size() / 2 + 1});
                    _elements_at.reserve(room);
                    _members_at.reserve(room);
                    _key_at.reserve(room);
                    _keys_at.reserve(room);
                    _open.reserve(room);
                }
                _elements_at.resize(level + 1);
                _members_at.resize(level + 1);
                _key_at.resize(level + 1);
                _keys_at.resize(level + 1);
            }
            // the slots of the kind it opens, emptied by the last
            // collection of the level (its key's slot is set before it is
            // read)
            if (mapping) {
                _members_at[level].clear();
                _keys_at[level].hashes.clear();
                _keys_at[level].index.clear();
            } else {
                _elements_at[level].clear();
            }
        }

        bool YamlParser::_deliver(const yaml& node, size_t size) noexcept {
            const size_t level = _open.size() - 1;
            Open& f = _open[level];
            switch (f.expect) {
                case Expect::element:
                    _add(f.size, size);
                    _elements_at[level].push_back(node);
                    return true;
                case Expect::key:
                case Expect::pair_key:
                    _key_at[level] = node;
                    f.key_size = size;
                    f.after_key = true;
                    return true;
                case Expect::value:
                    _add(f.size, f.key_size);
                    _add(f.size, size);
                    f.after_key = false;
                    return _put(_members_at[level], _keys_at[level], _key_at[level], node, f.key_at);
                case Expect::pair_value:
                    _add(f.size, f.key_size + size + 1);
                    f.after_key = false;
                    _elements_at[level].push_back(yaml::mapping({yaml::member{_key_at[level], node}}));
                    return true;
            }
            return true;
        }

        bool YamlParser::_close(yaml& out, size_t& size) noexcept {
            const size_t level = _open.size() - 1;
            const Open f = _open[level];
            _open.resize(level);
            // its anchor's and its tag's text, the last in _props, given
            // back once taken
            const std::string_view anchor = std::string_view(_props).substr(f.props, f.anchor_size);
            const std::string_view tag = std::string_view(_props).substr(f.props + f.anchor_size);
            if (f.kind == Collection::block_mapping || f.kind == Collection::flow_mapping) {
                out = yaml::mapping(_members_at[level]);
            } else {
                out = yaml::sequence(_elements_at[level]);
            }
            size = f.size;
            if (!_collection_tag(out, tag, f.has_tag, f.at)) {
                return false;
            }
            _add(size, tag.size() / 64);   // a tag is written with each alias of its node
            if (f.has_anchor) {
                const uint32_t depth = f.depth - 1;
                _anchors.insert_or_assign(string(anchor), Anchored{out, size, _deepest - depth});
                _deepest = std::max(f.outer_deepest, _deepest);
            }
            if (f.has_anchor || f.has_tag) {
                _props.resize(f.props);
            }
            return true;
        }

        int YamlParser::_step(yaml& out, size_t& size) noexcept {
            // Each kind as its loop read it before, the reading of a node
            // inside it a _start: a node read whole is taken at once (as
            // _deliver takes it), one that opens a collection leaves this
            // frame waiting for it (expect) and returns 1
            const size_t level = _open.size() - 1;
            Open& f = _open[level];
            const uint32_t depth = f.depth;
            YamlToken tok;
            const YamlToken* t;
            yaml node;
            size_t s = 1;
            // a node started: taken into this frame, or the frame left waiting
            auto took = [&](int r, Expect e) -> int {
                if (r != 2) {
                    if (r == 1) {
                        _open[level].expect = e;
                    }
                    return r;
                }
                _open[level].expect = e;
                return _deliver(node, s) ? 2 : 0;
            };
            switch (f.kind) {
                case Collection::block_sequence:
                    for (;;) {
                        if (!_peek(t)) {
                            return 0;
                        }
                        if (t->type == YamlTok::block_end) {
                            _next(tok);
                            break;
                        }
                        if (t->type != YamlTok::block_entry) {
                            _error(errc::syntax, t->at, "something other than '- ' in a block sequence");
                            return 0;
                        }
                        _next(tok);
                        if (!_peek(t)) {
                            return 0;
                        }
                        int r = 2;
                        node = yaml();
                        s = 1;
                        if (t->type != YamlTok::block_entry && t->type != YamlTok::block_end) {
                            r = _start(true, false, depth, node, s);
                        }
                        if ((r = took(r, Expect::element)) != 2) {
                            return r;
                        }
                    }
                    break;
                case Collection::indentless_sequence:
                    for (;;) {
                        if (!_peek(t)) {
                            return 0;
                        }
                        if (t->type != YamlTok::block_entry) {
                            break;
                        }
                        _next(tok);
                        if (!_peek(t)) {
                            return 0;
                        }
                        int r = 2;
                        node = yaml();
                        s = 1;
                        if (t->type != YamlTok::block_entry && t->type != YamlTok::key && t->type != YamlTok::value && t->type != YamlTok::block_end) {
                            r = _start(true, false, depth, node, s);
                        }
                        if ((r = took(r, Expect::element)) != 2) {
                            return r;
                        }
                    }
                    break;
                case Collection::block_mapping:
                    for (;;) {
                        if (!_open[level].after_key) {
                            if (!_peek(t)) {
                                return 0;
                            }
                            if (t->type == YamlTok::block_end) {
                                _next(tok);
                                break;
                            }
                            _open[level].key_at = t->at;
                            node = yaml();
                            s = 1;
                            int r = 2;
                            if (t->type == YamlTok::key) {
                                _next(tok);
                                if (!_peek(t)) {
                                    return 0;
                                }
                                if (t->type != YamlTok::key && t->type != YamlTok::value && t->type != YamlTok::block_end) {
                                    r = _start(true, true, depth, node, s);
                                }
                            } else if (t->type != YamlTok::value) {
                                _error(errc::syntax, t->at, "something other than a key in a block mapping");
                                return 0;
                            }
                            if ((r = took(r, Expect::key)) != 2) {
                                return r;
                            }
                        }
                        // the key read: its value, if any
                        if (!_peek(t)) {
                            return 0;
                        }
                        node = yaml();
                        s = 1;
                        int r = 2;
                        if (t->type == YamlTok::value) {
                            _next(tok);
                            if (!_peek(t)) {
                                return 0;
                            }
                            if (t->type != YamlTok::key && t->type != YamlTok::value && t->type != YamlTok::block_end) {
                                r = _start(true, true, depth, node, s);
                            }
                        }
                        if ((r = took(r, Expect::value)) != 2) {
                            return r;
                        }
                    }
                    break;
                case Collection::flow_sequence:
                    for (;;) {
                        if (_open[level].after_key) {
                            // a single pair's key read: its value, if any
                            if (!_peek(t)) {
                                return 0;
                            }
                            node = yaml();
                            s = 1;
                            int r = 2;
                            if (t->type == YamlTok::value) {
                                _next(tok);
                                r = _maybe_start(false, false, depth, node, s);
                            }
                            if ((r = took(r, Expect::pair_value)) != 2) {
                                return r;
                            }
                            continue;
                        }
                        if (!_peek(t)) {
                            return 0;
                        }
                        if (t->type == YamlTok::flow_sequence_end) {
                            _next(tok);
                            break;
                        }
                        if (!_open[level].first) {
                            if (t->type != YamlTok::flow_entry) {
                                _error(errc::syntax, t->at, "no ',' or ']' after an entry of a flow sequence");
                                return 0;
                            }
                            _next(tok);
                            if (!_peek(t)) {
                                return 0;
                            }
                            if (t->type == YamlTok::flow_sequence_end) {
                                _next(tok);
                                break;
                            }
                        }
                        _open[level].first = false;
                        if (t->type == YamlTok::flow_entry) {
                            _error(errc::syntax, t->at, "an empty entry in a flow sequence");
                            return 0;
                        }
                        node = yaml();
                        s = 1;
                        int r;
                        if (t->type == YamlTok::key || t->type == YamlTok::value) {
                            // a single pair: a mapping of one member
                            r = 2;
                            if (t->type == YamlTok::key) {
                                _next(tok);
                                if (!_peek(t)) {
                                    return 0;
                                }
                                if (t->type != YamlTok::value && t->type != YamlTok::flow_entry && t->type != YamlTok::flow_sequence_end) {
                                    r = _start(false, false, depth, node, s);
                                }
                            }
                            if ((r = took(r, Expect::pair_key)) != 2) {
                                return r;
                            }
                            continue;
                        }
                        r = _start(false, false, depth, node, s);
                        if ((r = took(r, Expect::element)) != 2) {
                            return r;
                        }
                    }
                    break;
                case Collection::flow_mapping:
                    for (;;) {
                        if (!_open[level].after_key) {
                            if (!_peek(t)) {
                                return 0;
                            }
                            if (t->type == YamlTok::flow_mapping_end) {
                                _next(tok);
                                break;
                            }
                            if (!_open[level].first) {
                                if (t->type != YamlTok::flow_entry) {
                                    _error(errc::syntax, t->at, "no ',' or '}' after an entry of a flow mapping");
                                    return 0;
                                }
                                _next(tok);
                                if (!_peek(t)) {
                                    return 0;
                                }
                                if (t->type == YamlTok::flow_mapping_end) {
                                    _next(tok);
                                    break;
                                }
                            }
                            _open[level].first = false;
                            if (t->type == YamlTok::flow_entry) {
                                _error(errc::syntax, t->at, "an empty entry in a flow mapping");
                                return 0;
                            }
                            _open[level].key_at = t->at;
                            node = yaml();
                            s = 1;
                            int r = 2;
                            if (t->type == YamlTok::key) {
                                _next(tok);
                                if (!_peek(t)) {
                                    return 0;
                                }
                                if (t->type != YamlTok::value && t->type != YamlTok::flow_entry && t->type != YamlTok::flow_mapping_end) {
                                    r = _start(false, false, depth, node, s);
                                }
                            } else if (t->type != YamlTok::value) {
                                r = _start(false, false, depth, node, s);
                            }
                            if ((r = took(r, Expect::key)) != 2) {
                                return r;
                            }
                        }
                        if (!_peek(t)) {
                            return 0;
                        }
                        node = yaml();
                        s = 1;
                        int r = 2;
                        if (t->type == YamlTok::value) {
                            _next(tok);
                            r = _maybe_start(false, false, depth, node, s);
                        }
                        if ((r = took(r, Expect::value)) != 2) {
                            return r;
                        }
                    }
                    break;
            }
            return _close(out, size) ? 2 : 0;
        }

        bool YamlParser::_put(vector<yaml::member>& ms, YamlKeys& keys, const yaml& key, const yaml& value, size_t at) noexcept {
            // a key that is a collection: through the parse's memo, so
            // that its keys that are collections (hashed when they were
            // put) are not hashed again (a key nested d deep in keys
            // costs n, not d·n)
            const size_t h = key.is_sequence() || key.is_mapping() ? key._hash(&_hashes) : key.hash();
            size_t same = size_t(-1);
            if (keys.index.empty()) {
                for (size_t i = 0; i < keys.hashes.size(); ++i) {
                    if (keys.hashes[i] == h && ms[i].key == key) {
                        same = i;
                        break;
                    }
                }
            } else {
                auto [lo, hi] = keys.index.equal_range(h);
                for (auto it = lo; it != hi; ++it) {
                    if (ms[it->second].key == key) {
                        same = it->second;
                        break;
                    }
                }
            }
            if (same != size_t(-1)) {
                if (!_o.allow_duplicate_keys) {
                    return _error(errc::duplicate_key, at, "a key given twice in a mapping");
                }
                if (!_hashes.empty()) {
                    // the memo's pointers stay those of live nodes: the
                    // dropped ones kept to the parse's end, so that no
                    // collection made later reuses their memory
                    _dropped.push_back(ms[same].value);
                    _dropped.push_back(key);
                }
                ms[same].value = value;
                return true;
            }
            ms.push_back(yaml::member{key, value});
            keys.hashes.push_back(h);
            if (!keys.index.empty()) {
                keys.index.emplace(h, keys.hashes.size() - 1);
            } else if (keys.hashes.size() > 16) {
                keys.index.reserve(64);
                for (size_t i = 0; i < keys.hashes.size(); ++i) {
                    keys.index.emplace(keys.hashes[i], i);
                }
            }
            return true;
        }

    }

    expected<vector<yaml>, yaml::error> yaml::parse_all(string_view text, const options& o) noexcept {
        auto v = text;
        if (v.size() > o.max_size) {
            error e(errc::limit_exceeded, 0, string("a text past max_size"));
            return unexpected<error>(std::move(e.locate(text)));
        }
        if (!detail::utf8_text_valid(v.data(), v.data() + v.size())) {
            size_t at = 0;
            while (at < v.size()) {
                int k = detail::utf8_sequence(v.data() + at, v.data() + v.size());
                if (k <= 0) {
                    break;
                }
                at += size_t(k);
            }
            error e(errc::invalid_utf8, at, string("invalid UTF-8"));
            return unexpected<error>(std::move(e.locate(text)));
        }
        // the characters YAML allows (§5.1): no control character but tab,
        // line feed and carriage return; no C1 control but NEL; no U+FFFE, U+FFFF
        // (the candidates found sixteen bytes a step: a control but the three,
        // DEL and the lead bytes C2 and EF; each then looked at whole)
        namespace text_simd = sgcl::detail::text_simd;
        const char* const vend = v.data() + v.size();
        for (size_t i = 0; i < v.size(); ++i) {
            i = size_t(text_simd::find_if(
                       v.data() + i, vend,
#if defined(SGCL_TEXT_SIMD)
                       [](text_simd::Bytes16 x) {
                           return x.below(0x20).but_not(x.eq('\t') | x.eq('\n') | x.eq('\r')) | x.eq(0x7F) | x.eq(0xC2) | x.eq(0xEF);
                       },
#else
                       nullptr,
#endif
                       [](uint8_t b) { return (b < 0x20 && b != '\t' && b != '\n' && b != '\r') || b == 0x7F || b == 0xC2 || b == 0xEF; })
                   - v.data());
            if (i == v.size()) {
                break;
            }
            auto b = uint8_t(v[i]);
            bool bad = (b < 0x20 && b != '\t' && b != '\n' && b != '\r') || b == 0x7F
                    || (b == 0xC2 && i + 1 < v.size() && uint8_t(v[i + 1]) < 0xA0 && uint8_t(v[i + 1]) != 0x85)
                    || (b == 0xEF && i + 2 < v.size() && uint8_t(v[i + 1]) == 0xBF && uint8_t(v[i + 2]) >= 0xBE);
            if (bad) {
                error e(errc::invalid_character, i, string("a character YAML does not allow"));
                return unexpected<error>(std::move(e.locate(text)));
            }
        }
        return detail::YamlParser(v, o).all();
    }

    expected<yaml, yaml::error> yaml::parse(string_view text) noexcept {
        return parse(text, options());
    }

    expected<yaml, yaml::error> yaml::parse(string_view text, const options& o) noexcept {
        auto docs = parse_all(text, o);
        if (!docs) {
            return unexpected<error>(std::move(docs.error()));
        }
        if (docs->size() > 1) {
            size_t at = text.find("\n---");
            error e(errc::syntax, at == std::string_view::npos ? 0 : at + 1, string("a second document where one was expected"));
            return unexpected<error>(std::move(e.locate(text)));
        }
        return docs->empty() ? yaml() : (*docs)[0];
    }

    expected<yaml, yaml::error> yaml::parse(const io::reader& in) {
        return parse(in, options());
    }

    expected<yaml, yaml::error> yaml::parse(const io::reader& in, const options& o) {
        auto all = detail::read_bounded(in, o.max_size);   // max_size + 1 bytes at most read and held
        if (!all) {
            return unexpected<error>(std::move(all.error()));
        }
        return parse(*all, o);
    }

    async::task<expected<yaml, yaml::error>> yaml::async_parse(io::reader in, options o) noexcept {
        auto all = co_await detail::async_read_bounded(in, o.max_size);
        if (!all) {
            co_return unexpected<error>(std::move(all.error()));
        }
        co_return parse(*all, o);
    }

    namespace detail {
        size_t yaml_unprintable(std::string_view s, size_t i) noexcept {
            auto b = uint8_t(s[i]);
            if (b == 0xC2 && i + 1 < s.size() && uint8_t(s[i + 1]) < 0xA0 && uint8_t(s[i + 1]) != 0x85) {
                return 2;
            }
            if (b == 0xEF && i + 2 < s.size() && uint8_t(s[i + 1]) == 0xBF && uint8_t(s[i + 2]) >= 0xBE) {
                return 3;
            }
            return 0;
        }

        bool yaml_plain_safe(std::string_view s, bool key) noexcept {
            if (s.empty() || yaml_resolve(s) != yaml::kind::string) {
                return false;
            }
            char c = s[0];
            if (c == '-' || c == '?' || c == ':' || c == ',' || c == '[' || c == ']' || c == '{' || c == '}' || c == '#' || c == '&'
                || c == '*' || c == '!' || c == '|' || c == '>' || c == '\'' || c == '"' || c == '%' || c == '@' || c == '`' || c == ' ') {
                return false;
            }
            if (s.back() == ' ' || s.back() == ':' || s.substr(0, 3) == "---" || s.substr(0, 3) == "...") {
                return false;   // a document marker where a document starts
            }
            for (size_t i = 0; i < s.size(); ++i) {
                auto b = uint8_t(s[i]);
                if (b < 0x20 || b == 0x7F) {
                    return false;
                }
                if (s[i] == ':' && i + 1 < s.size() && s[i + 1] == ' ') {
                    return false;
                }
                if (s[i] == '#' && s[i - 1] == ' ') {
                    return false;
                }
                if ((b == 0xC2 && i + 1 < s.size() && (uint8_t(s[i + 1]) == 0x85 || uint8_t(s[i + 1]) == 0xA0)) || yaml_unprintable(s, i)) {
                    return false;   // NEL, NBSP, a character YAML has only escaped
                }
                if (b == 0xEF && i + 2 < s.size() && uint8_t(s[i + 1]) == 0xBB && uint8_t(s[i + 2]) == 0xBF) {
                    return false;   // a byte order mark
                }
                if (b == 0xE2 && i + 2 < s.size() && uint8_t(s[i + 1]) == 0x80 && (uint8_t(s[i + 2]) == 0xA8 || uint8_t(s[i + 2]) == 0xA9)) {
                    return false;   // LS, PS
                }
            }
            (void)key;
            return true;
        }

        void yaml_double_quoted(std::string& out, std::string_view s) noexcept {
            static constexpr char digits[] = "0123456789abcdef";
            out += '"';
            namespace text_simd = sgcl::detail::text_simd;
            for (size_t i = 0; i < s.size(); ++i) {
                // the bytes written as they are, up to the next one to look
                // at (a quote, a backslash, a control, DEL, the lead bytes
                // C2, E2 and EF), sixteen a step
                size_t q = size_t(text_simd::find_if(
                                      s.data() + i, s.data() + s.size(),
#if defined(SGCL_TEXT_SIMD)
                                      [](text_simd::Bytes16 x) {
                                          return x.below(0x20) | x.eq('"') | x.eq('\\') | x.eq(0x7F) | x.eq(0xC2) | x.eq(0xE2) | x.eq(0xEF);
                                      },
#else
                                      nullptr,
#endif
                                      [](uint8_t c) { return c < 0x20 || c == '"' || c == '\\' || c == 0x7F || c == 0xC2 || c == 0xE2 || c == 0xEF; })
                                  - s.data());
                out.append(s.data() + i, q - i);
                i = q;
                if (i == s.size()) {
                    break;
                }
                auto b = uint8_t(s[i]);
                switch (s[i]) {
                    case '"': out += "\\\""; continue;
                    case '\\': out += "\\\\"; continue;
                    case '\n': out += "\\n"; continue;
                    case '\t': out += "\\t"; continue;
                    case '\r': out += "\\r"; continue;
                    case '\0': out += "\\0"; continue;
                    default: break;
                }
                if (b < 0x20 || b == 0x7F) {
                    out += "\\x";
                    out += digits[b >> 4];
                    out += digits[b & 15];
                } else if (b == 0xC2 && i + 1 < s.size() && (uint8_t(s[i + 1]) == 0x85 || uint8_t(s[i + 1]) == 0xA0)) {
                    out += uint8_t(s[i + 1]) == 0x85 ? "\\N" : "\\_";
                    ++i;
                } else if (size_t k = yaml_unprintable(s, i)) {
                    if (k == 2) {
                        out += "\\x";
                        out += digits[uint8_t(s[i + 1]) >> 4];
                        out += digits[uint8_t(s[i + 1]) & 15];
                    } else {
                        out += uint8_t(s[i + 2]) == 0xBE ? "\\uFFFE" : "\\uFFFF";
                    }
                    i += k - 1;
                } else if (b == 0xE2 && i + 2 < s.size() && uint8_t(s[i + 1]) == 0x80 && (uint8_t(s[i + 2]) == 0xA8 || uint8_t(s[i + 2]) == 0xA9)) {
                    out += uint8_t(s[i + 2]) == 0xA8 ? "\\L" : "\\P";
                    i += 2;
                } else if (b == 0xEF && i + 2 < s.size() && uint8_t(s[i + 1]) == 0xBB && uint8_t(s[i + 2]) == 0xBF) {
                    out += "\\uFEFF";
                    i += 2;
                } else {
                    out += s[i];
                }
            }
            out += '"';
        }

        bool yaml_literal(std::string_view s) noexcept {
            if (s.find('\n') == std::string_view::npos || s.find_first_not_of('\n') == std::string_view::npos) {
                return false;
            }
            for (size_t i = 0; i < s.size(); ++i) {
                auto b = uint8_t(s[i]);
                if ((b < 0x20 && s[i] != '\n' && s[i] != '\t') || b == 0x7F) {
                    return false;
                }
                if ((b == 0xC2 && i + 1 < s.size() && uint8_t(s[i + 1]) == 0x85) || yaml_unprintable(s, i)) {
                    return false;
                }
                if (b == 0xE2 && i + 2 < s.size() && uint8_t(s[i + 1]) == 0x80 && (uint8_t(s[i + 2]) == 0xA8 || uint8_t(s[i + 2]) == 0xA9)) {
                    return false;
                }
                if (b == 0xEF && i + 2 < s.size() && uint8_t(s[i + 1]) == 0xBB && uint8_t(s[i + 2]) == 0xBF) {
                    return false;
                }
            }
            // a line of the text that would end the block: --- or ... at the
            // start of a line is fine indented; a leading tab is not
            size_t first = s.find_first_not_of('\n');
            return s[first] != '\t';
        }

        void YamlWriter::scalar(const yaml& y, size_t indent, bool key) {
            std::string tag(y.tag().as_string_view());
            if (!tag.empty()) {
                _tag(tag);
                out += ' ';
            }
            if (y.is_string()) {
                auto s = y._text();
                std::string_view v = s.as_string_view();
                if (yaml_plain_safe(v, key)) {
                    out.append(v);
                } else if (!key && yaml_literal(v)) {
                    size_t trailing = v.size() - (v.find_last_not_of('\n') + 1);
                    out += '|';
                    size_t first = v.find_first_not_of('\n');
                    if (v[first] == ' ') {
                        out += '2';
                    }
                    out += trailing == 0 ? "-" : trailing == 1 ? "" : "+";
                    out += '\n';
                    size_t at = 0;
                    std::string_view body = v.substr(0, v.size() - (trailing ? 1 : 0));
                    while (at <= body.size()) {
                        size_t nl = body.find('\n', at);
                        std::string_view line = body.substr(at, nl == std::string_view::npos ? std::string_view::npos : nl - at);
                        if (!line.empty()) {
                            out.append(indent, ' ');
                            out.append(line);
                        }
                        if (nl == std::string_view::npos) {
                            break;
                        }
                        out += '\n';
                        at = nl + 1;
                    }
                    return;   // the caller's line break ends the last line
                } else {
                    yaml_double_quoted(out, v);
                }
                return;
            }
            auto t = y.text();
            if (y.is_null() && t.empty()) {
                out += "null";
                return;
            }
            out.append(t.as_string_view());
        }

        bool YamlWriter::_uri_char(char c) noexcept {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '#' || c == ';'
                || c == '/' || c == '?' || c == ':' || c == '@' || c == '&' || c == '=' || c == '+' || c == '$' || c == ','
                || c == '_' || c == '.' || c == '!' || c == '~' || c == '*' || c == '\'' || c == '(' || c == ')' || c == '['
                || c == ']';
        }

        bool YamlWriter::_shorthand(std::string_view s) noexcept {
            if (s.empty()) {
                return false;
            }
            for (char c : s) {
                if (!_uri_char(c) || c == '!' || c == ',' || c == '[' || c == ']') {
                    return false;
                }
            }
            return true;
        }

        void YamlWriter::_tag(const std::string& tag) {
            std::string_view core = "tag:yaml.org,2002:";
            std::string_view t = tag;
            if (t.substr(0, core.size()) == core && _shorthand(t.substr(core.size()))) {
                out += "!!";
                out.append(t.substr(core.size()));
                return;
            }
            if (t.size() > 1 && t[0] == '!' && _shorthand(t.substr(1))) {
                out.append(t);
                return;
            }
            static constexpr char digits[] = "0123456789ABCDEF";
            out += "!<";
            for (char c : t) {
                if (_uri_char(c)) {
                    out += c;
                } else {
                    out += '%';
                    out += digits[uint8_t(c) >> 4];
                    out += digits[uint8_t(c) & 15];
                }
            }
            out += '>';
        }

        void YamlWriter::flow(const yaml& top) {
            struct Frame {
                const yaml* node;
                size_t at;
            };
            std::vector<Frame> stack;
            auto one = [&](const yaml& y) {
                std::string tag(y.tag().as_string_view());
                if (!tag.empty()) {
                    _tag(tag);
                    out += ' ';
                }
                if (y.is_sequence()) {
                    out += '[';
                    stack.push_back({&y, 0});
                } else if (y.is_mapping()) {
                    out += '{';
                    stack.push_back({&y, 0});
                } else if (y.is_string()) {
                    auto s = y._text();
                    if (yaml_plain_safe(s.as_string_view(), true) && s.as_string_view().find_first_of(",[]{}") == std::string_view::npos) {
                        out.append(s.as_string_view());
                    } else {
                        yaml_double_quoted(out, s.as_string_view());
                    }
                } else if (y.is_null() && y.text().empty()) {
                    out += "null";
                } else {
                    out.append(y.text().as_string_view());
                }
            };
            one(top);
            while (!stack.empty()) {
                Frame& f = stack.back();
                const yaml* n = f.node;
                bool seq = n->is_sequence();
                size_t count = seq ? n->size() : n->size() * 2;
                if (f.at == count) {
                    out += seq ? ']' : '}';
                    stack.pop_back();
                    continue;
                }
                size_t i = f.at++;
                if (seq) {
                    if (i) {
                        out += ", ";
                    }
                    one(n->elements()[i]);
                } else {
                    if (i % 2 == 0) {
                        if (i) {
                            out += ", ";
                        }
                        out += "? ";
                        one(n->members()[i / 2].key);
                    } else {
                        out += ": ";
                        one(n->members()[i / 2].value);
                    }
                }
            }
        }

        void YamlWriter::document(const yaml& top) {
            struct Frame {
                const yaml* node;
                size_t indent;
                size_t at;
                bool inline_first;   // the first entry's line has its prefix already
                bool in_value;       // a complex key written: its value next
            };
            std::vector<Frame> stack;
            auto value_after = [&](const yaml& v, size_t indent, bool after_dash) {
                // what follows "- " or "key:": a scalar on the line, or a collection
                std::string tag(v.tag().as_string_view());
                if (_compact(v)) {
                    if (!tag.empty()) {
                        if (!after_dash) {
                            out += ' ';
                        }
                        _tag(tag);
                        out += '\n';
                        stack.push_back({&v, indent, 0, false, false});
                        return;
                    }
                    if (after_dash) {
                        stack.push_back({&v, indent, 0, true, false});
                    } else {
                        out += '\n';
                        stack.push_back({&v, indent, 0, false, false});
                    }
                    return;
                }
                if (!after_dash) {
                    out += ' ';
                }
                if (v.is_sequence() || v.is_mapping()) {
                    flow(v);
                } else {
                    scalar(v, indent, false);
                }
                out += '\n';
            };
            if (!_compact(top)) {
                if (top.is_sequence() || top.is_mapping()) {
                    flow(top);
                } else {
                    scalar(top, 2, false);
                }
                out += '\n';
                return;
            }
            std::string top_tag(top.tag().as_string_view());
            if (!top_tag.empty()) {
                _tag(top_tag);
                out += '\n';
            }
            stack.push_back({&top, 0, 0, false, false});
            while (!stack.empty()) {
                Frame& f = stack.back();
                const yaml* n = f.node;
                if (f.at == n->size()) {
                    stack.pop_back();
                    continue;
                }
                size_t i = f.at;
                size_t indent = f.indent;
                bool first_inline = f.inline_first && i == 0 && !f.in_value;
                if (n->is_sequence()) {
                    ++f.at;
                    if (!first_inline) {
                        out.append(indent, ' ');
                    }
                    out += "- ";
                    value_after(n->elements()[i], indent + 2, true);
                    continue;
                }
                const yaml::member& m = n->members()[i];
                bool complex = (m.key.is_sequence() || m.key.is_mapping()) && !m.key.empty();
                if (f.in_value) {
                    // the value of a complex key
                    f.in_value = false;
                    ++f.at;
                    out.append(indent, ' ');
                    out += ':';
                    value_after(m.value, indent + 2, false);
                    continue;
                }
                if (!first_inline) {
                    out.append(indent, ' ');
                }
                if (complex) {
                    out += "? ";
                    f.in_value = true;
                    std::string key_tag(m.key.tag().as_string_view());
                    if (!key_tag.empty()) {
                        _tag(key_tag);
                        out += '\n';
                        stack.push_back({&m.key, indent + 2, 0, false, false});
                    } else {
                        stack.push_back({&m.key, indent + 2, 0, true, false});
                    }
                    continue;
                }
                ++f.at;
                // the key as written (one line: quoted, escaped, its
                // tag before it); an implicit key is at most 1024
                // characters (§7.4.2), so a longer one is written again
                // as an explicit "? " key
                const size_t key_at = out.size();
                if (m.key.is_sequence() || m.key.is_mapping()) {
                    flow(m.key);
                } else {
                    scalar(m.key, indent + 2, true);
                }
                if (out.size() - key_at > 1000) {
                    out.resize(key_at);
                    out += "? ";
                    if (m.key.is_sequence() || m.key.is_mapping()) {
                        flow(m.key);
                    } else {
                        scalar(m.key, indent + 2, true);
                    }
                    out += '\n';
                    out.append(indent, ' ');
                }
                out += ':';
                value_after(m.value, indent + 2, false);
            }
        }
    }

    string yaml::to_string() const {
        detail::YamlWriter w;
        w.document(*this);
        if (w.out.size() > string::max_size()) {
            throw length_error("sgcl::encoding::yaml: a text longer than a string can hold");
        }
        return string(w.out);
    }

    yaml yaml::from_json(const json& top) noexcept {
        struct Frame {
            const json* src;
            size_t next;
            vector<yaml> items;
        };
        auto scalar = [](const json& j, bool& container) -> yaml {
            container = false;
            switch (j.type()) {
                case json::kind::null: return yaml();
                case json::kind::boolean: return yaml(j.as_bool(false));
                case json::kind::number:
                    if (j.is_int()) {
                        return yaml(j.as_int(0));
                    }
                    if (j.is_uint()) {
                        return yaml(j.as_uint(0));
                    }
                    if (auto t = j.number_text()) {
                        auto k = detail::yaml_resolve(t->as_string_view());
                        if (k == kind::integer || k == kind::floating) {
                            return detail::YamlAccess::scalar(k, *t);
                        }
                    }
                    return yaml(j.as_double(0.0));
                case json::kind::string: return yaml(j.as_string());
                default:
                    container = true;
                    return yaml();
            }
        };
        bool container;
        yaml first = scalar(top, container);
        if (!container) {
            return first;
        }
        vector<Frame> stack;
        stack.push_back(Frame{&top, 0, {}});
        yaml result;
        while (!stack.empty()) {
            Frame& f = stack.back();
            size_t n = f.src->size();
            if (f.next == n) {
                yaml made;
                if (f.src->type() == json::kind::array) {
                    made = sequence(f.items);
                } else {
                    vector<member> ms;
                    auto src = f.src->members();
                    for (size_t i = 0; i < n; ++i) {
                        ms.push_back(member{yaml(src[i].key), f.items[i]});
                    }
                    made = mapping(ms);
                }
                stack.pop_back();
                if (stack.empty()) {
                    result = made;
                } else {
                    stack.back().items.push_back(made);
                }
                continue;
            }
            const json& child = f.src->type() == json::kind::array ? f.src->elements()[f.next] : f.src->members()[f.next].value;
            ++f.next;
            yaml c = scalar(child, container);
            if (container) {
                stack.push_back(Frame{&child, 0, {}});
            } else {
                f.items.push_back(c);
            }
        }
        return result;
    }

    namespace detail {
        string yaml_json_key(const yaml& k) noexcept {
            if (k.is_string()) {
                return k.as_string();
            }
            if (k.is_sequence() || k.is_mapping()) {
                YamlWriter w;
                w.flow(k);
                return string(w.out);
            }
            if (k.is_integer()) {
                if (k.is_int()) {
                    return string(std::to_string(k.as_int(0)));
                }
                if (k.is_uint()) {
                    return string(std::to_string(k.as_uint(0)));
                }
                return string(yaml_wide_text(k.text().as_string_view()));
            }
            return k.text();
        }

        json YamlAccess::to_json(const yaml& top, bool* collided) noexcept {
            struct Frame {
                const yaml* src;
                size_t next;
                vector<json> items;
            };
            auto scalar = [](const yaml& y, bool& container) -> json {
                container = false;
                switch (y.type()) {
                    case yaml::kind::null: return json();
                    case yaml::kind::boolean: return json(y.as_bool(false));
                    case yaml::kind::integer: {
                        if (y.is_int()) {
                            return json(y.as_int(0));
                        }
                        if (y.is_uint()) {
                            return json(y.as_uint(0));
                        }
                        // past 64 bits: a decimal kept exact as its digits
                        // (as json::parse keeps such a number), 0x and 0o
                        // as the nearest double
                        const string t = y.text();
                        const std::string_view v = t.as_string_view();
                        if (!(v.size() > 2 && v[0] == '0' && (v[1] == 'x' || v[1] == 'o'))) {
                            return JsonAccess::number_text(string(yaml_decimal_text(v)));
                        }
                        double d = y.as_double(0.0);
                        return std::isfinite(d) ? json(d) : json();
                    }
                    case yaml::kind::floating: {
                        double d = y.as_double(0);
                        return std::isfinite(d) ? json(d) : json();
                    }
                    case yaml::kind::string: return json(y.as_string());
                    default:
                        container = true;
                        return json();
                }
            };
            bool container;
            json first = scalar(top, container);
            if (!container) {
                return first;
            }
            vector<Frame> stack;
            stack.push_back(Frame{&top, 0, {}});
            json result;
            while (!stack.empty()) {
                Frame& f = stack.back();
                size_t n = f.src->size();
                if (f.next == n) {
                    json made;
                    if (f.src->is_sequence()) {
                        made = json::array(f.items);
                    } else if (n == 0) {
                        made = json::object({});
                    } else {
                        json::builder b;
                        auto ms = f.src->members();
                        for (size_t i = 0; i < n; ++i) {
                            b.set(yaml_json_key(ms[i].key), f.items[i]);
                        }
                        made = b.build();
                        if (collided && made.size() != n) {
                            *collided = true;   // two keys gave one: the builder kept the last
                        }
                    }
                    stack.pop_back();
                    if (stack.empty()) {
                        result = made;
                    } else {
                        stack.back().items.push_back(made);
                    }
                    continue;
                }
                const yaml* child = f.src->is_sequence() ? f.src->_elements() + f.next : &f.src->_members()[f.next].value;
                ++f.next;
                json j = scalar(*child, container);
                if (container) {
                    stack.push_back(Frame{child, 0, {}});
                } else {
                    f.items.push_back(j);
                }
            }
            return result;
        }
    }

    json yaml::to_json() const noexcept {
        return detail::YamlAccess::to_json(*this, nullptr);
    }
}

namespace sgcl::inline v1::encoding {
    yaml yaml::operator[](string_view key) const noexcept {
        // what _find(yaml(string(key))) finds, without the node: a string
        // key with no tag of these characters (_equals of two such)
        if (_kind != kind::mapping) {
            return yaml();
        }
        const member* m = _members();
        for (size_t i = 0; i < _bits; ++i) {
            const yaml& k = m[i].key;
            if (k._kind == kind::string && !(k._flags & Tagged) && k._text().as_string_view() == key) {
                return m[i].value;
            }
        }
        return yaml();
    }

    yaml yaml::_at(const yaml& key) const noexcept {
        size_t i = _find(key);
        return i == size_t(-1) ? yaml() : _members()[i].value;
    }

    namespace detail {
        auto YamlParser::_failure() noexcept -> unexpected<error> {
            error e = _e;
            return unexpected<error>(std::move(e.locate(_text)));
        }

        bool YamlParser::_ends_node(YamlTok t) noexcept {
            return t == YamlTok::key || t == YamlTok::value || t == YamlTok::block_end || t == YamlTok::flow_entry
                || t == YamlTok::flow_sequence_end || t == YamlTok::flow_mapping_end || t == YamlTok::document_start
                || t == YamlTok::document_end || t == YamlTok::stream_end || t == YamlTok::block_entry;
        }
    }
}

namespace sgcl::inline v1::encoding {
    yaml yaml::sequence(const vector<yaml>& elements) noexcept {
        return detail::YamlAccess::collection(kind::sequence, detail::YamlAccess::buffer(elements.data(), elements.size()), elements.size());
    }

    yaml yaml::mapping(const vector<member>& members) noexcept {
        return detail::YamlAccess::collection(kind::mapping, detail::YamlAccess::buffer(members.data(), members.size()), members.size());
    }

    expected<vector<yaml>, yaml::error> yaml::parse_all(string_view text) noexcept {
        return parse_all(text, options());
    }

    async::task<expected<yaml, yaml::error>> yaml::async_parse(io::reader in) noexcept {
        return async_parse(std::move(in), options());
    }
}
