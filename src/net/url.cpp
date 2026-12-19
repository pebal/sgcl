//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/url.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/byte_class.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/utf8.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/error.h>
#include <sgcl/txt/percent.h>

#include <sgcl/net/url.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/txt/idna.h>
#include <src/core/detail/text_simd.h>
#include <src/net/detail/url_text.h>
#include <charconv>
#include <cstring>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::net {
    auto query_params::get_all(string_view name) const noexcept -> vector<string> {
        vector<string> out;
        for (auto& p : _pairs) {
            if (p.first == name) {
                out.push_back(p.second);
            }
        }
        return out;
    }

    namespace detail {
        optional<std::string_view> origin_form_path(std::string_view host, std::string_view target) noexcept {
            // the host
            size_t colon = host.find(':');
            std::string_view name = host.substr(0, colon);
            if (colon != std::string_view::npos) {
                auto port = host.substr(colon + 1);
                if (port.empty() || port.size() > 5) {
                    return nullopt;
                }
                unsigned value = 0;
                for (char c : port) {
                    if (!url_digit(uint8_t(c))) {
                        return nullopt;
                    }
                    value = value * 10 + unsigned(c - '0');
                }
                if (value > 65535) {
                    return nullopt;
                }
            }
            if (name.empty()) {
                return nullopt;
            }
            uint8_t odd = 0;   // the parser's host loop: its table, a byte a load
            for (char c : name) {
                odd |= url_bytes.kind[uint8_t(c)];
            }
            if (odd & UrlBytes::NotHost) {
                return nullopt;
            }
            if (uint32_t address; url_ends_in_number(name) && !url_parse_ipv4(name, address)) {
                return nullopt;   // case matters to neither: the parser gives them the host lowered
            }
            // the target
            if (target.empty() || target[0] != '/' || (target.size() > 1 && target[1] == '/')) {
                return nullopt;
            }
            size_t end = target.find('?');
            if (end == std::string_view::npos) {
                end = target.size();
            }
            size_t segment = 1;   // where the current segment starts (after its '/')
            for (size_t i = 1; i <= end; ++i) {
                if (i == end || target[i] == '/') {
                    auto s = target.substr(segment, i - segment);
                    if (s == "." || s == "..") {
                        return nullopt;
                    }
                    segment = i + 1;
                    continue;
                }
                unsigned char c = static_cast<unsigned char>(target[i]);
                if (c <= 0x20 || c >= 0x7F || c == '%' || c == '\\' || c == '#' || c == '"' || c == '<' || c == '>' || c == '`' || c == '{' || c == '}') {
                    return nullopt;
                }
            }
            return target.substr(0, end);
        }
    }

    expected<url, io::error> url::with_query(const net::query_params& params) const noexcept {
        // the URLSearchParams update steps: the serialization, or no
        // query for an empty one. Pairs written past the limit (a URL's
        // query_params may be) are refused before they are written
        if (params._size > detail::UrlMaxSize) {
            return unexpected(detail::net_error(errc::invalid_url, "set URL query"));
        }
        auto r = _record();
        auto s = params.to_string();
        r.has_query = !s.empty();
        r.query.assign(s.data(), s.size());
        return detail::url_applied(detail::UrlAccess::made(*this, r, true), "set URL query", s);
    }

    string url::origin() const noexcept {
        const url* u = this;
        auto scheme = _href.as_string_view().substr(0, _scheme_end);
        optional<url> inner;
        if (scheme == "blob") {
            // the URL its path holds, an http or https one: its origin (no
            // blob in it, so no call back into origin)
            auto parsed = parse(path());
            if (!parsed) {
                return string("null");
            }
            inner = std::move(*parsed);
            scheme = inner->_href.as_string_view().substr(0, inner->_scheme_end);
            if (scheme != "http" && scheme != "https") {
                return string("null");
            }
            u = &*inner;
        }
        if (scheme == "http" || scheme == "https" || scheme == "ws" || scheme == "wss" || scheme == "ftp") {
            std::string s(scheme);
            s += "://";
            s += u->_href.as_string_view().substr(u->_host_begin, u->_host_end - u->_host_begin);
            if (u->_port >= 0) {
                s += ':';
                s += std::to_string(u->_port);
            }
            return string(std::string_view(s));
        }
        return string("null");
    }
}

namespace sgcl::inline v1::net {
    auto query_params::get(string_view name) const noexcept -> string {
        for (auto& p : _pairs) {
            if (p.first == name) {
                return p.second;
            }
        }
        return string();
    }

    bool query_params::contains(string_view name) const noexcept {
        for (auto& p : _pairs) {
            if (p.first == name) {
                return true;
            }
        }
        return false;
    }

    namespace detail {
        // The bytes up to the size: every holder of a userinfo is written
        // only by appends into room given at once (url_room), by a move or
        // into an empty string, so nothing of it lies past the size
        void url_wipe(std::string& s) noexcept {
            crypto::detail::secure_zero(s.data(), s.size());
            s.clear();
        }

        // Room for `total` bytes in a string holding a part of a userinfo:
        // moved into a block of that size, the old one zeroed before it goes
        static void url_room(std::string& s, size_t total) noexcept {
            if (total <= s.capacity()) {
                return;
            }
            std::string to;
            to.reserve(total);
            to.append(s);
            url_wipe(s);
            s.swap(to);
        }

        void url_escape(std::string& out, char c, const txt::percent_set& keep) noexcept {
            if (keep.holds(c)) {
                out.push_back(c);
                return;
            }
            static constexpr char Digits[] = "0123456789ABCDEF";
            out.push_back('%');
            out.push_back(Digits[uint8_t(c) >> 4]);
            out.push_back(Digits[uint8_t(c) & 15]);
        }

        void url_escape(std::string& out, std::string_view s, const txt::percent_set& keep) noexcept {
            for (char c : s) {
                url_escape(out, c, keep);
            }
        }

        std::string url_unescape(std::string_view s) noexcept {
            std::string out;
            out.reserve(s.size());
            for (size_t i = 0; i < s.size(); ++i) {
                if (s[i] == '%' && i + 2 < s.size()) {
                    int hi = url_hex(uint8_t(s[i + 1]));
                    int lo = url_hex(uint8_t(s[i + 2]));
                    if (hi >= 0 && lo >= 0) {
                        out.push_back(char(hi * 16 + lo));
                        i += 2;
                        continue;
                    }
                }
                out.push_back(s[i]);
            }
            return out;
        }

        void url_utf8(std::string_view s, std::string& out) noexcept {
            static constexpr std::string_view Replacement = "\xEF\xBF\xBD";
            size_t i = 0;
            while (i < s.size()) {
                uint8_t b = uint8_t(s[i]);
                if (b < 0x80) {
                    out.push_back(char(b));
                    ++i;
                    continue;
                }
                size_t need = 0;
                uint8_t lower = 0x80, upper = 0xBF;
                if (b >= 0xC2 && b <= 0xDF) {
                    need = 1;
                } else if (b >= 0xE0 && b <= 0xEF) {
                    need = 2;
                    lower = b == 0xE0 ? 0xA0 : 0x80;
                    upper = b == 0xED ? 0x9F : 0xBF;
                } else if (b >= 0xF0 && b <= 0xF4) {
                    need = 3;
                    lower = b == 0xF0 ? 0x90 : 0x80;
                    upper = b == 0xF4 ? 0x8F : 0xBF;
                } else {
                    out += Replacement;
                    ++i;
                    continue;
                }
                size_t j = i + 1, seen = 0;
                while (seen < need && j < s.size() && uint8_t(s[j]) >= lower && uint8_t(s[j]) <= upper) {
                    lower = 0x80;
                    upper = 0xBF;
                    ++j;
                    ++seen;
                }
                if (seen == need) {
                    out.append(s.substr(i, need + 1));
                } else {
                    out += Replacement;
                }
                i = j;
            }
        }

