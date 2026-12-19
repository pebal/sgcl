[sgcl](../README.md) › [office](README.md)

# sgcl::office::encrypt_package

```cpp
#include <sgcl/office/sheets.h>   // or <sgcl/office.h>

namespace sgcl::office {
    expected<vector<byte>, error> encrypt_package(span<const byte> package,                            // (1)
                                                  const crypto::secret_text& password,
                                                  const workbook_write_options& o = {});
    expected<vector<byte>, error> encrypt_package(const req::declares<family::bytes> auto& package,    // (2)
                                                  const crypto::secret_text& password,
                                                  const workbook_write_options& o = {});
    template<class B, class E> requires req::declares<B, family::bytes>
    expected<vector<byte>, error> encrypt_package(const expected<B, E>& package,                       // (3)
                                                  const crypto::secret_text& password,
                                                  const workbook_write_options& o = {});
}
```

A plain Office or OpenDocument package encrypted with a password, as bytes: what the file would be had it been
saved with one. The package is told by its content, not by `o.format`, which is not read: an OOXML package (a zip
with `[Content_Types].xml`: XLSX, DOCX, PPTX) becomes the compound file of [MS-OFFCRYPTO]'s agile encryption, as
Office writes it; an OpenDocument package (a zip with a `mimetype` entry) is encrypted in the form `o.odf` says
([odf_encryption](odf_encryption.md)). The password is UTF-8, 1 to 255 characters, held by the caller in a
[crypto::secret_text](../crypto/secret_text/README.md), which zeroes its bytes when it lets them go; a literal makes
one at the call.

