//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/encoding/mime.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/root_ptr.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/mime.h>
#include <src/encoding/mime_state.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::encoding {
    namespace detail {
        bool mime_is_token(std::string_view s) noexcept {
            if (s.empty()) {
                return false;
            }
            bool ok = true;
            for (char c : s) {
                ok &= mime_token_char(c);
            }
            return ok;
        }

        std::string mime_lowered(std::string_view s) {
            std::string r(s);
            for (char& c : r) {
                c = mime_lower(c);
            }
            return r;
        }

        bool mime_iequal(std::string_view a, std::string_view b) noexcept {
            if (a.size() != b.size()) {
                return false;
            }
            for (size_t i = 0; i < a.size(); ++i) {
                if (mime_lower(a[i]) != mime_lower(b[i])) {
                    return false;
                }
            }
            return true;
        }

        auto MimeAccess::make(string type, string subtype, vector<mime::parameter> params) noexcept -> mime {
            mime m;
            m._data = make_tracked<MimeData>(MimeData{std::move(type), std::move(subtype), sgcl::detail::VectorRelease::release(params)});
            return m;
        }

        bool mime_piece_before(const MimePiece& a, const MimePiece& b) noexcept {
            if (int c = a.name.compare(b.name)) {
                return c < 0;
            }
            if (a.section != b.section) {
                return a.section < b.section;
            }
            if (a.extended != b.extended) {
                return b.extended;
            }
            return a.at < b.at;
        }

        const MimePiece* mime_named_twice(const std::vector<MimePiece>& sorted) noexcept {
            const MimePiece* first = nullptr;
            auto twice = [&](const MimePiece& p) noexcept {
                if (!first || p.at < first->at) {
                    first = &p;
                }
            };
            const size_t n = sorted.size();
            for (size_t a = 0; a < n;) {
                const MimePiece& head = sorted[a];
                auto same = [&](const MimePiece& q) noexcept {
                    return q.section == head.section && q.extended == head.extended && q.name == head.name;
                };
                size_t b = a + 1;
                for (; b < n && same(sorted[b]); ++b) {
                    if (sorted[b].value != head.value) {
                        twice(sorted[b]);   // the first in the text of this piece's other values
                        break;
                    }
                }
                while (b < n && same(sorted[b])) {
                    ++b;
                }
                if (head.section >= 0 && !head.extended && b < n && sorted[b].extended &&
                    sorted[b].section == head.section && sorted[b].name == head.name) {
                    twice(head.at < sorted[b].at ? sorted[b] : head);
                }
                a = b;
            }
            return first;
        }

        bool mime_percent_decode(std::string_view s, std::string& out) {
            for (size_t i = 0; i < s.size(); ++i) {
                if (s[i] != '%') {
                    out += s[i];
                    continue;
                }
                const int h = i + 1 < s.size() ? mime_hex(s[i + 1]) : -1;
                const int l = i + 2 < s.size() ? mime_hex(s[i + 2]) : -1;
                if (h < 0 || l < 0) {
                    return false;
                }
                out += char(h * 16 + l);
                i += 2;
            }
            return true;
        }

        optional<std::string> mime_extended(std::string_view v) {
            size_t q1 = v.find('\'');
            if (q1 == std::string_view::npos) {
                return nullopt;
            }
            size_t q2 = v.find('\'', q1 + 1);
            if (q2 == std::string_view::npos) {
                return nullopt;
            }
            std::string_view cs = v.substr(0, q1);
            if (!mime_iequal(cs, "utf-8") && !mime_iequal(cs, "us-ascii")) {
                return nullopt;
            }
            std::string out;
            if (!mime_percent_decode(v.substr(q2 + 1), out)) {
                return nullopt;
            }
            return out;
        }

        bool mime_read_pieces(std::string_view s, size_t i, std::vector<MimePiece>& pieces, MimeParse& e) {
            const size_t n = s.size();
            size_t from = i;
            while (i < n) {
                if (s[i] != ';') {
                    return e.fail(errc::syntax, i, "expected ';' before a parameter");
                }
                ++i;
                while (i < n && mime_space(s[i])) {
                    ++i;
                }
                if (i == n) {
                    break;   // a ';' at the end, as Go takes it
                }
                const size_t name_at = i;
                from = i;
                while (i < n && mime_token_char(s[i])) {
                    ++i;
                }
                if (i == from) {
                    return e.fail(errc::syntax, i, "expected the name of a parameter, a token");
                }
                std::string name = mime_lowered(s.substr(from, i - from));
                while (i < n && mime_space(s[i])) {
                    ++i;
                }
                if (i >= n || s[i] != '=') {
                    return e.fail(errc::syntax, i, "expected '=' after the name of a parameter");
                }
                ++i;
                while (i < n && mime_space(s[i])) {
                    ++i;
                }
                std::string value;
                if (i < n && s[i] == '"') {
                    ++i;
                    bool closed = false;
                    while (i < n) {
                        char c = s[i];
                        if (c == '"') {
                            closed = true;
                            ++i;
                            break;
                        }
                        if (c == '\\' && i + 1 < n) {
                            if (s[i + 1] == '\r' || s[i + 1] == '\n') {
                                return e.fail(errc::syntax, i + 1, "a line break in a quoted value");
                            }
                            value += s[i + 1];
                            i += 2;
                            continue;
                        }
                        if (c == '\r' || c == '\n') {
                            return e.fail(errc::syntax, i, "a line break in a quoted value");
                        }
                        value += c;
                        ++i;
                    }
                    if (!closed) {
                        return e.fail(errc::unexpected_end, n, "a quoted value without its closing quote");
                    }
                } else {
                    from = i;
                    while (i < n && mime_token_char(s[i])) {
                        ++i;
                    }
                    if (i == from) {
                        return e.fail(errc::syntax, i, "expected the value of a parameter, a token or a quoted string");
                    }
                    value.assign(s.substr(from, i - from));
                }
                while (i < n && mime_space(s[i])) {
                    ++i;
                }
                MimePiece p;
                p.at = name_at;
                if (!name.empty() && name.back() == '*') {
                    p.extended = true;
                    name.pop_back();
                }
                if (auto star = name.find('*'); star != std::string::npos) {
                    std::string_view digits = std::string_view(name).substr(star + 1);
                    int section = 0;
                    bool ok = !digits.empty() && digits.size() <= 4 && (digits.size() == 1 || digits[0] != '0');
                    for (size_t k = 0; ok && k < digits.size(); ++k) {
                        ok = digits[k] >= '0' && digits[k] <= '9';
                        section = section * 10 + (digits[k] - '0');
                    }
                    if (ok) {
                        p.section = section;
                        name.resize(star);
                    }
                }
                p.name = std::move(name);
                p.value = std::move(value);
                if (p.name.empty() || p.name.find('*') != std::string::npos) {
                    continue;   // "*=" with no name, or name*N with a section RFC 2231 does not write (a zero before it): not read, as Go
                }
                pieces.push_back(std::move(p));
            }
            return true;
        }

        bool mime_read(std::string_view s, std::string& type, std::string& subtype,
                              std::vector<pair<std::string, std::string>>& params, MimeParse& e) {
            size_t i = 0;
            const size_t n = s.size();
            while (i < n && mime_space(s[i])) {
                ++i;
            }
            size_t from = i;
            while (i < n && mime_token_char(s[i])) {
                ++i;
            }
            if (i == from) {
                return e.fail(errc::syntax, i, i < n ? "expected the type, a token" : "no media type");
            }
            type = mime_lowered(s.substr(from, i - from));
            if (i >= n || s[i] != '/') {
                return e.fail(errc::syntax, i, "expected '/' after the type");
            }
            ++i;
            from = i;
            while (i < n && mime_token_char(s[i])) {
                ++i;
            }
            if (i == from) {
                return e.fail(errc::syntax, i, "expected the subtype, a token");
            }
            subtype = mime_lowered(s.substr(from, i - from));
            while (i < n && mime_space(s[i])) {
                ++i;
            }
            // the pieces of the parameters, then sorted into the joining's
            // order (mime_piece_before): a name's pieces side by side, its
            // plain and extended values and its sections in the order the
            // joining asks for them, the same piece given twice together. A
            // sort of the pieces, no table per text: n log n in the
            // parameters, and a text of one parameter costs no more than its
            // piece (a piece looked for among all of them was quadratic)
            std::vector<MimePiece> pieces;
            const bool read = mime_read_pieces(s, i, pieces, e);
            std::sort(pieces.begin(), pieces.end(), mime_piece_before);
            // a parameter of two values comes before a failure later in the text
            if (const MimePiece* p = mime_named_twice(pieces)) {
                e.why = "the parameter '" + p->name + "' named twice";
                return e.fail(errc::duplicate_key, p->at);
            }
            if (!read) {
                return false;
            }
            // each name once, in the order of its first piece: the extended
            // single form, else the continuations from 0 in order (each one
            // extended decoded with the charset of the first), else the
            // plain value; the value is left on the name's first piece and
            // taken out in the text's order at the end
            const size_t given = params.size();   // a name of these is not added again
            const size_t count = pieces.size();
            size_t names = 0;   // one name's value needs no sort into the text's order
            for (size_t a = 0; a < count; ++names) {
                const std::string& name = pieces[a].name;
                size_t b = a + 1;
                size_t first = a;
                for (; b < count && pieces[b].name == name; ++b) {
                    first = pieces[b].at < pieces[first].at ? b : first;
                }
                bool seen = false;
                for (size_t q = 0; q < given; ++q) {
                    seen |= params[q].first == name;
                }
                if (seen) {
                    a = b;
                    continue;
                }
                // [a, b): the name's pieces; plain, single, then the sections
                MimePiece* plain = nullptr;
                const MimePiece* single = nullptr;
                size_t c = a;
                if (c < b && pieces[c].section < 0 && !pieces[c].extended) {
                    plain = &pieces[c];
                }
                while (c < b && pieces[c].section < 0 && !pieces[c].extended) {
                    ++c;
                }
                if (c < b && pieces[c].section < 0) {
                    single = &pieces[c];
                }
                while (c < b && pieces[c].section < 0) {
                    ++c;
                }
                // the value goes onto the name's first piece, once made
                // whole (it may be made of that piece)
                MimePiece& out = pieces[first];
                bool has = false;
                if (single) {
                    if (auto v = mime_extended(single->value)) {
                        out.value = std::move(*v);
                        has = true;
                    }
                }
                if (!has && c < b && pieces[c].section == 0) {
                    // a section is plain or extended, not both
                    // (mime_named_twice), and the same piece again has the
                    // same value
                    std::string joined;
                    bool ok = true;
                    for (int section = 0; ok && c < b && pieces[c].section == section; ++section) {
                        const MimePiece& piece = pieces[c];
                        if (piece.extended) {
                            if (section == 0) {
                                std::string_view v = piece.value;
                                size_t q1 = v.find('\'');
                                size_t q2 = q1 == std::string_view::npos ? q1 : v.find('\'', q1 + 1);
                                std::string_view cs = v.substr(0, q1);
                                ok = q2 != std::string_view::npos && (mime_iequal(cs, "utf-8") || mime_iequal(cs, "us-ascii")) &&
                                     mime_percent_decode(v.substr(q2 + 1), joined);
                            } else {
                                ok = mime_percent_decode(piece.value, joined);
                            }
                        } else {
                            joined += piece.value;
                        }
                        while (c < b && pieces[c].section == section) {
                            ++c;
                        }
                    }
                    if (ok) {
                        out.value = std::move(joined);
                        has = true;
                    }
                }
                // an extended value that does not decode (another charset,
                // a % without two digits) gives way to the plain one
                if (!has && plain) {
                    if (plain != &out) {
                        out.value = std::move(plain->value);
                    }
                    has = true;
                }
                out.taken = has;
                a = b;
            }
            if (names > 1) {
                std::sort(pieces.begin(), pieces.end(), [](const MimePiece& x, const MimePiece& y) noexcept { return x.at < y.at; });
            }
            for (auto& p : pieces) {
                if (p.taken) {
                    params.emplace_back(std::move(p.name), std::move(p.value));
                }
            }
            return true;
        }

        void mime_write_param(std::string& out, std::string_view name, std::string_view value, const char* separator, bool in_url) {
            out += separator;
            // a line break has no place in a quoted value, and in a data:
            // URL a ',' ends the type, a '#' the URL, and a control has none: those take
            // the extended form too
            bool ascii = true;
            for (char c : value) {
                ascii &= uint8_t(c) < 0x80 && c != '\r' && c != '\n' && (!in_url || (c != ',' && c != '#' && uint8_t(c) >= 0x20 && c != 0x7F));
            }
            if (!ascii) {
                static constexpr char Hex[] = "0123456789ABCDEF";
                out.append(name);
                out += "*=utf-8''";
                for (char c : value) {
                    uint8_t b = uint8_t(c);
                    if (mime_token_char(c) && c != '*' && c != '\'' && c != '%' && c != '#') {
                        out += c;
                    } else {
                        out += '%';
                        out += Hex[b >> 4];
                        out += Hex[b & 15];
                    }
                }
                return;
            }
            out.append(name);
            out += '=';
            if (mime_is_token(value)) {
                out.append(value);
                return;
            }
            out += '"';
            for (char c : value) {
                if (c == '"' || c == '\\') {
                    out += '\\';
                }
                out += c;
            }
            out += '"';
        }

        const char* mime_type_of_extension(std::string_view e) noexcept {
            char lower[16];
            if (e.empty() || e.size() > sizeof lower) {
                return nullptr;
            }
            for (size_t i = 0; i < e.size(); ++i) {
                lower[i] = mime_lower(e[i]);
            }
            const std::string_view x(lower, e.size());
            for (size_t h = mime_extension_hash(x) & (MimeExtensionIndex::Slots - 1);; h = (h + 1) & (MimeExtensionIndex::Slots - 1)) {
                const uint8_t k = MimeIndex.slot[h];
                if (!k) {
                    return nullptr;
                }
                if (MimeExtensions[k - 1].ext == x) {
                    return MimeExtensions[k - 1].type;
                }
            }
        }

        std::string_view mime_extension_of(std::string_view name) noexcept {
            for (size_t i = name.size(); i-- > 0;) {
                const char c = name[i];
                if (c == '.') {
                    return name.substr(i + 1);
                }
                if (c == '/' || c == '\\') {
                    break;
                }
            }
            return {};
        }

        bool sniff_html(std::string_view d, size_t at, std::string_view upper) noexcept {
            if (d.size() < at + upper.size() + 1) {
                return false;
            }
            bool ok = true;
            for (size_t i = 0; i < upper.size(); ++i) {
                uint8_t c = uint8_t(d[at + i]);
                uint8_t p = uint8_t(upper[i]);
                ok &= ((p >= 'A' && p <= 'Z') ? (c & 0xDF) : c) == p;
            }
            uint8_t t = uint8_t(d[at + upper.size()]);
            return ok && (t == 0x20 || t == 0x3E);
        }

        bool sniff_mp4(std::string_view d) noexcept {
            if (d.size() < 12) {
                return false;
            }
            const uint32_t box = uint32_t(uint8_t(d[0])) << 24 | uint32_t(uint8_t(d[1])) << 16 | uint32_t(uint8_t(d[2])) << 8 | uint8_t(d[3]);
            if (box > d.size() || box % 4 != 0 || box < 12) {
                return false;
            }
            if (d.substr(4, 4) != "ftyp") {
                return false;
            }
            if (d.substr(8, 3) == "mp4") {
                return true;
            }
            for (size_t at = 16; at + 3 <= box; at += 4) {
                if (d.substr(at, 3) == "mp4") {
                    return true;
                }
            }
            return false;
        }

        bool sniff_webm(std::string_view d) noexcept {
            if (d.size() < 4 || !sniff_exact(d, 0, "\x1A\x45\xDF\xA3")) {
                return false;
            }
            size_t at = 4;
            while (at < d.size() && at < 38) {
                if (at + 1 < d.size() && uint8_t(d[at]) == 0x42 && uint8_t(d[at + 1]) == 0x82) {
                    at += 2;
                    if (at >= d.size()) {
                        return false;
                    }
                    // the size of the element, a variable-length integer:
                    // its length is one more than the zero bits before the
                    // first one of its first byte
                    size_t width = 1;
                    uint8_t mask = 0x80;
                    while (width < 8 && (uint8_t(d[at]) & mask) == 0) {
                        mask >>= 1;
                        ++width;
                    }
                    at += width;
                    if (at + 4 > d.size()) {
                        return false;
                    }
                    return d.substr(at, 4) == "webm";
                }
                ++at;
            }
            return false;
        }

        const char* sniff_type(std::string_view d) noexcept {
            if (d.size() > 512) {
                d = d.substr(0, 512);
            }
            // the scriptable types: HTML and XML after white space, PDF
            size_t ws = 0;
            while (ws < d.size() && sniff_space(uint8_t(d[ws]))) {
                ++ws;
            }
            static constexpr std::string_view Html[] = {
                "<!DOCTYPE HTML", "<HTML", "<HEAD", "<SCRIPT", "<IFRAME", "<H1", "<DIV", "<FONT",
                "<TABLE", "<A", "<STYLE", "<TITLE", "<B", "<BODY", "<BR", "<P", "<!--",
            };
            for (auto h : Html) {
                if (sniff_html(d, ws, h)) {
                    return "text/html; charset=utf-8";
                }
            }
            if (sniff_exact(d, ws, "<?xml")) {
                return "text/xml; charset=utf-8";
            }
            if (sniff_exact(d, 0, "%PDF-")) {
                return "application/pdf";
            }
            if (sniff_exact(d, 0, "%!PS-Adobe-")) {
                return "application/postscript";
            }
            // the byte order marks
            if (sniff_exact(d, 0, "\xFE\xFF")) {
                return "text/plain; charset=utf-16be";
            }
            if (sniff_exact(d, 0, "\xFF\xFE")) {
                return "text/plain; charset=utf-16le";
            }
            if (sniff_exact(d, 0, "\xEF\xBB\xBF")) {
                return "text/plain; charset=utf-8";
            }
            // images
            if (sniff_exact(d, 0, std::string_view("\x00\x00\x01\x00", 4)) || sniff_exact(d, 0, std::string_view("\x00\x00\x02\x00", 4))) {
                return "image/x-icon";
            }
            if (sniff_exact(d, 0, "BM")) {
                return "image/bmp";
            }
            if (sniff_exact(d, 0, "GIF87a") || sniff_exact(d, 0, "GIF89a")) {
                return "image/gif";
            }
            if (sniff_exact(d, 0, "RIFF") && sniff_exact(d, 8, "WEBPVP")) {
                return "image/webp";
            }
            if (sniff_exact(d, 0, "\x89PNG\x0D\x0A\x1A\x0A")) {
                return "image/png";
            }
            if (sniff_exact(d, 0, "\xFF\xD8\xFF")) {
                return "image/jpeg";
            }
            // audio and video
            if (sniff_exact(d, 0, ".snd")) {
                return "audio/basic";
            }
            if (sniff_exact(d, 0, "FORM") && sniff_exact(d, 8, "AIFF")) {
                return "audio/aiff";
            }
            if (sniff_exact(d, 0, "ID3")) {
                return "audio/mpeg";
            }
            if (sniff_exact(d, 0, std::string_view("OggS\x00", 5))) {
                return "application/ogg";
            }
            if (sniff_exact(d, 0, std::string_view("MThd\x00\x00\x00\x06", 8))) {
                return "audio/midi";
            }
            if (sniff_exact(d, 0, "RIFF") && sniff_exact(d, 8, "AVI ")) {
                return "video/avi";
            }
            if (sniff_exact(d, 0, "RIFF") && sniff_exact(d, 8, "WAVE")) {
                return "audio/wave";
            }
            if (sniff_mp4(d)) {
                return "video/mp4";
            }
            if (sniff_webm(d)) {
                return "video/webm";
            }
            // fonts
            if (sniff_exact(d, 34, "LP")) {
                return "application/vnd.ms-fontobject";
            }
            if (sniff_exact(d, 0, std::string_view("\x00\x01\x00\x00", 4))) {
                return "font/ttf";
            }
            if (sniff_exact(d, 0, "OTTO")) {
                return "font/otf";
            }
            if (sniff_exact(d, 0, "ttcf")) {
                return "font/collection";
            }
            if (sniff_exact(d, 0, "wOFF")) {
                return "font/woff";
            }
            if (sniff_exact(d, 0, "wOF2")) {
                return "font/woff2";
            }
            // archives
            if (sniff_exact(d, 0, "\x1F\x8B\x08")) {
                return "application/x-gzip";
            }
            if (sniff_exact(d, 0, "PK\x03\x04")) {
                return "application/zip";
            }
            if (sniff_exact(d, 0, std::string_view("Rar!\x1A\x07\x00", 7)) || sniff_exact(d, 0, std::string_view("Rar!\x1A\x07\x01\x00", 8))) {
                return "application/x-rar-compressed";
            }
            if (sniff_exact(d, 0, std::string_view("\x00" "asm", 4))) {
                return "application/wasm";
            }
            // text, or not: a binary data byte is a control but TAB LF FF CR
            // and ESC
            static constexpr struct BinaryTable {
                bool v[256] = {};
                constexpr BinaryTable() noexcept {
                    for (int c = 0; c <= 0x08; ++c) {
                        v[c] = true;
                    }
                    v[0x0B] = true;
                    for (int c = 0x0E; c <= 0x1A; ++c) {
                        v[c] = true;
                    }
                    for (int c = 0x1C; c <= 0x1F; ++c) {
                        v[c] = true;
                    }
                }
            } Binary{};
            bool binary = false;
            for (char c : d) {
                binary |= Binary.v[uint8_t(c)];
            }
            return binary ? "application/octet-stream" : "text/plain; charset=utf-8";
        }

        string mime_interned(const char* literal) noexcept {
            static thread_local optional<root_ptr<MimeStrings>> table;
            if (!table) {
                table.emplace(make_tracked<MimeStrings>());
            }
            MimeStrings& t = **table;
            size_t h = (reinterpret_cast<uintptr_t>(literal) >> 3) * 0x9E3779B97F4A7C15ull >> 56;
            for (size_t k = 0; k < MimeStrings::Slots; ++k, h = (h + 1) & (MimeStrings::Slots - 1)) {
                if (t.keys[h] == literal) {
                    return t.values[h];
                }
                if (!t.keys[h]) {
                    t.values[h] = string(literal);
                    t.keys[h] = literal;
                    return t.values[h];
                }
            }
            return string(literal);
        }

        std::string_view url_trim(std::string_view s) noexcept {
            while (!s.empty() && url_space(s.front())) {
                s.remove_prefix(1);
            }
            while (!s.empty() && url_space(s.back())) {
                s.remove_suffix(1);
            }
            return s;
        }
    }

    mime::mime() noexcept
    : _data(make_tracked<detail::MimeData>()) {
    }

    mime::mime(string_view text)
    : mime(parse(text).value()) {
    }

    expected<mime, mime::error> mime::parse(string_view text) noexcept {
        std::string type, subtype;
        std::vector<pair<std::string, std::string>> read;
        detail::MimeParse e;
        if (!detail::mime_read(text, type, subtype, read, e)) {
            return unexpected<error>(error(e.code, e.at, string(e.why)));
        }
        vector<parameter> params;
        params.reserve(read.size());
        for (auto& [n, v] : read) {
            params.push_back(parameter{string(n), string(v)});
        }
        return detail::MimeAccess::make(string(type), string(subtype), std::move(params));
    }

    string mime::essence_of(string_view content_type) noexcept {
        std::string_view v = content_type;
        v = v.substr(0, v.find(';'));
        while (!v.empty() && detail::mime_space(v.front())) {
            v.remove_prefix(1);
        }
        while (!v.empty() && detail::mime_space(v.back())) {
            v.remove_suffix(1);
        }
        return string(detail::mime_lowered(v));
    }

    vector<string> mime::extensions_by_type(string_view type) noexcept {
        const string e = essence_of(type);
        vector<string> out;
        for (const auto& x : detail::MimeExtensions) {
            std::string_view t = x.type;
            if (t.substr(0, t.find(';')) == e.as_string_view()) {
                out.push_back(string::concat(".", x.ext));
            }
        }
        return out;
    }

    string mime::type() const noexcept {
        return _data->type;
    }

    string mime::subtype() const noexcept {
        return _data->subtype;
    }

    string mime::essence() const noexcept {
        if (_data->type.empty()) {
            return string();
        }
        std::string s(_data->type.as_string_view());
        s += '/';
        s += _data->subtype.as_string_view();
        return string(s);
    }

    slice<const mime::parameter> mime::params() const noexcept {
        return _data->params;   // the buffer's: the parameters live as long as the slice
    }

    optional<string> mime::param(string_view name) const noexcept {
        for (const parameter& p : _data->params) {
            if (detail::mime_iequal(p.name.as_string_view(), name)) {
                return p.value;
            }
        }
        return nullopt;
    }

    bool mime::empty() const noexcept {
        return _data->type.empty();
    }

    mime mime::with_param(string_view name, const string& value) const {
        if (!detail::mime_is_token(name)) {
            throw invalid_argument("sgcl::encoding::mime::with_param: a name that is not a token");
        }
        string lower(detail::mime_lowered(name));
        vector<parameter> params;
        bool set = false;
        for (const parameter& p : _data->params) {
            if (p.name == lower) {
                params.push_back(parameter{lower, value});
                set = true;
            } else {
                params.push_back(p);
            }
        }
        if (!set) {
            params.push_back(parameter{lower, value});
        }
        return detail::MimeAccess::make(_data->type, _data->subtype, std::move(params));
    }

    mime mime::without_param(string_view name) const noexcept {
        vector<parameter> params;
        for (const parameter& p : _data->params) {
            if (!detail::mime_iequal(p.name.as_string_view(), name)) {
                params.push_back(p);
            }
        }
        return detail::MimeAccess::make(_data->type, _data->subtype, std::move(params));
    }

    string mime::to_string() const noexcept {
        if (_data->type.empty()) {
            return string();
        }
        std::string s(_data->type.as_string_view());
        s += '/';
        s += _data->subtype.as_string_view();
        for (const parameter& p : _data->params) {
            detail::mime_write_param(s, p.name.as_string_view(), p.value.as_string_view(), "; ");
        }
        return string(s);
    }

    bool operator==(const mime& a, const mime& b) noexcept {
        const auto& x = *a._data;
        const auto& y = *b._data;
        if (x.type != y.type || x.subtype != y.subtype || x.params.size() != y.params.size()) {
            return false;
        }
        for (const mime::parameter& p : x.params) {
            auto v = b.param(p.name);
            if (!v || *v != p.value) {
                return false;
            }
        }
        return true;
    }

    data_url::data_url(const mime& type, span<const byte> bytes) noexcept
    : _data(make_tracked<detail::DataUrlData>(detail::DataUrlData{type, vector<byte>(bytes.begin(), bytes.end())})) {
    }

    data_url::data_url(string_view text)
    : data_url(parse(text).value()) {
    }

    namespace detail {
        bool data_url_read(std::string_view s, std::string& type_text, vector<byte>& bytes, error& failed) {
            // the scheme, in any case, after the C0 controls and spaces the
            // URL parser trims
            size_t lead = 0;
            while (lead < s.size() && uint8_t(s[lead]) <= 0x20) {
                ++lead;
            }
            if (s.size() < lead + 5 || !mime_iequal(s.substr(lead, 5), "data:")) {
                failed = error(errc::syntax, lead, string("not a data: URL"));
                return false;
            }
            const size_t start = lead + 5;
            std::string_view rest = s.substr(start);
            rest = rest.substr(0, rest.find('#'));
            size_t at = start;
            while (!rest.empty() && url_space(rest.front())) {
                rest.remove_prefix(1);
                ++at;
            }
            while (!rest.empty() && url_space(rest.back())) {
                rest.remove_suffix(1);
            }
            const size_t comma = rest.find(',');
            if (comma == std::string_view::npos) {
                failed = error(errc::syntax, at + rest.size(), string("a data: URL without ','"));
                return false;
            }
            std::string_view type = url_trim(rest.substr(0, comma));
            const std::string_view encoded = rest.substr(comma + 1);
            const size_t body_at = at + comma + 1;
            // ";base64" at the end of the type, spaces before base64 allowed
            bool base64_body = false;
            if (type.size() >= 6 && mime_iequal(type.substr(type.size() - 6), "base64")) {
                std::string_view before = type.substr(0, type.size() - 6);
                while (!before.empty() && before.back() == ' ') {
                    before.remove_suffix(1);
                }
                if (!before.empty() && before.back() == ';') {
                    before.remove_suffix(1);
                    type = before;
                    base64_body = true;
                }
            }
            type_text.assign(type);
            if (!type_text.empty() && type_text.front() == ';') {
                type_text.insert(0, "text/plain");
            }
            // the body percent-decoded (%XX of two hexadecimal digits, any
            // other character as it is) and, for base64, without white
            // space; a body with neither is read where it lies
            int special = 0;
            for (char c : encoded) {
                special |= int(c == '%') | (int(base64_body) & int(url_space(c)));
            }
            const bool plain = !special;
            std::string body;
            if (!plain) {
                body.reserve(encoded.size());
                for (size_t i = 0; i < encoded.size(); ++i) {
                    const int h = encoded[i] == '%' && i + 2 < encoded.size() ? mime_hex(encoded[i + 1]) : -1;
                    const int l = h >= 0 ? mime_hex(encoded[i + 2]) : -1;
                    if (l >= 0) {
                        body += char(h * 16 + l);
                        i += 2;
                    } else if (!base64_body || !url_space(encoded[i])) {
                        body += encoded[i];
                    }
                }
                if (base64_body) {
                    // white space a percent form gave
                    body.erase(std::remove_if(body.begin(), body.end(), url_space), body.end());
                }
            }
            std::string_view b = plain ? encoded : std::string_view(body);
            if (!base64_body) {
                bytes = vector<byte>(reinterpret_cast<const byte*>(b.data()), reinterpret_cast<const byte*>(b.data() + b.size()));
                return true;
            }
            // the forgiving base64 of WHATWG Infra: one or two '=' at the
            // end of a length of whole groups dropped, then the characters
            // of the alphabet alone, the bits past the last byte ignored
            if (b.size() % 4 == 0 && !b.empty() && b.back() == '=') {
                b.remove_suffix(1);
                if (!b.empty() && b.back() == '=') {
                    b.remove_suffix(1);
                }
            }
            if (b.size() % 4 == 1) {
                failed = error(errc::invalid_character, body_at, string("base64 of a length no bytes have"));
                return false;
            }
            constexpr base64 forgiving = base64::raw_standard.lenient();
            VectorOverwrite::resize(bytes, forgiving.max_decoded_size(b.size()));
            auto n = forgiving.decode_to(span<byte>(bytes.data(), bytes.size()), string_view(b.data(), b.size()));
            if (!n) {
                failed = error(errc::invalid_character, body_at, string("a character outside base64"));
                bytes.clear();
                return false;
            }
            bytes.resize(*n);
            return true;
        }
    }

    expected<data_url, data_url::error> data_url::parse(string_view text) noexcept {
        std::string type_text;
        vector<byte> bytes;
        error failed;
        if (!detail::data_url_read(text, type_text, bytes, failed)) {
            return unexpected<error>(std::move(failed));
        }
        auto m = mime::parse(type_text);
        data_url u;
        u._data = make_tracked<detail::DataUrlData>(detail::DataUrlData{m ? *m : mime(string("text/plain;charset=US-ASCII")), std::move(bytes)});
        return u;
    }

    mime data_url::type() const noexcept {
        return _data->type;
    }

    slice<const byte> data_url::bytes() const noexcept {
        return _data->bytes;
    }

    string data_url::text() const noexcept {
        const auto& b = _data->bytes;
        return string(std::string_view(reinterpret_cast<const char*>(b.data()), b.size()));
    }

    string data_url::to_string() const noexcept {
        std::string s = "data:";
        const mime& t = _data->type;
        s += t.essence().as_string_view();
        for (const mime::parameter& p : t.params()) {
            detail::mime_write_param(s, p.name.as_string_view(), p.value.as_string_view(), ";", true);
        }
        s += ";base64,";
        auto b64 = base64::standard.encode(_data->bytes);
        s += b64.as_string_view();
        return string(s);
    }
}

namespace sgcl::inline v1::encoding {
    namespace detail {
        bool MimeParse::fail(errc c, size_t place, const char* words) {
            why = words;
            return fail(c, place);
        }

        bool MimeParse::fail(errc c, size_t place) noexcept {
            code = c;
            at = place;
            return false;
        }
    }

    string mime::type_by_extension(string_view name) noexcept {
        const char* t = detail::mime_type_of_extension(detail::mime_extension_of(name));
        return t ? detail::mime_interned(t) : string();
    }
}