        bool url_utf8_valid(std::string_view s) noexcept {
            for (unsigned char c : s) {
                if (c >= 0x80) {
                    return utf8::valid(s);
                }
            }
            return true;
        }

        bool url_ascii_iequal(std::string_view a, std::string_view b) noexcept {
            if (a.size() != b.size()) {
                return false;
            }
            for (size_t i = 0; i < a.size(); ++i) {
                if (url_lower(uint8_t(a[i])) != url_lower(uint8_t(b[i]))) {
                    return false;
                }
            }
            return true;
        }

        int64_t url_ipv4_number(std::string_view s) noexcept {
            if (s.empty()) {
                return -1;
            }
            int radix = 10;
            if (s.size() >= 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
                s.remove_prefix(2);
                radix = 16;
            } else if (s.size() >= 2 && s[0] == '0') {
                s.remove_prefix(1);
                radix = 8;
            }
            if (s.empty()) {
                return 0;
            }
            constexpr int64_t Past = (int64_t(1) << 32) + 1;
            int64_t v = 0;
            for (char ch : s) {
                int d = url_hex(uint8_t(ch));
                if (d < 0 || d >= radix) {
                    return -1;
                }
                v = v * radix + d;
                if (v > Past) {
                    v = Past;
                }
            }
            return v;
        }

        bool url_ends_in_number(std::string_view s) noexcept {
            if (!s.empty() && s.back() == '.') {
                s.remove_suffix(1);
                if (s.empty()) {
                    return false;   // "." alone: one empty part, and that is kept
                }
            }
            auto dot = s.rfind('.');
            std::string_view last = dot == std::string_view::npos ? s : s.substr(dot + 1);
            if (!last.empty() && std::all_of(last.begin(), last.end(), [](char c) { return url_digit(uint8_t(c)); })) {
                return true;
            }
            return url_ipv4_number(last) >= 0;
        }

        bool url_parse_ipv4(std::string_view s, uint32_t& out) noexcept {
            std::string_view parts[5];
            size_t count = 0;
            size_t from = 0;
            for (;;) {
                auto dot = s.find('.', from);
                std::string_view part = s.substr(from, dot == std::string_view::npos ? std::string_view::npos : dot - from);
                if (count == 5) {
                    return false;
                }
                parts[count++] = part;
                if (dot == std::string_view::npos) {
                    break;
                }
                from = dot + 1;
            }
            if (parts[count - 1].empty() && count > 1) {
                --count;
            }
            if (count > 4) {
                return false;
            }
            int64_t numbers[4];
            for (size_t i = 0; i < count; ++i) {
                numbers[i] = url_ipv4_number(parts[i]);
                if (numbers[i] < 0) {
                    return false;
                }
            }
            for (size_t i = 0; i + 1 < count; ++i) {
                if (numbers[i] > 255) {
                    return false;
                }
            }
            if (numbers[count - 1] >= (int64_t(1) << (8 * (5 - count)))) {
                return false;
            }
            uint64_t v = uint64_t(numbers[count - 1]);
            for (size_t i = 0; i + 1 < count; ++i) {
                v += uint64_t(numbers[i]) << (8 * (3 - i));
            }
            out = uint32_t(v);
            return true;
        }

        char* url_write_ipv4(uint32_t v, char* out) noexcept {
            for (int i = 3; i >= 0; --i) {
                out = std::to_chars(out, out + 3, (v >> (8 * i)) & 0xff).ptr;
                if (i) {
                    *out++ = '.';
                }
            }
            return out;
        }

        bool url_parse_ipv6(std::string_view s, uint16_t (&address)[8]) noexcept {
            for (auto& piece : address) {
                piece = 0;
            }
            size_t n = s.size();
            size_t p = 0;
            int piece_index = 0;
            int compress = -1;
            auto at = [&](size_t i) -> int { return i < n ? uint8_t(s[i]) : -1; };
            if (at(p) == ':') {
                if (at(p + 1) != ':') {
                    return false;
                }
                p += 2;
                ++piece_index;
                compress = piece_index;
            }
            while (at(p) != -1) {
                if (piece_index == 8) {
                    return false;
                }
                if (at(p) == ':') {
                    if (compress != -1) {
                        return false;
                    }
                    ++p;
                    ++piece_index;
                    compress = piece_index;
                    continue;
                }
                unsigned value = 0;
                size_t length = 0;
                while (length < 4 && url_hex(at(p)) >= 0) {
                    value = value * 16 + unsigned(url_hex(at(p)));
                    ++p;
                    ++length;
                }
                if (at(p) == '.') {
                    if (length == 0) {
                        return false;
                    }
                    p -= length;
                    if (piece_index > 6) {
                        return false;
                    }
                    int numbers_seen = 0;
                    while (at(p) != -1) {
                        int ipv4_piece = -1;
                        if (numbers_seen > 0) {
                            if (at(p) == '.' && numbers_seen < 4) {
                                ++p;
                            } else {
                                return false;
                            }
                        }
                        if (!url_digit(at(p))) {
                            return false;
                        }
                        while (url_digit(at(p))) {
                            int number = at(p) - '0';
                            if (ipv4_piece == -1) {
                                ipv4_piece = number;
                            } else if (ipv4_piece == 0) {
                                return false;
                            } else {
                                ipv4_piece = ipv4_piece * 10 + number;
                            }
                            if (ipv4_piece > 255) {
                                return false;
                            }
                            ++p;
                        }
                        address[piece_index] = uint16_t(address[piece_index] * 0x100 + ipv4_piece);
                        ++numbers_seen;
                        if (numbers_seen == 2 || numbers_seen == 4) {
                            ++piece_index;
                        }
                    }
                    if (numbers_seen != 4) {
                        return false;
                    }
                    break;
                } else if (at(p) == ':') {
                    ++p;
                    if (at(p) == -1) {
                        return false;
                    }
                } else if (at(p) != -1) {
                    return false;
                }
                address[piece_index] = uint16_t(value);
                ++piece_index;
            }
            if (compress != -1) {
                int swaps = piece_index - compress;
                piece_index = 7;
                while (piece_index != 0 && swaps > 0) {
                    std::swap(address[piece_index], address[compress + swaps - 1]);
                    --piece_index;
                    --swaps;
                }
            } else if (piece_index != 8) {
                return false;
            }
            return true;
        }

        char* url_write_ipv6(const uint16_t (&address)[8], char* out) noexcept {
            int compress = -1, best = 1;
            for (int i = 0; i < 8;) {
                if (address[i] != 0) {
                    ++i;
                    continue;
                }
                int j = i;
                while (j < 8 && address[j] == 0) {
                    ++j;
                }
                if (j - i > best) {
                    best = j - i;
                    compress = i;
                }
                i = j;
            }
            static constexpr char Digits[] = "0123456789abcdef";
            *out++ = '[';
            bool ignore0 = false;
            for (int i = 0; i < 8; ++i) {
                if (ignore0 && address[i] == 0) {
                    continue;
                }
                ignore0 = false;
                if (compress == i) {
                    if (i == 0) {
                        *out++ = ':';
                    }
                    *out++ = ':';
                    ignore0 = true;
                    continue;
                }
                unsigned v = address[i];
                bool started = false;
                for (int shift = 12; shift >= 0; shift -= 4) {
                    unsigned d = (v >> shift) & 15;
                    if (d || started || shift == 0) {
                        *out++ = Digits[d];
                        started = true;
                    }
                }
                if (i != 7) {
                    *out++ = ':';
                }
            }
            *out++ = ']';
            return out;
        }

