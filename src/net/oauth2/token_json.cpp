//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The scanner of src/net/oauth2/token_json.h, from RFC 8259 (§2 the white
// space and the structural characters, §4 objects, §7 strings and their
// escapes, §8.1 UTF-8) and RFC 3629 §4 (the UTF-8 byte sequences)
#include <src/net/oauth2/token_json.h>

#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/crypto/secret.h>
#include <src/core/detail/string_builder.h>

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::net::oauth2::detail {
    namespace {
        constexpr size_t None = std::string_view::npos;

        constexpr bool is_space(char c) noexcept {
            return c == ' ' || c == '\t' || c == '\n' || c == '\r';
        }

        size_t skip_space(std::string_view t, size_t at) noexcept {
            while (at < t.size() && is_space(t[at])) {
                ++at;
            }
            return at;
        }

        // The index after the closing quote of the string token whose opening
        // quote is t[at]; None when the text ends inside it. An escape's
        // backslash passes the character after it over, whatever it is: the
        // token's extent as RFC 8259 §7 lexes it, its contents checked apart
        size_t string_end(std::string_view t, size_t at) noexcept {
            for (size_t i = at + 1; i < t.size(); ++i) {
                const char c = t[i];
                if (c == '"') {
                    return i + 1;
                }
                if (c == '\\') {
                    ++i;
                }
            }
            return None;
        }

        // The end of the value whose first character is t[at]: a string; an
        // array or an object passed over by a count of brackets outside
        // strings (either kind: a closing bracket of the wrong kind stays in
        // the rest, whose parse refuses it); a scalar up to the next
        // structural character or white space. None for a text that ends
        // inside the value, or a value that starts with a structural
        // character no value starts with
        size_t value_end(std::string_view t, size_t at) noexcept {
            const char c = t[at];
            if (c == '"') {
                return string_end(t, at);
            }
            if (c == '[' || c == '{') {
                size_t depth = 0;
                for (size_t i = at; i < t.size();) {
                    const char d = t[i];
                    if (d == '"') {
                        i = string_end(t, i);
                        if (i == None) {
                            return None;
                        }
                        continue;
                    }
                    if (d == '[' || d == '{') {
                        ++depth;
                    } else if ((d == ']' || d == '}') && --depth == 0) {
                        return i + 1;
                    }
                    ++i;
                }
                return None;
            }
            if (c == ']' || c == '}' || c == ',' || c == ':') {
                return None;
            }
            size_t i = at;
            while (i < t.size()) {
                const char d = t[i];
                if (is_space(d) || d == ',' || d == '}' || d == ']' || d == '{' || d == '[' || d == ':' || d == '"') {
                    break;
                }
                ++i;
            }
            return i;
        }

        int hex_digit(char c) noexcept {
            if (uint8_t(c - '0') <= 9) {
                return c - '0';
            }
            const char l = char(c | 0x20);
            if (uint8_t(l - 'a') <= 5) {
                return l - 'a' + 10;
            }
            return -1;
        }

        // The four hex digits at raw[at] as a value; -1 when they are not
        long hex4(std::string_view raw, size_t at) noexcept {
            if (at + 4 > raw.size()) {
                return -1;
            }
            long v = 0;
            for (size_t k = 0; k < 4; ++k) {
                const int d = hex_digit(raw[at + k]);
                if (d < 0) {
                    return -1;
                }
                v = v * 16 + d;
            }
            return v;
        }

        // The index of the name the key's contents (between its quotes)
        // decode to, or -1. A key that cannot be a name (longer than the
        // longest, a byte or an escape past ASCII, an escape that does not
        // read) is no name: it stays in the rest, whose parse judges it
        int name_index(std::string_view raw, span<const std::string_view> names) noexcept {
            char key[32];
            size_t n = 0;
            for (size_t i = 0; i < raw.size();) {
                if (n == sizeof key) {
                    return -1;
                }
                const auto c = uint8_t(raw[i]);
                if (c >= 0x80 || c < 0x20) {
                    return -1;
                }
                if (c != '\\') {
                    key[n++] = char(c);
                    ++i;
                    continue;
                }
                if (i + 1 >= raw.size()) {
                    return -1;
                }
                char e = 0;
                switch (raw[i + 1]) {
                    case '"': e = '"'; break;
                    case '\\': e = '\\'; break;
                    case '/': e = '/'; break;
                    case 'b': e = '\b'; break;
                    case 'f': e = '\f'; break;
                    case 'n': e = '\n'; break;
                    case 'r': e = '\r'; break;
                    case 't': e = '\t'; break;
                    case 'u': {
                        const long v = hex4(raw, i + 2);
                        if (v < 0 || v >= 0x80) {
                            return -1;
                        }
                        key[n++] = char(v);
                        i += 6;
                        continue;
                    }
                    default:
                        return -1;
                }
                key[n++] = e;
                i += 2;
            }
            const std::string_view k(key, n);
            for (size_t j = 0; j < names.size(); ++j) {
                if (names[j] == k) {
                    return int(j);
                }
            }
            return -1;
        }

        // The length of a code point's UTF-8 form
        size_t utf8_size(uint32_t cp) noexcept {
            return cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
        }

        void utf8_write(uint32_t cp, char* out) noexcept {
            if (cp < 0x80) {
                out[0] = char(cp);
            } else if (cp < 0x800) {
                out[0] = char(0xC0 | (cp >> 6));
                out[1] = char(0x80 | (cp & 0x3F));
            } else if (cp < 0x10000) {
                out[0] = char(0xE0 | (cp >> 12));
                out[1] = char(0x80 | ((cp >> 6) & 0x3F));
                out[2] = char(0x80 | (cp & 0x3F));
            } else {
                out[0] = char(0xF0 | (cp >> 18));
                out[1] = char(0x80 | ((cp >> 12) & 0x3F));
                out[2] = char(0x80 | ((cp >> 6) & 0x3F));
                out[3] = char(0x80 | (cp & 0x3F));
            }
        }

        // The length of the UTF-8 sequence at raw[at] (RFC 3629 §4: no
        // overlong form, no surrogate, nothing past U+10FFFF); 0 when it is
        // not one
        size_t utf8_sequence(std::string_view raw, size_t at) noexcept {
            const auto b0 = uint8_t(raw[at]);
            size_t n = 0;
            uint8_t lo = 0x80, hi = 0xBF;
            if (uint8_t(b0 - 0xC2) <= 0xDF - 0xC2) {
                n = 2;
            } else if (b0 == 0xE0) {
                n = 3;
                lo = 0xA0;
            } else if (b0 == 0xED) {
                n = 3;
                hi = 0x9F;
            } else if (uint8_t(b0 - 0xE1) <= 0xEF - 0xE1) {
                n = 3;
            } else if (b0 == 0xF0) {
                n = 4;
                lo = 0x90;
            } else if (b0 == 0xF4) {
                n = 4;
                hi = 0x8F;
            } else if (uint8_t(b0 - 0xF1) <= 0xF3 - 0xF1) {
                n = 4;
            } else {
                return 0;
            }
            if (at + n > raw.size()) {
                return 0;
            }
            const auto b1 = uint8_t(raw[at + 1]);
            if (b1 < lo || b1 > hi) {
                return 0;
            }
            for (size_t k = 2; k < n; ++k) {
                if (uint8_t(raw[at + k] - 0x80) > 0x3F) {
                    return 0;
                }
            }
            return n;
        }

        // The contents of a string token (between its quotes) decoded: into
        // `out` when it is given, else only counted. The decoded length, or
        // None when the contents are no JSON string (an escape that does not
        // read, a lone surrogate, a control character, a byte that is not
        // UTF-8)
        size_t decode(std::string_view raw, char* out) noexcept {
            size_t n = 0;
            for (size_t i = 0; i < raw.size();) {
                const auto c = uint8_t(raw[i]);
                if (c < 0x20) {
                    return None;
                }
                if (c >= 0x80) {
                    const size_t s = utf8_sequence(raw, i);
                    if (s == 0) {
                        return None;
                    }
                    if (out) {
                        for (size_t k = 0; k < s; ++k) {
                            out[n + k] = raw[i + k];
                        }
                    }
                    n += s;
                    i += s;
                    continue;
                }
                if (c != '\\') {
                    if (out) {
                        out[n] = char(c);
                    }
                    ++n;
                    ++i;
                    continue;
                }
                if (i + 1 >= raw.size()) {
                    return None;
                }
                char e = 0;
                switch (raw[i + 1]) {
                    case '"': e = '"'; break;
                    case '\\': e = '\\'; break;
                    case '/': e = '/'; break;
                    case 'b': e = '\b'; break;
                    case 'f': e = '\f'; break;
                    case 'n': e = '\n'; break;
                    case 'r': e = '\r'; break;
                    case 't': e = '\t'; break;
                    case 'u': {
                        long v = hex4(raw, i + 2);
                        if (v < 0) {
                            return None;
                        }
                        i += 6;
                        uint32_t cp = uint32_t(v);
                        if (cp >= 0xDC00 && cp <= 0xDFFF) {
                            return None;   // a low surrogate with no high one before it
                        }
                        if (cp >= 0xD800 && cp <= 0xDBFF) {
                            // a high surrogate: its low one must follow as an escape (§7)
                            if (i + 1 >= raw.size() || raw[i] != '\\' || raw[i + 1] != 'u') {
                                return None;
                            }
                            const long w = hex4(raw, i + 2);
                            if (w < 0xDC00 || w > 0xDFFF) {
                                return None;
                            }
                            i += 6;
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (uint32_t(w) - 0xDC00);
                        }
                        if (out) {
                            utf8_write(cp, out + n);
                        }
                        n += utf8_size(cp);
                        continue;
                    }
                    default:
                        return None;
                }
                if (out) {
                    out[n] = e;
                }
                ++n;
                i += 2;
            }
            return n;
        }

        struct Range {
            size_t from = 0;
            size_t to = 0;
        };
    }

    expected<CutSecrets, CutFault> cut_secret_members(std::string_view t, span<const std::string_view> names) {
        CutSecrets out;
        const size_t count = names.size() < 3 ? names.size() : 3;
        names = names.first(count);
        bool found[3] = {false, false, false};
        // the pieces of the text the rest leaves out, in order: each member
        // cut and one comma a member (a run of members cut goes with the
        // commas between them and the one before it, or, for a run from the
        // first member, the one after it), at most two a name
        Range cuts[6];
        size_t ncuts = 0;
        size_t i = skip_space(t, 0);
        if (i >= t.size() || t[i] != '{') {
            return unexpected(CutFault::syntax);
        }
        i = skip_space(t, i + 1);
        if (i < t.size() && t[i] == '}') {
            ++i;
        } else {
            size_t comma_before = None;   // the comma before the member read now; None for the first
            bool run = false;             // the member before it was cut
            bool run_first = false;       // and its run of members cut began with the first member
            for (;;) {
                if (i >= t.size() || t[i] != '"') {
                    return unexpected(CutFault::syntax);
                }
                const size_t start = i;
                const size_t key_end = string_end(t, i);
                if (key_end == None) {
                    return unexpected(CutFault::syntax);
                }
                const int k = name_index(t.substr(i + 1, key_end - i - 2), names);
                i = skip_space(t, key_end);
                if (i >= t.size() || t[i] != ':') {
                    return unexpected(CutFault::syntax);
                }
                i = skip_space(t, i + 1);
                if (i >= t.size()) {
                    return unexpected(CutFault::syntax);
                }
                const size_t value_at = i;
                const size_t end = value_end(t, i);
                if (end == None) {
                    return unexpected(CutFault::syntax);
                }
                if (k >= 0) {
                    if (found[k]) {
                        return unexpected(CutFault::duplicate);
                    }
                    found[k] = true;
                    if (t[value_at] == '"') {
                        const std::string_view raw = t.substr(value_at + 1, end - value_at - 2);
                        const size_t n = decode(raw, nullptr);
                        if (n == None) {
                            return unexpected(CutFault::syntax);
                        }
                        if (n > 0) {
                            crypto::secret_bytes room(n);   // exactly the decoded length: no growth leaves a copy
                            (void)decode(raw, reinterpret_cast<char*>(room.as_span().data()));
                            out.values[k] = crypto::secret_text(std::move(room));
                        }
                    } else if (t.substr(value_at, end - value_at) != "null") {
                        return unexpected(CutFault::not_string);
                    }
                    if (!run) {
                        run = true;
                        run_first = comma_before == None;
                        if (!run_first) {
                            cuts[ncuts++] = Range{comma_before, comma_before + 1};   // the comma before the run
                        }
                    } else {
                        cuts[ncuts++] = Range{comma_before, comma_before + 1};   // the comma between two members cut
                    }
                    cuts[ncuts++] = Range{start, end};
                } else if (run) {
                    if (run_first) {
                        cuts[ncuts++] = Range{comma_before, comma_before + 1};   // the comma after a run from the first member
                    }
                    run = false;
                }
                i = skip_space(t, end);
                if (i >= t.size()) {
                    return unexpected(CutFault::syntax);
                }
                if (t[i] == ',') {
                    comma_before = i;
                    i = skip_space(t, i + 1);
                    continue;
                }
                if (t[i] != '}') {
                    return unexpected(CutFault::syntax);
                }
                ++i;   // a run that ends the object took its commas already
                break;
            }
        }
        if (skip_space(t, i) != t.size()) {
            return unexpected(CutFault::syntax);
        }
        size_t left = t.size();
        for (size_t c = 0; c < ncuts; ++c) {
            left -= cuts[c].to - cuts[c].from;
        }
        sgcl::detail::StringBuilder b;
        b.reserve(left);
        size_t at = 0;
        for (size_t c = 0; c < ncuts; ++c) {
            b.append(t.substr(at, cuts[c].from - at));
            at = cuts[c].to;
        }
        b.append(t.substr(at));
        out.rest = b.finish();
        return out;
    }
}
