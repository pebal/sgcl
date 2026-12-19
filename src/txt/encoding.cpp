//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/txt/encoding.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/req.h>
#include <sgcl/core/string.h>
#include <sgcl/core/utf8.h>
#include <sgcl/core/vector.h>
#include <sgcl/txt/detail/encoding_tables.h>
#include <sgcl/txt/detail/multibyte.h>
#include <sgcl/txt/encoding.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/make_tracked.h>
#include <src/txt/detail/multibyte.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::txt {
    byte_order_mark detect_bom(span<const byte> bytes) noexcept {
        auto at = [&](size_t i) { return i < bytes.size() ? uint8_t(bytes[i]) : 0x100u; };
        if (at(0) == 0xEF && at(1) == 0xBB && at(2) == 0xBF) {
            return {encoding::utf8, 3};
        }
        if (at(0) == 0xFF && at(1) == 0xFE) {
            if (at(2) == 0x00 && at(3) == 0x00) {
                return {encoding::utf32le, 4};
            }
            return {encoding::utf16le, 2};
        }
        if (at(0) == 0xFE && at(1) == 0xFF) {
            return {encoding::utf16be, 2};
        }
        if (at(0) == 0x00 && at(1) == 0x00 && at(2) == 0xFE && at(3) == 0xFF) {
            return {encoding::utf32be, 4};
        }
        return {};
    }

    namespace detail {
        optional<encoding> encoding_from_iana_name(const string& name) noexcept {
            for (const char* n : {"iso-8859-1", "latin1", "l1", "cp819", "iso_8859-1", "ibm819", "csisolatin1",
                                  "iso-ir-100", "iso_8859-1:1987"}) {
                if (same_name(name.as_string_view(), n)) {
                    return encoding::latin1;
                }
            }
            for (const char* n : {"us-ascii", "ascii", "ansi_x3.4-1968"}) {
                if (same_name(name.as_string_view(), n)) {
                    return encoding::ascii;
                }
            }
            return encoding_from_name(name);
        }
    }

    namespace {
        // A result sized for the worst case and resized down to what was
        // written keeps its room (vector::resize never reallocates): when
        // under half of it is used, an exact copy (close-txt T8: 3 x the
        // size held for the result's life, as decode's StringAccess::bounded
        // does for strings). The copy costs a pass over the result where
        // the room was more than twice it
        template<class T>
        void _keep_tight(vector<T>& v) noexcept {
            if (v.capacity() > 2 * v.size()) {
                v.shrink_to_fit();
            }
        }
    }

    vector<char16_t> to_utf16(string_view text) noexcept {
        auto v = text;
        // Sized once and written through: a unit a time through push_back
        // costs ten times what the writing does (0.77 ns an element
        // against 0.07), and no code point takes more units than its
        // bytes. What is not used is given back at the end.
        vector<char16_t> out;
        out.resize(v.size());
        auto* p = out.data();
        size_t n = 0;
        for (size_t i = 0; i < v.size();) {
            for (size_t run = utf8::ascii_run(v, i); run--; ++i) {
                p[n++] = char16_t(uint8_t(v[i]));
            }
            if (i >= v.size()) {
                break;
            }
            auto [c, w] = utf8::decode(v, i);
            i += w;
            if (c < 0x10000) {
                p[n++] = char16_t(c);
            } else {
                uint32_t x = uint32_t(c) - 0x10000;
                p[n++] = char16_t(0xD800 + (x >> 10));
                p[n++] = char16_t(0xDC00 + (x & 0x3FF));
            }
        }
        out.resize(n);
        _keep_tight(out);
        return out;
    }

    string from_utf16(span<const char16_t> units) {
        if (units.size() > string::max_size() / 3) {
            throw length_error("sgcl::txt::from_utf16: a text longer than a string can hold");
        }
        return sgcl::detail::StringAccess::bounded<string>(units.size() * 3, [&](char* const start) {
        char* at = start;
        for (size_t i = 0; i < units.size(); ++i) {
            // a unit under 128 is one byte of UTF-8 and nothing else
            if (units[i] < 0x80) {
                *at++ = char(units[i]);
                continue;
            }
            char32_t c = units[i];
            if (c >= 0xD800 && c < 0xDC00 && i + 1 < units.size()
                && units[i + 1] >= 0xDC00 && units[i + 1] < 0xE000) {
                c = 0x10000 + ((c - 0xD800) << 10) + (units[i + 1] - 0xDC00);
                ++i;
            } else if (c >= 0xD800 && c < 0xE000) {
                c = utf8::replacement;                 // a surrogate on its own
            }
            detail::put(at, c);
        }
        return size_t(at - start);
        });
    }

    vector<char32_t> to_utf32(string_view text) noexcept {
        auto v = text;
        vector<char32_t> out;
        out.resize(v.size());                       // a code point a byte at the most
        auto* p = out.data();
        size_t n = 0;
        for (size_t i = 0; i < v.size();) {
            for (size_t run = utf8::ascii_run(v, i); run--; ++i) {
                p[n++] = char32_t(uint8_t(v[i]));
            }
            if (i >= v.size()) {
                break;
            }
            auto [c, w] = utf8::decode(v, i);
            p[n++] = c;
            i += w;
        }
        out.resize(n);
        _keep_tight(out);
        return out;
    }

    string from_utf32(span<const char32_t> points) {
        size_t bytes = 0;
        for (auto c : points) {
            bytes += utf8::width(utf8::valid(c) ? c : utf8::replacement);
        }
        return sgcl::detail::StringAccess::filled<string>(bytes, [&](char* at) {
            for (auto c : points) {
                detail::put(at, utf8::valid(c) ? c : utf8::replacement);
            }
        });
    }
}

