//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/error.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/ip_set.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string_view>

// The PROXY protocol of HAProxy, versions 1 and 2 (the text line and the
// binary block): what a load balancer in front of a server writes at the
// start of each connection it passes on, the client's address and the one
// it connected to, so that the server sees the client rather than the
// balancer. Both sides: a listener that reads the header of each
// connection before handing it out, and a connect that writes one.
namespace sgcl::inline v1::net::proxy_protocol {
    enum class version : uint8_t {
        v1 = 1,   // "PROXY TCP4 1.2.3.4 5.6.7.8 1234 80\r\n"
        v2 = 2,   // the binary block, with TLVs
    };

    // v2's LOCAL (the balancer's own connection, a health check: the
    // socket's addresses stand) or PROXY; v1's "UNKNOWN" reads as local
    enum class command : uint8_t {
        local,
        proxy,
    };

    // The types of v2's TLVs the specification names (any other byte is
    // valid on the wire and kept as it came)
    struct tlv_type {
        static constexpr uint8_t alpn = 0x01;        // the protocol the client agreed on
        static constexpr uint8_t authority = 0x02;   // the host name the client asked for (TLS SNI)
        static constexpr uint8_t crc32c = 0x03;      // the header's checksum: checked and not kept
        static constexpr uint8_t noop = 0x04;        // padding: not kept
        static constexpr uint8_t unique_id = 0x05;   // the connection's id at the balancer
        static constexpr uint8_t ssl = 0x20;         // the client's TLS: a flags byte, a verify word, sub-TLVs
        static constexpr uint8_t netns = 0x30;       // the network namespace the connection came in
    };

    struct tlv {
        uint8_t type = 0;
        vector<byte> value;

        tlv() noexcept = default;

        // A TLV of the bytes, or of a text's bytes ({tlv_type::alpn, "h2"}),
        // read where they lie and copied into the value
        SGCL_API tlv(uint8_t type, vector<byte> value) noexcept;

        // No literal constructor (a type and a value, no parse): a char array
        // reaches the view and is read to its NUL, as std reads it (DESIGN 988)
        SGCL_API tlv(uint8_t type, string_view text) noexcept;

        // A null pointer is no text (a string_view would take it, C++20)
        tlv(uint8_t type, std::nullptr_t) = delete;
    };

    struct header;

    namespace detail {
        using namespace sgcl::net::detail;

        inline constexpr uint8_t V2Signature[12] = {0x0D, 0x0A, 0x0D, 0x0A, 0x00, 0x0D, 0x0A, 0x51, 0x55, 0x49, 0x54, 0x0A};
        inline constexpr size_t V1Max = 107;            // the longest line, "\r\n" included
        inline constexpr size_t V1Min = 15;             // "PROXY UNKNOWN\r\n"
        inline constexpr size_t V2Fixed = 16;           // the signature, the version and command, the family, the length

        // What the bytes at the front of a connection are: a header of
        // `size` bytes, the start of one (`confirmed`: its signature is
        // whole, so the bytes are the header's), no header, a broken one
        struct Scan {
            enum kind_t : uint8_t { complete, need_more, not_header, malformed } kind = not_header;
            size_t size = 0;
            bool confirmed = false;
        };

        SGCL_API Scan scan(const uint8_t* b, size_t n) noexcept;

        inline io::error malformed(const char* what) noexcept {
            return net_error(errc::malformed_proxy_header, "read PROXY header", string(what));
        }

        // A port of v1: 1 to 5 digits, at most 65535
        SGCL_API bool v1_port(std::string_view s, uint16_t& out) noexcept;

        inline uint16_t be16(const uint8_t* p) noexcept {
            return uint16_t(uint16_t(p[0]) << 8 | p[1]);
        }

        SGCL_API void put16(vector<byte>& out, size_t v);

        SGCL_API void put_text(vector<byte>& out, std::string_view s);

        SGCL_API expected<pair<header, size_t>, io::error> parse(const uint8_t* b, size_t n) noexcept;
    }

