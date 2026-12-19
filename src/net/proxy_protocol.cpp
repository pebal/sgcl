//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/proxy_protocol.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/detail/fd.h>
#include <sgcl/net/error.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/proxy_protocol.h>
#include <sgcl/net/socket.h>
#include <sgcl/hash/crc32.h>
#include <src/core/detail/counted_memory.h>
#include <src/net/connection_state.h>
#include <src/net/proxy_protocol_state.h>
#include <src/net/detail/lent.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace sgcl::inline v1::net::proxy_protocol {
    auto header::_text(uint8_t type) const noexcept -> optional<string> {
        for (auto& t : tlvs) {
            if (t.type == type) {
                return string(std::string_view(reinterpret_cast<const char*>(t.value.data()), t.value.size()));
            }
        }
        return nullopt;
    }

    namespace detail {
        async::task<expected<optional<header>, io::error>> read_header(net::connection c) noexcept {
            auto& impl = ConnectionAccess::impl(c);
            sgcl::detail::CountedVector<uint8_t> got;   // the header's bytes taken so far (a v2 header up to 64 KiB of TLVs): counted (RULES 3.6 e, DESIGN 1423)
            uint8_t look[512];
            int pause_ms = ProxyPeekFirstPauseMs;
            size_t partial = 0;   // the bytes the last partial peek saw
            for (;;) {
                bool supported = true;
                auto p = impl.try_raw_peek(span<byte>(reinterpret_cast<byte*>(look), sizeof look), supported);
                if (!supported) {
                    co_return unexpected(system_error(EOPNOTSUPP, "read PROXY header", impl.describe()));
                }
                if (!p) {
                    co_return unexpected(p.error());
                }
                if (!*p) {
                    auto r = co_await impl.raw_readable();
                    if (!r) {
                        co_return unexpected(r.error());
                    }
                    continue;
                }
                const size_t n = **p;
                if (n == 0) {
                    if (got.empty()) {
                        co_return optional<header>();   // the end before a byte: no header, and the reader finds the end
                    }
                    co_return unexpected(io::error(make_error_code(io::errc::unexpected_eof), "read PROXY header", impl.describe()));
                }
                const size_t before = got.size();
                got.insert(got.end(), look, look + n);
                Scan s = scan(got.data(), got.size());
                if (s.kind == Scan::not_header) {
                    if (before == 0) {
                        co_return optional<header>();
                    }
                    co_return unexpected(malformed("no PROXY signature"));
                }
                if (s.kind == Scan::malformed) {
                    co_return unexpected(malformed("v1: no line within 107 bytes"));
                }
                if (s.kind == Scan::complete) {
                    got.resize(s.size);
                }
                if (s.kind == Scan::complete || s.confirmed) {
                    const size_t take = got.size() - before;   // header bytes only: those of the peek up to its end
                    auto r = co_await net::detail::async_lent_read_full(c, span<byte>(reinterpret_cast<byte*>(got.data() + before), take));
                    if (!r) {
                        co_return unexpected(r.error());
                    }
                    if (*r != take) {
                        co_return unexpected(io::error(make_error_code(io::errc::unexpected_eof), "read PROXY header", impl.describe()));
                    }
                    if (s.kind == Scan::complete) {
                        auto h = parse(got.data(), got.size());
                        if (!h) {
                            co_return unexpected(h.error());
                        }
                        co_return optional<header>(std::move(h->first));
                    }
                    continue;
                }
                // the start of a signature cut by the segment: nothing
                // taken (it may be no header), looked at again shortly, the
                // pause doubled while nothing more comes (a client that
                // sends "P" and stays silent costs a few dozen peeks over
                // the header's time, not one a millisecond)
                got.resize(before);
                if (impl.deadline(Descriptor::Read) != time_point() && sgcl::clock::now() >= impl.deadline(Descriptor::Read)) {
                    co_return unexpected(system_error(ETIMEDOUT, "read PROXY header", impl.describe()));
                }
                if (n > partial) {
                    partial = n;
                    pause_ms = ProxyPeekFirstPauseMs;
                }
                co_await async::sleep(std::chrono::milliseconds(pause_ms));
                pause_ms = std::min(pause_ms * 2, ProxyPeekLastPauseMs);
            }
        }

        bool trusted(const Settings& s, const endpoint& peer) noexcept {
            if (s.trusted.empty() || !peer.is_valid()) {
                return true;
            }
            return s.trusted.contains(peer.address());
        }
    }

    expected<net::listener, io::error> listen(const net::listener& inner, const options& o) {
        io::detail::held(inner, "net::listener");   // an empty listener: its logic_error at the call, before the options' checks (DESIGN 1100)
        if (auto e = detail::refused_options(o, !inner.path().empty())) {
            return unexpected(*e);
        }
        tracked_ptr<detail::Settings> s = make_tracked<detail::Settings>();
        s->trusted = o.trusted;
        s->required = o.required;
        s->header_timeout = o.header_timeout;
        s->max_pending = o.max_pending;
        tracked_ptr<detail::ProxyListenerImpl> impl = make_tracked<detail::ProxyListenerImpl>(inner, s);
        detail::ProxyListenerImpl::start(impl);
        return net::detail::ListenerAccess::make(tracked_ptr<net::detail::ListenerImpl>(std::move(impl)));
    }

    optional<header> header_of(const net::connection& c) {
        io::detail::check_empty(c);   // an empty connection: the logic_error at the call (DESIGN 782)
        auto p = net::detail::ConnectionAccess::impl(c).proxy_header();
        if (!p) {
            return nullopt;
        }
        return *p;
    }

    expected<net::connection, io::error> connect(const string& address, const header& h) {
        auto bytes = h.to_bytes();
        auto c = net::tcp::connect(address);
        if (!c) {
            return unexpected(c.error());
        }
        auto w = c->write(bytes);
        if (!w) {
            (void)c->close();
            return unexpected(w.error());
        }
        return *c;
    }
}