        bool url_domain_to_host(std::string ascii_domain, std::string& out, HostKind& kind) noexcept {
            if (ascii_domain.empty()) {
                return false;
            }
            bool forbidden = false;
            for (char c : ascii_domain) {
                forbidden |= url_forbidden_domain(uint8_t(c));
            }
            if (forbidden) {
                return false;
            }
            if (url_ends_in_number(ascii_domain)) {
                uint32_t v;
                if (!url_parse_ipv4(ascii_domain, v)) {
                    return false;
                }
                url_write_ipv4(v, out);
                kind = HostKind::ipv4;
                return true;
            }
            out = std::move(ascii_domain);
            kind = HostKind::domain;
            return true;
        }

        bool url_parse_host(std::string_view input, bool opaque, std::string& out, HostKind& kind) noexcept {
            out.clear();
            if (!input.empty() && input.front() == '[') {
                if (input.back() != ']' || input.size() < 2) {
                    return false;
                }
                uint16_t address[8];
                if (!url_parse_ipv6(input.substr(1, input.size() - 2), address)) {
                    return false;
                }
                url_write_ipv6(address, out);
                kind = HostKind::ipv6;
                return true;
            }
            if (opaque) {
                for (char c : input) {
                    if (url_forbidden_host(uint8_t(c))) {
                        return false;
                    }
                }
                url_escape(out, input, UrlSets::c0);
                kind = out.empty() ? HostKind::empty : HostKind::opaque;
                return true;
            }
            uint8_t escaped = 0;
            for (unsigned char c : input) {
                escaped |= uint8_t(c >> 7) | uint8_t(c == '%');
            }
            std::string ascii_domain;
            if (!escaped) {
                ascii_domain.assign(input);
                for (auto& c : ascii_domain) {
                    c = url_lower(uint8_t(c));
                }
                return url_domain_to_host(std::move(ascii_domain), out, kind);
            }
            std::string domain;
            url_utf8(url_unescape(input), domain);
            bool ascii = std::all_of(domain.begin(), domain.end(), [](char c) { return uint8_t(c) < 0x80; });
            if (ascii) {
                ascii_domain = domain;
                for (auto& c : ascii_domain) {
                    c = url_lower(uint8_t(c));
                }
            } else {
                if (domain.size() > UrlMaxIdnaSize) {
                    return false;
                }
                auto r = txt::idna::to_ascii(string(std::string_view(domain)), txt::idna::options::whatwg());
                if (!r) {
                    return false;
                }
                ascii_domain.assign(r->data(), r->size());
            }
            return url_domain_to_host(std::move(ascii_domain), out, kind);
        }

