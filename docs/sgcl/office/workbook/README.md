[sgcl](../../README.md) › [office](../README.md)

# sgcl::office::workbook

```cpp
#include <sgcl/office/sheets.h>   // or <sgcl/office.h>

namespace sgcl::office {
    class workbook;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::office::workbook` is a workbook opened for reading: XLSX (and XLSM, read the same, its macros never run) or
ODS, told by its content, not its name. It lists its [sheets](sheet_names.md), gives each as a
[sheet](../sheet/README.md) to read, and answers the workbook's own: its [date system](date1904.md), its
[properties](properties.md) and its [defined names](defined_names.md). Python's openpyxl and pandas' `read_excel`
read the same files; Go's standard library has no reader.

XLSX is ECMA-376's SpreadsheetML, transitional and strict alike; ODS is OpenDocument 1.3's spreadsheet. A workbook
saved with a password opens with it ([sheet_read_options](../sheet_read_options.md)`::password`): XLSX in
[MS-OFFCRYPTO]'s agile or standard encryption, as Excel and LibreOffice write it, ODS in either form of
[odf_encryption](../odf_encryption.md). A legacy `.xls` is refused with `unsupported`, an encryption the module does
not read with `unsupported_encryption`.

## Rules

- A handle of one word: a copy shares the workbook. The sheets taken from it hold it.
- **The empty handle.** A default-constructed workbook holds none. On it only [open](open.md) and
  [from_bytes](from_bytes.md) work, static as they are; every other operation throws `std::logic_error`
  ("sgcl::office::workbook: an operation on an empty handle (default-constructed)") at the call. A moved-from workbook
  is the same workbook, a move of the word being a copy; a workbook is given to an empty one by an assignment.
- Opening reads only what the whole workbook needs; the sheets are read when asked.
- A workbook never changes: its sheets may be read from any number of threads at once.
- Nothing in a file is run or fetched: formulas are not calculated (their saved values are read), macros never
  run, external links are not followed.

## How it works

[open](open.md) reads the zip's central directory and, of XLSX, the content types, the relationships, the workbook
part (the sheets, the defined names, the date system), the shared strings (all of them, held while the workbook lives;
at most `max_shared_strings_bytes`) and the styles; of ODS, `mimetype`, the manifest (for its encryption), the styles
read as a stream (the data styles' codes, nothing else of them kept), and `content.xml` once through, keeping of it
only the tables' names, extents, column styles and merged ranges and the named ranges. Every part is inflated as it is
read, at most `min(max_part_bytes, max(max_ratio × its compressed bytes, 1 KiB))` of it (a part stored without
compression, its own size), and read by the XML reader a token at a time, never as a tree. A path is opened as a file
and read through it; [from_bytes](from_bytes.md) reads the bytes where they lie.

An encrypted XLSX is a [compound file](../../encoding/compound_file/README.md), not a zip: its `EncryptionInfo` (at
most 1 MiB) is read and the work its key takes checked against `kdf` ([password_limits](../password_limits.md)) before
any key work (and its kind, refused under `kdf.refuse_unauthenticated` when nothing authenticates it), without a
password the open is `password_required`, and then the key is derived once (about 15 ms for Excel's 100 000 rounds of
SHA-512), its verifier compared in constant time, and `EncryptedPackage` decrypted in one
pass while its HMAC is checked (agile encryption with `dataIntegrity`; standard encryption has none). The plain
package is one buffer of its size, held while the workbook lives, and read as a plain workbook's bytes are. An
encrypted ODS of the per-entry form has `content.xml`, `styles.xml` and `meta.xml` decrypted at open (one PBKDF2 or
Argon2id a set of parameters and salt, the call's work held to one budget) and kept deflated, inflated when they are
read; those under AES-CBC, which no tag authenticates, are inflated once more at open, counted and not kept, so that
their bytes are checked exactly (the whole DEFLATE stream, no byte after it, `manifest:size`). One of the whole
package form has its one entry decrypted and inflated into a buffer, then opened as the package it holds. The workbook
keeps no password and no key; its decrypted parts are data, not wiped.

Where nothing authenticates the decrypted bytes — an ODF entry under AES-CBC, OOXML's standard encryption, agile
encryption without `dataIntegrity` — every failure those bytes cause, at the open and at every later read (a sheet,
the properties, the merged ranges, the rows), is `wrong_password` with one message, the part named, no place in it:
what a read answers says nothing of the plaintext, and a damaged workbook of that kind, or one past a bound, reads as
a wrong password ([open](open.md#notes) says when that holds and which forms answer apart).

## Member functions

| Function | Description |
|---|---|
| [open](open.md) | a workbook of a file, of a file tree (static) |
| [from_bytes](from_bytes.md) | a workbook in memory (static) |

#### Sheets

| Function | Description |
|---|---|
| [sheet_count](sheet_count.md) | how many sheets |
| [sheet_at](sheet_at.md) | the sheet of an index |
| [sheet_named](sheet_named.md) | the sheet of a name |
| [sheet_names](sheet_names.md) | the sheets' names, in order |

#### Observers

| Function | Description |
|---|---|
| [date1904](date1904.md) | whether its dates count from 1904 |
| [properties](properties.md) | its title, creator, dates and the others |
| [defined_names](defined_names.md) | the names that stand for a range |

## Complexity

[open](open.md) and [from_bytes](from_bytes.md): linear in the bytes of the parts they read (for ODS, `content.xml`
whole; for an encrypted XLSX, the whole package), beside the derivation of an encrypted workbook's key; the others
constant, or linear in the sheets ([sheet_named](sheet_named.md), [sheet_names](sheet_names.md)).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>

using namespace sgcl;

int main() {
    io::buffer book;
    auto w = office::workbook_writer::create(book).value();
    w.add_sheet("Prices");
    w.write_row({"item", "price"});
    w.write_row({"pen", 1.5});
    w.write_row({"cup", 4.25});
    if (auto done = w.close(); !done) println("{}", done.error().message());
    auto workbook = office::workbook::from_bytes(book.data()).value();

    println("{} sheet(s): {}", workbook.sheet_count(), workbook.sheet_names().front());
    for (auto& row : workbook.sheet_named("Prices")->rows()) {
        println("{} {}", (*row)[0].to_string(), (*row)[1].to_string());
    }
}
```

Output:

```text
1 sheet(s): Prices
item price
pen 1.5
cup 4.25
```

## See also

- [workbook_writer](../workbook_writer/README.md): a workbook written
- [read_sheet](../read_sheet.md): a file's first sheet as values of a type
- [sgcl::office](../README.md)
