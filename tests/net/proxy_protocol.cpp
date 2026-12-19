//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::proxy_protocol: the headers of HAProxy's specification (v1's lines,
// the examples of its section 2.1 at their longest; v2's blocks byte by byte
// from section 2.2) read, written and read back, the broken ones refused;
// the listener over TCP and unix sockets (the real peer in place of the
// socket's, the bytes after the header untouched, a header split across
// segments, untrusted sources, a missing, late or broken header dropped,
// a slow client holding no other up), TLS over it, an HTTP server over it,
// and curl's --haproxy-protocol (v1) as a client of others (skipped without
// curl). No haproxy on this machine: v2 is held to the specification. The
// limits: a cut signature looked at a few dozen times, not each
// millisecond; required false without trusted sources refused; at most
// max_pending connections taken and not handed out; an inner listener that
// keeps failing looked at with a pause.
#include <tests/types.h>
#include <tests/net/capped_starts.h>
#include <tests/common/temp_dir.h>
#include <tests/source_root.h>
#include <sgcl/net/http.h>
#include <sgcl/net/net.h>
#include <sgcl/net/proxy_protocol.h>
#include <sgcl/net/tls.h>
// the library's own states the test reads (DESIGN 571 point 2: src/, never installed)
#include <src/net/connection_state.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace sgcl;
namespace pp = sgcl::net::proxy_protocol;
using namespace std::chrono_literals;

namespace {
    using bytes_t = std::vector<uint8_t>;

    bytes_t of(const std::string& s) {
        return bytes_t(s.begin(), s.end());
    }

    bytes_t of(const vector<byte>& v) {
        return bytes_t(reinterpret_cast<const uint8_t*>(v.data()), reinterpret_cast<const uint8_t*>(v.data()) + v.size());
    }

    span<const byte> view(const bytes_t& b) {
        return span<const byte>(reinterpret_cast<const byte*>(b.data()), b.size());
    }

    std::string text(const sgcl::string& s) {
        return std::string(s.as_string_view());
    }

    auto parse(const bytes_t& b) {
        return pp::header::parse(view(b));
    }

    bool malformed(const bytes_t& b) {
        auto r = parse(b);
        return !r && r.error().code() == make_error_code(net::errc::malformed_proxy_header);
    }

    bool short_of(const bytes_t& b) {
        auto r = parse(b);
        return !r && r.error().code() == make_error_code(io::errc::unexpected_eof);
    }

    const bytes_t Sig = {0x0D, 0x0A, 0x0D, 0x0A, 0x00, 0x0D, 0x0A, 0x51, 0x55, 0x49, 0x54, 0x0A};

    // A v2 block by hand: the signature, the version and command, the
    // family and transport, the length, then the rest
    bytes_t v2(uint8_t ver_cmd, uint8_t fam, const bytes_t& rest) {
        bytes_t b = Sig;
        b.push_back(ver_cmd);
        b.push_back(fam);
        b.push_back(uint8_t(rest.size() >> 8));
        b.push_back(uint8_t(rest.size()));
        b.insert(b.end(), rest.begin(), rest.end());
        return b;
    }

    // CRC-32C by its definition, bit by bit (the oracle of the header's
    // checksum, independent of hash::crc32c's tables)
    uint32_t crc32c_bits(const bytes_t& b) {
        uint32_t c = 0xFFFFFFFFu;
        for (uint8_t x : b) {
            c ^= x;
            for (int k = 0; k < 8; ++k) {
                c = (c >> 1) ^ (0x82F63B78u & (0u - (c & 1u)));
            }
        }
        return ~c;
    }

    std::string run(const std::string& cmd) {
        return test_helpers::output_of(cmd);
    }

    bool have(const char* tool) {
        return test_helpers::have_tool(tool);
    }

    std::string slurp(const std::string& path) {
        std::ifstream f(path, std::ios::binary);
        std::stringstream s;
        s << f.rdbuf();
        return s.str();
    }

    std::string testdata(const std::string& name) {
        return (source_root() / "tests/net/tls_testdata" / name).string();
    }

    // A raw TCP client of the listener: the bytes written as given, in the
    // pieces given, with a pause between them
    net::connection raw_client(const net::listener& l, const std::vector<std::string>& pieces, std::chrono::milliseconds pause = 0ms) {
        auto c = net::tcp::connect(l.local_endpoint()).value();
        for (size_t i = 0; i < pieces.size(); ++i) {
            if (i > 0 && pause > 0ms) {
                std::this_thread::sleep_for(pause);
            }
            EXPECT_TRUE(c.write(sgcl::string(pieces[i])));
        }
        return c;
    }

    std::string read_n(const net::connection& c, size_t n) {
        std::string s(n, '\0');
        auto r = c.read_full(span<byte>(reinterpret_cast<byte*>(s.data()), n));
        if (!r) {
            return "error: " + text(r.error().message());
        }
        s.resize(*r);
        return s;
    }

    pp::options trust_loopback() {
        pp::options o;
        o.trusted = {net::ip_network("127.0.0.0/8"), net::ip_network("::1/128")};
        return o;
    }
}

