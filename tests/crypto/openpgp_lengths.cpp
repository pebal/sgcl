//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// OpenPGP packets of 2^32 bytes and more (DESIGN 1035): the five-octet length
// of RFC 9580 §4.2.1.3 says at most 0xFFFFFFFF (rfc9580.txt:1012-1014), so a
// packet past it was written with its length cut to 32 bits, a message that
// does not read back. A data packet (literal, compressed, encrypted) now goes
// out in partial lengths (§4.2.1.4, rfc9580.txt:1051-1075: parts of a power of
// two up to 2^30, the first at least 512, the last under a definite length);
// any other refuses such a length. Checked by the lengths alone (a writer of
// the headers and of the body's offsets, a sparse mapping that is never
// read): no buffer of 4 GiB. The partial form itself is read back at a small
// size (the test hook partial_above, lowered) by this library and by sq.
#include <sgcl/crypto.h>
#include <sgcl/crypto/openpgp.h>
#include <sgcl/io.h>
#include <src/crypto/openpgp/pgp.h>
#include <tests/common/temp_dir.h>

#include <gtest/gtest.h>

#include <sys/mman.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace sgcl;
namespace pgp = sgcl::crypto::openpgp;
namespace det = sgcl::crypto::openpgp::detail;
using u8 = uint8_t;

namespace {
    constexpr size_t G4 = size_t(1) << 32;
    constexpr size_t P30 = size_t(1) << 30;

    span<const byte> bytes(const std::string& s) {
        return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
    }

    std::string text(const vector<byte>& v) {
        return std::string(reinterpret_cast<const char*>(v.data()), v.size());
    }

    std::string text(const crypto::secret_bytes& s) {
        auto v = s.as_span();
        return std::string(reinterpret_cast<const char*>(v.data()), v.size());
    }

    // What data_packet_to wrote: the header bytes in order, and the body's
    // pieces as offsets, each piece after the headers written before it
    struct Written {
        std::vector<std::pair<std::vector<u8>, std::pair<size_t, size_t>>> runs;   // headers, then a piece [from, from + n)
        size_t total = 0;
    };

    Written write_packet(u8 tag, size_t n, size_t above) {
        Written w;
        std::vector<u8> head;
        det::data_packet_to(
            [&](const u8* p, size_t k) {
                head.insert(head.end(), p, p + k);
                w.total += k;
            },
            [&](size_t from, size_t k) {
                w.runs.emplace_back(head, std::pair<size_t, size_t>(from, k));
                head.clear();
                w.total += k;
            },
            tag, n, above);
        EXPECT_TRUE(head.empty()) << "a header after the last piece";
        return w;
    }

    // The packet read back by RFC 9580 §4.2.1 from the headers alone: the
    // body's length, or 0 with a failure recorded
    size_t read_back(const Written& w, u8 tag) {
        size_t at = 0;
        bool first = true;
        for (size_t i = 0; i < w.runs.size(); ++i) {
            const auto& [h, piece] = w.runs[i];
            size_t k = 0;
            if (first) {
                if (h.empty() || h[0] != u8(0xc0 | tag)) {
                    ADD_FAILURE() << "the packet's first octet";
                    return 0;
                }
                k = 1;
                first = false;
            }
            if (k >= h.size()) {
                ADD_FAILURE() << "no length before piece " << i;
                return 0;
            }
            const u8 o = h[k];
            size_t len = 0;
            const bool last = i + 1 == w.runs.size();
            if (o < 192) {
                len = o;
            } else if (o < 224) {
                len = (size_t(o - 192) << 8) + h[k + 1] + 192;
            } else if (o == 255) {
                len = size_t(h[k + 1]) << 24 | size_t(h[k + 2]) << 16 | size_t(h[k + 3]) << 8 | h[k + 4];
            } else {
                len = size_t(1) << (o & 0x1f);
                if (last) {
                    ADD_FAILURE() << "the last length is partial (§4.2.1.4: MUST NOT)";
                }
                if (i == 0 && len < 512) {
                    ADD_FAILURE() << "a first partial length under 512 (§4.2.1.4: MUST be at least 512)";
                }
            }
            if (!last && o < 224) {
                ADD_FAILURE() << "a definite length before the last piece";
            }
            if (piece.first != at || piece.second != len) {
                ADD_FAILURE() << "piece " << i << " is [" << piece.first << ", +" << piece.second << "), its header says [" << at << ", +" << len << ")";
                return 0;
            }
            at += len;
        }
        return at;
    }

