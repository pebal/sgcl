//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// detail::StringBuilder (DESIGN 893) driven by a sequence of operations read
// from the input, against a std::string as its model: after every operation
// the builder's size and text are the model's, its room at least its size,
// and every string finish() makes is the model's text with its terminator.
// Two builders, so that a move goes between them in every pair of states
// (no room, a room, a full room). The numbers are checked against the
// standard's to_chars, written by the harness into a buffer of its own.
//
// The input: operations of a byte (what, which builder) and their
// arguments: a character, a piece of the input itself (a length byte and
// that many bytes, consumed), a piece of the builder's own text (an offset
// and a length, aliasing), a code point (four bytes, any value: no scalar
// value is U+FFFD), an integer of each width, a double and a float (eight
// and four bytes as they are: every NaN, infinity and denormal), clear,
// reserve (a size from two bytes), finish, a move to the other builder.
// What is appended and reserved in all is held to 2 x the input + 64 KiB
// (the self appends double, a reserve names up to 1 MiB in three bytes): an
// operation past it is skipped.
//
// Built with libFuzzer (tests/fuzz/run.sh tests/core/fuzz/string_builder_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <src/core/detail/string_builder.h>

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>

namespace {
    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    struct Reader {
        const uint8_t* data;
        size_t size;
        size_t at = 0;

        bool more() const {
            return at < size;
        }

        uint8_t byte() {
            return at < size ? data[at++] : 0;
        }

        template<class T>
        T value() {
            T v{};
            unsigned char bytes[sizeof(T)] = {};
            for (auto& b : bytes) {
                b = byte();
            }
            std::memcpy(&v, bytes, sizeof(T));
            return v;
        }
    };

    struct Builders {
        sgcl::detail::StringBuilder b[2];
        std::string m[2];
        size_t appended = 0;
        size_t budget = 0;

        void same(int i) {
            check(b[i].size() == m[i].size());
            check(b[i].empty() == m[i].empty());
            check(b[i].capacity() >= b[i].size());
            check(b[i].view() == std::string_view(m[i]));
        }

        bool room_for(size_t n) {
            if (appended + n > budget) {
                return false;
            }
            appended += n;
            return true;
        }

        template<class T>
        void number(int i, T v) {
            char text[64];
            auto r = std::to_chars(text, text + sizeof text, v);
            check(r.ec == std::errc());
            if (room_for(size_t(r.ptr - text))) {
                b[i].append(v);
                m[i].append(text, r.ptr);
            }
        }

        void step(Reader& in) {
            const uint8_t what = in.byte();
            const int i = what & 1;
            const int j = 1 - i;
            switch ((what >> 1) % 16) {
            case 0:
            case 1: {
                char c = char(in.byte());
                if (room_for(1)) {
                    b[i].append(c);
                    m[i].push_back(c);
                }
                break;
            }
            case 2: {   // a piece of the input
                size_t n = in.byte();
                n = n > in.size - in.at ? in.size - in.at : n;
                std::string_view piece(reinterpret_cast<const char*>(in.data + in.at), n);
                in.at += n;
                if (room_for(n)) {
                    b[i].append(piece);
                    m[i].append(piece);
                }
                break;
            }
            case 3: {   // a piece of its own text: from an offset, a length, maybe all of it
                size_t from = m[i].empty() ? 0 : in.byte() % (m[i].size() + 1);
                size_t n = in.byte();
                n = n == 255 ? m[i].size() - from : (n > m[i].size() - from ? m[i].size() - from : n);
                if (room_for(n)) {
                    b[i].append(b[i].view().substr(from, n));
                    m[i].append(m[i], from, n);
                }
                break;
            }
            case 4: {   // a code point, any value
                char32_t c = in.value<char32_t>();
                if ((what & 0x80) == 0) {
                    c %= 0x110800;   // mostly the code space and just past it
                }
                char bytes[4];
                size_t n = sgcl::utf8::encode(c, bytes);
                if (room_for(n)) {
                    b[i].append(c);
                    m[i].append(bytes, n);
                }
                break;
            }
            case 5:
                number(i, in.value<int8_t>());
                break;
            case 6:
                number(i, in.value<uint16_t>());
                break;
            case 7:
                number(i, in.value<int32_t>());
                break;
            case 8:
                number(i, in.value<int64_t>());
                break;
            case 9:
                number(i, in.value<uint64_t>());
                break;
            case 10:
                number(i, in.value<double>());
                break;
            case 11:
                number(i, in.value<float>());
                break;
            case 12:
                b[i].clear();
                m[i].clear();
                break;
            case 13: {   // reserve: below, at and past what is held
                size_t n = in.value<uint16_t>();
                n = (what & 0x80) ? n * 16 : n;
                if (n <= b[i].capacity() || room_for(n)) {   // a room taken counts as appended
                    size_t before = b[i].capacity();
                    b[i].reserve(n);
                    check(b[i].capacity() >= n && b[i].capacity() >= before);
                }
                break;
            }
            case 14: {   // finish: the model's text, terminated; the builder empty after
                sgcl::string s = b[i].finish();
                check(std::string_view(s) == std::string_view(m[i]));
                check(s.size() == m[i].size());
                check(s.empty() || s.c_str()[s.size()] == '\0');
                m[i].clear();
                check(b[i].empty());
                break;
            }
            case 15:   // a move to the other builder: the source empty, as a new one
                b[j] = std::move(b[i]);
                m[j] = std::move(m[i]);
                m[i].clear();
                check(b[i].empty() && b[i].capacity() == 0);
                break;
            }
            same(i);
            same(j);
        }
    };
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    Builders builders;
    builders.budget = 2 * size + 65536;
    Reader in{data, size};
    while (in.more()) {
        builders.step(in);
    }
    for (int i = 0; i < 2; ++i) {
        sgcl::string s = builders.b[i].finish();
        check(std::string_view(s) == std::string_view(builders.m[i]));
    }
    return 0;
}
