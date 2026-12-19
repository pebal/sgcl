//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/imap/types.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>

#include <sgcl/net/imap/types.h>
#include <src/net/imap/detail/syntax.h>
#include <algorithm>
#include <stdexcept>
#include <vector>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace sgcl::inline v1::net::imap {
    auto sequence_set::expand(uint32_t largest) const noexcept -> vector<uint32_t> {
        std::vector<pair<uint32_t, uint32_t>> spans;
        spans.reserve(_ranges.size());
        for (const auto& r : _ranges) {
            uint32_t a = r.first ? r.first : largest;
            uint32_t b = r.last ? r.last : largest;
            if (a > b) {
                std::swap(a, b);
            }
            if (a == 0) {
                a = 1;
            }
            b = std::min(b, largest);
            if (a <= b) {
                spans.emplace_back(a, b);
            }
        }
        std::sort(spans.begin(), spans.end());
        size_t w = 0;
        uint64_t total = 0;
        for (size_t i = 0; i < spans.size(); ++i) {
            if (w && uint64_t(spans[i].first) <= uint64_t(spans[w - 1].second) + 1) {
                if (spans[i].second > spans[w - 1].second) {
                    total += spans[i].second - spans[w - 1].second;
                    spans[w - 1].second = spans[i].second;
                }
            } else {
                total += uint64_t(spans[i].second - spans[i].first) + 1;
                spans[w++] = spans[i];
            }
        }
        vector<uint32_t> out;
        out.reserve(size_t(total));
        for (size_t i = 0; i < w; ++i) {
            for (uint64_t n = spans[i].first; n <= spans[i].second; ++n) {
                out.push_back(uint32_t(n));
            }
        }
        return out;
    }

    bool operator==(const sequence_set& a, const sequence_set& b) noexcept {
        if (a._saved != b._saved || a._ranges.size() != b._ranges.size()) {
            return false;
        }
        for (size_t i = 0; i < a._ranges.size(); ++i) {
            if (a._ranges[i].first != b._ranges[i].first || a._ranges[i].last != b._ranges[i].last) {
                return false;
            }
        }
        return true;
    }

    auto address::email() const noexcept -> string {
        if (host.empty()) {
            return mailbox;
        }
        return mailbox + "@" + host;
    }

    auto body_structure::parameter(string_view name) const noexcept -> string {
        for (const auto& [k, v] : parameters) {
            if (detail::iequal(k.as_string_view(), name)) {
                return v;
            }
        }
        return string();
    }

    auto body_structure::filename() const noexcept -> string {
        for (const auto& [k, v] : disposition_parameters) {
            if (detail::iequal(k.as_string_view(), "filename")) {
                return v;
            }
        }
        return parameter("name");
    }

    auto message::section(string_view part) const noexcept -> optional<string> {
        for (const auto& [k, v] : sections) {
            if (detail::iequal(k.as_string_view(), part)) {
                return v;
            }
        }
        return nullopt;
    }

    bool message::has_flag(string_view f) const noexcept {
        for (const auto& x : flags) {
            if (detail::iequal(x.as_string_view(), f)) {
                return true;
            }
        }
        return false;
    }

    bool list_entry::has_attribute(string_view a) const noexcept {
        for (const auto& x : attributes) {
            if (detail::iequal(x.as_string_view(), a)) {
                return true;
            }
        }
        return false;
    }
}

namespace sgcl::inline v1::net::imap {
    sequence_set::sequence_set(const vector<uint32_t>& numbers) noexcept {
        std::vector<uint32_t> v(numbers.begin(), numbers.end());
        std::sort(v.begin(), v.end());
        size_t i = 0;
        while (i < v.size()) {
            size_t j = i;
            while (j + 1 < v.size() && (v[j + 1] == v[j] || v[j + 1] == v[j] + 1)) {
                ++j;
            }
            add(v[i], v[j]);
            i = j + 1;
        }
    }

    sequence_set::sequence_set(string_view text) {
        auto s = _parse(text);
        if (!s) {
            throw std::invalid_argument("imap::sequence_set: not a sequence set: " + std::string(text));
        }
        *this = *s;
    }

