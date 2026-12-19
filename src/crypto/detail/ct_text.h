//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The text forms of a secret in constant time (DESIGN 1484, the probe of
// DESIGN 1483, C2): base64 (RFC 4648 §4, and §5's URL alphabet), base32
// (§6) and hex (§8) decoded and encoded, and bech32's characters (BIP
// 173), with no table indexed by a
// character or a value and no branch on either. encoding's codecs read a
// table of 256 entries at each character and one of 64 or 32 at each
// value: an address a secret chooses, which a cache-line observer reads
// while a private key's PEM or OpenSSH file, an OpenPGP secret key's armor, an OTP
// secret or an age identity is loaded or written. Here each character's
// value is a sum of masks over the alphabet's ranges, each value's
// character a sum of masks over its steps (jose_text.h's base64url has
// the same form for JWK).
//
// What may choose a branch is what the text's structure makes public: a
// line ending (skipped where the lenient decoding skips it), the padding
// and where it stands, the length. Whether a character is in the alphabet
// is gathered into one flag and decided at the end, so that the time of a
// refusal does not say where the bad character was.
//
// The decodings accept and refuse exactly what encoding's codecs do
// (tests/crypto/ct_text.cpp holds them equal, input by input):
// base64_decode_lenient is base64::standard.lenient()'s decode_to,
// base64_decode_strict base64::standard's own (an OpenSSH private key
// file, DESIGN 1579; net's credentials and keys, DESIGN 1582),
// base64url_decode_strict base64::url's, base32_decode_lenient
// base32::standard.without_padding().lenient()'s of the text in upper
// case, base32_decode_strict base32::standard.without_padding()'s own, and
// hex_decode hex::decode. Base64 has a NEON road of 64 characters a step
// on arm64 (the lines of a PEM), hex one of 32; the character loops cost a
// few nanoseconds a character, which is what base32 and bech32 (an OTP
// secret, an age identity: tens of characters) and x86-64 take.
#pragma once

