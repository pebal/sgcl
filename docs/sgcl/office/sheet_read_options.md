[sgcl](../README.md) › [office](README.md)

# sgcl::office::sheet_read_options

```cpp
#include <sgcl/office/sheets.h>   // or <sgcl/office.h>

namespace sgcl::office {
    struct sheet_read_options {
        uint64_t max_cells = uint64_t(1) << 26;
        uint64_t max_shared_strings_bytes = uint64_t(256) << 20;
        uint64_t max_part_bytes = uint64_t(2) << 30;
        uint32_t max_ratio = 1000;
        bool formulas = true;
        optional<crypto::secret_text> password;
        password_limits kdf;
    };
}
```

`sgcl::office::sheet_read_options` is what a reading of a workbook accepts: the bounds that hold what a file from
outside can make the reader allocate and do, whether the formulas' texts are kept, and the password of an encrypted
workbook with the work it may cost. A fields struct: set the fields that differ (`{.max_cells = 1 << 20}`,
`{.password = "Tajne1!"}`) and pass it to [open](workbook/open.md) or [from_bytes](workbook/from_bytes.md).

## Rules

- A bound passed is the error `limit_exceeded` with the part where it was passed; nothing is allocated for what lies
  past it. A size the file declares is trusted only as far as the bytes that arrived can hold it.
- An encrypted workbook whose decrypted bytes nothing authenticates (an ODF entry under AES-CBC, OOXML's standard
  encryption, agile encryption without `dataIntegrity`) answers a bound passed in those bytes — `max_cells`, a
  part's bound, [read_all](sheet/read_all.md)'s — as every other failure of them: `wrong_password` with one message
  ([open](workbook/open.md#how-it-works) says which), at the open and at every later read. Such a workbook past a
  bound reads as a wrong password; one written in an authenticated form has its bounds answered as `limit_exceeded`.
- The password is a [crypto::secret_text](../crypto/secret_text/README.md), which zeroes its bytes when the options
  let it go; a literal makes one (`{.password = "Tajne1!"}`), any other text by name, and a copy of the options copies
  it into storage of its own. It is read at the call and copied into memory zeroed after use: the options need not
  live after the call, and the workbook keeps neither the password nor a key. A password given for a workbook that is
  not encrypted is not used.

## Member objects

| Object | Description |
|---|---|
| `max_cells` | the cells of a sheet that [rows](sheet/rows.md) gives and [read_all](sheet/read_all.md) holds, the empty ones before a cell and the rows and cells an ODS repeat stands for counted; 2^26 (67 108 864). [read_all](sheet/read_all.md) has a bound of its own besides, by the bytes of the sheet's part |
| `max_shared_strings_bytes` | the bytes of an XLSX workbook's shared strings, read whole when it is opened; 256 MiB |
| `max_part_bytes` | one part of the package decompressed (a sheet, the shared strings, content.xml), and an encrypted package's plain bytes; 2 GiB |
| `max_ratio` | a part's decompressed bytes over its compressed ones (a zip bomb): a part makes at most this many times its compressed bytes, 1 KiB at least, and one stored without compression its own size; 1000 |
| `formulas` | the formulas' texts kept in the cells ([cell::formula](cell/formula.md)); `true`. Their values are read either way |
| `password` | the password of an encrypted workbook, UTF-8, at most 255 characters (the empty one is tried as any other); none by default, and an encrypted workbook is then `password_required` |
| `kdf` | the most work the password may cost the open, and whether the kinds nothing authenticates are refused (`refuse_unauthenticated`) ([password_limits](password_limits.md)) |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>

using namespace sgcl;

int main() {
    io::buffer book;
    auto w = office::workbook_writer::create(book).value();
    w.add_sheet("Sheet1");
    w.write_row({"a", "b", "c"});
    w.write_row({1, 2, office::formula{"A2+B2", 3}});
    if (auto done = w.close(); !done) println("{}", done.error().message());
    office::sheet_read_options o{.max_cells = 5};
    auto sheet = office::workbook::from_bytes(book.data(), o)->sheet_at(0);
    println(sheet.error().message());
    auto plain = office::workbook::from_bytes(book.data(), {.formulas = false})->sheet_at(0);
    auto total = plain->read_all()->back()[2];
    println("[{}] {}", total.formula(), total.number());
}
```

Output:

```text
xl/worksheets/sheet1.xml: the rows' cells (with the empty ones before a cell) past sheet_read_options::max_cells
[] 3
```

An encrypted workbook needs its password:

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>

using namespace sgcl;

int main() {
    io::buffer book;
    auto w = office::workbook_writer::create(book, {.password = "Tajne1!"}).value();
    w.add_sheet("Pay");
    if (auto done = w.close(); !done) println("{}", done.error().message());
    println(office::workbook::from_bytes(book.data()).error().message());
    println(office::workbook::from_bytes(book.data(), {.password = "tajne"}).error().message());
    println(office::workbook::from_bytes(book.data(), {.password = "Tajne1!"})->sheet_names().front());
}
```

Output:

```text
EncryptionInfo: an encrypted package: a password is required
EncryptionInfo: the password does not open the package
Pay
```

## See also

- [workbook::open](workbook/open.md), [workbook::from_bytes](workbook/from_bytes.md)
- [password_limits](password_limits.md)
- [sgcl::office](README.md)