namespace sgcl::inline v1::net::proxy_protocol {
    tlv::tlv(uint8_t type, vector<byte> value) noexcept
    : type(type)
    , value(std::move(value)) {
    }

    tlv::tlv(uint8_t type, string_view text) noexcept
    : type(type)
    , value(reinterpret_cast<const byte*>(text.data()), reinterpret_cast<const byte*>(text.data()) + text.size()) {
    }

    namespace detail {
        Scan scan(const uint8_t* b, size_t n) noexcept {
            Scan r;
            if (n == 0) {
                r.kind = Scan::need_more;
                return r;
            }
            if (b[0] == 'P') {
                static constexpr char Prefix[] = "PROXY ";
                const size_t k = n < 6 ? n : 6;
                for (size_t i = 0; i < k; ++i) {
                    if (b[i] != uint8_t(Prefix[i])) {
                        return r;
                    }
                }
                if (n < 6) {
                    r.kind = Scan::need_more;
                    return r;
                }
                r.confirmed = true;
                const size_t m = n < V1Max ? n : V1Max;
                for (size_t i = 6; i < m; ++i) {
                    if (b[i] == '\n') {
                        r.kind = b[i - 1] == '\r' ? Scan::complete : Scan::malformed;
                        r.size = i + 1;
                        return r;
                    }
                }
                r.kind = n >= V1Max ? Scan::malformed : Scan::need_more;
                return r;
            }
            if (b[0] == V2Signature[0]) {
                const size_t k = n < 12 ? n : 12;
                for (size_t i = 0; i < k; ++i) {
                    if (b[i] != V2Signature[i]) {
                        return r;
                    }
                }
                if (n < 12) {
                    r.kind = Scan::need_more;
                    return r;
                }
                r.confirmed = true;
                if (n < V2Fixed) {
                    r.kind = Scan::need_more;
                    return r;
                }
                r.size = V2Fixed + (size_t(b[14]) << 8 | b[15]);
                r.kind = n >= r.size ? Scan::complete : Scan::need_more;
                return r;
            }
            return r;
        }

        bool v1_port(std::string_view s, uint16_t& out) noexcept {
            if (s.empty() || s.size() > 5) {
                return false;
            }
            uint32_t v = 0;
            for (char c : s) {
                if (c < '0' || c > '9') {
                    return false;
                }
                v = v * 10 + uint32_t(c - '0');
            }
            if (v > 65535) {
                return false;
            }
            out = uint16_t(v);
            return true;
        }

