//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// ODS written (OASIS OpenDocument 1.3): the mimetype first and stored, the
// rows of every sheet kept as a deflated log until close (their styles and
// merges are known only then, and content.xml names the styles before the
// tables), then content.xml, styles.xml, meta.xml and the manifest
#include <sgcl/compress/flate.h>
#include <sgcl/compress/zip.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <sgcl/office/error.h>
#include <sgcl/office/sheets.h>
#include <sgcl/time/date.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/zone.h>
#include <src/office/detail/package.h>
#include <src/office/detail/sheet_text.h>
#include <src/office/sheets_state.h>
#include <src/compress/zip_state.h>
#include <src/office/detail/number_format.h>
#include <src/office/detail/odf_package.h>
#include <src/office/detail/opc.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::office::detail {
    namespace {
        constexpr size_t Flush = size_t(64) << 10;

        enum Tag : uint8_t {
            TagEmpty,
            TagNumber,
            TagInteger,
            TagText,
            TagBoolean,
            TagDate,
            TagFormula,
            TagStyled = 0x10,
            TagCached = 0x20
        };

        void put_varint(std::string& out, uint64_t v) {
            while (v >= 0x80) {
                out += char(uint8_t(v) | 0x80);
                v >>= 7;
            }
            out += char(uint8_t(v));
        }

        void put_double(std::string& out, double d) {
            char b[8];
            std::memcpy(b, &d, 8);
            out.append(b, 8);
        }

        error io_failure(std::string_view part, std::string_view words) {
            return make_error(error::reason::io, part, {}, words);
        }

        compress::zip::entry part_entry(std::string_view name, bool stored) {
            compress::zip::entry e;
            e.name = string(name);
            e.method = stored ? compress::zip::method::store : compress::zip::method::deflate;
            // the mimetype entry has no extra field (ODF 1.3 Part 2, 3.3): add_stored writes its
            // local header without one, and a time before 1970, which the extended timestamp
            // does not hold, keeps it out of the central record too; the others a fixed time
            e.modified = time::datetime::from_unix(stored ? -86400 : 315532800, time::zone::utc());
            return e;
        }

        // A log reader over the inflated rows
        class LogReader {
        public:
            explicit LogReader(const io::reader& in) noexcept
            : _in(in) {
            }

            bool get(uint8_t& b) {
                if (_at == _have && !_fill()) {
                    return false;
                }
                b = uint8_t(_buf[_at++]);
                return true;
            }

            bool varint(uint64_t& v) {
                v = 0;
                for (int shift = 0; shift < 64; shift += 7) {
                    uint8_t b;
                    if (!get(b)) {
                        return false;
                    }
                    v |= uint64_t(b & 0x7F) << shift;
                    if (!(b & 0x80)) {
                        return true;
                    }
                }
                return false;
            }

            bool real(double& d) {
                char b[8];
                for (auto& c : b) {
                    uint8_t x;
                    if (!get(x)) {
                        return false;
                    }
                    c = char(x);
                }
                std::memcpy(&d, b, 8);
                return true;
            }

        private:
            bool _fill() {
                auto n = _in.read(span<byte>(reinterpret_cast<byte*>(_buf), sizeof(_buf)));
                if (!n || *n == 0) {
                    return false;
                }
                _have = *n;
                _at = 0;
                return true;
            }

            io::reader _in;
            char _buf[16384];
            size_t _at = 0;
            size_t _have = 0;
        };

        void put_rgb(std::string& out, uint32_t rgb) {
            char buf[16];
            std::snprintf(buf, sizeof(buf), "#%06x", unsigned(rgb & 0xFFFFFF));
            out += buf;
        }

        // A format's code as an ODS data style (number:*-style) named name; "" for General
        std::string data_style_xml(std::string_view name, std::string_view code) {
            if (code.empty() || code == "General") {
                return {};
            }
            std::string out;
            auto text = [&](std::string_view t) {
                if (t.empty()) {
                    return;
                }
                out += "<number:text>";
                put_xml(out, t, false, false);
                out += "</number:text>";
            };
            if (code == "@") {
                out += "<number:text-style style:name=\"";
                out += name;
                out += "\"><number:text-content/></number:text-style>";
                return out;
            }
            // only the first section: the others' look has no data style of this writer
            size_t semicolon = std::string_view::npos;
            for (size_t i = 0; i < code.size(); ++i) {
                if (code[i] == '"') {
                    size_t e = code.find('"', i + 1);
                    i = e == std::string_view::npos ? code.size() : e;
                } else if (code[i] == '\\') {
                    ++i;
                } else if (code[i] == ';') {
                    semicolon = i;
                    break;
                }
            }
            if (semicolon != std::string_view::npos) {
                code = code.substr(0, semicolon);
            }
            if (is_date_format(code)) {
                bool date = false;
                for (char c : code) {
                    char l = char(c | 0x20);
                    date = date || l == 'y' || l == 'd';
                }
                std::string body;
                std::string literal;
                bool elapsed = false;
                bool after_hour = false;
                auto flush_literal = [&]() {
                    if (!literal.empty()) {
                        body += "<number:text>";
                        put_xml(body, literal, false, false);
                        body += "</number:text>";
                        literal.clear();
                    }
                };
                for (size_t i = 0; i < code.size();) {
                    char c = code[i];
                    char l = char(c | 0x20);
                    if (c == '"') {
                        size_t e = code.find('"', i + 1);
                        e = e == std::string_view::npos ? code.size() : e;
                        literal += std::string(code.substr(i + 1, e - i - 1));
                        i = e + 1;
                        continue;
                    }
                    if (c == '\\' && i + 1 < code.size()) {
                        literal += code[i + 1];
                        i += 2;
                        continue;
                    }
                    if (c == '[') {
                        size_t e = code.find(']', i + 1);
                        e = e == std::string_view::npos ? code.size() : e;
                        std::string_view in = code.substr(i + 1, e - i - 1);
                        if (!in.empty() && (in[0] | 0x20) == 'h') {
                            flush_literal();
                            elapsed = true;
                            body += in.size() >= 2 ? "<number:hours number:style=\"long\"/>" : "<number:hours/>";
                            after_hour = true;
                        }
                        i = e + 1;
                        continue;
                    }
                    if ((l == 'a') && (code.substr(i, 5) == "AM/PM" || code.substr(i, 5) == "am/pm")) {
                        flush_literal();
                        body += "<number:am-pm/>";
                        i += 5;
                        continue;
                    }
                    if (l == 'y' || l == 'm' || l == 'd' || l == 'h' || l == 's') {
                        size_t e = i;
                        while (e < code.size() && char(code[e] | 0x20) == l) {
                            ++e;
                        }
                        size_t n = e - i;
                        flush_literal();
                        if (l == 'y') {
                            body += n >= 3 ? "<number:year number:style=\"long\"/>" : "<number:year/>";
                        } else if (l == 'd') {
                            body += n >= 4 ? "<number:day-of-week number:style=\"long\"/>" : n == 3 ? "<number:day-of-week/>" : n == 2 ? "<number:day number:style=\"long\"/>" : "<number:day/>";
                        } else if (l == 'h') {
                            body += n >= 2 ? "<number:hours number:style=\"long\"/>" : "<number:hours/>";
                            after_hour = true;
                        } else if (l == 's') {
                            body += n >= 2 ? "<number:seconds number:style=\"long\"" : "<number:seconds";
                            size_t k = e;
                            size_t zeros = 0;
                            if (k < code.size() && code[k] == '.') {
                                while (k + 1 + zeros < code.size() && code[k + 1 + zeros] == '0') {
                                    ++zeros;
                                }
                            }
                            if (zeros) {
                                body += " number:decimal-places=\"" + std::to_string(zeros) + "\"";
                                e = k + 1 + zeros;
                            }
                            body += "/>";
                        } else {
                            bool minutes = after_hour && n <= 2;
                            if (!minutes && n <= 2) {
                                size_t k = e;
                                while (k < code.size() && !(char(code[k] | 0x20) == 'y' || char(code[k] | 0x20) == 'm' || char(code[k] | 0x20) == 'd' || char(code[k] | 0x20) == 'h' || char(code[k] | 0x20) == 's')) {
                                    ++k;
                                }
                                minutes = k < code.size() && char(code[k] | 0x20) == 's';
                            }
                            if (minutes) {
                                body += n >= 2 ? "<number:minutes number:style=\"long\"/>" : "<number:minutes/>";
                            } else {
                                body += n >= 4 ? "<number:month number:textual=\"true\" number:style=\"long\"/>" : n == 3 ? "<number:month number:textual=\"true\"/>"
                                      : n == 2 ? "<number:month number:style=\"long\"/>" : "<number:month/>";
                            }
                            after_hour = false;
                        }
                        i = e;
                        continue;
                    }
                    if (c == '_' || c == '*') {
                        i += 2;
                        continue;
                    }
                    literal += c;
                    ++i;
                }
                flush_literal();
                out += date ? "<number:date-style style:name=\"" : "<number:time-style style:name=\"";
                out += name;
                out += '"';
                if (elapsed) {
                    out += " number:truncate-on-overflow=\"false\"";
                }
                out += '>';
                out += body;
                out += date ? "</number:date-style>" : "</number:time-style>";
                return out;
            }
            // a number: the prefix, the digits (decimals, grouping, the integer's zeros), the suffix
            size_t first = std::string_view::npos, last = 0;
            int decimals = 0, zeros = 0;
            bool grouping = false, point = false, percent = false, scientific = false;
            int exponent_digits = 0;
            std::string prefix, suffix;
            for (size_t i = 0; i < code.size(); ++i) {
                char c = code[i];
                if (c == '"') {
                    size_t e = code.find('"', i + 1);
                    e = e == std::string_view::npos ? code.size() : e;
                    (first == std::string_view::npos ? prefix : suffix) += std::string(code.substr(i + 1, e - i - 1));
                    i = e;
                    continue;
                }
                if (c == '\\' && i + 1 < code.size()) {
                    (first == std::string_view::npos ? prefix : suffix) += code[++i];
                    continue;
                }
                if (c == '[') {
                    size_t e = code.find(']', i + 1);
                    e = e == std::string_view::npos ? code.size() : e;
                    std::string_view in = code.substr(i + 1, e - i - 1);
                    if (!in.empty() && in[0] == '$') {
                        size_t dash = in.find('-');
                        (first == std::string_view::npos ? prefix : suffix) += std::string(in.substr(1, dash == std::string_view::npos ? std::string_view::npos : dash - 1));
                    }
                    i = e;
                    continue;
                }
                if (c == '_' || c == '*') {
                    ++i;
                    continue;
                }
                if (scientific) {
                    if (c == '0' || c == '#') {
                        ++exponent_digits;
                    }
                    continue;
                }
                if (c == '0' || c == '#' || c == '?') {
                    if (first == std::string_view::npos) {
                        first = i;
                    }
                    last = i;
                    if (point) {
                        ++decimals;
                    } else if (c == '0') {
                        ++zeros;
                    }
                    suffix.clear();
                } else if (c == '.' && first != std::string_view::npos && !point) {
                    point = true;
                } else if (c == ',' && first != std::string_view::npos && !point) {
                    grouping = true;
                } else if ((c == 'E' || c == 'e') && i + 1 < code.size() && (code[i + 1] == '+' || code[i + 1] == '-')) {
                    scientific = true;
                    ++i;
                } else if (c == '%') {
                    percent = true;
                    if (first == std::string_view::npos) {
                        prefix += '%';
                    } else {
                        suffix += '%';
                    }
                } else {
                    (first == std::string_view::npos ? prefix : suffix) += c;
                }
            }
            (void)last;
            const char* kind = percent ? "number:percentage-style" : "number:number-style";
            out += '<';
            out += kind;
            out += " style:name=\"";
            out += name;
            out += "\">";
            text(prefix);
            if (scientific) {
                out += "<number:scientific-number number:decimal-places=\"" + std::to_string(decimals) + "\" number:min-integer-digits=\"" + std::to_string(std::max(1, zeros))
                     + "\" number:min-exponent-digits=\"" + std::to_string(std::max(1, exponent_digits)) + "\"/>";
            } else {
                out += "<number:number number:decimal-places=\"" + std::to_string(decimals) + "\" number:min-integer-digits=\"" + std::to_string(zeros) + "\"";
                if (grouping) {
                    out += " number:grouping=\"true\"";
                }
                out += "/>";
            }
            text(suffix);
            out += "</";
            out += kind;
            out += '>';
            return out;
        }

        // A text as text:p paragraphs: a line a paragraph, spaces past the
        // first and at a paragraph's start as text:s, tabs as text:tab
        void put_paragraphs(std::string& out, std::string_view t) {
            size_t start = 0;
            for (;;) {
                size_t nl = t.find('\n', start);
                std::string_view raw = t.substr(start, nl == std::string_view::npos ? std::string_view::npos : nl - start);
                // the C0 controls XML cannot hold (and carriage returns, which
                // its text reads as spaces) dropped first: a space after them
                // stands where they stood, at the paragraph's start or end
                std::string kept;
                std::string_view line = raw;
                for (size_t k = 0; k < raw.size(); ++k) {
                    if (uint8_t(raw[k]) < 0x20 && raw[k] != '\t') {
                        kept.reserve(raw.size());
                        kept.assign(raw.substr(0, k));
                        for (++k; k < raw.size(); ++k) {
                            if (uint8_t(raw[k]) >= 0x20 || raw[k] == '\t') {
                                kept += raw[k];
                            }
                        }
                        line = kept;
                    }
                }
                out += "<text:p>";
                size_t i = 0;
                while (i < line.size()) {
                    if (line[i] == ' ') {
                        size_t e = i;
                        while (e < line.size() && line[e] == ' ') {
                            ++e;
                        }
                        size_t n = e - i;
                        if (i == 0 || e == line.size()) {
                            // at an end of the line: every space kept as text:s
                            out += n == 1 ? std::string("<text:s/>") : "<text:s text:c=\"" + std::to_string(n) + "\"/>";
                        } else {
                            out += ' ';
                            if (n == 2) {
                                out += "<text:s/>";
                            } else if (n > 2) {
                                out += "<text:s text:c=\"" + std::to_string(n - 1) + "\"/>";
                            }
                        }
                        i = e;
                    } else if (line[i] == '\t') {
                        out += "<text:tab/>";
                        ++i;
                    } else {
                        size_t e = i;
                        while (e < line.size() && line[e] != ' ' && line[e] != '\t') {
                            ++e;
                        }
                        put_xml(out, line.substr(i, e - i), false, false);
                        i = e;
                    }
                }
                out += "</text:p>";
                if (nl == std::string_view::npos) {
                    break;
                }
                start = nl + 1;
            }
        }

        void put_date_value(std::string& out, const time::datetime& d) {
            char buf[64];
            std::snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02d", d.year(), int(d.month()), d.day(), d.hour(), d.minute(), d.second());
            out += buf;
            if (d.nanosecond()) {
                std::snprintf(buf, sizeof(buf), ".%09d", d.nanosecond());
                std::string f(buf);
                while (f.size() > 2 && f.back() == '0') {
                    f.pop_back();
                }
                out += f;
            }
        }

        std::string ods_range_address(std::string_view sheet, const cell_range& r) {
            std::string name;
            bool quote = false;
            for (char c : sheet) {
                if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) {
                    quote = true;
                }
            }
            if (quote) {
                name += '\'';
                for (char c : sheet) {
                    if (c == '\'') {
                        name += '\'';
                    }
                    name += c;
                }
                name += '\'';
            } else {
                name = std::string(sheet);
            }
            std::string out = name + ".";
            put_ref(out, r.first_row, r.first_column);
            out += ":" + name + ".";
            put_ref(out, r.last_row, r.last_column);
            return out;
        }
    }

    expected<void, error> ods_begin(WriterData& w) {
        compress::zip::options o;
        o.method = compress::zip::method::deflate;
        w.zip.emplace(w.out, o);
        // the mimetype first, stored, with no extra field and its CRC and
        // sizes in the local header, no data descriptor (ODF 1.3 Part 2,
        // 3.3: a reader finds the type at offset 38; LibreOffice refuses a
        // package whose mimetype has a descriptor)
        auto bytes = span<const byte>(reinterpret_cast<const byte*>(OdsMimeType.data()), OdsMimeType.size());
        if (auto r = compress::zip::detail::WriterAccess::add_stored(*w.zip, part_entry("mimetype", true), bytes); !r) {
            return unexpected<error>(io_failure("mimetype", r.error().message().as_string_view()));
        }
        w.log.emplace(io::writer(w.log_buffer));
        return {};
    }

    expected<void, error> ods_row(WriterData& w, const vector<cell_value>& values) {
        auto& sheet = w.sheets.back();
        std::string x;
        put_varint(x, values.size());
        for (const auto& v : values) {
            uint8_t tag = 0;
            switch (v.type()) {
                case cell_value::kind::empty: tag = TagEmpty; break;
                case cell_value::kind::number: tag = TagNumber; break;
                case cell_value::kind::integer: tag = TagInteger; break;
                case cell_value::kind::text: tag = TagText; break;
                case cell_value::kind::boolean: tag = TagBoolean; break;
                case cell_value::kind::date: tag = TagDate; break;
                case cell_value::kind::formula: tag = TagFormula; break;
            }
            office::style st = effective_style(v);
            uint32_t s = style_of(w, st);
            if (s) {
                tag |= TagStyled;
            }
            if (v.type() == cell_value::kind::formula && v.cached() && std::isfinite(*v.cached())) {
                tag |= TagCached;
            }
            x += char(tag);
            if (s) {
                put_varint(x, s);
            }
            switch (v.type()) {
                case cell_value::kind::empty: break;
                case cell_value::kind::number: put_double(x, v.number()); break;
                case cell_value::kind::integer: put_varint(x, (uint64_t(v.integer()) << 1) ^ uint64_t(v.integer() >> 63)); break;
                case cell_value::kind::text: put_varint(x, string_of(w, v.text())); break;
                case cell_value::kind::boolean: x += char(v.boolean() ? 1 : 0); break;
                case cell_value::kind::date: put_double(x, date_to_serial(v.date(), DateSystem::ods)); break;
                case cell_value::kind::formula:
                    put_varint(x, string_of(w, v.text()));
                    if (tag & TagCached) {
                        put_double(x, *v.cached());
                    }
                    break;
            }
        }
        auto r = w.log->write(span<const byte>(reinterpret_cast<const byte*>(x.data()), x.size()));
        if (!r) {
            return unexpected<error>(io_failure({}, r.error().message().as_string_view()));
        }
        w.log_bytes += x.size();
        sheet.rows += 1;
        sheet.columns = std::max<uint32_t>(sheet.columns, uint32_t(values.size()));
        return {};
    }

    expected<void, error> ods_end_sheet(WriterData&) {
        return {};
    }

    expected<void, error> ods_close(WriterData& w) {
        if (auto c = w.log->close(); !c) {
            return unexpected<error>(io_failure({}, c.error().message().as_string_view()));
        }
        auto entry = w.zip->create(part_entry("content.xml", false));
        if (!entry) {
            return unexpected<error>(io_failure("content.xml", entry.error().message().as_string_view()));
        }
        std::string x = XmlHead;
        auto flush = [&](bool all) -> expected<void, error> {
            if (!all && x.size() < Flush) {
                return {};
            }
            if (auto r = write_all(*entry, x); !r) {
                return unexpected<error>(io_failure("content.xml", r.error().message().as_string_view()));
            }
            x.clear();
            return {};
        };
        x += "<office:document-content xmlns:office=\"urn:oasis:names:tc:opendocument:xmlns:office:1.0\""
             " xmlns:style=\"urn:oasis:names:tc:opendocument:xmlns:style:1.0\""
             " xmlns:text=\"urn:oasis:names:tc:opendocument:xmlns:text:1.0\""
             " xmlns:table=\"urn:oasis:names:tc:opendocument:xmlns:table:1.0\""
             " xmlns:number=\"urn:oasis:names:tc:opendocument:xmlns:datastyle:1.0\""
             " xmlns:fo=\"urn:oasis:names:tc:opendocument:xmlns:xsl-fo-compatible:1.0\""
             " xmlns:of=\"urn:oasis:names:tc:opendocument:xmlns:of:1.2\" office:version=\"1.3\"><office:automatic-styles>";
        // the data styles, a code once; the cell styles; the columns' and the tables' styles
        std::map<std::string, std::string> data_names;
        for (const auto& s : w.styles) {
            std::string code(s.format.as_string_view());
            if (code.empty() || data_names.count(code)) {
                continue;
            }
            std::string name = "N" + std::to_string(data_names.size() + 1);
            std::string xml = data_style_xml(name, code);
            if (xml.empty()) {
                continue;
            }
            data_names.emplace(code, name);
            x += xml;
        }
        for (size_t i = 1; i < w.styles.size(); ++i) {
            const auto& s = w.styles[i];
            x += "<style:style style:name=\"ce" + std::to_string(i) + "\" style:family=\"table-cell\"";
            auto d = data_names.find(std::string(s.format.as_string_view()));
            if (d != data_names.end()) {
                x += " style:data-style-name=\"" + d->second + "\"";
            }
            x += '>';
            if (s.fill || s.wrap) {
                x += "<style:table-cell-properties";
                if (s.fill) {
                    x += " fo:background-color=\"";
                    put_rgb(x, *s.fill);
                    x += '"';
                }
                if (s.wrap) {
                    x += " fo:wrap-option=\"wrap\"";
                }
                x += "/>";
            }
            if (s.horizontal != office::style::align::general) {
                x += s.horizontal == office::style::align::left ? "<style:paragraph-properties fo:text-align=\"start\"/>"
                   : s.horizontal == office::style::align::center ? "<style:paragraph-properties fo:text-align=\"center\"/>"
                   : "<style:paragraph-properties fo:text-align=\"end\"/>";
            }
            if (s.bold || s.italic || s.color) {
                x += "<style:text-properties";
                if (s.bold) x += " fo:font-weight=\"bold\"";
                if (s.italic) x += " fo:font-style=\"italic\"";
                if (s.color) {
                    x += " fo:color=\"";
                    put_rgb(x, *s.color);
                    x += '"';
                }
                x += "/>";
            }
            x += "</style:style>";
            if (auto f = flush(false); !f) {
                return f;
            }
        }
        x += "<style:style style:name=\"ta1\" style:family=\"table\"><style:table-properties table:display=\"true\"/></style:style>"
             "<style:style style:name=\"ta2\" style:family=\"table\"><style:table-properties table:display=\"false\"/></style:style>";
        for (size_t i = 0; i < w.sheets.size(); ++i) {
            const auto& widths = w.sheets[i].options.column_widths;
            for (size_t c = 0; c < widths.size() && c < MaxColumns; ++c) {
                // a character of Excel's default font: 7 pixels at 96 per inch
                char buf[64];
                std::snprintf(buf, sizeof(buf), "%.4fin", std::max(0.0, widths[c]) * 7.0 / 96.0);
                x += "<style:style style:name=\"co" + std::to_string(i + 1) + "_" + std::to_string(c + 1)
                   + "\" style:family=\"table-column\"><style:table-column-properties style:column-width=\"" + buf + "\"/></style:style>";
            }
        }
        x += "</office:automatic-styles><office:body><office:spreadsheet>";
        // the rows from the log, sheet after sheet
        compress::flate::reader inflated{io::reader(w.log_buffer)};   // a handle: the value binds its state (DESIGN 872)
        LogReader log{io::reader(inflated)};
        auto broken = [&]() { return unexpected<error>(io_failure("content.xml", "the writer's own rows could not be read back")); };
        std::string cell_text;
        for (size_t si = 0; si < w.sheets.size(); ++si) {
            const auto& sheet = w.sheets[si];
            x += "<table:table table:name=\"";
            put_xml(x, sheet.name.as_string_view(), true, false);
            x += sheet.options.hidden ? "\" table:style-name=\"ta2\">" : "\" table:style-name=\"ta1\">";
            const auto& widths = sheet.options.column_widths;
            size_t columns = std::max<size_t>(1, sheet.columns);
            for (size_t c = 0; c < widths.size() && c < MaxColumns; ++c) {
                x += "<table:table-column table:style-name=\"co" + std::to_string(si + 1) + "_" + std::to_string(c + 1) + "\"/>";
            }
            if (columns > widths.size()) {
                x += "<table:table-column table:number-columns-repeated=\"" + std::to_string(columns - std::min(widths.size(), columns)) + "\"/>";
            }
            // the merges, by their first row; those of a row found as the rows pass
            std::vector<cell_range> merges(sheet.merges.begin(), sheet.merges.end());
            std::sort(merges.begin(), merges.end(), [](const cell_range& a, const cell_range& b) { return a.first_row < b.first_row; });
            std::vector<cell_range> active;
            size_t next_merge = 0;
            uint32_t empty_rows = 0;
            auto put_empty_rows = [&]() {
                if (empty_rows) {
                    x += empty_rows == 1 ? "<table:table-row><table:table-cell/></table:table-row>"
                                         : "<table:table-row table:number-rows-repeated=\"" + std::to_string(empty_rows) + "\"><table:table-cell/></table:table-row>";
                    empty_rows = 0;
                }
            };
            // the rows written, and the rows of merges that begin below them (a merge's first cell holds it)
            uint32_t rows = sheet.rows;
            for (const auto& m : merges) {
                rows = std::max(rows, m.first_row + 1);
            }
            for (uint32_t row = 0; row < rows; ++row) {
                uint64_t n = 0;
                if (row < sheet.rows && (!log.varint(n) || n > MaxColumns)) {
                    return broken();
                }
                // the merges that cover this row
                active.erase(std::remove_if(active.begin(), active.end(), [&](const cell_range& m) { return m.last_row < row; }), active.end());
                while (next_merge < merges.size() && merges[next_merge].first_row <= row) {
                    if (merges[next_merge].last_row >= row) {
                        active.push_back(merges[next_merge]);
                    }
                    ++next_merge;
                }
                std::sort(active.begin(), active.end(), [](const cell_range& a, const cell_range& b) { return a.first_column < b.first_column; });
                size_t merge_at = 0;   // the first active merge not left of the cell
                uint32_t width = uint32_t(n);
                for (auto& m : active) {
                    width = std::max(width, m.last_column + 1);
                }
                if (width == 0) {
                    ++empty_rows;
                    continue;
                }
                put_empty_rows();
                x += "<table:table-row>";
                uint32_t blanks = 0;
                auto put_blanks = [&]() {
                    if (blanks) {
                        x += blanks == 1 ? "<table:table-cell/>" : "<table:table-cell table:number-columns-repeated=\"" + std::to_string(blanks) + "\"/>";
                        blanks = 0;
                    }
                };
                for (uint32_t c = 0; c < width; ++c) {
                    uint8_t tag = TagEmpty;
                    uint64_t style = 0;
                    double number = 0;
                    uint64_t integer = 0, text = 0;
                    uint8_t flag = 0;
                    if (c < n) {
                        if (!log.get(tag)) {
                            return broken();
                        }
                        if ((tag & TagStyled) && !log.varint(style)) {
                            return broken();
                        }
                        switch (tag & 0x0F) {
                            case TagEmpty: break;
                            case TagNumber: case TagDate: if (!log.real(number)) return broken(); break;
                            case TagInteger: if (!log.varint(integer)) return broken(); break;
                            case TagText: if (!log.varint(text)) return broken(); break;
                            case TagBoolean: if (!log.get(flag)) return broken(); break;
                            case TagFormula:
                                if (!log.varint(text) || ((tag & TagCached) && !log.real(number))) return broken();
                                break;
                            default: return broken();
                        }
                    }
                    // a merge's place: its first cell spans, the others are covered
                    while (merge_at < active.size() && active[merge_at].last_column < c) {
                        ++merge_at;
                    }
                    const cell_range* merge = merge_at < active.size() && active[merge_at].first_column <= c ? &active[merge_at] : nullptr;
                    bool covered = merge && !(row == merge->first_row && c == merge->first_column);
                    if (covered) {
                        put_blanks();
                        x += "<table:covered-table-cell/>";
                        continue;
                    }
                    uint8_t kind = tag & 0x0F;
                    if (kind == TagEmpty && !style && !merge) {
                        ++blanks;
                        continue;
                    }
                    put_blanks();
                    x += "<table:table-cell";
                    if (style) {
                        x += " table:style-name=\"ce" + std::to_string(style) + "\"";
                    }
                    if (merge) {
                        x += " table:number-columns-spanned=\"" + std::to_string(merge->last_column - merge->first_column + 1) + "\" table:number-rows-spanned=\""
                           + std::to_string(merge->last_row - merge->first_row + 1) + "\"";
                    }
                    cell_text.clear();
                    switch (kind) {
                        case TagEmpty:
                            x += "/>";
                            continue;
                        case TagNumber:
                            if (!std::isfinite(number)) {
                                x += " office:value-type=\"string\"";
                                cell_text = "#NUM!";
                            } else {
                                x += " office:value-type=\"float\" office:value=\"";
                                put_number(x, number);
                                x += '"';
                                put_number(cell_text, number);
                            }
                            break;
                        case TagInteger: {
                            int64_t v = int64_t(integer >> 1) ^ -int64_t(integer & 1);
                            x += " office:value-type=\"float\" office:value=\"" + std::to_string(v) + "\"";
                            cell_text = std::to_string(v);
                            break;
                        }
                        case TagBoolean:
                            x += flag ? " office:value-type=\"boolean\" office:boolean-value=\"true\"" : " office:value-type=\"boolean\" office:boolean-value=\"false\"";
                            cell_text = flag ? "TRUE" : "FALSE";
                            break;
                        case TagDate: {
                            auto d = serial_to_date(number, DateSystem::ods, int64_t(time::detail::days_from_civil(1899, 12) + 29));
                            if (!d) {
                                x += " office:value-type=\"float\" office:value=\"";
                                put_number(x, number);
                                x += '"';
                                put_number(cell_text, number);
                            } else {
                                x += " office:value-type=\"date\" office:date-value=\"";
                                put_date_value(x, *d);
                                x += '"';
                                put_date_value(cell_text, *d);
                            }
                            break;
                        }
                        case TagText:
                            if (text >= w.string_list.size()) {
                                return broken();
                            }
                            x += " office:value-type=\"string\"";
                            cell_text = std::string(w.string_list[size_t(text)].as_string_view());
                            break;
                        case TagFormula: {
                            if (text >= w.string_list.size()) {
                                return broken();
                            }
                            x += " table:formula=\"";
                            put_xml(x, formula_to_ods(w.string_list[size_t(text)].as_string_view()), true, false);
                            x += '"';
                            if (tag & TagCached) {
                                x += " office:value-type=\"float\" office:value=\"";
                                put_number(x, number);
                                x += '"';
                                put_number(cell_text, number);
                            }
                            break;
                        }
                    }
                    x += '>';
                    if (!cell_text.empty()) {
                        put_paragraphs(x, cell_text);
                    }
                    x += "</table:table-cell>";
                }
                x += "</table:table-row>";
                if (auto f = flush(false); !f) {
                    return f;
                }
            }
            put_empty_rows();
            x += "</table:table>";
        }
        // the filters
        std::string ranges;
        for (size_t si = 0; si < w.sheets.size(); ++si) {
            const auto& s = w.sheets[si];
            if (s.options.autofilter && s.rows && s.columns) {
                ranges += "<table:database-range table:name=\"__Anonymous_Sheet_DB__" + std::to_string(si) + "\" table:target-range-address=\"";
                put_xml(ranges, ods_range_address(s.name.as_string_view(), cell_range{0, 0, s.rows - 1, s.columns - 1}), true, false);
                ranges += "\" table:display-filter-buttons=\"true\"/>";
            }
        }
        if (!ranges.empty()) {
            x += "<table:database-ranges>" + ranges + "</table:database-ranges>";
        }
        x += "</office:spreadsheet></office:body></office:document-content>";
        if (auto f = flush(true); !f) {
            return f;
        }
        // styles.xml, meta.xml, the manifest
        auto part = [&](std::string_view name, const std::string& text) -> expected<void, error> {
            auto e = w.zip->create(part_entry(name, false));
            if (!e) {
                return unexpected<error>(io_failure(name, e.error().message().as_string_view()));
            }
            if (auto r = write_all(*e, text); !r) {
                return unexpected<error>(io_failure(name, r.error().message().as_string_view()));
            }
            return {};
        };
        std::string styles = XmlHead;
        styles += "<office:document-styles xmlns:office=\"urn:oasis:names:tc:opendocument:xmlns:office:1.0\" office:version=\"1.3\"><office:styles/></office:document-styles>";
        if (auto r = part("styles.xml", styles); !r) {
            return r;
        }
        std::string meta = XmlHead;
        meta += "<office:document-meta xmlns:office=\"urn:oasis:names:tc:opendocument:xmlns:office:1.0\" xmlns:meta=\"urn:oasis:names:tc:opendocument:xmlns:meta:1.0\""
                " office:version=\"1.3\"><office:meta><meta:generator>sgcl</meta:generator></office:meta></office:document-meta>";
        if (auto r = part("meta.xml", meta); !r) {
            return r;
        }
        std::vector<std::pair<std::string, std::string>> files = {{"content.xml", "text/xml"}, {"styles.xml", "text/xml"}, {"meta.xml", "text/xml"}};
        if (auto r = part("META-INF/manifest.xml", odf_manifest_xml(OdsMimeType, files)); !r) {
            return r;
        }
        auto c = w.zip->close();
        if (!c) {
            return unexpected<error>(io_failure({}, c.error().message().as_string_view()));
        }
        return {};
    }
}