// The examples of the specification's section 2.1: the longest TCP4 and
// TCP6 lines, UNKNOWN alone and at the longest a line may be (107 bytes)
TEST(NetProxyProtocol_Tests, V1TheSpecificationsLines) {
    auto r = parse(of("PROXY TCP4 255.255.255.255 255.255.255.255 65535 65535\r\n"));
    ASSERT_TRUE(r) << text(r.error().message());
    EXPECT_EQ(r->second, 56u);
    EXPECT_EQ(r->first.version, pp::version::v1);
    EXPECT_EQ(r->first.command, pp::command::proxy);
    EXPECT_EQ(r->first.source, net::endpoint("255.255.255.255:65535"));
    EXPECT_EQ(r->first.destination, net::endpoint("255.255.255.255:65535"));
    const std::string six = "PROXY TCP6 ffff:ffff:ffff:ffff:ffff:ffff:ffff:ffff ffff:ffff:ffff:ffff:ffff:ffff:ffff:ffff 65535 65535\r\n";
    EXPECT_EQ(six.size(), 104u);
    r = parse(of(six));
    ASSERT_TRUE(r);
    EXPECT_EQ(r->second, 104u);
    EXPECT_EQ(r->first.source.address(), net::ip_address("ffff:ffff:ffff:ffff:ffff:ffff:ffff:ffff"));
    r = parse(of("PROXY UNKNOWN\r\n"));
    ASSERT_TRUE(r);
    EXPECT_EQ(r->second, 15u);
    EXPECT_EQ(r->first.command, pp::command::local);
    EXPECT_FALSE(r->first.source.is_valid());
    const std::string unknown = "PROXY UNKNOWN ffff:ffff:ffff:ffff:ffff:ffff:ffff:ffff ffff:ffff:ffff:ffff:ffff:ffff:ffff:ffff 65535 65535\r\n";
    EXPECT_EQ(unknown.size(), 107u);
    r = parse(of(unknown));
    ASSERT_TRUE(r);
    EXPECT_EQ(r->second, 107u);
    EXPECT_EQ(r->first.command, pp::command::local);
    // the bytes after the line are not the header's
    r = parse(of("PROXY TCP4 192.168.0.1 192.168.0.11 56324 443\r\nGET / HTTP/1.1\r\n"));
    ASSERT_TRUE(r);
    EXPECT_EQ(r->second, 47u);
    EXPECT_EQ(r->first.source, net::endpoint("192.168.0.1:56324"));
    EXPECT_EQ(r->first.destination, net::endpoint("192.168.0.11:443"));
    // TCP6 with the short forms and an IPv4-mapped address (read unmapped)
    r = parse(of("PROXY TCP6 2001:db8::1 ::ffff:10.0.0.1 1 2\r\n"));
    ASSERT_TRUE(r);
    EXPECT_EQ(r->first.source, net::endpoint("[2001:db8::1]:1"));
    EXPECT_EQ(r->first.destination, net::endpoint("10.0.0.1:2"));
    // ports at their edges, leading zeros taken
    r = parse(of("PROXY TCP4 1.2.3.4 5.6.7.8 0 00080\r\n"));
    ASSERT_TRUE(r);
    EXPECT_EQ(r->first.source.port(), 0);
    EXPECT_EQ(r->first.destination.port(), 80);
}

TEST(NetProxyProtocol_Tests, V1BrokenLinesRefused) {
    EXPECT_TRUE(malformed(of(std::string("PROXY UNKNOWN ") + std::string(92, 'x') + "\r\n")));   // 108 bytes
    EXPECT_TRUE(malformed(of("PROXY UNKNOWN" + std::string(100, ' '))));                       // no end in 107
    EXPECT_TRUE(malformed(of("PROXY TCP4 1.2.3.4 5.6.7.8 1 2\n")));                            // a bare LF
    EXPECT_TRUE(malformed(of("PROXY TCP4 1.2.3.4  5.6.7.8 1 2\r\n")));                         // two spaces
    EXPECT_TRUE(malformed(of("PROXY TCP4 1.2.3.4 5.6.7.8 1 2 3\r\n")));                        // a fifth field
    EXPECT_TRUE(malformed(of("PROXY TCP4 1.2.3.4 5.6.7.8 1\r\n")));                            // a third
    EXPECT_TRUE(malformed(of("PROXY TCP4 ::1 5.6.7.8 1 2\r\n")));                              // the other family
    EXPECT_TRUE(malformed(of("PROXY TCP6 1.2.3.4 ::1 1 2\r\n")));
    EXPECT_TRUE(malformed(of("PROXY TCP6 fe80::1%en0 ::1 1 2\r\n")));                          // a zone
    EXPECT_TRUE(malformed(of("PROXY TCP4 1.2.3.4 5.6.7.8 65536 2\r\n")));                      // past 65535
    EXPECT_TRUE(malformed(of("PROXY TCP4 1.2.3.4 5.6.7.8 -1 2\r\n")));
    EXPECT_TRUE(malformed(of("PROXY TCP4 1.2.3.4 5.6.7.8 123456 2\r\n")));
    EXPECT_TRUE(malformed(of("PROXY TCP4 01.2.3.4 5.6.7.8 1 2\r\n")));                         // a leading zero in an address
    EXPECT_TRUE(malformed(of("PROXY UDP4 1.2.3.4 5.6.7.8 1 2\r\n")));
    EXPECT_TRUE(malformed(of("PROXY tcp4 1.2.3.4 5.6.7.8 1 2\r\n")));
    EXPECT_TRUE(malformed(of("PROXY \r\n")));
    EXPECT_TRUE(malformed(of("PROXYTCP4 1.2.3.4 5.6.7.8 1 2\r\n")));
    EXPECT_TRUE(malformed(of("GET / HTTP/1.1\r\n")));
    // not whole yet: more may finish it
    EXPECT_TRUE(short_of(of("")));
    EXPECT_TRUE(short_of(of("PRO")));
    EXPECT_TRUE(short_of(of("PROXY TCP4 1.2.3.4")));
    EXPECT_TRUE(short_of(of("PROXY TCP4 1.2.3.4 5.6.7.8 1 2\r")));
}

