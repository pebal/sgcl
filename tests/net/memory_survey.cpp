//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The memory survey, part 2 (DESIGN 558): the suspicions of part 1 in the
// top-level net files (A13 mDNS records, A14's ping, A15 a DNS TXT record),
// each a test that showed it on the code of then and states the bound the
// fixed code meets, derived in its comment (fixed by close-net). Each prints one line "memory-survey <ID>: ...". Everything
// here runs on the test's thread (the parsers called directly, the ping
// run on an executor of this thread), so the meter sees it: unmanaged in
// every build, managed in Debug.
#include <tests/types.h>
#include <tests/common/memory_meter.h>
#include <sgcl/async.h>
#include <src/net/detail/dns_message.h>
#include <src/net/detail/mdns_message.h>
#include <sgcl/net/net.h>
#include <sgcl/net/ping.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <system_error>
#include <vector>

using namespace sgcl;

namespace {
    namespace nd = sgcl::net::detail;

    void survey_net_print(const char* id, const char* unit, const memory_linearity::Result& r) {
        std::printf("memory-survey %s: unit=%s n=%zu factor=%zu peak_n=%zu peak_kn=%zu allocated_n=%zu allocated_kn=%zu peak_per_unit=%.1f allocated_per_unit=%.1f\n",
                    id, unit, r.n, r.o.factor, r.at_n.peak_bytes, r.at_kn.peak_bytes, r.at_n.allocated_bytes, r.at_kn.allocated_bytes, r.peak_per_unit,
                    r.allocated_per_unit);
        std::fflush(stdout);
    }

    void survey_u16(std::vector<uint8_t>& m, uint16_t v) {
        m.push_back(uint8_t(v >> 8));
        m.push_back(uint8_t(v));
    }

    void survey_u32(std::vector<uint8_t>& m, uint32_t v) {
        survey_u16(m, uint16_t(v >> 16));
        survey_u16(m, uint16_t(v));
    }

    // A response's header (RFC 1035 §4.1.1): id 0, QR and AA, no
    // questions, `answers` answers
    void survey_dns_header(std::vector<uint8_t>& m, uint16_t answers) {
        survey_u16(m, 0);
        survey_u16(m, 0x8400);
        survey_u16(m, 0);
        survey_u16(m, answers);
        survey_u16(m, 0);
        survey_u16(m, 0);
    }

    // An mDNS response of n PTR records: the first owned by a name of 255
    // bytes (labels of 63, 63, 63 and 61, the root's zero), its rdata a
    // pointer to that name; every other record's owner and rdata the same
    // pointer, 14 bytes a record. A reader that takes names whole (DnsName,
    // 255 bytes inline) and rdata uncompressed makes 255 + 255 bytes of
    // each 14
    std::vector<uint8_t> survey_mdns_ptrs(size_t n) {
        std::vector<uint8_t> m;
        survey_dns_header(m, uint16_t(n));
        for (size_t i = 0; i < n; ++i) {
            if (i == 0) {
                for (uint8_t len : {63, 63, 63, 61}) {
                    m.push_back(len);
                    m.insert(m.end(), len, uint8_t('n'));
                }
                m.push_back(0);
            } else {
                survey_u16(m, 0xC00C);   // the name at offset 12
            }
            survey_u16(m, nd::dns_type::ptr);
            survey_u16(m, 1);            // IN
            survey_u32(m, 4500);
            survey_u16(m, 2);
            survey_u16(m, 0xC00C);
        }
        return m;
    }

    // A DNS response of one TXT record whose rdata is n strings of 255 bytes
    std::vector<uint8_t> survey_txt(size_t n) {
        std::vector<uint8_t> m;
        survey_dns_header(m, 1);
        m.push_back(0);                  // the root
        survey_u16(m, nd::dns_type::txt);
        survey_u16(m, 1);
        survey_u32(m, 300);
        survey_u16(m, uint16_t(n * 256));
        for (size_t i = 0; i < n; ++i) {
            m.push_back(255);
            m.insert(m.end(), 255, uint8_t('t'));
        }
        return m;
    }
}