        auto UrlParser::run(UrlState state, bool override_given) noexcept -> UrlStep {
            _override = override_given;
            _override_state = state;
            std::string buffer;
            bool at_sign_seen = false, inside_brackets = false, password_token_seen = false;
            const ptrdiff_t n = ptrdiff_t(_in.size());
            auto& url = _url;
            bool special = url_special(url.scheme);
            for (ptrdiff_t p = 0;; ++p) {
                const int c = p < n ? uint8_t(_in[size_t(p)]) : Eof;
                auto next = [&](ptrdiff_t k = 1) -> int { return p + k < n ? uint8_t(_in[size_t(p + k)]) : Eof; };
                switch (state) {
                    case UrlState::scheme_start:
                        if (url_alpha(c)) {
                            buffer.push_back(url_lower(c));
                            state = UrlState::scheme;
                        } else if (!_override) {
                            state = UrlState::no_scheme;
                            --p;
                        } else {
                            return UrlStep::failure;
                        }
                        break;

                    case UrlState::scheme:
                        if (url_alpha(c) || url_digit(c) || c == '+' || c == '-' || c == '.') {
                            buffer.push_back(url_lower(c));
                        } else if (c == ':') {
                            const bool then = url_special(buffer);
                            if (_override) {
                                if (special != then) {
                                    return UrlStep::refused;
                                }
                                if ((url.includes_credentials() || url.port >= 0) && buffer == "file") {
                                    return UrlStep::refused;
                                }
                                if (url.scheme == "file" && url.host_kind == HostKind::empty) {
                                    return UrlStep::refused;
                                }
                            }
                            url.scheme = buffer;
                            special = then;
                            if (_override) {
                                if (url.port == url_default_port(url.scheme)) {
                                    url.port = -1;
                                }
                                return UrlStep::ok;
                            }
                            buffer.clear();
                            if (url.scheme == "file") {
                                state = UrlState::file;
                            } else if (special && _base && _base->scheme == url.scheme) {
                                state = UrlState::special_relative_or_authority;
                            } else if (special) {
                                state = UrlState::special_authority_slashes;
                            } else if (next() == '/') {
                                state = UrlState::path_or_authority;
                                ++p;
                            } else {
                                url.opaque_path = true;
                                url.path.clear();
                                state = UrlState::opaque_path;
                            }
                        } else if (!_override) {
                            buffer.clear();
                            state = UrlState::no_scheme;
                            p = -1;
                        } else {
                            return UrlStep::failure;
                        }
                        break;

                    case UrlState::no_scheme:
                        if (!_base || (_base->opaque_path && c != '#')) {
                            return UrlStep::failure;
                        } else if (_base->opaque_path && c == '#') {
                            url.scheme = _base->scheme;
                            special = url_special(url.scheme);
                            url.opaque_path = true;
                            url.path = _base->path;
                            url.has_query = _base->has_query;
                            url.query = _base->query;
                            url.has_fragment = true;
                            url.fragment.clear();
                            state = UrlState::fragment;
                        } else if (_base->scheme != "file") {
                            state = UrlState::relative;
                            --p;
                        } else {
                            state = UrlState::file;
                            --p;
                        }
                        break;

                    case UrlState::special_relative_or_authority:
                        if (c == '/' && next() == '/') {
                            state = UrlState::special_authority_ignore_slashes;
                            ++p;
                        } else {
                            state = UrlState::relative;
                            --p;
                        }
                        break;

                    case UrlState::path_or_authority:
                        if (c == '/') {
                            state = UrlState::authority;
                        } else {
                            state = UrlState::path;
                            --p;
                        }
                        break;

                    case UrlState::relative:
                        url.scheme = _base->scheme;
                        special = url_special(url.scheme);
                        if (c == '/' || (special && c == '\\')) {
                            state = UrlState::relative_slash;
                        } else {
                            _take_authority(*_base);
                            url.opaque_path = false;
                            url.path = _base->path;
                            url.has_query = _base->has_query;
                            url.query = _base->query;
                            if (c == '?') {
                                _begin_query();
                                state = UrlState::query;
                            } else if (c == '#') {
                                _begin_fragment();
                                state = UrlState::fragment;
                            } else if (c != Eof) {
                                url.has_query = false;
                                url.query.clear();
                                _shorten();
                                state = UrlState::path;
                                --p;
                            }
                        }
                        break;

                    case UrlState::relative_slash:
                        if (special && (c == '/' || c == '\\')) {
                            state = UrlState::special_authority_ignore_slashes;
                        } else if (c == '/') {
                            state = UrlState::authority;
                        } else {
                            _take_authority(*_base);
                            state = UrlState::path;
                            --p;
                        }
                        break;

                    case UrlState::special_authority_slashes:
                        state = UrlState::special_authority_ignore_slashes;
                        if (c == '/' && next() == '/') {
                            ++p;
                        } else {
                            --p;
                        }
                        break;

                    case UrlState::special_authority_ignore_slashes:
                        if (c != '/' && c != '\\') {
                            state = UrlState::authority;
                            --p;
                        }
                        break;

                    case UrlState::authority:
                        if (c == '@') {
                            // The userinfo (DESIGN 1033): no holder of a part of
                            // it grows with it inside (a growth frees the old
                            // block as it is). The buffer took the run in one
                            // append, onto a cleared or zeroed block; the
                            // username and the password get their room exactly
                            // before the escapes, a short one in the string's
                            // own bytes
                            if (at_sign_seen) {
                                url_room(buffer, buffer.size() + 3);
                                buffer.insert(0, "%40");
                            }
                            at_sign_seen = true;
                            size_t user = 0, pass = 0;
                            bool colon = password_token_seen;
                            for (char b : buffer) {
                                if (b == ':' && !colon) {
                                    colon = true;
                                    continue;
                                }
                                (colon ? pass : user) += UrlSets::userinfo.holds(b) ? 1 : 3;
                            }
                            url_room(url.username, url.username.size() + user);
                            url_room(url.password, url.password.size() + pass);
                            for (char b : buffer) {
                                if (b == ':' && !password_token_seen) {
                                    password_token_seen = true;
                                    continue;
                                }
                                url_escape(password_token_seen ? url.password : url.username, b, UrlSets::userinfo);
                            }
                            url_wipe(buffer);   // the userinfo as written, its block reused for the host
                        } else if (c == Eof || c == '/' || c == '?' || c == '#' || (special && c == '\\')) {
                            if (at_sign_seen && buffer.empty()) {
                                return UrlStep::failure;
                            }
                            p -= ptrdiff_t(buffer.size()) + 1;
                            buffer.clear();
                            state = UrlState::host;
                        } else {
                            // A run of the authority: a buffer that must grow
                            // is moved with its old block zeroed (a '\\' of a
                            // scheme that is not special parts a userinfo into
                            // runs, DESIGN 1033)
                            size_t q = size_t(p) + 1;
                            while (q < _in.size() && _in[q] != '@' && _in[q] != '/' && _in[q] != '?' && _in[q] != '#' && _in[q] != '\\') {
                                ++q;
                            }
                            const size_t len = q - size_t(p);
                            if (buffer.size() + len > buffer.capacity()) {
                                url_room(buffer, std::max(buffer.size() + len, 2 * buffer.capacity()));
                            }
                            buffer.append(_in.data() + p, len);
                            p = ptrdiff_t(q) - 1;
                        }
                        break;

                    case UrlState::host:
                    case UrlState::hostname:
                        if (_override && url.scheme == "file") {
                            --p;
                            state = UrlState::file_host;
                        } else if (c == ':' && !inside_brackets) {
                            if (buffer.empty()) {
                                return UrlStep::failure;
                            }
                            if (_override && _override_state == UrlState::hostname) {
                                return UrlStep::failure;
                            }
                            if (!_set_host(buffer, !special)) {
                                return UrlStep::failure;
                            }
                            buffer.clear();
                            state = UrlState::port;
                        } else if (c == Eof || c == '/' || c == '?' || c == '#' || (special && c == '\\')) {
                            --p;
                            if (special && buffer.empty()) {
                                return UrlStep::failure;
                            }
                            if (_override && buffer.empty() && (url.includes_credentials() || url.port >= 0)) {
                                return UrlStep::failure;
                            }
                            if (!_set_host(buffer, !special)) {
                                return UrlStep::failure;
                            }
                            buffer.clear();
                            state = UrlState::path_start;
                            if (_override) {
                                return UrlStep::ok;
                            }
                        } else {
                            if (c == '[') {
                                inside_brackets = true;
                            }
                            if (c == ']') {
                                inside_brackets = false;
                            }
                            p = _run(p, buffer, [](char b) {
                                return b != ':' && b != '/' && b != '?' && b != '#' && b != '\\' && b != '[' && b != ']';
                            });
                        }
                        break;

                    case UrlState::port:
                        if (url_digit(c)) {
                            buffer.push_back(char(c));
                        } else if (c == Eof || c == '/' || c == '?' || c == '#' || (special && c == '\\') || _override) {
                            if (!buffer.empty()) {
                                uint32_t port = 0;
                                for (char d : buffer) {
                                    port = port * 10 + uint32_t(d - '0');
                                    if (port > 65535) {
                                        return UrlStep::failure;
                                    }
                                }
                                url.port = int32_t(port) == url_default_port(url.scheme) ? -1 : int32_t(port);
                                buffer.clear();
                                if (_override) {
                                    return UrlStep::ok;
                                }
                            }
                            if (_override) {
                                // the host setter's "a:": the host set, the port
                                // kept (the standard's failure here is one its
                                // setter drops, the change made standing)
                                return UrlStep::ok;
                            }
                            state = UrlState::path_start;
                            --p;
                        } else {
                            return UrlStep::failure;
                        }
                        break;

                    case UrlState::file:
                        url.scheme = "file";
                        special = true;
                        url.host.clear();
                        url.host_kind = HostKind::empty;
                        if (c == '/' || c == '\\') {
                            state = UrlState::file_slash;
                        } else if (_base && _base->scheme == "file") {
                            url.host = _base->host;
                            url.host_kind = _base->host_kind;
                            url.opaque_path = false;
                            url.path = _base->path;
                            url.has_query = _base->has_query;
                            url.query = _base->query;
                            if (c == '?') {
                                _begin_query();
                                state = UrlState::query;
                            } else if (c == '#') {
                                _begin_fragment();
                                state = UrlState::fragment;
                            } else if (c != Eof) {
                                url.has_query = false;
                                url.query.clear();
                                if (!url_starts_with_drive_letter(_in.substr(size_t(p)))) {
                                    _shorten();
                                } else {
                                    url.path.clear();
                                }
                                state = UrlState::path;
                                --p;
                            }
                        } else {
                            state = UrlState::path;
                            --p;
                        }
                        break;

                    case UrlState::file_slash:
                        if (c == '/' || c == '\\') {
                            state = UrlState::file_host;
                        } else {
                            if (_base && _base->scheme == "file") {
                                url.host = _base->host;
                                url.host_kind = _base->host_kind;
                                if (!url_starts_with_drive_letter(_in.substr(size_t(std::min(p, n))))
                                    && _base->segments() > 0 && url_normalized_drive_letter(_base->first_segment())) {
                                    url.path += '/';
                                    url.path += _base->first_segment();
                                }
                            }
                            state = UrlState::path;
                            --p;
                        }
                        break;

                    case UrlState::file_host:
                        if (c == Eof || c == '/' || c == '\\' || c == '?' || c == '#') {
                            --p;
                            if (!_override && url_drive_letter(buffer)) {
                                state = UrlState::path;   // the buffer is the path's first segment
                            } else if (buffer.empty()) {
                                url.host.clear();
                                url.host_kind = HostKind::empty;
                                if (_override) {
                                    return UrlStep::ok;
                                }
                                state = UrlState::path_start;
                            } else {
                                if (!_set_host(buffer, !special)) {
                                    return UrlStep::failure;
                                }
                                if (url.host == "localhost") {
                                    url.host.clear();
                                    url.host_kind = HostKind::empty;
                                }
                                if (_override) {
                                    return UrlStep::ok;
                                }
                                buffer.clear();
                                state = UrlState::path_start;
                            }
                        } else {
                            buffer.push_back(char(c));
                        }
                        break;

                    case UrlState::path_start:
                        if (special) {
                            state = UrlState::path;
                            if (c != '/' && c != '\\') {
                                --p;
                            }
                        } else if (!_override && c == '?') {
                            _begin_query();
                            state = UrlState::query;
                        } else if (!_override && c == '#') {
                            _begin_fragment();
                            state = UrlState::fragment;
                        } else if (c != Eof) {
                            state = UrlState::path;
                            if (c != '/') {
                                --p;
                            }
                        } else if (_override && url.host_kind == HostKind::none) {
                            url.path += '/';
                        }
                        break;

                    case UrlState::path:
                        if (c == Eof || c == '/' || (special && c == '\\') || (!_override && (c == '?' || c == '#'))) {
                            bool slash = c == '/' || (special && c == '\\');
                            if (url_double_dot(buffer)) {
                                _shorten();
                                if (!slash) {
                                    url.path += '/';
                                }
                            } else if (url_single_dot(buffer)) {
                                if (!slash) {
                                    url.path += '/';
                                }
                            } else {
                                if (url.scheme == "file" && url.path.empty() && url_drive_letter(buffer)) {
                                    buffer[1] = ':';
                                }
                                url.path += '/';
                                url.path += buffer;
                            }
                            buffer.clear();
                            if (c == '?') {
                                _begin_query();
                                state = UrlState::query;
                            }
                            if (c == '#') {
                                _begin_fragment();
                                state = UrlState::fragment;
                            }
                        } else if (UrlSets::path.holds(char(c))) {
                            p = _run(p, buffer, [](char b) { return UrlSets::path.holds(b) && b != '/' && b != '\\'; });
                        } else {
                            url_escape(buffer, char(c), UrlSets::path);
                        }
                        break;

                    case UrlState::opaque_path:
                        if (c == '?') {
                            _begin_query();
                            state = UrlState::query;
                        } else if (c == '#') {
                            _begin_fragment();
                            state = UrlState::fragment;
                        } else if (c == ' ') {
                            int after = next();
                            url.path += after == '?' || after == '#' ? "%20" : " ";
                        } else if (c != Eof && UrlSets::c0.holds(char(c))) {
                            p = _run(p, url.path, [](char b) { return UrlSets::c0.holds(b) && b != '?' && b != '#' && b != ' '; });
                        } else if (c != Eof) {
                            url_escape(url.path, char(c), UrlSets::c0);
                        }
                        break;

                    case UrlState::query:
                        if ((!_override && c == '#') || c == Eof) {
                            if (c == '#') {
                                _begin_fragment();
                                state = UrlState::fragment;
                            }
                        } else if (const auto& set = special ? UrlSets::special_query : UrlSets::query; set.holds(char(c))) {
                            p = _run(p, url.query, [&set](char b) { return set.holds(b) && b != '#'; });
                        } else {
                            url_escape(url.query, char(c), set);
                        }
                        break;

                    case UrlState::fragment:
                        if (c != Eof && UrlSets::fragment.holds(char(c))) {
                            p = _run(p, url.fragment, [](char b) { return UrlSets::fragment.holds(b); });
                        } else if (c != Eof) {
                            url_escape(url.fragment, char(c), UrlSets::fragment);
                        }
                        break;
                }
                if (p >= n) {
                    break;
                }
            }
            return UrlStep::ok;
        }

