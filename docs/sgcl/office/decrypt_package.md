[sgcl](../README.md) › [office](README.md)

# sgcl::office::decrypt_package

```cpp
#include <sgcl/office/sheets.h>   // or <sgcl/office.h>

namespace sgcl::office {
    expected<vector<byte>, error> decrypt_package(span<const byte> file,                            // (1)
                                                  const crypto::secret_text& password,
                                                  const password_limits& l = {});
    expected<vector<byte>, error> decrypt_package(const req::declares<family::bytes> auto& file,    // (2)
                                                  const crypto::secret_text& password,
                                                  const password_limits& l = {});
    template<class B, class E> requires req::declares<B, family::bytes>
    expected<vector<byte>, error> decrypt_package(const expected<B, E>& file,                       // (3)
                                                  const crypto::secret_text& password,
                                                  const password_limits& l = {});
}
```

The plain package of an encrypted Office or OpenDocument file, as bytes: what the file would be had it been saved
without a password. It takes any document, not only a workbook — XLSX, DOCX, PPTX in the compound file of
[MS-OFFCRYPTO]'s agile or standard encryption, ODS, ODT, ODP in either form of [odf_encryption](odf_encryption.md)
— and is how a program reads an encrypted document with a reader of plain ones, or keeps a decrypted copy. The
password is UTF-8, at most 255 characters, the empty one tried as any other, held by the caller in a
[crypto::secret_text](../crypto/secret_text/README.md), which zeroes its bytes when it lets them go; a literal makes
one at the call.