// memory survey A13: measured 584 B unmanaged per 14-byte record on 675b0e0e2; fixed by close-net
// mdns_read (net/detail/mdns_message.h) makes an MdnsRecord for every
// record: a DnsName of 255 B inline plus the fields and an std::string
// rdata (about 296 B, the vector reserved for the declared count), the
// rdata's names uncompressed (255 B more for a PTR whose target is a
// pointer). A message of n records of 14 bytes (n = 100 and 400 of the
// 9000-byte maximum) parsed on this thread: unmanaged bytes per record.
// Today about 296 + 256 = 552 B a record, about 40 B a byte of input.
// The fix (part 1 calls it optional, act on the measurement): a record
// view for the parse (offsets into the message: owner, rdata, their
// lengths, type, class, ttl, at most 24 B), records made only for those
// kept. Bound: 64 B a record, peak and allocated (the view and the
// vector's exact reserve, with room to spare).
TEST(NetMemorySurvey, A13_AnMdnsRecordTakes552BytesOf14) {
    auto gen = [](size_t n) {
        return survey_mdns_ptrs(n);
    };
    auto f = [](const std::vector<uint8_t>& m) {
        nd::MdnsMessage out;
        const bool ok = nd::mdns_read(m.data(), m.size(), out);
        return ok ? out.answers.size() : size_t(0);
    };
    {
        auto probe = gen(3);
        ASSERT_EQ(f(probe), 3u);
        ASSERT_LE(survey_mdns_ptrs(400).size(), nd::MdnsMaxMessage);
    }
    auto r = memory_linearity::measure(gen, f,
                                       memory_linearity::Options{.n = 100, .peak_per_unit = 64, .allocated_per_unit = 64, .which = memory_linearity::memory::unmanaged});
    if (r.skipped) {
        GTEST_SKIP() << r.reason;
    }
    survey_net_print("A13", "record of 14 B", r);
    EXPECT_TRUE(r.ok) << r.describe();
}