// Section 2.2's layout byte by byte: IPv4, IPv6, unix (its addresses read
// and left out), UNSPEC, LOCAL, the TLVs
TEST(NetProxyProtocol_Tests, V2Blocks) {
    // TCP over IPv4: 192.0.2.1:56324 -> 198.51.100.7:443
    auto r = parse(v2(0x21, 0x11, {192, 0, 2, 1, 198, 51, 100, 7, 0xDC, 0x04, 0x01, 0xBB}));
    ASSERT_TRUE(r) << text(r.error().message());
    EXPECT_EQ(r->second, 28u);
    EXPECT_EQ(r->first.version, pp::version::v2);
    EXPECT_EQ(r->first.command, pp::command::proxy);
    EXPECT_EQ(r->first.source, net::endpoint("192.0.2.1:56324"));
    EXPECT_EQ(r->first.destination, net::endpoint("198.51.100.7:443"));
    EXPECT_TRUE(r->first.tlvs.empty());
    // TCP over IPv6
    bytes_t six(36, 0);
    six[0] = 0x20; six[1] = 0x01; six[2] = 0x0d; six[3] = 0xb8; six[15] = 1;
    six[16] = 0x20; six[17] = 0x01; six[18] = 0x0d; six[19] = 0xb8; six[31] = 2;
    six[32] = 0x30; six[33] = 0x39; six[34] = 0x00; six[35] = 0x50;
    r = parse(v2(0x21, 0x21, six));
    ASSERT_TRUE(r);
    EXPECT_EQ(r->first.source, net::endpoint("[2001:db8::1]:12345"));
    EXPECT_EQ(r->first.destination, net::endpoint("[2001:db8::2]:80"));
    // UDP over IPv4 reads the same
    r = parse(v2(0x21, 0x12, {10, 0, 0, 1, 10, 0, 0, 2, 0, 53, 0, 53}));
    ASSERT_TRUE(r);
    EXPECT_EQ(r->first.source, net::endpoint("10.0.0.1:53"));
    // unix: 216 bytes of paths, no endpoints
    bytes_t unix_block(216, 0);
    unix_block[0] = '/';
    r = parse(v2(0x21, 0x31, unix_block));
    ASSERT_TRUE(r);
    EXPECT_EQ(r->second, 16u + 216u);
    EXPECT_EQ(r->first.command, pp::command::proxy);
    EXPECT_FALSE(r->first.source.is_valid());
    // UNSPEC: no addresses, TLVs from the start
    r = parse(v2(0x21, 0x00, {0x02, 0x00, 0x03, 'a', '.', 'b'}));
    ASSERT_TRUE(r);
    EXPECT_FALSE(r->first.source.is_valid());
    ASSERT_TRUE(r->first.authority());
    EXPECT_EQ(text(*r->first.authority()), "a.b");
    // LOCAL: the addresses ignored even when present, an empty block taken
    r = parse(v2(0x20, 0x11, {192, 0, 2, 1, 198, 51, 100, 7, 0xDC, 0x04, 0x01, 0xBB}));
    ASSERT_TRUE(r);
    EXPECT_EQ(r->first.command, pp::command::local);
    EXPECT_FALSE(r->first.source.is_valid());
    r = parse(v2(0x20, 0x00, {}));
    ASSERT_TRUE(r);
    EXPECT_EQ(r->second, 16u);
    r = parse(v2(0x20, 0x11, {}));   // LOCAL with a family and no block: taken, nothing read
    ASSERT_TRUE(r);
    // TLVs: ALPN, AUTHORITY, a NOOP (not kept), UNIQUE_ID, an SSL one kept raw, one of no name
    bytes_t rest = {10, 0, 0, 1, 10, 0, 0, 2, 0, 1, 0, 2};
    bytes_t tl = {0x01, 0x00, 0x02, 'h', '2',
                  0x02, 0x00, 0x0B, 'e', 'x', 'a', 'm', 'p', 'l', 'e', '.', 'c', 'o', 'm',
                  0x04, 0x00, 0x03, 0, 0, 0,
                  0x05, 0x00, 0x04, 1, 2, 3, 4,
                  0x20, 0x00, 0x05, 0x01, 0, 0, 0, 0,
                  0xE0, 0x00, 0x00};
    rest.insert(rest.end(), tl.begin(), tl.end());
    r = parse(v2(0x21, 0x11, rest));
    ASSERT_TRUE(r) << text(r.error().message());
    ASSERT_EQ(r->first.tlvs.size(), 5u);
    EXPECT_EQ(text(*r->first.alpn()), "h2");
    EXPECT_EQ(text(*r->first.authority()), "example.com");
    EXPECT_EQ(of(*r->first.find(pp::tlv_type::unique_id)), (bytes_t{1, 2, 3, 4}));
    EXPECT_EQ(of(*r->first.find(pp::tlv_type::ssl)), (bytes_t{1, 0, 0, 0, 0}));
    EXPECT_TRUE(r->first.find(0xE0));
    EXPECT_TRUE(r->first.find(0xE0)->empty());
    EXPECT_FALSE(r->first.find(pp::tlv_type::noop));
    EXPECT_FALSE(r->first.find(pp::tlv_type::netns));
    // the bytes after the block are not the header's
    auto more = v2(0x21, 0x11, {192, 0, 2, 1, 198, 51, 100, 7, 0, 1, 0, 2});
    more.push_back('X');
    r = parse(more);
    ASSERT_TRUE(r);
    EXPECT_EQ(r->second, 28u);
}

TEST(NetProxyProtocol_Tests, V2CRC32C) {
    bytes_t rest = {192, 0, 2, 1, 198, 51, 100, 7, 0, 1, 0, 2, 0x03, 0x00, 0x04, 0, 0, 0, 0};
    auto b = v2(0x21, 0x11, rest);
    uint32_t c = crc32c_bits(b);   // over the whole header, the checksum's own bytes zero
    for (int i = 0; i < 4; ++i) {
        b[b.size() - 4 + size_t(i)] = uint8_t(c >> (24 - 8 * i));
    }
    auto r = parse(b);
    ASSERT_TRUE(r) << text(r.error().message());
    EXPECT_TRUE(r->first.tlvs.empty());   // the checksum is not kept
    b.back() ^= 1;
    EXPECT_TRUE(malformed(b));
    b.back() ^= 1;
    b[16] ^= 0x80;   // an address bit
    EXPECT_TRUE(malformed(b));
    // a CRC32C of 3 bytes, or two of them
    EXPECT_TRUE(malformed(v2(0x21, 0x00, {0x03, 0x00, 0x03, 0, 0, 0})));
    EXPECT_TRUE(malformed(v2(0x21, 0x00, {0x03, 0x00, 0x04, 0, 0, 0, 0, 0x03, 0x00, 0x04, 0, 0, 0, 0})));
    // to_bytes(true) writes one the oracle agrees with
    pp::header h;
    h.source = net::endpoint("192.0.2.1:1");
    h.destination = net::endpoint("198.51.100.7:2");
    h.tlvs.push_back(pp::tlv{pp::tlv_type::alpn, vector<byte>({byte('h'), byte('2')})});
    auto w = of(h.to_bytes(true));
    bytes_t zeroed = w;
    for (int i = 1; i <= 4; ++i) {
        zeroed[zeroed.size() - size_t(i)] = 0;
    }
    uint32_t want = crc32c_bits(zeroed);
    EXPECT_EQ(uint32_t(w[w.size() - 4]) << 24 | uint32_t(w[w.size() - 3]) << 16 | uint32_t(w[w.size() - 2]) << 8 | w[w.size() - 1], want);
    r = parse(w);
    ASSERT_TRUE(r);
    EXPECT_EQ(r->second, w.size());
    EXPECT_EQ(text(*r->first.alpn()), "h2");
}

