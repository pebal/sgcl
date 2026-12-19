//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/office/sheets.h (DESIGN 570: the compiled library)
#include <sgcl/compress/error.h>
#include <sgcl/compress/zip.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/generator.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/map.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/encoding/error.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/stream.h>
#include <sgcl/io/virtual_fs.h>
#include <sgcl/io/writer.h>
#include <sgcl/office/error.h>
#include <sgcl/office/sheets.h>
#include <sgcl/io/file.h>
#include <sgcl/encoding/compound_file.h>
#include <sgcl/time/datetime.h>
#include <src/office/detail/number_format.h>
#include <src/office/detail/odf_package.h>
#include <src/office/detail/package.h>
#include <src/office/detail/package_crypto.h>
#include <src/office/detail/sheet_text.h>
#include <src/office/sheets_state.h>
#include <src/core/detail/counted_memory.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::office {
    // ---- cell

    optional<time::datetime> cell::date() const {
        if (_kind != kind::date) {
            return nullopt;
        }
        return detail::serial_to_date(_number, detail::CellAccess::system(*this), _ods_null);
    }

    string cell::to_string() const {
        std::string out;
        switch (_kind) {
            case kind::empty:
                return string();
            case kind::text:
                if (!_format.empty()) {
                    detail::format_text(_text.as_string_view(), _format.as_string_view(), out);
                    return string(out);
                }
                return _text;
            case kind::error:
                return _text;
            case kind::boolean:
                return string(_boolean ? "TRUE" : "FALSE");
            case kind::number:
            case kind::date: {
                std::string_view code = _format.as_string_view();
                if (code.empty() && _kind == kind::date) {
                    code = "yyyy-mm-dd hh:mm:ss";
                }
                if (!code.empty() && detail::format_number(_number, code, detail::CellAccess::system(*this), _ods_null, out)) {
                    return string(out);
                }
                out.clear();
                detail::put_number(out, _number);
                return string(out);
            }
        }
        return string();
    }

    // ---- cell_range

    expected<cell_range, error> cell_range::parse(string_view a1) noexcept {
        std::string_view s = a1;
        auto bad = [&]() {
            return unexpected<error>(error(error::reason::corrupt, string(), string(), string("not a range of cells: \"" + std::string(s.substr(0, 64)) + "\"")));
        };
        size_t colon = s.find(':');
        std::string_view a = colon == std::string_view::npos ? s : s.substr(0, colon);
        std::string_view b = colon == std::string_view::npos ? s : s.substr(colon + 1);
        cell_range r;
        if (!detail::parse_ref(a, r.first_row, r.first_column) || !detail::parse_ref(b, r.last_row, r.last_column)) {
            return bad();
        }
        if (r.first_row > r.last_row) {
            std::swap(r.first_row, r.last_row);
        }
        if (r.first_column > r.last_column) {
            std::swap(r.first_column, r.last_column);
        }
        return r;
    }

    string cell_range::to_string() const {
        std::string s;
        detail::put_ref(s, first_row, first_column);
        if (last_row != first_row || last_column != first_column) {
            s += ':';
            detail::put_ref(s, last_row, last_column);
        }
        return string(s);
    }

    // ---- workbook

    error detail::sealed_failure(const BookData& b, const error& e) {
        switch (e.why()) {
            case error::reason::corrupt:
            case error::reason::not_recognized:
            case error::reason::unsupported:
            case error::reason::limit_exceeded:
                break;
            default:
                return e;   // the program's call (invalid_argument), the file (io), the password's own answers
        }
        if (b.sealed) {
            return *b.sealed;
        }
        std::string_view part = e.part().as_string_view();
        auto it = std::lower_bound(b.odf_parts.begin(), b.odf_parts.end(), part, [](const OdfDecrypted::Part& p, std::string_view n) {
            return std::string_view(p.name) < n;
        });
        if (it != b.odf_parts.end() && it->name == part && !it->authenticated) {
            return odf_wrong_password(part);
        }
        return e;
    }

    namespace {
        // The bytes of a CFB (OLE2) container: an encrypted OOXML package, or a legacy .xls
        bool is_cfb(const uint8_t* p, size_t n) noexcept {
            static const uint8_t Magic[8] = {0xD0, 0xCF, 0x11, 0xE0, 0xA1, 0xB1, 0x1A, 0xE1};
            return n >= 8 && std::equal(Magic, Magic + 8, p);
        }

        error cfb_failure(const encoding::error& e) {
            auto why = e.code() == encoding::errc::io ? error::reason::io
                     : e.code() == encoding::errc::limit_exceeded ? error::reason::limit_exceeded
                                                                   : error::reason::corrupt;
            return detail::make_error(why, {}, {}, e.message().as_string_view());
        }

        // An encrypted ODF package holding a whole package is opened as any,
        // once: the package inside is read by a second turn of the loop,
        // which refuses one more level (an encrypted package inside it), so
        // the turns are two at most whatever the file
        expected<workbook, error> finish(const tracked_ptr<detail::BookData>& b, const crypto::secret_bytes* password, bool inner) {
            for (;;) {
                auto mime = detail::odf_mimetype(*b->zip, b->limits);
                if (!mime) {
                    return unexpected<error>(mime.error());
                }
                bool ods = mime->rfind(std::string(detail::OdsMimeType), 0) == 0;
                if (!ods && mime->empty() && !detail::find_part(*b->zip, "[Content_Types].xml") && detail::find_part(*b->zip, "content.xml")) {
                    ods = true;   // a package without its mimetype entry: its content tells
                }
                if (!mime->empty() && !ods) {
                    return unexpected<error>(detail::make_error(error::reason::not_recognized, "mimetype", {}, "an OpenDocument package that is no spreadsheet: " + mime->substr(0, 80)));
                }
                if (ods) {
                    auto manifest = detail::odf_manifest(*b->zip, b->limits);
                    if (!manifest) {
                        return unexpected<error>(manifest.error());
                    }
                    if (detail::odf_any_encrypted(*manifest)) {
                        if (inner) {
                            return unexpected<error>(detail::make_error(error::reason::corrupt, "encrypted-package", {}, "an encrypted package inside an encrypted package"));
                        }
                        auto d = detail::odf_open_encrypted(*b->zip, b->package_bytes, *manifest, b->limits, password, b->options.kdf, false);
                        if (!d) {
                            return unexpected<error>(d.error());
                        }
                        if (d->whole) {
                            // the package it holds, opened as any (one level); under CBC nothing
                            // authenticated it: every failure of it the one answer
                            if (!d->authenticated) {
                                b->sealed = detail::odf_wrong_password("encrypted-package");
                            }
                            b->decrypted = std::move(d->inner);
                            auto z = compress::zip::archive::from(b->decrypted.as_slice());
                            if (!z) {
                                return unexpected<error>(detail::make_error(error::reason::corrupt, "encrypted-package", {}, z.error().message().as_string_view()));
                            }
                            b->zip = *z;
                            password = nullptr;
                            inner = true;
                            continue;
                        }
                        b->odf_parts = std::move(d->parts);
                    }
                    b->format = detail::Format::ods;
                    if (auto o = detail::ods_open(*b); !o) {
                        return unexpected<error>(o.error());
                    }
                } else {
                    if (!detail::find_part(*b->zip, "[Content_Types].xml") && !detail::find_part(*b->zip, "_rels/.rels")) {
                        return unexpected<error>(detail::make_error(error::reason::not_recognized, {}, {}, "a zip that is neither an OOXML nor an OpenDocument package"));
                    }
                    b->format = detail::Format::xlsx;
                    if (auto o = detail::xlsx_open(*b); !o) {
                        return unexpected<error>(o.error());
                    }
                }
                return detail::CellAccess::book_handle(b);
            }
        }

        // A workbook's open: a failure the decrypted bytes caused answered as sealed_failure says
        expected<workbook, error> opened(const tracked_ptr<detail::BookData>& b, expected<workbook, error>&& w) {
            if (!w) {
                return unexpected<error>(detail::sealed_failure(*b, w.error()));
            }
            return std::move(w);
        }

        tracked_ptr<detail::BookData> book_of(const sheet_read_options& o) {
            auto b = detail::CellAccess::new_book();
            // the caller's secret is not kept: the options copied here, on the
            // stack, without it (the copy's password zeroed by reset), then
            // into the state, which so never holds the password even for a
            // moment (the key work takes it from password_of, plain memory)
            sheet_read_options kept(o);
            kept.password.reset();
            b->options = std::move(kept);
            b->limits.max_part_bytes = o.max_part_bytes;
            b->limits.max_ratio = o.max_ratio;
            return b;
        }

        // The password of the options, checked and copied
        expected<optional<crypto::secret_bytes>, error> password_of(const optional<crypto::secret_text>& p) {
            if (!p) {
                return optional<crypto::secret_bytes>();
            }
            auto c = detail::checked_password(p->as_span(), false);
            if (!c) {
                return unexpected<error>(c.error());
            }
            return optional<crypto::secret_bytes>(std::move(*c));
        }

        // An encrypted OOXML package in its compound file, opened
        expected<workbook, error> open_cfb(const expected<encoding::compound_file, encoding::error>& cfb, const sheet_read_options& o,
                                           const optional<crypto::secret_bytes>& password) {
            if (!cfb) {
                return unexpected<error>(cfb_failure(cfb.error()));
            }
            if (!detail::ooxml_encrypted(*cfb)) {
                return unexpected<error>(detail::make_error(error::reason::unsupported, {}, {}, "a CFB container: a legacy .xls workbook, which is not read"));
            }
            auto b = book_of(o);
            bool authenticated = false;
            auto plain = detail::ooxml_decrypt(*cfb, password ? &*password : nullptr, o.kdf, o.max_part_bytes, &authenticated);
            if (!plain) {
                return unexpected<error>(plain.error());
            }
            if (!authenticated) {
                b->sealed = detail::ooxml_wrong_password(false);   // standard, or agile without dataIntegrity
            }
            b->decrypted = std::move(*plain);
            auto z = compress::zip::archive::from(b->decrypted.as_slice());
            if (!z) {
                return unexpected<error>(detail::sealed_failure(*b, detail::make_error(error::reason::corrupt, "EncryptedPackage", {}, z.error().message().as_string_view())));
            }
            b->zip = *z;
            return opened(b, finish(b, nullptr, true));
        }
    }

    expected<workbook, error> workbook::open(const string& path, const sheet_read_options& o) {
        auto password = password_of(o.password);
        if (!password) {
            return unexpected<error>(password.error());
        }
        auto f = io::open(path);
        if (!f) {
            return unexpected<error>(detail::make_error(error::reason::io, {}, {}, f.error().message().as_string_view()));
        }
        uint8_t head[8] = {};
        auto n = f->read_full(span<byte>(reinterpret_cast<byte*>(head), 8));
        if (!n) {
            (void)f->close();   // never left to the collector (RULES 3.13; DESIGN 1082 H)
            return unexpected<error>(detail::make_error(error::reason::io, {}, {}, n.error().message().as_string_view()));
        }
        if (is_cfb(head, *n)) {
            // the compound file's sectors read from the file as needed: the
            // package decrypted into one buffer of its size
            auto w = open_cfb(encoding::compound_file::open(*f), o, *password);
            (void)f->close();
            return w;
        }
        auto info = f->stat();
        (void)f->close();
        auto z = compress::zip::archive::open(path);
        if (!z) {
            if (z.error().code() == compress::errc::io) {
                return unexpected<error>(detail::make_error(error::reason::io, {}, {}, z.error().message().as_string_view()));
            }
            return unexpected<error>(detail::make_error(error::reason::not_recognized, {}, {}, z.error().message().as_string_view()));
        }
        auto b = book_of(o);
        b->zip = *z;
        b->package_bytes = info ? info->size : 0;
        return opened(b, finish(b, *password ? &**password : nullptr, false));
    }

    expected<workbook, error> workbook::open(const io::fs& tree, const string& name, const sheet_read_options& o) {
        auto data = tree.read_file(name);
        if (!data) {
            return unexpected<error>(detail::make_error(error::reason::io, {}, {}, data.error().message().as_string_view()));
        }
        return from_bytes(*data, o);
    }

    expected<workbook, error> workbook::from_bytes(const slice<const byte>& data, const sheet_read_options& o) {
        auto password = password_of(o.password);
        if (!password) {
            return unexpected<error>(password.error());
        }
        const auto* p = reinterpret_cast<const uint8_t*>(data.data());
        if (is_cfb(p, data.size())) {
            return open_cfb(encoding::compound_file::read(data), o, *password);
        }
        auto z = compress::zip::archive::from(data);
        if (!z) {
            return unexpected<error>(detail::make_error(error::reason::not_recognized, {}, {}, z.error().message().as_string_view()));
        }
        auto b = book_of(o);
        b->zip = *z;
        b->package_bytes = data.size();
        return opened(b, finish(b, *password ? &**password : nullptr, false));
    }

    namespace {
        // An empty handle's operation: the logic_error at the call (DESIGN 782)
        constexpr const char* WorkbookName = "office::workbook";
        constexpr const char* SheetName = "office::sheet";
        constexpr const char* WriterName = "office::workbook_writer";
    }

    size_t workbook::sheet_count() const {
        return io::detail::held(_s, WorkbookName)->sheets.size();
    }

    expected<sheet, error> workbook::sheet_at(size_t index) const {
        if (index >= io::detail::held(_s, WorkbookName)->sheets.size()) {
            return unexpected<error>(detail::make_error(error::reason::invalid_argument, {}, {},
                                                        "no sheet " + std::to_string(index) + " (the workbook has " + std::to_string(sheet_count()) + ")"));
        }
        auto& e = _s->sheets[index];
        if (!e.has_dimension && _s->format == detail::Format::xlsx) {
            auto d = detail::xlsx_dimension(*_s, e);
            if (!d) {
                return unexpected<error>(detail::sealed_failure(*_s, d.error()));
            }
            e.dimension = d->first;
            e.has_dimension = true;
        }
        tracked_ptr<sheet::State> st = make_tracked<sheet::State>();
        st->book = _s;
        st->index = index;
        sheet s;
        s._s = st;
        return s;
    }

    expected<sheet, error> workbook::sheet_named(string_view name) const {
        const auto& sheets = io::detail::held(_s, WorkbookName)->sheets;
        for (size_t i = 0; i < sheets.size(); ++i) {
            if (sheets[i].name == name) {
                return sheet_at(i);
            }
        }
        return unexpected<error>(detail::make_error(error::reason::invalid_argument, {}, {}, "no sheet named \"" + std::string(name.substr(0, 64)) + "\""));
    }

    vector<string> workbook::sheet_names() const {
        vector<string> out;
        for (const auto& e : io::detail::held(_s, WorkbookName)->sheets) {
            out.push_back(e.name);
        }
        return out;
    }

    bool workbook::date1904() const {
        return io::detail::held(_s, WorkbookName)->date1904;
    }

    expected<sorted_map<string, string>, error> workbook::properties() const {
        auto p = io::detail::held(_s, WorkbookName)->format == detail::Format::xlsx ? detail::xlsx_properties(*_s) : detail::ods_properties(*_s);
        if (!p) {
            return unexpected<error>(detail::sealed_failure(*_s, p.error()));
        }
        return p;
    }

    sorted_map<string, cell_range> workbook::defined_names() const {
        return io::detail::held(_s, WorkbookName)->names;
    }

    // ---- sheet

    const string& sheet::name() const {
        return io::detail::held(_s, SheetName)->book->sheets[_s->index].name;
    }

    bool sheet::hidden() const {
        return io::detail::held(_s, SheetName)->book->sheets[_s->index].hidden;
    }

    cell_range sheet::dimension() const {
        return io::detail::held(_s, SheetName)->book->sheets[_s->index].dimension;
    }

    expected<vector<cell_range>, error> sheet::merged() const {
        const auto& b = *io::detail::held(_s, SheetName)->book;
        const auto& e = b.sheets[_s->index];
        if (b.format == detail::Format::ods) {
            return e.merges;
        }
        auto m = detail::xlsx_merged(b, e);
        if (!m) {
            return unexpected<error>(detail::sealed_failure(b, m.error()));
        }
        return m;
    }

    namespace {
        // The rows' coroutine: the sheet's state a parameter, copied into the
        // frame when the generator is made (a sheet that is a temporary of the
        // caller's expression is gone by the first resume)
        generator<expected<vector<cell>, error>> rows_of(tracked_ptr<detail::SheetData> s) {
            const auto& b = *s->book;
            const auto& e = b.sheets[s->index];
            vector<cell> row;
            if (b.format == detail::Format::xlsx) {
                detail::XlsxRows rows(b, e);
                while (rows.next(row)) {
                    co_yield row;
                    row = vector<cell>();
                }
                if (rows.failure) {
                    co_yield unexpected<error>(detail::sealed_failure(b, *rows.failure));
                }
            } else {
                detail::OdsRows rows(b, e, s->index);
                while (rows.next(row)) {
                    co_yield row;
                    row = vector<cell>();
                }
                if (rows.failure) {
                    co_yield unexpected<error>(detail::sealed_failure(b, *rows.failure));
                }
            }
        }
    }

    generator<expected<vector<cell>, error>> sheet::rows() const {
        return rows_of(static_pointer_cast<detail::SheetData>(io::detail::held(_s, SheetName)));
    }

    namespace {
        // read_all's bound on the cells it holds (48 bytes each): 16 a byte of the sheet's part read,
        // beyond the first 65 536 (a row of 16 384 and more of a short part). A cell of a real file
        // takes 4 bytes at least (<c/>; 15 or more with a value), an ODS cell 19: 16 a byte leaves the
        // padding of sparse rows and ODS's repeats 64 times the densest sheet (RULES §5 "Limits": the
        // figure changes only by a DESIGN entry)
        constexpr uint64_t ReadAllCellsPerByte = 16;
        constexpr uint64_t ReadAllFloor = uint64_t(1) << 16;
    }

    expected<vector<vector<cell>>, error> sheet::read_all() const {
        const auto& b = *io::detail::held(_s, SheetName)->book;
        const auto& e = b.sheets[_s->index];
        vector<vector<cell>> out;
        uint64_t cells = 0;
        auto take = [&](auto& rows) -> expected<vector<vector<cell>>, error> {
            vector<cell> row;
            while (rows.next(row)) {
                uint32_t index = row.empty() ? 0 : row.front().row();
                cells += row.size();
                if (cells > b.options.max_cells) {
                    return unexpected<error>(detail::sealed_failure(b, detail::make_error(error::reason::limit_exceeded, e.part.as_string_view(), {}, "the sheet's cells past sheet_read_options::max_cells")));
                }
                // the cells held, the empty ones a row is padded with and an ODS repeat's included, at most
                // ReadAllCellsPerByte a byte of the part read (module review O1: 23 KB of an XLSX of one
                // cell at XFD a row held 3.4 GB under max_cells); rows() streams a sheet past it
                if (cells > ReadAllFloor && cells / ReadAllCellsPerByte > rows.read_bytes()) {
                    return unexpected<error>(detail::sealed_failure(b, detail::make_error(error::reason::limit_exceeded, e.part.as_string_view(), {},
                                                                                       "read_all: the sheet's cells past 16 a byte of its part (rows() reads it row by row)")));
                }
                if (index < out.size()) {
                    // a row out of the file's order: its cells put over the row held
                    auto& held = out[index];
                    if (held.size() < row.size()) {
                        held.resize(row.size());
                    }
                    for (size_t k = 0; k < row.size(); ++k) {
                        if (row[k].type() != cell::kind::empty || !row[k].formula().empty()) {
                            held[k] = row[k];
                        }
                    }
                } else {
                    while (out.size() < index) {
                        out.push_back(vector<cell>());
                    }
                    out.push_back(std::move(row));
                }
                row = vector<cell>();
            }
            if (rows.failure) {
                return unexpected<error>(detail::sealed_failure(b, *rows.failure));
            }
            return std::move(out);
        };
        if (b.format == detail::Format::xlsx) {
            detail::XlsxRows rows(b, e);
            return take(rows);
        }
        detail::OdsRows rows(b, e, _s->index);
        return take(rows);
    }

    // ---- writing

    namespace detail {
        office::style effective_style(const cell_value& v) {
            office::style s = v.style() ? *v.style() : office::style();
            if (v.type() == cell_value::kind::date && s.format.empty()) {
                const auto& d = v.date();
                bool whole = d.hour() == 0 && d.minute() == 0 && d.second() == 0 && d.nanosecond() == 0;
                s.format = string(whole ? "yyyy-mm-dd" : "yyyy-mm-dd hh:mm:ss");
            }
            return s;
        }

        uint32_t style_of(WriterData& w, const office::style& s) {
            if (s == office::style()) {
                return 0;
            }
            std::string key(s.format.as_string_view());
            key += '\x1F';
            key += char('0' + s.bold) + std::string(1, char('0' + s.italic)) + char('0' + s.wrap) + char('0' + int(s.horizontal));
            key += s.fill ? std::to_string(*s.fill) : "-";
            key += '\x1F';
            key += s.color ? std::to_string(*s.color) : "-";
            string k(key);
            auto it = w.style_index.find(k);
            if (it != w.style_index.end()) {
                return it->second;
            }
            uint32_t id = uint32_t(w.styles.size());
            w.styles.push_back(s);
            w.style_index.insert_or_assign(k, id);
            return id;
        }

        uint32_t string_of(WriterData& w, const string& s) {
            ++w.string_refs;
            auto it = w.strings.find(s);
            if (it != w.strings.end()) {
                return it->second;
            }
            uint32_t id = uint32_t(w.string_list.size());
            w.string_list.push_back(s);
            w.strings.insert_or_assign(s, id);
            return id;
        }
    }

    namespace {
        bool ends_with(std::string_view s, std::string_view e) noexcept {
            if (s.size() < e.size()) {
                return false;
            }
            for (size_t i = 0; i < e.size(); ++i) {
                char c = s[s.size() - e.size() + i];
                if (c >= 'A' && c <= 'Z') {
                    c = char(c + 32);
                }
                if (c != e[i]) {
                    return false;
                }
            }
            return true;
        }

        // A sheet's name as Excel takes it: 1 to 31 characters, none of []:*?/\, not quoted at an end
        const char* name_problem(std::string_view n) noexcept {
            if (n.empty()) {
                return "an empty sheet name";
            }
            size_t chars = 0;
            for (unsigned char c : n) {
                if ((c & 0xC0) != 0x80) {
                    chars += c >= 0xF0 ? 2 : 1;
                }
                if (c == '[' || c == ']' || c == ':' || c == '*' || c == '?' || c == '/' || c == '\\' || c < 0x20) {
                    return "a sheet name with one of []:*?/\\ or a control character";
                }
            }
            if (chars > 31) {
                return "a sheet name past 31 characters";
            }
            if (n.front() == '\'' || n.back() == '\'') {
                return "a sheet name that starts or ends with an apostrophe";
            }
            return nullptr;
        }

        // Excel's comparison of names: case and width alike; here ASCII's case
        std::string folded(std::string_view n) {
            std::string out(n);
            for (auto& c : out) {
                if (c >= 'A' && c <= 'Z') {
                    c = char(c + 32);
                }
            }
            return out;
        }

        expected<void, error> kept(detail::WriterData& w) {
            if (w.failed) {
                return unexpected<error>(*w.failed);
            }
            return {};
        }

        // The first error kept; the sheet's text gathered is let go of with
        // it (RULES 4 "Errors": a writer whose flush failed releases what it
        // gathered), nothing more being written
        expected<void, error> keep(detail::WriterData& w, const expected<void, error>& r) {
            if (!r && !w.failed) {
                w.failed = r.error();
                sgcl::detail::CountedString().swap(w.pending);
            }
            return r;
        }

        // A password: its keys made now (the hash chain, the KDF), the plain
        // package gathered until close
        expected<void, error> arm(detail::WriterData& s, const workbook_write_options& o) {
            if (!o.password) {
                return {};
            }
            auto pw = detail::checked_password(o.password->as_span(), true);
            if (!pw) {
                return unexpected<error>(pw.error());
            }
            if (o.spin_count < 1 || o.spin_count > 10'000'000) {
                return unexpected<error>(detail::make_error(error::reason::invalid_argument, {}, {}, "a spin_count outside 1 to 10 000 000"));
            }
            s.final_out = s.out;
            if (s.format == workbook_format::xlsx) {
                s.agile = detail::agile_keys(*pw, o.spin_count);
                s.sink = make_tracked<detail::VectorSink>(8);   // 8 bytes for agile's StreamSize, before the package
            } else {
                s.odf_keys = detail::odf_write_keys(*pw, o.odf, o.spin_count, 3);   // content.xml, styles.xml, meta.xml
                s.sink = make_tracked<detail::VectorSink>(0);
            }
            s.out = io::writer(s.sink);
            return {};
        }

        expected<workbook_writer, error> made(const tracked_ptr<detail::WriterData>& s) {
            auto r = s->format == workbook_format::xlsx ? detail::xlsx_begin(*s) : detail::ods_begin(*s);
            if (!r) {
                return unexpected<error>(r.error());
            }
            s->styles.push_back(office::style());
            return detail::CellAccess::writer_handle(s);
        }
    }

    expected<workbook_writer, error> workbook_writer::create(const string& path, const workbook_write_options& o) {
        workbook_format f = o.format;
        std::string_view p = path.as_string_view();
        if (ends_with(p, ".ods")) {
            f = workbook_format::ods;
        } else if (ends_with(p, ".xlsx") || ends_with(p, ".xlsm")) {
            f = workbook_format::xlsx;
        }
        if (o.password) {
            // a password refused before the file is made
            if (auto pw = detail::checked_password(o.password->as_span(), true); !pw) {
                return unexpected<error>(pw.error());
            }
            if (o.spin_count < 1 || o.spin_count > 10'000'000) {
                return unexpected<error>(detail::make_error(error::reason::invalid_argument, {}, {}, "a spin_count outside 1 to 10 000 000"));
            }
        }
        auto file = io::create(path);
        if (!file) {
            return unexpected<error>(detail::make_error(error::reason::io, {}, {}, file.error().message().as_string_view()));
        }
        tracked_ptr<State> s = make_tracked<State>();
        s->format = f;
        s->file = *file;
        s->out = io::writer(*s->file);
        if (auto a = arm(*s, o); !a) {
            (void)s->file->close();
            return unexpected<error>(a.error());
        }
        return made(static_pointer_cast<detail::WriterData>(s));
    }

    expected<workbook_writer, error> workbook_writer::create(const io::writer& out, const workbook_write_options& o) {
        (void)io::detail::kept(out, "office::workbook_writer", "writer");   // an empty writer refused at the call, before anything is made (DESIGN 782)
        tracked_ptr<State> s = make_tracked<State>();
        s->format = o.format;
        s->out = out;
        if (auto a = arm(*s, o); !a) {
            return unexpected<error>(a.error());
        }
        return made(static_pointer_cast<detail::WriterData>(s));
    }

    expected<void, error> workbook_writer::add_sheet(const string& name, const sheet_options& o) {
        auto& w = *io::detail::held(_s, WriterName);
        if (auto k = kept(w); !k) {
            return k;
        }
        if (w.closed) {
            return keep(w, unexpected<error>(detail::make_error(error::reason::invalid_argument, {}, {}, "add_sheet after close")));
        }
        if (const char* why = name_problem(name.as_string_view())) {
            return keep(w, unexpected<error>(detail::make_error(error::reason::invalid_argument, {}, {}, std::string(why) + ": \"" + std::string(name.as_string_view().substr(0, 64)) + "\"")));
        }
        std::string f = folded(name.as_string_view());
        for (const auto& s : w.sheets) {
            if (folded(s.name.as_string_view()) == f) {
                return keep(w, unexpected<error>(detail::make_error(error::reason::invalid_argument, {}, {}, "a sheet name given twice: \"" + std::string(name.as_string_view()) + "\"")));
            }
        }
        if (w.sheets.size() >= 65535) {
            return keep(w, unexpected<error>(detail::make_error(error::reason::invalid_argument, {}, {}, "more than 65 535 sheets")));
        }
        if (w.sheet_open) {
            auto e = w.format == workbook_format::xlsx ? detail::xlsx_end_sheet(w) : detail::ods_end_sheet(w);
            if (!e) {
                return keep(w, e);
            }
        }
        detail::WriterData::Sheet s;
        s.name = name;
        s.options = o;
        w.sheets.push_back(std::move(s));
        w.sheet_open = true;
        if (w.format == workbook_format::xlsx) {
            return keep(w, detail::xlsx_add_sheet(w, w.sheets.size() - 1));
        }
        return {};
    }

    expected<void, error> workbook_writer::write_row(const vector<cell_value>& values) {
        auto& w = *io::detail::held(_s, WriterName);
        if (auto k = kept(w); !k) {
            return k;
        }
        if (w.closed) {
            return keep(w, unexpected<error>(detail::make_error(error::reason::invalid_argument, {}, {}, "write_row after close")));
        }
        if (!w.sheet_open) {
            return keep(w, unexpected<error>(detail::make_error(error::reason::invalid_argument, {}, {}, "write_row before add_sheet")));
        }
        if (values.size() > detail::MaxColumns) {
            return keep(w, unexpected<error>(detail::make_error(error::reason::invalid_argument, {}, {}, "a row past column XFD (16 384 cells)")));
        }
        if (w.sheets.back().rows >= detail::MaxRows) {
            return keep(w, unexpected<error>(detail::make_error(error::reason::invalid_argument, {}, {}, "a row past row 1 048 576")));
        }
        return keep(w, w.format == workbook_format::xlsx ? detail::xlsx_row(w, values) : detail::ods_row(w, values));
    }

    expected<void, error> workbook_writer::merge(const cell_range& r) {
        auto& w = *io::detail::held(_s, WriterName);
        if (auto k = kept(w); !k) {
            return k;
        }
        if (w.closed || !w.sheet_open) {
            return keep(w, unexpected<error>(detail::make_error(error::reason::invalid_argument, {}, {}, w.closed ? "merge after close" : "merge before add_sheet")));
        }
        if (r.first_row > r.last_row || r.first_column > r.last_column || r.last_row >= detail::MaxRows || r.last_column >= detail::MaxColumns) {
            return keep(w, unexpected<error>(detail::make_error(error::reason::invalid_argument, {}, {}, "a merged range outside the grid or turned around")));
        }
        if (r.first_row == r.last_row && r.first_column == r.last_column) {
            return keep(w, unexpected<error>(detail::make_error(error::reason::invalid_argument, {}, r.to_string().as_string_view(), "a merged range of one cell")));
        }
        auto& merges = w.sheets.back().merges;
        for (const auto& m : merges) {
            bool apart = r.last_row < m.first_row || m.last_row < r.first_row || r.last_column < m.first_column || m.last_column < r.first_column;
            if (!apart) {
                return keep(w, unexpected<error>(detail::make_error(error::reason::invalid_argument, {}, r.to_string().as_string_view(), "a merged range over one merged before: " + std::string(m.to_string().as_string_view()))));
            }
        }
        if (merges.size() >= 1u << 20) {
            return keep(w, unexpected<error>(detail::make_error(error::reason::invalid_argument, {}, {}, "more than 1 048 576 merged ranges in a sheet")));
        }
        merges.push_back(r);
        return {};
    }

    expected<void, error> workbook_writer::close() {
        auto& w = *io::detail::held(_s, WriterName);
        if (w.closed) {
            return w.failed ? expected<void, error>(unexpected<error>(*w.failed)) : expected<void, error>();
        }
        w.closed = true;
        if (w.failed) {
            w.agile.reset();
            w.odf_keys.reset();
            if (w.file) {
                (void)w.file->close();
            }
            return unexpected<error>(*w.failed);
        }
        expected<void, error> r;
        if (w.sheets.empty()) {
            // a workbook has a sheet at least: an empty one
            w.closed = false;
            r = add_sheet(string("Sheet1"));
            w.closed = true;
        }
        if (r) {
            bool visible = false;
            for (const auto& s : w.sheets) {
                visible = visible || !s.options.hidden;
            }
            if (!visible) {
                r = unexpected<error>(detail::make_error(error::reason::invalid_argument, {}, {}, "every sheet hidden: a workbook shows one at least"));
            }
        }
        if (r && w.sheet_open) {
            r = w.format == workbook_format::xlsx ? detail::xlsx_end_sheet(w) : detail::ods_end_sheet(w);
            w.sheet_open = false;
        }
        if (r) {
            r = w.format == workbook_format::xlsx ? detail::xlsx_close(w) : detail::ods_close(w);
        }
        if (r && w.sink) {
            // the plain package encrypted with the keys made at create
            vector<byte> plain = std::move(w.sink->data);
            w.sink->data = vector<byte>();
            if (w.agile) {
                uint64_t size = plain.size() - 8;
                r = detail::agile_write(*w.agile, std::move(plain), size, w.final_out);
            } else {
                r = detail::odf_encrypt(*w.odf_keys, plain.as_slice(), w.final_out);
            }
        }
        w.agile.reset();
        w.odf_keys.reset();
        w.sink = tracked_ptr<detail::VectorSink>();
        if (w.file) {
            auto c = w.file->close();
            if (r && !c) {
                r = unexpected<error>(detail::make_error(error::reason::io, {}, {}, c.error().message().as_string_view()));
            }
        }
        if (!r && !w.failed) {
            w.failed = r.error();
        }
        // what was kept for writing is let go: the strings, the styles, the log
        w.strings = map<string, uint32_t>();
        w.string_list = vector<string>();
        w.style_index = map<string, uint32_t>();
        w.log.reset();
        w.log_buffer = io::buffer();
        w.zip.reset();
        w.entry.reset();
        sgcl::detail::CountedString().swap(w.pending);
        return r;
    }
}
