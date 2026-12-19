//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// XLSX read (ECMA-376 5th edition, Part 1 SpreadsheetML and Part 2 Open
// Packaging Conventions; transitional and strict alike: elements are
// matched by their local names, relationships by their type's last
// segment, which both forms share)
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/xml.h>
#include <sgcl/office/error.h>
#include <sgcl/office/sheets.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/zone.h>
#include <src/office/detail/package.h>
#include <src/office/detail/sheet_text.h>
#include <src/office/sheets_state.h>
#include <src/office/detail/number_format.h>
#include <src/office/detail/opc.h>

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace sgcl::inline v1::office::detail {
    namespace {
        using token = encoding::xml::token;
        using kind = encoding::xml::token::kind;

        bool is(const token& t, kind k, std::string_view local) noexcept {
            return t.type() == k && t.local_name().as_string_view() == local;
        }

        std::string attr_text(const token& t, std::string_view local) {
            const auto* a = attribute_local(t, local);
            return a ? std::string(a->value.as_string_view()) : std::string();
        }

        bool truthy(std::string_view v) noexcept {
            return v == "1" || v == "true" || v == "on";
        }

        bool parse_uint(std::string_view s, uint64_t& v) noexcept {
            if (s.empty() || s.size() > 19) {
                return false;
            }
            auto r = std::from_chars(s.data(), s.data() + s.size(), v);
            return r.ec == std::errc() && r.ptr == s.data() + s.size();
        }

        // The XML of a part streamed: a reader over it, the guard of its limits
        struct PartXml {
            optional<encoding::xml::reader> r;
            tracked_ptr<BoundedReader> guard;
        };

        expected<optional<PartXml>, error> open_xml(const BookData& b, std::string_view part) {
            auto s = open_part(*b.zip, b.limits, part);
            if (!s) {
                return unexpected<error>(s.error());
            }
            if (!*s) {
                return optional<PartXml>();
            }
            PartXml x;
            x.guard = (*s)->guard;
            x.r.emplace((*s)->in, part_xml_options());
            return optional<PartXml>(std::move(x));
        }

        // The workbook's own relationships: the sheets', the shared strings', the styles'
        struct BookParts {
            std::string workbook;
            std::vector<Relationship> rels;
        };

        expected<void, error> read_shared_strings(BookData& b, std::string_view part) {
            auto x = open_xml(b, part);
            if (!x) {
                return unexpected<error>(x.error());
            }
            if (!*x) {
                return {};
            }
            auto& r = *(*x)->r;
            uint64_t bytes = 0;
            int in_si = 0;          // inside <si>
            int in_t = 0;           // inside a <t> of it
            int in_phonetic = 0;    // inside <rPh>: a reading, not the text
            std::string text;
            while (auto t = r.next()) {
                switch (t->type()) {
                    case kind::start_element: {
                        auto local = t->local_name().as_string_view();
                        if (local == "si") {
                            in_si = 1;
                            text.clear();
                        } else if (in_si && local == "rPh") {
                            ++in_phonetic;
                        } else if (in_si && local == "t" && !in_phonetic) {
                            ++in_t;
                        }
                        break;
                    }
                    case kind::end_element: {
                        auto local = t->local_name().as_string_view();
                        if (local == "si") {
                            bytes += text.size() + 16;
                            if (bytes > b.options.max_shared_strings_bytes) {
                                return unexpected<error>(make_error(error::reason::limit_exceeded, part, {}, "shared strings past sheet_read_options::max_shared_strings_bytes"));
                            }
                            b.shared.push_back(string(decode_ooxml_escapes(text)));
                            in_si = 0;
                        } else if (local == "rPh" && in_phonetic) {
                            --in_phonetic;
                        } else if (local == "t" && in_t) {
                            --in_t;
                        }
                        break;
                    }
                    case kind::text:
                        if (in_t) {
                            text.append(t->text().as_string_view());
                            if (text.size() > b.options.max_shared_strings_bytes) {
                                return unexpected<error>(make_error(error::reason::limit_exceeded, part, {}, "shared strings past sheet_read_options::max_shared_strings_bytes"));
                            }
                        }
                        break;
                    default:
                        break;
                }
            }
            if (r.last_error()) {
                return unexpected<error>(part_error(part, r, (*x)->guard.get()));
            }
            return {};
        }

        constexpr size_t MaxFormats = 65536;

        expected<void, error> read_styles(BookData& b, std::string_view part) {
            auto x = open_xml(b, part);
            if (!x) {
                return unexpected<error>(x.error());
            }
            if (!*x) {
                return {};
            }
            auto& r = *(*x)->r;
            std::vector<std::pair<uint32_t, std::string>> custom;
            std::vector<uint32_t> xfs;
            bool in_xfs = false;
            while (auto t = r.next()) {
                if (t->type() == kind::start_element) {
                    auto local = t->local_name().as_string_view();
                    if (local == "numFmt") {
                        uint64_t id = 0;
                        std::string code = attr_text(*t, "formatCode");
                        if (!parse_uint(attr_text(*t, "numFmtId"), id) || id > UINT32_MAX) {
                            return unexpected<error>(make_error(error::reason::corrupt, part, {}, "a numFmt without its numFmtId"));
                        }
                        if (code.size() > 255) {
                            return unexpected<error>(make_error(error::reason::corrupt, part, {}, "a number format's code past 255 bytes"));
                        }
                        if (custom.size() >= MaxFormats) {
                            return unexpected<error>(make_error(error::reason::limit_exceeded, part, {}, "more than 65 536 number formats"));
                        }
                        custom.emplace_back(uint32_t(id), std::move(code));
                    } else if (local == "cellXfs") {
                        in_xfs = true;
                    } else if (in_xfs && local == "xf") {
                        uint64_t id = 0;
                        auto v = attr_text(*t, "numFmtId");
                        if (!v.empty() && (!parse_uint(v, id) || id > UINT32_MAX)) {
                            return unexpected<error>(make_error(error::reason::corrupt, part, {}, "an xf's numFmtId that is no number"));
                        }
                        if (xfs.size() >= MaxFormats) {
                            return unexpected<error>(make_error(error::reason::limit_exceeded, part, {}, "more than 65 536 cell formats"));
                        }
                        xfs.push_back(uint32_t(id));
                    }
                } else if (t->type() == kind::end_element && t->local_name().as_string_view() == "cellXfs") {
                    in_xfs = false;
                }
            }
            if (r.last_error()) {
                return unexpected<error>(part_error(part, r, (*x)->guard.get()));
            }
            std::sort(custom.begin(), custom.end(), [](const auto& a, const auto& c) { return a.first < c.first; });
            for (uint32_t id : xfs) {
                std::string_view code = builtin_format(id);
                bool date = builtin_is_date(id);
                auto it = std::lower_bound(custom.begin(), custom.end(), id, [](const auto& a, uint32_t k) { return a.first < k; });
                if (it != custom.end() && it->first == id) {
                    code = it->second;
                    date = is_date_format(code);
                }
                if (code == "General") {
                    code = {};
                }
                b.xf_format.push_back(string(code));
                b.xf_date.push_back(date);
            }
            return {};
        }

        // "Sheet1!$A$1:$B$2" (one range; a quoted sheet name too) as the range
        optional<cell_range> defined_range(std::string_view text) {
            size_t bang = std::string_view::npos;
            if (!text.empty() && text[0] == '\'') {
                size_t i = 1;
                while (i < text.size()) {
                    if (text[i] == '\'') {
                        if (i + 1 < text.size() && text[i + 1] == '\'') {
                            i += 2;
                            continue;
                        }
                        break;
                    }
                    ++i;
                }
                bang = i + 1 < text.size() && text[i + 1] == '!' ? i + 1 : std::string_view::npos;
            } else {
                bang = text.find('!');
            }
            if (bang == std::string_view::npos) {
                return nullopt;
            }
            auto r = cell_range::parse(string(text.substr(bang + 1)));
            if (!r) {
                return nullopt;
            }
            return *r;
        }
    }

    expected<void, error> xlsx_open(BookData& b) {
        // the workbook's part: the package's officeDocument relationship
        std::string workbook_part;
        auto root = read_relationships(*b.zip, b.limits, "_rels/.rels", "");
        if (!root) {
            return unexpected<error>(root.error());
        }
        for (auto& rel : *root) {
            if (rel.type_ends_with("officeDocument")) {
                workbook_part = rel.target;
                break;
            }
        }
        if (workbook_part.empty()) {
            if (find_part(*b.zip, "xl/workbook.xml")) {
                workbook_part = "xl/workbook.xml";
            } else {
                return unexpected<error>(make_error(error::reason::not_recognized, "_rels/.rels", {}, "no workbook part (an officeDocument relationship)"));
            }
        }
        auto rels = read_relationships(*b.zip, b.limits, rels_part_of(workbook_part), directory_of(workbook_part));
        if (!rels) {
            return unexpected<error>(rels.error());
        }
        // by id, for the sheets' look-ups (a binary search each; of the same id the last, as a scan finds it)
        std::stable_sort(rels->begin(), rels->end(), [](const Relationship& x, const Relationship& y) { return x.id < y.id; });
        // the workbook: its date system, its sheets, its names
        auto x = open_xml(b, workbook_part);
        if (!x) {
            return unexpected<error>(x.error());
        }
        if (!*x) {
            return unexpected<error>(make_error(error::reason::not_recognized, workbook_part, {}, "the workbook part is missing"));
        }
        struct Name {
            std::string name;
            std::string text;
            int64_t sheet = -1;
        };
        std::vector<Name> names;
        {
            auto& r = *(*x)->r;
            bool in_name = false;
            bool spreadsheet = false;
            while (auto t = r.next()) {
                if (t->type() == kind::start_element) {
                    auto local = t->local_name().as_string_view();
                    if (local == "workbook") {
                        spreadsheet = true;
                    } else if (local == "workbookPr") {
                        b.date1904 = truthy(attr_text(*t, "date1904"));
                    } else if (local == "sheet") {
                        SheetEntry e;
                        e.name = string(attr_text(*t, "name"));
                        auto state = attr_text(*t, "state");
                        e.hidden = state == "hidden" || state == "veryHidden";
                        std::string id;
                        for (const auto& a : t->attributes()) {
                            if (local_of(a.name.as_string_view()) == "id" && a.namespace_uri.as_string_view().find("relationships") != std::string_view::npos) {
                                id = std::string(a.value.as_string_view());
                            }
                        }
                        auto rel = std::upper_bound(rels->begin(), rels->end(), id, [](const std::string& x, const Relationship& y) { return x < y.id; });
                        if (rel != rels->begin() && (rel - 1)->id == id) {
                            e.part = string((rel - 1)->target);
                            e.cells = (rel - 1)->type_ends_with("worksheet");
                        }
                        if (e.part.empty()) {
                            e.cells = false;   // a sheet whose part is not in the package: no cells
                        }
                        if (b.sheets.size() >= 65536) {
                            return unexpected<error>(make_error(error::reason::limit_exceeded, workbook_part, {}, "more than 65 536 sheets"));
                        }
                        b.sheets.push_back(std::move(e));
                    } else if (local == "definedName") {
                        Name n;
                        n.name = attr_text(*t, "name");
                        auto local_sheet = attr_text(*t, "localSheetId");
                        uint64_t v = 0;
                        if (!local_sheet.empty() && parse_uint(local_sheet, v) && v < 65536) {
                            n.sheet = int64_t(v);
                        }
                        names.push_back(std::move(n));
                        in_name = true;
                    }
                } else if (t->type() == kind::text && in_name) {
                    names.back().text.append(t->text().as_string_view());
                } else if (t->type() == kind::end_element && t->local_name().as_string_view() == "definedName") {
                    in_name = false;
                }
            }
            if (r.last_error()) {
                return unexpected<error>(part_error(workbook_part, r, (*x)->guard.get()));
            }
            if (!spreadsheet) {
                return unexpected<error>(make_error(error::reason::not_recognized, workbook_part, {}, "not a SpreadsheetML workbook"));
            }
        }
        for (auto& n : names) {
            if (n.name.rfind("_xlnm.", 0) == 0) {
                continue;   // the names Excel keeps for itself (a filter's range, a print area)
            }
            auto range = defined_range(n.text);
            if (!range) {
                continue;
            }
            std::string key = n.name;
            if (n.sheet >= 0) {
                if (size_t(n.sheet) >= b.sheets.size()) {
                    continue;
                }
                key = std::string(b.sheets[size_t(n.sheet)].name.as_string_view()) + "!" + n.name;
            }
            b.names.insert_or_assign(string(key), *range);
        }
        for (auto& rel : *rels) {
            if (rel.type_ends_with("sharedStrings")) {
                if (auto s = read_shared_strings(b, rel.target); !s) {
                    return s;
                }
            } else if (rel.type_ends_with("styles")) {
                if (auto s = read_styles(b, rel.target); !s) {
                    return s;
                }
            }
        }
        return {};
    }

    expected<sorted_map<string, string>, error> xlsx_properties(const BookData& b) {
        sorted_map<string, string> out;
        auto root = read_relationships(*b.zip, b.limits, "_rels/.rels", "");
        if (!root) {
            return unexpected<error>(root.error());
        }
        std::string part;
        for (auto& rel : *root) {
            if (rel.type_ends_with("core-properties") || rel.type_ends_with("metadata/core-properties")) {
                part = rel.target;
            }
        }
        if (part.empty()) {
            part = "docProps/core.xml";
        }
        auto x = open_xml(b, part);
        if (!x) {
            return unexpected<error>(x.error());
        }
        if (!*x) {
            return out;
        }
        auto& r = *(*x)->r;
        std::string field;
        std::string text;
        int depth = 0;
        while (auto t = r.next()) {
            if (t->type() == kind::start_element) {
                ++depth;
                if (depth == 2) {
                    auto local = t->local_name().as_string_view();
                    field = local == "title" ? "title" : local == "subject" ? "subject" : local == "creator" ? "creator"
                          : local == "description" ? "description" : local == "keywords" ? "keywords"
                          : local == "lastModifiedBy" ? "last_modified_by" : local == "created" ? "created"
                          : local == "modified" ? "modified" : local == "category" ? "category" : "";
                    text.clear();
                }
            } else if (t->type() == kind::text && depth >= 2) {
                text.append(t->text().as_string_view());
            } else if (t->type() == kind::end_element) {
                if (depth == 2 && !field.empty()) {
                    out.insert_or_assign(string(field), string(text));
                    field.clear();
                }
                --depth;
            }
        }
        if (r.last_error()) {
            return unexpected<error>(part_error(part, r, (*x)->guard.get()));
        }
        return out;
    }

    // ---- the rows of a sheet

    bool XlsxRows::_fail(error::reason why, std::string_view cell, std::string_view words) {
        failure = make_error(why, _e->part.as_string_view(), cell, words);
        _done = true;
        return false;
    }

    bool XlsxRows::_open() {
        _started = true;
        if (!_e->cells) {
            _done = true;
            return false;
        }
        auto x = open_xml(*_b, _e->part.as_string_view());
        if (!x) {
            failure = x.error();
            _done = true;
            return false;
        }
        if (!*x) {
            return _fail(error::reason::corrupt, {}, "the sheet's part is missing");
        }
        _guard = (*x)->guard;
        _r.emplace(std::move(*(*x)->r));
        // to the rows: past everything before <sheetData>
        while (auto t = _r->next()) {
            if (is(*t, kind::start_element, "sheetData")) {
                return true;
            }
        }
        if (_r->last_error()) {
            failure = part_error(_e->part.as_string_view(), *_r, _guard.get());
        }
        _done = true;
        return false;
    }

    bool XlsxRows::_cell(const token& start, vector<cell>& row, uint32_t row_index, uint32_t& next_column) {
        uint32_t column = next_column;
        std::string ref = attr_text(start, "r");
        if (!ref.empty()) {
            uint32_t r = 0;
            if (!parse_ref(ref, r, column)) {
                return _fail(error::reason::corrupt, ref, "a cell reference outside the grid (A1:XFD1048576)");
            }
            if (r != row_index) {
                return _fail(error::reason::corrupt, ref, "a cell of another row");
            }
        } else if (column >= MaxColumns) {
            return _fail(error::reason::corrupt, ref_text(row_index, MaxColumns - 1), "a cell past column XFD");
        }
        next_column = column + 1;
        std::string type = attr_text(start, "t");
        std::string style = attr_text(start, "s");
        uint64_t xf = 0;
        if (!style.empty() && (!parse_uint(style, xf) || (xf >= _b->xf_format.size() && xf != 0))) {
            return _fail(error::reason::corrupt, ref_text(row_index, column), "a style index past the cell formats");
        }
        // the children: <v>, <f>, <is>
        std::string value;
        std::string inline_text;
        std::string formula;
        bool has_value = false, has_formula = false;
        std::string f_type, f_si;
        int where = 0;   // 1 v, 2 f, 3 a <t> of <is>
        int in_phonetic = 0;
        bool in_is = false;
        for (;;) {
            auto t = _r->next();
            if (!t) {
                failure = part_error(_e->part.as_string_view(), *_r, _guard.get());
                _done = true;
                return false;
            }
            if (t->type() == kind::start_element) {
                auto local = t->local_name().as_string_view();
                if (local == "v") {
                    where = 1;
                    has_value = true;
                } else if (local == "f") {
                    where = 2;
                    has_formula = true;
                    f_type = attr_text(*t, "t");
                    f_si = attr_text(*t, "si");
                } else if (local == "is") {
                    in_is = true;
                } else if (in_is && local == "rPh") {
                    ++in_phonetic;
                } else if (in_is && local == "t" && !in_phonetic) {
                    where = 3;
                }
            } else if (t->type() == kind::text) {
                if (where == 1) {
                    value.append(t->text().as_string_view());
                } else if (where == 2) {
                    formula.append(t->text().as_string_view());
                } else if (where == 3) {
                    inline_text.append(t->text().as_string_view());
                }
            } else if (t->type() == kind::end_element) {
                auto local = t->local_name().as_string_view();
                if (local == "c") {
                    break;
                }
                if (local == "rPh" && in_phonetic) {
                    --in_phonetic;
                } else if (local == "is") {
                    in_is = false;
                } else if (local == "v" || local == "f" || local == "t") {
                    where = 0;
                }
            }
        }
        if (value.empty() && type != "str" && type != "inlineStr") {
            has_value = false;   // <v/>: no value (a formula not calculated, as openpyxl writes it)
        }
        cell c;
        CellAccess::place(c, row_index, column);
        CellAccess::system(c, _b->date1904 ? DateSystem::excel1904 : DateSystem::excel1900);
        bool is_date = false;
        if (xf < _b->xf_format.size()) {
            CellAccess::format(c, _b->xf_format[size_t(xf)]);
            is_date = _b->xf_date[size_t(xf)] != 0;
        }
        if (has_formula && _b->options.formulas) {
            if (f_type == "shared" && !f_si.empty()) {
                uint64_t si = 0;
                if (parse_uint(f_si, si) && si <= UINT32_MAX) {
                    if (!formula.empty()) {
                        _shared.insert_or_assign(uint32_t(si), Shared{formula, row_index, column});
                    } else if (auto it = _shared.find(uint32_t(si)); it != _shared.end()) {
                        formula = shift_formula(it->second.text, int64_t(row_index) - it->second.row, int64_t(column) - it->second.column);
                        // a follower is a few bytes of the part and its formula the master's
                        // length: what they make together is held to the part's size
                        _expanded += formula.size();
                        if (_expanded > 16 * _guard->count + (uint64_t(1) << 20)) {
                            return _fail(error::reason::limit_exceeded, ref_text(row_index, column), "shared formulas past 16 bytes of text a byte of the sheet");
                        }
                    }
                }
            }
            if (!formula.empty()) {
                CellAccess::formula(c, string(decode_ooxml_escapes(formula)));   // ST_Formula is an ST_Xstring (22.4.2.4)
            }
        }
        if (type == "s") {
            uint64_t index = 0;
            if (!parse_uint(value, index) || index >= _b->shared.size()) {
                return _fail(error::reason::corrupt, ref_text(row_index, column), "a shared string index past the table");
            }
            CellAccess::set(c, cell::kind::text);
            CellAccess::text(c, _b->shared[size_t(index)]);
        } else if (type == "inlineStr") {
            CellAccess::set(c, cell::kind::text);
            CellAccess::text(c, string(decode_ooxml_escapes(inline_text)));
        } else if (type == "str") {
            CellAccess::set(c, cell::kind::text);
            CellAccess::text(c, string(decode_ooxml_escapes(value)));
        } else if (type == "b") {
            if (has_value) {
                CellAccess::set(c, cell::kind::boolean);
                CellAccess::boolean(c, value == "1" || value == "true");
            }
        } else if (type == "e") {
            CellAccess::set(c, cell::kind::error);
            CellAccess::text(c, string(decode_ooxml_escapes(value)));
        } else if (type == "d") {
            if (has_value) {
                int64_t days = 0;
                double seconds = 0;
                if (!parse_iso_datetime(value, days, seconds)) {
                    return _fail(error::reason::corrupt, ref_text(row_index, column), "a date cell's value is no ISO 8601 date");
                }
                auto d = time::datetime::from_unix_milli(days * 86400000 + int64_t(seconds * 1000 + 0.5), time::zone::utc());
                CellAccess::set(c, cell::kind::date);
                CellAccess::number(c, date_to_serial(d, _b->date1904 ? DateSystem::excel1904 : DateSystem::excel1900));
                if (c.format().empty()) {
                    CellAccess::format(c, string(seconds == 0 ? "yyyy-mm-dd" : "yyyy-mm-dd hh:mm:ss"));
                }
            }
        } else if (type.empty() || type == "n") {
            if (has_value) {
                double v = 0;
                if (!parse_number(value, v)) {
                    return _fail(error::reason::corrupt, ref_text(row_index, column), "a number cell's value is no number");
                }
                CellAccess::set(c, is_date ? cell::kind::date : cell::kind::number);
                CellAccess::number(c, v);
            }
        } else {
            return _fail(error::reason::corrupt, ref_text(row_index, column), "a cell type the format does not have");
        }
        if (c.type() == cell::kind::empty && c.formula().empty()) {
            return true;   // a styled empty cell: nothing to give
        }
        if (row.size() <= column) {
            size_t old = row.size();
            row.resize(size_t(column) + 1);
            // the padding's places: only the slots just made (a row grown cell by cell costs its length)
            for (size_t k = old; k < row.size(); ++k) {
                CellAccess::place(row[k], row_index, uint32_t(k));
            }
        }
        row[column] = std::move(c);
        return true;
    }

    bool XlsxRows::next(vector<cell>& row) {
        if (!_started && !_open()) {
            return false;
        }
        if (_done) {
            return false;
        }
        while (auto t = _r->next()) {
            if (is(*t, kind::end_element, "sheetData")) {
                _done = true;
                return false;
            }
            if (!is(*t, kind::start_element, "row")) {
                continue;
            }
            uint32_t row_index = _next_row;
            std::string r = attr_text(*t, "r");
            if (!r.empty()) {
                uint64_t v = 0;
                if (!parse_uint(r, v) || v == 0 || v > MaxRows) {
                    return _fail(error::reason::corrupt, r, "a row number outside the grid (1..1048576)");
                }
                row_index = uint32_t(v - 1);
            } else if (row_index >= MaxRows) {
                return _fail(error::reason::corrupt, {}, "a row past 1048576");
            }
            _next_row = row_index + 1;
            row.clear();
            uint32_t next_column = 0;
            for (;;) {
                auto c = _r->next();
                if (!c) {
                    failure = part_error(_e->part.as_string_view(), *_r, _guard.get());
                    _done = true;
                    return false;
                }
                if (is(*c, kind::end_element, "row")) {
                    break;
                }
                if (is(*c, kind::start_element, "c")) {
                    if (!_cell(*c, row, row_index, next_column)) {
                        return false;
                    }
                }
            }
            if (!row.empty()) {
                // the cells given, the padding before a cell included (a <c r="XFD1"/>
                // is 16 384 of them from 30 bytes): held to sheet_read_options::max_cells
                _cells += row.size();
                if (_cells > _b->options.max_cells) {
                    return _fail(error::reason::limit_exceeded, {}, "the rows' cells (with the empty ones before a cell) past sheet_read_options::max_cells");
                }
                return true;
            }
        }
        if (_r->last_error()) {
            failure = part_error(_e->part.as_string_view(), *_r, _guard.get());
        } else {
            failure = make_error(error::reason::corrupt, _e->part.as_string_view(), {}, "the sheet ends before </sheetData>");
        }
        _done = true;
        return false;
    }

    expected<pair<cell_range, bool>, error> xlsx_dimension(const BookData& b, const SheetEntry& e) {
        if (!e.cells) {
            return pair<cell_range, bool>(cell_range{}, false);
        }
        auto x = open_xml(b, e.part.as_string_view());
        if (!x) {
            return unexpected<error>(x.error());
        }
        if (!*x) {
            return unexpected<error>(make_error(error::reason::corrupt, e.part.as_string_view(), {}, "the sheet's part is missing"));
        }
        auto& r = *(*x)->r;
        while (auto t = r.next()) {
            if (is(*t, kind::start_element, "dimension")) {
                auto range = cell_range::parse(string(attr_text(*t, "ref")));
                if (range) {
                    return pair<cell_range, bool>(*range, true);
                }
                break;
            }
            if (is(*t, kind::start_element, "sheetData")) {
                break;
            }
        }
        if (r.last_error()) {
            return unexpected<error>(part_error(e.part.as_string_view(), r, (*x)->guard.get()));
        }
        // none declared: the rows' extent
        XlsxRows rows(b, e);
        vector<cell> row;
        cell_range d{UINT32_MAX, UINT32_MAX, 0, 0};
        bool any = false;
        while (rows.next(row)) {
            for (auto& c : row) {
                if (c.type() == cell::kind::empty && c.formula().empty()) {
                    continue;
                }
                any = true;
                d.first_row = std::min(d.first_row, c.row());
                d.first_column = std::min(d.first_column, c.column());
                d.last_row = std::max(d.last_row, c.row());
                d.last_column = std::max(d.last_column, c.column());
            }
        }
        if (rows.failure) {
            return unexpected<error>(*rows.failure);
        }
        return pair<cell_range, bool>(any ? d : cell_range{}, any);
    }

    expected<vector<cell_range>, error> xlsx_merged(const BookData& b, const SheetEntry& e) {
        vector<cell_range> out;
        if (!e.cells) {
            return out;
        }
        auto x = open_xml(b, e.part.as_string_view());
        if (!x) {
            return unexpected<error>(x.error());
        }
        if (!*x) {
            return unexpected<error>(make_error(error::reason::corrupt, e.part.as_string_view(), {}, "the sheet's part is missing"));
        }
        auto& r = *(*x)->r;
        while (auto t = r.next()) {
            if (is(*t, kind::start_element, "mergeCell")) {
                auto ref = attr_text(*t, "ref");
                auto range = cell_range::parse(string(ref));
                if (!range) {
                    return unexpected<error>(make_error(error::reason::corrupt, e.part.as_string_view(), ref, "a merged range that is no range"));
                }
                out.push_back(*range);
            }
        }
        if (r.last_error()) {
            return unexpected<error>(part_error(e.part.as_string_view(), r, (*x)->guard.get()));
        }
        return out;
    }
}
