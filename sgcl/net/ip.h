//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/array.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/io/error.h>
#include <sgcl/txt/format.h>
#include <sgcl/net/error.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <string_view>

namespace sgcl::inline v1::net {
    namespace detail { using namespace sgcl::detail; }
    class ip_network;
    class endpoint;

    namespace detail {
        struct IpText;

        // The readings of parse without the error: for the library's own
        // tries, where a text that is not an address is no failure
        SGCL_API optional<ip_network> parse_network(std::string_view text) noexcept;
        SGCL_API optional<endpoint> parse_endpoint(std::string_view text) noexcept;
    }

    // An IP address as a value: sixteen bytes of address, the kind (none,
    // v4, v6) and the zone of a scoped IPv6 address ("fe80::1%en0") kept in
    // the object, fifteen bytes at most (IFNAMSIZ is sixteen with the
    // terminator, and every interface name and index fits). Thirty-two
    // bytes, trivially copyable, nothing allocated to make, copy or compare
    // one; Go's netip.Addr, whose zone is a pointer to an interned string.
    //
    // parse takes the forms of RFC 4291 §2.2 for IPv6 (groups of up to
    // four hex digits, one "::", a dotted IPv4 address in the last 32
    // bits) and only the dotted decimal form for IPv4, four fields with
    // no leading zeros: "010.0.0.1" is not an address, since the C
    // library reads the leading zero as octal and a program checking the
    // text would disagree with the socket about where it connects.
    // to_string writes RFC 5952: lowercase, no leading zeros in a group,
    // the longest run of two or more zero groups (the first of equal
    // ones) as "::", and an IPv4-mapped address as "::ffff:1.2.3.4".
    //
    // An IPv4 address and the IPv4-mapped IPv6 address of the same bytes
    // are different values (is_v4 and is_v6), as they are in Go; unmap()
    // turns the second into the first. The predicates look through the
    // mapping (is_loopback of ::ffff:127.0.0.1 is true), except
    // is_unspecified, which is true for 0.0.0.0 and :: only.
    //
    // The order is the kind (none, then v4, then v6), the bytes, the zone.
    class ip_address {
    public:
        ip_address() noexcept = default;   // empty: !is_valid()

        // "10.0.0.1", "2001:db8::1", "fe80::1%en0", "::ffff:1.2.3.4";
        // net::errc::invalid_address for anything else (no surrounding
        // spaces, no brackets)
        static expected<ip_address, io::error> parse(string_view text) noexcept;

        // The address a literal in the program spells: what parse gives,
        // or bad_expected_access<io::error> with parse's message. Input
        // is parsed; a text the program itself wrote is constructed
        // (DESIGN 234).
        SGCL_INLINE_HOT explicit ip_address(string_view text)
        : ip_address(parse(text).value()) {
        }

        // A char array is read up to its first NUL or its end, never past
        // (RULES 4, DESIGN 980): the better match for an array, which never
        // decays into the view's strlen
        template<size_t N>
        SGCL_INLINE_HOT explicit ip_address(const char (&text)[N])
        : ip_address(sgcl::detail::array_text<char, std::char_traits<char>>(text)) {
        }

        // A null pointer is no text (a string_view would take it, C++20)
        ip_address(std::nullptr_t) = delete;

        SGCL_API static ip_address v4(uint8_t a, uint8_t b, uint8_t c, uint8_t d) noexcept;

        SGCL_API static ip_address v6(const array<uint8_t, 16>& bytes) noexcept;

        SGCL_INLINE_HOT static ip_address loopback_v4() noexcept {
            return v4(127, 0, 0, 1);
        }

        SGCL_INLINE_HOT static ip_address loopback_v6() noexcept {
            ip_address r;
            r._kind = Kind6;
            r._bytes[15] = 1;
            return r;
        }

        SGCL_INLINE_HOT static ip_address any_v4() noexcept {
            return v4(0, 0, 0, 0);
        }