TEST(NetProxyProtocol_Tests, V2BrokenBlocksRefused) {
    const bytes_t a4 = {192, 0, 2, 1, 198, 51, 100, 7, 0, 1, 0, 2};
    EXPECT_TRUE(malformed(v2(0x11, 0x11, a4)));     // version 1 in a binary block
    EXPECT_TRUE(malformed(v2(0x31, 0x11, a4)));     // version 3
    EXPECT_TRUE(malformed(v2(0x22, 0x11, a4)));     // command 2
    EXPECT_TRUE(malformed(v2(0x21, 0x41, a4)));     // family 4
    EXPECT_TRUE(malformed(v2(0x21, 0x13, a4)));     // transport 3
    EXPECT_TRUE(malformed(v2(0x21, 0x11, bytes_t(a4.begin(), a4.end() - 1))));   // the block short of IPv4's
    EXPECT_TRUE(malformed(v2(0x21, 0x21, a4)));     // short of IPv6's
    EXPECT_TRUE(malformed(v2(0x21, 0x31, bytes_t(215, 0))));
    bytes_t over = a4;
    over.insert(over.end(), {0x01, 0x00, 0x05, 'a'});   // a TLV past the block
    EXPECT_TRUE(malformed(v2(0x21, 0x11, over)));
    bytes_t cut = a4;
    cut.insert(cut.end(), {0x01, 0x00});   // a TLV's head cut
    EXPECT_TRUE(malformed(v2(0x21, 0x11, cut)));
    bytes_t sig = Sig;
    sig[11] = 0x0B;
    sig.insert(sig.end(), {0x21, 0x11, 0, 0});
    EXPECT_TRUE(malformed(sig));
    // not whole yet
    auto whole = v2(0x21, 0x11, a4);
    for (size_t n : {size_t(1), size_t(11), size_t(12), size_t(15), size_t(16), whole.size() - 1}) {
        EXPECT_TRUE(short_of(bytes_t(whole.begin(), whole.begin() + long(n)))) << n;
    }
}

// What to_bytes writes, read back: both versions, both families, a mixed
// pair (an IPv4 address beside an IPv6 one goes as IPv4-mapped), local,
// addresses missing
TEST(NetProxyProtocol_Tests, WrittenAndReadBack) {
    for (auto ver : {pp::version::v1, pp::version::v2}) {
        SCOPED_TRACE(int(ver));
        pp::header h;
        h.version = ver;
        h.source = net::endpoint("203.0.113.7:51000");
        h.destination = net::endpoint("192.0.2.1:443");
        auto w = of(h.to_bytes());
        if (ver == pp::version::v1) {
            EXPECT_EQ(std::string(w.begin(), w.end()), "PROXY TCP4 203.0.113.7 192.0.2.1 51000 443\r\n");
        } else {
            EXPECT_EQ(w, v2(0x21, 0x11, {203, 0, 113, 7, 192, 0, 2, 1, 0xC7, 0x38, 0x01, 0xBB}));
        }
        auto r = parse(w);
        ASSERT_TRUE(r);
        EXPECT_EQ(r->second, w.size());
        EXPECT_EQ(r->first.source, h.source);
        EXPECT_EQ(r->first.destination, h.destination);
        h.source = net::endpoint("[2001:db8::1%en0]:1");
        h.destination = net::endpoint("10.0.0.1:2");
        w = of(h.to_bytes());
        if (ver == pp::version::v1) {
            EXPECT_EQ(std::string(w.begin(), w.end()), "PROXY TCP6 2001:db8::1 ::ffff:10.0.0.1 1 2\r\n");
        }
        r = parse(w);
        ASSERT_TRUE(r);
        EXPECT_EQ(r->first.source, net::endpoint("[2001:db8::1]:1"));   // no zone on the wire
        EXPECT_EQ(r->first.destination, net::endpoint("10.0.0.1:2"));
        h.command = pp::command::local;
        w = of(h.to_bytes());
        if (ver == pp::version::v1) {
            EXPECT_EQ(std::string(w.begin(), w.end()), "PROXY UNKNOWN\r\n");
        } else {
            EXPECT_EQ(w, v2(0x20, 0x00, {}));
        }
        r = parse(w);
        ASSERT_TRUE(r);
        EXPECT_EQ(r->first.command, pp::command::local);
        pp::header empty;   // proxy, no addresses: unknown / UNSPEC
        empty.version = ver;
        r = parse(of(empty.to_bytes()));
        ASSERT_TRUE(r);
        EXPECT_FALSE(r->first.source.is_valid());
    }
    // a TLV at the limit, and past it
    pp::header h;
    h.tlvs.push_back(pp::tlv{0xE1, vector<byte>(65535 - 3, byte(7))});
    auto w = of(h.to_bytes());
    EXPECT_EQ(w.size(), 16u + 65535u);
    auto r = parse(w);
    ASSERT_TRUE(r);
    EXPECT_EQ(r->first.tlvs[0].value.size(), 65532u);
    h.tlvs[0].value.push_back(byte(7));
    EXPECT_THROW((void)h.to_bytes(), sgcl::invalid_argument);
    h.tlvs[0].value = vector<byte>(65536, byte(0));
    EXPECT_THROW((void)h.to_bytes(), sgcl::invalid_argument);
}