1. The file as a `span` of bytes (a `std::vector<byte>`, a `std::array`, a buffer of the program's): its bytes are
   copied once, at the call, into a managed buffer, since the readers of the compound file and of zip keep what they
   read.
2. The file as an object of the [bytes](../core/family/bytes.md) family that keeps its bytes with their owner (a
   `vector<byte>`, a `string`, a `slice<const byte>`, an [io::buffer](../io/buffer/README.md)'s data): read where it
   lies, no copy.
3. The file as an [expected](../core/expected/README.md) of such an object, passed whole
   (`decrypt_package(io::read_file(p), password)`), taken as its value: read as the object of (2) is, with no `*` at
   the call; without a value, `bad_expected_access<E>` with the error's message.

## How it works

The file is told by its first bytes. A compound file ([encoding::compound_file](../encoding/compound_file/README.md))
must hold `EncryptionInfo` (at most 1 MiB) and `EncryptedPackage`; the encryption's description is read and its rounds
checked against `l` before any key work, and under `l.refuse_unauthenticated` its kind (below). Agile encryption: the
password's hash chain of spinCount rounds, the key's verifier compared in constant time (a wrong one is
`wrong_password`), then one pass over `EncryptedPackage` — segments of 4096 bytes decrypted with AES-CBC while the HMAC
of the whole stream is computed, where the file carries it (`dataIntegrity`, which Excel and
[encrypt_package](encrypt_package.md) write); a mismatch after a right password is `corrupt` (the data was changed).
Standard encryption: 50 000 rounds of SHA-1 and AES-ECB, and the package decrypted with no check of the data, as agile
encryption without `dataIntegrity`: such a package comes back as it decrypted, nothing in it read. The plain package is
one buffer of its size, at most 2 GiB.

An OpenDocument package's manifest is read and the work of every encrypted entry planned against the call's one budget
([password_limits](password_limits.md)) before any key is derived. The per-entry form: the encrypted entries decrypted
one after another in the manifest's order (AES-CBC or AES-GCM, each key by PBKDF2 or Argon2id from a SHA-1, SHA-256 or
SHA-512 start key, derived once a set of parameters and salt, when the first entry of them comes; a checksum or a tag
that does not match is `wrong_password`), and written with the entries the package keeps plain into a new plain
package — `mimetype` and an empty entry stored, every other entry deflated again, the manifest without its encryption
data. Every entry keeps the time, mode and comment the encrypted file gives it, as
[compress::zip::entry](../compress/zip-entry/README.md) reads them, and `mimetype` and the manifest, which the call writes
anew, those of the file's own `mimetype` and `META-INF/manifest.xml` entries: the time is the extended timestamp, a
Unix or NTFS field, else the DOS fields read as UTC, written back in the DOS fields and, from 1970 to 2106, as an
extended timestamp; the mode is written as a Unix mode, 0644 where the file gives none; the directory entries are left
out. `mimetype`, where the file has one, is the first entry, stored, its CRC-32 and sizes in its local header and no
extra field there, so its name stands at offset 30 and the media type at 38 (ODF 1.3 Part 2, 3.3): its extended
timestamp is in its central directory record alone. An entry whose name or comment is not UTF-8 under its UTF-8
flag, or whose name leaves the package (it is not [local](../compress/zip-entry/is_local.md): absolute, a `..` above
its start, a `\` or a NUL), is `corrupt`, the entry named, before the new package is written. An entry whose name or
comment, as [compress::zip::entry](../compress/zip-entry/README.md) gives it, is longer than 65535 bytes, which a zip
record cannot hold, is `unsupported`, the entry named, before the new package is written: without the UTF-8 flag a
name or comment is read as code page 437 and given as UTF-8, up to three bytes a byte, so 21 845 bytes of the file are
always written back and 21 846 may not be. Such an entry is valid; it is neither cut nor left out. The new package
depends only on the file and the password, so two calls on the same bytes give the same bytes, whatever the clock. An
entry under AES-CBC is inflated as soon as it is decrypted, and those bytes are what the new package is written from;
an entry under AES-GCM is inflated when the package is written. The whole package form: its one entry decrypted
(AES-256-GCM: the tag checked before anything is inflated) and inflated, at most its `manifest:size`; that is the
plain package. Blowfish (ODF
1.1 and older) and PGP keys are `unsupported_encryption`, as is, under `l.refuse_unauthenticated`, an entry under
AES-CBC (below), all three told from the manifest before any key is derived. No key or password is kept after the call;
the plain bytes are data, not wiped.

**One answer where nothing authenticates the bytes.** An entry under AES-CBC has no tag: ODF's checksum covers at most
its first 1 KiB of plaintext, so a change past it is read as the entry's bytes. Such an entry must inflate exactly:
its whole DEFLATE stream, ending where the padding starts, the manifest's size when it gives one. Every failure of
what it decrypted to — a padding that does not read, a checksum that differs, an inflate that fails, leaves a byte
after its stream or makes another size than `manifest:size`, a bound passed — is `wrong_password` with one message and
no place, the entry named: `"<entry>: the password does not open the package (or the entry is damaged)"`
(`"encrypted-package"` naming a whole package under AES-CBC). The call ends at the first such entry that fails, before
the next entry's key is derived, so a package with several damaged entries names the first in the manifest's order,
whatever the others hold. The work does not depend on the padding byte: a padding that does not read is taken as 16
bytes, and the checksum and the inflate run over the entry as for one that does, the answer coming after them. What
still differs is the plaintext's own: how far the inflate gets before it fails, which a changed block decides, not the
padding byte; and of an entry shorter than 1040 bytes the checksum covers up to 15 bytes more or fewer as the padding
byte reads, one SHA-256 block at most, less than one round of the key's derivation. What is still told apart: the
entries an AES-GCM tag authenticates (their failures after the tag are `corrupt` and `limit_exceeded` as the data
says), the container read before any decryption (the zip, the manifest, the compound file, `EncryptionInfo`), and
`io`. OOXML without `dataIntegrity` and standard encryption have nothing to read after the verifier: the package is
decrypted whole, its length taken from the stream's own size field and checked against the stream once, and it comes
back unread; their verifier's refusal is
`"EncryptionInfo: the password does not open the package (or the package is damaged)"`, the answer
[workbook::open](workbook/open.md) gives for every failure of such a package.

The cost: a damaged entry of that kind, or one past the bound, reads as a wrong password, and the call cannot say
which. It holds as long as the format carries no check over the data; a package written in an authenticated form — an
XLSX with `dataIntegrity`, an ODS of [odf_encryption](odf_encryption.md)`::whole_package` — has its failures told
apart. The ODS [encrypt_package](encrypt_package.md) writes by default (`per_entry`, AES-256-CBC) is of the
unauthenticated kind.

**Refusing what nothing authenticates.** Under [password_limits](password_limits.md)`::refuse_unauthenticated` the kinds
no tag or HMAC authenticates are `unsupported_encryption`, no cell and no offset in the error:
`"EncryptionInfo: standard encryption: nothing authenticates the decrypted bytes (refuse_unauthenticated)"`,
`"EncryptionInfo: agile encryption without dataIntegrity: …"` with the same ending, and for an OpenDocument package with
an entry under AES-CBC among those it is read by — of the per-entry form every entry its manifest encrypts, of the whole
package form (its `encrypted-package` held in the zip) that one entry —
`"<entry>: an entry under AES-CBC: nothing authenticates the decrypted bytes (refuse_unauthenticated)"`, the first such
entry in the manifest's order, whatever the other entries are (a package mixing AES-GCM and AES-CBC entries is refused
at its AES-CBC entry). The kind is told from `EncryptionInfo` once its XML is read or from the manifest, before any key
is derived: a refused file costs the container's parse alone, the compound file and `EncryptionInfo`'s XML or the zip's
central directory and the manifest. A file that passes pays one test of the flag, and an OpenDocument package one test
of each encrypted entry's cipher.

**What it does not catch.** Without `refuse_unauthenticated`, the default, the plain package of a kind nothing
authenticates (an ODF entry under AES-CBC, OOXML's standard encryption, agile encryption without `dataIntegrity`) comes
back unread past what the call checks above. A program that reads it in a second call gets that call's answers, those of
a plain package — a zip's, an XML reader's, with their offsets — and they tell whoever submitted the file the structure
of a changed ciphertext's plaintext: the call's one answer is lost one call later. The file cannot be trusted to say its
kind: `EncryptionInfo` and the manifest are not authenticated themselves, so `dataIntegrity` can be taken out of any
agile file, which then decrypts as one written without it. With the option those kinds are refused, a stripped agile
file among them, which is its point, and every byte the call decrypted was checked by a tag or an HMAC. Under agile
encryption with `dataIntegrity` the HMAC covers the whole encrypted package. In the whole package form the tag covers
the whole package. In the per-entry form under AES-GCM each decrypted entry is checked by its own tag, while the entries
the package keeps plain, the manifest and which entries it encrypts are not authenticated. The bytes that pass are still
unread past the call's checks, and a package among them that does not read is answered by the program's second read, but
no decrypted byte of it can be changed without failing its tag or HMAC first, so the second read's answers tell nothing
of a changed ciphertext. A program reading files from others therefore passes the option; without it, it answers every
failure of its read of the plain bytes with one answer of its own, or reads a workbook through
[workbook::open](workbook/open.md) or [from_bytes](workbook/from_bytes.md) with its password, which keep the one answer
over every read (a document of another kind, DOCX, ODT or PPTX, has no reader taking a password).

**The bound of an entry.** Every entry of an OpenDocument package — encrypted, decrypted or kept plain — is read
within 1000 times its compressed bytes (an encrypted entry's as decrypted), 1 KiB at least, 2 GiB at most; an entry
stored without compression, its own size. It is the bound of a workbook's part under
[sheet_read_options](sheet_read_options.md)' defaults: DEFLATE, the method of ODF's entries, makes at most about 1032
bytes a compressed byte, so the bound refuses an entry nearly all of one repeated byte, a bomb, or an entry of a
method that compresses further (Zstandard), and the floor lets a part of a few bytes read. Past it the call is
`limit_exceeded`, the entry named — but an entry under AES-CBC, whose bound passed is the one answer above. The call
has no parameter for the bound: lifting it would take one; a spreadsheet past it opens with
[workbook::open](workbook/open.md) and larger `max_ratio` and `max_part_bytes`.

## Parameters

| Parameter | Description |
|---|---|
| `file` | the encrypted file's bytes |
| `password` | the password, UTF-8, as a secret |
| `l` | the most work the password may cost, and whether the kinds nothing authenticates are refused ([password_limits](password_limits.md)) |

## Return value

The plain package, or the [error](error/README.md): `wrong_password` for a password the file's check refuses, and for
every failure of an entry no tag authenticates, with one message naming the first such entry that fails (see How it
works); `limit_exceeded` for work past `l`, an `EncryptionInfo` past 1 MiB, a package of 2 GiB or more, or an entry
past its bound, the entry named; `unsupported_encryption` for an encryption the module does not read (OOXML's
extensible, rights management or certificate-only encryption, a cipher other than AES, legacy ODF's Blowfish, PGP),
and under `l.refuse_unauthenticated` for a kind nothing authenticates (OOXML's standard encryption, agile encryption
without `dataIntegrity`, an OpenDocument entry under AES-CBC), the kind or the entry named;
`unsupported` for a compound file without `EncryptionInfo` (a legacy `.xls`, `.doc`), and for an entry of the
per-entry form whose name or comment as read is longer than 65535 bytes, the entry named; `invalid_argument` for a
package that is not encrypted, or a password that is not UTF-8, holds NUL or is longer than 255 characters;
`not_recognized` for bytes that are neither a compound file nor a zip; `corrupt` for what the format does not allow,
among it an entry of the per-entry form whose name or comment is not UTF-8 under its UTF-8 flag or whose name leaves
the package, the entry named.

## Complexity

Linear in the file's bytes, beside the key derivations: one hash chain of OOXML; one PBKDF2 or Argon2id a set of
parameters and salt of ODF.

## Exceptions

- (1–2) None.
- (3) `bad_expected_access<E>` with the error's message when `file` holds no value.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>

using namespace sgcl;

int main() {
    io::buffer book;
    auto w = office::workbook_writer::create(book, {.password = "Tajne1!"}).value();
    w.add_sheet("Pay");
    w.write_row({"salary", 5400});
    if (auto done = w.close(); !done) println("{}", done.error().message());

    println(office::decrypt_package(book.data(), "tajne1!").error().message());
    vector<byte> plain = office::decrypt_package(book.data(), "Tajne1!").value();
    auto rows = office::workbook::from_bytes(plain)->sheet_at(0)->read_all().value();
    println("{} {}", rows[0][0].to_string(), rows[0][1].to_string());
    println(office::decrypt_package(plain, "Tajne1!").error().message());
}
```

Output:

```text
EncryptionInfo: the password does not open the package
salary 5400
a package that is not encrypted
```

## See also

- [encrypt_package](encrypt_package.md): the other way
- [workbook::open](workbook/open.md): an encrypted workbook read with its password
- [sgcl::office](README.md)
