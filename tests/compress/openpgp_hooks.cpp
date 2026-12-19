//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// compress's decoders behind crypto::openpgp (src/compress/openpgp_hooks.cpp):
// a compressed message decrypted as a stream is decoded as it arrives, so
// that the stream's memory is the decoders' windows (DEFLATE's 64 KiB, a
// BZip2 block) whatever the message's size. Here and not in tests_crypto,
// whose operator new is its own (the meter counts none there).
#include <tests/compress/common.h>
#include <sgcl/crypto/openpgp.h>
#include <src/crypto/openpgp/pgp.h>
#include <tests/common/memory_meter.h>

#include <cstdio>
#include <map>
#include <random>
#include <vector>

namespace {
    using sgcl::byte;
    namespace io = sgcl::io;
    namespace pgp = sgcl::crypto::openpgp;
    using bytes_t = std::vector<uint8_t>;

    sgcl::vector<byte> sv(const bytes_t& b) {
        return sgcl::vector<byte>(sgcl::from_range, sgcl::span<const byte>(reinterpret_cast<const byte*>(b.data()), b.size()));
    }

    // n bytes: runs of text between runs of random bytes
    bytes_t mixed(size_t n, uint32_t seed) {
        std::mt19937 g(seed);
        bytes_t d(n);
        for (size_t i = 0; i < n; ++i) {
            d[i] = (i / 4096) % 3 == 0 ? uint8_t(g()) : uint8_t('a' + i % 23);
        }
        return d;
    }

    // A message to k whose encrypted data is one compressed packet (§5.6,
    // algorithm a: 1 ZIP, 2 ZLIB, 3 BZip2) holding a literal data packet
    // of data
    bytes_t compressed_message(uint8_t a, const bytes_t& data, const pgp::secret_key& k) {
        namespace det = pgp::detail;
        bytes_t lit = {'b', 0, 0, 0, 0, 0};
        lit.insert(lit.end(), data.begin(), data.end());
        bytes_t packet;
        det::header(packet, det::tag::literal, lit.size());
        packet.insert(packet.end(), lit.begin(), lit.end());
        sgcl::vector<byte> z = a == 1 ? sgcl::compress::flate::compress(sv(packet))
                             : a == 2 ? sgcl::compress::zlib::compress(sv(packet))
                                      : sgcl::compress::bzip2::compress(sv(packet));
        bytes_t body = {a};
        body.insert(body.end(), reinterpret_cast<const uint8_t*>(z.data()), reinterpret_cast<const uint8_t*>(z.data()) + z.size());
        bytes_t plain;
        det::header(plain, det::tag::compressed, body.size());
        plain.insert(plain.end(), body.begin(), body.end());
        sgcl::vector<pgp::certificate> to;
        to.push_back(k.public_certificate());
        auto m = det::encrypt_packets(plain.data(), plain.size(), to);
        EXPECT_TRUE(m);
        return m ? bytes_t(reinterpret_cast<const uint8_t*>(m->data()), reinterpret_cast<const uint8_t*>(m->data()) + m->size()) : bytes_t{};
    }
}

// The stream's memory for 1 MiB and for 4 MiB of compressed data: the same
// (bytes per KiB of data: at most 8 of peak, 8 allocated), unmanaged in
// every build, unmanaged and managed in Debug; measured 0 (ZIP and ZLIB
// a peak of 293 168 B and 329 168 B allocated, BZip2 5 943 728 B and
// 8 044 880 B, at both sizes, Release and Debug; no managed byte in the
// call in Debug), printed per measurement. On
// a1ccf6fec (the compressed packet gathered whole, then decoded whole and
// copied) ZIP and ZLIB 2906.7 B of peak per KiB and 3418.7 B allocated,
// BZip2 2256.0 B and 4816.0 B (unmanaged, Release). The BZip2 block
// (3 600 000 B) counts its size class, 3 604 480 B, whatever the tests
// before freed: before the meter cut a block to its class
// (memory_meter_new.cpp, to_size_class) it counted the larger free region
// malloc gave it (4 194 304 B in one random order of tests_compress in
// Debug, at each 4 MiB measurement and at none of 1 MiB: 192 B per KiB,
// failed; 3 686 400 B or 4 210 688 B in others; DESIGN 1109)
TEST(CompressOpenPgp, StreamOfCompressedDataHoldsAWindow) {
    pgp::key_options o;
    o.user_ids = {sgcl::string("Ada <ada@example.org>")};
    auto k = pgp::secret_key::generate(o);
    sgcl::vector<pgp::secret_key> keys;
    keys.push_back(k.clone());
    for (auto which : {memory_linearity::memory::unmanaged, memory_linearity::memory::total}) {
        for (uint8_t a : {uint8_t(1), uint8_t(2), uint8_t(3)}) {
            std::map<size_t, bytes_t> made;
            const auto r = memory_linearity::measure(
                [&](size_t kib) {
                    auto& m = made[kib];
                    if (m.empty()) {
                        m = compressed_message(a, mixed(kib << 10, 3), k);
                    }
                    return io::buffer(sv(m));   // the message's copy made here, not in the call measured
                },
                [&](const io::buffer& in) {
                    const bool ok = pgp::decrypt_stream(in, io::discard, keys).has_value();
                    EXPECT_TRUE(ok);
                    return ok;
                },
                memory_linearity::Options{.n = 1024, .factor = 4, .peak_per_unit = 8, .allocated_per_unit = 8, .which = which});
            if (r.skipped) {
                GTEST_SKIP() << r.reason;
            }
            std::printf("openpgp stream, algorithm %d, %s: peak %zu B at 1 MiB, %zu B at 4 MiB; allocated %zu B, %zu B\n", int(a),
                        which == memory_linearity::memory::unmanaged ? "unmanaged" : "unmanaged and managed", r.at_n.peak_bytes,
                        r.at_kn.peak_bytes, r.at_n.allocated_bytes, r.at_kn.allocated_bytes);
            EXPECT_TRUE(r.ok) << r.describe();
        }
    }
}