#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/detail/paths.h>
#include <sgcl/crypto/secure_zero.h>

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace sgcl::inline v1::crypto::detail::ct_text {
    // All ones when lo <= c <= hi, zero otherwise (c, lo and hi below 2^31:
    // neither difference wraps to a small number)
    SGCL_INLINE_HOT uint32_t in_range(uint32_t c, uint32_t lo, uint32_t hi) noexcept {
        return value_barrier((((c - lo) | (hi - c)) >> 31) - 1u);
    }

    // All ones when a == b (both below 2^31)
    SGCL_INLINE_HOT uint32_t equal_mask(uint32_t a, uint32_t b) noexcept {
        return value_barrier(0u - (((a ^ b) - 1u) >> 31));
    }

    // All ones when v >= n (both below 2^31)
    SGCL_INLINE_HOT uint32_t at_least(uint32_t v, uint32_t n) noexcept {
        return value_barrier(((v - n) >> 31) - 1u);
    }

    // --- base64, RFC 4648 §4 -------------------------------------------------

    // The two last characters of an alphabet: '+' and '/' of the standard
    // one (§4), '-' and '_' of the URL's (§5, Url true)
    template<bool Url>
    inline constexpr uint32_t Base64C62 = Url ? '-' : '+';
    template<bool Url>
    inline constexpr uint32_t Base64C63 = Url ? '_' : '/';

    // The value of a character of the alphabet; bad gets 1 for one outside
    // it
    template<bool Url = false>
    SGCL_INLINE_HOT uint32_t base64_value(uint32_t c, uint32_t& bad) noexcept {
        const uint32_t upper = in_range(c, 'A', 'Z');
        const uint32_t lower = in_range(c, 'a', 'z');
        const uint32_t digit = in_range(c, '0', '9');
        const uint32_t plus = equal_mask(c, Base64C62<Url>);
        const uint32_t slash = equal_mask(c, Base64C63<Url>);
        bad |= ~(upper | lower | digit | plus | slash) & 1u;
        return (upper & (c - 'A')) | (lower & (c - 'a' + 26)) | (digit & (c - '0' + 52)) | (plus & 62u) | (slash & 63u);
    }

    // The character of a value 0..63: 'A' + v moved on at 26, 52, 62 and
    // 63 (the sums modulo 256)
    template<bool Url = false>
    SGCL_INLINE_HOT char base64_char(uint32_t v) noexcept {
        uint32_t c = v + 'A';
        c += at_least(v, 26) & uint32_t('a' - 'A' - 26);
        c += at_least(v, 52) & uint32_t('0' - 'a' - 26 + 256);
        c += at_least(v, 62) & uint32_t(Base64C62<Url> - '0' - 10 + 256);
        c += at_least(v, 63) & uint32_t(Base64C63<Url> - Base64C62<Url> - 1);
        return static_cast<char>(c & 0xFF);
    }

#if defined(SGCL_CRYPTO_NEON)
    // NEON, the baseline of arm64 (no gate): the same sums of masks over
    // sixteen characters or values at once, a group of four in the four
    // registers vld4q_u8 deinterleaves into, so that 64 characters are 48
    // bytes and a PEM line one step. A vector compare chooses no branch and
    // reads no table; what a block chooses is only whether it holds a line
    // ending or the padding (the text's structure), which sends it to the
    // character loop

    // The values of 16 characters; bad gets all ones in a lane outside the
    // alphabet
    template<bool Url = false>
    SGCL_INLINE_HOT uint8x16_t base64_values16(uint8x16_t c, uint8x16_t& bad) noexcept {
        const uint8x16_t upper = vcleq_u8(vsubq_u8(c, vdupq_n_u8('A')), vdupq_n_u8(25));
        const uint8x16_t lower = vcleq_u8(vsubq_u8(c, vdupq_n_u8('a')), vdupq_n_u8(25));
        const uint8x16_t digit = vcleq_u8(vsubq_u8(c, vdupq_n_u8('0')), vdupq_n_u8(9));
        const uint8x16_t plus = vceqq_u8(c, vdupq_n_u8(uint8_t(Base64C62<Url>)));
        const uint8x16_t slash = vceqq_u8(c, vdupq_n_u8(uint8_t(Base64C63<Url>)));
        bad = vornq_u8(bad, vorrq_u8(vorrq_u8(upper, lower), vorrq_u8(digit, vorrq_u8(plus, slash))));
        // 'A' - 65 = 0, 'a' - 71 = 26, '0' + 4 = 52, the 62nd and 63rd by
        // their distance from 62 and 63 ('+' + 19, '/' + 16; '-' + 17, '_' - 32);
        // the classes are disjoint, so each select takes at most one
        uint8x16_t off = vandq_u8(slash, vdupq_n_u8(uint8_t(63 - Base64C63<Url>)));
        off = vbslq_u8(plus, vdupq_n_u8(uint8_t(62 - Base64C62<Url>)), off);
        off = vbslq_u8(digit, vdupq_n_u8(4), off);
        off = vbslq_u8(lower, vdupq_n_u8(uint8_t(-71)), off);
        off = vbslq_u8(upper, vdupq_n_u8(uint8_t(-65)), off);
        return vaddq_u8(c, off);
    }

    // The characters of 16 values 0..63, as base64_char steps
    template<bool Url = false>
    SGCL_INLINE_HOT uint8x16_t base64_chars16(uint8x16_t v) noexcept {
        uint8x16_t c = vaddq_u8(v, vdupq_n_u8('A'));
        c = vaddq_u8(c, vandq_u8(vcgeq_u8(v, vdupq_n_u8(26)), vdupq_n_u8(uint8_t('a' - 'A' - 26))));
        c = vaddq_u8(c, vandq_u8(vcgeq_u8(v, vdupq_n_u8(52)), vdupq_n_u8(uint8_t('0' - 'a' - 26))));
        c = vaddq_u8(c, vandq_u8(vcgeq_u8(v, vdupq_n_u8(62)), vdupq_n_u8(uint8_t(Base64C62<Url> - '0' - 10))));
        c = vaddq_u8(c, vandq_u8(vcgeq_u8(v, vdupq_n_u8(63)), vdupq_n_u8(uint8_t(Base64C63<Url> - Base64C62<Url> - 1))));
        return c;
    }

    // 48 bytes at in into 64 characters at o
    template<bool Url = false>
    SGCL_INLINE_HOT void base64_encode48(const unsigned char* in, char* o) noexcept {
        const uint8x16x3_t t = vld3q_u8(in);
        const uint8x16_t m6 = vdupq_n_u8(0x3f);
        uint8x16x4_t r;
        r.val[0] = base64_chars16<Url>(vshrq_n_u8(t.val[0], 2));
        r.val[1] = base64_chars16<Url>(vandq_u8(vorrq_u8(vshlq_n_u8(t.val[0], 4), vshrq_n_u8(t.val[1], 4)), m6));
        r.val[2] = base64_chars16<Url>(vandq_u8(vorrq_u8(vshlq_n_u8(t.val[1], 2), vshrq_n_u8(t.val[2], 6)), m6));
        r.val[3] = base64_chars16<Url>(vandq_u8(t.val[2], m6));
        vst4q_u8(reinterpret_cast<uint8_t*>(o), r);
    }

    // The 48 bytes of 64 characters loaded by vld4q_u8, none a line ending
    // or the padding, at o
    template<bool Url = false>
    SGCL_INLINE_HOT uint8x16x3_t base64_bytes64(const uint8x16x4_t& t, uint8x16_t& bad) noexcept {
        const uint8x16_t a = base64_values16<Url>(t.val[0], bad);
        const uint8x16_t b = base64_values16<Url>(t.val[1], bad);
        const uint8x16_t c = base64_values16<Url>(t.val[2], bad);
        const uint8x16_t d = base64_values16<Url>(t.val[3], bad);
        uint8x16x3_t r;
        r.val[0] = vorrq_u8(vshlq_n_u8(a, 2), vshrq_n_u8(b, 4));
        r.val[1] = vorrq_u8(vshlq_n_u8(b, 4), vshrq_n_u8(c, 2));
        r.val[2] = vorrq_u8(vshlq_n_u8(c, 6), d);
        return r;
    }

    template<bool Url = false>
    SGCL_INLINE_HOT void base64_decode64(const uint8x16x4_t& t, unsigned char* o, uint8x16_t& bad) noexcept {
        vst3q_u8(o, base64_bytes64<Url>(t, bad));
    }

    // The lanes' numbers, 0 to 15: a lane chosen by a public place
    alignas(16) inline constexpr uint8_t Base64Lanes[16] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};

    // 64 characters at p into 48 bytes at o, false (nothing written) when
    // the block holds a line ending or the padding
    template<bool Url = false>
    SGCL_INLINE_HOT bool base64_block64(const char* p, unsigned char* o, uint8x16_t& bad) noexcept {
        const uint8x16x4_t t = vld4q_u8(reinterpret_cast<const uint8_t*>(p));
        uint8x16_t structure = vdupq_n_u8(0);
        for (int k = 0; k < 4; ++k) {
            structure = vorrq_u8(structure, vceqq_u8(t.val[k], vdupq_n_u8('\n')));
            structure = vorrq_u8(structure, vceqq_u8(t.val[k], vdupq_n_u8('\r')));
            structure = vorrq_u8(structure, vceqq_u8(t.val[k], vdupq_n_u8('=')));
        }
        if (vmaxvq_u8(structure) != 0) {   // the text's structure: public
            return false;
        }
        base64_decode64<Url>(t, o, bad);
        return true;
    }

    // What base64_run took: characters read, bytes written
    struct Base64Run {
        size_t chars = 0;
        size_t bytes = 0;
    };

    // The whole groups of the first m = min(r, 64) characters at p (r the
    // characters left in the text; or of a block that held a line ending or
    // the padding) up to the first line ending or padding, through one block
    // of a copy filled with 'A' (value 0), and the padded last group with
    // them where the text ends with it inside the block: the characters
    // taken, their bytes at o. The first line ending or padding is found in
    // the copy by vector compares, and whether the rest is the padding the
    // group's place asks for by the characters' equality to '=' (the text's
    // structure, public, as the character loop reads it); the lanes from
    // the last whole group or the first '=' on are set to 'A' again, so the
    // padded group decodes in the same step, its byte count from the
    // padding's place. Strict, the bits past the data are the byte after
    // the last one written (zero for 'A' lanes), gathered into bad by a
    // mask, never a branch. The copy is zeroed after
    template<bool Strict, bool Url = false>
    SGCL_INLINE_HOT Base64Run base64_run(const char* p, size_t r, unsigned char* o, uint8x16_t& bad) noexcept {
        const size_t m = r < 64 ? r : 64;
        struct Block {
            alignas(16) char in[64];
            alignas(16) unsigned char bytes[48];
        } b;
        std::memset(b.in, 'A', sizeof b.in);
        sgcl::detail::copy_bytes(b.in, p, m);
        size_t first = m;
        for (size_t k = 0; k < 64; k += 16) {
            const uint8x16_t c = vld1q_u8(reinterpret_cast<const uint8_t*>(b.in + k));
            const uint8x16_t s = vorrq_u8(vorrq_u8(vceqq_u8(c, vdupq_n_u8('\n')), vceqq_u8(c, vdupq_n_u8('\r'))), vceqq_u8(c, vdupq_n_u8('=')));
            // four bits a lane, the lanes in order
            const uint64_t lanes = vget_lane_u64(vreinterpret_u64_u8(vshrn_n_u16(vreinterpretq_u16_u8(s), 4)), 0);
            if (lanes != 0) {   // the text's structure: public
                const size_t at = k + size_t(__builtin_ctzll(lanes)) / 4;
                first = at < m ? at : m;
                break;
            }
        }
        // the text ends with the padding its last group's place asks for:
        // two or three characters of data, then two or one '=' to the end
        size_t data = first;
        bool padded = false;
        if (r == m && first < m && first % 4 >= 2 && m - first == 4 - first % 4) {   // the structure: public
            padded = b.in[first] == '=' && (m - first == 1 || b.in[first + 1] == '=');
        }
        if (!padded) {
            data = first & ~size_t(3);
        }
        Base64Run took;
        if (padded) {
            // the '=' lanes read as 'A' in the registers (the copy is not
            // written again, so the load waits on no store of the fill)
            uint8x16x4_t t = vld4q_u8(reinterpret_cast<const uint8_t*>(b.in));
            for (int k = 0; k < 4; ++k) {
                t.val[k] = vbslq_u8(vceqq_u8(t.val[k], vdupq_n_u8('=')), vdupq_n_u8('A'), t.val[k]);
            }
            const uint8x16x3_t r = base64_bytes64<Url>(t, bad);
            vst3q_u8(b.bytes, r);
            took.chars = m;
            took.bytes = data / 4 * 3 + data % 4 - 1;
            if constexpr (Strict) {
                // the byte after the data holds the last character's bits past
                // it, and 'A' lanes after them: not zero exactly when they are.
                // It is byte took.bytes of the output, lane took.bytes / 3 of
                // register took.bytes % 3 (the place public), taken by a lane mask
                const size_t j = took.bytes;
                const uint8x16_t lane = vceqq_u8(vld1q_u8(Base64Lanes), vdupq_n_u8(uint8_t(j / 3)));
                const uint8x16_t v = j % 3 == 0 ? r.val[0] : j % 3 == 1 ? r.val[1] : r.val[2];
                bad = vorrq_u8(bad, vandq_u8(lane, v));
            }
            sgcl::detail::copy_bytes(o, b.bytes, took.bytes);
        } else if (data != 0) {
            sgcl::detail::fill_bytes(b.in + data, 'A', sizeof b.in - data);
            base64_decode64<Url>(vld4q_u8(reinterpret_cast<const uint8_t*>(b.in)), b.bytes, bad);
            took.chars = data;
            took.bytes = data / 4 * 3;
            sgcl::detail::copy_bytes(o, b.bytes, took.bytes);
        }
        secure_zero(&b, sizeof b);
        return took;
    }