        SGCL_INLINE_HOT static ip_address any_v6() noexcept {
            ip_address r;
            r._kind = Kind6;
            return r;
        }

        SGCL_INLINE_HOT bool is_valid() const noexcept {
            return _kind != KindNone;
        }

        SGCL_INLINE_HOT bool is_v4() const noexcept {
            return _kind == Kind4;
        }

        SGCL_INLINE_HOT bool is_v6() const noexcept {
            return _kind == Kind6;
        }

        // ::ffff:a.b.c.d
        SGCL_INLINE_HOT bool is_v4_mapped() const noexcept {
            return _kind == Kind6 && _mapped_prefix();
        }

        // The IPv4 address of an IPv4-mapped one; any other unchanged
        SGCL_INLINE_HOT ip_address unmap() const noexcept {
            if (!is_v4_mapped()) {
                return *this;
            }
            return v4(_bytes[12], _bytes[13], _bytes[14], _bytes[15]);
        }

        // 127.0.0.0/8, ::1
        SGCL_INLINE_HOT bool is_loopback() const noexcept {
            auto a = unmap();
            return a.is_v4() ? a._bytes[12] == 127 : a.is_v6() && a._is_v6_value(0, 1);
        }

        // RFC 1918 (10/8, 172.16/12, 192.168/16) and RFC 4193 (fc00::/7)
        SGCL_INLINE_HOT bool is_private() const noexcept {
            auto a = unmap();
            if (a.is_v4()) {
                uint8_t x = a._bytes[12], y = a._bytes[13];
                return x == 10 || (x == 172 && (y & 0xf0) == 16) || (x == 192 && y == 168);
            }
            return a.is_v6() && (a._bytes[0] & 0xfe) == 0xfc;
        }

        // 0.0.0.0, ::
        SGCL_INLINE_HOT bool is_unspecified() const noexcept {
            return is_v4() ? _v4_word() == 0 : is_v6() && _is_v6_value(0, 0);
        }

        // 224.0.0.0/4, ff00::/8
        SGCL_INLINE_HOT bool is_multicast() const noexcept {
            auto a = unmap();
            return a.is_v4() ? (a._bytes[12] & 0xf0) == 0xe0 : a.is_v6() && a._bytes[0] == 0xff;
        }

        // Link-local unicast: 169.254.0.0/16, fe80::/10
        SGCL_INLINE_HOT bool is_link_local() const noexcept {
            auto a = unmap();
            if (a.is_v4()) {
                return a._bytes[12] == 169 && a._bytes[13] == 254;
            }
            return a.is_v6() && a._bytes[0] == 0xfe && (a._bytes[1] & 0xc0) == 0x80;
        }

        // Neither unspecified, nor loopback, multicast, link-local unicast,
        // nor the IPv4 broadcast address (a private address is global
        // unicast: the name is the RFC's, not a statement about routing)
        SGCL_INLINE_HOT bool is_global_unicast() const noexcept {
            auto a = unmap();
            if (!a.is_valid()) {
                return false;
            }
            if (a.is_v4() && (a._v4_word() == 0 || a._v4_word() == 0xffffffffu)) {
                return false;
            }
            if (a.is_v6() && a._is_v6_value(0, 0)) {
                return false;
            }
            return !a.is_loopback() && !a.is_multicast() && !a.is_link_local() && !a._is_link_local_multicast();
        }

        // The sixteen bytes in network order; an IPv4 address as the
        // IPv4-mapped one, ::ffff:a.b.c.d (the form a dual-stack socket
        // sees), its four bytes the last four
        // (inline: per lookup of ip_set/prefix_map, net_more.ip_set_contains
        // +4..15 % as a library call; regress-modules 2)
        SGCL_INLINE_HOT array<uint8_t, 16> bytes() const noexcept {
            array<uint8_t, 16> out = {};
            for (size_t i = 0; i < 16; ++i) {
                out[i] = _bytes[i];
            }
            return out;
        }

