[sgcl](../README.md) › [office](README.md)

# sgcl::office::workbook_write_options

```cpp
#include <sgcl/office/sheets.h>   // or <sgcl/office.h>

namespace sgcl::office {
    struct workbook_write_options {
        workbook_format format = workbook_format::xlsx;
        optional<crypto::secret_text> password;
        uint32_t spin_count = 100'000;
        odf_encryption odf = odf_encryption::per_entry;
    };
}
```

`sgcl::office::workbook_write_options` is how a workbook is written, given to
[workbook_writer::create](workbook_writer/create.md): its format, and the password that encrypts it, with the work
its key takes — `{.format = workbook_format::ods}`, `{.password = "Tajne1!"}`.
[encrypt_package](encrypt_package.md) reads its `spin_count` and `odf`.

## Rules

- A path that ends in `.xlsx`, `.xlsm` or `.ods` (in any case) decides the format whatever `format` says; a writer
  of a stream, and a path of another ending, take `format`.
- The password is a [crypto::secret_text](../crypto/secret_text/README.md), which zeroes its bytes when the options
  let it go; a literal makes one (`{.password = "Tajne1!"}`), any other text by name, and a copy of the options copies
  it into storage of its own. It is read and checked when the writer is made, and copied into memory zeroed after
  use: the options need not live after the call. The writer keeps the file's keys, not the password, until it is
  closed.

## Member objects

| Object | Description |
|---|---|
| `format` | the [workbook_format](workbook_format.md); `xlsx` |
| `password` | the password, UTF-8, 1 to 255 characters: the workbook is written encrypted — XLSX with [MS-OFFCRYPTO]'s agile encryption (AES-256, SHA-512), as Excel writes it; ODS as `odf` says. None by default: a plain workbook |
| `spin_count` | the rounds of the password's key: XLSX's hash chain of SHA-512, ODS's PBKDF2 for each part of the per-entry form; 1 to 10 000 000; 100 000, Excel's and LibreOffice's own. Past 333 333, the three parts of a per-entry ODS take more than 1 000 000 rounds together, and a file whose parts hold fewer bytes than a sixteenth of that is refused by the readers' default [password_limits](password_limits.md) |
| `odf` | the form of an encrypted ODS ([odf_encryption](odf_encryption.md)); `per_entry` |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>

using namespace sgcl;

int main() {
    office::workbook_write_options ods{.format = office::workbook_format::ods};
    auto w = office::workbook_writer::create("report.dat", ods).value();
    w.add_sheet("Sheet1");
    if (auto done = w.close(); !done) println("{}", done.error().message());
    auto book = office::workbook::open("report.dat");
    println("{} {}", book.has_value(), book->sheet_names().front());
}
```

Output:

```text
true Sheet1
```

A workbook written with a password:

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>

using namespace sgcl;

int main() {
    auto w = office::workbook_writer::create("pay.xlsx", {.password = "Tajne1!"}).value();
    w.add_sheet("Pay");
    w.write_row({"salary", 5400});
    if (auto done = w.close(); !done) println("{}", done.error().message());
    println(office::workbook::open("pay.xlsx").error().message());
    auto book = office::workbook::open("pay.xlsx", {.password = "Tajne1!"});
    println(book->sheet_at(0)->read_all().value()[0][1].number());
}
```

Output:

```text
EncryptionInfo: an encrypted package: a password is required
5400
```

## See also

- [workbook_writer::create](workbook_writer/create.md)
- [encrypt_package](encrypt_package.md), [odf_encryption](odf_encryption.md)
- [sgcl::office](README.md)