// memory survey A14: measured 64 KB for a 64-byte ping reply on 675b0e0e2; fixed by close-net
// The ping part (the tunnels' and the UDP associations' parts are in
// tests/net/socks5/memory_survey.cpp): ping_one (net/ping.h) receives into
// std::vector<uint8_t>(65536) for a reply of 8 + 56 + up to 60 bytes of
// IPv4 header. One ping of 127.0.0.1 run on an executor of this thread:
// the meter's unmanaged peak (every build). Today 64 KiB and more. The fix
// (part 1): the buffer sized to the request, 8 + payload + 60, or 576 B at
// least for an ICMP error (RFC 1812 §4.3.2.3: an error quotes at most a
// 576-byte datagram): 576 B for the default payload. Bound: 8 KiB of
// unmanaged peak for the whole ping (the buffer, the 64-byte request and
// small objects). Skipped without an ICMP socket (as Ping.Loopback is).
//
// What a process makes once is made before the meter: a ping, and a wait
// on a descriptor. The ping alone does not always wait: on loopback the
// reply is often queued before the receive, which then reads it at once.
// The process's first wait makes the reactor's table of the descriptor
// numbers below 1024 (a PollChunk, 147 456 B of plain memory) and the
// pages of the types a wait makes (PollRoots, the block of cells, the
// weak cell and the timer of the deadline), each page's header from the
// engine's slab, a plain block of 64 KiB: 413 072 B in all, measured in one
// random order of tests_net (seed 43620, DESIGN 1114), where this test ran
// third and no test before it had waited on a descriptor, and in half the
// runs of this test alone: the warm-up ping's reply was there before its
// receive. So the warm-up adds a receive under a short deadline on a UDP
// socket nothing is sent to: it waits until its deadline, which
// registers the descriptor with the reactor and arms the deadline's
// timer, the path the ping's receive takes when its reply is not yet
// queued. When the thread was held past the deadline before the
// receive began, it answers the deadline at once from the deadline
// check alone (no timer is made while nobody waits) and warms
// nothing: the first measured ping then pays the one-time table, and
// the least of the three leaves it out. The ping is then measured
// three times and the least kept, as EXPECT_MEMORY_LINEAR does: a page
// header the allocator happens to need only adds.
TEST(NetMemorySurvey, A14_APingTakes64KBForItsReply) {
    if (!memory_meter::unmanaged_counted()) {
        GTEST_SKIP() << "the meter's operator new is not linked into this program";
    }
    async::executor ex;
    auto first = ex.run(net::async_ping(sgcl::string("127.0.0.1")));   // what a process makes once
    if (!first && (first.error().code() == std::errc::permission_denied || first.error().code() == std::errc::operation_not_permitted)) {
        GTEST_SKIP() << "no ICMP socket here: " << first.error().message().c_str();
    }
    ASSERT_TRUE(first) << first.error().message().c_str();
    {
        auto u = net::udp::bind("127.0.0.1:0");   // the first wait on a descriptor the process may take, whatever ran before
        ASSERT_TRUE(u) << u.error().message().c_str();
        u->set_read_deadline(sgcl::clock::now() + 20 * millisecond);
        auto waited = ex.run([](net::udp::socket s) -> async::task<expected<net::udp::datagram, io::error>> {
            sgcl::vector<byte> b(16);   // an asynchronous receive keeps its buffer: owned
            co_return co_await s.async_receive_from(b.as_slice());
        }(*u));
        ASSERT_FALSE(waited);
        EXPECT_TRUE(waited.error().is_timeout()) << waited.error().message().c_str();
        ASSERT_TRUE(u->close());
    }
    memory_meter::amounts least{SIZE_MAX, SIZE_MAX, SIZE_MAX};
    size_t managed = SIZE_MAX;
    for (int i = 0; i < 3; ++i) {
        memory_meter m;
        auto r = ex.run(net::async_ping(sgcl::string("127.0.0.1")));
        m.stop();
        ASSERT_TRUE(r) << r.error().message().c_str();
        ASSERT_EQ(r->bytes, 64u);
        least = memory_linearity::least(least, m.unmanaged());
        managed = std::min(managed, m.managed().allocated_bytes);
    }
    std::printf("memory-survey A14: case=ping reply=64 unmanaged_peak=%zu unmanaged_allocated=%zu managed_allocated=%zu\n", least.peak_bytes, least.allocated_bytes,
                managed);
    std::fflush(stdout);
    EXPECT_LE(least.peak_bytes, size_t(8) << 10) << "unmanaged peak of one ping, the least of three";
}

// memory survey A15: measured 627 B per 255-byte TXT string (Debug) on 675b0e0e2; fixed by close-net
// dns_read_txt (net/detail/dns_message.h) joins a TXT record past 512
// bytes into a temporary std::string, then copies that into the result
// (a managed string). One record of n strings of 255 bytes (n = 16 and
// 64), read on this thread: unmanaged and managed (Debug) summed, per
// string. Today 255 B of the temporary and 255 B of the result, about
// 510 B a string, both held at the copy. The fix (part 1): the result
// filled in place (StringAccess::filled): 255 B a string once. Bound: 383 B
// a string, peak and allocated: 255 and half again for the size class the
// managed string rounds to (the classes step by a third, 16 368 to 21 824
// bytes, and a string of 16 320 characters and its header takes the
// larger: 371 B a string measured, against 627 before the fix).
TEST(NetMemorySurvey, A15_ATxtRecordIsJoinedThenCopied) {
    auto gen = [](size_t n) {
        return survey_txt(n);
    };
    auto f = [](const std::vector<uint8_t>& m) {
        nd::DnsReader r(m.data(), m.size());
        nd::DnsHeader h;
        nd::DnsReader::Record rec;
        sgcl::string out;
        if (!r.header(h) || !r.record(rec) || !nd::dns_read_txt(r, rec, out)) {
            return sgcl::string();
        }
        return out;
    };
    {
        auto probe = gen(3);
        ASSERT_EQ(f(probe).size(), 3u * 255u);
    }
    auto r = memory_linearity::measure(gen, f, memory_linearity::Options{.n = 16, .peak_per_unit = 383, .allocated_per_unit = 383});
    if (r.skipped) {
        GTEST_SKIP() << r.reason;
    }
    survey_net_print("A15", "TXT string of 255 B", r);
    EXPECT_TRUE(r.ok) << r.describe();
}