        void put16(vector<byte>& out, size_t v) {
            out.push_back(byte(uint8_t(v >> 8)));
            out.push_back(byte(uint8_t(v)));
        }

        void put_text(vector<byte>& out, std::string_view s) {
            for (char c : s) {
                out.push_back(byte(uint8_t(c)));
            }
        }
    }

    auto header::find(uint8_t type) const noexcept -> optional<vector<byte>> {
        for (auto& t : tlvs) {
            if (t.type == type) {
                return t.value;
            }
        }
        return nullopt;
    }

    auto header::to_bytes(bool crc32c) const -> vector<byte> {
        vector<byte> out;
        const bool addressed = command == proxy_protocol::command::proxy && source.is_valid() && destination.is_valid();
        ip_address s = source.address().unmap();
        ip_address d = destination.address().unmap();
        const bool v4 = s.is_v4() && d.is_v4();
        if (version == proxy_protocol::version::v1) {
            if (!addressed) {
                detail::put_text(out, "PROXY UNKNOWN\r\n");
                return out;
            }
            detail::put_text(out, v4 ? "PROXY TCP4 " : "PROXY TCP6 ");
            detail::put_text(out, _v1_address(s, v4).as_string_view());
            out.push_back(byte(' '));
            detail::put_text(out, _v1_address(d, v4).as_string_view());
            out.push_back(byte(' '));
            detail::put_text(out, std::to_string(source.port()));
            out.push_back(byte(' '));
            detail::put_text(out, std::to_string(destination.port()));
            detail::put_text(out, "\r\n");
            return out;
        }
        for (uint8_t c : detail::V2Signature) {
            out.push_back(byte(c));
        }
        out.push_back(byte(uint8_t(0x20 | (command == proxy_protocol::command::proxy ? 1 : 0))));
        out.push_back(byte(uint8_t(!addressed ? 0x00 : v4 ? 0x11 : 0x21)));
        out.push_back(byte(0));   // the length, set below
        out.push_back(byte(0));
        if (addressed) {
            auto put_address = [&](const ip_address& a) {
                auto bytes = a.bytes();
                for (size_t i = v4 ? 12 : 0; i < 16; ++i) {
                    out.push_back(byte(bytes[i]));
                }
            };
            put_address(v4 ? s : _six(s));
            put_address(v4 ? d : _six(d));
            detail::put16(out, source.port());
            detail::put16(out, destination.port());
        }
        for (auto& t : tlvs) {
            if (t.value.size() > 0xFFFF) {
                throw invalid_argument("sgcl::net::proxy_protocol::header::to_bytes: a TLV is at most 65535 bytes");
            }
            out.push_back(byte(t.type));
            detail::put16(out, t.value.size());
            for (byte x : t.value) {
                out.push_back(x);
            }
        }
        size_t crc_at = 0;
        if (crc32c) {
            out.push_back(byte(tlv_type::crc32c));
            detail::put16(out, 4);
            crc_at = out.size();
            for (int i = 0; i < 4; ++i) {
                out.push_back(byte(0));
            }
        }
        const size_t len = out.size() - detail::V2Fixed;
        if (len > 0xFFFF) {
            throw invalid_argument("sgcl::net::proxy_protocol::header::to_bytes: a v2 header is at most 65535 bytes past its first 16");
        }
        out[14] = byte(uint8_t(len >> 8));
        out[15] = byte(uint8_t(len));
        if (crc32c) {
            hash::crc32c h;
            h.update(span<const byte>(out.data(), out.size()));
            uint32_t v = h.value();
            for (int i = 0; i < 4; ++i) {
                out[crc_at + size_t(i)] = byte(uint8_t(v >> (24 - 8 * i)));
            }
        }
        return out;
    }

    auto header::parse(span<const byte> bytes) noexcept -> expected<pair<header, size_t>, io::error> {
        return detail::parse(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size());
    }

    auto header::_six(const ip_address& a) noexcept -> ip_address {
        if (!a.is_v4()) {
            return a;
        }
        auto b = a.bytes();
        array<uint8_t, 16> six = {};
        six[10] = six[11] = 0xFF;
        for (size_t i = 12; i < 16; ++i) {
            six[i] = b[i];
        }
        return ip_address::v6(six);
    }