        // "en0" of "fe80::1%en0"; empty for an address without one
        SGCL_INLINE_HOT string zone() const noexcept {
            return string(std::string_view(_zone.data(), _zone_size()));
        }

        SGCL_INLINE_HOT bool has_zone() const noexcept {
            return _zone[0] != 0;
        }

        // The address with the zone given ("" removes it); an IPv4 address
        // has no zone and is returned unchanged. A zone longer than fifteen
        // bytes, or with a NUL in it, is invalid_argument
        SGCL_API ip_address with_zone(string_view zone) const;

        // The address one above (below), the zone kept; the empty address
        // past the last one (below the first) of the kind
        SGCL_API ip_address next() const noexcept;

        SGCL_API ip_address prev() const noexcept;

        // RFC 5952 for IPv6, dotted decimal for IPv4, "invalid IP" for the
        // empty address (Go's text)
        SGCL_API string to_string() const noexcept;

        auto operator<=>(const ip_address&) const noexcept = default;
        bool operator==(const ip_address&) const noexcept = default;

    private:
        static constexpr uint8_t KindNone = 0, Kind4 = 4, Kind6 = 6;
        static constexpr size_t ZoneCapacity = 15;

        // The longest text to_string writes: eight groups, seven colons,
        // the zone and its '%'
        static constexpr size_t MaxText = 39 + 1 + 15;

        // What to_string writes, into out (MaxText bytes): its length; for
        // the texts of a network and an endpoint, made without a string between
        size_t write_text(char* out) const noexcept;

        friend struct std::hash<ip_address>;
        friend struct detail::IpText;
        friend class ip_network;
        friend class endpoint;
        friend void format_value(txt::format_sink& out, const ip_address& address, const txt::format_spec& spec) noexcept;

        bool _mapped_prefix() const noexcept {
            for (size_t i = 0; i < 10; ++i) {
                if (_bytes[i]) {
                    return false;
                }
            }
            return _bytes[10] == 0xff && _bytes[11] == 0xff;
        }

        // Whether the sixteen bytes are all `fill` but the last, which is `last`
        SGCL_API bool _is_v6_value(uint8_t fill, uint8_t last) const noexcept;

        SGCL_INLINE_HOT uint32_t _v4_word() const noexcept {
            return (uint32_t(_bytes[12]) << 24) | (uint32_t(_bytes[13]) << 16) | (uint32_t(_bytes[14]) << 8) | _bytes[15];
        }

        // 224.0.0.0/24, ff02::/16
        SGCL_INLINE_HOT bool _is_link_local_multicast() const noexcept {
            if (is_v4()) {
                return _bytes[12] == 224 && _bytes[13] == 0 && _bytes[14] == 0;
            }
            return is_v6() && _bytes[0] == 0xff && (_bytes[1] & 0x0f) == 0x02;
        }

        size_t _zone_size() const noexcept {
            size_t n = 0;
            while (n < ZoneCapacity && _zone[n]) {
                ++n;
            }
            return n;
        }

        uint8_t _kind = KindNone;
        std::array<uint8_t, 16> _bytes = {};
        std::array<char, ZoneCapacity> _zone = {};
    };

    namespace detail {
        // The parsers over a view, for the module's own use (an endpoint, a
        // network, a "host:port" to dial): an address or nothing
        struct IpText {
            SGCL_API static bool parse_v4(std::string_view s, uint8_t* out) noexcept;

            SGCL_INLINE_HOT static int hex_value(char c) noexcept {
                if (c >= '0' && c <= '9') {
                    return c - '0';
                }
                if (c >= 'a' && c <= 'f') {
                    return c - 'a' + 10;
                }
                if (c >= 'A' && c <= 'F') {
                    return c - 'A' + 10;
                }
                return -1;
            }

