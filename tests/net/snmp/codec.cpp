//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::snmp's BER (src/net/snmp/detail/ber.h, message.h): every type both
// ways against encoding::asn1 (an SNMPv2c message built by it is the bytes
// the module writes, and reads back to the same bindings), long-form
// lengths, negative integers, Counter64's edges, the OID limit,
// exceptions, malformed input (a length past what came, a length of five
// bytes, the indefinite form, integers too long); the value type's
// boundaries; the reading's memory and work per binding.
#include <tests/types.h>
#include <tests/common/linearity.h>
#include <tests/common/memory_meter.h>
#include <sgcl/encoding/asn1.h>
#include <sgcl/net/snmp.h>
#include <src/net/snmp/detail/message.h>

#include <string>
#include <vector>

namespace {
    namespace snmp = sgcl::net::snmp;
    namespace sd = sgcl::net::snmp::detail;
    using encoding::asn1;
    using Bytes = std::vector<uint8_t>;

    Bytes bytes_of(span<const byte> s) {
        return Bytes(reinterpret_cast<const uint8_t*>(s.data()), reinterpret_cast<const uint8_t*>(s.data()) + s.size());
    }

    span<const byte> as_slice(const Bytes& b) {
        return span<const byte>(reinterpret_cast<const byte*>(b.data()), b.size());
    }

    asn1 app(uint32_t number, const asn1& inner) {
        return asn1::implicit_tag(number, inner, asn1::tag_class::application);
    }

    // One binding of each type, built by encoding::asn1 and by the module
    struct Case {
        snmp::oid name;
        snmp::value v;
        asn1 der;
    };

    sgcl::vector<Case> cases() {
        const Bytes text = {'e', 't', 'h', '0'};
        const Bytes opaque = {0x9f, 0x78, 0x04, 0x3f, 0x80, 0, 0};
        return {
            {snmp::oid("1.3.6.1.2.1.1.7.0"), snmp::value::integer(72), asn1::integer(72)},
            {snmp::oid("1.3.6.1.4.1.1.1"), snmp::value::integer(-1), asn1::integer(-1)},
            {snmp::oid("1.3.6.1.4.1.1.2"), snmp::value::integer(-2147483647 - 1), asn1::integer(int32_t(-2147483647 - 1))},
            {snmp::oid("1.3.6.1.4.1.1.3"), snmp::value::integer(128), asn1::integer(128)},
            {snmp::oid("1.3.6.1.2.1.2.2.1.2.1"), snmp::value::octets(as_slice(text)), asn1::octet_string(as_slice(text))},
            {snmp::oid("1.3.6.1.4.1.1.4"), snmp::value(), asn1::null()},
            {snmp::oid("1.3.6.1.2.1.1.2.0"), snmp::value::object_id(snmp::oid("1.3.6.1.4.1.8072.3.2.10")), asn1::object_identifier(snmp::oid("1.3.6.1.4.1.8072.3.2.10"))},
            {snmp::oid("1.3.6.1.4.1.1.5"), snmp::value::ip(net::ip_address::v4(192, 0, 2, 200)),
             asn1::raw(asn1::tag_class::application, 0, false, as_slice(Bytes{192, 0, 2, 200}))},
            {snmp::oid("1.3.6.1.4.1.1.6"), snmp::value::counter32(0x80000000u), app(1, asn1::integer(uint32_t(0x80000000u)))},
            {snmp::oid("1.3.6.1.4.1.1.7"), snmp::value::gauge32(0xFFFFFFFFu), app(2, asn1::integer(uint32_t(0xFFFFFFFFu)))},
            {snmp::oid("1.3.6.1.2.1.1.3.0"), snmp::value::timeticks(4711), app(3, asn1::integer(4711))},
            {snmp::oid("1.3.6.1.4.1.1.8"), snmp::value::opaque(as_slice(opaque)), asn1::raw(asn1::tag_class::application, 4, false, as_slice(opaque))},
            {snmp::oid("1.3.6.1.4.1.1.9"), snmp::value::counter64(0xFFFFFFFFFFFFFFFFull), app(6, asn1::integer(uint64_t(0xFFFFFFFFFFFFFFFFull)))},
            {snmp::oid("1.3.6.1.4.1.1.10"), snmp::value::counter64(0), app(6, asn1::integer(0))},
            {snmp::oid("1.3.6.1.4.1.1.11"), snmp::value::exception(snmp::type::no_such_object), asn1::raw(asn1::tag_class::context_specific, 0, false, {})},
            {snmp::oid("1.3.6.1.4.1.1.12"), snmp::value::exception(snmp::type::no_such_instance), asn1::raw(asn1::tag_class::context_specific, 1, false, {})},
            {snmp::oid("1.3.6.1.4.1.1.13"), snmp::value::exception(snmp::type::end_of_mib_view), asn1::raw(asn1::tag_class::context_specific, 2, false, {})},
        };
    }

