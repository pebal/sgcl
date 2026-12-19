//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The payload decoders of the readers, fed straight (an image seldom reaches
// them with garbage that passes error correction), and their round trips
// against the writers. The first byte picks the case, the second is its
// argument, the rest is the data:
//   - the decoders on raw codewords or bits — QR's segments at a version,
//     Micro QR's, Data Matrix's encodations, Aztec's modes, PDF417's
//     compactions, Code 128's values, DataBar Expanded's bit fields, GS1's
//     parentheses, an ECI's text: nothing may crash or read past the input
//     (it is copied into malloc memory of its exact size), and what is
//     accepted must give a text of valid UTF-8;
//   - the round trips, the data made a symbol by the writer and read back
//     past the sampling (the reader's own stages on the writer's modules or
//     codewords): QR and Micro QR from their modules (format, mask,
//     blocks, Reed–Solomon, segments), Data Matrix from its modules (the
//     placement read backwards, the blocks, the encodations), Aztec from its
//     mode bits, PDF417 from its compacted codewords, DataBar Expanded from
//     its bit stream: read(write(x)) == x, the bytes exact.
#include <sgcl/codec/codec.h>
#include <src/codec/detail/aztec.h>
#include <src/codec/detail/aztec_decoder.h>
#include <src/codec/detail/barcode_reader.h>
#include <src/codec/detail/databar.h>
#include <src/codec/detail/databar_decoder.h>
#include <src/codec/detail/datamatrix.h>
#include <src/codec/detail/datamatrix_decoder.h>
#include <src/codec/detail/pdf417.h>
#include <src/codec/detail/pdf417_decoder.h>
#include <src/codec/detail/qr_micro.h>

#include <cstdlib>
#include <string>
#include <vector>

namespace {
    using namespace sgcl;
    using namespace sgcl::codec::detail;

    void check(bool ok) {
        if (!ok) {
            std::abort();
        }
    }

    void check_utf8(const std::string& s) {
        check(string(s.data(), s.size()).is_valid_utf8());
    }

    std::string bytes_of(const std::vector<uint8_t>& in) {
        return std::string(in.begin(), in.end());
    }

    // QR or Micro QR of the bytes, read back from its modules
    void qr_round_trip(const std::vector<uint8_t>& in, unsigned arg) {
        codec::qr::options o;
        o.level = codec::qr::level(arg % 4);
        o.micro = (arg & 4) != 0;
        if (o.micro) {
            o.level = arg % 4 == 3 ? codec::qr::level::detection : codec::qr::level(arg % 3);
        }
        o.boost_level = false;
        auto made = codec::qr::encode(span<const byte>(reinterpret_cast<const byte*>(in.data()), in.size()), o);
        if (!made) {
            check(made.error().code() == codec::errc::too_large);
            return;
        }
        std::vector<uint8_t> m(size_t(made->size()) * made->size());
        for (uint32_t y = 0; y < made->size(); ++y) {
            for (uint32_t x = 0; x < made->size(); ++x) {
                m[size_t(y) * made->size() + x] = uint8_t(made->dark(x, y));
            }
        }
        QrRead r;
        bool located = false, unsupported = false;
        const bool ok = made->micro() ? qr_micro_decode_grid(m, int(made->size()), r) : qr_decode_grid(m, made->version(), r, located, unsupported);
        check(ok && r.found.data() == bytes_of(in));
        check(r.symbol.dark == m);
    }