            // RFC 4291 §2.2: groups of one to four hex digits separated by
            // ':', one "::" standing for one or more zero groups, and the last
            // two groups optionally written as a dotted IPv4 address
            SGCL_API static bool parse_v6(std::string_view s, uint8_t* out) noexcept;

            SGCL_API static optional<ip_address> parse(std::string_view s) noexcept;

            // RFC 5952 §4: into out, its length. write_v6 and write_v4 (and
            // _mapped_prefix, _zone_size, write_text) stay in the header as at
            // the base: format_value and the texts of a network and an
            // endpoint write one per value, and write_text out of line took
            // a call more, 5 % of to_string's 20 ns (DESIGN 812). The three
            // to_string are out of line (DESIGN 823): inline, their buffer on
            // the caller's stack, clang kept the buffer's address in a
            // coroutine's frame and read the text from the first run's stack
            // after a resume elsewhere (LLVM issue 236815); the call
            // costs about 0.5 ns of the 20
            static size_t write_v6(const ip_address& a, char* out) noexcept {
                static constexpr char digits[] = "0123456789abcdef";
                char* p = out;
                if (a._mapped_prefix()) {
                    std::memcpy(p, "::ffff:", 7);
                    p += 7;
                    p += write_v4(a._bytes.data() + 12, p);
                    return size_t(p - out);
                }
                unsigned groups[8];
                for (int g = 0; g < 8; ++g) {
                    groups[g] = (unsigned(a._bytes[2 * g]) << 8) | a._bytes[2 * g + 1];
                }
                int best = -1, best_len = 1;   // a run of one zero group is written as "0" (§4.2.2)
                for (int g = 0; g < 8;) {
                    if (groups[g] != 0) {
                        ++g;
                        continue;
                    }
                    int start = g;
                    while (g < 8 && groups[g] == 0) {
                        ++g;
                    }
                    if (g - start > best_len) {   // the first of equal runs (§4.2.3)
                        best = start;
                        best_len = g - start;
                    }
                }
                for (int g = 0; g < 8; ++g) {
                    if (g == best) {
                        *p++ = ':';
                        *p++ = ':';
                        g += best_len - 1;
                        continue;
                    }
                    if (g > 0 && g != best + best_len) {
                        *p++ = ':';
                    }
                    unsigned v = groups[g];
                    bool started = false;
                    for (int shift = 12; shift >= 0; shift -= 4) {
                        unsigned d = (v >> shift) & 0xf;
                        if (d || started || shift == 0) {
                            *p++ = digits[d];
                            started = true;
                        }
                    }
                }
                return size_t(p - out);
            }

            static size_t write_v4(const uint8_t* b, char* out) noexcept {
                char* p = out;
                for (int i = 0; i < 4; ++i) {
                    if (i) {
                        *p++ = '.';
                    }
                    unsigned v = b[i];
                    if (v >= 100) {
                        *p++ = char('0' + v / 100);
                    }
                    if (v >= 10) {
                        *p++ = char('0' + v / 10 % 10);
                    }
                    *p++ = char('0' + v % 10);
                }
                return size_t(p - out);
            }

            SGCL_INLINE_HOT static std::string_view view(const string& s) noexcept {
                return std::string_view(s.data(), s.size());
            }
        };
    }

    SGCL_INLINE_HOT expected<ip_address, io::error> ip_address::parse(string_view text) noexcept {
        if (auto a = detail::IpText::parse(text)) {
            return *a;
        }
        return unexpected(detail::net_error(errc::invalid_address, "parse IP address", string(text)));
    }



    SGCL_INLINE_HOT size_t ip_address::write_text(char* out) const noexcept {
        if (is_v4()) {
            return detail::IpText::write_v4(_bytes.data() + 12, out);
        }
        if (!is_v6()) {
            std::memcpy(out, "invalid IP", 10);
            return 10;
        }
        size_t n = detail::IpText::write_v6(*this, out);
        size_t z = _zone_size();
        if (z) {
            out[n++] = '%';
            sgcl::detail::copy_bytes(out + n, _zone.data(), z);
            n += z;
        }
        return n;
    }

