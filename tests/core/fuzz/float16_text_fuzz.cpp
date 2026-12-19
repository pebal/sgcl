//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The text of float16 and bfloat16 (sgcl/core/float16.h) on any bytes. The
// input as text is read by parse<float16> and parse<bfloat16>; its first
// two bytes are also a value of each format. What must hold:
//   - reading any text ends without a fault, and its error is one of
//     number_error's with an offset inside the text;
//   - a value read writes a text that reads back as the same value
//     (parse(to_string(x)) == x, a NaN as a NaN), and that text written
//     again is the same (format(parse(s)) idempotent);
//   - the text read agrees with parse<double> on whether it is a number:
//     a text parse<double> refuses for its form is refused too;
//   - the value of the first two bytes writes a text that reads back as it.
// Built with libFuzzer (tests/fuzz/run.sh tests/core/fuzz/float16_text_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/core.h>
#include <sgcl/core/float16.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace {
    using namespace sgcl;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    template<class H>
    bool nan(H h) {
        const float f = h;
        return f != f;
    }

    template<class H>
    void round_trip(H h) {
        const string t = to_string(h);
        auto back = parse<H>(std::string_view(t));
        check(back.has_value());
        check(nan(h) ? nan(*back) : back->bits() == h.bits());
        check(std::string_view(to_string(*back)) == std::string_view(t));
    }

    template<class H>
    void read(std::string_view text) {
        auto r = parse<H>(text);
        auto d = parse<double>(text);
        if (r) {
            round_trip(*r);
        } else {
            check(r.error().offset() <= text.size());
            const auto why = r.error().why();
            // refused by its form only where double refuses its form too
            if (why != number_error::reason::out_of_range) {
                check(!d.has_value() && d.error().why() == why);
            }
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    const std::string_view text(reinterpret_cast<const char*>(data), size);
    read<float16>(text);
    read<bfloat16>(text);
    if (size >= 2) {
        const auto bits = uint16_t(data[0] | data[1] << 8);
        round_trip(float16::from_bits(bits));
        round_trip(bfloat16::from_bits(bits));
    }
    return 0;
}
