//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/ip.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/string.h>
#include <sgcl/net/ip.h>
#include <sgcl/core/detail/bytes.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>

namespace sgcl::inline v1::net {
    ip_address ip_address::next() const noexcept {
        if (!is_valid()) {
            return ip_address();
        }
        ip_address r = *this;
        size_t first = is_v4() ? 12 : 0;
        for (size_t i = 16; i-- > first;) {
            if (++r._bytes[i] != 0) {
                return r;
            }
        }
        return ip_address();
    }

    ip_address ip_address::prev() const noexcept {
        if (!is_valid()) {
            return ip_address();
        }
        ip_address r = *this;
        size_t first = is_v4() ? 12 : 0;
        for (size_t i = 16; i-- > first;) {
            if (r._bytes[i]-- != 0) {
                return r;
            }
        }
        return ip_address();
    }
}

namespace sgcl::inline v1::net {
    ip_address ip_address::v4(uint8_t a, uint8_t b, uint8_t c, uint8_t d) noexcept {
        ip_address r;
        r._kind = Kind4;
        r._bytes[10] = r._bytes[11] = 0xff;
        r._bytes[12] = a;
        r._bytes[13] = b;
        r._bytes[14] = c;
        r._bytes[15] = d;
        return r;
    }

    ip_address ip_address::v6(const array<uint8_t, 16>& bytes) noexcept {
        ip_address r;
        r._kind = Kind6;
        for (size_t i = 0; i < 16; ++i) {
            r._bytes[i] = bytes[i];
        }
        return r;
    }

    ip_address ip_address::with_zone(string_view zone) const {
        if (!is_v6()) {
            return *this;
        }
        if (zone.size() > ZoneCapacity || zone.find('\0') != std::string_view::npos) {
            throw invalid_argument("sgcl::net::ip_address::with_zone: a zone is at most 15 bytes, without NUL");
        }
        ip_address r = *this;
        r._zone.fill(0);
        sgcl::detail::copy_bytes(r._zone.data(), zone.data(), zone.size());
        return r;
    }

    bool ip_address::_is_v6_value(uint8_t fill, uint8_t last) const noexcept {
        for (size_t i = 0; i < 15; ++i) {
            if (_bytes[i] != fill) {
                return false;
            }
        }
        return _bytes[15] == last;
    }

    namespace detail {
        bool IpText::parse_v4(std::string_view s, uint8_t* out) noexcept {
            size_t i = 0;
            for (int field = 0; field < 4; ++field) {
                if (field > 0) {
                    if (i >= s.size() || s[i] != '.') {
                        return false;
                    }
                    ++i;
                }
                if (i >= s.size() || s[i] < '0' || s[i] > '9') {
                    return false;
                }
                if (s[i] == '0' && i + 1 < s.size() && s[i + 1] >= '0' && s[i + 1] <= '9') {
                    return false;   // a leading zero: octal to the C library, refused
                }
                unsigned v = 0;
                while (i < s.size() && s[i] >= '0' && s[i] <= '9') {
                    v = v * 10 + unsigned(s[i] - '0');
                    if (v > 255) {
                        return false;
                    }
                    ++i;
                }
                out[field] = uint8_t(v);
            }
            return i == s.size();
        }