// A TLV made of bytes or of a text's bytes; a default one is type 0, empty
TEST(NetProxyProtocol_Tests, TlvConstructors) {
    pp::tlv a;
    EXPECT_EQ(a.type, 0);
    EXPECT_TRUE(a.value.empty());
    pp::tlv b(pp::tlv_type::alpn, "h2");
    EXPECT_EQ(of(b.value), (bytes_t{'h', '2'}));
    pp::tlv c(0xE0, sgcl::string());
    EXPECT_TRUE(c.value.empty());
    vector<byte> bytes = {byte(0), byte(0xFF)};
    pp::tlv d(0xE1, bytes);
    EXPECT_EQ(of(d.value), (bytes_t{0, 0xFF}));
    EXPECT_EQ(bytes.size(), 2u);   // copied, not taken
    pp::header h;
    h.tlvs = {{pp::tlv_type::authority, "example.com"}, {pp::tlv_type::unique_id, bytes}};
    EXPECT_EQ(text(*h.authority()), "example.com");
    EXPECT_EQ(of(*h.find(pp::tlv_type::unique_id)), (bytes_t{0, 0xFF}));
    pp::header moved = std::move(h);
    EXPECT_EQ(moved.tlvs.size(), 2u);
}

// The listener: the header's source and destination in place of the
// socket's, the bytes after the header the connection's first, both
// versions, a blocking and an awaited accept
TEST(NetProxyProtocol_Tests, TheListenerGivesTheRealPeer) {
    auto l = pp::listen("127.0.0.1:0", trust_loopback()).value();
    {
        auto c = raw_client(l, {"PROXY TCP4 203.0.113.7 192.0.2.1 51000 443\r\nhello"});
        auto s = l.accept().value();
        EXPECT_EQ(s.remote_endpoint(), net::endpoint("203.0.113.7:51000"));
        EXPECT_EQ(s.local_endpoint(), net::endpoint("192.0.2.1:443"));
        EXPECT_EQ(read_n(s, 5), "hello");
        auto h = pp::header_of(s);
        ASSERT_TRUE(h);
        EXPECT_EQ(h->version, pp::version::v1);
        EXPECT_TRUE(c.write(sgcl::string("more")));
        EXPECT_EQ(read_n(s, 4), "more");
        EXPECT_TRUE(s.write(sgcl::string("back")));
        EXPECT_EQ(read_n(c, 4), "back");
    }
    {
        pp::header h;
        h.source = net::endpoint("[2001:db8::7]:4000");
        h.destination = net::endpoint("[2001:db8::1]:443");
        h.tlvs.push_back(pp::tlv{pp::tlv_type::authority, "x.y"});
        auto c = net::tcp::connect(l.local_endpoint()).value();
        auto w = h.to_bytes(true);
        w.push_back(byte('!'));
        ASSERT_TRUE(c.write(w));
        auto s = async::spawn(l.async_accept()).wait().value();
        EXPECT_EQ(s.remote_endpoint(), h.source);
        EXPECT_EQ(s.local_endpoint(), h.destination);
        EXPECT_EQ(read_n(s, 1), "!");
        auto got = pp::header_of(s);
        ASSERT_TRUE(got);
        EXPECT_EQ(text(*got->authority()), "x.y");
    }
    (void)l.close();
}

// A header split across segments (inside its signature, inside v1's line,
// inside v2's TLVs): read whole, nothing past it taken
TEST(NetProxyProtocol_Tests, AHeaderInPieces) {
    auto l = pp::listen("127.0.0.1:0", trust_loopback()).value();
    const std::vector<std::vector<std::string>> cases = {
        {"P", "ROXY TCP4 1.1.1.1 2.2.2.2 1 2\r\nxy"},
        {"PROXY ", "TCP4 1.1.1.1 2.2.2.2 1 2", "\r", "\nxy"},
        {"PROXY TCP4 1.1.1.1 2.2.2.2 1 2\r\n", "xy"},
    };
    for (auto& pieces : cases) {
        auto c = raw_client(l, pieces, 30ms);
        auto s = l.accept().value();
        EXPECT_EQ(s.remote_endpoint(), net::endpoint("1.1.1.1:1"));
        EXPECT_EQ(read_n(s, 2), "xy");
    }
    pp::header h;
    h.source = net::endpoint("1.1.1.1:1");
    h.destination = net::endpoint("2.2.2.2:2");
    h.tlvs.push_back(pp::tlv{0xE2, vector<byte>(3000, byte('t'))});
    auto w = of(h.to_bytes());
    std::string all(w.begin(), w.end());
    for (size_t cut : {size_t(5), size_t(12), size_t(14), size_t(16), size_t(40), all.size() - 1}) {
        auto c = raw_client(l, {all.substr(0, cut), all.substr(cut) + "z"}, 30ms);
        auto s = l.accept().value();
        EXPECT_EQ(s.remote_endpoint(), net::endpoint("1.1.1.1:1")) << cut;
        EXPECT_EQ(read_n(s, 1), "z") << cut;
        EXPECT_EQ(pp::header_of(s)->tlvs[0].value.size(), 3000u);
    }
    (void)l.close();
}

// A server that speaks first (SMTP's greeting): the shortest line, 15
// bytes, read without waiting for a sixteenth
TEST(NetProxyProtocol_Tests, TheShortestLineThenTheServerSpeaks) {
    auto l = pp::listen("127.0.0.1:0", trust_loopback()).value();
    auto c = raw_client(l, {"PROXY UNKNOWN\r\n"});
    auto s = l.accept().value();
    EXPECT_EQ(s.remote_endpoint(), c.local_endpoint());   // UNKNOWN: the socket's own
    EXPECT_TRUE(pp::header_of(s));
    EXPECT_TRUE(s.write(sgcl::string("220 hi\r\n")));
    EXPECT_EQ(read_n(c, 8), "220 hi\r\n");
    // v2 LOCAL alone, 16 bytes
    auto c2 = net::tcp::connect(l.local_endpoint()).value();
    auto local = v2(0x20, 0x00, {});
    ASSERT_TRUE(c2.write(view(local)));
    auto s2 = l.accept().value();
    EXPECT_EQ(s2.remote_endpoint(), c2.local_endpoint());
    EXPECT_EQ(pp::header_of(s2)->command, pp::command::local);
    (void)l.close();
}