    auto header::_v1_address(const ip_address& a, bool v4) noexcept -> string {
        ip_address x = v4 ? a : _six(a);
        if (x.has_zone()) {
            x = ip_address::v6(x.bytes());   // no zone on the wire
        }
        return x.to_string();
    }

    namespace detail {
        expected<pair<header, size_t>, io::error> parse_v1(const uint8_t* b, size_t n) noexcept {
            Scan s = scan(b, n);
            if (s.kind == Scan::need_more) {
                return unexpected(io::error(make_error_code(io::errc::unexpected_eof), "read PROXY header", string("v1")));
            }
            if (s.kind != Scan::complete) {
                return unexpected(malformed("v1: no line within 107 bytes"));
            }
            header h;
            h.version = version::v1;
            std::string_view line(reinterpret_cast<const char*>(b) + 6, s.size - 8);   // past "PROXY ", before "\r\n"
            auto next = [&line](std::string_view& field) {
                size_t sp = line.find(' ');
                field = line.substr(0, sp);
                line = sp == std::string_view::npos ? std::string_view() : line.substr(sp + 1);
                return sp != std::string_view::npos;
            };
            std::string_view proto;
            bool more = next(proto);
            if (proto == "UNKNOWN") {
                h.command = command::local;   // the rest of the line is ignored
                return pair<header, size_t>(std::move(h), s.size);
            }
            const bool v4 = proto == "TCP4";
            if (!v4 && proto != "TCP6") {
                return unexpected(malformed("v1: the protocol is not TCP4, TCP6 or UNKNOWN"));
            }
            std::string_view fields[4];
            for (int i = 0; i < 4; ++i) {
                if (!more) {
                    return unexpected(malformed("v1: fewer than four fields"));
                }
                more = next(fields[i]);
            }
            if (more) {
                return unexpected(malformed("v1: more than four fields"));
            }
            ip_address a[2];
            for (int i = 0; i < 2; ++i) {
                auto x = net::detail::IpText::parse(fields[i]);
                if (!x || x->has_zone() || (v4 ? !x->is_v4() : !x->is_v6())) {
                    return unexpected(malformed("v1: an address of the protocol's family expected"));
                }
                a[i] = *x;
            }
            uint16_t p[2];
            for (int i = 0; i < 2; ++i) {
                if (!v1_port(fields[2 + i], p[i])) {
                    return unexpected(malformed("v1: a port of 0 to 65535 expected"));
                }
            }
            h.command = command::proxy;
            h.source = endpoint(a[0].unmap(), p[0]);
            h.destination = endpoint(a[1].unmap(), p[1]);
            return pair<header, size_t>(std::move(h), s.size);
        }