        bool IpText::parse_v6(std::string_view s, uint8_t* out) noexcept {
            std::memset(out, 0, 16);
            size_t i = 0, n = 0;   // n: the bytes filled
            int ellipsis = -1;     // where "::" stands, in bytes
            if (s.size() >= 2 && s[0] == ':' && s[1] == ':') {
                ellipsis = 0;
                i = 2;
            } else if (!s.empty() && s[0] == ':') {
                return false;
            }
            while (i < s.size()) {
                size_t j = i;
                unsigned v = 0;
                while (j < s.size() && j - i < 5) {
                    int h = hex_value(s[j]);
                    if (h < 0) {
                        break;
                    }
                    v = (v << 4) | unsigned(h);
                    ++j;
                }
                if (j == i) {
                    return false;   // an empty group, or a character that is no digit
                }
                if (j < s.size() && s[j] == '.') {   // the embedded IPv4 address: the last 32 bits
                    if (n > 12 || (ellipsis < 0 && n != 12)) {
                        return false;
                    }
                    if (!parse_v4(s.substr(i), out + n)) {
                        return false;
                    }
                    n += 4;
                    i = s.size();
                    break;
                }
                if (j - i > 4 || n == 16) {
                    return false;   // five digits in a group, or a ninth group
                }
                out[n] = uint8_t(v >> 8);
                out[n + 1] = uint8_t(v);
                n += 2;
                i = j;
                if (i == s.size()) {
                    break;
                }
                if (s[i] != ':') {
                    return false;
                }
                ++i;
                if (i < s.size() && s[i] == ':') {
                    if (ellipsis >= 0) {
                        return false;   // a second "::"
                    }
                    ellipsis = int(n);
                    ++i;
                } else if (i == s.size()) {
                    return false;   // a single trailing ':'
                }
            }
            if (n < 16) {
                if (ellipsis < 0) {
                    return false;   // too few groups
                }
                size_t tail = n - size_t(ellipsis);
                sgcl::detail::move_bytes(out + 16 - tail, out + ellipsis, tail);
                sgcl::detail::fill_bytes(out + ellipsis, 0, 16 - n);
            } else if (ellipsis >= 0) {
                return false;   // "::" standing for no group at all
            }
            return true;
        }

        auto IpText::parse(std::string_view s) noexcept -> optional<ip_address> {
            ip_address r;
            for (size_t i = 0; i < s.size(); ++i) {
                char c = s[i];
                if (c == '.') {
                    if (!parse_v4(s, r._bytes.data() + 12)) {
                        return nullopt;
                    }
                    r._kind = ip_address::Kind4;
                    r._bytes[10] = r._bytes[11] = 0xff;
                    return r;
                }
                if (c == ':') {
                    auto percent = s.find('%');
                    std::string_view zone;
                    if (percent != std::string_view::npos) {
                        zone = s.substr(percent + 1);
                        s = s.substr(0, percent);
                        if (zone.empty() || zone.size() > ip_address::ZoneCapacity || zone.find('\0') != std::string_view::npos) {
                            return nullopt;
                        }
                    }
                    if (!parse_v6(s, r._bytes.data())) {
                        return nullopt;
                    }
                    r._kind = ip_address::Kind6;
                    sgcl::detail::copy_bytes(r._zone.data(), zone.data(), zone.size());
                    return r;
                }
                if (hex_value(c) < 0) {
                    return nullopt;   // a '%' before the address, a space, anything else
                }
            }
            return nullopt;
        }
    }

    string ip_address::to_string() const noexcept {
        char buf[MaxText];
        return string(std::string_view(buf, write_text(buf)));
    }

    string ip_network::to_string() const noexcept {
        char buf[MaxText];
        return string(std::string_view(buf, write_text(buf)));
    }

    size_t ip_network::write_text(char* out) const noexcept {
        if (!is_valid()) {
            static constexpr char Invalid[] = "invalid Prefix";
            for (size_t i = 0; i + 1 < sizeof Invalid; ++i) {
                out[i] = Invalid[i];
            }
            return sizeof Invalid - 1;
        }
        size_t n = _address.write_text(out);
        out[n++] = '/';
        int b = _bits;
        if (b >= 100) {
            out[n++] = char('0' + b / 100);
        }
        if (b >= 10) {
            out[n++] = char('0' + b / 10 % 10);
        }
        out[n++] = char('0' + b % 10);
        return n;
    }

    auto ip_network::_masked_address() const noexcept -> ip_address {
        auto b = _address.bytes();
        int first = _address.is_v4() ? 96 : 0;
        int keep = first + _bits;
        for (int i = 0; i < 16; ++i) {
            int bit = i * 8;
            if (bit >= keep) {
                b[i] = 0;
            } else if (bit + 8 > keep) {
                b[i] = uint8_t(b[i] & (0xff << (8 - (keep - bit))));
            }
        }
        return _address.is_v4() ? ip_address::v4(b[12], b[13], b[14], b[15]) : ip_address::v6(b);
    }