    // A network in CIDR notation, an address and the length of its prefix
    // in bits ("10.0.0.0/8", "2001:db8::/32"): Go's netip.Prefix. The
    // address is kept as given ("10.1.2.3/8" is a value of its own);
    // masked() clears the bits past the prefix. No zone: a network is
    // not scoped to an interface.
    class ip_network {
    public:
        ip_network() noexcept = default;   // empty: !is_valid()

        // bits in 0..32 for IPv4, 0..128 for IPv6, else
        // invalid_argument; the zone of the address dropped; the
        // empty address gives the empty network
        SGCL_INLINE_HOT ip_network(ip_address address, int bits)
        : _address(address.is_v6() ? address.with_zone(string()) : address)
        , _bits(address.is_valid() ? int16_t(bits) : int16_t(-1)) {
            if (address.is_valid() && (bits < 0 || bits > (address.is_v4() ? 32 : 128))) {
                throw invalid_argument("sgcl::net::ip_network: the prefix length is out of range for the address");
            }
        }

        // "address/bits": the address as ip_address::parse takes it, but
        // without a zone; bits in decimal without a sign or a leading zero
        static expected<ip_network, io::error> parse(string_view text) noexcept;

        // The network a literal spells: parse's value or its
        // bad_expected_access<io::error> (DESIGN 234)
        SGCL_INLINE_HOT explicit ip_network(string_view text)
        : ip_network(parse(text).value()) {
        }

        // A char array is read up to its first NUL or its end, never past
        // (RULES 4, DESIGN 980): the better match for an array, which never
        // decays into the view's strlen
        template<size_t N>
        SGCL_INLINE_HOT explicit ip_network(const char (&text)[N])
        : ip_network(sgcl::detail::array_text<char, std::char_traits<char>>(text)) {
        }

        // A null pointer is no text (a string_view would take it, C++20)
        ip_network(std::nullptr_t) = delete;

        SGCL_INLINE_HOT bool is_valid() const noexcept {
            return _address.is_valid() && _bits >= 0;
        }

        SGCL_INLINE_HOT ip_address address() const noexcept {
            return _address;
        }

        // The length of the prefix, -1 for the empty network
        SGCL_INLINE_HOT int bits() const noexcept {
            return _bits;
        }

        // The same network with the bits past the prefix cleared
        SGCL_INLINE_HOT ip_network masked() const noexcept {
            if (!is_valid()) {
                return ip_network();
            }
            ip_network r = *this;
            r._address = _masked_address();
            return r;
        }

        // Whether the address lies in the network: the same kind (an
        // IPv4-mapped address is not in an IPv4 network), no zone, the
        // prefix equal
        SGCL_INLINE_HOT bool contains(const ip_address& a) const noexcept {
            if (!is_valid() || !a.is_valid() || a.is_v4() != _address.is_v4() || a.has_zone()) {
                return false;
            }
            return _prefix_equal(_address, a, _bits);
        }

        // Whether the two networks have an address in common
        SGCL_INLINE_HOT bool overlaps(const ip_network& o) const noexcept {
            if (!is_valid() || !o.is_valid() || _address.is_v4() != o._address.is_v4()) {
                return false;
            }
            return _prefix_equal(_address, o._address, std::min(_bits, o._bits));
        }

        // "10.0.0.0/8"; "invalid Prefix" for the empty network (Go's text)
        SGCL_API string to_string() const noexcept;

        // The most bytes write_text writes
        static constexpr size_t MaxText = ip_address::MaxText + 4;

        // What to_string writes, into out (MaxText bytes): its length; for
        // a line made without a string (slog)
        SGCL_API size_t write_text(char* out) const noexcept;

