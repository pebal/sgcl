//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Write, draw, read: the first byte picks a writer (QR, Micro QR, every
// barcode symbology the module makes), the second the drawing (a scale of 2
// to 4 pixels a module, a turn of a quarter), the third a scene's
// distortion; the rest is the data. A symbol made and drawn clean must read
// back to its text — a differential test of every writer against its
// reader; drawn into a distorted scene it may be missed, never misread.
#include <tests/codec/barcode_scene.h>
#include <tests/fuzz/memory.h>

#include <cstdlib>
#include <cstring>
#include <string>

namespace {
    using namespace sgcl;
    using codec::barcode;

    void check(bool ok) {
        if (!ok) {
            std::abort();
        }
    }

    std::string str(const string& s) {
        return std::string(s.data(), s.size());
    }

    std::string bytes(const vector<byte>& v) {
        std::string s;
        for (byte b : v) {
            s += char(uint8_t(b));
        }
        return s;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 4) {
        return 0;
    }
    const unsigned which = data[0] % 26;
    const uint32_t scale = 2 + data[1] % 3;
    const int turn = 90 * ((data[1] >> 2) & 3);
    const uint8_t how = data[2];
    std::string s(reinterpret_cast<const char*>(data + 3), std::min<size_t>(size - 3, 120));
    auto digits = [&](size_t n) {
        std::string d;
        for (size_t i = 0; i < n; ++i) {
            d += char('0' + (i < s.size() ? uint8_t(s[i]) : i) % 10);
        }
        return d;
    };
    // a GTIN's 13 digits and its check (from the right, weights 3, 1, 3 …)
    auto gtin14 = [&] {
        std::string d = digits(13);
        int sum = 0;
        for (size_t i = 0; i < 13; ++i) {
            sum += (d[12 - i] - '0') * (i % 2 == 0 ? 3 : 1);
        }
        return d + char('0' + (10 - sum % 10) % 10);
    };
    // an EAN-13 of a leading 0 is the UPC-A it draws, and reads as one
    auto ean13_digits = [&] {
        std::string d = digits(12);
        if (d[0] == '0') {
            d[0] = '1';
        }
        return d;
    };
    auto printable = [&](const char* set) {
        std::string t;
        const size_t n = std::strlen(set);
        for (char c : s) {
            t += set[uint8_t(c) % n];
        }
        return t.empty() ? std::string(1, set[0]) : t;
    };
    const string text(s.data(), s.size());
    if (which <= 1) {
        // QR and Micro QR
        auto q = which == 0 ? codec::qr::encode(text) : codec::qr::encode(string(printable("0123456789ABCDEF").substr(0, 10)), {.micro = true});
        if (!q) {
            return 0;
        }
        codec::image im = q->to_image(scale);
        if (turn) {
            im = im.rotated(turn);
        }
        sgcl_fuzz::output(im.pixels().size());   // the image the writer drew: the reader's memory follows its pixels
        auto back = codec::qr::read(im);
        check(bool(back));
        // a text of UTF-8 reads back as itself (Kanji carried as Shift JIS);
        // bytes that are not UTF-8 read back as the bytes
        if (q->text().is_valid_utf8()) {
            check(str(back->text()) == str(q->text()));
        } else {
            check(bytes(back->data()) == bytes(q->data()));
        }
        return 0;
    }
    expected<barcode, codec::error> made = unexpected(codec::error());
    switch (which) {
        case 2: made = barcode::code128(string(printable(" !#$%&()*+,-./0123456789:;<=>?@ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz"))); break;
        case 3: made = barcode::ean13(string(ean13_digits())); break;
        case 4: made = barcode::ean8(string(digits(7))); break;
        case 5: made = barcode::upca(string(digits(11))); break;
        case 6: made = barcode::upce(string(digits(6))); break;
        case 7: made = barcode::itf(string(digits(2 * (3 + s.size() % 8)))); break;
        case 8: made = barcode::datamatrix(text); break;
        case 9: made = barcode::aztec(text); break;
        case 10: made = barcode::pdf417(text); break;
        case 11: made = barcode::code39(string(printable("0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ-. $/+%"))); break;
        case 12: made = barcode::code93(string(printable("0123456789abcdefghijklmnopqrstuvwxyz ABC!@#"))); break;
        case 13: made = barcode::codabar(string(digits(4 + s.size() % 10))); break;
        case 14: made = barcode::databar(string(digits(13))); break;
        case 15: made = barcode::databar_expanded(string("(10)" + printable("0123456789ABCDEFabc").substr(0, 20))); break;
        case 16: made = barcode::ean13(string(ean13_digits()), string(digits(how % 2 ? 2 : 5))); break;
        case 17: made = barcode::upca(string(digits(11)), string(digits(how % 2 ? 2 : 5))); break;
        case 18: made = barcode::upce(string(digits(6)), string(digits(how % 2 ? 2 : 5))); break;
        case 19: made = barcode::databar(string(digits(13)), {.truncated = true}); break;
        case 20: made = barcode::databar(string(digits(13)), {.stacked = true, .truncated = (how & 1) != 0}); break;
        case 21: made = barcode::aztec(text, {.correction = 5 + how % 60, .compact = (how & 0x40) == 0}); break;
        case 22: made = barcode::pdf417(text, {.level = int(how % 9), .columns = uint32_t(1 + how % 12), .compact = (how & 0x80) != 0}); break;
        case 23: made = barcode::code39(string(printable("0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ-. ")), {.check = true}); break;
        case 24: made = barcode::databar_expanded(string("(01)" + gtin14() + "(10)" + printable("0123456789ABCDEFabc").substr(0, 8))); break;
        default: made = barcode::gs1_datamatrix(string("(01)" + gtin14() + "(10)" + printable("ABCDEF0123456789").substr(0, 12))); break;
    }
    if (!made) {
        return 0;
    }
    codec::image im = made->to_image(scale);
    if (turn) {
        im = im.rotated(turn);
    }
    sgcl_fuzz::output(im.pixels().size());   // the image the writer drew: the reader's memory follows its pixels
    // Code 39's check character is optional, so a reader takes it for data
    // unless told the symbol has one
    barcode::read_options o;
    if (which == 23) {
        o.code39.check = true;
    }
    auto back = barcode::read(im, o);
    check(bool(back));
    check(bytes(back->data()) == bytes(made->data()));
    check(back->type() == made->type());
    // the same symbol in a distorted scene: missed perhaps, never misread
    codec_scene::Distortion d;
    d.module = 2.5 + (how & 3);
    d.angle = double(how) * 1.41;
    d.noise = double((how >> 2) & 7) * 3;
    d.blur = double((how >> 5) & 3) * 0.1;
    d.seed = how;
    const codec_scene::Modules m = codec_scene::of(*made, str(made->text()), "any", 30);
    sgcl_fuzz::output(size_t(480) * 360);   // the scene's pixels
    auto scene = barcode::read(codec_scene::render(m, 480, 360, d), o);
    if (scene) {
        check(bytes(scene->data()) == bytes(made->data()));
    }
    return 0;
}