namespace sgcl::inline v1::txt::detail {
    namespace {
        // The tables the headers of sgcl/txt/encodings/ registered: one
        // registry a process, the library's, constant-initialised before
        // any header's registration runs
        constinit std::atomic<const MultiByteTables*> multi_byte_registry[MultiByteCount] = {};
    }

    bool register_tables(encoding e, const MultiByteTables* tables) noexcept {
        if (multi_byte(e)) {
            multi_byte_registry[uint8_t(e) - FirstMultiByte].store(tables, std::memory_order_release);
        }
        return true;
    }

    const MultiByteTables* tables_of(encoding e) noexcept {
        if (!multi_byte(e)) {
            return nullptr;
        }
        return multi_byte_registry[uint8_t(e) - FirstMultiByte].load(std::memory_order_acquire);
    }

    namespace {
        // Bytes of a multi byte encoding as text, one piece of a stream
        // (decoder) or all of it: the room is three bytes of UTF-8 a byte
        // and what a cut sequence of the piece before may still add. Without
        // the encoding's tables in the program, ASCII and nothing else.
        string decode_multibyte(span<const byte> bytes, encoding from, MultiByteState& state, bool last,
                                uint64_t offset, uint64_t& first_error) {
            if (bytes.size() > string::max_size() / 3 - 16) {
                throw length_error("sgcl::txt::decode: a text longer than a string can hold");
            }
            auto* tables = tables_of(from);
            return sgcl::detail::StringAccess::bounded<string>(bytes.size() * 3 + 16, [&](char* const start) {
                char* at = start;
                auto* p = reinterpret_cast<const uint8_t*>(bytes.data());
                size_t n = bytes.size();
                if (!tables) {
                    for (size_t i = 0; i < n; ++i) {
                        if (p[i] < 0x80) {
                            *at++ = char(p[i]);
                        } else {
                            if (offset + i < first_error) {
                                first_error = offset + i;
                            }
                            at += utf8::encode(utf8::replacement, at);
                        }
                    }
                    return size_t(at - start);
                }
                at = decode_multi(from, *tables, state, p, n, last, at, offset, first_error);
                return size_t(at - start);
            });
        }

        // The first byte of a multi byte encoding that decodes to U+FFFD, or
        // npos: decoded a piece at a time into a buffer on the stack, so
        // that the question allocates nothing however long the text is
        size_t first_multi_undecodable(const uint8_t* p, size_t n, encoding from) noexcept {
            auto* tables = tables_of(from);
            if (!tables) {
                for (size_t i = 0; i < n; ++i) {
                    if (p[i] >= 0x80) {
                        return i;
                    }
                }
                return npos;
            }
            constexpr size_t Piece = 256;
            char out[Piece * 3 + 16];
            MultiByteState state;
            uint64_t first_error = uint64_t(-1);
            size_t i = 0;
            do {
                size_t k = n - i < Piece ? n - i : Piece;
                decode_multi(from, *tables, state, p + i, k, i + k == n, out, i, first_error);
                if (first_error != uint64_t(-1)) {
                    return size_t(first_error);
                }
                i += k;
            } while (i < n);
            return npos;
        }
    }

