//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// What the office tests share: the oracles run as programs (openpyxl,
// pyarrow, fastavro from the scratch venv ~/Programming/oracles/venv-g14,
// python3 -I; skipped without it), packages made of parts in memory, and
// the canonical dump of a workbook's cells both sides print alike.
#pragma once

#include <sgcl/compress.h>
#include <sgcl/io.h>
#include <sgcl/office.h>
#include <tests/common/capped_run.h>
#include <tests/common/temp_dir.h>
#include <tests/source_root.h>
#include <tests/types.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace office_test {
    namespace fs = std::filesystem;

    // The venv's python, or "" when it is not there
    inline std::string python() {
        const char* home = std::getenv("HOME");
        if (!home) {
            return {};
        }
        std::string p = std::string(home) + "/Programming/oracles/venv-g14/bin/python3";
        return fs::exists(p) ? p : std::string();
    }

    inline std::string oracle(const std::string& name) {
        return std::string(source_root_text()) + "/tests/office/oracle/" + name;
    }

    inline std::string q(const std::string& s) {
        std::string out = "'";
        for (char c : s) {
            if (c == '\'') {
                out += "'\\''";
            } else {
                out += c;
            }
        }
        return out + "'";
    }

    // A command's standard output and error, and its exit status (0 when
    // it succeeded)
    struct Run {
        int code = -1;
        std::string out;
    };

    // Every program an office test starts runs under the tests' time cap
    // (tests/common/capped_run.h; DESIGN 1604): an oracle script over a
    // file or LibreOffice's conversion, 300 s by default, a generous net
    // and never the assertion. A run the cap ended is a dropped query: it
    // fails the test, and its code (137) is no success
    inline Run run(const std::string& command, unsigned seconds = 300) {
        sgcl_test::capped_run c = sgcl_test::run_capped(command, seconds, {.merge_err = true});
        if (c.capped) {
            ADD_FAILURE() << "a dropped query: " << command << " past its cap of " << seconds << " s";
        }
        return Run{c.status, std::move(c.out)};
    }

    // An oracle script run by the venv's python: its output
    inline Run py(const std::string& script, const std::string& args) {
        return run(q(python()) + " -I " + q(oracle(script)) + " " + args);
    }

