//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/encoding/asn1.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/utf8.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/asn1.h>
#include <sgcl/encoding/detail/asn1_core.h>
#include <sgcl/encoding/error.h>
#include <sgcl/io/functions.h>
#include <sgcl/io/reader.h>
#include <sgcl/math/big_integer.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/zone.h>
#include <sgcl/txt/format.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::encoding {
    namespace detail {
        void asn1_arc_text(const uint8_t* p, size_t n, uint32_t subtract, std::string& s) noexcept {
            uint64_t v = 0;
            if (n <= 9) {
                for (size_t i = 0; i < n; ++i) {
                    v = v << 7 | (p[i] & 0x7F);
                }
                s += std::to_string(v - subtract);
                return;
            }
            Asn1Decimal d;
            for (size_t i = 0; i < n; ++i) {
                d.times_add(128, p[i] & 0x7F);
            }
            d.subtract_small(subtract);
            if (d.is_zero()) {
                s += '0';
            }
            for (size_t i = d.size; i-- > 0;) {
                s += char('0' + d.digits[i]);
            }
        }

        bool Asn1Access::oid_of(const uint8_t* p, size_t n, asn1::oid& out) noexcept {
            if (n > asn1::oid::max_size || !asn1_oid_valid(p, n)) {
                return false;
            }
            out._size = uint8_t(n);
            sgcl::detail::copy_bytes(out._bytes, p, n);
            return true;
        }

        bool asn1_bmp(const uint8_t* p, size_t n, std::string* out) noexcept {
            if (n % 2) {
                return false;
            }
            for (size_t i = 0; i < n; i += 2) {
                char32_t c = char32_t(p[i] << 8 | p[i + 1]);
                if (c >= 0xD800 && c <= 0xDFFF) {
                    return false;
                }
                if (out) {
                    char b[4];
                    out->append(b, sgcl::utf8::encode(c, b));
                }
            }
            return true;
        }

        bool asn1_ucs4(const uint8_t* p, size_t n, std::string* out) noexcept {
            if (n % 4) {
                return false;
            }
            for (size_t i = 0; i < n; i += 4) {
                uint32_t c = uint32_t(p[i]) << 24 | uint32_t(p[i + 1]) << 16 | uint32_t(p[i + 2]) << 8 | p[i + 3];
                if (!sgcl::utf8::valid(char32_t(c))) {
                    return false;
                }
                if (out) {
                    char b[4];
                    out->append(b, sgcl::utf8::encode(char32_t(c), b));
                }
            }
            return true;
        }

        const char* asn1_check_content(Asn1Content k, const uint8_t* p, size_t n, bool ber, size_t& at, errc& code) noexcept {
            at = 0;
            code = errc::syntax;
            switch (k) {
                case Asn1Content::any:
                    return nullptr;
                case Asn1Content::boolean:
                    if (n != 1) {
                        return "a BOOLEAN of other than one byte";
                    }
                    if (!ber && p[0] != 0 && p[0] != 0xFF) {
                        return "a BOOLEAN not 00 or FF, which DER requires";
                    }
                    return nullptr;
                case Asn1Content::integer:
                    return asn1_integer_valid(p, n) ? nullptr : n == 0 ? "an INTEGER of no bytes" : "an INTEGER not in its shortest form";
                case Asn1Content::null:
                    return n == 0 ? nullptr : "a NULL with content";
                case Asn1Content::oid:
                    return asn1_oid_valid(p, n) ? nullptr : "an OBJECT IDENTIFIER whose arcs are not in their shortest form";
                case Asn1Content::bit_string:
                    if (asn1_bit_string_valid(p, n, ber)) {
                        return nullptr;
                    }
                    return n == 0 ? "a BIT STRING of no bytes" : p[0] > 7 || (n == 1 && p[0] != 0) ? "a BIT STRING with a wrong count of unused bits" : "a BIT STRING whose unused bits are not zero, which DER requires";
                case Asn1Content::utf8: {
                    std::string_view v(reinterpret_cast<const char*>(p), n);
                    if (sgcl::utf8::valid(v)) {
                        return nullptr;
                    }
                    for (size_t i = 0; i < n;) {
                        auto [c, w] = sgcl::utf8::decode(v, i);
                        if (c == sgcl::utf8::replacement && w == 1 && !(n - i >= 3 && p[i] == 0xEF && p[i + 1] == 0xBF && p[i + 2] == 0xBD)) {
                            at = i;
                            break;
                        }
                        i += w;
                    }
                    code = errc::invalid_utf8;
                    return "invalid UTF-8 in a UTF8String";
                }
                case Asn1Content::printable:
                case Asn1Content::numeric:
                case Asn1Content::visible:
                case Asn1Content::ia5: {
                    uint8_t set = k == Asn1Content::printable ? Asn1Printable : k == Asn1Content::numeric ? Asn1Numeric : k == Asn1Content::visible ? Asn1Visible : Asn1Ia5;
                    size_t i = asn1_outside_set(p, n, set);
                    if (i == n) {
                        return nullptr;
                    }
                    at = i;
                    code = errc::invalid_character;
                    return k == Asn1Content::printable ? "a character a PrintableString does not allow"
                         : k == Asn1Content::numeric ? "a character a NumericString does not allow"
                         : k == Asn1Content::visible ? "a character a VisibleString does not allow"
                                                     : "a byte past ASCII in an IA5String";
                }
                case Asn1Content::bmp:
                    if (asn1_bmp(p, n, nullptr)) {
                        return nullptr;
                    }
                    code = errc::invalid_character;
                    return n % 2 ? "a BMPString of an odd count of bytes" : "a surrogate in a BMPString, which UCS-2 does not have";
                case Asn1Content::universal:
                    if (asn1_ucs4(p, n, nullptr)) {
                        return nullptr;
                    }
                    code = errc::invalid_character;
                    return "a UniversalString that is not UCS-4";
                case Asn1Content::utc_time:
                case Asn1Content::generalized_time: {
                    Asn1Time t;
                    if (asn1_time(k == Asn1Content::utc_time, p, n, ber, t)) {
                        return nullptr;
                    }
                    return k == Asn1Content::utc_time ? (ber ? "a UTCTime that is not a time" : "a UTCTime not of the form YYMMDDHHMMSSZ, which DER requires")
                                                      : (ber ? "a GeneralizedTime that is not a time" : "a GeneralizedTime not of the form YYYYMMDDHHMMSS[.f]Z, which DER requires");
                }
            }
            return nullptr;
        }

        bool asn1_encoding_less(const uint8_t* x, size_t xn, const uint8_t* y, size_t yn) noexcept {
            const size_t m = std::min(xn, yn);
            const int c = m ? std::memcmp(x, y, m) : 0;
            if (c != 0) {
                return c < 0;
            }
            for (size_t i = m; i < yn; ++i) {
                if (y[i]) {
                    return true;   // y's rest past x's end is not all zeros: y is greater
                }
            }
            return false;
        }

        bool Asn1Walk::run(error& e, bool& needs_rewrite) noexcept {
            needs_rewrite = false;
            constexpr size_t npos = size_t(-1);
            struct Frame {
                size_t start;         // the header in the input
                size_t end;
                size_t limit;         // where its elements must end: its own end, or (indefinite) its nearest definite holder's
                size_t node;          // its place in lengths, npos for none
                size_t sum;
                size_t root;          // the frame of the string this one is a piece of, or npos
                uint32_t number;
                uint8_t cls;
                bool indefinite;
                bool string_root;
                bool in_string;
                uint8_t segment;      // the tag of the pieces, 3 or 4, inside a string
                uint8_t unused;       // the last BIT STRING piece's
            };
            std::vector<Frame> stack;
            size_t pos = 0;
            bool started = false;
            bool ber = _o.ber;
            auto fail = [&](errc code, size_t at, const char* text) {
                e = error(code, at, string(text));
                return false;
            };
            // what a closed element adds to the frame that holds it
            auto add_whole = [&](size_t content_length, uint32_t number) {
                if (!stack.empty()) {
                    Frame& parent = stack.back();
                    if (!parent.in_string) {
                        parent.sum += asn1_header_size(number, content_length) + content_length;
                    }
                }
            };
            // A SET's elements are taken in any order, kept as they are
            // encoded, as Go and OpenSSL read them (the owner's decision
            // 2026-10-10: lenient reading, strict writing): a parse cannot
            // tell a SET from a SET OF (tag 17 both), and the schema that
            // can asks with as_set or as_set_of, which check DER's order of
            // the kind; set and set_of write it
            for (;;) {
                if (!stack.empty()) {
                    Frame& f = stack.back();
                    bool closing = false;
                    if (pos > f.limit) {
                        return fail(errc::syntax, f.limit, "an element past the end of the element that holds it");
                    }
                    if (f.indefinite) {
                        if (f.limit - pos >= 2 && _p[pos] == 0 && _p[pos + 1] == 0) {
                            pos += 2;
                            closing = true;
                        } else if (pos >= f.limit) {
                            if (f.limit == _n) {
                                return fail(errc::unexpected_end, _n, "unexpected end of input inside an element of indefinite length");
                            }
                            return fail(errc::syntax, f.limit, "an element of indefinite length without its end-of-contents inside the element that holds it");
                        }
                    } else if (pos == f.end) {
                        closing = true;
                    }
                    if (closing) {
                        Frame done = f;
                        stack.pop_back();
                        size_t content_length = done.sum;
                        if (done.string_root) {
                            content_length += done.segment == 3 ? 1 : 0;
                        }
                        if (_lengths && done.node != npos) {
                            (*_lengths)[done.node] = content_length;
                        }
                        if (done.string_root || !done.in_string) {
                            add_whole(content_length, done.number);
                        }
                        if (stack.empty()) {
                            break;
                        }
                        continue;
                    }
                } else if (started) {
                    break;
                }
                started = true;
                size_t limit = stack.empty() ? _n : stack.back().limit;
                Asn1Header h;
                Asn1Fault fault = Asn1Fault::none;
                if (!asn1_header(_p + pos, limit - pos, ber, h, fault)) {
                    if (fault == Asn1Fault::end) {
                        return fail(errc::unexpected_end, pos, limit == _n ? "unexpected end of input inside an element" : "an element past the end of the element that holds it");
                    }
                    return fail(fault == Asn1Fault::long_tag || fault == Asn1Fault::length_too_long ? errc::out_of_range : errc::syntax, pos, asn1_fault_text(fault));
                }
                bool universal = h.cls == 0;
                if (universal && h.number == 0) {
                    return fail(errc::syntax, pos, ber ? "an end-of-contents where no element of indefinite length ends" : "the tag 0, which only BER's end-of-contents has");
                }
                bool in_string = !stack.empty() && stack.back().in_string;
                if (in_string) {
                    Frame& root = stack[stack.back().root];
                    if (!universal || h.number != root.segment) {
                        return fail(errc::syntax, pos, root.segment == 3 ? "a piece of a constructed BIT STRING that is not a BIT STRING" : "a piece of a constructed string that is not an OCTET STRING");
                    }
                } else if (universal) {
                    if (h.constructed && asn1_primitive_only(h.number)) {
                        return fail(errc::syntax, pos, "a constructed element of a type that is always primitive");
                    }
                    if (!h.constructed && asn1_constructed_only(h.number)) {
                        return fail(errc::syntax, pos, "a primitive SEQUENCE, SET or other type that is always constructed");
                    }
                    if (h.constructed && !ber && asn1_is_string(h.number)) {
                        return fail(errc::syntax, pos, "a constructed string, which DER does not allow");
                    }
                }
                if (h.constructed) {
                    if (stack.size() + 1 > _o.max_depth) {
                        return fail(errc::depth_limit, pos, "elements nested deeper than max_depth");
                    }
                    Frame f{};
                    f.start = pos;
                    f.end = h.indefinite ? 0 : pos + h.size + h.length;
                    f.limit = h.indefinite ? limit : f.end;
                    f.indefinite = h.indefinite;
                    f.number = h.number;
                    f.cls = h.cls;
                    f.root = npos;
                    f.node = npos;
                    if (in_string) {
                        f.in_string = true;
                        f.root = stack.back().root;
                    } else if (universal && asn1_is_string(h.number)) {
                        f.string_root = true;
                        f.in_string = true;
                        f.root = stack.size();
                        f.segment = h.number == 3 ? 3 : 4;
                    }
                    if (h.indefinite || f.string_root) {
                        needs_rewrite = true;
                    }
                    if (_lengths && !in_string) {
                        f.node = _lengths->size();   // filled when it closes
                        _lengths->push_back(0);
                    }
                    stack.push_back(f);
                    pos += h.size;
                    continue;
                }
                // a primitive element
                const uint8_t* c = _p + pos + h.size;
                if (in_string) {
                    Frame& root = stack[stack.back().root];
                    if (root.segment == 3) {
                        if (root.unused != 0) {
                            return fail(errc::syntax, pos, "a piece of a constructed BIT STRING after one with unused bits");
                        }
                        if (h.length == 0 || c[0] > 7 || (h.length == 1 && c[0] != 0)) {
                            return fail(errc::syntax, pos, "a piece of a BIT STRING with a wrong count of unused bits");
                        }
                        root.unused = c[0];
                        root.sum += h.length - 1;
                    } else {
                        root.sum += h.length;
                    }
                } else {
                    if (universal) {
                        size_t at;
                        errc code;
                        if (auto why = asn1_check_content(asn1_content_of(h.number), c, h.length, ber, at, code)) {
                            return fail(code, at ? pos + h.size + at : pos, why);
                        }
                    }
                    add_whole(h.length, h.number);
                }
                pos += h.size + h.length;
                if (stack.empty()) {
                    break;
                }
            }
            if (pos != _n) {
                return fail(errc::syntax, pos, "bytes after the element");
            }
            return true;
        }

        bool Asn1Walk::write(const uint8_t* in, size_t n, const std::vector<uint64_t>& lengths, uint8_t* out, error& e) noexcept {
            struct Open {
                size_t end;
                bool indefinite;
            };
            std::vector<Open> stack;
            size_t pos = 0;
            size_t k = 0;
            // the elements open at pos that end there, closed; false when
            // none is open any more
            auto close = [&](std::vector<Open>& s, size_t& at) {
                while (!s.empty()) {
                    const Open& f = s.back();
                    if (f.indefinite ? (n - at >= 2 && in[at] == 0 && in[at + 1] == 0) : at == f.end) {
                        at += f.indefinite ? 2 : 0;
                        s.pop_back();
                        continue;
                    }
                    return true;
                }
                return false;
            };
            auto header = [&](size_t at) {
                Asn1Header h;
                Asn1Fault fault = Asn1Fault::none;
                asn1_header(in + at, n - at, true, h, fault);
                return h;
            };
            std::vector<Open> pieces;
            do {
                const Asn1Header h = header(pos);
                const size_t start = pos;
                if (h.constructed && h.cls == 0 && asn1_is_string(h.number)) {
                    // a string in pieces: one primitive string of their contents
                    const size_t length = size_t(lengths[k++]);
                    out = asn1_put_header(out, h.cls, false, h.number, length);
                    uint8_t* content = out;
                    uint8_t* unused = nullptr;
                    if (h.number == 3) {
                        unused = out++;
                        *unused = 0;
                    }
                    pieces.clear();
                    pieces.push_back(Open{h.indefinite ? 0 : pos + h.size + h.length, h.indefinite});
                    pos += h.size;
                    while (close(pieces, pos)) {
                        const Asn1Header ph = header(pos);
                        if (ph.constructed) {
                            pieces.push_back(Open{ph.indefinite ? 0 : pos + ph.size + ph.length, ph.indefinite});
                            pos += ph.size;
                            continue;
                        }
                        const uint8_t* c = in + pos + ph.size;
                        size_t skip = 0;
                        if (unused) {
                            *unused = c[0];   // the last piece's count of unused bits is the string's
                            skip = 1;
                        }
                        sgcl::detail::copy_bytes(out, c + skip, ph.length - skip);
                        out += ph.length - skip;
                        pos += ph.size + ph.length;
                    }
                    size_t at;
                    errc code;
                    if (auto why = asn1_check_content(asn1_content_of(h.number), content, length, true, at, code)) {
                        e = error(code, start, string(why));
                        return false;
                    }
                } else if (h.constructed) {
                    out = asn1_put_header(out, h.cls, true, h.number, size_t(lengths[k++]));
                    stack.push_back(Open{h.indefinite ? 0 : pos + h.size + h.length, h.indefinite});
                    pos += h.size;
                } else {
                    out = asn1_put_header(out, h.cls, false, h.number, h.length);
                    sgcl::detail::copy_bytes(out, in + pos + h.size, h.length);
                    out += h.length;
                    pos += h.size + h.length;
                }
            } while (close(stack, pos));
            return true;
        }

        auto Asn1Walk::parse(const slice<const byte>& bytes, const asn1::options& o) noexcept -> expected<asn1, error> {
            // the definite form, when one is written, owned by the elements alone
            vector<byte> out;
            return parse(bytes, o, out);
        }

        auto Asn1Walk::parse(const slice<const byte>& bytes, const asn1::options& o, vector<byte>& out) noexcept -> expected<asn1, error> {
            auto p = reinterpret_cast<const uint8_t*>(bytes.data());
            size_t n = bytes.size();
            error e;
            bool rewrite = false;
            if (n == 0) {
                return unexpected<error>(error(errc::unexpected_end, 0, string("no element: the input is empty")));
            }
            if (!Asn1Walk(p, n, o, nullptr).run(e, rewrite)) {
                return unexpected<error>(std::move(e));
            }
            uint8_t flags = o.ber ? asn1::Ber : 0;
            if (!rewrite) {
                auto h = asn1_trusted_header(p);
                return asn1(bytes, h.number, h.size, uint8_t(h.cls | (h.constructed ? asn1::Constructed : 0) | flags));
            }
            // BER to rewrite: the top element is constructed (an
            // indefinite length or a string in pieces is in it)
            std::vector<uint64_t> lengths;
            bool again = false;
            Asn1Walk(p, n, o, &lengths).run(e, again);
            const Asn1Header top = asn1_trusted_header(p);
            const size_t top_length = size_t(lengths[0]);
            size_t total = asn1_header_size(top.number, top_length) + top_length;
            VectorOverwrite::resize(out, total);
            if (!write(p, n, lengths, reinterpret_cast<uint8_t*>(out.data()), e)) {
                return unexpected<error>(std::move(e));
            }
            auto whole = slice<const byte>(out.as_slice());
            auto h = asn1_trusted_header(reinterpret_cast<const uint8_t*>(whole.data()));
            return asn1(whole, h.number, h.size, uint8_t(h.cls | (h.constructed ? asn1::Constructed : 0) | flags));
        }

        bool asn1_header_needs(const uint8_t* p, size_t n, size_t& more) noexcept {
            // the tag
            if (n < 1) {
                more = 1;
                return true;
            }
            size_t at = 1;
            if ((p[0] & 0x1F) == 0x1F) {
                for (;;) {
                    if (at >= n) {
                        more = 1;
                        return true;
                    }
                    if (at >= 5) {
                        return false;   // past 2^28: the parse of the header says so
                    }
                    if ((p[at++] & 0x80) == 0) {
                        break;
                    }
                }
            }
            if (at >= n) {
                more = 1;
                return true;
            }
            uint8_t l = p[at++];
            if (l > 0x80 && l != 0xFF) {
                size_t k = l & 0x7F;
                if (n - at < k) {
                    more = k - (n - at);
                    return true;
                }
            }
            more = 0;
            return true;
        }
    }

    asn1 asn1::_integer(uint32_t number, __int128 v) noexcept {
        uint8_t b[17];
        for (int i = 16; i >= 0; --i) {
            b[i] = uint8_t(v);
            v >>= 8;
        }
        // b[0] is the sign's byte (the value fits 128 bits as unsigned
        // 64-bit numbers do); the shortest form drops the bytes the next
        // one's top bit repeats
        size_t at = 0;
        while (at < 16 && ((b[at] == 0x00 && (b[at + 1] & 0x80) == 0) || (b[at] == 0xFF && (b[at + 1] & 0x80) != 0))) {
            ++at;
        }
        size_t n = 17 - at;
        return _make(0, false, number, n, [&](uint8_t* p) {
            sgcl::detail::copy_bytes(p, b + at, n);
        });
    }

    asn1 asn1::integer(const math::big_integer& value) noexcept {
        if (value.bit_length() < 64) {
            int64_t small = 0;
            auto mag = value.abs().to_bytes();
            for (auto x : mag) {
                small = small << 8 | uint8_t(x);
            }
            return _integer(uint32_t(type::integer), value.sign() < 0 ? -(__int128)small : (__int128)small);
        }
        bool negative = value.sign() < 0;
        // a negative number is the complement of -value - 1 in as many bytes
        // as leave the top bit set
        math::big_integer m = negative ? -value - math::big_integer(1) : value;
        auto mag = m.to_bytes();
        auto mp = reinterpret_cast<const uint8_t*>(mag.data());
        size_t n = mag.size();
        bool pad = n == 0 || (mp[0] & 0x80) != 0;
        return _make(0, false, uint32_t(type::integer), n + pad, [&](uint8_t* p) {
            if (pad) {
                *p++ = negative ? 0xFF : 0x00;
            }
            for (size_t i = 0; i < n; ++i) {
                p[i] = negative ? uint8_t(~mp[i]) : mp[i];
            }
        });
    }

    asn1 asn1::bit_string(span<const byte> bytes) noexcept {
        return _make(0, false, uint32_t(type::bit_string), bytes.size() + 1, [&](uint8_t* p) {
            p[0] = 0;
            sgcl::detail::copy_bytes(p + 1, bytes.data(), bytes.size());
        });
    }

    asn1 asn1::bit_string(span<const byte> bytes, size_t length) {
        if (length > bytes.size() * 8) {
            throw invalid_argument("sgcl::encoding::asn1::bit_string: a length past the bits of the bytes");
        }
        size_t n = (length + 7) / 8;
        uint8_t unused = uint8_t(n * 8 - length);
        return _make(0, false, uint32_t(type::bit_string), n + 1, [&](uint8_t* p) {
            p[0] = unused;
            sgcl::detail::copy_bytes(p + 1, bytes.data(), n);
            if (n) {
                p[n] &= uint8_t(0xFF << unused);
            }
        });
    }

    asn1 asn1::object_identifier(const oid& id) {
        if (!id) {
            throw invalid_argument("sgcl::encoding::asn1::object_identifier: an OID of no arcs");
        }
        return _make(0, false, uint32_t(type::object_identifier), id._size, [&](uint8_t* p) {
            sgcl::detail::copy_bytes(p, id._bytes, id._size);
        });
    }

    asn1 asn1::utf8_string(string_view text) {
        if (!sgcl::utf8::valid(text)) {
            throw invalid_argument("sgcl::encoding::asn1::utf8_string: invalid UTF-8");
        }
        return _make(0, false, uint32_t(type::utf8_string), text.size(), [&](uint8_t* p) {
            sgcl::detail::copy_bytes(p, text.data(), text.size());
        });
    }

    asn1 asn1::bmp_string(string_view text) {
        auto v = text;
        if (!sgcl::utf8::valid(v)) {
            throw invalid_argument("sgcl::encoding::asn1::bmp_string: invalid UTF-8");
        }
        size_t units = 0;
        for (size_t i = 0; i < v.size();) {
            auto [c, w] = sgcl::utf8::decode(v, i);
            if (c > 0xFFFF) {
                throw invalid_argument("sgcl::encoding::asn1::bmp_string: a code point past U+FFFF, which UCS-2 does not hold");
            }
            ++units;
            i += w;
        }
        return _make(0, false, uint32_t(type::bmp_string), units * 2, [&](uint8_t* p) {
            for (size_t i = 0; i < v.size();) {
                auto [c, w] = sgcl::utf8::decode(v, i);
                *p++ = uint8_t(c >> 8);
                *p++ = uint8_t(c);
                i += w;
            }
        });
    }

    namespace detail {
        asn1 asn1_restricted(uint32_t number, std::string_view text, uint8_t set, const char* what) {
            auto p = reinterpret_cast<const uint8_t*>(text.data());
            if (asn1_outside_set(p, text.size(), set) != text.size()) {
                throw invalid_argument(std::string("sgcl::encoding::asn1::") + what + ": a character the type does not allow");
            }
            return asn1::implicit_tag(number, asn1::octet_string(span<const byte>(reinterpret_cast<const byte*>(text.data()), text.size())), asn1::tag_class::universal);
        }
    }

    asn1 asn1::utc_time(const time::datetime& t) {
        auto u = t.utc();
        int year = u.year();
        if (year < 1950 || year > 2049) {
            throw invalid_argument("sgcl::encoding::asn1::utc_time: a year outside 1950 to 2049, which UTCTime does not hold");
        }
        return _make(0, false, uint32_t(type::utc_time), 13, [&](uint8_t* p) {
            detail::asn1_put_two(p, year % 100);
            detail::asn1_put_two(p + 2, int(u.month()));
            detail::asn1_put_two(p + 4, u.day());
            detail::asn1_put_two(p + 6, u.hour());
            detail::asn1_put_two(p + 8, u.minute());
            detail::asn1_put_two(p + 10, u.second());
            p[12] = 'Z';
        });
    }

    asn1 asn1::generalized_time(const time::datetime& t) noexcept {
        auto u = t.utc();
        int year = u.year();
        uint32_t ns = uint32_t(u.nanosecond());
        char fraction[10];
        size_t fn = 0;
        if (ns) {
            fraction[fn++] = '.';
            uint32_t scale = 100000000;
            while (ns) {
                fraction[fn++] = char('0' + ns / scale);
                ns %= scale;
                scale /= 10;
            }
        }
        return _make(0, false, uint32_t(type::generalized_time), 15 + fn, [&](uint8_t* p) {
            detail::asn1_put_two(p, year / 100);
            detail::asn1_put_two(p + 2, year % 100);
            detail::asn1_put_two(p + 4, int(u.month()));
            detail::asn1_put_two(p + 6, u.day());
            detail::asn1_put_two(p + 8, u.hour());
            detail::asn1_put_two(p + 10, u.minute());
            detail::asn1_put_two(p + 12, u.second());
            sgcl::detail::copy_bytes(p + 14, fraction, fn);
            p[14 + fn] = 'Z';
        });
    }

    asn1 asn1::_list(uint32_t number, const asn1* first, size_t n, Order sort) noexcept {
        size_t length = 0;
        for (size_t i = 0; i < n; ++i) {
            length += first[i]._bytes.size();
        }
        std::vector<size_t> order;
        order.reserve(n);
        for (size_t i = 0; i < n; ++i) {
            if (first[i]) {
                order.push_back(i);
            }
        }
        // a tag's canonical place (X.680 §8.6): the class, then the number
        auto tag_of = [&](size_t i) {
            return uint64_t(first[i]._flags & 3) << 32 | first[i]._number;
        };
        if (sort == Order::set) {
            std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return tag_of(a) < tag_of(b); });
            bool distinct = true;
            for (size_t k = 1; k < order.size(); ++k) {
                distinct &= tag_of(order[k - 1]) != tag_of(order[k]);
            }
            if (!distinct) {
                sort = Order::set_of;   // a tag twice: no SET, a SET OF
            }
        }
        if (sort == Order::set_of) {
            std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
                return detail::asn1_encoding_less(first[a]._bytes, first[b]._bytes);
            });
        }
        return _make(0, true, number, length, [&](uint8_t* p) {
            for (size_t i : order) {
                auto& b = first[i]._bytes;
                sgcl::detail::copy_bytes(p, b.data(), b.size());
                p += b.size();
            }
        });
    }

    asn1 asn1::explicit_tag(uint32_t number, const asn1& inner, tag_class c) {
        _check_number(number);
        if (!inner) {
            return asn1();
        }
        auto& b = inner._bytes;
        return _make(uint8_t(c), true, number, b.size(), [&](uint8_t* p) {
            sgcl::detail::copy_bytes(p, b.data(), b.size());
        });
    }

    asn1 asn1::implicit_tag(uint32_t number, const asn1& inner, tag_class c) {
        _check_number(number);
        if (!inner) {
            return asn1();
        }
        auto content = inner.content();
        if (c == tag_class::universal) {
            // the content must be what the universal type allows
            return raw(c, number, inner.constructed(), content);
        }
        return _make(uint8_t(c), inner.constructed(), number, content.size(), [&](uint8_t* p) {
            sgcl::detail::copy_bytes(p, content.data(), content.size());
        });
    }

    asn1 asn1::raw(tag_class c, uint32_t number, bool constructed, span<const byte> content) {
        _check_number(number);
        auto e = _make(uint8_t(c), constructed, number, content.size(), [&](uint8_t* p) {
            sgcl::detail::copy_bytes(p, content.data(), content.size());
        });
        auto checked = parse(e._bytes);
        if (!checked) {
            auto m = checked.error().message();
            throw invalid_argument(std::string("sgcl::encoding::asn1::raw: not DER: ") + std::string(m.as_string_view()));
        }
        // a SET in it is taken in the order given, as parse takes it: the
        // protocols of BER (LDAP's SET OF attributes and values) write it so,
        // and set and set_of are the writers of DER's order
        return e;
    }

    expected<asn1, asn1::error> asn1::parse(const slice<const byte>& bytes) noexcept {
        return detail::Asn1Walk::parse(bytes, der);
    }

    expected<asn1, asn1::error> asn1::parse(const slice<const byte>& bytes, const options& o) noexcept {
        return detail::Asn1Walk::parse(bytes, o);
    }

    namespace detail {
        bool asn1_stream_step(vector<byte>& buffer, size_t start, const asn1::options& o, size_t& open, size_t& content, error& e) noexcept {
            auto p = reinterpret_cast<const uint8_t*>(buffer.data()) + start;
            size_t n = buffer.size() - start;
            if (open && n == 2 && p[0] == 0 && p[1] == 0) {
                --open;
                content = 0;
                return true;
            }
            Asn1Header h;
            Asn1Fault fault = Asn1Fault::none;
            // the content is not here yet: the header alone is checked
            if (!asn1_header(p, size_t(-1), o.ber, h, fault)) {
                e = error(fault == Asn1Fault::long_tag || fault == Asn1Fault::length_too_long ? errc::out_of_range : errc::syntax, start, string(asn1_fault_text(fault)));
                return false;
            }
            if (h.indefinite) {
                if (open + 1 > o.max_depth) {
                    e = error(errc::depth_limit, start, string("elements nested deeper than max_depth"));
                    return false;
                }
                ++open;
                content = 0;
                return true;
            }
            if (h.length > o.max_size || buffer.size() + h.length > o.max_size) {
                e = error(errc::limit_exceeded, start, string("an element longer than max_size"));
                return false;
            }
            content = h.length;
            return true;
        }
    }

    expected<asn1, asn1::error> asn1::parse(const io::reader& in) {
        return parse(in, der);
    }

    expected<asn1, asn1::error> asn1::parse(const io::reader& in, const options& o) {
        vector<byte> buffer;
        size_t open = 0;
        auto take = [&](size_t k) -> expected<void, error> {
            size_t at = buffer.size();
            buffer.resize(at + k);
            auto got = io::read_full(in, span<byte>(buffer.data() + at, k));
            if (!got) {
                if (got.error().is_eof()) {
                    return unexpected<error>(error(errc::unexpected_end, at + got.error().count(), string("unexpected end of the stream inside an element")));
                }
                return unexpected<error>(error(got.error(), at + got.error().count()));
            }
            if (*got < k) {
                return unexpected<error>(error(errc::unexpected_end, at, string(at == 0 ? "no element: the stream ended" : "unexpected end of the stream inside an element")));
            }
            return {};
        };
        do {
            size_t start = buffer.size();
            size_t more = 1;
            while (more) {
                if (auto r = take(more); !r) {
                    return unexpected<error>(std::move(r.error()));
                }
                if (!detail::asn1_header_needs(reinterpret_cast<const uint8_t*>(buffer.data()) + start, buffer.size() - start, more)) {
                    more = 0;
                }
            }
            size_t content = 0;
            error e;
            if (!detail::asn1_stream_step(buffer, start, o, open, content, e)) {
                return unexpected<error>(std::move(e));
            }
            while (content) {
                const size_t k = detail::asn1_stream_piece(buffer.size(), content);
                if (auto r = take(k); !r) {
                    return unexpected<error>(std::move(r.error()));
                }
                content -= k;
            }
        } while (open);
        return parse(buffer.as_slice(), o);
    }

    async::task<expected<asn1, asn1::error>> asn1::async_parse(io::reader in, options o) noexcept {
        vector<byte> buffer;
        size_t open = 0;
        do {
            size_t start = buffer.size();
            size_t more = 1;
            while (more) {
                size_t at = buffer.size();
                buffer.resize(at + more);
                auto got = co_await io::async_read_full(in, buffer.as_slice(at, more));
                if (!got) {
                    if (got.error().is_eof()) {
                        co_return unexpected<error>(error(errc::unexpected_end, at + got.error().count(), string("unexpected end of the stream inside an element")));
                    }
                    co_return unexpected<error>(error(got.error(), at + got.error().count()));
                }
                if (*got < more) {
                    co_return unexpected<error>(error(errc::unexpected_end, at, string(at == 0 ? "no element: the stream ended" : "unexpected end of the stream inside an element")));
                }
                if (!detail::asn1_header_needs(reinterpret_cast<const uint8_t*>(buffer.data()) + start, buffer.size() - start, more)) {
                    more = 0;
                }
            }
            size_t content = 0;
            error e;
            if (!detail::asn1_stream_step(buffer, start, o, open, content, e)) {
                co_return unexpected<error>(std::move(e));
            }
            while (content) {
                const size_t k = detail::asn1_stream_piece(buffer.size(), content);
                size_t at = buffer.size();
                buffer.resize(at + k);
                auto got = co_await io::async_read_full(in, buffer.as_slice(at, k));
                if (!got) {
                    if (got.error().is_eof()) {
                        co_return unexpected<error>(error(errc::unexpected_end, at + got.error().count(), string("unexpected end of the stream inside an element")));
                    }
                    co_return unexpected<error>(error(got.error(), at + got.error().count()));
                }
                if (*got < k) {
                    co_return unexpected<error>(error(errc::unexpected_end, at, string("unexpected end of the stream inside an element")));
                }
                content -= k;
            }
        } while (open);
        co_return parse(buffer.as_slice(), o);
    }

    size_t asn1::size() const noexcept {
        if (!constructed()) {
            return 0;
        }
        size_t n = 0;
        size_t end = _bytes.size() - _header;
        for (size_t at = 0; at < end; ++n) {
            auto h = detail::asn1_trusted_header(_p() + _header + at);
            at += h.size + h.length;
        }
        return n;
    }

    asn1 asn1::operator[](size_t index) const noexcept {
        if (!constructed()) {
            return asn1();
        }
        size_t end = _bytes.size() - _header;
        size_t at = 0;
        for (; at < end && index; --index) {
            auto h = detail::asn1_trusted_header(_p() + _header + at);
            at += h.size + h.length;
        }
        if (at >= end) {
            return asn1();
        }
        return _child(at);
    }

    optional<bool> asn1::as_bool() const noexcept {
        if (!_readable_as(uint32_t(type::boolean))) {
            return nullopt;
        }
        auto c = content();
        if (c.size() != 1) {
            return nullopt;
        }
        uint8_t b = uint8_t(c[0]);
        if (!_ber() && b != 0 && b != 0xFF) {
            return nullopt;
        }
        return b != 0;
    }

    optional<int64_t> asn1::as_int() const noexcept {
        if (_bytes.empty() || constructed() || ((_flags & 3) == 0 && _number != uint32_t(type::integer) && _number != uint32_t(type::enumerated))) {
            return nullopt;
        }
        auto c = content();
        auto p = reinterpret_cast<const uint8_t*>(c.data());
        if (!detail::asn1_integer_valid(p, c.size()) || c.size() > 8) {
            return nullopt;
        }
        int64_t v = int8_t(p[0]);
        for (size_t i = 1; i < c.size(); ++i) {
            v = int64_t(uint64_t(v) << 8 | p[i]);
        }
        return v;
    }

    optional<math::big_integer> asn1::as_big_integer() const noexcept {
        if (_bytes.empty() || constructed() || ((_flags & 3) == 0 && _number != uint32_t(type::integer) && _number != uint32_t(type::enumerated))) {
            return nullopt;
        }
        auto c = content();
        auto p = reinterpret_cast<const uint8_t*>(c.data());
        if (!detail::asn1_integer_valid(p, c.size())) {
            return nullopt;
        }
        if (c.size() <= 8) {
            return math::big_integer(*as_int());
        }
        auto magnitude = math::big_integer::from_bytes(c);
        if (p[0] & 0x80) {
            return magnitude - (math::big_integer(1) << uint64_t(8 * c.size()));
        }
        return magnitude;
    }

    optional<slice<const byte>> asn1::_joined() const noexcept {
        size_t total = 0;
        for (auto e : *this) {
            if (!e.is(type::octet_string) || e.constructed()) {
                return nullopt;
            }
            total += e.content().size();
        }
        vector<byte> v;
        sgcl::detail::VectorOverwrite::resize(v, total);
        auto out = reinterpret_cast<uint8_t*>(v.data());
        for (auto e : *this) {
            auto c = e.content();
            sgcl::detail::copy_bytes(out, c.data(), c.size());
            out += c.size();
        }
        return slice<const byte>(v.as_slice());
    }

    optional<slice<const byte>> asn1::as_bytes() const noexcept {
        if (_bytes.empty()) {
            return nullopt;
        }
        if (constructed()) {
            if ((_flags & 3) != 0 && _ber()) {
                return _joined();
            }
            return nullopt;
        }
        if ((_flags & 3) == 0 && _number != uint32_t(type::octet_string)) {
            return nullopt;
        }
        return content();
    }

    optional<asn1> asn1::as_set() const noexcept {
        if (_bytes.empty() || !constructed() || ((_flags & 3) == 0 && _number != uint32_t(type::set))) {
            return nullopt;
        }
        if (_ber()) {
            return *this;
        }
        bool first = true;
        uint64_t prev = 0;
        for (const asn1 c : *this) {
            const uint64_t t = uint64_t(c.cls()) << 32 | c.tag();
            if (!first && t <= prev) {
                return nullopt;   // a tag before the one ahead of it, or the same tag again
            }
            prev = t;
            first = false;
        }
        return *this;
    }

    optional<asn1> asn1::as_set_of() const noexcept {
        if (_bytes.empty() || !constructed() || ((_flags & 3) == 0 && _number != uint32_t(type::set))) {
            return nullopt;
        }
        if (_ber()) {
            return *this;
        }
        slice<const byte> prev;
        bool first = true;
        for (const asn1 c : *this) {
            const slice<const byte> b = c.bytes();
            if (!first && detail::asn1_encoding_less(b, prev)) {
                return nullopt;   // an encoding before the one ahead of it
            }
            prev = b;
            first = false;
        }
        return *this;
    }

    optional<asn1::bits> asn1::as_bits() const noexcept {
        if (!_readable_as(uint32_t(type::bit_string))) {
            return nullopt;
        }
        auto c = content();
        auto p = reinterpret_cast<const uint8_t*>(c.data());
        if (!detail::asn1_bit_string_valid(p, c.size(), _ber())) {
            return nullopt;
        }
        return bits{c.last(c.size() - 1), (c.size() - 1) * 8 - p[0]};
    }

    optional<asn1::oid> asn1::as_oid() const noexcept {
        if (!_readable_as(uint32_t(type::object_identifier))) {
            return nullopt;
        }
        auto c = content();
        oid id;
        if (!detail::Asn1Access::oid_of(reinterpret_cast<const uint8_t*>(c.data()), c.size(), id)) {
            return nullopt;
        }
        return id;
    }

    optional<string> asn1::as_string() const noexcept {
        if (_bytes.empty()) {
            return nullopt;
        }
        slice<const byte> c;
        uint32_t number = _number;
        if ((_flags & 3) != 0) {
            if (constructed()) {
                if (!_ber()) {
                    return nullopt;
                }
                auto j = _joined();
                if (!j) {
                    return nullopt;
                }
                c = *j;
            } else {
                c = content();
            }
            number = uint32_t(type::utf8_string);
        } else {
            if (constructed() || !detail::asn1_is_string(number) || number == uint32_t(type::bit_string) || number == uint32_t(type::octet_string)) {
                return nullopt;
            }
            c = content();
        }
        auto p = reinterpret_cast<const uint8_t*>(c.data());
        size_t n = c.size();
        std::string out;
        switch (number) {
            case uint32_t(type::utf8_string):
                if (!sgcl::utf8::valid(std::string_view(reinterpret_cast<const char*>(p), n))) {
                    return nullopt;
                }
                return string(std::string_view(reinterpret_cast<const char*>(p), n));
            case uint32_t(type::numeric_string):
            case uint32_t(type::printable_string):
            case uint32_t(type::ia5_string):
            case uint32_t(type::visible_string):
            case uint32_t(type::utc_time):
            case uint32_t(type::generalized_time): {
                size_t at;
                errc code;
                if (detail::asn1_check_content(detail::asn1_content_of(number), p, n, _ber(), at, code) && number != uint32_t(type::utc_time) && number != uint32_t(type::generalized_time)) {
                    return nullopt;
                }
                if (detail::asn1_outside_set(p, n, detail::Asn1Ia5) != n) {
                    return nullopt;
                }
                return string(std::string_view(reinterpret_cast<const char*>(p), n));
            }
            case uint32_t(type::bmp_string):
                if (!detail::asn1_bmp(p, n, &out)) {
                    return nullopt;
                }
                return string(out);
            case uint32_t(type::universal_string):
                if (!detail::asn1_ucs4(p, n, &out)) {
                    return nullopt;
                }
                return string(out);
            default:
                // T61String, VideotexString, GraphicString, GeneralString,
                // ObjectDescriptor: ISO 8859-1, as OpenSSL reads them
                out.reserve(n);
                for (size_t i = 0; i < n; ++i) {
                    if (p[i] < 0x80) {
                        out += char(p[i]);
                    } else {
                        out += char(0xC0 | (p[i] >> 6));
                        out += char(0x80 | (p[i] & 0x3F));
                    }
                }
                return string(out);
        }
    }

    optional<time::datetime> asn1::as_time() const noexcept {
        if (_bytes.empty() || constructed()) {
            return nullopt;
        }
        auto c = content();
        auto p = reinterpret_cast<const uint8_t*>(c.data());
        detail::Asn1Time t;
        bool ok;
        if ((_flags & 3) == 0) {
            if (_number != uint32_t(type::utc_time) && _number != uint32_t(type::generalized_time)) {
                return nullopt;
            }
            ok = detail::asn1_time(_number == uint32_t(type::utc_time), p, c.size(), _ber(), t);
        } else {
            ok = detail::asn1_time(false, p, c.size(), _ber(), t) || detail::asn1_time(true, p, c.size(), _ber(), t);
        }
        if (!ok) {
            return nullopt;
        }
        // rules-lint: ok E5: the parsed offset is at most 23:59 (asn1_time), below fixed's bound of a day
        auto zone = t.has_offset ? time::zone::fixed(duration(std::chrono::seconds(t.offset))) : time::zone::utc();
        // within the nanoseconds of 64 bits, the instant exact; past them
        // the end of the range, as from_unix gives it
        if (t.seconds > -9223372036 && t.seconds < 9223372036) {
            return time::datetime::from_unix_nano(t.seconds * 1000000000 + int64_t(t.nanoseconds), zone);
        }
        return time::datetime::from_unix(t.seconds, zone);
    }

    namespace detail {
        const char* asn1_type_name(uint32_t n) noexcept {
            switch (n) {
                case 1: return "BOOLEAN";
                case 2: return "INTEGER";
                case 3: return "BIT STRING";
                case 4: return "OCTET STRING";
                case 5: return "NULL";
                case 6: return "OBJECT IDENTIFIER";
                case 7: return "ObjectDescriptor";
                case 8: return "EXTERNAL";
                case 9: return "REAL";
                case 10: return "ENUMERATED";
                case 11: return "EMBEDDED PDV";
                case 12: return "UTF8String";
                case 13: return "RELATIVE-OID";
                case 16: return "SEQUENCE";
                case 17: return "SET";
                case 18: return "NumericString";
                case 19: return "PrintableString";
                case 20: return "T61String";
                case 21: return "VideotexString";
                case 22: return "IA5String";
                case 23: return "UTCTime";
                case 24: return "GeneralizedTime";
                case 25: return "GraphicString";
                case 26: return "VisibleString";
                case 27: return "GeneralString";
                case 28: return "UniversalString";
                case 29: return "CHARACTER STRING";
                case 30: return "BMPString";
                default: return nullptr;
            }
        }

        void asn1_hex(std::string& s, const uint8_t* p, size_t n) noexcept {
            static constexpr char digits[] = "0123456789abcdef";
            size_t shown = n > 32 ? 32 : n;
            for (size_t i = 0; i < shown; ++i) {
                s += digits[p[i] >> 4];
                s += digits[p[i] & 15];
            }
            if (shown < n) {
                s += "...";
            }
        }

        void asn1_quoted(std::string& s, std::string_view v) noexcept {
            static constexpr char digits[] = "0123456789abcdef";
            s += '"';
            for (char ch : v) {
                auto c = uint8_t(ch);
                if (c == '"' || c == '\\') {
                    s += '\\';
                    s += ch;
                } else if (c < 0x20 || c == 0x7F) {
                    s += "\\x";
                    s += digits[c >> 4];
                    s += digits[c & 15];
                } else {
                    s += ch;
                }
            }
            s += '"';
        }

        void asn1_line(std::string& s, const asn1& e) noexcept {
            uint32_t n = e.tag();
            const char* name = e.cls() == asn1::tag_class::universal ? asn1_type_name(n) : nullptr;
            if (name) {
                s += name;
            } else {
                s += '[';
                switch (e.cls()) {
                    case asn1::tag_class::universal: s += "UNIVERSAL "; break;
                    case asn1::tag_class::application: s += "APPLICATION "; break;
                    case asn1::tag_class::private_use: s += "PRIVATE "; break;
                    case asn1::tag_class::context_specific: break;
                }
                s += std::to_string(n);
                s += ']';
            }
            if (e.constructed()) {
                return;
            }
            auto c = e.content();
            auto p = reinterpret_cast<const uint8_t*>(c.data());
            if (name) {
                switch (n) {
                    case 1:
                        if (auto b = e.as_bool()) {
                            s += *b ? " true" : " false";
                            return;
                        }
                        break;
                    case 2:
                    case 10:
                        if (auto v = e.as_big_integer()) {
                            s += ' ';
                            auto t = v->to_string();
                            s.append(t.data(), t.size());
                            return;
                        }
                        break;
                    case 5:
                        return;
                    case 6:
                        if (auto id = e.as_oid()) {
                            s += ' ';
                            auto t = id->to_string();
                            s.append(t.data(), t.size());
                            return;
                        }
                        break;
                    case 3:
                        if (auto b = e.as_bits()) {
                            s += " (" + std::to_string(b->length) + " bits) ";
                            asn1_hex(s, reinterpret_cast<const uint8_t*>(b->bytes.data()), b->bytes.size());
                            return;
                        }
                        break;
                    case 23:
                    case 24:
                        s += ' ';
                        s.append(reinterpret_cast<const char*>(p), c.size());
                        return;
                    default:
                        if (asn1_is_string(n) && n != 4) {
                            if (auto t = e.as_string()) {
                                s += ' ';
                                asn1_quoted(s, t->as_string_view());
                                return;
                            }
                        }
                        break;
                }
            }
            s += " (" + std::to_string(c.size()) + (c.size() == 1 ? " byte)" : " bytes)");
            if (c.size()) {
                s += ' ';
                asn1_hex(s, p, c.size());
            }
        }
    }

    string asn1::to_string() const noexcept {
        if (!*this) {
            return string();
        }
        std::string s;
        struct Level {
            iterator at;
            iterator end;
        };
        vector<Level> stack;   // iterators hold the element: a managed vector
        detail::asn1_line(s, *this);
        s += '\n';
        if (constructed()) {
            stack.push_back({begin(), end()});
        }
        while (!stack.empty()) {
            Level& l = stack.back();
            if (l.at == l.end) {
                stack.pop_back();
                continue;
            }
            asn1 e = *l.at;
            ++l.at;
            s.append(2 * stack.size(), ' ');
            detail::asn1_line(s, e);
            s += '\n';
            if (e.constructed()) {
                stack.push_back({e.begin(), e.end()});
            }
        }
        return string(s);
    }

    asn1::oid::oid(std::initializer_list<uint64_t> arcs) {
        if (arcs.size() < 2) {
            throw invalid_argument("sgcl::encoding::asn1::oid: fewer than two arcs");
        }
        auto it = arcs.begin();
        uint64_t a = it[0], b = it[1];
        if (a > 2 || (a < 2 && b > 39)) {
            throw invalid_argument("sgcl::encoding::asn1::oid: a first arc past 2 or a second past 39");
        }
        auto put = [&](unsigned __int128 v) {
            uint8_t rev[19];
            size_t n = 0;
            do {
                rev[n++] = uint8_t(v & 0x7F);
                v >>= 7;
            } while (v);
            if (_size + n > max_size) {
                throw invalid_argument("sgcl::encoding::asn1::oid: more than 63 bytes of DER");
            }
            for (size_t i = 0; i < n; ++i) {
                _bytes[_size++] = uint8_t(rev[n - 1 - i] | (i + 1 < n ? 0x80 : 0));
            }
        };
        put((unsigned __int128)a * 40 + b);
        for (size_t i = 2; i < arcs.size(); ++i) {
            put(it[i]);
        }
    }

    expected<asn1::oid, asn1::error> asn1::oid::parse(string_view text) noexcept {
        oid id;
        size_t size = 0;
        size_t at = 0;
        bool limit = false;
        if (!detail::asn1_oid_from_text(text, id._bytes, max_size, size, limit, at)) {
            if (limit) {
                return unexpected<error>(error(errc::limit_exceeded, at, string("an OBJECT IDENTIFIER of more than 63 bytes of DER")));
            }
            return unexpected<error>(error(errc::syntax, at, string("not an OBJECT IDENTIFIER")));
        }
        id._size = uint8_t(size);
        return id;
    }

    size_t asn1::oid::size() const noexcept {
        if (!_size) {
            return 0;
        }
        size_t n = 1;
        for (size_t i = 0; i < _size; ++i) {
            n += (_bytes[i] & 0x80) == 0;
        }
        return n;
    }

    optional<uint64_t> asn1::oid::arc(size_t index) const noexcept {
        size_t at = 0;
        size_t arc = 0;
        while (at < _size) {
            size_t start = at;
            while (_bytes[at] & 0x80) {
                ++at;
            }
            ++at;
            bool big = at - start > 18;   // past 126 bits
            unsigned __int128 v = 0;
            if (!big) {
                for (size_t i = start; i < at; ++i) {
                    v = v << 7 | (_bytes[i] & 0x7F);
                }
            }
            if (arc == 0) {
                // the first subidentifier holds two arcs: 40 · first + second
                uint64_t first = big || v >= 80 ? 2 : v >= 40 ? 1 : 0;
                if (index == 0) {
                    return first;
                }
                if (index == 1) {
                    unsigned __int128 second = v - first * 40;
                    return big || (second >> 64) ? nullopt : optional<uint64_t>(uint64_t(second));
                }
                arc = 2;
                continue;
            }
            if (arc == index) {
                return big || (v >> 64) ? nullopt : optional<uint64_t>(uint64_t(v));
            }
            ++arc;
        }
        return nullopt;
    }

    string asn1::oid::to_string() const noexcept {
        std::string s;
        size_t at = 0;
        bool first = true;
        while (at < _size) {
            size_t start = at;
            while (_bytes[at] & 0x80) {
                ++at;
            }
            ++at;
            if (first) {
                // the first subidentifier: 40 · first arc + second arc
                uint64_t lead = 0;
                if (at - start <= 9) {
                    for (size_t i = start; i < at; ++i) {
                        lead = lead << 7 | (_bytes[i] & 0x7F);
                    }
                }
                bool big = at - start > 9;
                uint32_t a = big || lead >= 80 ? 2 : lead >= 40 ? 1 : 0;
                s += char('0' + a);
                s += '.';
                detail::asn1_arc_text(_bytes + start, at - start, a * 40, s);
                first = false;
            } else {
                s += '.';
                detail::asn1_arc_text(_bytes + start, at - start, 0, s);
            }
        }
        return string(s);
    }
}