    expected<string, decode_error> decode_multi_strict(span<const byte> bytes, encoding from) {
        MultiByteState state;
        uint64_t first_error = uint64_t(-1);
        auto text = decode_multibyte(bytes, from, state, true, 0, first_error);
        if (first_error != uint64_t(-1)) {
            return unexpected(decode_error(size_t(first_error), from));
        }
        return text;
    }
}

namespace sgcl::inline v1::txt {
    optional<encoding> encoding_from_name(string_view name) noexcept {
        for (auto& e : detail::EncodingAliases) {
            if (detail::same_name(name, e.name)) {
                // a multi byte encoding is known where its header is in
                // the program (sgcl/txt/encodings/)
                if (!has_tables(e.value)) {
                    return nullopt;
                }
                return e.value;
            }
        }
        return nullopt;
    }

    string decode(span<const byte> bytes, encoding from) {
        if (detail::multi_byte(from)) {
            detail::MultiByteState state;
            uint64_t first_error = uint64_t(-1);
            return detail::decode_multibyte(bytes, from, state, true, 0, first_error);
        }
        // Three bytes an input byte covers every encoding here: a byte of
        // a single byte encoding stands for a code point of the Basic
        // Multilingual Plane, a pair of UTF-16 units for one outside it,
        // and UTF-8 passes through as it is. Written through a pointer
        // rather than appended a character at a time, which costs ten
        // times as much, straight into the string's object for that bound
        // (make_bounded: a text that took less than half of it is copied
        // into an object of its size, the bound's given back)
        if (bytes.size() > string::max_size() / 3) {
            throw length_error("sgcl::txt::decode: a text longer than a string can hold");
        }
        return sgcl::detail::StringAccess::bounded<string>(bytes.size() * 3, [&](char* const start) {
        char* at = start;
        auto* p = bytes.data();
        size_t n = bytes.size();
        switch (from) {
            case encoding::utf8: {
                // a U+FFFD for each maximal subpart, as the WHATWG
                // decoder has it, where core's utf8::decode writes one a
                // byte (a decision of core's, kept there)
                std::string_view v(reinterpret_cast<const char*>(p), n);
                for (size_t i = 0; i < v.size();) {
                    auto [c, w] = utf8::decode(v, i);
                    if (c == utf8::replacement && w == 1) [[unlikely]] {
                        w = detail::utf8_subpart(v, i);
                    }
                    detail::put(at, c);
                    i += w;
                }
                break;
            }
            case encoding::utf16le:
            case encoding::utf16be: {
                bool big = from == encoding::utf16be;
                bool lead_at_end = false;
                for (size_t i = 0; i + 1 < n; i += 2) {
                    uint32_t u = detail::unit(p + i, 2, big);
                    if (u >= 0xD800 && u < 0xDC00 && i + 3 < n) {
                        uint32_t low = detail::unit(p + i + 2, 2, big);
                        if (low >= 0xDC00 && low < 0xE000) {
                            detail::put(at, char32_t(0x10000 + ((u - 0xD800) << 10) + (low - 0xDC00)));
                            i += 2;
                            continue;
                        }
                    }
                    // a lead surrogate with one byte after it: the one
                    // error at the end of the stream the WHATWG decoder
                    // gives for both, not one each (txt-unicode 17)
                    if (u >= 0xD800 && u < 0xDC00 && i + 3 == n) {
                        lead_at_end = true;
                        break;
                    }
                    detail::put(at, u >= 0xD800 && u < 0xE000 ? utf8::replacement : char32_t(u));
                }
                if (n % 2 || lead_at_end) {
                    detail::put(at, utf8::replacement);
                }
                break;
            }
            case encoding::utf32le:
            case encoding::utf32be: {
                bool big = from == encoding::utf32be;
                for (size_t i = 0; i + 3 < n; i += 4) {
                    uint32_t u = detail::unit(p + i, 4, big);
                    detail::put(at, utf8::valid(char32_t(u)) ? char32_t(u) : utf8::replacement);
                }
                if (n % 4) {
                    detail::put(at, utf8::replacement);
                }
                break;
            }
            case encoding::ascii:
                for (size_t i = 0; i < n; ++i) {
                    uint8_t b = uint8_t(p[i]);
                    detail::put(at, b < 0x80 ? char32_t(b) : utf8::replacement);
                }
                break;
            case encoding::latin1:
                for (size_t i = 0; i < n; ++i) {
                    detail::put(at, char32_t(uint8_t(p[i])));
                }
                break;
            default: {
                // Every encoding of the set writes ASCII as itself (the
                // generator asserts it), so a run of bytes under 128 is
                // already the UTF-8 it decodes to and is taken whole
                auto* table = detail::table_of(from).to_unicode;
                for (size_t i = 0; i < n;) {
                    size_t run = i;
                    while (run < n && uint8_t(p[run]) < 0x80) {
                        ++run;
                    }
                    if (run > i) {
                        sgcl::detail::copy_bytes(at, p + i, run - i);
                        at += run - i;
                        i = run;
                        continue;
                    }
                    detail::put(at, char32_t(table[uint8_t(p[i])]));
                    ++i;
                }
                break;
            }
        }
        return size_t(at - start);
        });
    }