    void sequence_set::add(uint32_t first, uint32_t last) noexcept {
        if (first == 0 && last != 0) {
            std::swap(first, last);
        }
        if (first != 0 && last != 0 && last < first) {
            std::swap(first, last);
        }
        _ranges.push_back(Range{first, last});
    }

    bool sequence_set::contains(uint32_t n, uint32_t largest) const noexcept {
        for (const auto& r : _ranges) {
            uint32_t a = r.first ? r.first : largest;
            uint32_t b = r.last ? r.last : largest;
            if (a > b) {
                std::swap(a, b);
            }
            if (n >= a && n <= b) {
                return true;
            }
        }
        return false;
    }

    auto sequence_set::to_string() const noexcept -> string {
        if (_saved) {
            return string("$");
        }
        std::string out;
        for (size_t i = 0; i < _ranges.size(); ++i) {
            if (i) {
                out += ',';
            }
            _put(out, _ranges[i].first);
            if (_ranges[i].last != _ranges[i].first) {
                out += ':';
                _put(out, _ranges[i].last);
            }
        }
        return string(out);
    }

    auto sequence_set::ranges() const noexcept -> vector<pair<uint32_t, uint32_t>> {
        vector<pair<uint32_t, uint32_t>> out;
        for (const auto& r : _ranges) {
            out.push_back(pair<uint32_t, uint32_t>(r.first, r.last));
        }
        return out;
    }

    optional<uint32_t> copy_result::destination_of(uint32_t uid) const noexcept {
        if (uid == 0) {
            return nullopt;
        }
        // the place of uid in source: the UIDs of the ranges before its
        // own, then its offset in that one (each range ascending, as the
        // pairs run); a "*" has no count, so no place past it
        uint64_t at = 0;
        bool found = false;
        for (const auto& r : source._ranges) {
            if (r.first == 0 || r.last == 0) {
                return nullopt;
            }
            const uint32_t lo = std::min(r.first, r.last);
            const uint32_t hi = std::max(r.first, r.last);
            if (uid >= lo && uid <= hi) {
                at += uid - lo;
                found = true;
                break;
            }
            at += uint64_t(hi) - lo + 1;
        }
        if (!found) {
            return nullopt;
        }
        // the UID at that place of destination
        for (const auto& r : destination._ranges) {
            if (r.first == 0 || r.last == 0) {
                return nullopt;
            }
            const uint32_t lo = std::min(r.first, r.last);
            const uint64_t n = uint64_t(std::max(r.first, r.last)) - lo + 1;
            if (at < n) {
                return uint32_t(lo + at);
            }
            at -= n;
        }
        return nullopt;
    }

    optional<sequence_set> sequence_set::_parse(std::string_view text) noexcept {
        sequence_set out;
        if (text == "$") {
            out._saved = true;
            return out;
        }
        detail::Lexer x(text);
        if (!out._read(x) || !x.at_end()) {
            return nullopt;
        }
        return out;
    }

    void sequence_set::_put(std::string& out, uint32_t n) {
        if (n == 0) {
            out += '*';
        } else {
            detail::put_number(out, n);
        }
    }

    bool sequence_set::_read(detail::Lexer& x) {
        std::vector<Range> v;
        for (;;) {
            Range r{};
            if (!_one(x, r.first)) {
                return false;
            }
            r.last = r.first;
            if (x.eat(':') && !_one(x, r.last)) {
                return false;
            }
            if (r.first && r.last && r.last < r.first) {
                std::swap(r.first, r.last);
            }
            v.push_back(r);
            if (!x.eat(',')) {
                break;
            }
            if (v.size() > 100000) {
                return false;
            }
        }
        _ranges = vector<Range>(v.begin(), v.end());
        return true;
    }

    bool sequence_set::_one(detail::Lexer& x, uint32_t& n) {
        if (x.eat('*')) {
            n = 0;
            return true;
        }
        return x.nz_number(n);
    }

    auto message::text() const noexcept -> string {
        auto s = section(string());
        return s ? *s : string();
    }
}