// From a source not trusted the connection comes as it is, the header its
// data; a unix socket's (no IP) is read whatever the list
TEST(NetProxyProtocol_Tests, TrustedSourcesOnly) {
    pp::options o;
    o.trusted = {net::ip_network("10.0.0.0/8")};
    auto l = pp::listen("127.0.0.1:0", o).value();
    auto c = raw_client(l, {"PROXY TCP4 1.1.1.1 2.2.2.2 1 2\r\n"});
    auto s = l.accept().value();
    EXPECT_EQ(s.remote_endpoint(), c.local_endpoint());
    EXPECT_FALSE(pp::header_of(s));
    EXPECT_EQ(read_n(s, 6), "PROXY ");
    (void)l.close();
    auto dir = io::make_temp_dir(sgcl_test::temp_root_str(), "pp-").value();
    auto path = dir + "/s";
    auto inner = net::unix_domain::listen(path).value();
    auto ul = pp::listen(inner, o).value();
    auto uc = net::unix_domain::connect(path).value();
    ASSERT_TRUE(uc.write(sgcl::string("PROXY TCP4 1.1.1.1 2.2.2.2 1 2\r\nu")));
    auto us = ul.accept().value();
    EXPECT_EQ(us.remote_endpoint(), net::endpoint("1.1.1.1:1"));
    EXPECT_EQ(us.path(), path);
    EXPECT_EQ(read_n(us, 1), "u");
    (void)ul.close();
    EXPECT_TRUE(inner.is_closed());   // closing the outer closes the one inside
    io::remove_all(dir);
}

// Dropped and never handed out: a header missing when required, a broken
// one, one late (header_timeout), the end before a byte; the next good one
// comes; a slow client holds no other up (on a listener of its own whose
// header timeout is two minutes: a listener that read the headers in turn
// would hand the good one out only after them, past the 30 s net, which a
// bound of 250 ms against a timeout of 300 ms could not tell from a slow
// machine)
TEST(NetProxyProtocol_Tests, BadConnectionsDropped) {
    auto o = trust_loopback();
    o.header_timeout = 300ms;
    auto l = pp::listen("127.0.0.1:0", o).value();
    auto missing = raw_client(l, {"GET / HTTP/1.1\r\n\r\n"});
    auto broken = raw_client(l, {"PROXY TCP4 1.1.1.1 2.2.2.2 99999 2\r\n"});
    auto late = raw_client(l, {"PROXY TCP4 1.1"});
    auto silent = raw_client(l, {});
    auto ended = net::tcp::connect(l.local_endpoint()).value();
    (void)ended.close();
    auto bad_sig = raw_client(l, {"\r\n\r\n\x00\r\nQUIX\n12345"});
    auto good = raw_client(l, {"PROXY TCP4 9.9.9.9 2.2.2.2 9 2\r\n"});
    auto s = l.accept().value();
    EXPECT_EQ(s.remote_endpoint(), net::endpoint("9.9.9.9:9"));
    for (auto* c : {&missing, &broken, &late, &silent, &bad_sig}) {
        byte b[1];
        c->set_read_deadline(clock::now() + 30s);   // a net, not a measure
        auto r = c->read(b);
        EXPECT_TRUE(!r || *r == 0);   // closed by the listener
    }
    (void)l.close();
    auto patient = trust_loopback();
    patient.header_timeout = 120s;
    auto l2 = pp::listen("127.0.0.1:0", patient).value();
    auto late2 = raw_client(l2, {"PROXY TCP4 1.1"});
    auto silent2 = raw_client(l2, {});
    auto t0 = clock::now();
    auto good2 = raw_client(l2, {"PROXY TCP4 9.9.9.9 2.2.2.2 9 2\r\n"});
    auto s2 = l2.accept().value();
    EXPECT_EQ(s2.remote_endpoint(), net::endpoint("9.9.9.9:9"));
    EXPECT_LT(clock::now() - t0, duration(30s));   // not behind the late ones
    (void)late2.close();
    (void)silent2.close();
    (void)good2.close();
    (void)s2.close();
    (void)l2.close();
}

// required false: a connection without a header taken as it is, its bytes
// whole, even when they start as a header would ("P", the signature's CR)
TEST(NetProxyProtocol_Tests, NotRequired) {
    auto o = trust_loopback();
    o.required = false;
    auto l = pp::listen("127.0.0.1:0", o).value();
    for (std::string data : {"POST / HTTP/1.1\r\n", "\r\n\r\nnot one", "x", "PROXZ"}) {
        auto c = raw_client(l, {data});
        auto s = l.accept().value();
        EXPECT_FALSE(pp::header_of(s));
        EXPECT_EQ(s.remote_endpoint(), c.local_endpoint());
        EXPECT_EQ(read_n(s, data.size()), data);
    }
    auto c = raw_client(l, {"PROXY TCP4 1.1.1.1 2.2.2.2 1 2\r\n"});
    EXPECT_EQ(l.accept().value().remote_endpoint(), net::endpoint("1.1.1.1:1"));
    auto ended = net::tcp::connect(l.local_endpoint()).value();
    (void)ended.close();
    auto s = l.accept().value();   // the end before a byte: handed out, its reader finds the end
    byte b[1];
    EXPECT_EQ(s.read(b).value(), 0u);
    (void)l.close();
}

// The client's side: connect writes the header first
TEST(NetProxyProtocol_Tests, ConnectWritesTheHeader) {
    auto l = pp::listen("127.0.0.1:0", trust_loopback()).value();
    pp::header h;
    h.source = net::endpoint("203.0.113.7:51000");
    h.destination = net::endpoint("192.0.2.1:443");
    auto c = pp::connect(l.local_endpoint().to_string(), h).value();
    auto s = l.accept().value();
    EXPECT_EQ(s.remote_endpoint(), h.source);
    h.version = pp::version::v1;
    auto c2 = async::spawn(pp::async_connect(l.local_endpoint().to_string(), h)).wait().value();
    auto s2 = l.accept().value();
    EXPECT_EQ(pp::header_of(s2)->version, pp::version::v1);
    EXPECT_FALSE(pp::connect("127.0.0.1:1", h));   // refused
    (void)l.close();
}