#define SKIP_WITHOUT_PYTHON()                                                         \
    if (office_test::python().empty())                                                \
    GTEST_SKIP() << "no ~/Programming/oracles/venv-g14 (openpyxl, pyarrow, fastavro)"

    inline std::string slurp(const fs::path& p) {
        std::ifstream in(p, std::ios::binary);
        std::ostringstream s;
        s << in.rdbuf();
        return s.str();
    }

    inline void put(const fs::path& p, const std::string& data) {
        std::ofstream out(p, std::ios::binary);
        out << data;
    }

    // A copy in a managed vector: the bytes have their owner, so a
    // function that keeps them (a parser whose result points into its
    // input) takes them as well as one that only reads them
    inline sgcl::vector<std::byte> bytes(const std::string& s) {
        return sgcl::vector<std::byte>(sgcl::from_range, sgcl::span<const std::byte>(reinterpret_cast<const std::byte*>(s.data()), s.size()));
    }

    // A zip of the parts in their order (stored when asked), its bytes
    inline std::string package(const std::vector<std::pair<std::string, std::string>>& parts, bool stored = false) {
        sgcl::io::buffer b;
        sgcl::compress::zip::options o;
        o.method = stored ? sgcl::compress::zip::method::store : sgcl::compress::zip::method::deflate;
        {
            sgcl::compress::zip::writer w(b, o);
            for (auto& [name, data] : parts) {
                w.add(sgcl::string(name), bytes(data));
            }
            (void)w.close();
        }
        auto d = b.data();
        return std::string(reinterpret_cast<const char*>(d.data()), d.size());
    }

    // A package of one workbook (ECMA-376 Part 2's parts, Part 1's
    // workbook): its sheets' XML, the shared strings and styles when given
    inline const char* Main = "http://schemas.openxmlformats.org/spreadsheetml/2006/main";
    inline const char* Rel = "http://schemas.openxmlformats.org/officeDocument/2006/relationships";

    inline std::string xlsx(const std::vector<std::pair<std::string, std::string>>& sheets, const std::string& shared = {}, const std::string& styles = {},
                            const std::string& workbook_extra = {}, const char* main = Main, const char* rel = Rel) {
        std::string pkg_rel = std::string(rel) == Rel ? "http://schemas.openxmlformats.org/officeDocument/2006/relationships" : rel;
        std::vector<std::pair<std::string, std::string>> parts;
        parts.emplace_back("[Content_Types].xml",
                           "<?xml version=\"1.0\"?><Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
                           "<Default Extension=\"xml\" ContentType=\"application/xml\"/></Types>");
        parts.emplace_back("_rels/.rels", "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
                                          "<Relationship Id=\"rId1\" Type=\"" + pkg_rel + "/officeDocument\" Target=\"xl/workbook.xml\"/></Relationships>");
        std::string wb = std::string("<workbook xmlns=\"") + main + "\" xmlns:r=\"" + rel + "\">" + workbook_extra + "<sheets>";
        std::string rels = "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">";
        for (size_t i = 0; i < sheets.size(); ++i) {
            std::string id = "rId" + std::to_string(i + 1);
            wb += "<sheet name=\"" + sheets[i].first + "\" sheetId=\"" + std::to_string(i + 1) + "\" r:id=\"" + id + "\"/>";
            rels += "<Relationship Id=\"" + id + "\" Type=\"" + std::string(rel) + "/worksheet\" Target=\"worksheets/sheet" + std::to_string(i + 1) + ".xml\"/>";
            parts.emplace_back("xl/worksheets/sheet" + std::to_string(i + 1) + ".xml",
                               std::string("<worksheet xmlns=\"") + main + "\" xmlns:r=\"" + rel + "\">" + sheets[i].second + "</worksheet>");
        }
        wb += "</sheets>";
        if (!shared.empty()) {
            rels += "<Relationship Id=\"rS\" Type=\"" + std::string(rel) + "/sharedStrings\" Target=\"sharedStrings.xml\"/>";
            parts.emplace_back("xl/sharedStrings.xml", std::string("<sst xmlns=\"") + main + "\">" + shared + "</sst>");
        }
        if (!styles.empty()) {
            rels += "<Relationship Id=\"rT\" Type=\"" + std::string(rel) + "/styles\" Target=\"styles.xml\"/>";
            parts.emplace_back("xl/styles.xml", std::string("<styleSheet xmlns=\"") + main + "\">" + styles + "</styleSheet>");
        }
        rels += "</Relationships>";
        parts.emplace_back("xl/workbook.xml", wb + "</workbook>");
        parts.emplace_back("xl/_rels/workbook.xml.rels", rels);
        return package(parts);
    }

    inline std::string esc(std::string_view s) {
        std::string out;
        for (char c : s) {
            if (c == '\\') out += "\\\\";
            else if (c == '\n') out += "\\n";
            else if (c == '\t') out += "\\t";
            else if (c == '\r') out += "\\r";
            else out += c;
        }
        return out;
    }

    // A cell as the oracle prints it (xlsx_oracle.py dump): kind and value
    inline std::string canonical(const sgcl::office::cell& c) {
        using kind = sgcl::office::cell::kind;
        char buf[64];
        if (!c.formula().empty()) {
            return "f\t" + esc(c.formula().as_string_view());
        }
        switch (c.type()) {
            case kind::number:
                std::snprintf(buf, sizeof(buf), "%.17g", c.number());
                return std::string("n\t") + buf;
            case kind::text:
                return "s\t" + esc(c.text().as_string_view());
            case kind::boolean:
                return c.boolean() ? "b\t1" : "b\t0";
            case kind::error:
                return "e\t" + esc(c.text().as_string_view());
            case kind::date: {
                auto d = c.date();
                if (!d) {
                    return "d\t?";
                }
                std::snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02d", d->year(), int(d->month()), d->day(), d->hour(), d->minute(), d->second());
                std::string s(buf);
                if (int us = d->nanosecond() / 1000) {
                    std::snprintf(buf, sizeof(buf), ".%06d", us);
                    s += buf;
                }
                return "d\t" + s;
            }
            default:
                return {};
        }
    }

    // The first line where two dumps differ, both sides; "" when they are equal
    inline std::string first_difference(const std::string& ours, const std::string& theirs) {
        std::istringstream a(ours), b(theirs);
        std::string x, y;
        for (int line = 1;; ++line) {
            bool ha = bool(std::getline(a, x)), hb = bool(std::getline(b, y));
            if (!ha && !hb) {
                return {};
            }
            if (!ha || !hb || x != y) {
                return "line " + std::to_string(line) + ": ours [" + (ha ? x : "<end>") + "] theirs [" + (hb ? y : "<end>") + "]";
            }
        }
    }

    // Every non-empty cell of every sheet as xlsx_oracle.py dump prints them
    inline std::string dump(const sgcl::office::workbook& w) {
        std::string out;
        for (size_t i = 0; i < w.sheet_count(); ++i) {
            auto s = w.sheet_at(i);
            if (!s) {
                return "error: " + std::string(s.error().message().as_string_view());
            }
            for (auto& r : s->rows()) {
                if (!r) {
                    return out + "error: " + std::string(r.error().message().as_string_view());
                }
                for (auto& c : *r) {
                    auto k = canonical(c);
                    if (k.empty()) {
                        continue;
                    }
                    out += std::string(s->name().as_string_view()) + "\t" + std::string(sgcl::office::cell_range{c.row(), c.column(), c.row(), c.column()}.to_string().as_string_view()) + "\t" + k + "\t"
                         + std::string(c.format().as_string_view()) + "\n";
                }
            }
        }
        return out;
    }

    // A sink that takes `room` bytes and then refuses every write (ENOSPC):
    // a medium full half way, for the writers' failure paths (DESIGN 1419);
    // nothing kept of what it took, only its count
    class failing_sink final : public sgcl::io::mixin::writer<failing_sink> {
    public:
        using families = sgcl::families<sgcl::io::family::closer, sgcl::io::family::writer>;

        using sgcl::io::mixin::writer<failing_sink>::write;
        using sgcl::io::mixin::writer<failing_sink>::async_write;

        explicit failing_sink(size_t room) noexcept
        : _room(room) {
        }

        sgcl::expected<size_t, sgcl::io::error> write(sgcl::span<const sgcl::byte> data) {
            if (_taken + data.size() > _room) {
                ++failures;
                return sgcl::unexpected(sgcl::io::error(sgcl::error_code(ENOSPC, std::system_category()), "write", "disk"));
            }
            _taken += data.size();
            return data.size();
        }

        sgcl::async::task<sgcl::expected<size_t, sgcl::io::error>> async_write(sgcl::slice<const sgcl::byte> data) {
            co_return write(data);
        }

        sgcl::expected<void, sgcl::io::error> close() {
            return {};
        }

        sgcl::async::task<sgcl::expected<void, sgcl::io::error>> async_close() {
            co_return close();
        }

        int failures = 0;

    private:
        size_t _room;
        size_t _taken = 0;
    };
}