        bool UrlParser::_set_host(std::string_view buffer, bool opaque) noexcept {
            std::string host;
            HostKind kind = HostKind::none;
            if (!url_parse_host(buffer, opaque, host, kind)) {
                return false;
            }
            _url.host = std::move(host);
            _url.host_kind = kind;
            return true;
        }

        std::string_view url_input(std::string_view s, bool trim, std::string& storage) noexcept {
            if (trim) {
                while (!s.empty() && uint8_t(s.front()) <= 0x20) {
                    s.remove_prefix(1);
                }
                while (!s.empty() && uint8_t(s.back()) <= 0x20) {
                    s.remove_suffix(1);
                }
            }
            uint8_t odd = 0;   // a byte and not a bool: a bool's | keeps the loop scalar, 3 to 12 times slower
            for (unsigned char c : s) {
                odd |= uint8_t(c == '\t') | uint8_t(c == '\n') | uint8_t(c == '\r') | uint8_t(c >> 7);
            }
            if (!odd) {
                return s;
            }
            std::string out;
            out.reserve(s.size());
            for (char c : s) {
                if (c != '\t' && c != '\n' && c != '\r') {
                    out.push_back(c);
                }
            }
            if (!url_utf8_valid(out)) {
                url_utf8(out, storage);
                if (out.find('@') != std::string::npos) {
                    url_wipe(out);   // a copy of the whole text, a userinfo among it (DESIGN 1033); the caller zeroes storage
                }
            } else {
                storage = std::move(out);
            }
            return storage;
        }
    }

    expected<url, io::error> url::_failed(std::string_view text) noexcept {
        return unexpected(detail::net_error(errc::invalid_url, "parse URL", detail::unparsed_view_in_message(text)));   // its userinfo left out (DESIGN 1017)
    }

    optional<url> url::_parse_input(std::string_view input, const detail::UrlRecord* base, bool one_pass) noexcept {
        if (one_pass) {
            url u;
            switch (_parse_common(input, u)) {
                case detail::UrlOnePass::done:
                    return u;
                case detail::UrlOnePass::too_long:
                    return nullopt;
                case detail::UrlOnePass::parser:
                    break;
            }
        }
        if (input.size() > detail::UrlMaxSize) {
            return nullopt;   // the one-pass path leaves it here, without a branch of its own
        }
        detail::UrlRecord r;
        if (detail::UrlParser(input, base, r).run(detail::UrlState::scheme_start, false) != detail::UrlStep::ok) {
            return nullopt;
        }
        return _from(r);
    }

    optional<url> url::_parse(std::string_view text, const detail::UrlRecord* base, bool one_pass) noexcept {
        std::string storage;   // the text without its tabs and newlines, as UTF-8: only for a text that needs it
        optional<url> u = _parse_input(detail::url_input(text, true, storage), base, one_pass);
        if (!storage.empty() && storage.find('@') != std::string::npos) {
            detail::url_wipe(storage);   // a copy of the whole text, a userinfo among it (DESIGN 1033)
        }
        return u;
    }

    size_t url::_measure(const detail::UrlRecord& r, char (&port)[8], size_t& port_size) noexcept {
        port_size = 0;
        if (r.host_kind != detail::HostKind::none && r.port >= 0) {
            port[0] = ':';
            port_size = size_t(std::to_chars(port + 1, port + sizeof(port), r.port).ptr - port);
        }
        size_t size = r.scheme.size() + 1 + r.path.size() + port_size;
        if (r.host_kind != detail::HostKind::none) {
            size += 2 + r.username.size() + (r.password.empty() ? 0 : 1 + r.password.size())
                + (r.includes_credentials() ? 1 : 0) + r.host.size();
        }
        size += _dot(r) ? 2 : 0;
        size += r.has_query ? 1 + r.query.size() : 0;
        size += r.has_fragment ? 1 + r.fragment.size() : 0;
        return size;
    }

    optional<url> url::_from(const detail::UrlRecord& r) noexcept {
        char port[8];
        size_t port_size;
        const size_t size = _measure(r, port, port_size);
        if (size > detail::UrlMaxSize) {
            return nullopt;
        }
        return _write(r, size, std::string_view(port, port_size));
    }

    url url::_from_any(const detail::UrlRecord& r) noexcept {
        char port[8];
        size_t port_size;
        const size_t size = _measure(r, port, port_size);
        return _write(r, size, std::string_view(port, port_size));
    }