    // The test hook lowered for a scope (partial_above: a body past it in
    // partial lengths), put back after
    struct PartialAbove {
        size_t was = det::partial_above();

        explicit PartialAbove(size_t n) {
            det::set_partial_above(n);
        }

        ~PartialAbove() {
            det::set_partial_above(was);
        }
    };

    bool have_sq() {
        static const bool yes = std::system("command -v sq > /dev/null 2>&1") == 0;
        return yes;
    }

    // sq in a home of the test's own, no certificate or key store
    struct Sq {
        sgcl_test::TempDir dir;

        int run(const std::string& args, std::string& out) {
            const std::string cmd = "cd '" + dir.path().string() + "' && sq --home='" + (dir.path() / "home").string() +
                                    "' --cert-store=none --key-store=none --overwrite " + args + " 2>&1";
            out.clear();
            FILE* p = ::popen(cmd.c_str(), "r");
            char buf[4096];
            size_t n;
            while ((n = std::fread(buf, 1, sizeof buf, p)) > 0) {
                out.append(buf, n);
            }
            return ::pclose(p);
        }

        void put(const std::string& name, const std::string& data) {
            std::ofstream(dir.path() / name, std::ios::binary).write(data.data(), std::streamsize(data.size()));
        }

        std::string file(const std::string& name) const {
            std::ifstream f(dir.path() / name, std::ios::binary);
            return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        }
    };
}

// A header's five-octet length at its limit: 2^32 - 2 and 2^32 - 1 written as
// they are (FF then the 4-octet scalar, §4.2.1.3), 2^32 refused rather than
// cut to 00 00 00 00 (the code before wrote that: a packet of 4 GiB read
// back as an empty one)
TEST(OpenPgpLengths, HeaderAtTheFiveOctetLimit) {
    u8 h[6];
    ASSERT_EQ(det::header_to(h, 11, G4 - 2), 6u);
    EXPECT_EQ(std::vector<u8>(h, h + 6), (std::vector<u8>{0xcb, 0xff, 0xff, 0xff, 0xff, 0xfe}));
    ASSERT_EQ(det::header_to(h, 11, G4 - 1), 6u);
    EXPECT_EQ(std::vector<u8>(h, h + 6), (std::vector<u8>{0xcb, 0xff, 0xff, 0xff, 0xff, 0xff}));
    EXPECT_THROW((void)det::header_to(h, 13, G4), std::length_error) << "a user ID of 4 GiB: no length says it";
    EXPECT_THROW((void)det::header_to(h, 11, G4), std::length_error);
}