    // A v2c Response of the cases by encoding::asn1 (DER: what the module writes too)
    Bytes asn1_message(const sgcl::vector<Case>& cs, int32_t request_id) {
        sgcl::vector<asn1> bindings;
        for (const Case& c : cs) {
            bindings.push_back(asn1::sequence({asn1::object_identifier(c.name), c.der}));
        }
        asn1 pdu = asn1::implicit_tag(2, asn1::sequence({asn1::integer(request_id), asn1::integer(0), asn1::integer(0), asn1::sequence(bindings)}));
        asn1 msg = asn1::sequence({asn1::integer(1), asn1::octet_string(as_slice(Bytes{'p', 'u', 'b', 'l', 'i', 'c'})), pdu});
        return bytes_of(msg.bytes());
    }

    sd::SnmpPdu module_pdu(const sgcl::vector<Case>& cs, int32_t request_id) {
        sd::SnmpPdu p;
        p.type = sd::ber::response;
        p.request_id = request_id;
        for (const Case& c : cs) {
            p.bindings.push_back(snmp::variable{c.name, c.v});
        }
        return p;
    }
}

// Every type written as encoding::asn1 writes it, and read back
TEST(SnmpCodec, TypesMatchAsn1) {
    const auto cs = cases();
    const Bytes expected = asn1_message(cs, 0x12345678);
    // the IMPLICIT tags above are constructed for a SEQUENCE; the module's PDU tag is A2: compare after fixing
    // asn1's (implicit_tag of a constructed inner keeps it constructed: A2 too)
    const Bytes ours = sd::v2c_encode("public", module_pdu(cs, 0x12345678));
    EXPECT_EQ(ours, expected);
    std::string community;
    sd::SnmpPdu back;
    ASSERT_TRUE(sd::v2c_decode(expected.data(), expected.size(), community, back));
    EXPECT_EQ(community, "public");
    EXPECT_EQ(back.type, sd::ber::response);
    EXPECT_EQ(back.request_id, 0x12345678);
    ASSERT_EQ(back.bindings.size(), cs.size());
    for (size_t i = 0; i < cs.size(); ++i) {
        EXPECT_EQ(back.bindings[i].name, cs[i].name) << i;
        EXPECT_TRUE(back.bindings[i].value == cs[i].v) << i << " " << std::string(back.bindings[i].value.to_string().as_string_view());
    }
    EXPECT_EQ(sd::message_version(ours.data(), ours.size()), 1);
}

// BER's long length forms (not DER's shortest) and a leading zero of an unsigned read as well
TEST(SnmpCodec, LongFormsRead) {
    // SEQUENCE { INTEGER 1, OCTET STRING "c", [2] { INTEGER 5, INTEGER 0, INTEGER 0, SEQUENCE {} } }, lengths in
    // 0x81/0x82 forms
    const Bytes m = {0x30, 0x82, 0x00, 0x16, 0x02, 0x01, 0x01, 0x04, 0x81, 0x01, 'c', 0xA2, 0x82, 0x00, 0x0B, 0x02, 0x01, 0x05,
                     0x02, 0x01, 0x00, 0x02, 0x01, 0x00, 0x30, 0x00};
    std::string community;
    sd::SnmpPdu p;
    ASSERT_TRUE(sd::v2c_decode(m.data(), m.size(), community, p));
    EXPECT_EQ(p.request_id, 5);
    EXPECT_TRUE(p.bindings.empty());
    // a Counter32 with a leading zero; Counter64 of nine bytes
    sd::BerReader r1((const uint8_t*)"\x41\x05\x00\xff\xff\xff\xff", 7);
    sd::BerItem it;
    ASSERT_TRUE(r1.next(it));
    snmp::value v;
    ASSERT_TRUE(sd::value_read(it, v));
    EXPECT_EQ(*v.as_unsigned(), 0xFFFFFFFFu);
    sd::BerReader r2((const uint8_t*)"\x41\x05\x01\x00\x00\x00\x00", 7);
    ASSERT_TRUE(r2.next(it));
    EXPECT_FALSE(sd::value_read(it, v));   // 2^32: past a Counter32
}