    namespace detail {
        size_t first_undecodable(span<const byte> bytes, encoding from) noexcept {
            auto* p = bytes.data();
            size_t n = bytes.size();
            switch (from) {
                case encoding::utf8: {
                    std::string_view v(reinterpret_cast<const char*>(p), n);
                    for (size_t i = 0; i < v.size();) {
                        auto [c, w] = utf8::decode(v, i);
                        if (c == utf8::replacement && w == 1) {
                            return i;
                        }
                        i += w;
                    }
                    return npos;
                }
                case encoding::utf16le:
                case encoding::utf16be: {
                    bool big = from == encoding::utf16be;
                    for (size_t i = 0; i + 1 < n; i += 2) {
                        uint32_t u = unit(p + i, 2, big);
                        if (u >= 0xD800 && u < 0xDC00 && i + 3 < n) {
                            uint32_t low = unit(p + i + 2, 2, big);
                            if (low >= 0xDC00 && low < 0xE000) {
                                i += 2;
                                continue;
                            }
                        }
                        if (u >= 0xD800 && u < 0xE000) {
                            return i;
                        }
                    }
                    return n % 2 ? n - 1 : npos;
                }
                case encoding::utf32le:
                case encoding::utf32be: {
                    bool big = from == encoding::utf32be;
                    for (size_t i = 0; i + 3 < n; i += 4) {
                        if (!utf8::valid(char32_t(unit(p + i, 4, big)))) {
                            return i;
                        }
                    }
                    return n % 4 ? n - n % 4 : npos;
                }
                case encoding::ascii:
                    for (size_t i = 0; i < n; ++i) {
                        if (uint8_t(p[i]) >= 0x80) {
                            return i;
                        }
                    }
                    return npos;
                case encoding::latin1:
                    return npos;
                default: {
                    if (multi_byte(from)) {
                        return first_multi_undecodable(reinterpret_cast<const uint8_t*>(p), n, from);
                    }
                    auto* table = table_of(from).to_unicode;
                    for (size_t i = 0; i < n; ++i) {
                        if (char32_t(table[uint8_t(p[i])]) == utf8::replacement) {
                            return i;
                        }
                    }
                    return npos;
                }
            }
        }
    }

