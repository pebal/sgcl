[sgcl](../README.md) › [office](README.md)

# sgcl::office::odf_encryption

```cpp
#include <sgcl/office/sheets.h>   // or <sgcl/office.h>

namespace sgcl::office {
    enum class odf_encryption : uint8_t {
        per_entry,
        whole_package
    };
}
```

How an OpenDocument package is encrypted when it is written with a password: the `odf` of
[workbook_write_options](workbook_write_options.md), read by [workbook_writer::create](workbook_writer/create.md)
for ODS and by [encrypt_package](encrypt_package.md). A reading needs none: both forms are told apart and read.

| Value | Description |
|---|---|
| `per_entry` | the default: each part deflated and encrypted alone, as ODF 1.3 and 1.4 (Part 2, 3.4) define it — AES-256-CBC, its key by PBKDF2-HMAC-SHA-1 of `spin_count` rounds from a SHA-256 start key, a salt and an IV for each part, a SHA-256 checksum of the part's first 1 KiB. Every ODF reader since ODF 1.2 opens it. The parts' names and sizes stay visible, and nothing authenticates a part past its first 1 KiB: a changed part, like any failure of its decrypted bytes, reads as a wrong password ([workbook::open](workbook/open.md#how-it-works)), and a reading under [password_limits](password_limits.md)`::refuse_unauthenticated` refuses the form |
| `whole_package` | LibreOffice's "1.4 extended" form, read by LibreOffice 24.8 and later and not defined by the ODF 1.4 text: the whole package deflated and encrypted as one entry, AES-256-GCM (authenticated; the names and sizes hidden), its key by Argon2id (3 passes, 64 MiB, 4 lanes) under LibreOffice's own identifier, and without the `manifest:checksum` the ODF 1.4 schema requires |

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>
#include <sgcl/office.h>

using namespace sgcl;

int main() {
    for (auto form : {office::odf_encryption::per_entry, office::odf_encryption::whole_package}) {
        io::buffer book;
        office::workbook_write_options o{.format = office::workbook_format::ods, .password = "Tajne1!", .odf = form};
        auto w = office::workbook_writer::create(book, o).value();
        if (auto done = w.close(); !done) println("{}", done.error().message());
        auto zip = compress::zip::archive::from(book.data()).value();
        println("content.xml {}", zip.find("content.xml") ? "visible" : "hidden");
        office::sheet_read_options read{.password = "Tajne1!"};
        println(office::workbook::from_bytes(book.data(), read)->sheet_names().front());
    }
}
```

Output:

```text
content.xml visible
Sheet1
content.xml hidden
Sheet1
```

## See also

- [workbook_write_options](workbook_write_options.md)
- [password_limits](password_limits.md): the work a reading allows
- [sgcl::office](README.md)