    url url::_write(const detail::UrlRecord& r, size_t size, std::string_view port) {
        const bool credentials = r.includes_credentials();
        const bool dot = _dot(r);
        char local[256];
        std::string heap;
        char* const begin = size <= sizeof(local) ? local : (heap.resize(size), heap.data());
        char* at = begin;
        auto put = [&at](std::string_view part) {
            sgcl::detail::copy_bytes(at, part.data(), part.size());
            at += part.size();
        };
        auto here = [&] { return uint32_t(at - begin); };
        url u;
        put(r.scheme);
        u._scheme_end = here();
        put(":");
        if (r.host_kind != detail::HostKind::none) {
            put("//");
            put(r.username);
            u._username_end = here();
            if (!r.password.empty()) {
                put(":");
                put(r.password);
            }
            u._password_end = here();
            if (credentials) {
                put("@");
            }
            u._host_begin = here();
            put(r.host);
            u._host_end = here();
            put(port);
        } else {
            u._username_end = u._password_end = u._host_begin = u._host_end = here();
            if (dot) {
                put("/.");
            }
        }
        u._path_begin = here();
        put(r.path);
        if (r.has_query) {
            u._query_begin = here();
            put("?");
            put(r.query);
        }
        if (r.has_fragment) {
            u._fragment_begin = here();
            put("#");
            put(r.fragment);
        }
        u._port = r.port;
        u._host_kind = r.host_kind;
        u._opaque_path = r.opaque_path;
        u._href = string(std::string_view(begin, size));
        if (credentials) {
            crypto::detail::secure_zero(begin, size);   // the serialization's working copy (the URL itself keeps its text)
        }
        return u;
    }

    auto url::_record() const noexcept -> detail::UrlRecord {
        detail::UrlRecord r;
        auto v = _href.as_string_view();
        r.scheme = std::string(v.substr(0, _scheme_end));
        if (_host_kind != detail::HostKind::none) {
            r.username = std::string(v.substr(_username_begin(), _username_end - _username_begin()));
            if (_password_end > _username_end) {
                r.password = std::string(v.substr(_username_end + 1, _password_end - _username_end - 1));
            }
            r.host = std::string(v.substr(_host_begin, _host_end - _host_begin));
        }
        r.host_kind = _host_kind;
        r.port = _port;
        r.opaque_path = _opaque_path;
        r.path = std::string(v.substr(_path_begin, _path_end() - _path_begin));
        r.has_query = has_query();
        if (r.has_query) {
            size_t end = has_fragment() ? _fragment_begin : v.size();
            r.query = std::string(v.substr(_query_begin + 1, end - _query_begin - 1));
        }
        r.has_fragment = has_fragment();
        if (r.has_fragment) {
            r.fragment = std::string(v.substr(_fragment_begin + 1));
        }
        return r;
    }

    namespace detail {
        auto UrlAccess::made(const url& u, const UrlRecord& r, bool applied) noexcept -> UrlSetResult {
            char port[8];
            size_t port_size;
            const size_t size = url::_measure(r, port, port_size);
            if (size > UrlMaxSize) {
                return unchanged(u);
            }
            return {url::_write(r, size, std::string_view(port, port_size)), applied};   // written in place
        }

        auto UrlAccess::run(const url& u, std::string_view value, UrlState state) noexcept -> UrlSetResult {
            std::string storage;
            auto input = url_bounded_input(value, false, storage);
            if (!input) {
                return unchanged(u);
            }
            auto r = u._record();
            auto step = UrlParser(*input, nullptr, r).run(state, true);
            return made(u, r, step == UrlStep::ok);
        }

        auto UrlAccess::protocol(const url& u, std::string_view value) noexcept -> UrlSetResult {
            if (value.size() > UrlMaxSize) {
                return unchanged(u);
            }
            std::string scheme;
            scheme.reserve(value.size() + 1);
            scheme += value;
            scheme += ':';
            return run(u, scheme, UrlState::scheme_start);
        }

        expected<url, io::error> url_refused(const char* op, std::string_view value) noexcept {
            return unexpected(net_error(errc::invalid_url, op, string(value)));
        }

        auto UrlAccess::username(const url& u, std::string_view value, bool password) noexcept -> UrlSetResult {
            if (value.size() > UrlMaxSize) {
                return unchanged(u);
            }
            auto r = u._record();
            if (r.cannot_have_credentials()) {
                return unchanged(u);
            }
            std::string escaped;
            escaped.reserve(3 * value.size());   // never grown with a part of the credential inside (DESIGN 1033)
            url_escape(escaped, value, UrlSets::userinfo);
            std::string& field = password ? r.password : r.username;
            url_wipe(field);
            field.swap(escaped);   // the old block, zeroed, goes with `escaped`
            return made(u, r, true);
        }

        auto UrlAccess::pathname(const url& u, std::string_view value) noexcept -> UrlSetResult {
            if (u.has_opaque_path()) {
                return unchanged(u);
            }
            std::string storage;
            auto input = url_bounded_input(value, false, storage);
            if (!input) {
                return unchanged(u);
            }
            auto r = u._record();
            r.path.clear();
            auto step = UrlParser(*input, nullptr, r).run(UrlState::path_start, true);
            return made(u, r, step == UrlStep::ok);
        }

        auto UrlAccess::search(const url& u, std::string_view value) noexcept -> UrlSetResult {
            if (value.empty()) {
                auto r = u._record();
                r.has_query = false;
                r.query.clear();
                return made(u, r, true);
            }
            auto v = value;
            if (v.front() == '?') {
                v.remove_prefix(1);
            }
            std::string storage;
            auto input = url_bounded_input(v, false, storage);
            if (!input) {
                return unchanged(u);
            }
            auto r = u._record();
            r.has_query = true;
            r.query.clear();
            UrlParser(*input, nullptr, r).run(UrlState::query, true);
            return made(u, r, true);
        }

        auto UrlAccess::hash(const url& u, std::string_view value) noexcept -> UrlSetResult {
            if (value.empty()) {
                auto r = u._record();
                r.has_fragment = false;
                r.fragment.clear();
                return made(u, r, true);
            }
            auto v = value;
            if (v.front() == '#') {
                v.remove_prefix(1);
            }
            std::string storage;
            auto input = url_bounded_input(v, false, storage);
            if (!input) {
                return unchanged(u);
            }
            auto r = u._record();
            r.has_fragment = true;
            r.fragment.clear();
            UrlParser(*input, nullptr, r).run(UrlState::fragment, true);
            return made(u, r, true);
        }
    }

    namespace detail {
        // The bytes that end a run the one pass copies as it is: those of
        // a query and of a fragment that are escaped, or end it ('#'). A
        // query or a fragment is often one long run (the parameters of a
        // link), found sixteen bytes a step and copied whole; a path's
        // segments are short and stay a byte at a time (measured: a scan
        // and a copy a segment cost more than they save under 16 bytes)
        constexpr sgcl::detail::ByteClass url_class_of_not(uint8_t kind) noexcept {
            sgcl::detail::ByteClass c;
            for (unsigned b = 0; b < 256; ++b) {
                if (!(url_bytes.kind[b] & kind)) {
                    c.add(uint8_t(b));
                }
            }
            c.finish();
            return c;
        }

        inline constexpr sgcl::detail::ByteClass UrlQueryStops = url_class_of_not(UrlBytes::InQuery);
        inline constexpr sgcl::detail::ByteClass UrlFragmentStops = url_class_of_not(UrlBytes::InFragment);
    }

