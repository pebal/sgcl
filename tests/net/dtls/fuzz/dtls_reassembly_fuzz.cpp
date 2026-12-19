//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// DTLS's reassembly of handshake messages (src/net/tls/detail/dtls.h) from
// fragments. The first byte: whether the rest is raw records' content
// (fragments as a peer may send them), or a model: a message of the
// input's bytes cut at the input's points, its pieces sent out of order,
// some twice, some overlapping. What must hold:
//
// - never more than 16 messages, 64 ranges a message, 512 KiB buffered;
//   the bytes buffered no more than the fragments carried (never what a
//   header declares: a fragment far into a long message keeps its bytes
//   alone);
// - every message given whole has its header's length;
// - the model's message comes out whole and equal to what was cut, once.
//
// Built with libFuzzer (tests/fuzz/run.sh tests/net/dtls/fuzz/dtls_reassembly_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <src/net/tls/detail/dtls_record.h>
#include <tests/net/dtls/fuzz/dtls_fuzz_common.h>

#include <random>

using namespace dtls_fuzz;

namespace {
    std::vector<uint8_t> fragment(uint8_t type, uint32_t length, uint16_t seq, uint32_t off, const uint8_t* p, uint32_t flen) {
        std::vector<uint8_t> f(12 + flen);
        f[0] = type;
        f[1] = uint8_t(length >> 16);
        f[2] = uint8_t(length >> 8);
        f[3] = uint8_t(length);
        f[4] = uint8_t(seq >> 8);
        f[5] = uint8_t(seq);
        f[6] = uint8_t(off >> 16);
        f[7] = uint8_t(off >> 8);
        f[8] = uint8_t(off);
        f[9] = uint8_t(flen >> 16);
        f[10] = uint8_t(flen >> 8);
        f[11] = uint8_t(flen);
        std::copy(p, p + flen, f.begin() + 12);
        return f;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 2) {
        return 0;
    }
    const td::ClientSettings settings = client(true);
    td::DtlsEngine e(settings, td::DtlsParams());
    size_t carried = 0;
    if (data[0] & 1) {
        for (const auto& d : datagrams(data + 1, size - 1)) {
            td::DtlsEngineAccess::fragments(e, 0, carried, d.data(), d.size(), false);
            carried += d.size();
            check(td::DtlsEngineAccess::buffered_messages(e) <= 16);
            check(td::DtlsEngineAccess::widest_ranges(e) <= 64);
            check(td::DtlsEngineAccess::buffered_bytes(e) <= 512 * 1024);
            check(td::DtlsEngineAccess::buffered_bytes(e) <= carried);   // the bytes that came, never a declared length
            for (const auto& m : td::DtlsEngineAccess::take_complete(e)) {
                check(m.size() >= 4 && m.size() - 4 == (size_t(m[1]) << 16 | size_t(m[2]) << 8 | m[3]));
            }
        }
        return 0;
    }
    // the model: the message is the input after the first byte; cut points and order from its bytes
    const uint8_t* body = data + 1;
    const uint32_t length = uint32_t(std::min<size_t>(size - 1, td::HandshakeAssembler::MaxMessage));
    std::mt19937 rng(uint32_t(data[0]) * 2654435761u + length);
    std::vector<std::pair<uint32_t, uint32_t>> pieces;
    uint32_t at = 0;
    do {
        // at most about 30 pieces: within the 64 ranges a message keeps
        const uint32_t take = std::min<uint32_t>(length - at, 1 + rng() % std::max<uint32_t>(1, 2 * length / 30 + 1));
        pieces.emplace_back(at, take);
        // sometimes a piece that overlaps the next
        if (take > 4 && rng() % 4 == 0) {
            pieces.emplace_back(at + take / 2, std::min<uint32_t>(length - at - take / 2, take));
        }
        at += take;
    } while (at < length);
    std::shuffle(pieces.begin(), pieces.end(), rng);
    if (!pieces.empty() && rng() % 2) {
        pieces.push_back(pieces.front());   // one twice
    }
    size_t whole = 0;
    for (auto piece : pieces) {
        auto f = fragment(2, length, 0, piece.first, body + piece.first, piece.second);
        td::DtlsEngineAccess::fragments(e, 0, whole, f.data(), f.size(), false);
        for (const auto& m : td::DtlsEngineAccess::take_complete(e)) {
            ++whole;
            check(m.size() == 4 + length && std::equal(m.begin() + 4, m.end(), body));
        }
    }
    check(whole == 1);
    return 0;
}