    bool ip_network::_prefix_equal(const ip_address& x, const ip_address& y, int bits) noexcept {
        auto a = x.bytes(), b = y.bytes();
        int i = x.is_v4() ? 12 : 0;
        for (; bits >= 8; bits -= 8, ++i) {
            if (a[i] != b[i]) {
                return false;
            }
        }
        if (bits > 0) {
            uint8_t mask = uint8_t(0xff << (8 - bits));
            return (a[i] & mask) == (b[i] & mask);
        }
        return true;
    }

    string endpoint::to_string() const noexcept {
        char buf[MaxText];
        return string(std::string_view(buf, write_text(buf)));
    }

    size_t endpoint::write_text(char* out) const noexcept {
        if (!is_valid()) {
            static constexpr char Invalid[] = "invalid AddrPort";
            for (size_t i = 0; i + 1 < sizeof Invalid; ++i) {
                out[i] = Invalid[i];
            }
            return sizeof Invalid - 1;
        }
        size_t n = 0;
        if (_address.is_v6()) {
            out[n++] = '[';
        }
        n += _address.write_text(out + n);
        if (_address.is_v6()) {
            out[n++] = ']';
        }
        out[n++] = ':';
        char digits[5];
        int d = 0;
        unsigned p = _port;
        do {
            digits[d++] = char('0' + p % 10);
            p /= 10;
        } while (p);
        while (d) {
            out[n++] = digits[--d];
        }
        return n;
    }

    namespace detail {
        optional<uint16_t> parse_port(std::string_view s) noexcept {
            if (s.empty()) {
                return nullopt;
            }
            uint32_t v = 0;
            for (char c : s) {
                if (c < '0' || c > '9') {
                    return nullopt;
                }
                v = v * 10 + uint32_t(c - '0');
                if (v > 65535) {
                    return nullopt;
                }
            }
            return uint16_t(v);
        }

        optional<HostPort> split_host_port(std::string_view s) noexcept {
            auto colon = s.rfind(':');
            if (colon == std::string_view::npos) {
                return nullopt;
            }
            HostPort r;
            r.host = s.substr(0, colon);
            r.port = s.substr(colon + 1);
            if (!r.host.empty() && r.host.front() == '[') {
                if (r.host.size() < 2 || r.host.back() != ']') {
                    return nullopt;
                }
                r.host = r.host.substr(1, r.host.size() - 2);
                r.bracketed = true;
            } else if (r.host.find(':') != std::string_view::npos) {
                return nullopt;   // an IPv6 host without its brackets
            }
            return r;   // brackets left inside the host are the address parser's to refuse, or a zone's to keep (as in Go)
        }
    }

    optional<endpoint> detail::parse_endpoint(std::string_view text) noexcept {
        auto hp = detail::split_host_port(text);
        if (!hp || hp->host.empty()) {
            return nullopt;
        }
        auto port = detail::parse_port(hp->port);
        if (!port) {
            return nullopt;
        }
        auto a = sgcl::net::detail::IpText::parse(hp->host);
        if (!a || a->is_v6() != hp->bracketed) {
            return nullopt;   // brackets exactly around an IPv6 address
        }
        return endpoint(*a, *port);
    }

    optional<ip_network> detail::parse_network(std::string_view text) noexcept {
        std::string_view s = text;
        auto slash = s.rfind('/');
        if (slash == std::string_view::npos) {
            return nullopt;
        }
        auto a = detail::IpText::parse(s.substr(0, slash));
        if (!a || a->has_zone()) {
            return nullopt;
        }
        std::string_view b = s.substr(slash + 1);
        if (b.empty() || b.size() > 3 || (b.size() > 1 && b[0] == '0')) {
            return nullopt;
        }
        int bits = 0;
        for (char c : b) {
            if (c < '0' || c > '9') {
                return nullopt;
            }
            bits = bits * 10 + (c - '0');
        }
        if (bits > (a->is_v4() ? 32 : 128)) {
            return nullopt;
        }
        return ip_network(*a, bits);
    }
}