    // A header: what the balancer says of the connection. A value; its
    // TLVs and their bytes are the header's own
    struct header {
        proxy_protocol::version version = proxy_protocol::version::v2;
        proxy_protocol::command command = proxy_protocol::command::proxy;
        endpoint source;        // the client, as the balancer saw it
        endpoint destination;   // the address the client connected to
        vector<tlv> tlvs;       // v2's, in their order (CRC32C and NOOP not kept)

        // The value of the first TLV of the type; nullopt when there is none
        SGCL_API optional<vector<byte>> find(uint8_t type) const noexcept;

        // PP2_TYPE_ALPN and PP2_TYPE_AUTHORITY as text
        optional<string> alpn() const noexcept {
            return _text(tlv_type::alpn);
        }

        optional<string> authority() const noexcept {
            return _text(tlv_type::authority);
        }

        // The header's bytes in its version: v1's line ("PROXY UNKNOWN"
        // for local, or for addresses that are not both valid), v2's block
        // with the TLVs and, when crc32c is true, a CRC32C TLV last.
        // invalid_argument for a v2 block past 65535 bytes of addresses and
        // TLVs, or a TLV past 65535 bytes
        SGCL_API vector<byte> to_bytes(bool crc32c = false) const;

        // A header at the front of the bytes and how many bytes it took.
        // io::errc::unexpected_eof when the bytes end before it does (more
        // may finish it); net::errc::malformed_proxy_header for bytes that
        // are not a header or a broken one: a v1 line past 107 bytes, a
        // protocol other than TCP4, TCP6 and UNKNOWN, an address of the
        // other family, a port past 65535, a v2 version other than 2, a
        // command, family or transport the specification does not name, an
        // address block shorter than its family's, a TLV past the block, a
        // CRC32C that does not match
        SGCL_API static expected<pair<header, size_t>, io::error> parse(span<const byte> bytes) noexcept;

    private:
        SGCL_API optional<string> _text(uint8_t type) const noexcept;

        // An IPv4 address in a TCP6 line or block: IPv4-mapped
        SGCL_API static ip_address _six(const ip_address& a) noexcept;

        SGCL_API static string _v1_address(const ip_address& a, bool v4) noexcept;
    };

    namespace detail {
        SGCL_API expected<pair<header, size_t>, io::error> parse_v1(const uint8_t* b, size_t n) noexcept;

        SGCL_API expected<pair<header, size_t>, io::error> parse_v2(const uint8_t* b, size_t n) noexcept;

        SGCL_API expected<pair<header, size_t>, io::error> parse(const uint8_t* b, size_t n) noexcept;

        // The pause before a peek looks again at a signature cut by the
        // segment: 1 ms, doubling to 50 ms while the bytes do not grow, from
        // 1 ms again when they do (the bytes are there, so readiness cannot
        // be awaited: a level-triggered wait returns at once)
        inline constexpr int ProxyPeekFirstPauseMs = 1;
        inline constexpr int ProxyPeekLastPauseMs = 50;

        // The header read from the front of a connection without taking a
        // byte past it: the bytes looked at where they lie (MSG_PEEK), the
        // header's bytes taken once they are known to be its. nullopt: no
        // header there (the connection's bytes untouched)
        SGCL_API async::task<expected<optional<header>, io::error>> read_header(net::connection c) noexcept;

        struct Settings;   // src/net/proxy_protocol_state.h (the library's alone)

        // The pause of the accept loop after an error of the listener
        // inside (other than its close): 5 ms, doubling to a second, as a
        // listener's own pause after EMFILE; zero after a success
        SGCL_INLINE_HOT std::chrono::milliseconds proxy_accept_pause(std::chrono::milliseconds last) noexcept {
            return last.count() == 0 ? std::chrono::milliseconds(5) : std::min(last * 2, std::chrono::milliseconds(1000));
        }