// A data packet past 2^32 - 1 bytes in partial lengths, read back from its
// headers: at 2^32 - 2 and 2^32 - 1 one five-octet length (the form before,
// unchanged); at 2^32 one part of 2^30 (0xFE) and the rest, 3 * 2^30, under a
// five-octet length; further sizes; and a body of any size at a lowered
// threshold, its first part at least 512. The count of bytes is what
// data_packet_size says, so a writer reserves exactly
TEST(OpenPgpLengths, DataPacketsPastTheLimitArePartial) {
    for (const size_t n : {G4 - 2, G4 - 1}) {
        const Written w = write_packet(18, n, det::max_definite);
        ASSERT_EQ(w.runs.size(), 1u);
        EXPECT_EQ(w.runs[0].first.size(), 6u);
        EXPECT_EQ(w.runs[0].first[1], 0xff);
        EXPECT_EQ(read_back(w, 18), n);
        EXPECT_EQ(w.total, det::data_packet_size(n, det::max_definite));
        EXPECT_EQ(w.total, n + 6);
    }
    {
        const Written w = write_packet(11, G4, det::max_definite);
        ASSERT_EQ(w.runs.size(), 2u);
        EXPECT_EQ(w.runs[0].first, (std::vector<u8>{0xcb, 0xfe}));   // the tag, a partial part of 2^30
        EXPECT_EQ(w.runs[1].first, (std::vector<u8>{0xff, 0xc0, 0x00, 0x00, 0x00}));   // 3 * 2^30 left, five octets
        EXPECT_EQ(read_back(w, 11), G4);
        EXPECT_EQ(w.total, G4 + 1 + 1 + 5);
        EXPECT_EQ(w.total, det::data_packet_size(G4, det::max_definite));
    }
    for (const size_t n : {G4 + 1, 2 * G4, 3 * G4 + 5, 5 * P30 + 191}) {
        const Written w = write_packet(18, n, det::max_definite);
        EXPECT_EQ(read_back(w, 18), n) << n;
        EXPECT_EQ(w.total, det::data_packet_size(n, det::max_definite)) << n;
        EXPECT_LE(w.runs.back().second.second, det::max_definite) << n;
    }
    // a lowered threshold: parts of the largest power of two under it
    for (const size_t above : {size_t(512), size_t(1000), size_t(1024), size_t(70000)}) {
        for (const size_t n : {above, above + 1, 2 * above, 10 * above + 7, size_t(1) << 20}) {
            const Written w = write_packet(11, n, above);
            EXPECT_EQ(read_back(w, 11), n) << above << " " << n;
            EXPECT_EQ(w.total, det::data_packet_size(n, above)) << above << " " << n;
            EXPECT_LE(w.runs.back().second.second, above) << above << " " << n;
        }
    }
    // the hook clamps to what §4.2.1.4 allows
    {
        PartialAbove low(1);
        EXPECT_EQ(det::partial_above(), 512u);
    }
    {
        PartialAbove high(10 * G4);
        EXPECT_EQ(det::partial_above(), det::max_definite);
    }
}

// A packet read with a Legacy indeterminate length (§4.2.2.3: to the end of
// the data) past 2^32 - 1 bytes: a data packet is read (it can be written
// again in partial lengths), any other refused, since no length can say it
// and the module writes certificates and keys back (a user ID's packet and
// its hash would be cut). Over a sparse mapping: the packets are never read
TEST(OpenPgpLengths, AnIndeterminatePacketNoLengthSaysIsRefused) {
    const size_t size = G4 + 16;
    void* m = ::mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    ASSERT_NE(m, MAP_FAILED);
    auto* p = static_cast<u8*>(m);
    p[0] = u8(0x80 | (13 << 2) | 3);   // a user ID, indeterminate
    auto uid = det::packets_of(p, size);
    ASSERT_FALSE(uid);
    EXPECT_EQ(uid.error().code(), crypto::errc::malformed);
    p[0] = u8(0x80 | (11 << 2) | 3);   // a literal data packet, indeterminate
    auto lit = det::packets_of(p, size);
    ASSERT_TRUE(lit) << lit.error().message().as_string_view();
    ASSERT_EQ(lit->size(), 1u);
    EXPECT_EQ((*lit)[0].size, size - 1);
    p[0] = u8(0x80 | (13 << 2) | 3);   // at 2^32 - 1 bytes a user ID is read
    auto at_limit = det::packets_of(p, G4);
    ASSERT_TRUE(at_limit) << at_limit.error().message().as_string_view();
    EXPECT_EQ((*at_limit)[0].size, G4 - 1);
    ::munmap(m, size);
}