    // Data Matrix of the bytes, read back from its modules
    void datamatrix_round_trip(const std::vector<uint8_t>& in) {
        auto made = datamatrix_encode(bytes_of(in));
        if (!made) {
            return;
        }
        const DataMatrixSize* z = datamatrix_size(made->height, made->width);
        check(z != nullptr);
        std::vector<unsigned> cw;
        check(datamatrix_codewords_of(made->modules, *z, cw));
        ScanFound found;
        check(datamatrix_parse(cw, found) && found.data() == bytes_of(in));
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 2) {
        return 0;
    }
    const unsigned which = data[0] % 16;
    const unsigned arg = data[1];
    const std::vector<uint8_t> in(data + 2, data + size);
    std::vector<uint8_t> bits;
    for (uint8_t b : in) {
        for (int i = 7; i >= 0; --i) {
            bits.push_back(uint8_t((b >> i) & 1));
        }
    }
    ScanFound found;
    switch (which) {
        case 0: {
            bool unsupported = false;
            if (qr_parse(in, 1 + int(arg % 40), found, unsupported)) {
                check_utf8(found.text());
            }
            break;
        }
        case 1: {
            const int v = 1 + int(arg % 4);
            const int data_bits = std::min<int>(int(in.size()) * 8, 128);
            if (qr_micro_parse(in, data_bits, v, found)) {
                check_utf8(found.text());
            }
            break;
        }
        case 2: {
            std::vector<unsigned> cw(in.begin(), in.end());
            if (datamatrix_parse(cw, found)) {
                check_utf8(found.text());
            }
            break;
        }
        case 3:
            if (aztec_parse(bits, found)) {
                check_utf8(found.text());
            }
            break;
        case 4: {
            std::vector<unsigned> cw;
            for (size_t i = 0; i + 1 < in.size(); i += 2) {
                cw.push_back((unsigned(in[i]) << 8 | in[i + 1]) % 929);
            }
            if (pdf417_parse(cw, found)) {
                check_utf8(found.text());
            }
            break;
        }
        case 5: {
            std::vector<int> values = {103 + int(arg % 3)};
            for (uint8_t b : in) {
                values.push_back(b % 103);
            }
            values.push_back(0);     // a check
            values.push_back(106);   // the stop
            std::string out;
            bool gs1;
            (void)code128_bytes(values, out, gs1);
            break;
        }
        case 6: {
            std::string out;
            if (databar_expanded_decode(bits, out)) {
                std::string text;
                (void)gs1_bracketed(out, text);
            }
            break;
        }
        case 7: {
            std::string out;
            if (gs1_bracketed(bytes_of(in), out)) {
                check(!out.empty() && out[0] == '(');
            }
            break;
        }
        case 8: {
            ScanPiece p{bytes_of(in), int(arg) * 4 - 4};
            std::string out;
            eci_append(p, out);
            check_utf8(out);
            break;
        }
        case 9:
        case 10:
            qr_round_trip(in, arg);
            break;
        case 11:
            datamatrix_round_trip(in);
            break;
        case 12: {
            // Aztec's modes: the writer's bits read back
            if (in.empty() || in.size() > 3000) {
                break;
            }
            check(aztec_parse(aztec::high_level(in), found) && found.data() == bytes_of(in));
            break;
        }
        case 13: {
            // PDF417's compactions: the writer's codewords read back
            if (in.empty() || in.size() > 2720) {
                break;
            }
            check(pdf417_parse(pdf417::compact_data(in), found) && found.data() == bytes_of(in));
            break;
        }
        case 14: {
            // DataBar Expanded's bit stream: element strings made of the
            // input's printable bytes (a GS a separator), read back
            std::vector<int> el = {Fnc1Element};
            for (uint8_t b : in) {
                if (b == 0x1D) {
                    if (el.back() != Fnc1Element) {
                        el.push_back(Fnc1Element);
                    }
                } else {
                    el.push_back(32 + b % 95);
                }
            }
            if (el.back() == Fnc1Element && el.size() > 1) {
                el.pop_back();
            }
            if (el.size() < 2) {
                break;
            }
            std::vector<unsigned> words;
            bool refused = false;
            if (!databar_expanded_bits(el, words, refused)) {
                break;
            }
            std::vector<uint8_t> stream;
            for (unsigned w : words) {
                for (int k = 11; k >= 0; --k) {
                    stream.push_back(uint8_t((w >> k) & 1));
                }
            }
            std::string out;
            check(databar_expanded_decode(stream, out));
            // method 1 writes (01)'s 13 digits and its reader adds the check
            // digit; the input's own may differ there alone
            std::string want = gs1_raw(el);
            if (el.size() >= 17 && el[1] == '0' && el[2] == '1' && out.size() == want.size()) {
                want[15] = out[15];
            }
            check(out == want);
            break;
        }
        default: {
            // a GS1 DataMatrix's element strings round trip through the text
            std::string text = "(01)";
            std::string d13 = "0950110153000";
            for (size_t i = 0; i < in.size() && i < 13; ++i) {
                d13[i] = char('0' + in[i] % 10);
            }
            text += d13 + char('0' + gtin_check(d13)) + "(10)";
            for (size_t i = 13; i < in.size() && i < 33; ++i) {
                text += char('A' + in[i] % 26);
            }
            if (text.size() == 22) {
                text += 'X';
            }
            auto made = datamatrix_gs1_encode(text);
            check(made.has_value());
            const DataMatrixSize* z = datamatrix_size(made->height, made->width);
            std::vector<unsigned> cw;
            check(z && datamatrix_codewords_of(made->modules, *z, cw) && datamatrix_parse(cw, found));
            check(found.gs1 && found.text() == text);
            break;
        }
    }
    return 0;
}
