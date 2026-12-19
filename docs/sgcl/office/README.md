[sgcl](../README.md) › office

# sgcl::office

```cpp
#include <sgcl/office.h>   // namespace sgcl::office
```

The files offices and data pipelines exchange: spreadsheets, [XLSX](workbook/README.md) (Excel's, ECMA-376
SpreadsheetML, XLSM read the same) and ODS (LibreOffice's, OpenDocument 1.3), read a row at a time and written a row
at a time, with a password too ([MS-OFFCRYPTO]'s and OpenDocument's encryption,
[decrypt_package](decrypt_package.md) and [encrypt_package](encrypt_package.md) for any Office or OpenDocument
package); [Avro](avro_file_reader/README.md) object container files (Apache Avro 1.12), blocks of records under a
schema and a codec; and [Apache Arrow](arrow_reader/README.md)'s IPC, the file format (Feather v2) and the stream
format, record batches of columns viewed where their buffers lie. Python's openpyxl, pandas, fastavro and pyarrow
read and write the same files; Go's standard library has none of them.

The module stands directly above [compress](../compress/README.md), the lowest place its dependencies allow: a
workbook is a zip of XML parts ([compress::zip](../compress/zip.md) and [encoding::xml](../encoding/xml/README.md)'s
reader), an Avro container compresses its blocks (deflate, snappy, zstandard, bzip2, xz), an Arrow body its buffers
(LZ4 frames, Zstandard). Avro's data format alone — the schema, a datum in the binary and the JSON encodings, schema
resolution — needs no compression and is [encoding::avro](../encoding/avro/README.md). The module depends on
[core](../core/README.md), [io](../io/README.md), [time](../time/README.md) (dates of cells, timestamps),
[encoding](../encoding/README.md), [crypto](../crypto/README.md) (the encryption of a workbook with a password) and
[compress](../compress/README.md); the index of the whole interface is
[the modules](../README.md).

A program's own types go both ways in every format: a type with `describe(field_list&)`, or a
[mapper](../core/mapper/README.md) and [mapper_view](../core/mapper_view/README.md) given beside it, is read from a
sheet's rows ([rows_as](sheet/rows_as.md), [read_sheet](read_sheet.md)), from a container's records
([read](avro_file_reader/read.md), [read_avro](read_avro.md)) and from a batch's rows
([record_batch::rows_as](record_batch/rows_as.md)), and written as rows ([write_rows](workbook_writer/write_rows.md),
[write_sheet](write_sheet.md)), as records ([write](avro_file_writer/write.md), [write_avro](write_avro.md)) and as
columns ([record_batch::of](record_batch/of.md)).

## The rules

1. **One error.** Every function that reads or writes returns an
   [expected](../core/expected/README.md)`<T, office::error>`, and a reading that goes on (rows, records, batches)
   gives the [error](error/README.md) as its last element: why ([error::reason](error-reason.md)), the part, block
   or message where, the cell when it is a cell's; the error declares [family::error](../core/family/error.md), the family of the
   library's errors. Nothing the module reads throws; a mistake of the caller's own (a
   row past the end, an accessor of another type, an operation on an empty handle, the program's own code changing
   the values a walk writes or fills while it is inside them: [of](record_batch/of.md#how-it-works),
   [write_rows](workbook_writer/write_rows.md#how-it-works), [rows_as](record_batch/rows_as.md#how-it-works)) does.
2. **Streams, not trees.** A sheet is read a row at a time from its part as it inflates, through the XML reader;
   a container a block at a time; an Arrow file mapped and its batches viewed in place. Memory is a row, a block, a
   batch's decompressed buffers — never the whole file but where asked ([read_all](sheet/read_all.md)) — and the
   parts a workbook needs whole (XLSX's shared strings, the styles).
3. **Bounds on what comes from outside.** [sheet_read_options](sheet_read_options.md),
   [avro_options](../encoding/avro_options.md) and [arrow_read_options](arrow_read_options.md) hold what a file can
   make the reader allocate and do: a part's or a block's decompressed bytes against a ratio of its compressed ones
   (1000 for a zip entry and an Avro block, 1 KiB at least for an entry, 64 KiB at least for a block; 2^15 for an
   Arrow message, which Zstandard reaches, under `max_body`), the cells of a sheet, the items of an array. A size the
   file declares is believed only as far as the bytes that arrived can hold it, and what a call builds of few bytes
   only as far as those bytes can hold it: [read_all](sheet/read_all.md) holds at most 16 cells a byte of the sheet's
   part, [to_json](arrow_column/to_json.md) makes at most 64 parts and 64 bytes of text a byte its batch holds.
4. **Nothing is run or fetched.** A formula is not calculated (its saved value is the cell's), macros never run,
   external links are not followed. A legacy `.xls` is refused with `unsupported`.
5. **Passwords.** A workbook saved with a password opens with it
   ([sheet_read_options](sheet_read_options.md)`::password`) and is written with one
   ([workbook_write_options](workbook_write_options.md)`::password`): XLSX in [MS-OFFCRYPTO]'s agile encryption
   (standard encryption read too), ODS in OpenDocument's per-entry form or LibreOffice's whole package form
   ([odf_encryption](odf_encryption.md)). Without a password an encrypted workbook is `password_required`, a wrong
   one `wrong_password`, an encryption the module does not read `unsupported_encryption`. Where nothing
   authenticates the decrypted bytes (an ODF entry under AES-CBC, OOXML's standard encryption, agile encryption
   without `dataIntegrity`), every failure of them is `wrong_password` with one message, so a damaged file of that
   kind reads as a wrong password ([workbook::open](workbook/open.md#how-it-works)); on request,
   [password_limits](password_limits.md)`::refuse_unauthenticated` refuses those kinds (`unsupported_encryption`)
   before any key work, for [decrypt_package](decrypt_package.md) and an open. The work a file's key asks for is
   checked against [password_limits](password_limits.md) before any of it is done. A password is copied into memory
   zeroed after use; a reader keeps no key, a writer its file's keys until it is closed.
6. **Writers keep their first error.** A writer refuses every call after a failed one with the same error, and its
   `close` gives it; a writer not closed leaves no valid file.
7. **Handles of one word.** Every class with a state — [workbook](workbook/README.md), [sheet](sheet/README.md),
   the writers and readers, [record_batch](record_batch/README.md), [arrow_column](arrow_column/README.md) — is one
   tracked word: a copy shares it, and what it views (a mapped file, the bytes given) lives as long as it does; a
   moved-from handle is the same handle. Every operation of an empty one (default-constructed) throws
   `std::logic_error` at the call. The readers' and batches' data never changes and is read from any number of
   threads at once.
8. **The specifications and the oracles.** Written from ECMA-376 (Parts 1 and 2), OpenDocument 1.3 (Parts 2 and 3),
   the Avro 1.12 specification and the Arrow columnar format with its FlatBuffers schema, and the encryption from
   [MS-OFFCRYPTO], [MS-CFB] and OpenDocument 1.4 (Part 2); openpyxl, LibreOffice, msoffcrypto-tool, fastavro and
   pyarrow are the oracles of the tests (`tests/office/`), run, never read.

## Functions

| Function | Header | Description |
|---|---|---|
| [decrypt_package](decrypt_package.md) | `sheets.h` | an encrypted Office or OpenDocument package's plain bytes |
| [encrypt_package](encrypt_package.md) | `sheets.h` | a plain Office or OpenDocument package encrypted with a password |
| [read_avro](read_avro.md) | `avro_file.h` | the records of a container file as values of a type |
| [read_sheet](read_sheet.md) | `sheets.h` | the first sheet of a workbook file as values of a type |
| [write_avro](write_avro.md) | `avro_file.h` | values of a type as a container file |
| [write_sheet](write_sheet.md) | `sheets.h` | values of a type as a workbook file of one sheet |

## Classes

| Class | Header | Description |
|---|---|---|
| [arrow_column](arrow_column/README.md) | `arrow.h` | a column of a batch, viewed in place: typed spans, texts, children, json |
| [arrow_field](arrow_field.md) | `arrow.h` | a column of a schema: its name, type and parameters, its children |
| [arrow_read_options](arrow_read_options.md) | `arrow.h` | the bounds of an Arrow reading: a message, its decompression, the depth, the offsets' check |
| [arrow_reader](arrow_reader/README.md) | `arrow.h` | Arrow IPC read: a file (mapped, its batches by index) or a stream |
| [arrow_texts, arrow_binaries](arrow_texts/README.md) | `arrow.h` | every string or binary value of a column, read in place by an inline `[i]` |
| [arrow_write_options](arrow_write_options.md) | `arrow.h` | the file or the stream format, the compression, the metadata |
| [arrow_writer](arrow_writer/README.md) | `arrow.h` | Arrow IPC written batch by batch |
| [avro_file_reader](avro_file_reader/README.md) | `avro_file.h` | an Avro container file read a block at a time, as values of a type or as json |
| [avro_file_writer](avro_file_writer/README.md) | `avro_file.h` | an Avro container file written record by record |
| [avro_write_options](avro_write_options.md) | `avro_file.h` | the codec and its level, the block's bytes, the metadata |
| [cell](cell/README.md) | `sheets.h` | a cell read: its kind, value, formula, format and place |
| [cell_range](cell_range/README.md) | `sheets.h` | a rectangle of cells, in A1 notation both ways |
| [cell_value](cell_value/README.md) | `sheets.h` | a value of a row written, with a style |
| [error](error/README.md) | `error.h` | the error of every format of the module: why, where, the cell |
| [formula](formula.md) | `sheets.h` | a formula written, with its cached value |
| [password_limits](password_limits.md) | `sheets.h` | the most work a password may cost a call: the rounds of a hash, of PBKDF2, Argon2id's memory; on request, the kinds nothing authenticates refused |
| [record_batch](record_batch/README.md) | `arrow.h` | rows of columns of one schema; made of a program's values, read as them |
| [sheet](sheet/README.md) | `sheets.h` | a sheet of an open workbook, read a row at a time |
| [sheet_options](sheet_options.md) | `sheets.h` | how a sheet is written: widths, frozen panes, a filter, hidden |
| [sheet_read_options](sheet_read_options.md) | `sheets.h` | the bounds of a workbook's reading, the formulas kept or not, the password |
| [style](style.md) | `sheets.h` | how a written cell looks: format, bold, colors, alignment |
| [workbook](workbook/README.md) | `sheets.h` | an XLSX or ODS workbook opened for reading |
| [workbook_write_options](workbook_write_options.md) | `sheets.h` | the format a writer writes, the password that encrypts it |
| [workbook_writer](workbook_writer/README.md) | `sheets.h` | an XLSX or ODS workbook written sheet after sheet, row after row |

## Enumerations

| Enumeration | Header | Description |
|---|---|---|
| [arrow_compression](arrow_compression.md) | `arrow.h` | none, LZ4 frames, Zstandard |
| [arrow_type](arrow_type.md) | `arrow.h` | the types of the columnar format |
| [avro_codec](avro_codec.md) | `avro_file.h` | null, deflate, snappy, zstandard, bzip2, xz |
| [cell::kind](cell-kind.md) | `sheets.h` | empty, number, text, boolean, date, error |
| [cell_value::kind](cell_value-kind.md) | `sheets.h` | empty, number, integer, text, boolean, date, formula |
| [error::reason](error-reason.md) | `error.h` | why a reading or a writing failed |
| [odf_encryption](odf_encryption.md) | `sheets.h` | how an ODS is encrypted: each part, or the whole package |
| [style::align](style-align.md) | `sheets.h` | general, left, center, right |
| [workbook_format](workbook_format.md) | `sheets.h` | XLSX or ODS |

## See also

- [Benchmarks](benchmarks.md): XLSX against openpyxl, Avro against fastavro, Arrow against pyarrow
- [encoding::avro](../encoding/avro/README.md), [encoding::xml](../encoding/xml/README.md),
  [encoding::json](../encoding/json/README.md)
- [compress](../compress/README.md): the zip and the codecs underneath
- [encoding::compound_file](../encoding/compound_file/README.md): the container of an encrypted OOXML package
- [The modules](../README.md)
