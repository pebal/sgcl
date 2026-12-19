[sgcl](../README.md) › [office](README.md) › [error](error/README.md)

# sgcl::office::error::reason

```cpp
#include <sgcl/office/error.h>   // or <sgcl/office.h>

namespace sgcl::office {
    class error {
    public:
        enum class reason : uint8_t {
            io = 1,
            not_recognized,
            corrupt,
            unsupported,
            limit_exceeded,
            unsupported_encryption,
            type_mismatch,
            invalid_argument,
            password_required,
            wrong_password
        };
    };
}
```

Why a reading or a writing of the module failed, the [error](error/README.md)'s [why](error/why.md).

| Value | Description |
|---|---|
| `io` | the file or the stream failed: a file that does not open, a read or a write that fails |
| `not_recognized` | not a file of a format the module reads: not a zip, a zip with no workbook part, an OpenDocument package that is no spreadsheet, not Avro, not Arrow |
| `corrupt` | data the format does not allow: an index past a table, a reference past the grid, bad XML, an offset past a buffer, a sync marker that does not match |
| `unsupported` | valid data the module does not read: a legacy `.xls` workbook, a big-endian Arrow file, a codec it lacks |
| `limit_exceeded` | more than the options allow: a part's size, the cells of a sheet, a zip entry's ratio, a block's or a message's decompressed bytes; more than the bytes read can hold: the cells [read_all](sheet/read_all.md) holds, the parts and the text [to_json](arrow_column/to_json.md) makes |
| `unsupported_encryption` | encrypted in a way the module does not open: legacy ODF's Blowfish, ODF encrypted for a PGP key, OOXML's extensible, rights management (IRM) or certificate-only encryption, a cipher other than AES (RC4), a chaining other than CBC, a hash other than SHA-1 and SHA-2 |
| `type_mismatch` | a value that is not of the type asked for: a text where a field is a number, a json that does not match the schema |
| `invalid_argument` | what a writer cannot write, a call it cannot take: a sheet name refused or given twice, overlapping merges, a write after close; a sheet or a column that is not there; a password that is not UTF-8, holds NUL or is longer than 255 characters (empty, when writing), a `spin_count` outside 1 to 10 000 000 |
| `password_required` | an encrypted workbook or package opened without a password; refused before any key work |
| `wrong_password` | the password does not open it; where nothing authenticates the decrypted bytes (an ODF entry under AES-CBC, OOXML's standard encryption, agile encryption without `dataIntegrity`) also every failure of those bytes, a damage or a bound passed, with one message ([workbook::open](workbook/open.md#how-it-works)) |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>

using namespace sgcl;

int main() {
    io::buffer book;
    auto w = office::workbook_writer::create(book).value();
    w.add_sheet("Sheet1");
    if (auto done = w.close(); !done) println("{}", done.error().message());
    auto workbook = office::workbook::from_bytes(book.data()).value();
    auto sheet = workbook.sheet_named("Sheet2");
    println(sheet.error().why() == office::error::reason::invalid_argument);
    println(sheet.error().message());
}
```

Output:

```text
true
no sheet named "Sheet2"
```

## See also

- [why](error/why.md)
- [sgcl::office::error](error/README.md)
