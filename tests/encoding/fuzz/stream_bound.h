//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The text bound of yaml, toml, ini and dotenv (DESIGN 1456, item 2) in their
// harnesses: an input whose options byte asks for it is parsed with its
// bound at the text's size or one under it, given whole and by a stream
// handing it out in pieces. What must hold: one under, both refuse with
// limit_exceeded, the text at offset 0, and the stream is asked for no more
// than the bound and one byte; at the size, the stream reads what the text
// reads (both refused with the same code, or both equal).
#pragma once

#include <sgcl/encoding/error.h>
#include <sgcl/io/mixin/reader.h>
#include <sgcl/io/reader.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace sgcl_fuzz_stream {
    // The caller's text handed out `piece` bytes a read, counting what it
    // hands out; the text is the harness's input, alive for the whole check
    class pieces final : public sgcl::io::mixin::reader<pieces> {
    public:
        using families = sgcl::families<sgcl::io::family::reader>;

        pieces(std::string_view text, size_t piece) noexcept : _text(text.data()), _size(text.size()), _piece(piece) {}

        ~pieces() {
            *static_cast<const char* volatile*>(&_text) = nullptr;
        }

        sgcl::expected<size_t, sgcl::io::error> read(sgcl::span<sgcl::byte> out) {
            const size_t k = std::min({out.size(), _size - handed, _piece});
            for (size_t i = 0; i < k; ++i) {
                out[i] = sgcl::byte(_text[handed + i]);
            }
            handed += k;
            return k;
        }

        size_t handed = 0;

    private:
        const char* _text;
        size_t _size;
        size_t _piece;
    };

    // Whether the options byte asks for the bound's check (its top bit), and
    // the bound it asks for: the text's size, or one under it
    inline bool asked(uint8_t first) noexcept {
        return first & 0x80;
    }

    inline size_t bound(uint8_t first, std::string_view text) noexcept {
        return (first & 0x40) && !text.empty() ? text.size() - 1 : text.size();
    }

    inline size_t piece(uint8_t first) noexcept {
        return size_t(1) + (first & 0x30);   // 1, 17, 33 or 49 bytes a read
    }

    // The check: parse(in, max) parses a string_view or an io::reader with the
    // bound max; equal(a, b) compares two values read
    template<class Parse, class Equal>
    void check_bound(uint8_t first, std::string_view text, Parse parse, Equal equal, void (*check)(bool)) {
        const size_t max = bound(first, text);
        auto direct = parse(text, max);
        sgcl::tracked_ptr<pieces> held = sgcl::make_tracked<pieces>(text, piece(first));
        auto streamed = parse(sgcl::io::reader(held), max);
        check(held->handed <= max + 1);
        if (text.size() > max) {
            check(!direct && direct.error().code() == sgcl::encoding::errc::limit_exceeded && direct.error().offset() == 0);
            check(!streamed && streamed.error().code() == sgcl::encoding::errc::limit_exceeded);
            return;
        }
        check(held->handed == text.size());
        check(bool(direct) == bool(streamed));
        if (!direct) {
            check(direct.error().code() == streamed.error().code());
            return;
        }
        check(equal(*direct, *streamed));
    }
}
