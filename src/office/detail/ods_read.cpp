//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// ODS read (OASIS OpenDocument 1.3, Part 3: the spreadsheet's tables in
// content.xml, the data styles of styles.xml and content.xml's automatic
// styles, meta.xml's properties)
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/xml.h>
#include <sgcl/office/error.h>
#include <sgcl/office/sheets.h>
#include <sgcl/time/date.h>
#include <src/office/detail/package.h>
#include <src/office/detail/sheet_text.h>
#include <src/office/sheets_state.h>
#include <src/office/detail/number_format.h>
#include <src/office/detail/odf_package.h>
#include <src/office/detail/package_crypto.h>

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::office::detail {
    namespace {
        using token = encoding::xml::token;
        using kind = encoding::xml::token::kind;
        using encoding::xml;

        const xml::attr* attr(const token& t, std::string_view ns, std::string_view local) noexcept {
            return attribute_ns(t, ns, local);
        }

        std::string attr_text(const token& t, std::string_view ns, std::string_view local) {
            const auto* a = attr(t, ns, local);
            return a ? std::string(a->value.as_string_view()) : std::string();
        }

        bool element(const token& t, std::string_view ns, std::string_view local) noexcept {
            return t.namespace_uri().as_string_view() == ns && t.local_name().as_string_view() == local;
        }

        uint64_t repeat_of(const token& t, std::string_view local, uint64_t cap) {
            auto v = attr_text(t, TableNs, local);
            if (v.empty()) {
                return 1;
            }
            uint64_t n = 0;
            auto r = std::from_chars(v.data(), v.data() + v.size(), n);
            if (r.ec == std::errc::result_out_of_range) {
                return cap;
            }
            if (r.ec != std::errc() || n == 0) {
                return 1;
            }
            return std::min(n, cap);
        }

        // A literal of a format's code: plain when it is one of the
        // characters a code shows as they are, else quoted
        void put_literal(std::string& code, std::string_view text) {
            bool plain = true;
            for (char c : text) {
                if (!(c == '-' || c == '/' || c == ':' || c == ' ' || c == '.' || c == ',' || c == '(' || c == ')' || c == '$' || c == '+' || c == '%')) {
                    plain = false;
                }
            }
            if (plain) {
                code.append(text);
                return;
            }
            code += '"';
            for (char c : text) {
                if (c != '"') {
                    code += c;
                }
            }
            code += '"';
        }

        // A number attribute of a start tag, held to [lo, hi]; fallback
        // when it is absent or no number
        int int_attr(const token& t, std::string_view local, int fallback, int lo, int hi) {
            const auto* a = attr(t, NumberNs, local);
            if (!a) {
                return fallback;
            }
            std::string_view v = a->value.as_string_view();
            int64_t n = 0;
            auto r = std::from_chars(v.data(), v.data() + v.size(), n);
            if (r.ec == std::errc::result_out_of_range) {
                return v.starts_with('-') ? lo : hi;
            }
            if (r.ec != std::errc()) {
                return fallback;
            }
            return int(std::clamp<int64_t>(n, lo, hi));
        }

        bool attr_is(const token& t, std::string_view ns, std::string_view local, std::string_view value) noexcept {
            const auto* a = attr(t, ns, local);
            return a && a->value.as_string_view() == value;
        }

        constexpr size_t MaxCode = 255;   // a format's code, as XLSX's numFmt (ECMA-376 Part 1, 18.8.30)

        // A data style element (number:number-style, number:date-style...)
        // as a format's code, built a child at a time as the reader gives
        // them: what the children say, in their order, held to 255 bytes
        class DataStyleCode {
        public:
            explicit DataStyleCode(const token& style) noexcept
            : _elapsed(attr_is(style, NumberNs, "truncate-on-overflow", "false")) {
            }

            std::string code;

            // A child's start (a number:* element) and the text inside it
            void child(const token& c, std::string_view text) {
                if (code.size() >= MaxCode) {
                    return;
                }
                std::string_view n = c.local_name().as_string_view();
                bool is_long = attr_is(c, NumberNs, "style", "long");
                if (n == "number" || n == "scientific-number" || n == "fraction") {
                    int d = int_attr(c, "decimal-places", 0, 0, 30);
                    int m = int_attr(c, "min-integer-digits", 1, 0, 30);
                    bool grouping = attr_is(c, NumberNs, "grouping", "true");
                    if (n == "fraction") {
                        const auto* den = attr(c, NumberNs, "denominator-value");
                        code += m > 0 ? "# " : "";
                        code += "?/";
                        if (den && !den->value.as_string_view().empty()) {
                            code += den->value.as_string_view().substr(0, MaxCode);
                        } else {
                            code += std::string(size_t(int_attr(c, "min-denominator-digits", 1, 1, 3)), '?');
                        }
                        return;
                    }
                    if (grouping) {
                        code += m > 1 ? "#,#" + std::string(size_t(std::min(m, 3)), '0') : "#,##0";
                    } else {
                        code += m > 0 ? std::string(size_t(m), '0') : "#";
                    }
                    if (d > 0) {
                        code += '.';
                        code += std::string(size_t(d), '0');
                    }
                    if (n == "scientific-number") {
                        code += "E+";
                        code += std::string(size_t(int_attr(c, "min-exponent-digits", 2, 1, 4)), '0');
                    }
                } else if (n == "text" || n == "currency-symbol") {
                    put_literal(code, text);
                } else if (n == "day") {
                    code += is_long ? "dd" : "d";
                } else if (n == "month") {
                    bool textual = attr_is(c, NumberNs, "textual", "true");
                    code += textual ? (is_long ? "mmmm" : "mmm") : (is_long ? "mm" : "m");
                } else if (n == "year") {
                    code += is_long ? "yyyy" : "yy";
                } else if (n == "day-of-week") {
                    code += is_long ? "dddd" : "ddd";
                } else if (n == "hours") {
                    code += _elapsed ? (is_long ? "[hh]" : "[h]") : (is_long ? "hh" : "h");
                } else if (n == "minutes") {
                    code += is_long ? "mm" : "m";
                } else if (n == "seconds") {
                    code += is_long ? "ss" : "s";
                    int k = int_attr(c, "decimal-places", 0, 0, 3);
                    if (k) {
                        code += '.';
                        code += std::string(size_t(k), '0');
                    }
                } else if (n == "am-pm") {
                    code += "AM/PM";
                }
            }

            std::string finish() {
                if (code.size() > MaxCode) {
                    code.resize(MaxCode);
                }
                return std::move(code);
            }

        private:
            bool _elapsed;
        };

        bool is_data_style(std::string_view local) noexcept {
            return local == "number-style" || local == "currency-style" || local == "percentage-style" || local == "date-style"
                || local == "time-style" || local == "boolean-style" || local == "text-style";
        }

        // The styles of a styles section gathered: the data styles' codes,
        // the cell styles' data styles and parents, the tables' displays
        struct Styles {
            std::map<std::string, std::string> data;                                   // a data style → its code
            std::map<std::string, std::pair<std::string, std::string>> cell;           // a cell style → (data style, parent)
            std::set<std::string> hidden_tables;
            size_t count = 0;
        };

        constexpr size_t MaxStyles = 65536;
        constexpr uint64_t MaxMerges = uint64_t(1) << 20;   // a workbook's merged ranges (16 MB)

        // The style element whose start the reader shows next, read as a
        // stream (no tree: a style's children cost nothing kept, ODF 1.3
        // Part 3 has no use for most of them): its attributes, and of its
        // children only the number:* ones of a data style (with their text,
        // up to a code's length) and a table's style:table-properties
        expected<void, error> take_style(encoding::xml::reader& r, Styles& s, std::string_view part) {
            auto start = r.next();
            if (!start) {
                return unexpected<error>(part_error(part, r, nullptr));
            }
            if (++s.count > MaxStyles) {
                return unexpected<error>(make_error(error::reason::limit_exceeded, part, {}, "more than 65 536 styles"));
            }
            std::string name = attr_text(*start, StyleNs, "name");
            bool data_style = start->namespace_uri().as_string_view() == NumberNs;
            std::string_view local = start->local_name().as_string_view();
            std::string family = data_style ? std::string() : attr_text(*start, StyleNs, "family");
            optional<DataStyleCode> code;
            if (data_style && local != "text-style" && local != "boolean-style") {
                code.emplace(*start);
            }
            bool hidden = false;
            // the children: depth 1 is the style's own
            int depth = 1;
            optional<token> child;   // a number:* child of a data style open, its text gathered
            std::string text;
            while (depth > 0) {
                auto t = r.next();
                if (!t) {
                    return unexpected<error>(part_error(part, r, nullptr));
                }
                switch (t->type()) {
                    case kind::start_element:
                        ++depth;
                        if (depth == 2 && code && t->namespace_uri().as_string_view() == NumberNs) {
                            child = std::move(*t);
                            text.clear();
                        } else if (depth == 2 && family == "table" && element(*t, StyleNs, "table-properties") &&
                                   attr_is(*t, TableNs, "display", "false")) {
                            hidden = true;
                        }
                        break;
                    case kind::end_element:
                        if (depth == 2 && child) {
                            code->child(*child, text);
                            child.reset();
                        }
                        --depth;
                        break;
                    case kind::text:
                        if (child && text.size() <= MaxCode) {
                            text.append(t->text().as_string_view().substr(0, MaxCode + 1 - text.size()));
                        }
                        break;
                    default:
                        break;
                }
            }
            if (data_style) {
                s.data[name] = local == "text-style" ? std::string("@") : code ? code->finish() : std::string();
                return {};
            }
            if (family == "table-cell") {
                s.cell[name] = {attr_text(*start, StyleNs, "data-style-name"), attr_text(*start, StyleNs, "parent-style-name")};
            } else if (family == "table" && hidden) {
                s.hidden_tables.insert(name);
            }
            return {};
        }

        bool style_start(const token& t) {
            return t.type() == kind::start_element
                && ((t.namespace_uri().as_string_view() == NumberNs && is_data_style(t.local_name().as_string_view())) || element(t, StyleNs, "style"));
        }

        // Every style of a part up to the start of office:body (content.xml) or its end (styles.xml)
        expected<void, error> read_styles(encoding::xml::reader& r, Styles& s, std::string_view part, bool stop_at_body) {
            while (auto t = r.peek()) {
                if (style_start(*t)) {
                    if (auto k = take_style(r, s, part); !k) {
                        return k;
                    }
                    continue;
                }
                if (stop_at_body && t->type() == kind::start_element && element(*t, OfficeNs, "body")) {
                    return {};
                }
                r.next();
            }
            if (r.last_error()) {
                return unexpected<error>(part_error(part, r, nullptr));
            }
            return {};
        }

        // "$Sheet1.$A$1:.$B$2", "'My sheet'.A1" as a range (the sheet left out)
        optional<cell_range> ods_range(std::string_view address) {
            std::string a1;
            size_t from = 0;
            size_t k = 0;
            auto part = [&](std::string_view p) {
                size_t dot = std::string_view::npos;
                for (size_t i = 0; i < p.size();) {
                    if (p[i] == '\'') {
                        size_t e = i + 1;
                        while (e < p.size() && !(p[e] == '\'' && (e + 1 >= p.size() || p[e + 1] != '\''))) {
                            e += p[e] == '\'' ? 2 : 1;
                        }
                        i = e + 1;
                        continue;
                    }
                    if (p[i] == '.') {
                        dot = i;
                    }
                    ++i;
                }
                return dot == std::string_view::npos ? p : p.substr(dot + 1);
            };
            while (k <= address.size()) {
                if (k < address.size() && address[k] == '\'') {
                    ++k;
                    while (k < address.size() && address[k] != '\'') {
                        ++k;
                    }
                    ++k;
                    continue;
                }
                if (k == address.size() || address[k] == ':') {
                    if (!a1.empty()) {
                        a1 += ':';
                    }
                    a1 += std::string(part(address.substr(from, k - from)));
                    from = k + 1;
                }
                ++k;
            }
            auto r = cell_range::parse(string(a1));
            if (!r) {
                return nullopt;
            }
            return *r;
        }
    }

    bool ods_cell_text(encoding::xml::reader& r, std::string& out, uint64_t& spaces, uint64_t budget) {
        int depth = 1;            // inside the cell
        int paragraph = 0;        // the depth of a text:p (or text:h) the text is in; 0: none
        int annotation = 0;       // inside office:annotation: a comment, not the text
        bool first_paragraph = true;
        bool space_pending = false;   // a white space of the text nodes collapsed, waiting for the next character
        bool at_start = true;         // nothing of the paragraph yet
        for (;;) {
            auto t = r.next();
            if (!t) {
                return false;
            }
            switch (t->type()) {
                case kind::start_element: {
                    ++depth;
                    if (annotation) {
                        break;
                    }
                    if (element(*t, OfficeNs, "annotation")) {
                        annotation = depth;
                    } else if (element(*t, TextNs, "p") || element(*t, TextNs, "h")) {
                        if (!paragraph) {
                            if (!first_paragraph) {
                                out += '\n';
                            }
                            first_paragraph = false;
                            paragraph = depth;
                            space_pending = false;
                            at_start = true;
                        }
                    } else if (paragraph && element(*t, TextNs, "s")) {
                        uint64_t n = 1;
                        auto c = attr_text(*t, TextNs, "c");
                        if (!c.empty()) {
                            uint64_t v = 0;
                            auto res = std::from_chars(c.data(), c.data() + c.size(), v);
                            n = res.ec == std::errc() && v > 0 ? v : (res.ec == std::errc::result_out_of_range ? UINT64_MAX : 1);
                        }
                        if (n > budget || spaces > budget - n) {
                            return false;
                        }
                        spaces += n;
                        if (space_pending && !at_start) {
                            out += ' ';
                        }
                        space_pending = false;
                        out.append(size_t(n), ' ');
                        at_start = false;
                    } else if (paragraph && element(*t, TextNs, "tab")) {
                        if (space_pending && !at_start) {
                            out += ' ';
                        }
                        space_pending = false;
                        out += '\t';
                        at_start = false;
                    } else if (paragraph && element(*t, TextNs, "line-break")) {
                        space_pending = false;
                        out += '\n';
                        at_start = true;
                    }
                    break;
                }
                case kind::end_element:
                    if (annotation && depth == annotation) {
                        annotation = 0;
                    } else if (paragraph && depth == paragraph) {
                        paragraph = 0;
                    }
                    if (--depth == 0) {
                        return true;
                    }
                    break;
                case kind::text:
                    if (paragraph && !annotation) {
                        // ODF 1.3 Part 3, 6.1.2: white space collapsed to one space, none at a paragraph's start
                        for (char c : t->text().as_string_view()) {
                            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                                space_pending = true;
                                continue;
                            }
                            if (space_pending && !at_start) {
                                out += ' ';
                            }
                            space_pending = false;
                            at_start = false;
                            out += c;
                        }
                    }
                    break;
                default:
                    break;
            }
        }
    }

    expected<void, error> ods_open(BookData& b) {
        b.ods_null_days = int32_t(time::detail::days_from_civil(1899, 12) + 29);
        Styles styles;
        {
            auto s = open_book_part(b, "styles.xml");
            if (!s) {
                return unexpected<error>(s.error());
            }
            if (*s) {
                encoding::xml::reader r((*s)->in, part_xml_options());
                if (auto k = read_styles(r, styles, "styles.xml", false); !k) {
                    if ((*s)->guard->exceeded) {
                        return unexpected<error>(part_error("styles.xml", r, (*s)->guard.get()));
                    }
                    return k;
                }
            }
        }
        auto s = open_book_part(b, "content.xml");
        if (!s) {
            return unexpected<error>(s.error());
        }
        if (!*s) {
            return unexpected<error>(make_error(error::reason::not_recognized, "content.xml", {}, "an OpenDocument package without content.xml"));
        }
        auto opts = part_xml_options();
        opts.keep_whitespace = true;
        encoding::xml::reader r((*s)->in, opts);
        auto fail = [&]() { return unexpected<error>(part_error("content.xml", r, (*s)->guard.get())); };
        if (auto k = read_styles(r, styles, "content.xml", true); !k) {
            return (*s)->guard->exceeded ? fail() : k;
        }
        // the cell styles' codes: through their parents to a data style
        for (auto& [name, link] : styles.cell) {
            std::string data = link.first;
            std::string parent = link.second;
            for (int hops = 0; data.empty() && !parent.empty() && hops < 16; ++hops) {
                auto it = styles.cell.find(parent);
                if (it == styles.cell.end()) {
                    break;
                }
                data = it->second.first;
                parent = it->second.second;
            }
            auto d = styles.data.find(data);
            if (d != styles.data.end() && !d->second.empty()) {
                b.ods_format.insert_or_assign(string(name), OdsFormat{string(d->second), is_date_format(d->second)});
            }
        }
        // the body: the tables, their columns' styles, their extent and merges, the names
        bool spreadsheet = false;
        int depth = 0;
        int spreadsheet_depth = -1;
        int table_depth = -1;
        uint64_t row_index = 0;
        SheetEntry* table = nullptr;
        vector<ColumnStyle>* columns = nullptr;
        uint32_t column_at = 0;
        cell_range extent{UINT32_MAX, UINT32_MAX, 0, 0};
        bool any = false;
        uint64_t merges = 0;   // the workbook's merged ranges
        while (auto t = r.next()) {
            if (t->type() == kind::end_element) {
                if (depth == table_depth && table) {
                    table->dimension = any ? extent : cell_range{};
                    table->has_dimension = any;
                    table = nullptr;
                    table_depth = -1;
                }
                --depth;
                continue;
            }
            if (t->type() != kind::start_element) {
                continue;
            }
            ++depth;
            if (element(*t, OfficeNs, "spreadsheet")) {
                spreadsheet = true;
                spreadsheet_depth = depth;
            } else if (element(*t, TableNs, "null-date")) {
                int64_t days = 0;
                double seconds = 0;
                if (parse_iso_datetime(attr_text(*t, TableNs, "date-value"), days, seconds)) {
                    b.ods_null_days = int32_t(std::clamp<int64_t>(days, INT32_MIN, INT32_MAX));
                }
            } else if (element(*t, TableNs, "table") && depth == spreadsheet_depth + 1) {
                if (b.sheets.size() >= 65536) {
                    return unexpected<error>(make_error(error::reason::limit_exceeded, "content.xml", {}, "more than 65 536 tables"));
                }
                SheetEntry e;
                e.name = string(attr_text(*t, TableNs, "name"));
                e.part = string("content.xml");
                e.hidden = styles.hidden_tables.count(attr_text(*t, TableNs, "style-name")) > 0;
                e.ods_index = uint32_t(b.sheets.size());
                b.sheets.push_back(std::move(e));
                b.ods_columns.push_back(vector<ColumnStyle>());
                table = &b.sheets.back();
                columns = &b.ods_columns.back();
                table_depth = depth;
                row_index = 0;
                column_at = 0;
                extent = cell_range{UINT32_MAX, UINT32_MAX, 0, 0};
                any = false;
            } else if (table && element(*t, TableNs, "table-column")) {
                uint64_t n = repeat_of(*t, "number-columns-repeated", MaxColumns);
                auto style = attr_text(*t, TableNs, "default-cell-style-name");
                if (column_at < MaxColumns) {
                    uint32_t count = uint32_t(std::min<uint64_t>(n, MaxColumns - column_at));
                    if (!style.empty() && style != "Default") {
                        columns->push_back(ColumnStyle{column_at, count, string(style)});
                    }
                    column_at += count;
                }
            } else if (table && element(*t, TableNs, "table-row")) {
                uint64_t rows = repeat_of(*t, "number-rows-repeated", MaxRows);
                uint64_t column = 0;
                bool row_used = false;
                uint32_t first = UINT32_MAX, last = 0;
                // the row's cells: their kinds, repeats and spans; their content skipped
                for (;;) {
                    auto c = r.next();
                    if (!c) {
                        return fail();
                    }
                    if (c->type() == kind::end_element) {
                        break;   // the row's end
                    }
                    if (c->type() != kind::start_element) {
                        continue;
                    }
                    bool covered = element(*c, TableNs, "covered-table-cell");
                    if (!covered && !element(*c, TableNs, "table-cell")) {
                        while (r.skip()) {
                        }
                        r.next();
                        continue;
                    }
                    uint64_t n = repeat_of(*c, "number-columns-repeated", MaxColumns);
                    bool used = !covered && (attr(*c, OfficeNs, "value-type") || attr(*c, TableNs, "formula"));
                    uint64_t spanned_c = repeat_of(*c, "number-columns-spanned", MaxColumns);
                    uint64_t spanned_r = repeat_of(*c, "number-rows-spanned", MaxRows);
                    // a cell with text and no value-type is a text too
                    bool text = false;
                    while (auto inner = r.peek()) {
                        if (inner->type() == kind::end_element) {
                            break;
                        }
                        if (inner->type() == kind::start_element && element(*inner, TextNs, "p")) {
                            text = true;
                        }
                        if (!r.skip()) {
                            break;
                        }
                    }
                    r.next();   // the cell's end
                    used = used || (!covered && text);
                    if (used) {
                        if (column + n > MaxColumns || row_index >= MaxRows) {
                            return unexpected<error>(make_error(error::reason::corrupt, "content.xml", {}, "a cell outside the grid (A1:XFD1048576)"));
                        }
                        row_used = true;
                        first = std::min(first, uint32_t(column));
                        last = std::max(last, uint32_t(column + n - 1));
                    }
                    // a merge's first cell: empty or not, its spans make the range
                    if (!covered && (spanned_c > 1 || spanned_r > 1) && column + n <= MaxColumns && row_index < MaxRows) {
                        // one range a cell (a repeated cell's copies each), the rows' repeat not spread;
                        // the workbook's ranges held to what content.xml's bytes so far can make
                        // (a range of 16 bytes for each 8 of XML, 2^20 at most): a repeated
                        // spanned cell asks for 16 384 from 85 bytes
                        uint64_t budget = std::min<uint64_t>(MaxMerges, 1024 + (*s)->guard->count / 8);
                        if (n > budget - std::min(budget, merges)) {
                            return unexpected<error>(make_error(error::reason::limit_exceeded, "content.xml", {},
                                                               "merged cells past what content.xml's size can hold"));
                        }
                        merges += n;
                        for (uint64_t k = 0; k < n; ++k) {
                            cell_range m;
                            m.first_row = uint32_t(row_index);
                            m.first_column = uint32_t(column + k);
                            m.last_row = uint32_t(std::min<uint64_t>(row_index + spanned_r - 1, MaxRows - 1));
                            m.last_column = uint32_t(std::min<uint64_t>(column + k + spanned_c - 1, MaxColumns - 1));
                            table->merges.push_back(m);
                        }
                    }
                    column += n;
                }
                if (row_used) {
                    if (row_index + rows > MaxRows) {
                        return unexpected<error>(make_error(error::reason::corrupt, "content.xml", {}, "a row outside the grid (1..1048576)"));
                    }
                    any = true;
                    extent.first_row = std::min(extent.first_row, uint32_t(row_index));
                    extent.last_row = std::max(extent.last_row, uint32_t(row_index + rows - 1));
                    extent.first_column = std::min(extent.first_column, first);
                    extent.last_column = std::max(extent.last_column, last);
                }
                row_index = std::min<uint64_t>(row_index + rows, MaxRows + 1);
                --depth;
            } else if (element(*t, TableNs, "named-range")) {
                auto name = attr_text(*t, TableNs, "name");
                auto range = ods_range(attr_text(*t, TableNs, "cell-range-address"));
                if (!name.empty() && range) {
                    b.names.insert_or_assign(string(name), *range);
                }
            }
        }
        if (r.last_error()) {
            return fail();
        }
        if (!spreadsheet) {
            return unexpected<error>(make_error(error::reason::not_recognized, "content.xml", {}, "not a spreadsheet (no office:spreadsheet)"));
        }
        return {};
    }

    expected<sorted_map<string, string>, error> ods_properties(const BookData& b) {
        sorted_map<string, string> out;
        auto s = open_book_part(b, "meta.xml");
        if (!s) {
            return unexpected<error>(s.error());
        }
        if (!*s) {
            return out;
        }
        encoding::xml::reader r((*s)->in, part_xml_options());
        std::string field;
        std::string text;
        std::string keywords;
        bool in_meta = false;
        int depth = 0;
        int meta_depth = 0;
        while (auto t = r.next()) {
            if (t->type() == kind::start_element) {
                ++depth;
                if (element(*t, OfficeNs, "meta")) {
                    in_meta = true;
                    meta_depth = depth;
                } else if (in_meta && depth == meta_depth + 1) {
                    auto local = t->local_name().as_string_view();
                    bool dc = t->namespace_uri().as_string_view() == "http://purl.org/dc/elements/1.1/";
                    field = dc && local == "title" ? "title" : dc && local == "subject" ? "subject" : dc && local == "description" ? "description"
                          : dc && local == "creator" ? "last_modified_by" : dc && local == "date" ? "modified"
                          : local == "initial-creator" ? "creator" : local == "creation-date" ? "created" : local == "keyword" ? "keyword" : "";
                    text.clear();
                }
            } else if (t->type() == kind::text && in_meta && depth >= meta_depth + 1) {
                text.append(t->text().as_string_view());
            } else if (t->type() == kind::end_element) {
                if (in_meta && depth == meta_depth + 1 && !field.empty()) {
                    if (field == "keyword") {
                        keywords += keywords.empty() ? text : ", " + text;
                    } else {
                        out.insert_or_assign(string(field), string(text));
                    }
                    field.clear();
                }
                if (depth == meta_depth) {
                    in_meta = false;
                }
                --depth;
            }
        }
        if (r.last_error()) {
            return unexpected<error>(part_error("meta.xml", r, (*s)->guard.get()));
        }
        if (!keywords.empty()) {
            out.insert_or_assign(string("keywords"), string(keywords));
        }
        if (out.find(string("creator")) == out.end()) {
            if (auto it = out.find(string("last_modified_by")); it != out.end()) {
                out.insert_or_assign(string("creator"), it->second);
            }
        }
        return out;
    }

    // ---- the rows of a table

    bool OdsRows::_fail(error::reason why, std::string_view cell, std::string_view words) {
        failure = make_error(why, "content.xml", cell, words);
        _done = true;
        return false;
    }

    bool OdsRows::_open() {
        _started = true;
        auto s = open_book_part(*_b, "content.xml");
        if (!s) {
            failure = s.error();
            _done = true;
            return false;
        }
        if (!*s) {
            return _fail(error::reason::corrupt, {}, "content.xml is missing");
        }
        _guard = (*s)->guard;
        auto opts = part_xml_options();
        opts.keep_whitespace = true;
        _r.emplace((*s)->in, opts);
        // to the table: the sheet-th table:table of office:spreadsheet
        int depth = 0;
        int spreadsheet_depth = -1;
        size_t seen = 0;
        while (auto t = _r->next()) {
            if (t->type() == kind::end_element) {
                --depth;
                continue;
            }
            if (t->type() != kind::start_element) {
                continue;
            }
            ++depth;
            if (element(*t, OfficeNs, "spreadsheet")) {
                spreadsheet_depth = depth;
            } else if (element(*t, TableNs, "table") && depth == spreadsheet_depth + 1) {
                if (seen++ == _sheet) {
                    return true;
                }
                while (_r->skip()) {
                }
            }
        }
        if (_r->last_error()) {
            failure = part_error("content.xml", *_r, _guard.get());
        } else {
            failure = make_error(error::reason::corrupt, "content.xml", {}, "the table is not there");
        }
        _done = true;
        return false;
    }

    bool OdsRows::_row(const token& start, vector<cell>& row) {
        uint64_t rows = repeat_of(start, "number-rows-repeated", MaxRows);
        _row_style = string(attr_text(start, TableNs, "default-cell-style-name"));
        row.clear();
        uint64_t column = 0;
        bool used = false;
        const auto& columns = _b->ods_columns[_sheet];
        std::string text;
        for (;;) {
            auto c = _r->next();
            if (!c) {
                failure = part_error("content.xml", *_r, _guard.get());
                _done = true;
                return false;
            }
            if (c->type() == kind::end_element) {
                break;
            }
            if (c->type() != kind::start_element) {
                continue;
            }
            bool covered = element(*c, TableNs, "covered-table-cell");
            if (!covered && !element(*c, TableNs, "table-cell")) {
                while (_r->skip()) {
                }
                _r->next();
                continue;
            }
            uint64_t n = repeat_of(*c, "number-columns-repeated", MaxColumns);
            std::string type = attr_text(*c, OfficeNs, "value-type");
            std::string calc_type = attr_text(*c, CalcextNs, "value-type");
            std::string formula = attr_text(*c, TableNs, "formula");
            std::string style = attr_text(*c, TableNs, "style-name");
            std::string value = attr_text(*c, OfficeNs, "value");
            std::string date = attr_text(*c, OfficeNs, "date-value");
            std::string time = attr_text(*c, OfficeNs, "time-value");
            std::string boolean = attr_text(*c, OfficeNs, "boolean-value");
            const auto* string_value = attr(*c, OfficeNs, "string-value");
            text.clear();
            uint64_t budget = (_guard ? _guard->count : 0) + (uint64_t(1) << 16);
            if (!ods_cell_text(*_r, text, _spaces, budget)) {
                if (_r->last_error()) {
                    failure = part_error("content.xml", *_r, _guard.get());
                    _done = true;
                    return false;
                }
                return _fail(error::reason::limit_exceeded, ref_text(_row_index, uint32_t(std::min<uint64_t>(column, MaxColumns - 1))),
                             "spaces (text:s) past the part's size");
            }
            if (covered) {
                column += n;
                continue;
            }
            cell v;
            CellAccess::system(v, DateSystem::ods);
            CellAccess::ods_null(v, _b->ods_null_days);
            if (!formula.empty() && _b->options.formulas) {
                CellAccess::formula(v, string(formula_from_ods(formula)));
            }
            // the format: the cell's style, else the row's, else the column's
            std::string style_name = style;
            if (style_name.empty()) {
                style_name = std::string(_row_style.as_string_view());
            }
            if (style_name.empty() && !columns.empty()) {
                // the runs in increasing first column (ods_open): the last starting at or before it
                auto it = std::upper_bound(columns.begin(), columns.end(), column, [](uint64_t c, const ColumnStyle& cs) { return c < cs.first; });
                if (it != columns.begin() && column < uint64_t((it - 1)->first) + (it - 1)->count) {
                    style_name = std::string((it - 1)->style.as_string_view());
                }
            }
            bool date_format = false;
            if (!style_name.empty()) {
                if (auto it = _b->ods_format.find(string(style_name)); it != _b->ods_format.end()) {
                    CellAccess::format(v, it->second.code);
                    date_format = it->second.date;
                }
            }
            std::string where = ref_text(_row_index < MaxRows ? _row_index : MaxRows - 1, uint32_t(std::min<uint64_t>(column, MaxColumns - 1)));
            if (calc_type == "error") {
                CellAccess::set(v, cell::kind::error);
                CellAccess::text(v, string(text));
            } else if (type == "float" || type == "percentage" || type == "currency") {
                double d = 0;
                if (!parse_number(value, d)) {
                    return _fail(error::reason::corrupt, where, "a number cell's office:value is no number");
                }
                // a float shown through a date style is a date (its value
                // the days from the null date), as XLSX's number of a date format
                CellAccess::set(v, type == "float" && date_format ? cell::kind::date : cell::kind::number);
                CellAccess::number(v, d);
                if (type == "percentage" && v.format().empty()) {
                    CellAccess::format(v, string("0%"));
                }
            } else if (type == "date") {
                int64_t days = 0;
                double seconds = 0;
                if (!parse_iso_datetime(date, days, seconds)) {
                    return _fail(error::reason::corrupt, where, "a date cell's office:date-value is no date");
                }
                CellAccess::set(v, cell::kind::date);
                CellAccess::number(v, double(days - _b->ods_null_days) + seconds / 86400.0);
                if (v.format().empty()) {
                    CellAccess::format(v, string(seconds == 0 ? "yyyy-mm-dd" : "yyyy-mm-dd hh:mm:ss"));
                }
            } else if (type == "time") {
                double seconds = 0;
                if (!parse_iso_duration(time, seconds)) {
                    return _fail(error::reason::corrupt, where, "a time cell's office:time-value is no duration");
                }
                CellAccess::set(v, cell::kind::date);
                CellAccess::number(v, seconds / 86400.0);
                if (v.format().empty()) {
                    CellAccess::format(v, string("hh:mm:ss"));
                }
            } else if (type == "boolean") {
                CellAccess::set(v, cell::kind::boolean);
                CellAccess::boolean(v, boolean == "true" || boolean == "1");
            } else if (type == "string" || (type.empty() && !text.empty())) {
                CellAccess::set(v, cell::kind::text);
                CellAccess::text(v, string_value ? string_value->value : string(text));
            } else if (!type.empty() && type != "void") {
                return _fail(error::reason::corrupt, where, "a value type the format does not have");
            }
            bool empty = v.type() == cell::kind::empty && v.formula().empty();
            if (empty) {
                column += n;
                continue;
            }
            if (column + n > MaxColumns) {
                return _fail(error::reason::corrupt, where, "a cell past column XFD");
            }
            if (row.size() < column + n) {
                size_t old = row.size();
                row.resize(size_t(column + n));
                for (size_t k = old; k < row.size(); ++k) {
                    CellAccess::place(row[k], 0, uint32_t(k));
                }
            }
            for (uint64_t k = 0; k < n; ++k) {
                cell copy = v;
                CellAccess::place(copy, 0, uint32_t(column + k));
                row[size_t(column + k)] = std::move(copy);
            }
            used = true;
            column += n;
        }
        if (!used) {
            _row_index = uint32_t(std::min<uint64_t>(uint64_t(_row_index) + rows, MaxRows));
            return true;
        }
        if (uint64_t(_row_index) + rows > MaxRows) {
            return _fail(error::reason::corrupt, {}, "a row outside the grid (1..1048576)");
        }
        for (auto& c : row) {
            CellAccess::place(c, _row_index, c.column());
        }
        if (rows > 1) {
            _repeat = row;
            _repeats_left = rows - 1;
        }
        return true;
    }

    bool OdsRows::next(vector<cell>& row) {
        if (!_started && !_open()) {
            return false;
        }
        if (_done) {
            return false;
        }
        if (_repeats_left) {
            --_repeats_left;
            ++_row_index;
            row.clear();
            for (const auto& c : _repeat) {
                cell copy = c;
                CellAccess::place(copy, _row_index, c.column());
                row.push_back(std::move(copy));
            }
            _cells += row.size();
            if (_cells > _b->options.max_cells) {
                return _fail(error::reason::limit_exceeded, {}, "the rows repeated past sheet_read_options::max_cells");
            }
            if (!_repeats_left) {
                _repeat.clear();
                ++_row_index;
            }
            return true;
        }
        int depth = 0;   // the elements open inside the table (row groups, header rows)
        while (auto t = _r->next()) {
            if (t->type() == kind::end_element) {
                if (depth == 0) {
                    _done = true;   // the table's end
                    return false;
                }
                --depth;
                continue;
            }
            if (t->type() != kind::start_element) {
                continue;
            }
            if (element(*t, TableNs, "table-row")) {
                uint32_t before = _row_index;
                if (!_row(*t, row)) {
                    return false;
                }
                if (row.empty() || _row_index != before) {
                    row.clear();
                    continue;   // an empty row (or rows), passed over
                }
                _cells += row.size();
                if (_cells > _b->options.max_cells) {
                    return _fail(error::reason::limit_exceeded, {}, "the rows repeated past sheet_read_options::max_cells");
                }
                if (!_repeats_left) {
                    ++_row_index;
                }
                return true;
            }
            if (element(*t, TableNs, "table-row-group") || element(*t, TableNs, "table-header-rows") || element(*t, TableNs, "table-rows")) {
                ++depth;
                continue;
            }
            // columns, shapes, anything else of the table: passed over whole
            while (_r->skip()) {
            }
            _r->next();
        }
        if (_r->last_error()) {
            failure = part_error("content.xml", *_r, _guard.get());
        } else {
            failure = make_error(error::reason::corrupt, "content.xml", {}, "content.xml ends inside a table");
        }
        _done = true;
        return false;
    }
}