    vector<byte> encode(string_view text, encoding to) noexcept {
        vector<byte> out;
        auto v = text;
        if (detail::multi_byte(to)) {
            // four bytes a byte of text at the most: ISO-2022-JP's escape
            // and a byte for an ASCII letter between two kanji, a four
            // byte sequence of gb18030 for a three byte one of UTF-8
            out.resize(v.size() * 4 + 3);
            auto* start = reinterpret_cast<uint8_t*>(out.data());
            uint8_t* end;
            if (auto* tables = detail::tables_of(to)) {
                end = detail::encode_multi(to, *tables, v, start);
            } else {
                end = start;
                for (size_t i = 0; i < v.size();) {
                    if (uint8_t(v[i]) < 0x80) {
                        *end++ = uint8_t(v[i++]);
                    } else {
                        i += utf8::decode(v, i).second;
                        *end++ = '?';
                    }
                }
            }
            out.resize(size_t(end - start));
            _keep_tight(out);
            return out;
        }
        // UTF-8 is the text itself when the text is valid: the one pass
        // that asks is the only one, and the bytes are copied. An invalid
        // byte is a U+FFFD of three, so a text that is not valid goes
        // through the loop below with three bytes a byte.
        bool valid_utf8 = to == encoding::utf8 && utf8::valid(v);
        // Sized once and written through, as to_utf16 is. The room is
        // taken from the length of the text and not from counting its
        // code points, because counting is a pass of its own and costs
        // more than it saves: a code point is at least one byte here, so
        // it is at most one byte there in an encoding of one byte, two
        // in UTF-16 and four in UTF-32. What is not used is given back
        // at the end.
        out.resize(to == encoding::utf16le || to == encoding::utf16be ? v.size() * 2
                 : to == encoding::utf32le || to == encoding::utf32be ? v.size() * 4
                 : to == encoding::utf8 && !valid_utf8 ? v.size() * 3
                 : v.size());
        if (valid_utf8) {
            sgcl::detail::copy_bytes(out.data(), v.data(), v.size());
            return out;
        }
        auto* at = out.data();
        auto put = [&](uint32_t b) { *at++ = byte(uint8_t(b)); };
        auto unit16 = [&](uint32_t u, bool big) {
            put(big ? u >> 8 : u & 0xFF);
            put(big ? u & 0xFF : u >> 8);
        };
        for (size_t i = 0; i < v.size();) {
            auto [c, w] = utf8::decode(v, i);
            i += w;
            switch (to) {
                case encoding::utf8: {
                    char buf[utf8::max_width];
                    size_t k = utf8::encode(c, buf);
                    for (size_t j = 0; j < k; ++j) {
                        put(uint8_t(buf[j]));
                    }
                    break;
                }
                case encoding::utf16le:
                case encoding::utf16be: {
                    bool big = to == encoding::utf16be;
                    if (c < 0x10000) {
                        unit16(uint32_t(c), big);
                    } else {
                        uint32_t x = uint32_t(c) - 0x10000;
                        unit16(0xD800 + (x >> 10), big);
                        unit16(0xDC00 + (x & 0x3FF), big);
                    }
                    break;
                }
                case encoding::utf32le:
                case encoding::utf32be: {
                    bool big = to == encoding::utf32be;
                    for (int k = 0; k < 4; ++k) {
                        put((uint32_t(c) >> (8 * (big ? 3 - k : k))) & 0xFF);
                    }
                    break;
                }
                case encoding::ascii:
                    put(c < 0x80 ? uint32_t(c) : uint32_t('?'));
                    break;
                case encoding::latin1:
                    put(c < 0x100 ? uint32_t(c) : uint32_t('?'));
                    break;
                default: {
                    int b = c < 0x80 ? int(c) : detail::single_byte_of(c, to);
                    put(b >= 0 ? uint32_t(b) : uint32_t('?'));
                    break;
                }
            }
        }
        out.resize(size_t(at - out.data()));
        _keep_tight(out);
        return out;
    }
}

namespace sgcl::inline v1::txt {
    namespace detail {
        // A decoder's state (decoder::_s): the encoding, the multi byte
        // state, the bytes of a UTF character cut by the end of a piece,
        // and how many bytes the decoder has been given. Nothing managed.
        struct DecoderState {
            explicit DecoderState(encoding e) noexcept
            : from(e) {
            }

            void reset() noexcept {
                state = MultiByteState{};
                carried = 0;
                offset = 0;
            }

            // How many bytes at the end of a piece are a character not yet
            // whole: a UTF-8 sequence cut short, an odd byte or a high
            // surrogate of UTF-16, a unit of UTF-32 cut short
            size_t tail(const uint8_t* p, size_t n) const noexcept {
                switch (from) {
                case encoding::utf8:
                    for (size_t back = 1; back <= 4 && back <= n; ++back) {
                        uint8_t b = p[n - back];
                        if ((b & 0xC0) == 0x80) {
                            continue;                       // a continuation byte
                        }
                        size_t need = b >= 0xF0 && b <= 0xF4 ? 4 : b >= 0xE0 && b <= 0xEF ? 3 : b >= 0xC2 && b <= 0xDF ? 2 : 1;
                        return back < need ? back : 0;
                    }
                    return 0;
                case encoding::utf16le:
                case encoding::utf16be: {
                    size_t rest = n % 2;
                    if (n - rest >= 2) {
                        const uint8_t* u = p + n - rest - 2;
                        uint32_t unit = from == encoding::utf16be ? (uint32_t(u[0]) << 8 | u[1]) : (uint32_t(u[1]) << 8 | u[0]);
                        if (unit >= 0xD800 && unit < 0xDC00) {
                            rest += 2;                      // a high surrogate waits for its pair
                        }
                    }
                    return rest;
                }
                case encoding::utf32le:
                case encoding::utf32be:
                    return n % 4;
                default:
                    return 0;
                }
            }

