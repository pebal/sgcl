//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the texts of the spreadsheet
// formats — cell references, numbers, serial dates, XML escapes, the
// formula texts of both formats — shared by their readers and writers

#include <sgcl/core/aliases.h>
#include <sgcl/time/datetime.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace sgcl::inline v1::office::detail {
    inline constexpr uint32_t MaxRows = 1048576;      // Excel's grid (ECMA-376 Part 1, 18.3.1.73: r up to 1048576)
    inline constexpr uint32_t MaxColumns = 16384;     // XFD

    // The date systems a serial counts in: Excel's 1900 (with its
    // 29 February 1900), its 1904, and ODS's days from its null date
    // (1899-12-30 unless the document says another)
    enum class DateSystem : uint8_t {
        excel1900,
        excel1904,
        ods
    };

    // "A" .. "XFD" as 0 .. 16383; false past the grid or for no letters
    bool parse_column(std::string_view s, size_t& at, uint32_t& column) noexcept;

    // "B17" (with '$' allowed before either part) as row 16, column 1;
    // false for anything else or past the grid
    bool parse_ref(std::string_view s, uint32_t& row, uint32_t& column) noexcept;

    // The writers below append to a std::string (a call's own text) or to
    // a writer's counted text (sgcl::detail::CountedString, WriterData::
    // pending): instantiated for both in sheet_text.cpp
    template<class Out>
    void put_column(Out& out, uint32_t column);

    template<class Out>
    void put_ref(Out& out, uint32_t row, uint32_t column);

    std::string ref_text(uint32_t row, uint32_t column);

    // A decimal number (XLSX's <v>, ODS's office:value); false for anything else
    bool parse_number(std::string_view s, double& v) noexcept;

    // The shortest digits that read back as v (std::to_chars), "-0" as "0"
    template<class Out>
    void put_number(Out& out, double v);

    // Days and the day's fraction as a wall clock in UTC: nullopt for
    // Excel's 29 February 1900 (serial 60 of the 1900 system), a serial
    // before the system's first day, and a day a datetime does not hold
    // (its nanoseconds from 1970 reach 1677-09-21 to 2262-04-11)
    optional<time::datetime> serial_to_date(double serial, DateSystem system, int64_t ods_null_days = 0) noexcept;

    // The days from 1970-01-01 of a serial's whole day; false for Excel's
    // 29 February 1900, a day before the system's first or past 9999-12-31
    bool serial_days(int64_t day, DateSystem system, int64_t ods_null_days, int64_t& days) noexcept;

    // A wall clock (the date's own fields, its zone ignored) as a serial
    double date_to_serial(const time::datetime& d, DateSystem system) noexcept;

    // An ISO 8601 date and time ("2024-01-15", "2024-01-15T10:30:00.5",
    // with a zone or not, read as a wall clock): days from 1970-01-01 and
    // seconds of the day; false for anything else
    bool parse_iso_datetime(std::string_view s, int64_t& days, double& seconds) noexcept;

    // An ISO 8601 duration of a time ("PT12H30M15.5S", "-PT1H"): seconds
    bool parse_iso_duration(std::string_view s, double& seconds) noexcept;

    // Text for an XML element (escapes &, <, >; with attr, " too), the
    // invalid UTF-8 replaced by U+FFFD; the characters XML 1.0 cannot hold
    // (C0 controls but tab, line feed and return) as OOXML's _xHHHH_ when
    // ooxml (a literal "_x" of that form escaped as _x005F_), dropped otherwise
    template<class Out>
    void put_xml(Out& out, std::string_view text, bool attr, bool ooxml);

    // OOXML's _xHHHH_ escapes (ECMA-376 Part 1, 22.4.2.4) read back
    std::string decode_ooxml_escapes(std::string_view s);

    // Whether the text needs xml:space="preserve" (white space at an end, a tab, a line break)
    bool needs_preserve(std::string_view s) noexcept;

    // A formula's text with its relative references moved (a shared
    // formula's follower): A1 → B2 for one row and one column down and right;
    // strings, quoted sheet names and function names left as they are
    std::string shift_formula(std::string_view f, int64_t rows, int64_t columns);

    // An OpenFormula text ("of:=SUM([.A1:.A9];2)") as the A1 text of XLSX
    // ("SUM(A1:A9,2)"), and back ("of:=..."); strings left as they are
    std::string formula_from_ods(std::string_view f);

    std::string formula_to_ods(std::string_view f);

    // The text of a sheet name for a reference: quoted when it is not a plain word
    std::string quoted_sheet(std::string_view name);
}
