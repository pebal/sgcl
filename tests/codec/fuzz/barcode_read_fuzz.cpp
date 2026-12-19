//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The readers of symbols (qr::read_all, barcode::read_all of every kind) on
// any image: the first four bytes its width and height (1..1024 each), the
// rest its gray pixels, repeated to fill it (so that a short input still
// makes a picture of runs and blocks, and a large one a picture of a
// pattern repeated: thousands of finder patterns, bullseyes, start patterns
// for the readers' candidates, whose work the readers' budget bounds).
// Nothing may crash; every symbol read must have finite corners, modules of
// a size its symbology has, a text of valid UTF-8 and its rebuilt image
// drawable. The readers' own buffers are malloc memory of their exact size
// (ASan sees a read past them).
// fuzz timeout: 30 (an image of alternating pixels, the dearest form measured: 769 x 769, the seed
// regression-alternate-pixels, 250 ms in Release and 5.3 s of CPU under the sanitizers; 1024 x 1024, the largest
// image an input makes, 370 ms and 7.5 s; noise of 1024 x 1024 120 ms and 4.5 s; at a load of 26 to 40, DESIGN 1009)
#include <sgcl/codec/codec.h>
#include <tests/fuzz/memory.h>

#include <cmath>
#include <cstdlib>

namespace {
    using namespace sgcl;

    void check(bool ok) {
        if (!ok) {
            std::abort();
        }
    }

    template<class T>
    void sane(const T& s) {
        for (const auto& p : s.corners()) {
            check(std::isfinite(p.x) && std::isfinite(p.y));
        }
        check(s.text().is_valid_utf8());
        (void)s.data();
        (void)s.to_image(1);
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 5) {
        return 0;
    }
    const uint32_t w = 1 + (uint32_t(data[0]) << 8 | data[1]) % 1024, h = 1 + (uint32_t(data[2]) << 8 | data[3]) % 1024;
    codec::image im(w, h, codec::pixel_format::gray8);
    sgcl_fuzz::output(size_t(w) * h);   // the image the input makes: the readers' memory follows its pixels
    size_t at = 4;
    for (uint32_t y = 0; y < h; ++y) {
        auto row = im.row(y);
        for (uint32_t x = 0; x < w; ++x) {
            row[x] = byte(data[at]);
            at = at + 1 < size ? at + 1 : 4;
        }
    }
    for (const codec::qr& q : codec::qr::read_all(im)) {
        sane(q);
        check(q.micro() ? q.size() == uint32_t(9 + 2 * q.version()) : q.size() == uint32_t(17 + 4 * q.version()));
    }
    for (const codec::barcode& b : codec::barcode::read_all(im)) {
        sane(b);
        check(b.width() > 0 && b.height() > 0);
    }
    (void)codec::qr::read(im, {.fast = true});
    return 0;
}