// What does not read: lengths past the bytes, of five bytes or indefinite, integers past their types, a
// name past an oid's 63 bytes, v1 and v3 messages to v2c's reader, a PDU of an unknown tag
TEST(SnmpCodec, MalformedRefused) {
    sd::BerItem it;
    const std::vector<Bytes> bad_tlvs = {
        {0x04, 0x84, 0xFF, 0xFF, 0xFF, 0xFF, 'a'},          // 4 GB declared, one byte there
        {0x04, 0x85, 0x00, 0x00, 0x00, 0x00, 0x01, 'a'},    // a length of five bytes
        {0x30, 0x80, 0x00, 0x00},                            // indefinite
        {0x04, 0x05, 'a', 'b'},                              // short
        {0x1F, 0x81, 0x00, 0x00},                            // a long-form tag
        {0x04},                                              // no length
    };
    for (const Bytes& b : bad_tlvs) {
        sd::BerReader r(b.data(), b.size());
        EXPECT_FALSE(r.next(it)) << b.size();
    }
    snmp::value v;
    const std::vector<Bytes> bad_values = {
        {0x02, 0x05, 0x01, 0x00, 0x00, 0x00, 0x00},         // INTEGER past 32 bits
        {0x02, 0x00},                                        // empty INTEGER
        {0x40, 0x03, 1, 2, 3},                               // IpAddress of three bytes
        {0x46, 0x0A, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0},         // Counter64 past 64 bits
        {0x05, 0x01, 0x00},                                  // NULL with content
        {0x80, 0x01, 0x00},                                  // noSuchObject with content
        {0x47, 0x01, 0x00},                                  // no SMIv2 type
    };
    for (const Bytes& b : bad_values) {
        sd::BerReader r(b.data(), b.size());
        ASSERT_TRUE(r.next(it));
        EXPECT_FALSE(sd::value_read(it, v)) << int(b[0]);
    }
    // a name of 64 bytes of BER: past an oid
    Bytes name = {0x06, 64, 0x2B};
    for (int i = 0; i < 63; ++i) {
        name.push_back(0x01);
    }
    Bytes vb = {0x30, uint8_t(name.size() + 2)};
    vb.insert(vb.end(), name.begin(), name.end());
    vb.push_back(0x05);
    vb.push_back(0x00);
    Bytes list = {0x30, 0x81, uint8_t(vb.size())};
    list.insert(list.end(), vb.begin(), vb.end());
    Bytes pdu = {0xA2, 0x81, uint8_t(9 + list.size()), 0x02, 0x01, 0x01, 0x02, 0x01, 0x00, 0x02, 0x01, 0x00};
    pdu.insert(pdu.end(), list.begin(), list.end());
    sd::BerReader pr(pdu.data(), pdu.size());
    ASSERT_TRUE(pr.next(it));
    sd::SnmpPdu p;
    EXPECT_FALSE(sd::pdu_read(it, p));
    // more bindings than allowed
    sd::SnmpPdu many;
    many.type = sd::ber::get;
    for (int i = 0; i < 5; ++i) {
        many.bindings.push_back(snmp::variable{snmp::oid("1.3.6.1.2.1.1.1.0"), snmp::value()});
    }
    Bytes m = sd::v2c_encode("public", many);
    sd::BerReader mr(m.data(), m.size());
    sd::BerItem whole, ver, comm, body;
    ASSERT_TRUE(mr.next(whole));
    sd::BerReader in(whole.p, whole.n);
    ASSERT_TRUE(in.next(ver) && in.next(comm) && in.next(body));
    EXPECT_TRUE(sd::pdu_read(body, p, 5));
    EXPECT_FALSE(sd::pdu_read(body, p, 4));
    // versions: a v1 message (0) and a v3 header are not v2c's
    Bytes v1 = m;
    v1[4] = 0;   // SEQUENCE(2 bytes) INTEGER(2 bytes) value
    std::string community;
    EXPECT_EQ(sd::message_version(v1.data(), v1.size()), 0);
    EXPECT_FALSE(sd::v2c_decode(v1.data(), v1.size(), community, p));
    EXPECT_EQ(sd::message_version(nullptr, 0), -1);
    // a v1 Trap PDU (A4) is not read
    Bytes trap = m;
    trap[2 + 3 + 8] = 0xA4;
    EXPECT_FALSE(sd::v2c_decode(trap.data(), trap.size(), community, p));
}