        auto operator<=>(const ip_network&) const noexcept = default;
        bool operator==(const ip_network&) const noexcept = default;

    private:
        friend struct std::hash<ip_network>;

        SGCL_API ip_address _masked_address() const noexcept;

        // The first `bits` bits of the two addresses of one kind equal
        SGCL_API static bool _prefix_equal(const ip_address& x, const ip_address& y, int bits) noexcept;

        ip_address _address;
        int16_t _bits = -1;
    };
}

namespace sgcl::inline v1::net {
    // An IP address and a port: where a socket is bound or connected
    // (Go's netip.AddrPort). "1.2.3.4:80", "[::1]:443", "[fe80::1%en0]:80":
    // an IPv6 address always in brackets, an IPv4 address never.
    class endpoint {
    public:
        endpoint() noexcept = default;   // empty: !is_valid()

        SGCL_INLINE_HOT endpoint(ip_address address, uint16_t port) noexcept
        : _address(address)
        , _port(port) {
        }

        // "address:port" with the port in decimal (0..65535, leading
        // zeros allowed, no sign); net::errc::invalid_address for
        // anything else
        static expected<endpoint, io::error> parse(string_view text) noexcept;

        // The endpoint a literal spells: parse's value or its
        // bad_expected_access<io::error> (DESIGN 234)
        SGCL_INLINE_HOT explicit endpoint(string_view text)
        : endpoint(parse(text).value()) {
        }

        // A char array is read up to its first NUL or its end, never past
        // (RULES 4, DESIGN 980): the better match for an array, which never
        // decays into the view's strlen
        template<size_t N>
        SGCL_INLINE_HOT explicit endpoint(const char (&text)[N])
        : endpoint(sgcl::detail::array_text<char, std::char_traits<char>>(text)) {
        }

        // A null pointer is no text (a string_view would take it, C++20)
        endpoint(std::nullptr_t) = delete;

        SGCL_INLINE_HOT ip_address address() const noexcept {
            return _address;
        }

        SGCL_INLINE_HOT uint16_t port() const noexcept {
            return _port;
        }

        SGCL_INLINE_HOT bool is_valid() const noexcept {
            return _address.is_valid();
        }

        // "1.2.3.4:80", "[::1]:80"; "invalid AddrPort" for the empty one
        SGCL_API string to_string() const noexcept;

        // The most bytes write_text writes
        static constexpr size_t MaxText = ip_address::MaxText + 8;

        // What to_string writes, into out (MaxText bytes): its length; for
        // a line made without a string (slog, a server's access log)
        SGCL_API size_t write_text(char* out) const noexcept;

        auto operator<=>(const endpoint&) const noexcept = default;
        bool operator==(const endpoint&) const noexcept = default;

    private:
        ip_address _address;
        uint16_t _port = 0;
    };

    namespace detail {
        // A decimal port: digits only, 0..65535
        SGCL_API optional<uint16_t> parse_port(std::string_view s) noexcept;

        // "host:port" taken apart at the last ':', the brackets of an IPv6
        // host removed (bracketed: whether they were there); the host may
        // be empty (":80"), the port may not
        struct HostPort {
            std::string_view host;
            std::string_view port;
            bool bracketed = false;
        };

        SGCL_API optional<HostPort> split_host_port(std::string_view s) noexcept;
    }

    SGCL_INLINE_HOT expected<endpoint, io::error> endpoint::parse(string_view text) noexcept {
        if (auto e = detail::parse_endpoint(text)) {
            return *e;
        }
        return unexpected(detail::net_error(errc::invalid_address, "parse endpoint", string(text)));
    }


}

namespace sgcl::inline v1::net {
    namespace detail { using namespace sgcl::detail; }
    SGCL_INLINE_HOT expected<ip_network, io::error> ip_network::parse(string_view text) noexcept {
        if (auto n = detail::parse_network(text)) {
            return *n;
        }
        return unexpected(detail::net_error(errc::invalid_address, "parse IP network", string(text)));
    }



