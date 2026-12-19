[sgcl](../README.md) › [office](README.md)

# sgcl::office::password_limits

```cpp
#include <sgcl/office/sheets.h>   // or <sgcl/office.h>

namespace sgcl::office {
    struct password_limits {
        uint32_t max_spin_count = 10'000'000;
        uint32_t max_iterations = 0;
        uint32_t max_argon2_memory_kib = 1u << 17;
        uint32_t max_argon2_passes = 10;
        uint32_t max_argon2_lanes = 8;
        uint32_t max_argon2_runs = 4;
        bool refuse_unauthenticated = false;
    };
}
```

`sgcl::office::password_limits` is the most work a password may cost one call that decrypts — an
[open](workbook/open.md) or a [from_bytes](workbook/from_bytes.md) of an encrypted workbook (the `kdf` of
[sheet_read_options](sheet_read_options.md)), a [decrypt_package](decrypt_package.md). An encrypted file names the
work its key takes — the rounds of a hash or of PBKDF2, Argon2id's memory and passes — and a file from outside could
name a work that never ends; each is checked against these limits before any of it is done, and past one the call
is `limit_exceeded`, no key derived. On request it also refuses the kinds of encryption whose decrypted bytes
nothing authenticates. A fields struct: set the fields that differ (`{.max_iterations = 1'000'000}`).

## Rules

- **OOXML** has one hash chain a file: agile encryption's spinCount rounds of its hash, standard encryption's 50 000
  rounds of SHA-1, each held to `max_spin_count`. Its default is the format's own maximum, so every valid file opens:
  10^7 rounds of SHA-512 are about 1.5 s here.