// Closing the listener ends the accepts in progress, and the one inside
TEST(NetProxyProtocol_Tests, Close) {
    auto inner = net::tcp::listen("127.0.0.1:0").value();
    auto l = pp::listen(inner).value();
    EXPECT_EQ(l.local_endpoint(), inner.local_endpoint());
    std::thread t([&l] {
        std::this_thread::sleep_for(50ms);
        (void)l.close();
    });
    auto r = l.accept();
    t.join();
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), make_error_code(io::errc::closed));
    EXPECT_TRUE(l.is_closed());
    EXPECT_TRUE(inner.is_closed());
    EXPECT_FALSE(async::spawn(l.async_accept()).wait());
}

// TLS over the listener: the header before the handshake, the real peer
// and the header seen through the TLS connection
TEST(NetProxyProtocol_Tests, TlsOverIt) {
    net::tls::config sc;
    sc.identities = {net::tls::identity(sgcl::string(slurp(testdata("ecdsa.pem"))), sgcl::string(slurp(testdata("ecdsa.key"))).as_span())};
    auto l = net::tls::listen(pp::listen("127.0.0.1:0", trust_loopback()).value(), sc).value();
    net::tls::config cc;
    cc.roots = crypto::x509::certificate_pool::from_pem(sgcl::string(slurp(testdata("ca.pem"))));
    cc.server_name = sgcl::string("localhost");
    pp::header h;
    h.source = net::endpoint("198.51.100.9:7000");
    h.destination = net::endpoint("192.0.2.1:443");
    h.tlvs = {{pp::tlv_type::alpn, "h2"}};
    auto raw = pp::connect(l.local_endpoint().to_string(), h).value();
    std::atomic<bool> ok = false;
    std::thread client([&raw, &cc, &ok] {
        auto t = net::tls::client(raw, cc);
        ok = t && t->write(sgcl::string("over tls")).has_value();
        if (t) {
            std::string got(4, '\0');
            (void)t->read_full(span<byte>(reinterpret_cast<byte*>(got.data()), 4));
            (void)t->close();
        }
    });
    auto s = l.accept().value();
    EXPECT_EQ(s.remote_endpoint(), h.source);
    EXPECT_EQ(s.local_endpoint(), h.destination);
    EXPECT_EQ(read_n(s, 8), "over tls");
    ASSERT_TRUE(pp::header_of(s));
    EXPECT_EQ(text(*pp::header_of(s)->alpn()), "h2");
    EXPECT_TRUE(s.write(sgcl::string("done")));
    client.join();
    EXPECT_TRUE(ok);
    (void)l.close();
}

// An HTTP server over the listener sees the client in request::remote_endpoint()
TEST(NetProxyProtocol_Tests, HttpServerOverIt) {
    net::http::server srv;
    srv.route("/", [](net::http::request r, net::http::response_writer w) {
        w.write(r.remote_endpoint().to_string());
    });
    auto l = pp::listen("127.0.0.1:0", trust_loopback()).value();
    const auto at = l.local_endpoint();
    auto done = async::spawn(srv.async_serve(l));
    auto c = raw_client(l, {"PROXY TCP4 203.0.113.50 192.0.2.1 4242 80\r\nGET / HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n"});
    auto all = c.read_all_text().value();
    EXPECT_NE(text(all).find("203.0.113.50:4242"), std::string::npos) << text(all);
    if (have("curl")) {
        // curl's own v1 header (--haproxy-protocol): the address it writes is its socket's
        auto out = run("curl -s --max-time 5 --haproxy-protocol http://" + text(at.to_string()) + "/");
        EXPECT_NE(out.find("127.0.0.1:"), std::string::npos) << out;
        out = run("curl -s --max-time 5 --haproxy-protocol --haproxy-clientip 198.51.100.77 http://" + text(at.to_string()) + "/");
        EXPECT_NE(out.find("198.51.100.77:"), std::string::npos) << out;
        // an IPv6 client over an IPv4 connection: curl 8.7 writes "PROXY TCP4 2001:db8::77
        // 127.0.0.1 ...", an address of the other family, which the specification refuses:
        // the connection closed, no answer
        out = run("curl -s --max-time 5 --haproxy-protocol --haproxy-clientip 2001:db8::77 http://" + text(at.to_string()) + "/");
        EXPECT_EQ(out, "") << out;
    } else {
        std::fprintf(stderr, "curl not on this machine: its --haproxy-protocol not tried\n");
    }
    srv.close();
    (void)done.wait();
}

namespace {
    // A transport whose peek always shows "P" (the start of v1's signature)
    // and nothing more, counting the peeks: a client that sent one byte and
    // stays silent
    class OneByteTransport final : public net::detail::ConnImpl {
    public:
        using families = sgcl::families<io::family::closer>;

    public:
        std::atomic<int> peeks = 0;

        expected<size_t, io::error> raw_read(span<byte>) override {
            return size_t(0);
        }

        async::task<expected<size_t, io::error>> awaited_raw_read(span<byte>) noexcept override {
            co_return size_t(0);
        }

        expected<size_t, io::error> raw_write(span<const byte> d) override {
            return d.size();
        }

        async::task<expected<size_t, io::error>> awaited_raw_write(span<const byte> d) noexcept override {
            co_return d.size();
        }

        expected<optional<size_t>, io::error> try_raw_peek(span<byte> b, bool& supported) override {
            supported = true;
            ++peeks;
            b.data()[0] = byte('P');
            return optional<size_t>(size_t(1));
        }

        expected<void, io::error> close() noexcept override {
            _closed = true;
            return {};
        }

        bool is_closed() const noexcept override {
            return _closed;
        }

        expected<void, io::error> close_write() override {
            return {};
        }

        void set_deadline(int dir, time_point t) noexcept override {
            _deadline[dir] = t;
        }

        time_point deadline(int dir) const noexcept override {
            return _deadline[dir];
        }

        sgcl::string describe() const noexcept override {
            return sgcl::string("one byte");
        }

    private:
        time_point _deadline[2] = {};
        std::atomic<bool> _closed = false;
    };

    // An inner listener whose every accept fails at once with EINVAL (an
    // error with no pause of its own), counting the accepts
    class FailingListener final : public net::detail::ListenerImpl {
    public:
        using families = sgcl::families<io::family::closer>;

    public:
        std::atomic<int> accepts = 0;

