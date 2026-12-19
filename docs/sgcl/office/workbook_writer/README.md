[sgcl](../../README.md) › [office](../README.md)

# sgcl::office::workbook_writer

```cpp
#include <sgcl/office/sheets.h>   // or <sgcl/office.h>

namespace sgcl::office {
    class workbook_writer;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::office::workbook_writer` writes a workbook, XLSX or ODS, sheet after sheet and row after row: a sheet is
[added](add_sheet.md), its rows [written](write_row.md) from column A, ranges of it [merged](merge.md), and
[close](close.md) writes the package's remaining parts. Rows come as [cell_value](../cell_value/README.md)s, or as
the values of a program's type ([write_rows](write_rows.md)). What it writes Excel, LibreOffice, openpyxl and this
module's [workbook](../workbook/README.md) read.

## Rules

- A handle of one word: a copy shares the writer.
- **The empty handle.** A default-constructed writer holds none: every operation throws `std::logic_error`
  ("sgcl::office::workbook_writer: an operation on an empty handle (default-constructed)") at the call,
  [write_rows](write_rows.md) too, given rows or none. A moved-from writer is the same writer, a move of the word
  being a copy; a writer is given to an empty one by an assignment.
- Every error is kept: once a call failed, the writer refuses every call after it with the same error, and
  [close](close.md) gives it too. A writer not closed leaves no valid file.
- The grid is Excel's: 1 048 576 rows, 16 384 columns; a text cell of XLSX holds 32 767 characters.
- The same workbook makes the same bytes: the package's times are fixed.

## How it works

XLSX streams each sheet's part out as its rows come: a row is put into XML, gathered in counted plain memory (the
collector's trigger counts it, so writers let go of unclosed bring the collection that takes it; [close](close.md)
and the first error give it back) and deflated into the zip entry once 64 KiB are there, keeping room for 128 KiB
between pieces, so the writer holds at most 64 KiB and a row of XML, the deflater's window,
the shared strings (each different text once, with a hash table to find it) and the styles (each different style
once); [close](close.md) writes the shared strings, the styles, the workbook part and the package's other parts. ODS
names a sheet's styles and merges before its rows in `content.xml`, which are known only when the rows are all
written, so it keeps every row deflated in memory until [close](close.md) and writes `content.xml` then; its memory
is that compressed log, about what the file will be. For a large sheet XLSX is the leaner choice.

A workbook written with a password ([workbook_write_options](../workbook_write_options.md)`::password`) has its keys
made by [create](create.md) and its whole package gathered compressed in memory, of either format, since the
encryption covers the finished package: [close](close.md) encrypts it in place — XLSX in [MS-OFFCRYPTO]'s agile
encryption (AES-256-CBC in segments of 4096 bytes, HMAC-SHA-512) inside a compound file, ODS each part again or the
whole package as one entry ([odf_encryption](../odf_encryption.md)) — and writes it, at about 0.6 GB/s for the
encryption. Its memory is the compressed workbook, plus a copy into the zip for ODS.

## Member functions

| Function | Description |
|---|---|
| [create](create.md) | a writer of a file, of a stream (static) |

#### Writing

| Function | Description |
|---|---|
| [add_sheet](add_sheet.md) | a new sheet, the current one |
| [write_row](write_row.md) | the next row of the current sheet |
| [write_rows](write_rows.md) | a header row and a row of each value of a range |
| [merge](merge.md) | cells of the current sheet merged |
| [close](close.md) | the package finished |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>
#include <sgcl/time.h>

using namespace sgcl;

int main() {
    auto w = office::workbook_writer::create("sales.xlsx").value();
    w.add_sheet("Sales", {.freeze_rows = 1});
    office::style header{.bold = true};
    w.write_row({office::cell_value("region", header), office::cell_value("amount", header)});
    w.write_row({"north", 1250.5});
    w.write_row({"south", 980});
    w.write_row({"total", office::formula{"SUM(B2:B3)", 2230.5}});
    println(w.close().has_value());
    auto rows = office::workbook::open("sales.xlsx")->sheet_at(0)->read_all().value();
    println("{} = {}", rows[3][1].formula(), rows[3][1].number());
}
```

Output:

```text
true
SUM(B2:B3) = 2230.5
```

## See also

- [write_sheet](../write_sheet.md): values of a type as a workbook, in one call
- [workbook](../workbook/README.md): a workbook read
- [sgcl::office](../README.md)