#endif

    // The characters of n bytes with the padding: 4 * ceil(n / 3) of them
    // at out
    template<bool Url = false>
    inline size_t base64_encode(const unsigned char* in, size_t n, char* out) noexcept {
        char* o = out;
        size_t i = 0;
#if defined(SGCL_CRYPTO_NEON)
        for (; i + 48 <= n; i += 48) {
            base64_encode48<Url>(in + i, o);
            o += 64;
        }
        // the whole groups of the rest through one block of a copy filled
        // with zeros, the copy and its characters zeroed after
        if (const size_t whole = (n - i) / 3 * 3; whole != 0) {
            alignas(16) unsigned char rest[48] = {};
            alignas(16) char chars[64];
            sgcl::detail::copy_bytes(rest, in + i, whole);
            base64_encode48<Url>(rest, chars);
            sgcl::detail::copy_bytes(o, chars, whole / 3 * 4);
            secure_zero(rest, sizeof rest);
            secure_zero(chars, sizeof chars);
            i += whole;
            o += whole / 3 * 4;
        }
#endif
        for (; i + 3 <= n; i += 3) {
            const uint32_t v = uint32_t(in[i]) << 16 | uint32_t(in[i + 1]) << 8 | in[i + 2];
            o[0] = base64_char<Url>(v >> 18);
            o[1] = base64_char<Url>(v >> 12 & 63);
            o[2] = base64_char<Url>(v >> 6 & 63);
            o[3] = base64_char<Url>(v & 63);
            o += 4;
        }
        if (const size_t rest = n - i; rest != 0) {
            const uint32_t v = uint32_t(in[i]) << 16 | (rest == 2 ? uint32_t(in[i + 1]) << 8 : 0u);
            o[0] = base64_char<Url>(v >> 18);
            o[1] = base64_char<Url>(v >> 12 & 63);
            o[2] = rest == 2 ? base64_char<Url>(v >> 6 & 63) : '=';
            o[3] = '=';
            o += 4;
        }
        return size_t(o - out);
    }

    // The bytes of a padded base64 text, as base64::standard.lenient()
    // decodes it (Strict false): '\r' and '\n' skipped anywhere, the bits
    // past the data in the last character taken; refused (false) for a
    // character outside the alphabet, padding where a group cannot end,
    // anything but padding inside it, anything after it, and a text that
    // ends inside a group or its padding. Strict, as base64::standard
    // decodes it: a line ending is a character outside the alphabet, and
    // bits past the data in the last character before the padding (RFC 4648
    // §3.5) are refused too, gathered into the flag by a mask. out holds
    // ceil(n / 4) * 3 bytes; *written is what was decoded (on a refusal, a
    // part of it, which the caller drops)
    template<bool Strict, bool Url = false>
    inline bool base64_decode_padded(const char* text, size_t n, unsigned char* out, size_t* written) noexcept {
        unsigned char* o = out;
        uint32_t acc = 0, bad = 0;
        unsigned count = 0, pads = 0;
        bool done = false;
#if defined(SGCL_CRYPTO_NEON)
        uint8x16_t bad16 = vdupq_n_u8(0);
#endif
        for (size_t i = 0; i < n; ++i) {
#if defined(SGCL_CRYPTO_NEON)
            // whole groups of four at a group's start, 64 characters a step
            if (count == 0 && pads == 0 && !done && n - i >= 4) {   // fewer than four go to the character loop
                while (i + 64 <= n && base64_block64<Url>(text + i, o, bad16)) {
                    i += 64;
                    o += 48;
                }
                // the groups before the next line ending or padding, and the
                // padded last group where the text ends with it
                const Base64Run took = base64_run<Strict, Url>(text + i, n - i, o, bad16);
                i += took.chars;
                o += took.bytes;
                if (i == n) {
                    break;
                }
            }
#endif
            const uint32_t c = uint8_t(text[i]);
            if (c == '\r' || c == '\n') {   // the lines: public
                if constexpr (Strict) {
                    bad = 1;
                    break;
                }
                continue;
            }
            if (done) {   // after the padding
                bad = 1;
                break;
            }
            if (pads != 0) {
                if (c != '=') {
                    bad = 1;
                    break;
                }
                done = count + ++pads == 4;
                continue;
            }
            if (c == '=') {   // the padding, where the data's length puts it
                if (count < 2) {
                    bad = 1;
                    break;
                }
                if constexpr (Strict) {
                    // the bits past the data: 4 of 12 after two characters,
                    // 2 of 18 after three (count is the structure's); a
                    // value under 2^31 is not zero exactly when its
                    // negation has the top bit
                    const uint32_t tail = acc & (count == 2 ? 0xFu : 0x3u);
                    bad |= (0u - tail) >> 31;
                }
                o[0] = uint8_t(acc >> (6 * count - 8));
                if (count == 3) {
                    o[1] = uint8_t(acc >> 2);
                }
                o += count - 1;
                pads = 1;
                done = count == 3;
                continue;
            }
            acc = acc << 6 | base64_value<Url>(c, bad);
            if (++count == 4) {
                o[0] = uint8_t(acc >> 16);
                o[1] = uint8_t(acc >> 8);
                o[2] = uint8_t(acc);
                o += 3;
                acc = 0;
                count = 0;
            }
        }
        if (!done && (count != 0 || pads != 0)) {
            bad = 1;
        }
#if defined(SGCL_CRYPTO_NEON)
        bad |= uint32_t(vmaxvq_u8(bad16) != 0);
#endif
        secure_zero(&acc, sizeof acc);
        *written = size_t(o - out);
        return bad == 0;
    }

    // base64::standard.lenient()'s decoding (a PEM's lines)
    inline bool base64_decode_lenient(const char* text, size_t n, unsigned char* out, size_t* written) noexcept {
        return base64_decode_padded<false>(text, n, out, written);
    }

    // base64::standard's own, strict decoding (an OpenSSH key file's text
    // once its spaces and line ends are taken out, as net/ssh reads it)
    inline bool base64_decode_strict(const char* text, size_t n, unsigned char* out, size_t* written) noexcept {
        return base64_decode_padded<true>(text, n, out, written);
    }

    // base64::url's own, strict decoding (RFC 4648 §5 with the padding: an
    // ACME external account's MAC key as some CAs print it)
    inline bool base64url_decode_strict(const char* text, size_t n, unsigned char* out, size_t* written) noexcept {
        return base64_decode_padded<true, true>(text, n, out, written);
    }

    // --- base32, RFC 4648 §6-------------------------------------------------

    // The value of a character of the standard alphabet in either case (an
    // OTP secret is written in both); bad gets 1 for one outside it
    SGCL_INLINE_HOT uint32_t base32_value(uint32_t c, uint32_t& bad) noexcept {
        const uint32_t upper = in_range(c, 'A', 'Z');
        const uint32_t lower = in_range(c, 'a', 'z');
        const uint32_t digit = in_range(c, '2', '7');
        bad |= ~(upper | lower | digit) & 1u;
        return (upper & (c - 'A')) | (lower & (c - 'a')) | (digit & (c - '2' + 26));
    }

    // The character of a value 0..31: 'A' + v, '2' + v - 26 from 26 on
    SGCL_INLINE_HOT char base32_char(uint32_t v) noexcept {
        uint32_t c = v + 'A';
        c += at_least(v, 26) & uint32_t('2' - 'A' - 26 + 256);
        return static_cast<char>(c & 0xFF);
    }

    // The characters of n bytes without the padding: ceil(8 n / 5) of them
    inline size_t base32_encode(const unsigned char* in, size_t n, char* out) noexcept {
        char* o = out;
        uint64_t acc = 0;
        unsigned bits = 0;
        for (size_t i = 0; i < n; ++i) {
            acc = acc << 8 | in[i];
            bits += 8;
            while (bits >= 5) {
                bits -= 5;
                *o++ = base32_char(uint32_t(acc >> bits) & 31);
            }
        }
        if (bits != 0) {
            *o++ = base32_char(uint32_t(acc << (5 - bits)) & 31);
        }
        secure_zero(&acc, sizeof acc);
        return size_t(o - out);
    }

    // The bytes of a base32 text without padding, as
    // base32::standard.without_padding().lenient() decodes the text in
    // upper case: '\r' and '\n' skipped, the bits past the data taken;
    // refused (false) for a character outside the alphabet ('=' included)
    // and a last group of 1, 3 or 6 characters. out holds
    // n / 8 * 5 + n % 8 * 5 / 8 bytes
    inline bool base32_decode_lenient(const char* text, size_t n, unsigned char* out, size_t* written) noexcept {
        unsigned char* o = out;
        uint64_t acc = 0;
        uint32_t bad = 0;
        unsigned count = 0;
        for (size_t i = 0; i < n; ++i) {
            const uint32_t c = uint8_t(text[i]);
            if (c == '\r' || c == '\n') {   // the lines: public
                continue;
            }
            acc = acc << 5 | base32_value(c, bad);
            if (++count == 8) {
                for (int k = 0; k < 5; ++k) {
                    o[k] = uint8_t(acc >> (32 - 8 * k));
                }
                o += 5;
                acc = 0;
                count = 0;
            }
        }
        // a last group's length is the text's: 2, 4, 5 or 7 characters end
        // a byte of their own
        if (count == 1 || count == 3 || count == 6) {
            bad = 1;
        } else if (count != 0) {
            const unsigned bytes = count * 5 / 8;
            for (unsigned k = 0; k < bytes; ++k) {
                o[k] = uint8_t(acc >> (5 * count - 8 * (k + 1)));
            }
            o += bytes;
        }
        secure_zero(&acc, sizeof acc);
        *written = size_t(o - out);
        return bad == 0;
    }

    // The value of a character of the standard alphabet in upper case
    // alone, as base32::standard reads it; bad gets 1 for one outside it
    SGCL_INLINE_HOT uint32_t base32_upper_value(uint32_t c, uint32_t& bad) noexcept {
        const uint32_t upper = in_range(c, 'A', 'Z');
        const uint32_t digit = in_range(c, '2', '7');
        bad |= ~(upper | digit) & 1u;
        return (upper & (c - 'A')) | (digit & (c - '2' + 26));
    }

    // The bytes of a base32 text without padding, as
    // base32::standard.without_padding() decodes it, strictly (an NKEY
    // seed): upper case alone, a line ending or '=' a character outside
    // the alphabet, a last group of 1, 3 or 6 characters refused and so
    // are bits past the data in the last character (RFC 4648 §3.5),
    // gathered into the flag by a mask. out holds n / 8 * 5 + n % 8 * 5 / 8
    // bytes
    inline bool base32_decode_strict(const char* text, size_t n, unsigned char* out, size_t* written) noexcept {
        unsigned char* o = out;
        uint64_t acc = 0;
        uint32_t bad = 0;
        unsigned count = 0;
        for (size_t i = 0; i < n; ++i) {
            acc = acc << 5 | base32_upper_value(uint8_t(text[i]), bad);
            if (++count == 8) {
                for (int k = 0; k < 5; ++k) {
                    o[k] = uint8_t(acc >> (32 - 8 * k));
                }
                o += 5;
                acc = 0;
                count = 0;
            }
        }
        // a last group's length is the text's
        if (count == 1 || count == 3 || count == 6) {
            bad = 1;
        } else if (count != 0) {
            const unsigned bytes = count * 5 / 8;
            for (unsigned k = 0; k < bytes; ++k) {
                o[k] = uint8_t(acc >> (5 * count - 8 * (k + 1)));
            }
            o += bytes;
            // the bits past the data: fewer than 8, a value under 2^31 not
            // zero exactly when its negation has the top bit
            const uint32_t tail = uint32_t(acc) & ((1u << (5 * count - 8 * bytes)) - 1u);
            bad |= (0u - tail) >> 31;
        }
        secure_zero(&acc, sizeof acc);
        *written = size_t(o - out);
        return bad == 0;
    }

    // --- hex, RFC 4648 §8 ---------------------------------------------------

    // The lower-case character of a value 0..15: '0' + v, 'a' + v - 10
    // from 10 on
    SGCL_INLINE_HOT char hex_char(uint32_t v) noexcept {
        uint32_t c = v + '0';
        c += at_least(v, 10) & uint32_t('a' - '0' - 10);
        return static_cast<char>(c);
    }

    // The value of a digit of either case; bad gets 1 for one that is not
    // a digit
    SGCL_INLINE_HOT uint32_t hex_value(uint32_t c, uint32_t& bad) noexcept {
        const uint32_t digit = in_range(c, '0', '9');
        const uint32_t lower = in_range(c, 'a', 'f');
        const uint32_t upper = in_range(c, 'A', 'F');
        bad |= ~(digit | lower | upper) & 1u;
        return (digit & (c - '0')) | (lower & (c - 'a' + 10)) | (upper & (c - 'A' + 10));
    }