1. The package as a `span` of bytes (a `std::vector<byte>`, a `std::array`, a buffer of the program's): its bytes
   are copied once, at the call, into a managed buffer, since the reader of zip keeps what it reads.
2. The package as an object of the [bytes](../core/family/bytes.md) family that keeps its bytes with their owner (a
   `vector<byte>`, a `string`, a `slice<const byte>`, an [io::buffer](../io/buffer/README.md)'s data): read where it
   lies, no copy.
3. The package as an [expected](../core/expected/README.md) of such an object, passed whole
   (`encrypt_package(io::read_file(p), password)`), taken as its value: read as the object of (2) is, with no `*` at
   the call; without a value, `bad_expected_access<E>` with the error's message.

## How it works

Agile encryption: the password's hash chain of `o.spin_count` rounds of SHA-512 (100 000 by default, about 15 ms),
random salts and keys, then the package encrypted with AES-256-CBC in segments of 4096 bytes and its HMAC-SHA-512
computed, written into a compound file with the data spaces' streams as Office writes them; one buffer of the
package's size, encrypted in place. The per-entry form of ODF: one PBKDF2 key of `o.spin_count` rounds for each
part encrypted (every entry but `mimetype`, the directories and `META-INF/`), so its cost is the parts times
`o.spin_count`; each part deflated and encrypted with AES-256-CBC and a random IV, with a SHA-256 checksum of its
first 1 KiB. The whole package form: one Argon2id of 64 MiB (about 25 to 40 ms), the package deflated (level 1) and
encrypted as one entry with AES-256-GCM, its IV before the data. Every call draws new salts and IVs, so the bytes
differ from call to call.

The entries of an OpenDocument package keep what the source gives them, as [decrypt_package](decrypt_package.md)
keeps it the other way: the time, mode and comment of the source's entry, as
[compress::zip::entry](../compress/zip-entry/README.md) reads them. The time is the extended timestamp, a Unix or NTFS
field, else the DOS fields read as UTC, written back in the DOS fields and, from 1970 to 2106, as an extended
timestamp; the mode is written as a Unix mode, 0644 where the source gives none. Per entry, every encrypted entry and
every `META-INF/` entry keeps its own, and `mimetype` and the manifest, which the call writes anew, those of the
source's `mimetype` and `META-INF/manifest.xml` entries; the directory entries are left out. The whole package form
writes its `mimetype` and its manifest so, and its `encrypted-package` entry, which the source has none of, with the
time of the source's `META-INF/manifest.xml` entry (1970-01-01 00:00 UTC where it has none), mode 0644 and no comment;
the directories stay inside the encrypted package. `mimetype` is the first entry, stored, its CRC-32 and sizes in its
local header and no extra field there, so its name stands at offset 30 and the media type at 38 (ODF 1.3 Part 2,
3.3): its extended timestamp is in its central directory record alone. Nothing reads the clock: two calls on the same
package give the same entries, their bytes differing by the salts and IVs alone, and a package encrypted and then
decrypted gives back every entry but the directories with its time, mode and comment, the whole package form the
source's bytes. Before anything is written, every entry the call writes again is checked once (per entry every entry
but the directories; in the whole package form `mimetype` and the manifest, the others staying inside as they are): a
name or comment that is not UTF-8 under its UTF-8 flag, or a name that leaves the package (it is not
[local](../compress/zip-entry/is_local.md): absolute, a `..` above its start, a `\` or a NUL), is `corrupt`, the entry
named; a name or comment longer than 65535 bytes as [compress::zip::entry](../compress/zip-entry/README.md) gives it,
which a zip record cannot hold, is `unsupported`, the entry named. Without the UTF-8 flag a name or comment is read as
code page 437 and given as UTF-8, up to three bytes a byte, so 21 845 bytes of the source are always written back and
21 846 may not be; such an entry is valid, and it is neither cut nor left out.

## Parameters

| Parameter | Description |
|---|---|
| `package` | the plain package's bytes |
| `password` | the password, UTF-8, as a secret |
| `o` | `spin_count` (the rounds of the hash or of PBKDF2) and `odf` (the form of ODF) ([workbook_write_options](workbook_write_options.md)) |

## Return value

The encrypted file, or the [error](error/README.md): `invalid_argument` for a password that is empty, not UTF-8,
holds NUL or is longer than 255 characters, a `spin_count` outside 1 to 10 000 000, bytes that are no zip, or a zip
that is neither an OOXML nor an OpenDocument package; `limit_exceeded` for an OOXML package of 2 GB or more;
`corrupt` for what the format does not allow, among it an OpenDocument entry the call writes again whose name or
comment is not UTF-8 under its UTF-8 flag or whose name leaves the package (see How it works), the entry named;
`unsupported` for an OpenDocument entry the call writes again whose name or comment as read is longer than 65535
bytes, the entry named — of the per-entry form every entry but the directories, of the whole package form `mimetype`
and the manifest only, the others staying inside the encrypted package as given.

## Complexity

Linear in the package's bytes, beside the key derivations: `o.spin_count` rounds of the hash for OOXML, the parts
times `o.spin_count` rounds of PBKDF2 for ODF's per-entry form, one Argon2id for its whole package form.

## Exceptions

- (1–2) None.
- (3) `bad_expected_access<E>` with the error's message when `package` holds no value.

## Notes

The readers' default [password_limits](password_limits.md) allow ODF's PBKDF2 rounds of a call up to 1 000 000, or
16 a byte of the encrypted entries when that is more. A package encrypted per entry with a `spin_count` whose rounds
over its entries pass both is refused by them, and opens only with `max_iterations` raised: a small workbook's
three parts past 333 333 rounds each, a small package of many entries at the default 100 000.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>

using namespace sgcl;

int main() {
    io::buffer book;
    auto w = office::workbook_writer::create(book).value();
    w.add_sheet("Pay");
    w.write_row({"salary", 5400});
    if (auto done = w.close(); !done) println("{}", done.error().message());

    vector<byte> locked = office::encrypt_package(book.data(), "Tajne1!").value();
    println(office::workbook::from_bytes(locked).error().message());
    office::sheet_read_options read{.password = "Tajne1!"};
    println(office::workbook::from_bytes(locked, read)->sheet_names().front());
    println(office::encrypt_package(book.data(), "").error().message());
}
```

Output:

```text
EncryptionInfo: an encrypted package: a password is required
Pay
an empty password
```

## See also

- [decrypt_package](decrypt_package.md): the other way
- [workbook_write_options](workbook_write_options.md): a workbook written encrypted
- [sgcl::office](README.md)
