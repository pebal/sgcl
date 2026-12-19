//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// XLSX written (ECMA-376 5th edition, transitional): a sheet's part
// streamed out row by row; the shared strings, the styles, the workbook and
// the package's parts at close
#include <sgcl/compress/error.h>
#include <sgcl/compress/zip.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/office/error.h>
#include <sgcl/office/sheets.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/zone.h>
#include <src/office/detail/package.h>
#include <src/office/detail/sheet_text.h>
#include <src/office/sheets_state.h>
#include <src/office/detail/number_format.h>
#include <src/office/detail/opc.h>
#include <sgcl/core/detail/connection_buffer.h>
#include <src/core/detail/counted_memory.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::office::detail {
    namespace {
        constexpr const char* MainNs = "http://schemas.openxmlformats.org/spreadsheetml/2006/main";
        constexpr const char* RelNs = "http://schemas.openxmlformats.org/officeDocument/2006/relationships";
        constexpr size_t Flush = size_t(64) << 10;
        constexpr size_t MaxText = 32767;   // Excel's characters in a cell

        error io_failure(std::string_view part, const compress::error& e) {
            return make_error(error::reason::io, part, {}, e.message().as_string_view());
        }

        compress::zip::entry part_entry(std::string_view name) {
            compress::zip::entry e;
            e.name = string(name);
            e.method = compress::zip::method::deflate;
            // a fixed time (as Excel writes its parts): the same bytes for the same workbook
            e.modified = time::datetime::from_unix(315532800, time::zone::utc());
            return e;
        }

        expected<void, error> write_part(WriterData& w, std::string_view name, std::string_view text) {
            auto e = w.zip->create(part_entry(name));
            if (!e) {
                return unexpected<error>(io_failure(name, e.error()));
            }
            if (auto r = write_all(*e, text); !r) {
                return unexpected<error>(make_error(error::reason::io, name, {}, r.error().message().as_string_view()));
            }
            return {};
        }

        expected<void, error> flush(WriterData& w, size_t at_least) {
            if (w.pending.size() < at_least || !w.entry) {
                return {};
            }
            if (auto r = write_all(*w.entry, w.pending); !r) {
                return unexpected<error>(make_error(error::reason::io, {}, {}, r.error().message().as_string_view()));
            }
            // the room kept to twice Flush: a piece and its last row refill
            // it without growing again; a row past that room gives it back
            sgcl::detail::clear_buffer(w.pending, 2 * Flush);
            return {};
        }

        size_t utf16_length(std::string_view s) noexcept {
            size_t n = 0;
            for (unsigned char c : s) {
                if ((c & 0xC0) != 0x80) {
                    n += c >= 0xF0 ? 2 : 1;
                }
            }
            return n;
        }

        void put_rgb(std::string& out, uint32_t rgb) {
            char buf[16];
            std::snprintf(buf, sizeof(buf), "FF%06X", unsigned(rgb & 0xFFFFFF));
            out += buf;
        }

        std::string range_text(const cell_range& r) {
            std::string s;
            put_ref(s, r.first_row, r.first_column);
            if (r.last_row != r.first_row || r.last_column != r.first_column) {
                s += ':';
                put_ref(s, r.last_row, r.last_column);
            }
            return s;
        }

        std::string absolute_range(const cell_range& r) {
            std::string s = "$";
            put_column(s, r.first_column);
            s += '$';
            s += std::to_string(uint64_t(r.first_row) + 1);
            s += ":$";
            put_column(s, r.last_column);
            s += '$';
            s += std::to_string(uint64_t(r.last_row) + 1);
            return s;
        }
    }

    expected<void, error> xlsx_begin(WriterData& w) {
        compress::zip::options o;
        o.method = compress::zip::method::deflate;
        w.zip.emplace(w.out, o);
        return {};
    }

    expected<void, error> xlsx_add_sheet(WriterData& w, size_t index) {
        std::string name = "xl/worksheets/sheet" + std::to_string(index + 1) + ".xml";
        auto e = w.zip->create(part_entry(name));
        if (!e) {
            return unexpected<error>(io_failure(name, e.error()));
        }
        w.entry = *e;
        const auto& o = w.sheets[index].options;
        sgcl::detail::CountedString& x = w.pending;
        x.clear();
        x += XmlHead;
        x += "<worksheet xmlns=\"";
        x += MainNs;
        x += "\" xmlns:r=\"";
        x += RelNs;
        x += "\"><sheetViews><sheetView workbookViewId=\"0\"";
        if (index == 0) {
            x += " tabSelected=\"1\"";
        }
        x += '>';
        if (o.freeze_rows || o.freeze_columns) {
            x += "<pane";
            if (o.freeze_columns) {
                x += " xSplit=\"" + std::to_string(o.freeze_columns) + "\"";
            }
            if (o.freeze_rows) {
                x += " ySplit=\"" + std::to_string(o.freeze_rows) + "\"";
            }
            x += " topLeftCell=\"";
            put_ref(x, std::min(o.freeze_rows, MaxRows - 1), std::min(o.freeze_columns, MaxColumns - 1));
            x += "\" activePane=\"";
            x += o.freeze_rows && o.freeze_columns ? "bottomRight" : o.freeze_rows ? "bottomLeft" : "topRight";
            x += "\" state=\"frozen\"/>";
        }
        x += "</sheetView></sheetViews><sheetFormatPr defaultRowHeight=\"15\"/>";
        if (!o.column_widths.empty()) {
            x += "<cols>";
            for (size_t i = 0; i < o.column_widths.size() && i < MaxColumns; ++i) {
                double width = o.column_widths[i];
                x += "<col min=\"" + std::to_string(i + 1) + "\" max=\"" + std::to_string(i + 1) + "\" width=\"";
                put_number(x, width);
                x += "\" customWidth=\"1\"/>";
            }
            x += "</cols>";
        }
        x += "<sheetData>";
        return flush(w, 0);
    }

    expected<void, error> xlsx_row(WriterData& w, const vector<cell_value>& values) {
        auto& sheet = w.sheets.back();
        uint32_t row = sheet.rows;
        sgcl::detail::CountedString& x = w.pending;
        size_t start = x.size();
        bool any = false;
        for (size_t c = 0; c < values.size(); ++c) {
            const cell_value& v = values[c];
            if (v.type() == cell_value::kind::empty && !v.style()) {
                continue;
            }
            if (!any) {
                x += "<row r=\"" + std::to_string(uint64_t(row) + 1) + "\">";
                any = true;
            }
            x += "<c r=\"";
            put_ref(x, row, uint32_t(c));
            x += '"';
            uint32_t s = style_of(w, effective_style(v));
            if (s) {
                x += " s=\"" + std::to_string(s) + "\"";
            }
            switch (v.type()) {
                case cell_value::kind::empty:
                    x += "/>";
                    break;
                case cell_value::kind::number:
                    if (!std::isfinite(v.number())) {
                        x += " t=\"e\"><v>#NUM!</v></c>";   // the format has no NaN or infinity
                    } else {
                        x += "><v>";
                        put_number(x, v.number());
                        x += "</v></c>";
                    }
                    break;
                case cell_value::kind::integer:
                    x += "><v>" + std::to_string(v.integer()) + "</v></c>";
                    break;
                case cell_value::kind::boolean:
                    x += v.boolean() ? " t=\"b\"><v>1</v></c>" : " t=\"b\"><v>0</v></c>";
                    break;
                case cell_value::kind::text: {
                    if (utf16_length(v.text().as_string_view()) > MaxText) {
                        x.resize(start);
                        return unexpected<error>(make_error(error::reason::invalid_argument, {}, ref_text(row, uint32_t(c)),
                                                            "a text past XLSX's 32 767 characters in a cell"));
                    }
                    x += " t=\"s\"><v>" + std::to_string(string_of(w, v.text())) + "</v></c>";
                    break;
                }
                case cell_value::kind::date:
                    x += "><v>";
                    put_number(x, date_to_serial(v.date(), DateSystem::excel1900));
                    x += "</v></c>";
                    break;
                case cell_value::kind::formula: {
                    std::string_view f = v.text().as_string_view();
                    if (!f.empty() && f[0] == '=') {
                        f.remove_prefix(1);
                    }
                    x += "><f>";
                    put_xml(x, f, false, true);
                    x += "</f>";
                    if (v.cached() && std::isfinite(*v.cached())) {
                        x += "<v>";
                        put_number(x, *v.cached());
                        x += "</v>";
                    }
                    x += "</c>";
                    break;
                }
            }
        }
        if (any) {
            x += "</row>";
        }
        sheet.rows = row + 1;
        sheet.columns = std::max<uint32_t>(sheet.columns, uint32_t(values.size()));
        return flush(w, Flush);
    }

    expected<void, error> xlsx_end_sheet(WriterData& w) {
        auto& sheet = w.sheets.back();
        sgcl::detail::CountedString& x = w.pending;
        x += "</sheetData>";
        if (sheet.options.autofilter && sheet.rows && sheet.columns) {
            x += "<autoFilter ref=\"" + range_text(cell_range{0, 0, sheet.rows - 1, sheet.columns - 1}) + "\"/>";
        }
        if (!sheet.merges.empty()) {
            x += "<mergeCells count=\"" + std::to_string(sheet.merges.size()) + "\">";
            for (const auto& m : sheet.merges) {
                x += "<mergeCell ref=\"" + range_text(m) + "\"/>";
            }
            x += "</mergeCells>";
        }
        x += "</worksheet>";
        if (auto f = flush(w, 0); !f) {
            return f;
        }
        w.entry.reset();
        return {};
    }

    expected<void, error> xlsx_close(WriterData& w) {
        // the shared strings, written in pieces into their entry
        {
            std::string x;
            auto e = w.zip->create(part_entry("xl/sharedStrings.xml"));
            if (!e) {
                return unexpected<error>(io_failure("xl/sharedStrings.xml", e.error()));
            }
            x.clear();
            x += XmlHead;
            x += "<sst xmlns=\"";
            x += MainNs;
            x += "\" count=\"" + std::to_string(w.string_refs) + "\" uniqueCount=\"" + std::to_string(w.string_list.size()) + "\">";
            for (const auto& s : w.string_list) {
                x += "<si><t";
                if (needs_preserve(s.as_string_view())) {
                    x += " xml:space=\"preserve\"";
                }
                x += '>';
                put_xml(x, s.as_string_view(), false, true);
                x += "</t></si>";
                if (x.size() >= Flush) {
                    if (auto r = write_all(*e, x); !r) {
                        return unexpected<error>(make_error(error::reason::io, "xl/sharedStrings.xml", {}, r.error().message().as_string_view()));
                    }
                    x.clear();
                }
            }
            x += "</sst>";
            if (auto r = write_all(*e, x); !r) {
                return unexpected<error>(make_error(error::reason::io, "xl/sharedStrings.xml", {}, r.error().message().as_string_view()));
            }
        }
        // the styles: fonts, fills and number formats each once, a cell format a style
        {
            std::map<std::string, uint32_t> fonts, fills, formats;
            std::string font_xml, fill_xml, format_xml, xf_xml;
            auto font_of = [&](const office::style& s) {
                std::string key = std::string(s.bold ? "b" : "") + (s.italic ? "i" : "") + (s.color ? std::to_string(*s.color) : "");
                auto it = fonts.find(key);
                if (it != fonts.end()) {
                    return it->second;
                }
                uint32_t id = uint32_t(fonts.size());
                fonts.emplace(key, id);
                font_xml += "<font>";
                if (s.bold) font_xml += "<b/>";
                if (s.italic) font_xml += "<i/>";
                font_xml += "<sz val=\"11\"/>";
                if (s.color) {
                    font_xml += "<color rgb=\"";
                    put_rgb(font_xml, *s.color);
                    font_xml += "\"/>";
                }
                font_xml += "<name val=\"Calibri\"/><family val=\"2\"/></font>";
                return id;
            };
            auto fill_of = [&](const office::style& s) -> uint32_t {
                if (!s.fill) {
                    return 0;
                }
                std::string key = std::to_string(*s.fill);
                auto it = fills.find(key);
                if (it != fills.end()) {
                    return it->second;
                }
                uint32_t id = uint32_t(fills.size() + 2);   // 0 none and 1 gray125 come first, as the format requires
                fills.emplace(key, id);
                fill_xml += "<fill><patternFill patternType=\"solid\"><fgColor rgb=\"";
                put_rgb(fill_xml, *s.fill);
                fill_xml += "\"/><bgColor indexed=\"64\"/></patternFill></fill>";
                return id;
            };
            auto format_of = [&](const office::style& s) -> uint32_t {
                std::string_view code = s.format.as_string_view();
                if (code.empty()) {
                    return 0;
                }
                int builtin = builtin_id(code);
                if (builtin >= 0) {
                    return uint32_t(builtin);
                }
                auto it = formats.find(std::string(code));
                if (it != formats.end()) {
                    return it->second;
                }
                uint32_t id = uint32_t(164 + formats.size());
                formats.emplace(std::string(code), id);
                format_xml += "<numFmt numFmtId=\"" + std::to_string(id) + "\" formatCode=\"";
                put_xml(format_xml, code, true, true);
                format_xml += "\"/>";
                return id;
            };
            font_of(office::style());
            for (const auto& s : w.styles) {
                uint32_t font = font_of(s), fill = fill_of(s), format = format_of(s);
                xf_xml += "<xf numFmtId=\"" + std::to_string(format) + "\" fontId=\"" + std::to_string(font) + "\" fillId=\""
                        + std::to_string(fill) + "\" borderId=\"0\" xfId=\"0\"";
                if (format) xf_xml += " applyNumberFormat=\"1\"";
                if (font) xf_xml += " applyFont=\"1\"";
                if (fill) xf_xml += " applyFill=\"1\"";
                bool align = s.horizontal != office::style::align::general || s.wrap;
                if (align) {
                    xf_xml += " applyAlignment=\"1\"><alignment";
                    if (s.horizontal != office::style::align::general) {
                        xf_xml += s.horizontal == office::style::align::left ? " horizontal=\"left\"" : s.horizontal == office::style::align::center ? " horizontal=\"center\"" : " horizontal=\"right\"";
                    }
                    if (s.wrap) xf_xml += " wrapText=\"1\"";
                    xf_xml += "/></xf>";
                } else {
                    xf_xml += "/>";
                }
            }
            std::string x = XmlHead;
            x += "<styleSheet xmlns=\"";
            x += MainNs;
            x += "\">";
            if (!formats.empty()) {
                x += "<numFmts count=\"" + std::to_string(formats.size()) + "\">" + format_xml + "</numFmts>";
            }
            x += "<fonts count=\"" + std::to_string(fonts.size()) + "\">" + font_xml + "</fonts>";
            x += "<fills count=\"" + std::to_string(fills.size() + 2) + "\"><fill><patternFill patternType=\"none\"/></fill><fill><patternFill patternType=\"gray125\"/></fill>" + fill_xml + "</fills>";
            x += "<borders count=\"1\"><border><left/><right/><top/><bottom/><diagonal/></border></borders>";
            x += "<cellStyleXfs count=\"1\"><xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" borderId=\"0\"/></cellStyleXfs>";
            x += "<cellXfs count=\"" + std::to_string(w.styles.size()) + "\">" + xf_xml + "</cellXfs>";
            x += "<cellStyles count=\"1\"><cellStyle name=\"Normal\" xfId=\"0\" builtinId=\"0\"/></cellStyles></styleSheet>";
            if (auto r = write_part(w, "xl/styles.xml", x); !r) {
                return r;
            }
        }
        // the workbook and its relationships
        {
            std::string x = XmlHead;
            x += "<workbook xmlns=\"";
            x += MainNs;
            x += "\" xmlns:r=\"";
            x += RelNs;
            x += "\"><workbookPr/><bookViews><workbookView";
            for (size_t i = 0; i < w.sheets.size(); ++i) {
                if (!w.sheets[i].options.hidden) {
                    if (i) {
                        x += " activeTab=\"" + std::to_string(i) + "\"";
                    }
                    break;
                }
            }
            x += "/></bookViews><sheets>";
            std::string names;
            for (size_t i = 0; i < w.sheets.size(); ++i) {
                const auto& s = w.sheets[i];
                x += "<sheet name=\"";
                put_xml(x, s.name.as_string_view(), true, true);
                x += "\" sheetId=\"" + std::to_string(i + 1) + "\"";
                if (s.options.hidden) {
                    x += " state=\"hidden\"";
                }
                x += " r:id=\"rId" + std::to_string(i + 1) + "\"/>";
                if (s.options.autofilter && s.rows && s.columns) {
                    names += "<definedName name=\"_xlnm._FilterDatabase\" localSheetId=\"" + std::to_string(i) + "\" hidden=\"1\">";
                    std::string target = quoted_sheet(s.name.as_string_view()) + "!" + absolute_range(cell_range{0, 0, s.rows - 1, s.columns - 1});
                    put_xml(names, target, false, true);
                    names += "</definedName>";
                }
            }
            x += "</sheets>";
            if (!names.empty()) {
                x += "<definedNames>" + names + "</definedNames>";
            }
            x += "</workbook>";
            if (auto r = write_part(w, "xl/workbook.xml", x); !r) {
                return r;
            }
            std::vector<Relationship> rels;
            const std::string base = "http://schemas.openxmlformats.org/officeDocument/2006/relationships/";
            for (size_t i = 0; i < w.sheets.size(); ++i) {
                rels.push_back({"rId" + std::to_string(i + 1), base + "worksheet", "worksheets/sheet" + std::to_string(i + 1) + ".xml", false});
            }
            rels.push_back({"rId" + std::to_string(w.sheets.size() + 1), base + "styles", "styles.xml", false});
            rels.push_back({"rId" + std::to_string(w.sheets.size() + 2), base + "sharedStrings", "sharedStrings.xml", false});
            if (auto r = write_part(w, "xl/_rels/workbook.xml.rels", relationships_xml(rels)); !r) {
                return r;
            }
        }
        // the package: its relationship to the workbook, the content types
        {
            std::vector<Relationship> root = {{"rId1", "http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument", "xl/workbook.xml", false}};
            if (auto r = write_part(w, "_rels/.rels", relationships_xml(root)); !r) {
                return r;
            }
            std::vector<std::pair<std::string, std::string>> types;
            types.emplace_back("xl/workbook.xml", "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml");
            for (size_t i = 0; i < w.sheets.size(); ++i) {
                types.emplace_back("xl/worksheets/sheet" + std::to_string(i + 1) + ".xml", "application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml");
            }
            types.emplace_back("xl/styles.xml", "application/vnd.openxmlformats-officedocument.spreadsheetml.styles+xml");
            types.emplace_back("xl/sharedStrings.xml", "application/vnd.openxmlformats-officedocument.spreadsheetml.sharedStrings+xml");
            if (auto r = write_part(w, "[Content_Types].xml", content_types_xml(types)); !r) {
                return r;
            }
        }
        auto c = w.zip->close();
        if (!c) {
            return unexpected<error>(io_failure({}, c.error()));
        }
        return {};
    }
}