    detail::UrlOnePass url::_parse_common(std::string_view in, url& u) noexcept {
        using namespace detail;
        const auto& bytes = url_bytes;
        // A text past the limit is taken as empty and so left to the
        // parser, which refuses it: a select, not a branch, on the path
        // of every request (a branch here measured 1 % slower)
        const size_t n = in.size() <= UrlMaxSize ? in.size() : 0;
        // The scheme: letters only (the special ones are), lowered
        char scheme[6];
        size_t i = 0;
        while (i < n && i < sizeof(scheme) && (bytes.kind[uint8_t(in[i])] & UrlBytes::Letter)) {
            scheme[i] = bytes.lower[uint8_t(in[i])];
            ++i;
        }
        if (i + 3 > n || in[i] != ':' || in[i + 1] != '/' || in[i + 2] != '/') {
            return UrlOnePass::parser;
        }
        const std::string_view name(scheme, i);
        int32_t default_port;
        if (name == "http" || name == "ws") {
            default_port = 80;
        } else if (name == "https" || name == "wss") {
            default_port = 443;
        } else if (name == "ftp") {
            default_port = 21;
        } else {
            return UrlOnePass::parser;   // file, and every scheme that is not special
        }
        i += 3;   // a third slash or a backslash leaves the host empty, below, and so to the parser

        // The serialization is at most three times the input (a byte
        // escaped) and a few characters of a path's '/' and an address
        const size_t bound = 3 * n + 64;
        char local[1024];
        std::string heap;
        char* const out = bound <= sizeof(local) ? local : (heap.resize(bound), heap.data());
        char* at = out;
        // A userinfo written: what was written zeroed on every way out
        // (DESIGN 1033), the URL's own text keeping it; a URL without one
        // pays the test of a flag
        struct Wipe {
            char* begin;
            char* const& end;
            bool on = false;

            ~Wipe() {
                if (on) {
                    crypto::detail::secure_zero(begin, size_t(end - begin));
                }
            }
        } wipe{out, at};
        auto here = [&] { return uint32_t(at - out); };
        auto put = [&at](std::string_view part) {
            sgcl::detail::copy_bytes(at, part.data(), part.size());
            at += part.size();
        };
        auto escape = [&at](uint8_t c, const txt::percent_set& keep) {
            static constexpr char Digits[] = "0123456789ABCDEF";
            if (keep.holds(char(c))) {
                *at++ = char(c);
            } else {
                at[0] = '%';
                at[1] = Digits[c >> 4];
                at[2] = Digits[c & 15];
                at += 3;
            }
        };
        put(name);
        u._scheme_end = here();
        put("://");

        // The authority, to the first of / ? # or the end; a '\' is a '/'
        // here, and is left to the parser
        size_t end = i;
        size_t at_sign = std::string_view::npos;
        for (; end < n; ++end) {
            const uint8_t k = bytes.kind[uint8_t(in[end])];
            if (k & (UrlBytes::AuthorityEnd | UrlBytes::Backslash | UrlBytes::At)) {
                if (k & UrlBytes::AuthorityEnd) {
                    break;
                }
                if (k & UrlBytes::Backslash) {
                    return UrlOnePass::parser;
                }
                at_sign = end;   // the last: what is before it is the credentials, '@'s escaped
            }
        }
        if (at_sign != std::string_view::npos) {
            wipe.on = true;
            bool password = false;
            for (size_t k = i; k < at_sign; ++k) {
                if (in[k] == ':' && !password) {
                    password = true;
                    u._username_end = here();
                    *at++ = ':';
                    continue;
                }
                escape(uint8_t(in[k]), UrlSets::userinfo);
            }
            if (!password) {
                u._username_end = here();
            } else if (here() == u._username_end + 1) {
                --at;   // an empty password is not written
            }
            u._password_end = here();
            if (here() > u._scheme_end + 3) {
                *at++ = '@';
            }
            i = at_sign + 1;
        } else {
            u._username_end = u._password_end = here();
        }

        // The host, to a ':' outside brackets
        u._host_begin = here();
        size_t host_end = i;
        if (i < end && in[i] == '[') {
            while (host_end < end && in[host_end] != ']') {
                ++host_end;
            }
            if (host_end == end) {
                return UrlOnePass::parser;
            }
            uint16_t address[8];
            if (!url_parse_ipv6(in.substr(i + 1, host_end - i - 1), address)) {
                return UrlOnePass::parser;
            }
            ++host_end;
            if (host_end < end && in[host_end] != ':') {
                return UrlOnePass::parser;
            }
            at = url_write_ipv6(address, at);
            u._host_kind = HostKind::ipv6;
        } else {
            uint8_t odd = 0;   // a byte and not a bool, as in url_input
            for (; host_end < end && in[host_end] != ':'; ++host_end) {
                const uint8_t c = uint8_t(in[host_end]);
                odd |= bytes.kind[c];
                *at++ = bytes.lower[c];
            }
            if ((odd & UrlBytes::NotHost) || host_end == i) {
                return UrlOnePass::parser;
            }
            const std::string_view host(out + u._host_begin, host_end - i);
            u._host_kind = HostKind::domain;
            // A name ending in a letter past 'f' other than x ("com")
            // cannot end in a number
            const char last = host.size() > 1 && host.back() == '.' ? host[host.size() - 2] : host.back();
            if ((url_hex(uint8_t(last)) >= 0 || last == 'x') && url_ends_in_number(host)) {
                uint32_t v;
                if (!url_parse_ipv4(host, v)) {
                    return UrlOnePass::parser;
                }
                at = url_write_ipv4(v, out + u._host_begin);
                u._host_kind = HostKind::ipv4;
            }
        }
        u._host_end = here();

        // The port: digits only, the scheme's default dropped
        u._port = -1;
        if (host_end < end) {
            uint32_t port = 0;
            for (size_t k = host_end + 1; k < end; ++k) {
                if (!url_digit(uint8_t(in[k]))) {
                    return UrlOnePass::parser;
                }
                port = port * 10 + uint32_t(in[k] - '0');
                if (port > 65535) {
                    return UrlOnePass::parser;
                }
            }
            if (end > host_end + 1 && int32_t(port) != default_port) {
                u._port = int32_t(port);
                *at++ = ':';
                at = std::to_chars(at, at + 5, port).ptr;
            }
        }

        // The path: a segment after each '/', "." and ".." resolved as the
        // path state does, a '/' for a path that is empty
        i = end;
        u._path_begin = here();
        if (i < n && in[i] == '/') {
            ++i;
        }
        for (;;) {
            char* const segment = at;
            *at++ = '/';
            for (; i < n; ++i) {
                const uint8_t c = uint8_t(in[i]);
                const uint8_t k = bytes.kind[c];
                if (k & UrlBytes::InSegment) {
                    *at++ = char(c);
                } else if (k & UrlBytes::AuthorityEnd) {
                    break;
                } else if (k & UrlBytes::Backslash) {
                    return UrlOnePass::parser;
                } else {
                    escape(c, UrlSets::path);
                }
            }
            const bool slash = i < n && in[i] == '/';
            const std::string_view text(segment + 1, size_t(at - segment - 1));
            const bool dots = text.size() <= 6 && (text.starts_with('.') || text.starts_with('%'));
            if (dots && url_double_dot(text)) {
                at = segment;   // and the segment before it, as "shorten" does
                while (at > out + u._path_begin && *--at != '/') {
                }
                if (!slash) {
                    *at++ = '/';
                }
            } else if (dots && url_single_dot(text)) {
                at = segment;
                if (!slash) {
                    *at++ = '/';
                }
            }
            if (!slash) {
                break;
            }
            ++i;
        }

        u._query_begin = Npos;
        if (i < n && in[i] == '?') {
            u._query_begin = here();
            *at++ = '?';
            for (++i;;) {
                const char* const run = in.data() + i;
                const size_t r = size_t(sgcl::detail::text_simd::find_in_class(run, in.data() + n, UrlQueryStops) - run);
                sgcl::detail::copy_bytes(at, run, r);
                at += r;
                i += r;
                if (i == n || in[i] == '#') {
                    break;
                }
                escape(uint8_t(in[i++]), UrlSets::special_query);
            }
        }
        u._fragment_begin = Npos;
        if (i < n) {
            u._fragment_begin = here();
            *at++ = '#';
            for (++i;;) {
                const char* const run = in.data() + i;
                const size_t r = size_t(sgcl::detail::text_simd::find_in_class(run, in.data() + n, UrlFragmentStops) - run);
                sgcl::detail::copy_bytes(at, run, r);
                at += r;
                i += r;
                if (i == n) {
                    break;
                }
                escape(uint8_t(in[i++]), UrlSets::fragment);
            }
        }
        u._opaque_path = false;
        if (size_t(at - out) > UrlMaxSize) {
            return UrlOnePass::too_long;
        }
        u._href = string(std::string_view(out, here()));
        return UrlOnePass::done;
    }