        expected<net::connection, io::error> _block_accept() override {
            ++accepts;
            return unexpected(io::error(std::make_error_code(std::errc::invalid_argument), "accept", sgcl::string("failing")));
        }

        async::task<expected<net::connection, io::error>> _co_accept() noexcept override {
            ++accepts;
            co_return unexpected(io::error(std::make_error_code(std::errc::invalid_argument), "accept", sgcl::string("failing")));
        }

        expected<void, io::error> close() noexcept override {
            _closed = true;
            return {};
        }

        bool is_closed() const noexcept override {
            return _closed;
        }

    private:
        std::atomic<bool> _closed = false;
    };
}

// net-conn 5: a client that sends "P" and stays silent: the reader looks
// again with a pause that doubles to 50 ms, a few dozen peeks over a second
// (it peeked every millisecond: about a thousand)
TEST(NetProxyProtocol_Tests, ACutSignatureIsNotPolledEachMillisecond) {
    sgcl::tracked_ptr<OneByteTransport> t = make_tracked<OneByteTransport>();
    net::connection c = net::detail::ConnectionAccess::make(sgcl::tracked_ptr<net::detail::ConnImpl>(t));
    c.set_read_deadline(clock::now() + 1s);
    auto r = async::spawn(pp::detail::read_header(c)).wait();
    ASSERT_FALSE(r);
    EXPECT_TRUE(r.error().is_timeout());
    EXPECT_LT(t->peeks.load(), 100);
    EXPECT_GE(t->peeks.load(), 5);
}

// net-conn 6: required false with no trusted source is refused: every
// client could name its address while an ordinary one still works; over a
// unix socket, where trusted has no say, it is taken
TEST(NetProxyProtocol_Tests, NotRequiredNeedsTrustedSources) {
    pp::options o;
    o.required = false;
    auto l = pp::listen("127.0.0.1:0", o);
    ASSERT_FALSE(l);
    EXPECT_EQ(l.error().code(), std::errc::invalid_argument);
    auto inner = net::tcp::listen("127.0.0.1:0").value();
    auto over = pp::listen(inner, o);
    ASSERT_FALSE(over);
    EXPECT_EQ(over.error().code(), std::errc::invalid_argument);
    EXPECT_FALSE(inner.is_closed());   // left to the program
    auto later = async::spawn(pp::async_listen(sgcl::string("127.0.0.1:0"), o)).wait();
    ASSERT_FALSE(later);
    EXPECT_EQ(later.error().code(), std::errc::invalid_argument);
    o.trusted = {net::ip_network("127.0.0.0/8")};
    auto fine = pp::listen(inner, o);
    ASSERT_TRUE(fine);
    (void)fine->close();
    // over a unix socket trusted has no say (its file's permissions decide
    // who connects): taken without one (it was refused)
    o.trusted = {};
    auto dir = io::make_temp_dir(sgcl_test::temp_root_str(), "pp-").value();
    auto path = dir + "/s";
    auto unix_inner = net::unix_domain::listen(path).value();
    auto over_unix = pp::listen(unix_inner, o);
    ASSERT_TRUE(over_unix) << over_unix.error().message();
    auto uc = net::unix_domain::connect(path).value();
    ASSERT_TRUE(uc.write(sgcl::string("plain")));
    auto us = over_unix->accept().value();
    EXPECT_FALSE(pp::header_of(us));
    EXPECT_EQ(read_n(us, 5), "plain");
    (void)over_unix->close();
    io::remove_all(dir);
}

// net-conn 7: at most max_pending connections taken from the listener
// inside and not handed out: 20 silent clients, max_pending 4, a header
// timeout of 500 ms: after one timeout only the first 4 were taken (and
// closed); every one was, at once, before.
// A batch is closed not before its timeout: the first not before 500 ms
// from t0 (taken before the connects), the second not before 1 s. Every
// look that ended before 1 s from t0 sees at most 4 closed, however slow
// the machine (a count at a fixed 750 ms, which a late wake-up put past the
// second timeout, could see 8 or more); then the looks go on until one is
// closed, 30 s a net
TEST(NetProxyProtocol_Tests, AtMostMaxPendingTaken) {
    auto o = trust_loopback();
    o.header_timeout = 500ms;
    o.max_pending = 4;
    auto l = pp::listen("127.0.0.1:0", o).value();
    auto t0 = clock::now();
    vector<net::connection> silent;
    for (int i = 0; i < 20; ++i) {
        silent.push_back(net::tcp::connect(l.local_endpoint()).value());
    }
    std::vector<bool> ended(silent.size(), false);
    int closed = 0;
    const auto net_end = clock::now() + 30s;
    for (;;) {
        for (size_t i = 0; i < silent.size(); ++i) {
            if (ended[i]) {
                continue;
            }
            byte b[1];
            silent[i].set_read_deadline(clock::now() + 1ms);
            auto r = silent[i].read(b);
            if ((r && *r == 0) || (!r && !r.error().is_timeout())) {
                ended[i] = true;
                ++closed;
            }
        }
        const bool early = clock::now() - t0 < duration(1000ms);   // the look ended before the second batch's timeout
        if (early) {
            EXPECT_LE(closed, 4);
        }
        if ((!early && closed >= 1) || clock::now() >= net_end) {
            break;
        }
        std::this_thread::sleep_for(10ms);
    }
    EXPECT_GE(closed, 1);
    for (auto& c : silent) {
        (void)c.close();
    }
    (void)l.close();
}

// net-conn 11: an inner listener whose accept keeps failing at once is
// looked at again after a pause doubling from 5 ms to a second, not in a
// tight loop on a worker
TEST(NetProxyProtocol_Tests, AFailingInnerListenerIsNotSpunOn) {
    sgcl::tracked_ptr<FailingListener> f = make_tracked<FailingListener>();
    net::listener inner = net::detail::ListenerAccess::make(sgcl::tracked_ptr<net::detail::ListenerImpl>(f));
    auto l = pp::listen(inner).value();
    std::this_thread::sleep_for(1s);
    const int seen = f->accepts.load();
    (void)l.close();
    EXPECT_LT(seen, 50);
    EXPECT_GE(seen, 3);
    EXPECT_TRUE(f->is_closed());
}