        expected<pair<header, size_t>, io::error> parse_v2(const uint8_t* b, size_t n) noexcept {
            Scan s = scan(b, n);
            if (s.kind == Scan::need_more) {
                return unexpected(io::error(make_error_code(io::errc::unexpected_eof), "read PROXY header", string("v2")));
            }
            const size_t total = s.size;
            if ((b[12] >> 4) != 2) {
                return unexpected(malformed("v2: version other than 2"));
            }
            const uint8_t cmd = b[12] & 0x0F;
            if (cmd > 1) {
                return unexpected(malformed("v2: command other than LOCAL and PROXY"));
            }
            const uint8_t family = b[13] >> 4;
            const uint8_t transport = b[13] & 0x0F;
            if (family > 3 || transport > 2) {
                return unexpected(malformed("v2: family or transport the specification does not name"));
            }
            header h;
            h.version = version::v2;
            h.command = cmd == 1 ? command::proxy : command::local;
            static constexpr size_t AddressSize[4] = {0, 12, 36, 216};
            const size_t block = total - V2Fixed;
            size_t at = V2Fixed;
            if (block < AddressSize[family]) {
                if (h.command == command::proxy) {
                    return unexpected(malformed("v2: address block shorter than its family's"));
                }
                return pair<header, size_t>(std::move(h), total);   // LOCAL: the addresses ignored, and with them what follows
            }
            if (h.command == command::proxy && (family == 1 || family == 2)) {
                if (family == 1) {
                    h.source = endpoint(ip_address::v4(b[at], b[at + 1], b[at + 2], b[at + 3]), be16(b + at + 8));
                    h.destination = endpoint(ip_address::v4(b[at + 4], b[at + 5], b[at + 6], b[at + 7]), be16(b + at + 10));
                } else {
                    array<uint8_t, 16> x, y;
                    for (size_t i = 0; i < 16; ++i) {
                        x[i] = b[at + i];
                        y[i] = b[at + 16 + i];
                    }
                    h.source = endpoint(ip_address::v6(x).unmap(), be16(b + at + 32));
                    h.destination = endpoint(ip_address::v6(y).unmap(), be16(b + at + 34));
                }
            }
            at += AddressSize[family];
            optional<size_t> crc_at;
            while (at < total) {
                if (total - at < 3) {
                    return unexpected(malformed("v2: a TLV cut short"));
                }
                const uint8_t type = b[at];
                const size_t len = be16(b + at + 1);
                at += 3;
                if (len > total - at) {
                    return unexpected(malformed("v2: a TLV past the header"));
                }
                if (type == tlv_type::crc32c) {
                    if (len != 4 || crc_at) {
                        return unexpected(malformed("v2: a CRC32C TLV not of 4 bytes, or twice"));
                    }
                    crc_at = at;
                } else if (type != tlv_type::noop) {
                    tlv t;
                    t.type = type;
                    t.value.reserve(len);
                    for (size_t i = 0; i < len; ++i) {
                        t.value.push_back(byte(b[at + i]));
                    }
                    h.tlvs.push_back(std::move(t));
                }
                at += len;
            }
            if (crc_at) {
                const uint8_t zero[4] = {0, 0, 0, 0};
                hash::crc32c c;
                c.update(span<const byte>(reinterpret_cast<const byte*>(b), *crc_at));
                c.update(span<const byte>(reinterpret_cast<const byte*>(zero), 4));
                c.update(span<const byte>(reinterpret_cast<const byte*>(b) + *crc_at + 4, total - *crc_at - 4));
                const uint32_t want = uint32_t(b[*crc_at]) << 24 | uint32_t(b[*crc_at + 1]) << 16 | uint32_t(b[*crc_at + 2]) << 8 | b[*crc_at + 3];
                if (c.value() != want) {
                    return unexpected(malformed("v2: the CRC32C does not match"));
                }
            }
            return pair<header, size_t>(std::move(h), total);
        }

        expected<pair<header, size_t>, io::error> parse(const uint8_t* b, size_t n) noexcept {
            if (n == 0) {
                return unexpected(io::error(make_error_code(io::errc::unexpected_eof), "read PROXY header", string()));
            }
            if (scan(b, n).kind == Scan::not_header) {
                return unexpected(malformed("no PROXY signature"));
            }
            return b[0] == 'P' ? parse_v1(b, n) : parse_v2(b, n);
        }

        optional<io::error> refused_options(const options& o, bool unix_socket) noexcept {
            if (!o.required && o.trusted.empty() && !unix_socket) {
                return io::error(std::make_error_code(std::errc::invalid_argument), "listen PROXY",
                                 string("required = false needs the trusted sources: every client could name its address"));
            }
            return nullopt;
        }
    }

    expected<net::listener, io::error> listen(string_view address, const options& o) {
        if (auto e = detail::refused_options(o)) {
            return unexpected(*e);
        }
        auto l = net::tcp::listen(address);
        if (!l) {
            return unexpected(l.error());
        }
        return listen(*l, o);
    }

    // rules-lint: ok the program's options, held for the call it awaits
    async::task<expected<net::listener, io::error>> async_listen(string address, options o) noexcept {
        if (auto e = detail::refused_options(o)) {
            co_return unexpected(*e);
        }
        auto l = co_await net::tcp::async_listen(address);
        if (!l) {
            co_return unexpected(l.error());
        }
        co_return listen(*l, o);
    }

    async::task<expected<net::connection, io::error>> async_connect(string address, header h) noexcept {
        auto bytes = h.to_bytes();
        auto c = co_await net::tcp::async_connect(address);
        if (!c) {
            co_return unexpected(c.error());
        }
        auto w = co_await c->async_write(bytes);
        if (!w) {
            (void)c->close();
            co_return unexpected(w.error());
        }
        co_return *c;
    }
}
