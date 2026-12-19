//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/detail/jose_text.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/detail/jose_text.h>
#include <sgcl/crypto/detail/paths.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/encoding/detail/text_scan.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::crypto::detail {
#if SGCL_CRYPTO_NEON
    namespace {
        // b64url_char on sixteen values at once: 'A' + v moved on at 26,
        // 52, 62 and 63 by masks from comparisons (no table, no branch)
        SGCL_INLINE_HOT uint8x16_t b64url_chars(uint8x16_t v) noexcept {
            uint8x16_t c = vaddq_u8(v, vdupq_n_u8('A'));
            c = vaddq_u8(c, vandq_u8(vcgeq_u8(v, vdupq_n_u8(26)), vdupq_n_u8(uint8_t('a' - 'A' - 26))));
            c = vaddq_u8(c, vandq_u8(vcgeq_u8(v, vdupq_n_u8(52)), vdupq_n_u8(uint8_t('0' - 'a' - 26 + 256))));
            c = vaddq_u8(c, vandq_u8(vcgeq_u8(v, vdupq_n_u8(62)), vdupq_n_u8(uint8_t('-' - '0' - 10 + 256))));
            return vaddq_u8(c, vandq_u8(vcgeq_u8(v, vdupq_n_u8(63)), vdupq_n_u8(uint8_t('_' - '-' - 1))));
        }

        // b64url_value on sixteen characters: the value, and in bad all
        // ones in the lanes that are not of the alphabet
        SGCL_INLINE_HOT uint8x16_t b64url_values(uint8x16_t c, uint8x16_t& bad) noexcept {
            const uint8x16_t upper = vcltq_u8(vsubq_u8(c, vdupq_n_u8('A')), vdupq_n_u8(26));
            const uint8x16_t lower = vcltq_u8(vsubq_u8(c, vdupq_n_u8('a')), vdupq_n_u8(26));
            const uint8x16_t digit = vcltq_u8(vsubq_u8(c, vdupq_n_u8('0')), vdupq_n_u8(10));
            const uint8x16_t minus = vceqq_u8(c, vdupq_n_u8('-'));
            const uint8x16_t under = vceqq_u8(c, vdupq_n_u8('_'));
            uint8x16_t v = vandq_u8(upper, vsubq_u8(c, vdupq_n_u8('A')));
            v = vorrq_u8(v, vandq_u8(lower, vsubq_u8(c, vdupq_n_u8('a' - 26))));
            v = vorrq_u8(v, vandq_u8(digit, vaddq_u8(c, vdupq_n_u8(uint8_t(52 - '0')))));
            v = vorrq_u8(v, vandq_u8(minus, vdupq_n_u8(62)));
            v = vorrq_u8(v, vandq_u8(under, vdupq_n_u8(63)));
            bad = vorrq_u8(bad, vmvnq_u8(vorrq_u8(vorrq_u8(upper, lower), vorrq_u8(digit, vorrq_u8(minus, under)))));
            return v;
        }
    }