namespace sgcl::inline v1::encoding {
    bool operator==(const asn1& a, const asn1& b) noexcept {
        return a._bytes.size() == b._bytes.size()
            && (a._bytes.empty() || std::memcmp(a._bytes.data(), b._bytes.data(), a._bytes.size()) == 0);
    }

    void format_value(txt::format_sink& out, const asn1::oid& id, const txt::format_spec& spec) noexcept {
        auto s = id.to_string();
        txt::write_padded(out, s.as_string_view(), spec);
    }

    void asn1::_check_number(uint32_t number) {
        if (number >= (1u << 28)) {
            throw invalid_argument("sgcl::encoding::asn1: a tag number past 2^28");
        }
    }

    asn1 asn1::boolean(bool value) noexcept {
        return _make(0, false, uint32_t(type::boolean), 1, [&](uint8_t* p) {
            p[0] = value ? 0xFF : 0x00;
        });
    }

    asn1 asn1::octet_string(span<const byte> bytes) noexcept {
        return _make(0, false, uint32_t(type::octet_string), bytes.size(), [&](uint8_t* p) {
            sgcl::detail::copy_bytes(p, bytes.data(), bytes.size());
        });
    }

    bool asn1::oid::starts_with(const oid& prefix) const noexcept {
        // the prefix's last byte ends an arc, so a prefix of the bytes is
        // one of the arcs (the order of the bytes is the order of the arcs)
        return prefix._size <= _size && std::memcmp(prefix._bytes, _bytes, prefix._size) == 0;
    }
}

namespace sgcl::inline v1::encoding {
    asn1 asn1::sequence(const vector<asn1>& elements) noexcept {
        return _list(uint32_t(type::sequence), elements.data(), elements.size(), Order::given);
    }

    asn1 asn1::set(const vector<asn1>& elements) noexcept {
        return _list(uint32_t(type::set), elements.data(), elements.size(), Order::set);
    }

    asn1 asn1::set_of(const vector<asn1>& elements) noexcept {
        return _list(uint32_t(type::set), elements.data(), elements.size(), Order::set_of);
    }

    async::task<expected<asn1, asn1::error>> asn1::async_parse(io::reader in) noexcept {
        return async_parse(std::move(in), der);
    }
}
