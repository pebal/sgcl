//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the decoders and encoders of
// the multi byte encodings of the WHATWG Encoding Standard (DESIGN 538,
// [25]), as the standard's algorithms say (sections 11 to 14), written from
// the standard. Their tables are the optional headers of sgcl/txt/encodings/
// (the shapes in sgcl/txt/detail/multibyte.h); txt::decode, encode and
// decoder (src/txt/encoding.cpp) read them here.
#include <sgcl/core/detail/os.h>
#include <sgcl/txt/detail/multibyte.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/utf8.h>
#include <sgcl/txt/encoding.h>

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace sgcl::inline v1::txt::detail {
    SGCL_INLINE_HOT uint32_t pointer_of(const EncodeTable& t, char32_t c) noexcept {
        if (c >= t.limit) {
            return 0;
        }
        return t.values[(uint32_t(t.index[c >> 6]) << 6) | (c & 63)];
    }

    // The state a decoder keeps between two pieces of a text: a lead byte
    // waiting for its trail (gb18030 keeps three), EUC-JP's JIS X 0212
    // flag, ISO-2022-JP's state, output state and output flag
    enum : uint8_t { JpAscii, JpRoman, JpKatakana, JpLead, JpTrail, JpEscapeStart, JpEscape };

    struct MultiByteState {
        uint8_t first = 0;
        uint8_t second = 0;
        uint8_t third = 0;
        bool jis0212 = false;
        uint8_t state = JpAscii;
        uint8_t output_state = JpAscii;
        bool output_flag = false;
        uint64_t pending_at = 0;          // where the bytes waiting began, in the stream

        SGCL_INLINE_HOT bool waiting() const noexcept {
            return first || second || third || state >= JpEscapeStart || state == JpTrail;
        }
    };

    // gb18030's four byte sequences: index gb18030 ranges code point
    inline char32_t gb18030_range_point(const MultiByteTables& t, uint32_t pointer) noexcept {
        if ((pointer > 39419 && pointer < 189000) || pointer > 1237575) {
            return 0;
        }
        if (pointer == 7457) {
            return 0xE7C7;
        }
        if (pointer >= 189000) {
            return char32_t(0x10000 + pointer - 189000);
        }
        size_t lo = 0, hi = t.ranges_size;
        while (hi - lo > 1) {
            size_t mid = (lo + hi) / 2;
            if (t.range_pointers[mid] <= pointer) {
                lo = mid;
            } else {
                hi = mid;
            }
        }
        return char32_t(t.range_points[lo] + (pointer - t.range_pointers[lo]));
    }

    // and the way back: index gb18030 ranges pointer
    inline uint32_t gb18030_range_pointer(const MultiByteTables& t, char32_t c) noexcept {
        if (c == 0xE7C7) {
            return 7457;
        }
        if (c >= 0x10000) {
            return 189000 + (c - 0x10000);
        }
        size_t lo = 0, hi = t.ranges_size;
        while (hi - lo > 1) {
            size_t mid = (lo + hi) / 2;
            if (t.range_points[mid] <= c) {
                lo = mid;
            } else {
                hi = mid;
            }
        }
        return t.range_pointers[lo] + (c - t.range_points[lo]);
    }

    SGCL_INLINE_HOT char32_t index_at(const uint16_t* index, uint32_t size, uint32_t pointer) noexcept {
        return pointer < size ? char32_t(index[pointer]) : 0;
    }

    // One step of a decoder of the standard, for one byte (or the end of
    // the queue, -1). It hands what it makes to the three callbacks: a code
    // point, an error (one U+FFFD), and the bytes the standard puts back
    // at the front of the queue to be read again. The structure is the
    // standard's, encoding by encoding.
    template<class Emit, class Error, class Prepend>
    SGCL_INLINE_HOT void decode_step(encoding e, const MultiByteTables& t, MultiByteState& st, int b,
                                     Emit emit, Error error, Prepend prepend) noexcept {
        constexpr int End = -1;
        auto ascii = [](int x) { return x >= 0 && x < 0x80; };
        switch (e) {
        case encoding::shift_jis: {
            if (b == End) {
                if (st.first) {
                    st.first = 0;
                    error();
                }
                return;
            }
            if (st.first) {
                uint32_t lead = st.first;
                st.first = 0;
                uint32_t offset = b < 0x7F ? 0x40 : 0x41;
                uint32_t lead_offset = lead < 0xA0 ? 0x81 : 0xC1;
                char32_t c = 0;
                if ((b >= 0x40 && b <= 0x7E) || (b >= 0x80 && b <= 0xFC)) {
                    uint32_t pointer = (lead - lead_offset) * 188 + uint32_t(b) - offset;
                    c = pointer >= 8836 && pointer <= 10715 ? char32_t(0xE000 - 8836 + pointer)
                                                          : index_at(t.decode, t.decode_size, pointer);
                }
                if (c) {
                    emit(c);
                    return;
                }
                if (ascii(b)) {
                    prepend(b);
                }
                error();
                return;
            }
            if (b <= 0x80) {
                emit(char32_t(b));
            } else if (b >= 0xA1 && b <= 0xDF) {
                emit(char32_t(0xFF61 - 0xA1 + b));
            } else if ((b >= 0x81 && b <= 0x9F) || (b >= 0xE0 && b <= 0xFC)) {
                st.first = uint8_t(b);
            } else {
                error();
            }
            return;
        }
        case encoding::euc_jp: {
            if (b == End) {
                if (st.first) {
                    st.first = 0;
                    error();
                }
                return;
            }
            if (st.first == 0x8E && b >= 0xA1 && b <= 0xDF) {
                st.first = 0;
                emit(char32_t(0xFF61 - 0xA1 + b));
                return;
            }
            if (st.first == 0x8F && b >= 0xA1 && b <= 0xFE) {
                st.jis0212 = true;
                st.first = uint8_t(b);
                return;
            }
            if (st.first) {
                uint32_t lead = st.first;
                st.first = 0;
                char32_t c = 0;
                if (lead >= 0xA1 && lead <= 0xFE && b >= 0xA1 && b <= 0xFE) {
                    uint32_t pointer = (lead - 0xA1) * 94 + uint32_t(b) - 0xA1;
                    c = st.jis0212 ? index_at(t.decode2, t.decode2_size, pointer)
                                   : index_at(t.decode, t.decode_size, pointer);
                }
                st.jis0212 = false;
                if (c) {
                    emit(c);
                    return;
                }
                if (ascii(b)) {
                    prepend(b);
                }
                error();
                return;
            }
            if (ascii(b)) {
                emit(char32_t(b));
            } else if (b == 0x8E || b == 0x8F || (b >= 0xA1 && b <= 0xFE)) {
                st.first = uint8_t(b);
            } else {
                error();
            }
            return;
        }
        case encoding::iso_2022_jp: {
            switch (st.state) {
            case JpAscii:
            case JpRoman:
                if (b == 0x1B) {
                    st.state = JpEscapeStart;
                    return;
                }
                if (b >= 0 && b <= 0x7F && b != 0x0E && b != 0x0F) {
                    st.output_flag = false;
                    if (st.state == JpRoman && b == 0x5C) {
                        emit(0x00A5);
                    } else if (st.state == JpRoman && b == 0x7E) {
                        emit(0x203E);
                    } else {
                        emit(char32_t(b));
                    }
                    return;
                }
                if (b == End) {
                    return;
                }
                st.output_flag = false;
                error();
                return;
            case JpKatakana:
                if (b == 0x1B) {
                    st.state = JpEscapeStart;
                    return;
                }
                if (b >= 0x21 && b <= 0x5F) {
                    st.output_flag = false;
                    emit(char32_t(0xFF61 - 0x21 + b));
                    return;
                }
                if (b == End) {
                    return;
                }
                st.output_flag = false;
                error();
                return;
            case JpLead:
                if (b == 0x1B) {
                    st.state = JpEscapeStart;
                    return;
                }
                if (b >= 0x21 && b <= 0x7E) {
                    st.output_flag = false;
                    st.first = uint8_t(b);
                    st.state = JpTrail;
                    return;
                }
                if (b == End) {
                    return;
                }
                st.output_flag = false;
                error();
                return;
            case JpTrail:
                if (b == 0x1B) {
                    st.state = JpEscapeStart;
                    st.first = 0;
                    error();
                    return;
                }
                if (b >= 0x21 && b <= 0x7E) {
                    st.state = JpLead;
                    uint32_t pointer = (uint32_t(st.first) - 0x21) * 94 + uint32_t(b) - 0x21;
                    st.first = 0;
                    if (char32_t c = index_at(t.decode, t.decode_size, pointer)) {
                        emit(c);
                        return;
                    }
                    error();
                    return;
                }
                // end-of-queue and "Otherwise" alike (12.2.1, trailing
                // byte): back to the leading byte state and an error; the
                // byte is not restored to the queue
                st.first = 0;
                st.state = JpLead;
                error();
                return;
            case JpEscapeStart:
                if (b == 0x24 || b == 0x28) {
                    st.first = uint8_t(b);
                    st.state = JpEscape;
                    return;
                }
                if (b != End) {
                    prepend(b);
                }
                st.output_flag = false;
                st.state = st.output_state;
                error();
                return;
            default: {        // JpEscape
                uint8_t lead = st.first;
                st.first = 0;
                uint8_t next = 0xFF;
                if (lead == 0x28 && b == 0x42) {
                    next = JpAscii;
                } else if (lead == 0x28 && b == 0x4A) {
                    next = JpRoman;
                } else if (lead == 0x28 && b == 0x49) {
                    next = JpKatakana;
                } else if (lead == 0x24 && (b == 0x40 || b == 0x42)) {
                    next = JpLead;
                }
                if (next != 0xFF) {
                    st.state = st.output_state = next;
                    bool output = st.output_flag;
                    st.output_flag = true;
                    if (output) {
                        error();
                    }
                    return;
                }
                if (b != End) {
                    prepend(b);
                }
                prepend(lead);
                st.output_flag = false;
                st.state = st.output_state;
                error();
                return;
            }
            }
            return;
        }
        case encoding::gbk:
        case encoding::gb18030: {
            if (b == End) {
                if (st.first || st.second || st.third) {
                    st.first = st.second = st.third = 0;
                    error();
                }
                return;
            }
            if (st.third) {
                if (b < 0x30 || b > 0x39) {
                    uint8_t second = st.second, third = st.third;
                    st.first = st.second = st.third = 0;
                    prepend(b);
                    prepend(third);
                    prepend(second);
                    error();
                    return;
                }
                uint32_t pointer = (((uint32_t(st.first) - 0x81) * 10 + st.second - 0x30) * 126 + st.third - 0x81) * 10
                                 + uint32_t(b) - 0x30;
                st.first = st.second = st.third = 0;
                if (char32_t c = gb18030_range_point(t, pointer)) {
                    emit(c);
                    return;
                }
                error();
                return;
            }
            if (st.second) {
                if (b >= 0x81 && b <= 0xFE) {
                    st.third = uint8_t(b);
                    return;
                }
                uint8_t second = st.second;
                st.first = st.second = 0;
                prepend(b);
                prepend(second);
                error();
                return;
            }
            if (st.first) {
                if (b >= 0x30 && b <= 0x39) {
                    st.second = uint8_t(b);
                    return;
                }
                uint32_t lead = st.first;
                st.first = 0;
                char32_t c = 0;
                uint32_t offset = b < 0x7F ? 0x40 : 0x41;
                if ((b >= 0x40 && b <= 0x7E) || (b >= 0x80 && b <= 0xFE)) {
                    c = index_at(t.decode, t.decode_size, (lead - 0x81) * 190 + uint32_t(b) - offset);
                }
                if (c) {
                    emit(c);
                    return;
                }
                if (ascii(b)) {
                    prepend(b);
                }
                error();
                return;
            }
            if (ascii(b)) {
                emit(char32_t(b));
            } else if (b == 0x80) {
                emit(0x20AC);
            } else if (b >= 0x81 && b <= 0xFE) {
                st.first = uint8_t(b);
            } else {
                error();
            }
            return;
        }
        case encoding::big5: {
            if (b == End) {
                if (st.first) {
                    st.first = 0;
                    error();
                }
                return;
            }
            if (st.first) {
                uint32_t lead = st.first;
                st.first = 0;
                uint32_t offset = b < 0x7F ? 0x40 : 0x62;
                if ((b >= 0x40 && b <= 0x7E) || (b >= 0xA1 && b <= 0xFE)) {
                    uint32_t pointer = (lead - 0x81) * 157 + uint32_t(b) - offset;
                    // four pointers that are two code points each
                    switch (pointer) {
                    case 1133: emit(0x00CA); emit(0x0304); return;
                    case 1135: emit(0x00CA); emit(0x030C); return;
                    case 1164: emit(0x00EA); emit(0x0304); return;
                    case 1166: emit(0x00EA); emit(0x030C); return;
                    default: break;
                    }
                    char32_t c = index_at(t.decode, t.decode_size, pointer);
                    // a code point of plane 2 is its low sixteen bits and a
                    // bit of its own (U+20000 is 0 and the bit)
                    if (pointer < t.decode_size && ((t.decode_high[pointer >> 6] >> (pointer & 63)) & 1)) {
                        c += 0x20000;
                    }
                    if (c) {
                        emit(c);
                        return;
                    }
                }
                if (ascii(b)) {
                    prepend(b);
                }
                error();
                return;
            }
            if (ascii(b)) {
                emit(char32_t(b));
            } else if (b >= 0x81 && b <= 0xFE) {
                st.first = uint8_t(b);
            } else {
                error();
            }
            return;
        }
        default: {        // euc_kr
            if (b == End) {
                if (st.first) {
                    st.first = 0;
                    error();
                }
                return;
            }
            if (st.first) {
                uint32_t lead = st.first;
                st.first = 0;
                if (b >= 0x41 && b <= 0xFE) {
                    if (char32_t c = index_at(t.decode, t.decode_size, (lead - 0x81) * 190 + uint32_t(b) - 0x41)) {
                        emit(c);
                        return;
                    }
                }
                if (ascii(b)) {
                    prepend(b);
                }
                error();
                return;
            }
            if (ascii(b)) {
                emit(char32_t(b));
            } else if (b >= 0x81 && b <= 0xFE) {
                st.first = uint8_t(b);
            } else {
                error();
            }
            return;
        }
        }
    }

    // Whether the decoder may copy a run of ASCII as it stands: no
    // sequence is waiting and the state reads ASCII as itself (every
    // encoding but ISO-2022-JP outside its ASCII state, and Shift_JIS's
    // 0x5C and 0x7E are themselves too: the standard decodes them so)
    SGCL_INLINE_HOT bool ascii_passes(encoding e, const MultiByteState& st) noexcept {
        if (e == encoding::iso_2022_jp) {
            return st.state == JpAscii;
        }
        return !st.first;
    }

    // Bytes of a multi byte encoding as UTF-8, written from `at`: what this
    // piece of the stream completes, the bytes of a sequence it cuts kept
    // in the state; at the end (`last`) a sequence cut short is an error.
    // `offset` is where the piece begins in the stream; the stream offset
    // of the first error goes to `first_error` (left as it is when there
    // is none; the caller starts it at uint64_t(-1)): the first byte of the
    // sequence that went wrong.
    inline char* decode_multi(encoding e, const MultiByteTables& t, MultiByteState& st, const uint8_t* p, size_t n,
                              bool last, char* at, uint64_t offset, uint64_t& first_error) noexcept {
        // the bytes put back to be read again: at most three, with where
        // they stand in the stream
        uint8_t queue[4];
        uint64_t queue_at[4];
        int queued = 0;
        uint64_t here = 0;               // the stream offset of the byte being read
        uint64_t blame = 0;              // and of the first byte of the sequence it belongs to
        auto emit = [&](char32_t c) {
            at += utf8::encode(c, at);
        };
        auto error = [&] {
            if (blame < first_error) {
                first_error = blame;
            }
            at += utf8::encode(utf8::replacement, at);
        };
        // a byte put back stands where it stood: the bytes of a sequence
        // that went wrong follow the byte where it began, one apart (they
        // are put back last first)
        auto prepend = [&](int b) {
            for (int k = queued; k > 0; --k) {
                queue[k] = queue[k - 1];
                queue_at[k] = queue_at[k - 1];
            }
            queue[0] = uint8_t(b);
            queue_at[0] = queued ? queue_at[1] - 1 : here;
            ++queued;
        };
        size_t i = 0;
        for (;;) {
            int b;
            if (queued) {
                b = queue[0];
                here = queue_at[0];
                --queued;
                for (int k = 0; k < queued; ++k) {
                    queue[k] = queue[k + 1];
                    queue_at[k] = queue_at[k + 1];
                }
            } else if (i < n) {
                // a run of ASCII where nothing waits is the UTF-8 it decodes to
                if (p[i] < 0x80 && ascii_passes(e, st)) {
                    size_t run = i;
                    while (run < n && p[run] < 0x80 && p[run] != 0x1B) {
                        ++run;
                    }
                    if (e == encoding::iso_2022_jp) {
                        // 0x0E and 0x0F are no characters of it: they go
                        // the way of every byte, one at a time
                        for (size_t k = i; k < run; ++k) {
                            if (p[k] == 0x0E || p[k] == 0x0F) {
                                run = k;
                                break;
                            }
                        }
                        if (run > i) {
                            st.output_flag = false;
                        }
                    }
                    if (run > i) {
                        sgcl::detail::copy_bytes(at, p + i, run - i);
                        at += run - i;
                        i = run;
                        continue;
                    }
                }
                here = offset + i;
                b = p[i++];
            } else {
                break;
            }
            bool was_waiting = st.waiting();
            blame = was_waiting ? st.pending_at : here;
            decode_step(e, t, st, b, emit, error, prepend);
            if (!was_waiting && st.waiting()) {
                st.pending_at = here;    // a sequence begins at this byte
            }
        }
        if (last) {
            // the end, and whatever the end puts back
            for (int rounds = 0; rounds < 8; ++rounds) {
                here = offset + n;
                blame = st.waiting() ? st.pending_at : here;
                decode_step(e, t, st, -1, emit, error, prepend);
                if (!queued) {
                    break;
                }
                while (queued) {
                    int b = queue[0];
                    here = queue_at[0];
                    --queued;
                    for (int k = 0; k < queued; ++k) {
                        queue[k] = queue[k + 1];
                        queue_at[k] = queue_at[k + 1];
                    }
                    bool was_waiting = st.waiting();
                    blame = was_waiting ? st.pending_at : here;
                    decode_step(e, t, st, b, emit, error, prepend);
                    if (!was_waiting && st.waiting()) {
                        st.pending_at = here;
                    }
                }
            }
            st = MultiByteState{};
        }
        return at;
    }

    // The encoders. A code point the encoding cannot write is a question
    // mark, as everywhere in this header; ISO-2022-JP goes back to ASCII
    // first, and ends a text in ASCII.
    inline uint32_t shift_jis_pointer(const MultiByteTables& t, char32_t c) noexcept {
        uint32_t p = pointer_of(t.encode, c);
        if (!p) {
            return 0;
        }
        // a code point whose first pointer the standard does not write here
        size_t lo = 0, hi = t.exceptions_size;
        while (lo < hi) {
            size_t mid = (lo + hi) / 2;
            if ((t.exceptions[mid] >> 16) < c) {
                lo = mid + 1;
            } else {
                hi = mid;
            }
        }
        if (lo < t.exceptions_size && (t.exceptions[lo] >> 16) == c) {
            uint32_t q = t.exceptions[lo] & 0xFFFF;
            return q == 0xFFFF ? 0 : q + 1;
        }
        return p;
    }

    // The gb18030 encoder's own table (the Encoding Standard, 10.2.2, step 5):
    // the Private Use code points GB18030-2005 wrote as two bytes, which the
    // index of GB18030-2022 maps to other code points (FE59 is U+9FB4 there)
    // and the encoder still writes as before, before the index is asked. GBK
    // writes them too: the step comes before the one that is gb18030's alone.
    struct Gb18030Compat {
        char32_t code_point;
        uint8_t lead;
        uint8_t trail;
    };

    inline constexpr Gb18030Compat Gb18030Compats[] = {
        {0xE78D, 0xA6, 0xD9}, {0xE78E, 0xA6, 0xDA}, {0xE78F, 0xA6, 0xDB}, {0xE790, 0xA6, 0xDC},
        {0xE791, 0xA6, 0xDD}, {0xE792, 0xA6, 0xDE}, {0xE793, 0xA6, 0xDF}, {0xE794, 0xA6, 0xEC},
        {0xE795, 0xA6, 0xED}, {0xE796, 0xA6, 0xF3}, {0xE81E, 0xFE, 0x59}, {0xE826, 0xFE, 0x61},
        {0xE82B, 0xFE, 0x66}, {0xE82C, 0xFE, 0x67}, {0xE832, 0xFE, 0x6D}, {0xE843, 0xFE, 0x7E},
        {0xE854, 0xFE, 0x90}, {0xE864, 0xFE, 0xA0},
    };

    // The row of a code point in that table, or nullptr: asked only of the
    // 0xE78D..0xE864 stretch of the Private Use Area
    inline const Gb18030Compat* gb18030_compat(char32_t c) noexcept {
        if (c < 0xE78D || c > 0xE864) {
            return nullptr;
        }
        for (auto& row : Gb18030Compats) {
            if (row.code_point == c) {
                return &row;
            }
        }
        return nullptr;
    }

    inline uint8_t* encode_multi(encoding e, const MultiByteTables& t, std::string_view v, uint8_t* out) noexcept {
        uint8_t jp = JpAscii;
        for (size_t i = 0; i < v.size();) {
            // ASCII is itself everywhere but in ISO-2022-JP's other states
            if (uint8_t(v[i]) < 0x80 && (e != encoding::iso_2022_jp || (jp == JpAscii && v[i] != 0x0E
                                                                      && v[i] != 0x0F && v[i] != 0x1B))) {
                *out++ = uint8_t(v[i++]);
                continue;
            }
            auto [c, w] = utf8::decode(v, i);
            i += w;
            switch (e) {
            case encoding::shift_jis: {
                if (c == 0x80) {
                    *out++ = 0x80;
                    break;
                }
                if (c == 0xA5 || c == 0x203E) {
                    *out++ = c == 0xA5 ? 0x5C : 0x7E;
                    break;
                }
                if (c >= 0xFF61 && c <= 0xFF9F) {
                    *out++ = uint8_t(c - 0xFF61 + 0xA1);
                    break;
                }
                if (c == 0x2212) {
                    c = 0xFF0D;
                }
                uint32_t p = shift_jis_pointer(t, c);
                if (!p) {
                    *out++ = '?';
                    break;
                }
                --p;
                uint32_t lead = p / 188, trail = p % 188;
                *out++ = uint8_t(lead + (lead < 0x1F ? 0x81 : 0xC1));
                *out++ = uint8_t(trail + (trail < 0x3F ? 0x40 : 0x41));
                break;
            }
            case encoding::euc_jp: {
                if (c == 0xA5 || c == 0x203E) {
                    *out++ = c == 0xA5 ? 0x5C : 0x7E;
                    break;
                }
                if (c >= 0xFF61 && c <= 0xFF9F) {
                    *out++ = 0x8E;
                    *out++ = uint8_t(c - 0xFF61 + 0xA1);
                    break;
                }
                if (c == 0x2212) {
                    c = 0xFF0D;
                }
                uint32_t p = pointer_of(t.encode, c);
                if (!p) {
                    *out++ = '?';
                    break;
                }
                --p;
                *out++ = uint8_t(p / 94 + 0xA1);
                *out++ = uint8_t(p % 94 + 0xA1);
                break;
            }
            case encoding::iso_2022_jp: {
                auto to = [&](uint8_t state) {
                    if (jp != state) {
                        jp = state;
                        *out++ = 0x1B;
                        *out++ = state == JpLead ? 0x24 : 0x28;
                        *out++ = state == JpLead ? 0x42 : state == JpRoman ? 0x4A : 0x42;
                    }
                };
                if (c == 0x0E || c == 0x0F || c == 0x1B) {
                    to(jp == JpRoman ? JpRoman : JpAscii);
                    *out++ = '?';          // the standard's error: no shift codes
                    break;
                }
                if (c < 0x80) {
                    if (jp == JpRoman && c != 0x5C && c != 0x7E) {
                        *out++ = uint8_t(c);
                        break;
                    }
                    to(JpAscii);
                    *out++ = uint8_t(c);
                    break;
                }
                if (c == 0xA5 || c == 0x203E) {
                    to(JpRoman);
                    *out++ = c == 0xA5 ? 0x5C : 0x7E;
                    break;
                }
                if (c == 0x2212) {
                    c = 0xFF0D;
                }
                if (c >= 0xFF61 && c <= 0xFF9F) {
                    c = t.katakana[c - 0xFF61];
                }
                uint32_t p = pointer_of(t.encode, c);
                if (!p) {
                    to(jp == JpRoman ? JpRoman : JpAscii);
                    *out++ = '?';
                    break;
                }
                --p;
                to(JpLead);
                *out++ = uint8_t(p / 94 + 0x21);
                *out++ = uint8_t(p % 94 + 0x21);
                break;
            }
            case encoding::gbk:
            case encoding::gb18030: {
                if (c == 0xE5E5) {
                    *out++ = '?';
                    break;
                }
                if (e == encoding::gbk && c == 0x20AC) {
                    *out++ = 0x80;
                    break;
                }
                if (auto* row = gb18030_compat(c)) {
                    *out++ = row->lead;
                    *out++ = row->trail;
                    break;
                }
                if (uint32_t p = pointer_of(t.encode, c)) {
                    --p;
                    uint32_t trail = p % 190;
                    *out++ = uint8_t(p / 190 + 0x81);
                    *out++ = uint8_t(trail + (trail < 0x3F ? 0x40 : 0x41));
                    break;
                }
                if (e == encoding::gbk) {
                    *out++ = '?';
                    break;
                }
                uint32_t p = gb18030_range_pointer(t, c);
                *out++ = uint8_t(p / 12600 + 0x81);
                p %= 12600;
                *out++ = uint8_t(p / 1260 + 0x30);
                p %= 1260;
                *out++ = uint8_t(p / 10 + 0x81);
                *out++ = uint8_t(p % 10 + 0x30);
                break;
            }
            case encoding::big5: {
                uint32_t p = pointer_of(t.encode, c);
                if (!p) {
                    *out++ = '?';
                    break;
                }
                --p;
                uint32_t trail = p % 157;
                *out++ = uint8_t(p / 157 + 0x81);
                *out++ = uint8_t(trail + (trail < 0x3F ? 0x40 : 0x62));
                break;
            }
            default: {    // euc_kr
                uint32_t p = pointer_of(t.encode, c);
                if (!p) {
                    *out++ = '?';
                    break;
                }
                --p;
                *out++ = uint8_t(p / 190 + 0x81);
                *out++ = uint8_t(p % 190 + 0x41);
                break;
            }
            }
        }
        if (e == encoding::iso_2022_jp && jp != JpAscii) {
            *out++ = 0x1B;
            *out++ = 0x28;
            *out++ = 0x42;
        }
        return out;
    }
}