    // txt::format and println: {} is to_string() ("fe80::1%en0",
    // "10.0.0.0/8", "[::1]:443"), in the field's width, fill and alignment
    // as a string's ({:>40}); written from the bytes, nothing allocated
    SGCL_INLINE_HOT void format_value(txt::format_sink& out, const ip_address& address, const txt::format_spec& spec) noexcept {
        char buf[ip_address::MaxText];
        txt::write_padded(out, std::string_view(buf, address.write_text(buf)), spec);
    }

    SGCL_INLINE_HOT void format_value(txt::format_sink& out, const ip_network& network, const txt::format_spec& spec) noexcept {
        char buf[ip_network::MaxText];
        txt::write_padded(out, std::string_view(buf, network.write_text(buf)), spec);
    }

    SGCL_INLINE_HOT void format_value(txt::format_sink& out, const endpoint& e, const txt::format_spec& spec) noexcept {
        char buf[endpoint::MaxText];
        txt::write_padded(out, std::string_view(buf, e.write_text(buf)), spec);
    }
}

// Which specifications the addresses take, for the pattern checked where
// it is compiled: none but the width, the fill and the alignment ({:x} and
// {:.3} are errors of the compiler); the writing is format_value's, above
template<>
struct sgcl::txt::formatter<sgcl::net::ip_address> {
    SGCL_INLINE_HOT static constexpr bool takes(char type) noexcept {
        return !type;
    }

    SGCL_INLINE_HOT static constexpr bool takes_precision() noexcept {
        return false;
    }
};

template<>
struct sgcl::txt::formatter<sgcl::net::ip_network> {
    SGCL_INLINE_HOT static constexpr bool takes(char type) noexcept {
        return !type;
    }

    SGCL_INLINE_HOT static constexpr bool takes_precision() noexcept {
        return false;
    }
};

template<>
struct sgcl::txt::formatter<sgcl::net::endpoint> {
    SGCL_INLINE_HOT static constexpr bool takes(char type) noexcept {
        return !type;
    }

    SGCL_INLINE_HOT static constexpr bool takes_precision() noexcept {
        return false;
    }
};

template<>
struct std::hash<sgcl::net::ip_address> {
    SGCL_INLINE_HOT size_t operator()(const sgcl::net::ip_address& a) const noexcept {
        uint64_t w[4];
        static_assert(sizeof(sgcl::net::ip_address) == 32);
        std::memcpy(w, &a, sizeof(w));
        uint64_t h = 0x9e3779b97f4a7c15ull;
        for (uint64_t x : w) {
            h = (h ^ x) * 0xff51afd7ed558ccdull;
            h ^= h >> 32;
        }
        return size_t(h);
    }
};

template<>
struct std::hash<sgcl::net::ip_network> {
    SGCL_INLINE_HOT size_t operator()(const sgcl::net::ip_network& n) const noexcept {
        return std::hash<sgcl::net::ip_address>()(n._address) ^ (size_t(uint16_t(n._bits)) * 0x9e3779b97f4a7c15ull);
    }
};

template<>
struct std::hash<sgcl::net::endpoint> {
    SGCL_INLINE_HOT size_t operator()(const sgcl::net::endpoint& e) const noexcept {
        return std::hash<sgcl::net::ip_address>()(e.address()) ^ (size_t(e.port()) * 0xc2b2ae3d27d4eb4full);
    }
};

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::ip_address) == 32);
    static_assert(alignof(sgcl::net::ip_address) == 1);
    static_assert(sizeof(sgcl::net::ip_network) == 34);
    static_assert(alignof(sgcl::net::ip_network) == 2);
    static_assert(sizeof(sgcl::net::endpoint) == 34);
    static_assert(alignof(sgcl::net::endpoint) == 2);
}
#endif
// ABI layout end