#if defined(SGCL_CRYPTO_NEON)
    // NEON: the same sums of masks over sixteen values or characters at
    // once, vld2q_u8 and vst2q_u8 parting and joining a byte's two digits;
    // no table, no branch on a digit

    // The lower-case characters of 16 values 0..15
    SGCL_INLINE_HOT uint8x16_t hex_chars16(uint8x16_t v) noexcept {
        const uint8x16_t letter = vcgeq_u8(v, vdupq_n_u8(10));
        return vaddq_u8(vaddq_u8(v, vdupq_n_u8('0')), vandq_u8(letter, vdupq_n_u8(uint8_t('a' - '0' - 10))));
    }

    // The values of 16 digits of either case; bad gets all ones in a lane
    // that is not a digit
    SGCL_INLINE_HOT uint8x16_t hex_values16(uint8x16_t c, uint8x16_t& bad) noexcept {
        const uint8x16_t digit = vcleq_u8(vsubq_u8(c, vdupq_n_u8('0')), vdupq_n_u8(9));
        // 'A'..'F' and 'a'..'f' are one range once the case bit is set
        const uint8x16_t folded = vorrq_u8(c, vdupq_n_u8(0x20));
        const uint8x16_t letter = vcleq_u8(vsubq_u8(folded, vdupq_n_u8('a')), vdupq_n_u8(5));
        bad = vorrq_u8(bad, vmvnq_u8(vorrq_u8(digit, letter)));
        return vorrq_u8(vandq_u8(digit, vsubq_u8(c, vdupq_n_u8('0'))), vandq_u8(letter, vsubq_u8(folded, vdupq_n_u8('a' - 10))));
    }
