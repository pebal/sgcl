[sgcl](../../README.md) › [office](../README.md) › [workbook](README.md)

# sgcl::office::workbook::open

```cpp
static expected<workbook, error> open(const string& path, const sheet_read_options& o = {});    // (1)
static expected<workbook, error> open(const io::fs& tree, const string& name,                   // (2)
                                      const sheet_read_options& o = {});
```

1. The workbook of a file: XLSX, XLSM or ODS, told by its content, encrypted or not.
2. The workbook of the file of that name in a file tree ([io::fs](../../io/fs/README.md): a directory, a zip, an
   embedded tree): its bytes read whole, then as [from_bytes](from_bytes.md).

## How it works

(1) opens the file and reads its first bytes; a read of them that fails closes the file before its error returns. A zip
has its directory read from the file's end, and the parts it needs through it: the file stays open while the workbook
lives, and each sheet read reads its part from the file.
A compound file — encrypted OOXML, or a legacy `.xls`, which is refused — is opened in place
([compound_file::open](../../encoding/compound_file/open.md)): its tables read, `EncryptionInfo` checked against
`o.kdf` before any key work, then the key derived and `EncryptedPackage` read from the file and decrypted in one
pass into a buffer of the package's size, from which the workbook is read; the file is closed when the call
returns. An encrypted ODS has its encrypted parts decrypted at open, as the
[workbook](README.md#how-it-works) says. (2) reads the whole file into memory first.

Where nothing authenticates the decrypted bytes — an ODF entry under AES-CBC, OOXML's standard encryption, agile
encryption without `dataIntegrity` — every failure those bytes cause, at the open and at every later read of the
workbook ([sheet_at](sheet_at.md), [properties](properties.md), [merged](../sheet/merged.md),
[rows](../sheet/rows.md), [read_all](../sheet/read_all.md)), is `wrong_password` with one message and no place:
`"<entry>: the password does not open the package (or the entry is damaged)"` for an ODF entry (`"encrypted-package"`
for a whole package under AES-CBC),
`"EncryptionInfo: the password does not open the package (or the package is damaged)"` for OOXML — the answer of a
password the file's check refuses, so that what the call answers says nothing of the plaintext. An entry under AES-CBC
must inflate exactly (its whole DEFLATE stream, no byte after it, `manifest:size` when given), and the open inflates
`content.xml`, `styles.xml` and `meta.xml` of that kind once more to check them, as each is decrypted in the
manifest's order, counted, not kept: the open ends at the first that fails, and its work is the same whatever the
entry's padding byte ([decrypt_package](../decrypt_package.md#how-it-works) says what still differs). The failures of
the program's own calls (`invalid_argument`, a typed read's `type_mismatch`), of the container read before any
decryption, and `io` keep their own answers, as do the forms a tag or an HMAC authenticates before anything reads the
plaintext (ODF's AES-GCM entries, agile with `dataIntegrity`).

## Parameters

| Parameter | Description |
|---|---|
| `path` | the file |
| `tree` | the file tree |
| `name` | the file's name in the tree |
| `o` | the bounds of the reading ([sheet_read_options](../sheet_read_options.md)) |

## Return value

The workbook, or the [error](../error/README.md): `io` for a file that does not open or read; `not_recognized` for
one that is no zip, a zip that is no OOXML or OpenDocument package, an OpenDocument package that is no spreadsheet,
a package with no workbook part; `unsupported` for a legacy `.xls`; `password_required` for an encrypted workbook
without `o.password`, `wrong_password` when it does not open it, and for every failure of an encrypted workbook's
bytes that nothing authenticates (see How it works), `unsupported_encryption` for an encryption the module does not
read, and under `o.kdf.refuse_unauthenticated` for a kind nothing authenticates, a password given or not;
`invalid_argument` for a password that is not UTF-8, holds NUL or is longer than 255 characters; `corrupt` and
`limit_exceeded` for what the workbook's parts hold, and `limit_exceeded` for the work of a key past `o.kdf`.

## Complexity

Linear in the bytes of the parts read when it is opened (of an encrypted XLSX, the whole package), beside the
derivation of an encrypted workbook's key, bounded by `o.kdf`.

## Exceptions

- (1) None.
- (2) `std::logic_error` when `tree` is an empty fs (default-constructed), at the call.

## Notes

A damaged workbook of the unauthenticated kind, or one past a bound of `o` (`max_cells`, a part's bound,
[read_all](../sheet/read_all.md)'s), reads as a wrong password, at the open and at every later read, and nothing tells
which: the decision holds while the format has no check over the data. A workbook written in an authenticated form
(an XLSX with `dataIntegrity`, as [workbook_writer](../workbook_writer/README.md) and Excel write it; an ODS of
[odf_encryption](../odf_encryption.md)`::whole_package`) has its failures told apart; nothing short of such a form
lifts it. The ODS the library writes with a password by default (`per_entry`, AES-256-CBC) is of the unauthenticated
kind. The open honours `o.kdf.refuse_unauthenticated` ([password_limits](../password_limits.md)), which refuses the
unauthenticated kinds as `unsupported_encryption` before any key work: the one answer does not need it, but it also
removes what that answer leaves, the time of how far a changed plaintext parses.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>

using namespace sgcl;

int main() {
    auto w = office::workbook_writer::create("prices.xlsx").value();
    w.add_sheet("Prices");
    w.write_row({"pen", 1.5});
    if (auto done = w.close(); !done) println("{}", done.error().message());
    auto workbook = office::workbook::open("prices.xlsx");
    println("{} {}", workbook.has_value(), workbook->sheet_names().front());
    println(office::workbook::open("none.ods").error().message());
}
```

Output:

```text
true Prices
open none.ods: No such file or directory
```

## See also

- [from_bytes](from_bytes.md)
- [sheet_read_options](../sheet_read_options.md), [password_limits](../password_limits.md)
- [decrypt_package](../decrypt_package.md): an encrypted package's plain bytes
- [sgcl::office::workbook](README.md)
