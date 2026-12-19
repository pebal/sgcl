# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#
# The XLSX oracle of tests/office (openpyxl, run as a program from the
# scratch venv ~/Programming/oracles/venv-g14, python3 -I):
#
#   xlsx_oracle.py write <path> [date1904]   a workbook of every value kind openpyxl writes
#   xlsx_oracle.py dump <path>               every cell of every sheet, one line each:
#                                            sheet \t ref \t kind \t value \t number format
#   xlsx_oracle.py info <path>               sheets (name, state), merges, freeze panes, filters,
#                                            column widths, fonts and fills of the cells
#
# kinds: n number, s text, b boolean (1/0), d date (ISO 8601), f formula
# (its text without "="), e error. Numbers as %.17g, so that both sides
# print a double the same way.
import datetime
import sys

import openpyxl


def esc(s):
    return s.replace("\\", "\\\\").replace("\n", "\\n").replace("\t", "\\t").replace("\r", "\\r")


def canonical(cell):
    v = cell.value
    if v is None:
        return None
    if cell.data_type == "f" or (isinstance(v, str) and v.startswith("=") and cell.data_type == "f"):
        return "f", esc(str(v)[1:])
    if cell.data_type == "e":
        return "e", esc(str(v))
    if isinstance(v, bool):
        return "b", "1" if v else "0"
    if isinstance(v, datetime.datetime):
        return "d", v.isoformat()
    if isinstance(v, datetime.date):
        return "d", datetime.datetime(v.year, v.month, v.day).isoformat()
    if isinstance(v, datetime.time):
        return "d", v.isoformat()
    if isinstance(v, datetime.timedelta):
        return "n", "%.17g" % (v.total_seconds() / 86400.0)
    if isinstance(v, (int, float)):
        return "n", "%.17g" % float(v)
    return "s", esc(str(v))


def dump(path):
    wb = openpyxl.load_workbook(path)
    for ws in wb.worksheets:
        for row in ws.iter_rows():
            for c in row:
                k = canonical(c)
                if k is None:
                    continue
                fmt = c.number_format if c.number_format != "General" else ""
                print("%s\t%s\t%s\t%s\t%s" % (ws.title, c.coordinate, k[0], k[1], fmt))


def info(path):
    wb = openpyxl.load_workbook(path)
    for ws in wb.worksheets:
        print("sheet\t%s\t%s" % (ws.title, ws.sheet_state))
        for r in sorted(str(m) for m in ws.merged_cells.ranges):
            print("merge\t%s\t%s" % (ws.title, r))
        print("freeze\t%s\t%s" % (ws.title, ws.freeze_panes))
        print("filter\t%s\t%s" % (ws.title, ws.auto_filter.ref))
        for letter, dim in sorted(ws.column_dimensions.items()):
            if dim.customWidth:
                print("width\t%s\t%s\t%.17g" % (ws.title, letter, dim.width))
        for row in ws.iter_rows():
            for c in row:
                if c.value is None:
                    continue
                fill = c.fill.fgColor.rgb if c.fill is not None and c.fill.fill_type == "solid" else ""
                color = c.font.color.rgb if c.font is not None and c.font.color is not None and c.font.color.type == "rgb" else ""
                print("style\t%s\t%s\t%d\t%d\t%s\t%s\t%s\t%d" % (ws.title, c.coordinate, 1 if c.font.b else 0, 1 if c.font.i else 0,
                                                                 fill, color, c.alignment.horizontal or "", 1 if c.alignment.wrap_text else 0))


def write(path, date1904):
    wb = openpyxl.Workbook()
    if date1904:
        wb.epoch = openpyxl.utils.datetime.CALENDAR_MAC_1904
    ws = wb.active
    ws.title = "Values"
    ws["A1"] = "text"
    ws["B1"] = 1.5
    ws["C1"] = 42
    ws["D1"] = True
    ws["E1"] = False
    ws["A2"] = datetime.datetime(2024, 2, 29, 13, 45, 30)
    ws["B2"] = datetime.datetime(1900, 2, 28)
    ws["C2"] = datetime.datetime(1900, 3, 1)
    ws["D2"] = datetime.date(1999, 12, 31)
    ws["E2"] = datetime.datetime(1904, 1, 2)
    ws["A3"] = "=B1*2"
    ws["B3"] = "=SUM(B1:C1)"
    ws["C3"] = "line one\nline two"
    ws["D3"] = "  padded  "
    ws["E3"] = "unicode: zażółć 漢字 😀"
    ws["A4"] = 0.125
    ws["A4"].number_format = "0.00%"
    ws["B4"] = 1234567.891
    ws["B4"].number_format = "#,##0.00"
    ws["C4"] = -0.000123
    ws["C4"].number_format = "0.00E+00"
    ws["D4"] = 1e300
    ws["E4"] = -5
    ws["A6"] = "after an empty row"
    ws["Z6"] = "far right"
    ws.merge_cells("A8:C9")
    ws["A8"] = "merged"
    hidden = wb.create_sheet("Hidden")
    hidden.sheet_state = "hidden"
    hidden["A1"] = "secret"
    third = wb.create_sheet("Third sheet")
    for r in range(1, 51):
        third.cell(row=r, column=1, value=r)
        third.cell(row=r, column=2, value="row %d" % r)
    wb.defined_names["Prices"] = openpyxl.workbook.defined_name.DefinedName("Prices", attr_text="Values!$A$1:$B$4")
    wb.properties.title = "Oracle workbook"
    wb.properties.creator = "openpyxl"
    wb.save(path)


if __name__ == "__main__":
    mode, path = sys.argv[1], sys.argv[2]
    if mode == "write":
        write(path, len(sys.argv) > 3 and sys.argv[3] == "date1904")
    elif mode == "dump":
        dump(path)
    elif mode == "info":
        info(path)