// The value type: its accessors at their edges, net-snmp's text forms, equality
TEST(SnmpCodec, ValueBoundaries) {
    EXPECT_EQ(snmp::value().type(), snmp::type::null);
    EXPECT_FALSE(snmp::value().as_int());
    EXPECT_EQ(*snmp::value::integer(-5).as_int(), -5);
    EXPECT_FALSE(snmp::value::integer(-5).as_unsigned());
    EXPECT_EQ(*snmp::value::counter64(uint64_t(1) << 63).as_unsigned(), uint64_t(1) << 63);
    EXPECT_FALSE(snmp::value::counter64(uint64_t(1) << 63).as_int());
    EXPECT_EQ(*snmp::value::counter64((uint64_t(1) << 63) - 1).as_int(), INT64_MAX);
    EXPECT_FALSE(snmp::value::integer(1).as_text());
    EXPECT_TRUE(snmp::value::integer(1).as_bytes().empty());
    EXPECT_FALSE(snmp::value::integer(1).as_oid());
    EXPECT_FALSE(snmp::value::integer(1).as_ip());
    EXPECT_EQ(std::string(snmp::value::text("").as_text()->as_string_view()), "");
    EXPECT_THROW(snmp::value::ip(net::ip_address::loopback_v6()), std::invalid_argument);
    EXPECT_EQ(snmp::value::exception(snmp::type::integer).type(), snmp::type::end_of_mib_view);
    EXPECT_TRUE(snmp::value::exception(snmp::type::no_such_object).is_exception());
    EXPECT_FALSE(snmp::value::integer(0).is_exception());
    auto text = [](const snmp::value& v) {
        return std::string(v.to_string().as_string_view());
    };
    EXPECT_EQ(text(snmp::value::integer(5)), "INTEGER: 5");
    EXPECT_EQ(text(snmp::value::text("eth0")), "STRING: \"eth0\"");
    EXPECT_EQ(text(snmp::value::octets(as_slice(Bytes{0x00, 0xAB}))), "Hex-STRING: 00 AB");
    EXPECT_EQ(text(snmp::value::timeticks(4711)), "Timeticks: (4711) 0:00:47.11");
    EXPECT_EQ(text(snmp::value::timeticks(8640000)), "Timeticks: (8640000) 1 day, 0:00:00.00");
    EXPECT_EQ(text(snmp::value::timeticks(2 * 8640000 + 360000 + 6000 + 100 + 1)), "Timeticks: (17646101) 2 days, 1:01:01.01");
    EXPECT_EQ(text(snmp::value::counter64(7)), "Counter64: 7");
    EXPECT_EQ(text(snmp::value::ip(net::ip_address::v4(10, 0, 0, 1))), "IpAddress: 10.0.0.1");
    EXPECT_EQ(text(snmp::value::object_id(snmp::oid("1.3.6.1"))), "OID: 1.3.6.1");
    EXPECT_EQ(text(snmp::value()), "NULL");
    EXPECT_TRUE(snmp::value::integer(1) == snmp::value::integer(1));
    EXPECT_FALSE(snmp::value::integer(1) == snmp::value::counter32(1));
    EXPECT_FALSE(snmp::value::text("a") == snmp::value::text("b"));
    EXPECT_FALSE(snmp::value::text("a") == snmp::value::opaque(as_slice(Bytes{'a'})));
    // the error category
    EXPECT_STREQ(snmp::category().name(), "snmp");
    error_code e = snmp::errc::wrong_digest;
    EXPECT_EQ(e.category(), snmp::category());
    EXPECT_FALSE(e.message().empty());
    EXPECT_EQ(error_code(snmp::errc::too_big).value(), 1);
    EXPECT_EQ(error_code(snmp::errc::inconsistent_name).value(), 18);
}

// The reading of a message of n bindings: managed memory and work per binding, bounded
TEST(SnmpCodec, ReadingCostsPerBinding) {
    auto gen = [](size_t n) {
        sd::SnmpPdu p;
        p.type = sd::ber::response;
        for (size_t i = 0; i < n; ++i) {
            p.bindings.push_back(snmp::variable{snmp::oid({1, 3, 6, 1, 2, 1, 2, 2, 1, 10, uint64_t(i + 1)}), snmp::value::counter32(uint32_t(i))});
        }
        return sd::v2c_encode("public", p);
    };
    auto read = [](const Bytes& m) {
        std::string community;
        sd::SnmpPdu p;
        sd::v2c_decode(m.data(), m.size(), community, p);
        return p.bindings.size();
    };
    linearity::Options lo;
    lo.n = 64;
    lo.max_n = 4096;
    EXPECT_LINEAR(gen, read, lo);
    // a binding of ~20 bytes on the wire becomes a variable (an oid of 64 bytes and a value)
    EXPECT_MEMORY_LINEAR(gen, read, memory_linearity::Options{.n = 1000, .peak_per_unit = 512, .allocated_per_unit = 512});
}