#endif

    // The 2 n lower-case digits of n bytes at out, as hex::encode writes
    // them
    inline void hex_encode(const unsigned char* in, size_t n, char* out) noexcept {
        size_t i = 0;
#if defined(SGCL_CRYPTO_NEON)
        for (; i + 16 <= n; i += 16) {
            const uint8x16_t b = vld1q_u8(in + i);
            uint8x16x2_t r;
            r.val[0] = hex_chars16(vshrq_n_u8(b, 4));
            r.val[1] = hex_chars16(vandq_u8(b, vdupq_n_u8(15)));
            vst2q_u8(reinterpret_cast<uint8_t*>(out + 2 * i), r);
        }
        // the rest through one block of a copy filled with zeros, the copy
        // and its characters zeroed after
        if (const size_t rest = n - i; rest != 0) {
            struct Block {
                alignas(16) unsigned char in[16];
                alignas(16) char chars[32];
            } b;
            std::memset(b.in, 0, sizeof b.in);
            sgcl::detail::copy_bytes(b.in, in + i, rest);
            const uint8x16_t v = vld1q_u8(b.in);
            uint8x16x2_t r;
            r.val[0] = hex_chars16(vshrq_n_u8(v, 4));
            r.val[1] = hex_chars16(vandq_u8(v, vdupq_n_u8(15)));
            vst2q_u8(reinterpret_cast<uint8_t*>(b.chars), r);
            sgcl::detail::copy_bytes(out + 2 * i, b.chars, 2 * rest);
            secure_zero(&b, sizeof b);
            i = n;
        }
#endif
        for (; i < n; ++i) {
            out[2 * i] = hex_char(uint32_t(in[i]) >> 4);
            out[2 * i + 1] = hex_char(uint32_t(in[i]) & 15);
        }
    }

    // The bytes of a hex text, as hex::decode reads it: digits of either
    // case, refused (false) for an odd length (the text's structure) or a
    // character that is not a digit, a line ending included. out holds
    // n / 2 bytes
    inline bool hex_decode(const char* text, size_t n, unsigned char* out, size_t* written) noexcept {
        uint32_t bad = uint32_t(n & 1);
        const size_t m = n / 2;
        size_t i = 0;
#if defined(SGCL_CRYPTO_NEON)
        uint8x16_t bad16 = vdupq_n_u8(0);
        for (; i + 16 <= m; i += 16) {
            const uint8x16x2_t t = vld2q_u8(reinterpret_cast<const uint8_t*>(text + 2 * i));
            const uint8x16_t hi = hex_values16(t.val[0], bad16);
            const uint8x16_t lo = hex_values16(t.val[1], bad16);
            vst1q_u8(out + i, vorrq_u8(vshlq_n_u8(hi, 4), lo));
        }
        // the rest's whole pairs through one block of a copy filled with
        // '0', the copy and its bytes zeroed after
        if (const size_t rest = m - i; rest != 0) {
            struct Block {
                alignas(16) char in[32];
                alignas(16) unsigned char bytes[16];
            } b;
            std::memset(b.in, '0', sizeof b.in);
            sgcl::detail::copy_bytes(b.in, text + 2 * i, 2 * rest);
            const uint8x16x2_t t = vld2q_u8(reinterpret_cast<const uint8_t*>(b.in));
            const uint8x16_t hi = hex_values16(t.val[0], bad16);
            const uint8x16_t lo = hex_values16(t.val[1], bad16);
            vst1q_u8(b.bytes, vorrq_u8(vshlq_n_u8(hi, 4), lo));
            sgcl::detail::copy_bytes(out + i, b.bytes, rest);
            secure_zero(&b, sizeof b);
            i = m;
        }
        bad |= uint32_t(vmaxvq_u8(bad16) != 0);
#endif
        for (; i < m; ++i) {
            const uint32_t hi = hex_value(uint8_t(text[2 * i]), bad);
            const uint32_t lo = hex_value(uint8_t(text[2 * i + 1]), bad);
            out[i] = uint8_t(hi << 4 | lo);
        }
        if (n & 1) {   // the length: public
            (void)hex_value(uint8_t(text[n - 1]), bad);
        }
        *written = bad == 0 ? m : 0;
        return bad == 0;
    }

    // --- bech32, BIP 173 ---------------------------------------------------

    inline constexpr char bech32_alphabet[] = "qpzry9x8gf2tvdw0s3jn54khce6mua7l";

    // The value of a lower-case character of bech32's alphabet, by a scan
    // of all 32 entries that chooses by masks (std::strchr stops at the
    // value's place); bad gets 1 for one outside it
    SGCL_INLINE_HOT uint32_t bech32_value(uint32_t c, uint32_t& bad) noexcept {
        uint32_t v = 0, found = 0;
        for (uint32_t i = 0; i < 32; ++i) {
            const uint32_t m = equal_mask(c, uint8_t(bech32_alphabet[i]));
            v |= m & i;
            found |= m;
        }
        bad |= ~found & 1u;
        return v;
    }

    // The character of a value 0..31, by the same scan
    SGCL_INLINE_HOT char bech32_char(uint32_t v) noexcept {
        uint32_t c = 0;
        for (uint32_t i = 0; i < 32; ++i) {
            c |= equal_mask(v, i) & uint8_t(bech32_alphabet[i]);
        }
        return static_cast<char>(c);
    }
}