            // The text of a piece; where `strict`, the stream offset of the
            // first byte that decodes to U+FFFD goes to first_error (a pass
            // of its own for the UTF and single byte encodings, asked only
            // then: a piece is decoded once otherwise)
            string piece(span<const byte> bytes, bool last, bool strict, uint64_t& first_error) {
                if (multi_byte(from)) {
                    auto text = decode_multibyte(bytes, from, state, last, offset, first_error);
                    offset += bytes.size();
                    return text;
                }
                // the bytes a piece before left, and this piece, as one
                const uint8_t* p = reinterpret_cast<const uint8_t*>(bytes.data());
                size_t n = bytes.size();
                vector<byte> joined;
                uint64_t base = offset - carried;
                if (carried) {
                    joined.resize(carried + n);
                    sgcl::detail::copy_bytes(joined.data(), carry, carried);
                    if (n) {
                        sgcl::detail::copy_bytes(joined.data() + carried, p, n);
                    }
                    p = reinterpret_cast<const uint8_t*>(joined.data());
                    n = joined.size();
                }
                offset += bytes.size();
                size_t rest = last ? 0 : tail(p, n);
                carried = uint8_t(rest);
                if (rest) {
                    sgcl::detail::copy_bytes(carry, p + n - rest, rest);
                }
                n -= rest;
                if (!n) {
                    return string();
                }
                span<const byte> whole = joined.size() ? span<const byte>(joined.data(), n) : bytes.first(n);
                if (strict) {
                    if (size_t at = first_undecodable(whole, from); at != npos && base + at < first_error) {
                        first_error = base + at;
                    }
                }
                return txt::decode(whole, from);
            }

            encoding from;
            MultiByteState state;
            uint8_t carry[4] = {};
            uint8_t carried = 0;
            uint64_t offset = 0;
        };
    }

    decoder::decoder(encoding from) noexcept
    : _s(make_tracked<detail::DecoderState>(from)) {
    }

    decoder::decoder(const decoder& other) noexcept {
        if (other._s) {
            _s = make_tracked<detail::DecoderState>(*other._s);
        }
    }

    decoder& decoder::operator=(const decoder& other) noexcept {
        if (!other._s) {
            _s = nullptr;
        } else if (_s) {
            *_s = *other._s;                       // a self-assignment copies the state onto itself
        } else {
            _s = make_tracked<detail::DecoderState>(*other._s);
        }
        return *this;
    }

    decoder& decoder::operator=(decoder&& other) noexcept {
        if (this != &other) {
            _s = std::move(other._s);
            other._s = nullptr;
        }
        return *this;
    }

    string decoder::decode(span<const byte> bytes) {
        if (!_s) {
            return string();                       // moved from: empty
        }
        uint64_t first_error = uint64_t(-1);
        return _s->piece(bytes, false, false, first_error);
    }

    expected<string, decode_error> decoder::decode(span<const byte> bytes, strict_t) {
        if (!_s) {
            return string();
        }
        detail::DecoderState before = *_s;
        uint64_t first_error = uint64_t(-1);
        auto text = _s->piece(bytes, false, true, first_error);
        if (first_error != uint64_t(-1)) {
            *_s = before;
            return unexpected(decode_error(size_t(first_error), _s->from));
        }
        return text;
    }

    string decoder::finish() noexcept {
        if (!_s) {
            return string();
        }
        uint64_t first_error = uint64_t(-1);
        auto text = _s->piece(span<const byte>(), true, false, first_error);
        _s->reset();
        return text;
    }

    expected<string, decode_error> decoder::finish(strict_t) noexcept {
        if (!_s) {
            return string();
        }
        uint64_t first_error = uint64_t(-1);
        auto text = _s->piece(span<const byte>(), true, true, first_error);
        _s->reset();
        if (first_error != uint64_t(-1)) {
            return unexpected(decode_error(size_t(first_error), _s->from));
        }
        return text;
    }

    encoding decoder::from() const noexcept {
        return _s ? _s->from : encoding::utf8;
    }

    size_t decoder::offset() const noexcept {
        return _s ? size_t(_s->offset) : 0;
    }
}
