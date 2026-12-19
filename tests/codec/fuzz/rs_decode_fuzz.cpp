//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The Reed–Solomon decoder (detail/gf_rs.h) of every field on any input:
// the first byte picks the field (QR's, Data Matrix's, Aztec's GF(16) to
// GF(4096), PDF417's GF(929)), the second the check words, the rest the
// message, the error positions and values and the erasures. A message
// encoded by the writer's own check words and damaged within the capacity
// must come back exact; past it the decoder must refuse with the word
// unchanged or give a word whose syndromes are zero.
#include <src/codec/detail/aztec.h>
#include <src/codec/detail/gf_rs.h>
#include <src/codec/detail/pdf417.h>
#include <src/codec/detail/qr_encoder.h>

#include <algorithm>
#include <cstdlib>
#include <vector>

namespace {
    using namespace sgcl::codec::detail;

    void check(bool ok) {
        if (!ok) {
            std::abort();
        }
    }

    template<class Field, class Check>
    void run(const Field& f, unsigned symbols, unsigned first, size_t checks, const uint8_t* d, size_t n, Check&& make) {
        if (n < 4) {
            return;
        }
        const size_t length = std::min<size_t>(checks + 1 + d[0] % 200, f.order());
        if (length <= checks) {
            return;
        }
        std::vector<unsigned> data(length - checks);
        for (size_t i = 0; i < data.size(); ++i) {
            data[i] = (unsigned(d[(i + 1) % n]) * 257u + unsigned(i)) % symbols;
        }
        std::vector<unsigned> word = data;
        const std::vector<unsigned> ec = make(data, checks);
        word.insert(word.end(), ec.begin(), ec.end());
        // the damage: pairs of (position, value) from the input; erasures by the top bit
        std::vector<unsigned> w = word;
        std::vector<size_t> erasures;
        size_t errors = 0;
        for (size_t i = 1; i + 1 < n && i < 64; i += 2) {
            const size_t pos = d[i] % length;
            if (std::find(erasures.begin(), erasures.end(), pos) != erasures.end()) {
                continue;
            }
            const unsigned value = (w[pos] + 1 + d[i + 1] % (symbols - 1)) % symbols;
            if (d[i] & 0x80) {
                erasures.push_back(pos);
            } else if (w[pos] == word[pos]) {
                ++errors;
            }
            w[pos] = value;
        }
        std::vector<unsigned> before = w;
        const int r = rs_correct(f, w, checks, first, erasures, checks);
        if (2 * errors + erasures.size() <= checks) {
            check(r >= 0 && w == word);
        } else if (r < 0) {
            check(w == before);
        } else {
            std::vector<unsigned> again = w;
            check(rs_correct(f, again, checks, first, {}, checks) == 0);
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 6) {
        return 0;
    }
    const unsigned which = data[0] % 8;
    const size_t checks = 1 + data[1] % 60;
    data += 2;
    size -= 2;
    switch (which) {
        case 0:
            run(gf_qr(), 256, 0, std::min<size_t>(checks, 30), data, size, [](const std::vector<unsigned>& m, size_t k) {
                std::vector<uint8_t> b(m.begin(), m.end()), e(k);
                qr_rs_remainder(b.data(), b.size(), qr_rs_generator(int(k)), e.data());
                return std::vector<unsigned>(e.begin(), e.end());
            });
            break;
        case 1:
            run(gf_datamatrix(), 256, 1, checks, data, size, [](const std::vector<unsigned>& m, size_t k) { return GaloisField(8, 0x12D).check(m, k); });
            break;
        case 2:
            run(gf_aztec(4), 16, 1, std::min<size_t>(checks, 8), data, size, [](const std::vector<unsigned>& m, size_t k) { return GaloisField(4, 0x13).check(m, k); });
            break;
        case 3:
            run(gf_aztec(6), 64, 1, checks, data, size, [](const std::vector<unsigned>& m, size_t k) { return GaloisField(6, 0x43).check(m, k); });
            break;
        case 4:
            run(gf_aztec(10), 1024, 1, checks, data, size, [](const std::vector<unsigned>& m, size_t k) { return GaloisField(10, 0x409).check(m, k); });
            break;
        case 5:
            run(gf_aztec(12), 4096, 1, checks, data, size, [](const std::vector<unsigned>& m, size_t k) { return GaloisField(12, 0x1069).check(m, k); });
            break;
        default:
            run(gf_pdf417(), 929, 1, checks, data, size, [](const std::vector<unsigned>& m, size_t k) { return pdf417::check(m, k); });
            break;
    }
    return 0;
}