// The partial form read back: with the threshold lowered to 1024, a message
// of 10 000 bytes is written in partial lengths, the literal packet inside
// the encrypted data and the SEIPD packet outside it (its parts follow the
// SEIPD's tag at once), encrypted to a key, signed inside, to a password,
// and signed inline; read back by decrypt, decrypt_stream, verify_message
// and by sq where it is installed
TEST(OpenPgpLengths, ThePartialFormReadsBack) {
    std::string msg(10000, '\0');
    for (size_t i = 0; i < msg.size(); ++i) {
        msg[i] = char('a' + (i * 7 + i / 13) % 26);
    }
    auto k = pgp::secret_key::generate({.user_ids = {string("Ada <ada@example.org>")}});
    vector<pgp::certificate> to;
    to.push_back(k.public_certificate());
    vector<pgp::secret_key> keys;
    keys.push_back(k.clone());
    vector<byte> plain, signed_inside, by_password, inline_signed;
    {
        PartialAbove low(1024);
        plain = *pgp::encrypt(bytes(msg), to, {.armor = false});
        signed_inside = *pgp::encrypt(bytes(msg), to, k, {.armor = false});
        by_password = *pgp::encrypt_with_password(bytes(msg), bytes("pw"), {.armor = false});
        inline_signed = pgp::sign(bytes(msg), k, {.as = pgp::sign_options::form::inline_, .armor = false});
    }
    // the SEIPD packet's header: its tag, then a partial length of 1024 (0xEA)
    for (const auto* m : {&plain, &signed_inside, &by_password}) {
        auto ps = det::packets_of(reinterpret_cast<const u8*>(m->data()), m->size());
        ASSERT_TRUE(ps);
        const auto& seipd = ps->back();
        ASSERT_EQ(seipd.tag, 18);
        EXPECT_TRUE(seipd.joined) << "the SEIPD body was read from partial parts";
        EXPECT_EQ(uint8_t((*m)[seipd.offset + 1]), 0xea);
    }
    {
        auto ps = det::packets_of(reinterpret_cast<const u8*>(inline_signed.data()), inline_signed.size());
        ASSERT_TRUE(ps);
        ASSERT_EQ(ps->size(), 3u);
        EXPECT_EQ((*ps)[1].tag, 11);
        EXPECT_TRUE((*ps)[1].joined) << "the literal packet in partial parts";
    }
    // this library
    auto d = pgp::decrypt(plain, keys);
    ASSERT_TRUE(d) << d.error().message().as_string_view();
    EXPECT_EQ(text(d->data), msg);
    auto ds = pgp::decrypt(signed_inside, keys, to);
    ASSERT_TRUE(ds) << ds.error().message().as_string_view();
    EXPECT_EQ(text(ds->data), msg);
    ASSERT_EQ(ds->signatures.size(), 1u);
    EXPECT_TRUE(ds->signatures[0].valid);
    auto dp = pgp::decrypt_with_password(by_password, bytes("pw"));
    ASSERT_TRUE(dp) << dp.error().message().as_string_view();
    EXPECT_EQ(text(dp->data), msg);
    for (const auto* m : {&plain, &signed_inside}) {
        io::buffer in(span<const byte>(m->data(), m->size())), out;
        auto r = pgp::decrypt_stream(in, out, keys);
        ASSERT_TRUE(r) << r.error().message().as_string_view();
        EXPECT_EQ(std::string(reinterpret_cast<const char*>(out.data().data()), out.data().size()), msg);
    }
    auto v = pgp::verify_message(inline_signed, to);
    ASSERT_TRUE(v) << v.error().message().as_string_view();
    EXPECT_EQ(text(v->data), msg);
    ASSERT_EQ(v->signatures.size(), 1u);
    EXPECT_TRUE(v->signatures[0].valid);
    // sq, an independent reader of RFC 9580's v6 messages
    if (!have_sq()) {
        GTEST_SKIP() << "no sq";
    }
    Sq sq;
    sq.put("key.asc", std::string(k.to_armor().as_string_view()));
    sq.put("cert.asc", std::string(k.public_certificate().to_armor().as_string_view()));
    std::string out;
    sq.put("plain.pgp", text(plain));
    EXPECT_EQ(sq.run("decrypt --recipient-file key.asc --output plain.txt plain.pgp", out), 0) << out;
    EXPECT_EQ(sq.file("plain.txt"), msg);
    sq.put("signed.pgp", text(signed_inside));
    EXPECT_EQ(sq.run("decrypt --recipient-file key.asc --signer-file cert.asc --output signed.txt signed.pgp", out), 0) << out;
    EXPECT_EQ(sq.file("signed.txt"), msg);
    sq.put("pw.txt", "pw");
    sq.put("password.pgp", text(by_password));
    EXPECT_EQ(sq.run("decrypt --password-file pw.txt --output password.txt password.pgp", out), 0) << out;
    EXPECT_EQ(sq.file("password.txt"), msg);
    sq.put("inline.pgp", text(inline_signed));
    EXPECT_EQ(sq.run("verify --signer-file cert.asc --message --output inline.txt inline.pgp", out), 0) << out;
    EXPECT_EQ(sq.file("inline.txt"), msg);
}