    namespace detail {
        size_t url_form_size(std::string_view s) noexcept {
            size_t n = s.size();
            for (char c : s) {
                n += (UrlSets::form.holds(c) || c == ' ') ? 0 : 2;
            }
            return n;
        }

        char* url_form_write(char* at, std::string_view s) noexcept {
            static constexpr char Digits[] = "0123456789ABCDEF";
            for (char c : s) {
                if (c == ' ') {
                    *at++ = '+';
                } else if (UrlSets::form.holds(c)) {
                    *at++ = c;
                } else {
                    at[0] = '%';
                    at[1] = Digits[uint8_t(c) >> 4];
                    at[2] = Digits[uint8_t(c) & 15];
                    at += 3;
                }
            }
            return at;
        }
    }

    query_params query_params::_parse(std::string_view v) noexcept {
        query_params out;
        if (!v.empty() && v.front() == '?') {
            v.remove_prefix(1);
        }
        std::string name, value;
        size_t from = 0;
        while (from <= v.size()) {
            auto amp = v.find('&', from);
            auto piece = v.substr(from, amp == std::string_view::npos ? std::string_view::npos : amp - from);
            from = amp == std::string_view::npos ? v.size() + 1 : amp + 1;
            if (piece.empty()) {
                continue;
            }
            auto eq = piece.find('=');
            auto n = piece.substr(0, eq);
            auto w = eq == std::string_view::npos ? std::string_view() : piece.substr(eq + 1);
            // a part with nothing to decode (no escape, no '+', valid UTF-8)
            // taken as it stands, without the three copies of decoding
            auto decode = [](std::string_view s, std::string& to) -> std::string_view {
                if (s.find_first_of("%+") == std::string_view::npos && detail::url_utf8_valid(s)) {
                    return s;
                }
                std::string plus(s);
                std::replace(plus.begin(), plus.end(), '+', ' ');
                to.clear();
                detail::url_utf8(detail::url_unescape(plus), to);
                return to;
            };
            const std::string_view dn = decode(n, name);
            const std::string_view dv = decode(w, value);
            out._size += (out._pairs.empty() ? 0 : 1) + detail::url_form_size(dn) + 1 + detail::url_form_size(dv);
            out._pairs.push_back(pair<string, string>(string(dn), string(dv)));
        }
        return out;
    }

    string query_params::_first(std::string_view v, std::string_view name) noexcept {
        if (!v.empty() && v.front() == '?') {
            v.remove_prefix(1);
        }
        auto as_is = [](std::string_view s) {
            return s.find_first_of("%+") == std::string_view::npos && detail::url_utf8_valid(s);
        };
        auto decode = [](std::string_view s, std::string& to) {
            std::string plus(s);
            std::replace(plus.begin(), plus.end(), '+', ' ');
            to.clear();
            detail::url_utf8(detail::url_unescape(plus), to);
        };
        std::string decoded;
        size_t from = 0;
        while (from <= v.size()) {
            auto amp = v.find('&', from);
            auto piece = v.substr(from, amp == std::string_view::npos ? std::string_view::npos : amp - from);
            from = amp == std::string_view::npos ? v.size() + 1 : amp + 1;
            if (piece.empty()) {
                continue;
            }
            auto eq = piece.find('=');
            auto n = piece.substr(0, eq);
            auto w = eq == std::string_view::npos ? std::string_view() : piece.substr(eq + 1);
            bool match;
            if (as_is(n)) {
                match = n == name;
            } else {
                decode(n, decoded);
                match = std::string_view(decoded) == name;
            }
            if (!match) {
                continue;
            }
            if (as_is(w)) {
                return string(w);
            }
            decode(w, decoded);
            return string(std::string_view(decoded));
        }
        return string();
    }

    expected<void, io::error> query_params::set(const string& name, const string& value) noexcept {
        // The length after: the pairs of the name gone, each with its '&'
        // (one of them after the last pair, which no pair has, taken back
        // by counting one for the list that was not empty), and the new
        // pair with its own
        const size_t name_size = detail::url_form_size(name.as_string_view());
        size_t gone = 0;
        for (auto& p : _pairs) {
            if (p.first == name) {
                gone += name_size + 1 + detail::url_form_size(p.second.as_string_view()) + 1;
            }
        }
        const size_t size = _size + (_pairs.empty() ? 0 : 1) - gone + name_size + 1 + detail::url_form_size(value.as_string_view());
        if (size > detail::UrlMaxSize) {
            return unexpected(detail::net_error(errc::invalid_url, "set query pair", name));
        }
        bool found = false;
        vector<pair<string, string>> kept;
        kept.reserve(_pairs.size() + 1);
        for (auto& p : _pairs) {
            if (p.first != name) {
                kept.push_back(p);
            } else if (!found) {
                found = true;
                kept.push_back(pair<string, string>(name, value));
            }
        }
        if (!found) {
            kept.push_back(pair<string, string>(name, value));
        }
        _pairs = std::move(kept);
        _size = size;
        return {};
    }

    query_params& query_params::erase(string_view name) noexcept {
        // the pairs of the name gone, each with its '&' as in set; a list
        // left with pairs has one '&' fewer than pairs, as the whole had
        size_t gone = 0;
        vector<pair<string, string>> kept;
        kept.reserve(_pairs.size());
        for (auto& p : _pairs) {
            if (p.first != name) {
                kept.push_back(p);
            } else {
                gone += detail::url_form_size(p.first.as_string_view()) + 1 + detail::url_form_size(p.second.as_string_view()) + 1;
            }
        }
        _size = kept.empty() ? 0 : _size - gone;
        _pairs = std::move(kept);
        return *this;
    }

    string query_params::to_string() const noexcept {
        return sgcl::detail::StringAccess::filled<string>(_size, [this](char* at) {
            bool first = true;
            for (auto& p : _pairs) {
                if (!first) {
                    *at++ = '&';
                }
                first = false;
                at = detail::url_form_write(at, p.first.as_string_view());
                *at++ = '=';
                at = detail::url_form_write(at, p.second.as_string_view());
            }
        });
    }
}

namespace sgcl::inline v1::net {
    bool query_params::operator==(const net::query_params& other) const noexcept {
        if (_pairs.size() != other._pairs.size()) {
            return false;
        }
        for (size_t i = 0; i < _pairs.size(); ++i) {
            if (_pairs[i] != other._pairs[i]) {
                return false;
            }
        }
        return true;
    }
}
