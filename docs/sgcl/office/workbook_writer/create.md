[sgcl](../../README.md) › [office](../README.md) › [workbook_writer](README.md)

# sgcl::office::workbook_writer::create

```cpp
static expected<workbook_writer, error> create(const string& path,                       // (1)
                                               const workbook_write_options& o = {});
static expected<workbook_writer, error> create(const io::writer& out,                    // (2)
                                               const workbook_write_options& o = {});
```

1. A writer of a new file, made or emptied: of the format the path's ending names (`.xlsx`, `.xlsm`, `.ods`, in any
   case), else of `o.format`. The file is closed by [close](close.md).
2. A writer into a stream (a file, an [io::buffer](../../io/buffer/README.md), a socket) of `o.format`; the stream
   is the caller's, written to and never closed.

- (1–2) With `o.password`, the workbook is written encrypted (XLSX in agile encryption, ODS as `o.odf` says); the
  password and `o.spin_count` are checked before a file is made.

## How it works

A writer without a password writes as it goes (see [workbook_writer](README.md#how-it-works)). With a password, the
keys are made here, once: XLSX's hash chain of `o.spin_count` rounds of SHA-512 (about 15 ms at 100 000), ODS's
Argon2id of 64 MiB (the whole package form, about 25 to 40 ms) or three PBKDF2 keys of `o.spin_count` rounds, one for
each part (the per-entry form); they stay in memory, not the password, until [close](close.md). The package is then
gathered compressed in one buffer, nothing written to the file or the stream until [close](close.md) encrypts it in
place and writes it: memory about the size of the compressed workbook.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the file |
| `out` | the stream |
| `o` | the format, the password and its rounds ([workbook_write_options](../workbook_write_options.md)) |

## Return value

The writer, or the [error](../error/README.md): `io` for a file that cannot be made, or a stream whose first write
fails; `invalid_argument` for a password that is empty, not UTF-8, holds NUL or is longer than 255 characters, or a
`spin_count` outside 1 to 10 000 000.

## Complexity

Constant, beside the derivation of the keys of a password: `o.spin_count` rounds of the hash or of PBKDF2 (three
times for ODS's per-entry form), one Argon2id for its whole package form.

## Exceptions

- (1) None.
- (2) `std::invalid_argument` when `out` is an empty writer (default-constructed, or made of an empty stream or a
  null pointer), with a password or without, at the call; nothing is made.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>

using namespace sgcl;

int main() {
    auto file = office::workbook_writer::create("out.ods");
    println(file.has_value());
    if (auto done = file->close(); !done) println("{}", done.error().message());
    println(office::workbook::open("out.ods")->sheet_names().front());
    println(office::workbook_writer::create("no/such/dir/out.xlsx").error().message());
}
```

Output:

```text
true
Sheet1
open no/such/dir/out.xlsx: No such file or directory
```

## See also

- [workbook_write_options](../workbook_write_options.md), [odf_encryption](../odf_encryption.md)
- [close](close.md)
- [sgcl::office::workbook_writer](README.md)