#endif

    void b64url_encode(char* out, const unsigned char* in, size_t n) noexcept {
        size_t i = 0;
#if SGCL_CRYPTO_NEON
        // 48 bytes to 64 characters a step: the bytes taken apart in threes
        // (LD3), the four 6-bit fields of each three, the characters put
        // back in fours (ST4)
        for (; i + 48 <= n; i += 48) {
            const uint8x16x3_t b = vld3q_u8(in + i);
            uint8x16x4_t c;
            c.val[0] = b64url_chars(vshrq_n_u8(b.val[0], 2));
            c.val[1] = b64url_chars(vorrq_u8(vshlq_n_u8(vandq_u8(b.val[0], vdupq_n_u8(3)), 4), vshrq_n_u8(b.val[1], 4)));
            c.val[2] = b64url_chars(vorrq_u8(vshlq_n_u8(vandq_u8(b.val[1], vdupq_n_u8(15)), 2), vshrq_n_u8(b.val[2], 6)));
            c.val[3] = b64url_chars(vandq_u8(b.val[2], vdupq_n_u8(63)));
            vst4q_u8(reinterpret_cast<uint8_t*>(out), c);
            out += 64;
        }
        // 24 bytes to 32 characters (a P-256 coordinate's 32 bytes, a tag's 16 go here)
        if (i + 24 <= n) {
            const uint8x8x3_t b = vld3_u8(in + i);
            const uint8x16_t v01 = vcombine_u8(vshr_n_u8(b.val[0], 2), vorr_u8(vshl_n_u8(vand_u8(b.val[0], vdup_n_u8(3)), 4), vshr_n_u8(b.val[1], 4)));
            const uint8x16_t v23 = vcombine_u8(vorr_u8(vshl_n_u8(vand_u8(b.val[1], vdup_n_u8(15)), 2), vshr_n_u8(b.val[2], 6)), vand_u8(b.val[2], vdup_n_u8(63)));
            const uint8x16_t c01 = b64url_chars(v01);
            const uint8x16_t c23 = b64url_chars(v23);
            uint8x8x4_t c;
            c.val[0] = vget_low_u8(c01);
            c.val[1] = vget_high_u8(c01);
            c.val[2] = vget_low_u8(c23);
            c.val[3] = vget_high_u8(c23);
            vst4_u8(reinterpret_cast<uint8_t*>(out), c);
            out += 32;
            i += 24;
        }
#endif
        for (; i + 3 <= n; i += 3) {
            const uint32_t w = uint32_t(in[i]) << 16 | uint32_t(in[i + 1]) << 8 | in[i + 2];
            *out++ = b64url_char(w >> 18);
            *out++ = b64url_char(w >> 12 & 63);
            *out++ = b64url_char(w >> 6 & 63);
            *out++ = b64url_char(w & 63);
        }
        if (n - i == 1) {
            const uint32_t w = uint32_t(in[i]) << 16;
            *out++ = b64url_char(w >> 18);
            *out++ = b64url_char(w >> 12 & 63);
        } else if (n - i == 2) {
            const uint32_t w = uint32_t(in[i]) << 16 | uint32_t(in[i + 1]) << 8;
            *out++ = b64url_char(w >> 18);
            *out++ = b64url_char(w >> 12 & 63);
            *out++ = b64url_char(w >> 6 & 63);
        }
    }

    bool b64url_decode(unsigned char* out, const char* in, size_t n) noexcept {
        if (n % 4 == 1) {
            return false;
        }
        uint32_t bad = 0;
        size_t i = 0;
#if SGCL_CRYPTO_NEON
        // 64 characters to 48 bytes a step: the characters taken apart in
        // fours (LD4), their values, the bytes put back in threes (ST3);
        // the lanes outside the alphabet gathered and checked once
        if (n >= 64) {
            uint8x16_t vbad = vdupq_n_u8(0);
            for (; i + 64 <= n; i += 64) {
                const uint8x16x4_t c = vld4q_u8(reinterpret_cast<const uint8_t*>(in + i));
                const uint8x16_t a = b64url_values(c.val[0], vbad);
                const uint8x16_t b = b64url_values(c.val[1], vbad);
                const uint8x16_t d = b64url_values(c.val[2], vbad);
                const uint8x16_t e = b64url_values(c.val[3], vbad);
                uint8x16x3_t o;
                o.val[0] = vorrq_u8(vshlq_n_u8(a, 2), vshrq_n_u8(b, 4));
                o.val[1] = vorrq_u8(vshlq_n_u8(b, 4), vshrq_n_u8(d, 2));
                o.val[2] = vorrq_u8(vshlq_n_u8(d, 6), e);
                vst3q_u8(out, o);
                out += 48;
            }
            bad |= vmaxvq_u8(vbad);
        }
        // 32 characters to 24 bytes (a P-256 coordinate's 43 come here)
        if (i + 32 <= n) {
            uint8x16_t vbad = vdupq_n_u8(0);
            const uint8x8x4_t c = vld4_u8(reinterpret_cast<const uint8_t*>(in + i));
            const uint8x16_t ab = b64url_values(vcombine_u8(c.val[0], c.val[1]), vbad);
            const uint8x16_t de = b64url_values(vcombine_u8(c.val[2], c.val[3]), vbad);
            const uint8x8_t a = vget_low_u8(ab), b = vget_high_u8(ab), d = vget_low_u8(de), e = vget_high_u8(de);
            uint8x8x3_t o;
            o.val[0] = vorr_u8(vshl_n_u8(a, 2), vshr_n_u8(b, 4));
            o.val[1] = vorr_u8(vshl_n_u8(b, 4), vshr_n_u8(d, 2));
            o.val[2] = vorr_u8(vshl_n_u8(d, 6), e);
            vst3_u8(out, o);
            out += 24;
            i += 32;
            bad |= vmaxvq_u8(vbad);
        }
#endif
        for (; i + 4 <= n; i += 4) {
            const uint32_t w = b64url_value(uint8_t(in[i]), bad) << 18 | b64url_value(uint8_t(in[i + 1]), bad) << 12
                             | b64url_value(uint8_t(in[i + 2]), bad) << 6 | b64url_value(uint8_t(in[i + 3]), bad);
            *out++ = static_cast<unsigned char>(w >> 16);
            *out++ = static_cast<unsigned char>(w >> 8);
            *out++ = static_cast<unsigned char>(w);
        }
        if (n - i == 2) {
            const uint32_t w = b64url_value(uint8_t(in[i]), bad) << 18 | b64url_value(uint8_t(in[i + 1]), bad) << 12;
            bad |= (w >> 8 & 0xFF) != 0;
            *out++ = static_cast<unsigned char>(w >> 16);
        } else if (n - i == 3) {
            const uint32_t w = b64url_value(uint8_t(in[i]), bad) << 18 | b64url_value(uint8_t(in[i + 1]), bad) << 12
                             | b64url_value(uint8_t(in[i + 2]), bad) << 6;
            bad |= (w & 0xFF) != 0;
            *out++ = static_cast<unsigned char>(w >> 16);
            *out++ = static_cast<unsigned char>(w >> 8);
        }
        return bad == 0;
    }

    optional<vector<byte>> b64url_bytes(std::string_view text) noexcept {
        const size_t n = b64url_decoded_size(text.size());
        if (n == SIZE_MAX) {
            return nullopt;
        }
        vector<byte> out(n);
        if (!b64url_decode(reinterpret_cast<unsigned char*>(out.data()), text.data(), text.size())) {
            return nullopt;
        }
        return out;
    }

    optional<secret_bytes> b64url_secret(std::string_view text) noexcept {
        const size_t n = b64url_decoded_size(text.size());
        if (n == SIZE_MAX) {
            return nullopt;
        }
        secret_bytes out(n);
        if (!b64url_decode(reinterpret_cast<unsigned char*>(out.as_span().data()), text.data(), text.size())) {
            return nullopt;
        }
        return out;
    }

    bool JsonPlaces::read(std::string_view text, std::vector<JsonPlace>& out) noexcept {
        JsonPlaces s(text);
        s._ws();
        if (!s._object_members(out)) {
            return false;
        }
        s._ws();
        if (s._p != s._end) {
            return false;
        }
        sgcl::detail::KeyIndex keys;
        for (size_t i = 0; i < out.size(); ++i) {
            if (!keys.insert(std::string_view(out[i].key), i).inserted) {
                return false;
            }
        }
        return true;
    }

    bool JsonPlaces::elements(std::string_view text, std::vector<std::string_view>& out) noexcept {
        JsonPlaces s(text);
        s._ws();
        if (s._p == s._end || *s._p != '[') {
            return false;
        }
        ++s._p;
        s._ws();
        if (s._p != s._end && *s._p == ']') {
            ++s._p;
            s._ws();
            return s._p == s._end;
        }
        for (;;) {
            s._ws();
            const char* from = s._p;
            if (!s._value(1)) {
                return false;
            }
            out.push_back(std::string_view(from, size_t(s._p - from)));
            s._ws();
            if (s._p == s._end) {
                return false;
            }
            if (*s._p == ',') {
                ++s._p;
                continue;
            }
            if (*s._p != ']') {
                return false;
            }
            ++s._p;
            s._ws();
            return s._p == s._end;
        }
    }

    auto JsonPlaces::plain_string(std::string_view value) noexcept -> optional<std::string_view> {
        if (value.size() < 2 || value.front() != '"' || value.back() != '"') {
            return nullopt;
        }
        std::string_view inner = value.substr(1, value.size() - 2);
        if (inner.find('\\') != std::string_view::npos) {
            return nullopt;
        }
        return inner;
    }

    bool JsonPlaces::_object_members(std::vector<JsonPlace>& out) noexcept {
        if (_p == _end || *_p != '{') {
            return false;
        }
        ++_p;
        _ws();
        if (_p != _end && *_p == '}') {
            ++_p;
            return true;
        }
        for (;;) {
            _ws();
            JsonPlace m;
            const char* kfrom = _p;
            if (!_string(&m.key)) {
                return false;
            }
            m.key_text = std::string_view(kfrom, size_t(_p - kfrom));
            _ws();
            if (_p == _end || *_p != ':') {
                return false;
            }
            ++_p;
            _ws();
            const char* vfrom = _p;
            if (!_value(1)) {
                return false;
            }
            m.value = std::string_view(vfrom, size_t(_p - vfrom));
            m.kind = *vfrom;
            out.push_back(std::move(m));
            _ws();
            if (_p == _end) {
                return false;
            }
            if (*_p == ',') {
                ++_p;
                continue;
            }
            if (*_p != '}') {
                return false;
            }
            ++_p;
            return true;
        }
    }

    bool JsonPlaces::_string(std::string* key) noexcept {
        if (_p == _end || *_p != '"') {
            return false;
        }
        ++_p;
        while (_p != _end) {
            // the plain run up to a quote, a backslash or a control, by the
            // vector scan of encoding's JSON reader
            const char* run = encoding::detail::json_string_end(_p, _end);
            if (key) {
                key->append(_p, size_t(run - _p));
            }
            _p = run;
            if (_p == _end) {
                return false;
            }
            const unsigned char c = static_cast<unsigned char>(*_p);
            if (c == '"') {
                ++_p;
                return true;
            }
            if (c < 0x20) {
                return false;
            }
            ++_p;
            if (_p == _end) {
                return false;
            }
            const char e = *_p++;
            char simple = 0;
            switch (e) {
                case '"': simple = '"'; break;
                case '\\': simple = '\\'; break;
                case '/': simple = '/'; break;
                case 'b': simple = '\b'; break;
                case 'f': simple = '\f'; break;
                case 'n': simple = '\n'; break;
                case 'r': simple = '\r'; break;
                case 't': simple = '\t'; break;
                case 'u': break;
                default: return false;
            }
            if (e != 'u') {
                if (key) {
                    key->push_back(simple);
                }
                continue;
            }
            uint32_t cp = 0;
            if (!_hex4(cp)) {
                return false;
            }
            if (cp >= 0xD800 && cp < 0xDC00) {
                uint32_t lo = 0;
                if (_end - _p < 6 || _p[0] != '\\' || _p[1] != 'u') {
                    return false;
                }
                _p += 2;
                if (!_hex4(lo) || lo < 0xDC00 || lo >= 0xE000) {
                    return false;
                }
                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
            } else if (cp >= 0xDC00 && cp < 0xE000) {
                return false;
            }
            if (key) {
                _utf8(*key, cp);
            }
        }
        return false;
    }

    bool JsonPlaces::_hex4(uint32_t& v) noexcept {
        if (_end - _p < 4) {
            return false;
        }
        for (int i = 0; i < 4; ++i) {
            const char h = *_p++;
            uint32_t d;
            if (h >= '0' && h <= '9') {
                d = uint32_t(h - '0');
            } else if (h >= 'a' && h <= 'f') {
                d = uint32_t(h - 'a' + 10);
            } else if (h >= 'A' && h <= 'F') {
                d = uint32_t(h - 'A' + 10);
            } else {
                return false;
            }
            v = v << 4 | d;
        }
        return true;
    }

    void JsonPlaces::_utf8(std::string& s, uint32_t cp) noexcept {
        if (cp < 0x80) {
            s.push_back(char(cp));
        } else if (cp < 0x800) {
            s.push_back(char(0xC0 | cp >> 6));
            s.push_back(char(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
            s.push_back(char(0xE0 | cp >> 12));
            s.push_back(char(0x80 | (cp >> 6 & 0x3F)));
            s.push_back(char(0x80 | (cp & 0x3F)));
        } else {
            s.push_back(char(0xF0 | cp >> 18));
            s.push_back(char(0x80 | (cp >> 12 & 0x3F)));
            s.push_back(char(0x80 | (cp >> 6 & 0x3F)));
            s.push_back(char(0x80 | (cp & 0x3F)));
        }
    }

    bool JsonPlaces::_value(int depth) noexcept {
        if (_p == _end || depth > max_depth) {
            return false;
        }
        const char c = *_p;
        if (c == '"') {
            return _string(nullptr);
        }
        if (c == '{' || c == '[') {
            const char close = c == '{' ? '}' : ']';
            ++_p;
            _ws();
            if (_p != _end && *_p == close) {
                ++_p;
                return true;
            }
            for (;;) {
                _ws();
                if (c == '{') {
                    if (!_string(nullptr)) {
                        return false;
                    }
                    _ws();
                    if (_p == _end || *_p != ':') {
                        return false;
                    }
                    ++_p;
                    _ws();
                }
                if (!_value(depth + 1)) {
                    return false;
                }
                _ws();
                if (_p == _end) {
                    return false;
                }
                if (*_p == ',') {
                    ++_p;
                    continue;
                }
                if (*_p != close) {
                    return false;
                }
                ++_p;
                return true;
            }
        }
        const char* from = _p;
        while (_p != _end) {
            const char d = *_p;
            const bool part = (d >= '0' && d <= '9') || (d >= 'a' && d <= 'z') || d == '-' || d == '+' || d == '.' || d == 'E';
            if (!part) {
                break;
            }
            ++_p;
        }
        return _p != from;
    }
}

namespace sgcl::inline v1::crypto::detail {
    string b64url(span<const byte> data) {
        std::string s(b64url_size(data.size()), '\0');
        b64url_encode(s.data(), reinterpret_cast<const unsigned char*>(data.data()), data.size());
        return string(std::string_view(s));
    }
}
