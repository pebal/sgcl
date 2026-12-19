[sgcl](../../README.md) › [office](../README.md) › [workbook](README.md)

# sgcl::office::workbook::from_bytes

```cpp
static expected<workbook, error> from_bytes(const slice<const byte>& data,
                                            const sheet_read_options& o = {});
```

A workbook in memory: XLSX, XLSM or ODS, told by its content, encrypted or not (`o.password`; an encrypted XLSX is
decrypted into a buffer of its package's size, which the workbook holds). The bytes are read where they lie, never
copied: a slice of managed memory (a `vector<byte>`, an [io::buffer](../../io/buffer/README.md)'s data) is held by
the workbook; a buffer of unmanaged memory is the caller's to keep while the workbook and its sheets are used.

## How it works

As [open](open.md#how-it-works) reads a file, over the bytes given. An encrypted workbook whose decrypted bytes
nothing authenticates (an ODF entry under AES-CBC, OOXML's standard encryption, agile encryption without
`dataIntegrity`) answers every failure of those bytes, at the call and at every later read of the workbook, with
`wrong_password` and one message, the part named:
`"<entry>: the password does not open the package (or the entry is damaged)"` for ODF,
`"EncryptionInfo: the password does not open the package (or the package is damaged)"` for OOXML. Such an ODS has
`content.xml`, `styles.xml` and `meta.xml` inflated once more at the call to check them, counted, not kept.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the workbook's bytes |
| `o` | the bounds of the reading ([sheet_read_options](../sheet_read_options.md)) |

## Return value

The workbook, or the [error](../error/README.md) as of [open](open.md): `not_recognized`, `unsupported`,
`password_required`, `wrong_password`, `unsupported_encryption`, `invalid_argument`, `corrupt`, `limit_exceeded`.

## Complexity

Linear in the bytes of the parts read when it is opened (of an encrypted XLSX, the whole package), beside the
derivation of an encrypted workbook's key, bounded by `o.kdf`.

## Exceptions

None.

## Notes

A damaged workbook of the unauthenticated kind, or one past a bound of `o`, reads as a wrong password, at the call
and at every later read, and nothing tells which, as [open](open.md#notes) says: only a workbook written in an
authenticated form (an XLSX with `dataIntegrity`, an ODS of [odf_encryption](../odf_encryption.md)`::whole_package`)
has its failures told apart. The call honours `o.kdf.refuse_unauthenticated` as [open](open.md#notes) does: the
unauthenticated kinds are `unsupported_encryption`, before any key work.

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

    println(workbook.sheet_at(0)->name());
    println(office::workbook::from_bytes(vector<byte>(4)).error().message());
}
```

Output:

```text
Prices
offset 0: zip: not a zip file
```

## See also

- [open](open.md)
- [sgcl::office::workbook](README.md)
