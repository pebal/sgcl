//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/encoding/ascii85.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/encoding/ascii85.h>
#include <sgcl/encoding/detail/codec.h>
#include <sgcl/encoding/error.h>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::encoding {
    namespace detail {
        void Ascii85::encode_groups(const uint8_t*& in, const uint8_t* in_end, char*& out, char* out_end) const noexcept {
            auto p = in;
            auto o = out;
            while (in_end - p >= 4 && out_end - o >= 5) {
                uint32_t v = uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
                p += 4;
                if (v == 0) {
                    *o++ = 'z';
                    continue;
                }
                for (int i = 4; i >= 0; --i) {
                    o[i] = char('!' + v % 85);
                    v /= 85;
                }
                o += 5;
            }
            in = p;
            out = o;
        }

        void Ascii85::encode_final(const uint8_t* in, size_t n, char*& out) const noexcept {
            if (n == 0) {
                return;
            }
            uint32_t v = 0;
            for (size_t i = 0; i < 4; ++i) {
                v = v << 8 | (i < n ? in[i] : 0);
            }
            char digits[5];
            for (int i = 4; i >= 0; --i) {
                digits[i] = char('!' + v % 85);
                v /= 85;
            }
            for (size_t i = 0; i <= n; ++i) {
                *out++ = digits[i];
            }
        }

        auto Ascii85::feed(decoding& d, const char*& in, const char* in_end, uint8_t*& out, uint8_t* out_end, optional<error>& e) const noexcept -> FeedStatus {
            auto p = in;
            auto o = out;
            auto status = FeedStatus::more;
            for (; p != in_end; ++p) {
                auto c = uint8_t(*p);
                uint64_t at = d.offset + uint64_t(p - in);
                if (c <= ' ') {
                    continue;
                }
                if (c == 'z') {
                    if (d.count != 0) {
                        e = error(errc::syntax, at, string("'z' inside a group"));
                        status = FeedStatus::failed;
                        break;
                    }
                    if (out_end - o < 4) {
                        status = FeedStatus::room;
                        break;
                    }
                    o[0] = o[1] = o[2] = o[3] = 0;
                    o += 4;
                    continue;
                }
                if (c < '!' || c > 'u') {
                    e = error(errc::invalid_character, at, string("invalid character " + quoted_byte(c)));
                    status = FeedStatus::failed;
                    break;
                }
                if (d.count == 4 && out_end - o < 4) {
                    status = FeedStatus::room;
                    break;
                }
                d.acc = d.acc * 85 + (c - '!');
                if (++d.count == 5) {
                    if (d.acc > 0xFFFFFFFFu) {
                        e = error(errc::out_of_range, at, string("a group past 32 bits"));
                        status = FeedStatus::failed;
                        break;
                    }
                    _emit(d.acc, 4, o);
                    d.acc = 0;
                    d.count = 0;
                }
            }
            d.offset += uint64_t(p - in);
            in = p;
            out = o;
            return status;
        }

        auto Ascii85::finish(decoding& d, uint8_t*& out, uint8_t* out_end, optional<error>& e) const noexcept -> FeedStatus {
            if (d.count == 0) {
                return FeedStatus::more;
            }
            if (d.count == 1) {
                e = error(errc::unexpected_end, d.offset, string("the input ends inside a byte"));
                return FeedStatus::failed;
            }
            uint64_t v = d.acc;
            for (size_t i = d.count; i < 5; ++i) {
                v = v * 85 + 84;
            }
            if (v > 0xFFFFFFFFu) {
                e = error(errc::out_of_range, d.offset, string("the last group past 32 bits"));
                return FeedStatus::failed;
            }
            if (size_t(out_end - out) < size_t(d.count - 1)) {
                return FeedStatus::room;
            }
            _emit(v, d.count - 1, out);
            d.count = 0;
            d.acc = 0;
            return FeedStatus::more;
        }

        void Ascii85::_emit(uint64_t v, size_t n, uint8_t*& o) noexcept {
            for (size_t i = 0; i < n; ++i) {
                o[i] = uint8_t(v >> (24 - 8 * i));
            }
            o += n;
        }
    }
}
