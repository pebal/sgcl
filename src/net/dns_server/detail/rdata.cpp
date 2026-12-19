//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/dns_server/detail/rdata.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/net/dns.h>
#include <sgcl/net/ip.h>
#include <src/net/detail/dns_message.h>
#include <src/net/dns_server/detail/rdata.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::net::detail {
    namespace {
        // A label in a master file's words (RFC 1035 §5.1): a byte that
        // would end the word, start a comment or a group, or stand for the
        // origin or a directive escaped as \X, one outside printable ASCII
        // as \DDD, so that the text reads back as the same label; l[0] its
        // length
        void dns_label_text(const uint8_t* l, std::string& out) noexcept {
            const size_t len = l[0];
            for (size_t k = 1; k <= len; ++k) {
                const uint8_t b = l[k];
                switch (b) {
                    case '.':
                    case '\\':
                    case '"':
                    case ';':
                    case '(':
                    case ')':
                    case '@':
                    case '$':
                        out += '\\';
                        out += char(b);
                        break;
                    default:
                        if (b < 0x21 || b > 0x7E) {
                            out += '\\';
                            out += char('0' + b / 100);
                            out += char('0' + b / 10 % 10);
                            out += char('0' + b % 10);
                        } else {
                            out += char(b);
                        }
                }
            }
        }
    }

    void dns_name_text(const DnsName& n, std::string& out) noexcept {
        if (n.is_root()) {
            out += '.';
            return;
        }
        for (size_t i = 0; n.bytes[i] != 0; i += size_t(n.bytes[i]) + 1) {
            dns_label_text(n.bytes + i, out);
            out += '.';
        }
    }

    void dns_name_text(const uint8_t* name, size_t size, const DnsName* origin, bool any_case, std::string& out) noexcept {
        bool under = false;
        if (origin && size >= origin->size) {
            size_t i = 0;
            while (size - i > origin->size) {
                i += size_t(name[i]) + 1;
            }
            // at a label boundary; without case, or the origin's own bytes
            under = size - i == origin->size && (any_case ? dns_name_equal(name + i, origin->bytes, origin->size)
                                                           : std::memcmp(name + i, origin->bytes, origin->size) == 0);
        }
        if (under) {
            const size_t below = size - origin->size;   // the labels before the origin's
            if (below == 0) {
                out += '@';
                return;
            }
            for (size_t i = 0; i < below; i += size_t(name[i]) + 1) {
                if (i > 0) {
                    out += '.';
                }
                dns_label_text(name + i, out);
            }
            return;
        }
        if (size <= 1) {
            out += '.';
            return;
        }
        for (size_t i = 0; name[i] != 0; i += size_t(name[i]) + 1) {
            dns_label_text(name + i, out);
            out += '.';
        }
    }

    bool dns_number(std::string_view s, uint64_t max, uint64_t& out) noexcept {
        if (s.empty() || s.size() > 20) {
            return false;
        }
        uint64_t v = 0;
        for (char c : s) {
            if (c < '0' || c > '9') {
                return false;
            }
            uint64_t d = uint64_t(c - '0');
            if (d > max || v > (max - d) / 10) {
                return false;
            }
            v = v * 10 + d;
        }
        out = v;
        return true;
    }

    namespace {
        // The mnemonics of DnsTypeNames ordered by their length, then their
        // bytes read as two words (zero past the end, the first byte the
        // lowest of the first word), made once when the library is compiled:
        // a word's type is a binary search of about seven compares of three
        // integers, never a scan of the names (a third of a master file's
        // parse was the scan with strlen, DESIGN 921)
        static_assert(DnsMaxTypeName <= 16);

        struct DnsTypeByName {
            uint64_t low;      // bytes 0 to 7
            uint64_t high;     // bytes 8 to 15
            uint8_t size;
            uint16_t type;
        };

        constexpr bool dns_type_by_name_before(const DnsTypeByName& a, const DnsTypeByName& b) noexcept {
            return a.size != b.size ? a.size < b.size : a.low != b.low ? a.low < b.low : a.high < b.high;
        }

        consteval std::array<DnsTypeByName, std::size(DnsTypeNames)> dns_types_by_name() {
            std::array<DnsTypeByName, std::size(DnsTypeNames)> out{};
            for (size_t k = 0; k < out.size(); ++k) {
                const char* n = DnsTypeNames[k].name;
                size_t size = 0;
                while (n[size] != 0) {
                    if (size == DnsMaxTypeName || uint8_t(n[size] - 'a') < 26) {
                        throw "a type's mnemonic longer than DnsMaxTypeName or not upper case";   // not a constant: refused at compile time
                    }
                    (size < 8 ? out[k].low : out[k].high) |= uint64_t(uint8_t(n[size])) << (8 * (size % 8));
                    ++size;
                }
                out[k].size = uint8_t(size);
                out[k].type = DnsTypeNames[k].type;
            }
            std::sort(out.begin(), out.end(), dns_type_by_name_before);
            for (size_t k = 1; k < out.size(); ++k) {
                if (!dns_type_by_name_before(out[k - 1], out[k])) {
                    throw "a type's mnemonic twice";
                }
            }
            return out;
        }

        constexpr std::array<DnsTypeByName, std::size(DnsTypeNames)> DnsTypesByName = dns_types_by_name();
    }

    optional<uint16_t> dns_type_from_text(std::string_view s) noexcept {
        if (!s.empty() && s.size() <= DnsMaxTypeName) {
            DnsTypeByName word{0, 0, uint8_t(s.size()), 0};
            for (size_t i = 0; i < s.size(); ++i) {
                const uint8_t c = uint8_t(s[i]);
                const uint64_t upper = uint8_t(c & ~(uint8_t(c - 'a') < 26 ? 0x20 : 0));   // the mnemonics are upper case
                (i < 8 ? word.low : word.high) |= upper << (8 * (i % 8));
            }
            const auto at = std::lower_bound(DnsTypesByName.begin(), DnsTypesByName.end(), word, dns_type_by_name_before);
            if (at != DnsTypesByName.end() && at->size == word.size && at->low == word.low && at->high == word.high) {
                return at->type;
            }
        }
        if (s.size() > 4 && dns_ascii_iequal(s.substr(0, 4), "TYPE")) {
            uint64_t v = 0;
            if (dns_number(s.substr(4), 65535, v)) {
                return uint16_t(v);
            }
        }
        return nullopt;
    }

    std::string dns_type_text(uint16_t type) noexcept {
        for (const auto& t : DnsTypeNames) {
            if (t.type == type) {
                return t.name;
            }
        }
        return "TYPE" + std::to_string(type);
    }

    bool dns_ttl_from_text(std::string_view s, uint32_t& out) noexcept {
        if (s.empty()) {
            return false;
        }
        uint64_t plain = 0;
        if (dns_number(s, 0xFFFFFFFFu, plain)) {
            out = uint32_t(plain);
            return true;
        }
        uint64_t total = 0;
        size_t i = 0;
        while (i < s.size()) {
            size_t j = i;
            uint64_t v = 0;
            while (j < s.size() && s[j] >= '0' && s[j] <= '9') {
                v = v * 10 + uint64_t(s[j] - '0');
                if (v > 0xFFFFFFFFu) {
                    return false;
                }
                ++j;
            }
            if (j == i || j == s.size()) {
                return false;   // a unit without a number, or a number without a unit after the first
            }
            uint64_t unit;
            switch (s[j] | 0x20) {
                case 's': unit = 1; break;
                case 'm': unit = 60; break;
                case 'h': unit = 3600; break;
                case 'd': unit = 86400; break;
                case 'w': unit = 604800; break;
                default: return false;
            }
            total += v * unit;
            if (total > 0xFFFFFFFFu) {
                return false;
            }
            i = j + 1;
        }
        out = uint32_t(total);
        return true;
    }

    bool dns_hex_value(char c, uint8_t& v) noexcept {
        if (c >= '0' && c <= '9') {
            v = uint8_t(c - '0');
        } else if ((c | 0x20) >= 'a' && (c | 0x20) <= 'f') {
            v = uint8_t((c | 0x20) - 'a' + 10);
        } else {
            return false;
        }
        return true;
    }

    bool dns_hex_decode(std::string_view s, DnsBytes& out) noexcept {
        if (s.size() % 2 != 0) {
            return false;
        }
        for (size_t i = 0; i < s.size(); i += 2) {
            uint8_t hi, lo;
            if (!dns_hex_value(s[i], hi) || !dns_hex_value(s[i + 1], lo)) {
                return false;
            }
            out.push_back(uint8_t(hi << 4 | lo));
        }
        return true;
    }

    void dns_hex_encode(const uint8_t* p, size_t n, std::string& out, bool upper) noexcept {
        const char* digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
        for (size_t i = 0; i < n; ++i) {
            out += digits[p[i] >> 4];
            out += digits[p[i] & 15];
        }
    }

    bool dns_base64_decode(std::string_view s, DnsBytes& out) noexcept {
        if (s.size() % 4 != 0) {
            return false;
        }
        auto value = [](char c) -> int {
            if (c >= 'A' && c <= 'Z') return c - 'A';
            if (c >= 'a' && c <= 'z') return c - 'a' + 26;
            if (c >= '0' && c <= '9') return c - '0' + 52;
            if (c == '+') return 62;
            if (c == '/') return 63;
            return -1;
        };
        for (size_t i = 0; i < s.size(); i += 4) {
            int v[4];
            int pad = 0;
            for (int k = 0; k < 4; ++k) {
                char c = s[i + size_t(k)];
                if (c == '=') {
                    if (i + 4 != s.size() || k < 2) {
                        return false;
                    }
                    v[k] = 0;
                    ++pad;
                } else {
                    if (pad) {
                        return false;
                    }
                    v[k] = value(c);
                    if (v[k] < 0) {
                        return false;
                    }
                }
            }
            uint32_t w = uint32_t(v[0]) << 18 | uint32_t(v[1]) << 12 | uint32_t(v[2]) << 6 | uint32_t(v[3]);
            out.push_back(uint8_t(w >> 16));
            if (pad < 2) {
                out.push_back(uint8_t(w >> 8));
            }
            if (pad < 1) {
                out.push_back(uint8_t(w));
            }
        }
        return true;
    }

    void dns_base64_encode(const uint8_t* p, size_t n, std::string& out) noexcept {
        static constexpr char a[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        size_t i = 0;
        for (; i + 3 <= n; i += 3) {
            uint32_t w = uint32_t(p[i]) << 16 | uint32_t(p[i + 1]) << 8 | p[i + 2];
            out += a[w >> 18];
            out += a[(w >> 12) & 63];
            out += a[(w >> 6) & 63];
            out += a[w & 63];
        }
        if (n - i == 1) {
            uint32_t w = uint32_t(p[i]) << 16;
            out += a[w >> 18];
            out += a[(w >> 12) & 63];
            out += "==";
        } else if (n - i == 2) {
            uint32_t w = uint32_t(p[i]) << 16 | uint32_t(p[i + 1]) << 8;
            out += a[w >> 18];
            out += a[(w >> 12) & 63];
            out += a[(w >> 6) & 63];
            out += '=';
        }
    }

    bool dns_base32hex_decode(std::string_view s, DnsBytes& out) noexcept {
        uint64_t acc = 0;
        int bits = 0;
        for (char c : s) {
            int v;
            if (c >= '0' && c <= '9') {
                v = c - '0';
            } else if ((c | 0x20) >= 'a' && (c | 0x20) <= 'v') {
                v = (c | 0x20) - 'a' + 10;
            } else {
                return false;
            }
            acc = acc << 5 | uint64_t(v);
            bits += 5;
            if (bits >= 8) {
                bits -= 8;
                out.push_back(uint8_t(acc >> bits));
            }
        }
        return bits < 5 && (acc & ((uint64_t(1) << bits) - 1)) == 0;   // the leftover bits zero, fewer than a digit's
    }

    void dns_base32hex_encode(const uint8_t* p, size_t n, std::string& out, bool upper) noexcept {
        const char* a = upper ? "0123456789ABCDEFGHIJKLMNOPQRSTUV" : "0123456789abcdefghijklmnopqrstuv";
        uint64_t acc = 0;
        int bits = 0;
        for (size_t i = 0; i < n; ++i) {
            acc = acc << 8 | p[i];
            bits += 8;
            while (bits >= 5) {
                bits -= 5;
                out += a[(acc >> bits) & 31];
            }
        }
        if (bits > 0) {
            out += a[(acc << (5 - bits)) & 31];
        }
    }

    bool dns_text_bytes(std::string_view s, DnsBytes& out) noexcept {
        for (size_t i = 0; i < s.size();) {
            char c = s[i++];
            if (c != '\\') {
                out.push_back(uint8_t(c));
                continue;
            }
            if (i == s.size()) {
                return false;
            }
            char d = s[i];
            if (d >= '0' && d <= '9') {
                if (s.size() - i < 3 || s[i + 1] < '0' || s[i + 1] > '9' || s[i + 2] < '0' || s[i + 2] > '9') {
                    return false;
                }
                int v = (d - '0') * 100 + (s[i + 1] - '0') * 10 + (s[i + 2] - '0');
                if (v > 255) {
                    return false;
                }
                out.push_back(uint8_t(v));
                i += 3;
            } else {
                out.push_back(uint8_t(d));
                ++i;
            }
        }
        return true;
    }

    void dns_quote(const uint8_t* p, size_t n, std::string& out) noexcept {
        out += '"';
        for (size_t i = 0; i < n; ++i) {
            uint8_t b = p[i];
            if (b == '"' || b == '\\') {
                out += '\\';
                out += char(b);
            } else if (b < 0x20 || b > 0x7E) {
                out += '\\';
                out += char('0' + b / 100);
                out += char('0' + b / 10 % 10);
                out += char('0' + b % 10);
            } else {
                out += char(b);
            }
        }
        out += '"';
    }

    bool dns_name_of_text(std::string_view s, const DnsName& origin, DnsName& out) noexcept {
        if (s == "@") {
            out = origin;
            return true;
        }
        DnsNameText info;
        if (!dns_name_from_text(s, out, &info)) {
            return false;
        }
        if (info.rooted) {
            return true;
        }
        DnsName relative = out;
        return dns_name_join(relative, origin, out);
    }

    size_t dns_wire_name_size(const uint8_t* p, size_t n) noexcept {
        size_t i = 0;
        for (;;) {
            if (i >= n) {
                return 0;
            }
            uint8_t len = p[i];
            if (len == 0) {
                return i + 1 <= DnsMaxName ? i + 1 : 0;
            }
            if (len > DnsMaxLabel) {
                return 0;
            }
            i += size_t(len) + 1;
            if (i > DnsMaxName) {
                return 0;
            }
        }
    }

    bool dns_algorithm_from_text(std::string_view s, uint8_t& out) noexcept {
        static constexpr DnsTypeName names[] = {
            {1, "RSAMD5"}, {2, "DH"}, {3, "DSA"}, {5, "RSASHA1"}, {6, "DSA-NSEC3-SHA1"}, {7, "RSASHA1-NSEC3-SHA1"},
            {8, "RSASHA256"}, {10, "RSASHA512"}, {12, "ECC-GOST"}, {13, "ECDSAP256SHA256"}, {14, "ECDSAP384SHA384"},
            {15, "ED25519"}, {16, "ED448"}, {252, "INDIRECT"}, {253, "PRIVATEDNS"}, {254, "PRIVATEOID"}};
        uint64_t v = 0;
        if (dns_number(s, 255, v)) {
            out = uint8_t(v);
            return true;
        }
        for (auto& a : names) {
            if (dns_ascii_iequal(s, a.name)) {
                out = uint8_t(a.type);
                return true;
            }
        }
        return false;
    }

    int64_t dns_days_from_civil(int64_t y, unsigned m, unsigned d) noexcept {
        y -= m <= 2;
        const int64_t era = (y >= 0 ? y : y - 399) / 400;
        const unsigned yoe = unsigned(y - era * 400);
        const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
        const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
        return era * 146097 + int64_t(doe) - 719468;
    }

    void dns_civil_from_days(int64_t z, int64_t& y, unsigned& m, unsigned& d) noexcept {
        z += 719468;
        const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
        const unsigned doe = unsigned(z - era * 146097);
        const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
        y = int64_t(yoe) + era * 400;
        const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
        const unsigned mp = (5 * doy + 2) / 153;
        d = doy - (153 * mp + 2) / 5 + 1;
        m = mp < 10 ? mp + 3 : mp - 9;
        y += m <= 2;
    }

    bool dns_time_from_text(std::string_view s, uint32_t& out) noexcept {
        uint64_t v = 0;
        if (s.size() == 14) {
            for (char c : s) {
                if (c < '0' || c > '9') {
                    return false;
                }
            }
            auto num = [&](size_t at, size_t n) {
                unsigned r = 0;
                for (size_t i = 0; i < n; ++i) {
                    r = r * 10 + unsigned(s[at + i] - '0');
                }
                return r;
            };
            unsigned year = num(0, 4), mon = num(4, 2), day = num(6, 2), hour = num(8, 2), min = num(10, 2), sec = num(12, 2);
            if (mon < 1 || mon > 12 || day < 1 || day > 31 || hour > 23 || min > 59 || sec > 60) {
                return false;
            }
            int64_t t = dns_days_from_civil(year, mon, day) * 86400 + int64_t(hour) * 3600 + int64_t(min) * 60 + sec;
            out = uint32_t(uint64_t(t));
            return true;
        }
        if (!dns_number(s, 0xFFFFFFFFu, v)) {
            return false;
        }
        out = uint32_t(v);
        return true;
    }

    void dns_time_text(uint32_t t, std::string& out) noexcept {
        int64_t secs = int64_t(t);
        int64_t y;
        unsigned m, d;
        dns_civil_from_days(secs / 86400, y, m, d);
        int64_t rest = secs % 86400;
        char buf[32];
        std::snprintf(buf, sizeof buf, "%04lld%02u%02u%02lld%02lld%02lld", (long long)y, m, d, (long long)(rest / 3600), (long long)(rest / 60 % 60), (long long)(rest % 60));
        out += buf;
    }

    const DnsLayout* dns_layout(uint16_t type) noexcept {
        for (const auto& l : DnsLayouts) {
            if (l.type == type) {
                return &l;
            }
        }
        return nullptr;
    }

    void dns_bitmap_write(std::vector<uint16_t> types, DnsBytes& out) noexcept {
        std::sort(types.begin(), types.end());
        types.erase(std::unique(types.begin(), types.end()), types.end());
        size_t i = 0;
        while (i < types.size()) {
            uint8_t window = uint8_t(types[i] >> 8);
            uint8_t bits[32] = {};
            size_t len = 0;
            while (i < types.size() && (types[i] >> 8) == window) {
                uint8_t low = uint8_t(types[i]);
                bits[low / 8] = uint8_t(bits[low / 8] | (0x80 >> (low % 8)));
                len = size_t(low / 8) + 1;
                ++i;
            }
            out.push_back(window);
            out.push_back(uint8_t(len));
            out.insert(out.end(), bits, bits + len);
        }
    }

    bool dns_bitmap_read(const uint8_t* p, size_t n, std::vector<uint16_t>* types) noexcept {
        size_t i = 0;
        int previous = -1;
        while (i < n) {
            if (n - i < 2) {
                return false;
            }
            uint8_t window = p[i], len = p[i + 1];
            if (int(window) <= previous || len == 0 || len > 32 || n - i - 2 < len || p[i + 1 + len] == 0) {
                return false;
            }
            previous = window;
            for (size_t b = 0; b < len; ++b) {
                for (int bit = 0; bit < 8; ++bit) {
                    if (p[i + 2 + b] & (0x80 >> bit)) {
                        if (types) {
                            types->push_back(uint16_t(window << 8 | (b * 8 + size_t(bit))));
                        }
                    }
                }
            }
            i += 2 + size_t(len);
        }
        return true;
    }

    optional<uint16_t> dns_svc_key_from_text(std::string_view s) noexcept {
        for (uint16_t k = 0; k < 8; ++k) {
            if (s == DnsSvcKeyNames[k]) {
                return k;
            }
        }
        if (s.size() > 3 && s.substr(0, 3) == "key") {
            uint64_t v = 0;
            if (dns_number(s.substr(3), 65535, v) && !(s.size() > 4 && s[3] == '0')) {
                return uint16_t(v);
            }
        }
        return nullopt;
    }

    void dns_svc_key_text(uint16_t k, std::string& out) noexcept {
        if (k < 8) {
            out += DnsSvcKeyNames[k];
        } else {
            out += "key" + std::to_string(k);
        }
    }

    bool dns_value_list(std::string_view s, std::vector<DnsBytes>& items) noexcept {
        DnsBytes all;
        if (!dns_text_bytes(s, all)) {
            return false;
        }
        items.emplace_back();
        for (size_t i = 0; i < all.size(); ++i) {
            if (all[i] == '\\') {
                if (i + 1 == all.size()) {
                    return false;
                }
                items.back().push_back(all[++i]);
            } else if (all[i] == ',') {
                items.emplace_back();
            } else {
                items.back().push_back(all[i]);
            }
        }
        for (auto& item : items) {
            if (item.empty()) {
                return false;
            }
        }
        return true;
    }

    bool dns_svcparams_from_text(const DnsToken* tokens, size_t n, DnsBytes& out, std::string& error) noexcept {
        struct Param {
            uint16_t key;
            DnsBytes value;
        };
        std::vector<Param> params;
        for (size_t t = 0; t < n; ++t) {
            std::string_view s = tokens[t].text;
            size_t eq = s.find('=');
            std::string_view key_text = eq == std::string_view::npos ? s : s.substr(0, eq);
            std::string_view value = eq == std::string_view::npos ? std::string_view() : s.substr(eq + 1);
            if (value.size() >= 2 && value.front() == '"' && value.back() == '"') {
                value = value.substr(1, value.size() - 2);
            }
            auto key = dns_svc_key_from_text(key_text);
            if (!key) {
                error = "an unknown SvcParamKey " + std::string(key_text);
                return false;
            }
            for (auto& p : params) {
                if (p.key == *key) {
                    error = "SvcParamKey " + std::string(key_text) + " twice";
                    return false;
                }
            }
            Param p{*key, {}};
            bool ok = true;
            switch (*key) {
                case dns_svc_key::mandatory: {
                    std::vector<DnsBytes> items;
                    ok = dns_value_list(value, items);
                    std::vector<uint16_t> keys;
                    for (size_t i = 0; ok && i < items.size(); ++i) {
                        auto k = dns_svc_key_from_text(std::string_view(reinterpret_cast<const char*>(items[i].data()), items[i].size()));
                        ok = k && *k != dns_svc_key::mandatory;
                        if (ok) {
                            keys.push_back(*k);
                        }
                    }
                    std::sort(keys.begin(), keys.end());
                    for (size_t i = 0; ok && i < keys.size(); ++i) {
                        ok = i == 0 || keys[i] != keys[i - 1];
                        dns_put16(p.value, keys[i]);
                    }
                    break;
                }
                case dns_svc_key::alpn: {
                    std::vector<DnsBytes> items;
                    ok = dns_value_list(value, items);
                    for (size_t i = 0; ok && i < items.size(); ++i) {
                        ok = items[i].size() <= 255;
                        p.value.push_back(uint8_t(items[i].size()));
                        p.value.insert(p.value.end(), items[i].begin(), items[i].end());
                    }
                    break;
                }
                case dns_svc_key::no_default_alpn:
                    ok = eq == std::string_view::npos || value.empty();
                    break;
                case dns_svc_key::port: {
                    uint64_t v = 0;
                    ok = dns_number(value, 65535, v);
                    dns_put16(p.value, uint32_t(v));
                    break;
                }
                case dns_svc_key::ipv4hint:
                case dns_svc_key::ipv6hint: {
                    size_t i = 0;
                    ok = !value.empty();
                    while (ok && i <= value.size()) {
                        size_t comma = value.find(',', i);
                        std::string_view item = value.substr(i, comma == std::string_view::npos ? std::string_view::npos : comma - i);
                        uint8_t b[16];
                        if (*key == dns_svc_key::ipv4hint) {
                            ok = IpText::parse_v4(item, b);
                            p.value.insert(p.value.end(), b, b + 4);
                        } else {
                            ok = IpText::parse_v6(item, b);
                            p.value.insert(p.value.end(), b, b + 16);
                        }
                        if (comma == std::string_view::npos) {
                            break;
                        }
                        i = comma + 1;
                    }
                    break;
                }
                case dns_svc_key::ech:
                    // empty as the wire form allows it (the server carries an
                    // ECHConfigList, it does not read one): "ech=" reads back
                    ok = value.empty() || dns_base64_decode(value, p.value);
                    break;
                default:
                    ok = dns_text_bytes(value, p.value);   // dohpath, keyNNNNN: a character-string's bytes
                    break;
            }
            if (!ok || p.value.size() > 65535) {
                error = "a malformed value of SvcParamKey " + std::string(key_text);
                return false;
            }
            params.push_back(std::move(p));
        }
        std::sort(params.begin(), params.end(), [](const Param& a, const Param& b) { return a.key < b.key; });
        for (auto& p : params) {
            dns_put16(out, p.key);
            dns_put16(out, uint32_t(p.value.size()));
            out.insert(out.end(), p.value.begin(), p.value.end());
        }
        return true;
    }

    void dns_svcparams_text(const uint8_t* p, size_t n, std::string& out) noexcept {
        dns_svc_params_each(p, n, [&](uint16_t key, const uint8_t* v, size_t len) {
            out += ' ';
            dns_svc_key_text(key, out);
            switch (key) {
                case dns_svc_key::no_default_alpn:
                    return;
                case dns_svc_key::mandatory:
                    out += '=';
                    for (size_t i = 0; i + 1 < len; i += 2) {
                        if (i) {
                            out += ',';
                        }
                        dns_svc_key_text(dns_u16(v + i), out);
                    }
                    return;
                case dns_svc_key::alpn: {
                    out += "=\"";
                    for (size_t i = 0; i < len;) {
                        if (i) {
                            out += ',';
                        }
                        size_t l = v[i++];
                        for (size_t k = 0; k < l && i < len; ++k, ++i) {
                            uint8_t b = v[i];
                            if (b == ',') {
                                out += "\\\\,";   // the value-list's escape, itself escaped in the character-string
                            } else if (b == '\\') {
                                out += "\\\\\\\\";
                            } else if (b == '"') {
                                out += "\\\"";
                            } else if (b < 0x20 || b > 0x7E) {
                                char e[5];
                                std::snprintf(e, sizeof e, "\\%03u", unsigned(b));
                                out += e;
                            } else {
                                out += char(b);
                            }
                        }
                    }
                    out += '"';
                    return;
                }
                case dns_svc_key::port:
                    out += '=' + std::to_string(dns_u16(v));
                    return;
                case dns_svc_key::ipv4hint:
                case dns_svc_key::ipv6hint: {
                    out += '=';
                    size_t step = key == dns_svc_key::ipv4hint ? 4 : 16;
                    for (size_t i = 0; i + step <= len; i += step) {
                        if (i) {
                            out += ',';
                        }
                        char text[64];
                        if (step == 4) {
                            out.append(text, IpText::write_v4(v + i, text));
                        } else {
                            array<uint8_t, 16> b;
                            std::memcpy(b.data(), v + i, 16);
                            out.append(text, IpText::write_v6(ip_address::v6(b), text));
                        }
                    }
                    return;
                }
                case dns_svc_key::ech:
                    out += '=';
                    dns_base64_encode(v, len, out);
                    return;
                default:
                    out += '=';
                    dns_quote(v, len, out);
                    return;
            }
        });
    }

    uint8_t dns_loc_size(uint64_t cm) noexcept {
        uint8_t exponent = 0;
        while (cm >= 10 && exponent < 9) {
            cm /= 10;
            ++exponent;
        }
        if (cm > 9) {
            cm = 9;
        }
        return uint8_t(cm << 4 | exponent);
    }

    uint64_t dns_loc_cm(uint8_t b) noexcept {
        uint64_t v = b >> 4;
        for (int e = 0; e < (b & 15); ++e) {
            v *= 10;
        }
        return v;
    }

    bool dns_loc_metres(std::string_view s, bool sign, int64_t& cm) noexcept {
        if (!s.empty() && (s.back() == 'm' || s.back() == 'M')) {
            s.remove_suffix(1);
        }
        bool negative = false;
        if (sign && !s.empty() && s[0] == '-') {
            negative = true;
            s.remove_prefix(1);
        }
        size_t dot = s.find('.');
        uint64_t whole = 0, frac = 0;
        if (!dns_number(dot == std::string_view::npos ? s : s.substr(0, dot), 100000000, whole)) {
            return false;
        }
        if (dot != std::string_view::npos) {
            std::string_view f = s.substr(dot + 1);
            if (f.empty() || f.size() > 2 || !dns_number(f, 99, frac)) {
                return false;
            }
            if (f.size() == 1) {
                frac *= 10;
            }
        }
        cm = int64_t(whole * 100 + frac);
        if (negative) {
            cm = -cm;
        }
        return true;
    }

    bool dns_loc_coordinate(const DnsToken* t, size_t n, size_t& i, char positive, char negative, uint32_t max_degrees, uint32_t& out) noexcept {
        uint64_t deg = 0, min = 0, sec_ms = 0;
        if (i >= n || !dns_number(t[i].text, max_degrees, deg)) {
            return false;
        }
        ++i;
        auto hemisphere = [&](std::string_view s) { return s.size() == 1 && ((s[0] & ~0x20) == positive || (s[0] & ~0x20) == negative); };
        if (i < n && !hemisphere(t[i].text)) {
            if (!dns_number(t[i].text, 59, min)) {
                return false;
            }
            ++i;
            if (i < n && !hemisphere(t[i].text)) {
                std::string_view s = t[i].text;
                size_t dot = s.find('.');
                uint64_t whole = 0, ms = 0;
                if (!dns_number(dot == std::string_view::npos ? s : s.substr(0, dot), 59, whole)) {
                    return false;
                }
                if (dot != std::string_view::npos) {
                    std::string_view f = s.substr(dot + 1);
                    if (f.empty() || f.size() > 3 || !dns_number(f, 999, ms)) {
                        return false;
                    }
                    for (size_t k = f.size(); k < 3; ++k) {
                        ms *= 10;
                    }
                }
                sec_ms = whole * 1000 + ms;
                ++i;
            }
        }
        if (i >= n || !hemisphere(t[i].text)) {
            return false;
        }
        bool south = (t[i].text[0] & ~0x20) == negative;
        ++i;
        uint64_t total = (deg * 3600 + min * 60) * 1000 + sec_ms;
        if (total > uint64_t(max_degrees) * 3600000) {
            return false;
        }
        out = south ? uint32_t((uint64_t(1) << 31) - total) : uint32_t((uint64_t(1) << 31) + total);
        return true;
    }

    bool dns_loc_from_text(const DnsToken* t, size_t n, DnsBytes& out) noexcept {
        size_t i = 0;
        uint32_t lat = 0, lon = 0;
        if (!dns_loc_coordinate(t, n, i, 'N', 'S', 90, lat) || !dns_loc_coordinate(t, n, i, 'E', 'W', 180, lon)) {
            return false;
        }
        int64_t alt = 0;
        if (i >= n || !dns_loc_metres(t[i].text, true, alt) || alt < -10000000 || alt > 4284967295) {
            return false;
        }
        ++i;
        int64_t sizes[3] = {100, 1000000, 1000};   // 1 m, 10 km, 10 m
        for (int k = 0; k < 3 && i < n; ++k, ++i) {
            if (!dns_loc_metres(t[i].text, false, sizes[k]) || sizes[k] > 9000000000) {
                return false;
            }
        }
        if (i != n) {
            return false;
        }
        out.push_back(0);
        out.push_back(dns_loc_size(uint64_t(sizes[0])));
        out.push_back(dns_loc_size(uint64_t(sizes[1])));
        out.push_back(dns_loc_size(uint64_t(sizes[2])));
        dns_put32(out, lat);
        dns_put32(out, lon);
        dns_put32(out, uint32_t(alt + 10000000));
        return true;
    }

    bool dns_loc_text(const uint8_t* p, size_t n, std::string& out) noexcept {
        if (n != 16 || p[0] != 0) {
            return false;
        }
        for (int k = 1; k <= 3; ++k) {
            if ((p[k] >> 4) > 9 || (p[k] & 15) > 9) {
                return false;
            }
        }
        // RFC 1876 §2: a latitude within 90° of the equator, a longitude
        // within 180° of the meridian (thousandths of an arc second from
        // 2^31); past them the record is no location, written generically
        auto within = [](uint32_t v, int64_t degrees) {
            int64_t d = int64_t(v) - (int64_t(1) << 31);
            return (d < 0 ? -d : d) <= degrees * 3600000;
        };
        if (!within(dns_u32(p + 4), 90) || !within(dns_u32(p + 8), 180)) {
            return false;
        }
        auto coordinate = [&](uint32_t v, char positive, char negative) {
            int64_t d = int64_t(v) - (int64_t(1) << 31);
            char hemisphere = d < 0 ? negative : positive;
            uint64_t a = uint64_t(d < 0 ? -d : d);
            char buf[64];
            std::snprintf(buf, sizeof buf, "%llu %llu %llu.%03llu %c", (unsigned long long)(a / 3600000), (unsigned long long)(a / 60000 % 60),
                          (unsigned long long)(a / 1000 % 60), (unsigned long long)(a % 1000), hemisphere);
            out += buf;
        };
        coordinate(dns_u32(p + 4), 'N', 'S');
        out += ' ';
        coordinate(dns_u32(p + 8), 'E', 'W');
        int64_t alt = int64_t(dns_u32(p + 12)) - 10000000;
        char buf[96];
        uint64_t a = uint64_t(alt < 0 ? -alt : alt);
        std::snprintf(buf, sizeof buf, " %s%llu.%02llum", alt < 0 ? "-" : "", (unsigned long long)(a / 100), (unsigned long long)(a % 100));
        out += buf;
        for (int k = 1; k <= 3; ++k) {
            uint64_t cm = dns_loc_cm(p[k]);
            std::snprintf(buf, sizeof buf, " %llu.%02llum", (unsigned long long)(cm / 100), (unsigned long long)(cm % 100));
            out += buf;
        }
        return true;
    }

    bool dns_rdata_from_text(uint16_t type, const DnsToken* t, size_t n, const DnsName& origin, DnsBytes& out, std::string& error) {
        out.clear();
        if (n > 0 && !t[0].quoted && t[0].text == "\\#") {
            uint64_t len = 0;
            if (n < 2 || !dns_number(t[1].text, 65535, len)) {
                error = "\\# needs the data's length";
                return false;
            }
            for (size_t i = 2; i < n; ++i) {
                if (!dns_hex_decode(t[i].text, out)) {
                    error = "\\# data is not hex";
                    return false;
                }
            }
            if (out.size() != len) {
                error = "\\# length " + std::to_string(len) + " but " + std::to_string(out.size()) + " bytes";
                return false;
            }
            return true;   // checked against the type's layout by the caller (dns_rdata_check)
        }
        const DnsLayout* layout = dns_layout(type);
        if (!layout) {
            error = "type " + dns_type_text(type) + " is written in the generic form \\# (RFC 3597)";
            return false;
        }
        const size_t fields = dns_layout_size(*layout);
        size_t i = 0;
        auto need = [&](const char* what) {
            if (i >= n) {
                error = dns_type_text(type) + " needs " + what;
                return false;
            }
            return true;
        };
        auto bad = [&](const char* what) {
            error = dns_type_text(type) + ": " + what + (i < n ? " \"" + std::string(t[i].text) + "\"" : std::string());
            return false;
        };
        uint8_t gateway_type = 0;
        for (size_t f = 0; f < fields; ++f) {
            uint64_t v = 0;
            switch (layout->fields[f]) {
                case DnsField::u8:
                    if (!need("a number") || !dns_number(t[i].text, 255, v)) {
                        return i < n ? bad("not a number of 0..255") : false;
                    }
                    if (type == dns_type::ipseckey && f == 1) {
                        gateway_type = uint8_t(v);
                    }
                    out.push_back(uint8_t(v));
                    ++i;
                    break;
                case DnsField::u16:
                    if (!need("a number") || !dns_number(t[i].text, 65535, v)) {
                        return i < n ? bad("not a number of 0..65535") : false;
                    }
                    dns_put16(out, uint32_t(v));
                    ++i;
                    break;
                case DnsField::u32:
                    if (!need("a number") || !dns_number(t[i].text, 0xFFFFFFFFu, v)) {
                        return i < n ? bad("not a number of 0..4294967295") : false;
                    }
                    dns_put32(out, uint32_t(v));
                    ++i;
                    break;
                case DnsField::ttl32: {
                    uint32_t ttl = 0;
                    if (!need("a time") || !dns_ttl_from_text(t[i].text, ttl)) {
                        return i < n ? bad("not a time") : false;
                    }
                    dns_put32(out, ttl);
                    ++i;
                    break;
                }
                case DnsField::name: {
                    DnsName name;
                    if (!need("a name") || !dns_name_of_text(t[i].text, origin, name)) {
                        return i < n ? bad("not a name") : false;
                    }
                    dns_put_name(name, out);
                    ++i;
                    break;
                }
                case DnsField::ipv4: {
                    uint8_t b[4];
                    if (!need("an IPv4 address") || !IpText::parse_v4(t[i].text, b)) {
                        return i < n ? bad("not an IPv4 address") : false;
                    }
                    out.insert(out.end(), b, b + 4);
                    ++i;
                    break;
                }
                case DnsField::ipv6: {
                    uint8_t b[16];
                    if (!need("an IPv6 address") || !IpText::parse_v6(t[i].text, b)) {
                        return i < n ? bad("not an IPv6 address") : false;
                    }
                    out.insert(out.end(), b, b + 16);
                    ++i;
                    break;
                }
                case DnsField::cstr: {
                    if (!need("a character-string")) {
                        return false;
                    }
                    size_t at = out.size();
                    out.push_back(0);
                    if (!dns_text_bytes(t[i].text, out) || out.size() - at - 1 > 255) {
                        return bad("a character-string past 255 bytes or with a bad escape");
                    }
                    out[at] = uint8_t(out.size() - at - 1);
                    ++i;
                    break;
                }
                case DnsField::cstrs:
                    if (!need("a character-string")) {
                        return false;
                    }
                    for (; i < n; ++i) {
                        size_t at = out.size();
                        out.push_back(0);
                        if (!dns_text_bytes(t[i].text, out) || out.size() - at - 1 > 255) {
                            return bad("a character-string past 255 bytes or with a bad escape");
                        }
                        out[at] = uint8_t(out.size() - at - 1);
                    }
                    break;
                case DnsField::hex:
                    if (!need("hex")) {
                        return false;
                    }
                    for (; i < n; ++i) {
                        if (!dns_hex_decode(t[i].text, out)) {
                            return bad("not hex");
                        }
                    }
                    break;
                case DnsField::b64:
                case DnsField::b64_opt: {
                    if (layout->fields[f] == DnsField::b64 && !need("base64")) {
                        return false;
                    }
                    std::string joined;
                    for (; i < n; ++i) {
                        joined += t[i].text;
                    }
                    size_t before = out.size();
                    if (!dns_base64_decode(joined, out) || (layout->fields[f] == DnsField::b64 && out.size() == before)) {
                        error = dns_type_text(type) + ": not base64";
                        return false;
                    }
                    break;
                }
                case DnsField::b32_len8: {
                    if (!need("a base32hex hash")) {
                        return false;
                    }
                    size_t at = out.size();
                    out.push_back(0);
                    if (!dns_base32hex_decode(t[i].text, out) || out.size() - at - 1 > 255 || out.size() - at - 1 == 0) {
                        return bad("not base32hex");
                    }
                    out[at] = uint8_t(out.size() - at - 1);
                    ++i;
                    break;
                }
                case DnsField::salt: {
                    if (!need("a salt")) {
                        return false;
                    }
                    size_t at = out.size();
                    out.push_back(0);
                    if (t[i].text != "-") {
                        if (!dns_hex_decode(t[i].text, out) || out.size() - at - 1 > 255) {
                            return bad("not a salt (hex or -)");
                        }
                    }
                    out[at] = uint8_t(out.size() - at - 1);
                    ++i;
                    break;
                }
                case DnsField::bitmap: {
                    std::vector<uint16_t> types;
                    for (; i < n; ++i) {
                        auto ty = dns_type_from_text(t[i].text);
                        if (!ty) {
                            return bad("not a type");
                        }
                        types.push_back(*ty);
                    }
                    dns_bitmap_write(std::move(types), out);
                    break;
                }
                case DnsField::time32: {
                    uint32_t time = 0;
                    if (!need("a time") || !dns_time_from_text(t[i].text, time)) {
                        return i < n ? bad("not a time (YYYYMMDDHHmmSS or seconds)") : false;
                    }
                    dns_put32(out, time);
                    ++i;
                    break;
                }
                case DnsField::type16: {
                    if (!need("a type")) {
                        return false;
                    }
                    auto ty = dns_type_from_text(t[i].text);
                    if (!ty) {
                        return bad("not a type");
                    }
                    dns_put16(out, *ty);
                    ++i;
                    break;
                }
                case DnsField::alg8: {
                    uint8_t a = 0;
                    if (!need("an algorithm") || !dns_algorithm_from_text(t[i].text, a)) {
                        return i < n ? bad("not an algorithm") : false;
                    }
                    out.push_back(a);
                    ++i;
                    break;
                }
                case DnsField::cert16: {
                    if (!need("a certificate type")) {
                        return false;
                    }
                    bool found = dns_number(t[i].text, 65535, v);
                    for (size_t k = 0; !found && k < std::size(DnsCertTypes); ++k) {
                        if (dns_ascii_iequal(t[i].text, DnsCertTypes[k].name)) {
                            v = DnsCertTypes[k].type;
                            found = true;
                        }
                    }
                    if (!found) {
                        return bad("not a certificate type");
                    }
                    dns_put16(out, uint32_t(v));
                    ++i;
                    break;
                }
                case DnsField::svcparams:
                    if (!dns_svcparams_from_text(t + i, n - i, out, error)) {
                        error = dns_type_text(type) + ": " + error;
                        return false;
                    }
                    i = n;
                    break;
                case DnsField::loc:
                    if (!dns_loc_from_text(t + i, n - i, out)) {
                        error = "LOC: not d [m [s]] N|S d [m [s]] E|W alt[m] [size[m] [hp[m] [vp[m]]]]";
                        return false;
                    }
                    i = n;
                    break;
                case DnsField::caa_tag: {
                    if (!need("a tag")) {
                        return false;
                    }
                    std::string_view tag = t[i].text;
                    if (tag.empty() || tag.size() > 255) {
                        return bad("not a tag");
                    }
                    for (char c : tag) {
                        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) {
                            return bad("not a tag (letters and digits)");
                        }
                    }
                    out.push_back(uint8_t(tag.size()));
                    out.insert(out.end(), tag.begin(), tag.end());
                    ++i;
                    break;
                }
                case DnsField::rest_text:
                    if (!need("a text")) {
                        return false;
                    }
                    if (!dns_text_bytes(t[i].text, out)) {
                        return bad("a bad escape");
                    }
                    ++i;
                    break;
                case DnsField::eui48:
                case DnsField::eui64: {
                    size_t groups = layout->fields[f] == DnsField::eui48 ? 6 : 8;
                    if (!need("an EUI") || t[i].text.size() != groups * 3 - 1) {
                        return i < n ? bad("not an EUI (xx-xx-...)") : false;
                    }
                    for (size_t g = 0; g < groups; ++g) {
                        if (g > 0 && t[i].text[g * 3 - 1] != '-') {
                            return bad("not an EUI (xx-xx-...)");
                        }
                        if (!dns_hex_decode(t[i].text.substr(g * 3, 2), out)) {
                            return bad("not an EUI (xx-xx-...)");
                        }
                    }
                    ++i;
                    break;
                }
                case DnsField::gateway: {
                    if (!need("a gateway")) {
                        return false;
                    }
                    uint8_t b[16];
                    DnsName name;
                    switch (gateway_type) {
                        case 0:
                            if (t[i].text != ".") {
                                return bad("gateway type 0 takes \".\"");
                            }
                            break;
                        case 1:
                            if (!IpText::parse_v4(t[i].text, b)) {
                                return bad("not an IPv4 address");
                            }
                            out.insert(out.end(), b, b + 4);
                            break;
                        case 2:
                            if (!IpText::parse_v6(t[i].text, b)) {
                                return bad("not an IPv6 address");
                            }
                            out.insert(out.end(), b, b + 16);
                            break;
                        case 3:
                            if (!dns_name_of_text(t[i].text, origin, name)) {
                                return bad("not a name");
                            }
                            dns_put_name(name, out);
                            break;
                        default:
                            return bad("an unknown gateway type");
                    }
                    ++i;
                    break;
                }
                case DnsField::end:
                    break;
            }
        }
        if (i != n) {
            error = dns_type_text(type) + ": too many fields at \"" + std::string(t[i].text) + "\"";
            return false;
        }
        if (out.size() > 65535) {
            error = dns_type_text(type) + ": data past 65535 bytes";
            return false;
        }
        return true;
    }

    bool dns_rdata_to_text(uint16_t type, const uint8_t* p, size_t n, std::string& out, const DnsName* origin) {
        // a data name's case is the record's own where the canonical form
        // keeps it (NSEC, SVCB, HTTPS, IPSECKEY, ...: RFC 4034 §6.2, RFC 6840
        // §5.1): there the origin is matched by its bytes (DESIGN 926)
        const bool any_case = dns_canonical_names(type);
        const DnsLayout* layout = dns_layout(type);
        if (!layout) {
            out += "\\# " + std::to_string(n);
            if (n) {
                out += ' ';
                dns_hex_encode(p, n, out);
            }
            return true;
        }
        if (type == dns_type::loc) {
            return dns_loc_text(p, n, out);
        }
        const size_t start = out.size();   // the fields written straight into out, taken back if the data does not read
        std::string& text = out;
        bool first = true;
        auto sep = [&] {
            if (!first) {
                text += ' ';
            }
            first = false;
        };
        bool ok = dns_rdata_walk(type, p, n, [&](DnsField field, size_t at, size_t size) {
            const uint8_t* v = p + at;
            switch (field) {
                case DnsField::u8:
                case DnsField::alg8:
                    sep();
                    text += std::to_string(v[0]);
                    break;
                case DnsField::u16:
                    sep();
                    text += std::to_string(dns_u16(v));
                    break;
                case DnsField::cert16: {
                    sep();
                    uint16_t c = dns_u16(v);
                    bool named = false;
                    for (auto& ct : DnsCertTypes) {
                        if (ct.type == c) {
                            text += ct.name;
                            named = true;
                        }
                    }
                    if (!named) {
                        text += std::to_string(c);
                    }
                    break;
                }
                case DnsField::type16:
                    sep();
                    text += dns_type_text(dns_u16(v));
                    break;
                case DnsField::u32:
                case DnsField::ttl32:
                    sep();
                    text += std::to_string(dns_u32(v));
                    break;
                case DnsField::time32:
                    sep();
                    dns_time_text(dns_u32(v), text);
                    break;
                case DnsField::ipv4: {
                    sep();
                    char b[16];
                    text.append(b, IpText::write_v4(v, b));
                    break;
                }
                case DnsField::ipv6: {
                    sep();
                    char b[64];
                    array<uint8_t, 16> a;
                    std::memcpy(a.data(), v, 16);
                    text.append(b, IpText::write_v6(ip_address::v6(a), b));
                    break;
                }
                case DnsField::name:
                    sep();
                    dns_name_text(v, size, origin, any_case, text);
                    break;
                case DnsField::cstr:
                    sep();
                    dns_quote(v + 1, v[0], text);
                    break;
                case DnsField::cstrs:
                    for (size_t j = 0; j < size; j += size_t(v[j]) + 1) {
                        sep();
                        dns_quote(v + j + 1, v[j], text);
                    }
                    break;
                case DnsField::hex:
                    sep();
                    dns_hex_encode(v, size, text);
                    break;
                case DnsField::b64:
                case DnsField::b64_opt:
                    if (size) {
                        sep();
                        dns_base64_encode(v, size, text);
                    }
                    break;
                case DnsField::b32_len8:
                    sep();
                    dns_base32hex_encode(v + 1, v[0], text);
                    break;
                case DnsField::salt:
                    sep();
                    if (v[0] == 0) {
                        text += '-';
                    } else {
                        dns_hex_encode(v + 1, v[0], text);
                    }
                    break;
                case DnsField::bitmap: {
                    std::vector<uint16_t> types;
                    dns_bitmap_read(v, size, &types);
                    for (uint16_t ty : types) {
                        sep();
                        text += dns_type_text(ty);
                    }
                    break;
                }
                case DnsField::svcparams:
                    dns_svcparams_text(v, size, text);
                    first = false;
                    break;
                case DnsField::caa_tag:
                    sep();
                    text.append(reinterpret_cast<const char*>(v + 1), v[0]);
                    break;
                case DnsField::rest_text:
                    sep();
                    dns_quote(v, size, text);
                    break;
                case DnsField::eui48:
                case DnsField::eui64:
                    sep();
                    for (size_t g = 0; g < size; ++g) {
                        if (g) {
                            text += '-';
                        }
                        dns_hex_encode(v + g, 1, text, false);
                    }
                    break;
                case DnsField::gateway:
                    // by IPSECKEY's gateway type, the second byte (RFC 4025
                    // §2.5), never by the size: a name may be 4 bytes long
                    sep();
                    if (size == 0) {
                        text += '.';
                    } else if (n > 1 && p[1] == 1) {
                        char b[16];
                        text.append(b, IpText::write_v4(v, b));
                    } else if (n > 1 && p[1] == 2) {
                        char b[64];
                        array<uint8_t, 16> a;
                        std::memcpy(a.data(), v, 16);
                        text.append(b, IpText::write_v6(ip_address::v6(a), b));
                    } else {
                        dns_name_text(v, size, origin, any_case, text);
                    }
                    break;
                case DnsField::loc:
                case DnsField::end:
                    break;
            }
        });
        if (!ok) {
            out.resize(start);
            return false;
        }
        return true;
    }

    bool dns_rdata_from_message(const DnsReader& r, const DnsReader::Record& rec, DnsBytes& out) {
        out.clear();
        const uint8_t* m = r.data();
        const size_t end = rec.rdata + rec.length;
        auto name_at = [&](size_t& pos) {
            DnsName n;
            if (!r.name_at(pos, n) || pos > end) {
                return false;
            }
            dns_put_name(n, out);
            return true;
        };
        size_t pos = rec.rdata;
        switch (rec.type) {
            case dns_type::ns:
            case dns_type::cname:
            case dns_type::ptr:
            case dns_type::dname:
                if (!name_at(pos)) {
                    return false;
                }
                break;
            case dns_type::soa:
                if (!name_at(pos) || !name_at(pos)) {
                    return false;
                }
                break;
            case dns_type::mx:
                if (end - pos < 2) {
                    return false;
                }
                out.insert(out.end(), m + pos, m + pos + 2);
                pos += 2;
                if (!name_at(pos)) {
                    return false;
                }
                break;
            case dns_type::rp:
                if (!name_at(pos) || !name_at(pos)) {
                    return false;
                }
                break;
            case dns_type::srv:
                if (end - pos < 6) {
                    return false;
                }
                out.insert(out.end(), m + pos, m + pos + 6);
                pos += 6;
                if (!name_at(pos)) {
                    return false;
                }
                break;
            case dns_type::naptr: {
                if (end - pos < 4) {
                    return false;
                }
                out.insert(out.end(), m + pos, m + pos + 4);
                pos += 4;
                for (int s = 0; s < 3; ++s) {
                    if (pos >= end || end - pos < size_t(m[pos]) + 1) {
                        return false;
                    }
                    out.insert(out.end(), m + pos, m + pos + m[pos] + 1);
                    pos += size_t(m[pos]) + 1;
                }
                if (!name_at(pos)) {
                    return false;
                }
                break;
            }
            default:
                break;
        }
        if (pos > end) {
            return false;
        }
        out.insert(out.end(), m + pos, m + end);   // the fixed rest (SOA's numbers) or the whole data
        return dns_rdata_check(rec.type, out.data(), out.size());
    }

    bool dns_write_rdata(DnsWriter& w, uint16_t type, const uint8_t* p, size_t n) noexcept {
        if (!dns_compressible(type)) {
            return w.bytes(p, n);
        }
        size_t i = 0;
        auto name = [&]() {
            size_t size = dns_wire_name_size(p + i, n - i);
            if (size == 0) {
                return false;
            }
            DnsName nm;
            dns_wire_name_read(p + i, size, nm);
            i += size;
            return w.name(nm, true);
        };
        switch (type) {
            case dns_type::mx:
                if (n < 2 || !w.bytes(p, 2)) {
                    return false;
                }
                i = 2;
                if (!name()) {
                    return false;
                }
                break;
            case dns_type::soa:
                if (!name() || !name()) {
                    return false;
                }
                break;
            default:
                if (!name()) {
                    return false;
                }
        }
        return w.bytes(p + i, n - i);
    }

    void dns_rdata_canonical(uint16_t type, const uint8_t* p, size_t n, DnsBytes& out) {
        out.assign(p, p + n);
        if (!dns_canonical_names(type)) {
            return;
        }
        dns_rdata_walk(type, p, n, [&](DnsField field, size_t at, size_t size) {
            if (field == DnsField::name) {
                for (size_t i = at; i < at + size;) {
                    size_t len = out[i];
                    for (size_t k = 1; k <= len; ++k) {
                        uint8_t& b = out[i + k];
                        b = uint8_t(b | (uint8_t(b - 'A') < 26 ? 0x20 : 0));
                    }
                    i += len + 1;
                    if (len == 0) {
                        break;
                    }
                }
            }
        });
    }

    int dns_name_compare(const DnsName& a, const DnsName& b) noexcept {
        return dns_name_compare(a.bytes, b.bytes);
    }

    int dns_name_compare(const uint8_t* a, const uint8_t* b) noexcept {
        size_t la[128], lb[128];
        size_t na = 0, nb = 0;
        for (size_t i = 0; a[i] != 0 && na < 128; i += size_t(a[i]) + 1) {
            la[na++] = i;
        }
        for (size_t i = 0; b[i] != 0 && nb < 128; i += size_t(b[i]) + 1) {
            lb[nb++] = i;
        }
        while (na > 0 && nb > 0) {
            const uint8_t* x = a + la[--na];
            const uint8_t* y = b + lb[--nb];
            size_t lx = x[0], ly = y[0];
            size_t common = lx < ly ? lx : ly;
            for (size_t k = 1; k <= common; ++k) {
                uint8_t cx = uint8_t(x[k] | (uint8_t(x[k] - 'A') < 26 ? 0x20 : 0));
                uint8_t cy = uint8_t(y[k] | (uint8_t(y[k] - 'A') < 26 ? 0x20 : 0));
                if (cx != cy) {
                    return cx < cy ? -1 : 1;
                }
            }
            if (lx != ly) {
                return lx < ly ? -1 : 1;
            }
        }
        if (na == nb) {
            return 0;
        }
        return na < nb ? -1 : 1;
    }

    bool dns_name_under(const DnsName& a, const DnsName& b) noexcept {
        return dns_name_under(a.bytes, a.size, b.bytes, b.size);
    }

    bool dns_name_under(const uint8_t* a, size_t a_size, const uint8_t* b, size_t b_size) noexcept {
        if (a_size < b_size) {
            return false;
        }
        size_t i = 0;
        while (a_size - i > b_size) {
            i += size_t(a[i]) + 1;
        }
        if (a_size - i != b_size) {
            return false;   // the suffix does not start at a label
        }
        return dns_name_equal(a + i, b, b_size);
    }

    bool dns_name_parent(const DnsName& a, DnsName& out) noexcept {
        if (a.is_root()) {
            return false;
        }
        size_t skip = size_t(a.bytes[0]) + 1;
        copy_bytes(out.bytes, a.bytes + skip, a.size - skip);
        out.size = uint16_t(a.size - skip);
        return true;
    }

    std::string dns_record_line(const DnsName& owner, uint16_t type, uint32_t ttl, const uint8_t* rdata, size_t n) {
        std::string line;
        dns_name_text(owner, line);
        line += '\t';
        line += std::to_string(ttl);
        line += "\tIN\t";
        line += dns_type_text(type);
        line += '\t';
        if (!dns_rdata_to_text(type, rdata, n, line)) {
            line += "\\# " + std::to_string(n);
            if (n) {
                line += ' ';
                dns_hex_encode(rdata, n, line);
            }
        }
        return line;
    }
}