        // Whether a connection's header is read: from a source in the
        // trusted networks (all, when none are given), or from no IP
        // source at all (a unix socket, whose file's permissions decide)
        SGCL_API bool trusted(const Settings& s, const endpoint& peer) noexcept;

        // A listener whose accept gives connections whose header has been
        // read: an accept loop over the listener inside, each header read in
        // a task of its own within header_timeout, the ready connections
        // through a channel; one whose header is broken, late or missing
        // (when required) is closed and counted. At most max_pending
        // connections taken from the listener inside and not yet handed
        // out (their headers read, or waiting for accept): past it the loop
        // stops accepting, and the kernel's backlog holds the rest, as it
        // does for a slow server
        class ProxyListenerImpl;   // src/net/proxy_protocol_state.h (the library's alone)
    }

    // What the listener takes from whom
    struct options {
        ip_set trusted;                                      // the sources whose header is read; empty: every source (then any client that reaches the port names its address: only the balancers may reach it)
        bool required = true;                                // a trusted source without a header is closed; false: taken as it is (needs a trusted set, but over a unix socket)
        duration header_timeout = std::chrono::seconds(5);   // the whole header, from the accept
        size_t max_pending = 1024;                           // connections taken and not yet handed out (headers being read, up to header_timeout each, or waiting for accept); past it no accept until one leaves; zero: none
    };

    namespace detail {
        // The options a listener refuses: required false with no trusted
        // source (every client could name its own address, and an ordinary
        // client would still work, so nothing would show it; the
        // specification forbids guessing whether a header is there). Over a
        // unix socket `trusted` has no say (its file's permissions decide
        // who connects): taken there
        SGCL_API optional<io::error> refused_options(const options& o, bool unix_socket = false) noexcept;
    }

    // A listener whose accept() gives connections whose header has been
    // read, over a listener of the program's (TCP or unix): their
    // remote_endpoint() and local_endpoint() are the header's source and
    // destination (a LOCAL or UNKNOWN header, or a v2 one of no IP
    // family, leaves the socket's). A connection from a source not
    // trusted is handed out as it came, its bytes untouched; one whose
    // header is broken, late, or missing when required is closed and
    // never handed out. Each header is read in a task of its own, so a
    // slow client holds no other up. Closing the listener closes the
    // one inside. required false with no trusted source is refused,
    // std::errc::invalid_argument (the listener inside left open), but over
    // a unix socket, where trusted has no say. An empty inner listener
    // throws std::logic_error at the call
    SGCL_API expected<net::listener, io::error> listen(const net::listener& inner, const options& o = {});

    // The same over a TCP listener on the address
    // `listen(...)` on this thread, `co_await async_listen(...)` in a task
    SGCL_API expected<net::listener, io::error> listen(string_view address, const options& o = {});

    SGCL_API async::task<expected<net::listener, io::error>> async_listen(string address, options o = {}) noexcept;

    // The header a connection of such a listener came with; nullopt for a
    // connection without one (an untrusted source, a header not required,
    // any other connection). Over TLS, the header of the connection under it.
    // An empty connection throws its std::logic_error (DESIGN 782)
    SGCL_API optional<header> header_of(const net::connection& c);

    // A TCP connection whose first bytes are the header (the side of the
    // balancer): the header written before anything else
    // `connect(...)` on this thread, `co_await async_connect(...)` in a task
    SGCL_API expected<net::connection, io::error> connect(const string& address, const header& h);

    SGCL_API async::task<expected<net::connection, io::error>> async_connect(string address, header h) noexcept;
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::proxy_protocol::tlv) == 32);
    static_assert(alignof(sgcl::net::proxy_protocol::tlv) == 8);
    static_assert(sizeof(sgcl::net::proxy_protocol::header) == 96);
    static_assert(alignof(sgcl::net::proxy_protocol::header) == 8);
    static_assert(sizeof(sgcl::net::proxy_protocol::options) == 72);
    static_assert(alignof(sgcl::net::proxy_protocol::options) == 8);
}
#endif
// ABI layout end