- **ODF** derives a key for each entry it decrypts — an open: `content.xml`, `styles.xml` and `meta.xml`;
  [decrypt_package](decrypt_package.md): every encrypted entry — and the format sets no maximum. One budget holds a
  call's entries together, and entries of equal parameters and salt share one derivation, counted once. PBKDF2's
  rounds together: `max_iterations` when it is set (each entry's count at most it too), otherwise 16 a byte of the
  encrypted entries the call decrypts, at least 1 000 000. The bytes are those the file holds of these entries,
  each entry once, never a size the file declares, and at most the file's size; a manifest that names a path twice
  is refused (`corrupt`) before any work. Argon2id (the whole package form of LibreOffice) at most
  `max_argon2_runs` derivations a call, each within the memory, passes and lanes allowed.
- **What nothing authenticates.** With `refuse_unauthenticated`, a package of a kind no tag or HMAC authenticates is
  `unsupported_encryption`, no cell and no offset in it: OOXML's standard encryption
  (`"EncryptionInfo: standard encryption: nothing authenticates the decrypted bytes (refuse_unauthenticated)"`), agile
  encryption without `dataIntegrity` (`"EncryptionInfo: agile encryption without dataIntegrity: …"`, the same ending),
  and an OpenDocument package with an entry under AES-CBC of 128, 192 or 256 bits among those it is read by
  (`"<entry>: an entry under AES-CBC: …"`, the first such entry in the manifest's order). Of the per-entry form these
  are every entry its manifest encrypts, whatever its other entries are: a package mixing AES-GCM and AES-CBC entries
  is refused at its AES-CBC entry, since the manifest is not authenticated and a tag of one entry proves nothing of
  another. Of the whole package form, its `encrypted-package` held in the zip, it is that one entry. The kind is told
  from the encryption's description, before any key is derived and before a password is needed: such a file opened
  without a password is `unsupported_encryption`, not `password_required`. Read as before under it: agile encryption
  with `dataIntegrity` (which Excel and the library write), the whole package form under AES-256-GCM
  ([odf_encryption](odf_encryption.md)`::whole_package`), ODF entries under AES-GCM. An ODF entry of Blowfish or for a
  PGP key, which the module does not read, keeps its own `unsupported_encryption` where it comes before an entry under
  AES-CBC. It acts in both forms of [decrypt_package](decrypt_package.md) and, through the `kdf` of
  [sheet_read_options](sheet_read_options.md), in [open](workbook/open.md) and [from_bytes](workbook/from_bytes.md).
  It is off by default: the ODS the library writes with a password by default (`per_entry`, AES-256-CBC) is of the
  refused kind.

## How it works

The default budget makes the work linear in the input: a round of PBKDF2-HMAC-SHA-1 costs about 0.15 µs, so at 16
rounds a byte a hostile file of 10 KB costs at most about 0.15 s (the floor of 10^6 rounds) and one of 1 MB about
2.5 s (Apple M-series), beside at most four Argon2id runs of 128 MiB. Ordinary documents read under it: LibreOffice
writes 100 000 rounds an entry, which a document needs on average 6 250 encrypted bytes an entry to fit; a document
of 50 images measured 8.2 rounds a byte. A server that decrypts packages from others lowers `max_iterations` —
1 000 000 holds a call to about 0.15 s — and `max_spin_count`, at the price of refusing files written with more
rounds.

A file `refuse_unauthenticated` refuses costs the container's parse alone: the compound file and `EncryptionInfo`'s
XML, or the zip's central directory and the manifest; no key is derived, so an agile file of 10^7 rounds without
`dataIntegrity` is refused at once rather than after its 1.5 s. A file that passes pays one test of the flag, and an
OpenDocument package one test of each encrypted entry's cipher, which the manifest's reading already holds.

## Member objects

| Object | Description |
|---|---|
| `max_spin_count` | OOXML: the hash's rounds of agile encryption ([MS-OFFCRYPTO] 2.3.4.10's maximum), standard encryption's 50 000 held to it too; 10 000 000 |
| `max_iterations` | ODF: PBKDF2's rounds of a call, its entries together, and of each entry; 0, the default, is 16 a byte of the encrypted entries the call decrypts, at least 1 000 000 |
| `max_argon2_memory_kib` | ODF: Argon2id's memory of one derivation, in KiB; 131 072 (128 MiB) |
| `max_argon2_passes` | ODF: Argon2id's passes of one derivation; 10 |
| `max_argon2_lanes` | ODF: Argon2id's lanes of one derivation; 8 |
| `max_argon2_runs` | ODF: Argon2id's derivations of a call; 4 |
| `refuse_unauthenticated` | refuse the kinds no tag or HMAC authenticates — OOXML's standard encryption, agile encryption without `dataIntegrity`, an OpenDocument package with any entry under AES-CBC — as `unsupported_encryption`, told from the description before any key is derived, in [decrypt_package](decrypt_package.md), [open](workbook/open.md) and [from_bytes](workbook/from_bytes.md); `false` |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>

using namespace sgcl;

int main() {
    io::buffer book;
    office::workbook_write_options o{.format = office::workbook_format::ods, .password = "Tajne1!"};
    auto w = office::workbook_writer::create(book, o).value();
    w.add_sheet("Pay");
    w.write_row({"salary", 5400});
    if (auto done = w.close(); !done) println("{}", done.error().message());

    office::sheet_read_options tight{.password = "Tajne1!", .kdf = {.max_iterations = 200'000}};
    println(office::workbook::from_bytes(book.data(), tight).error().message());
    office::sheet_read_options read{.password = "Tajne1!"};
    println(office::workbook::from_bytes(book.data(), read)->sheet_names().front());
    office::sheet_read_options strict{.password = "Tajne1!", .kdf = {.refuse_unauthenticated = true}};
    println(office::workbook::from_bytes(book.data(), strict).error().message());
}
```

Output:

```text
META-INF/manifest.xml: PBKDF2 rounds of the package together past the call's budget (password_limits::max_iterations, else 16 a byte of the encrypted entries, at least 1 000 000)
Pay
content.xml: an entry under AES-CBC: nothing authenticates the decrypted bytes (refuse_unauthenticated)
```

## See also

- [sheet_read_options](sheet_read_options.md), [decrypt_package](decrypt_package.md)
- [workbook_write_options](workbook_write_options.md): the rounds a writer uses
- [sgcl::office](README.md)
