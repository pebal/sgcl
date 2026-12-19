[sgcl](../README.md) › [compress](README.md) › [zip](zip.md)

# sgcl::compress::zip::encryption

```cpp
#include <sgcl/compress/zip.h>   // or <sgcl/compress.h>

namespace sgcl::compress::zip {
    enum class encryption : uint8_t {
        none,
        zip_crypto,
        aes128,
        aes192,
        aes256,
        other
    };
}
```

How an entry is encrypted: what the [entry](zip-entry/README.md) read from an archive says, and what a
[writer](zip-writer/README.md) with a password writes ([options](zip-options.md)). WinZip AES (AE-1 and AE-2, "AES
Encryption Information" of WinZip) is what 7-Zip, WinZip and every current tool write: PBKDF2-HMAC-SHA1 of the password
and a random salt, 1000 iterations, gives the AES key, the key of an HMAC-SHA1 over the encrypted data and two bytes
that check the password; the data is AES in counter mode, and ten bytes of the HMAC after it authenticate it. The two
check bytes find a wrong password before any data is read (`errc::wrong_password`); a byte changed is found by the
code, at the end of the entry (`errc::checksum`). PKWARE's traditional encryption, ZipCrypto, is read for old
archives and never written: a few bytes of known plaintext break it.

| Value | Description |
|---|---|
| `none` | not encrypted |
| `zip_crypto` | PKWARE's traditional encryption (APPNOTE 6.1): read; a writer asked for it is `errc::unsupported` |
| `aes128` | WinZip AES with a key of 128 bits, AE-1 or AE-2 read, written as AE-2 (no CRC-32: the code stands for it) |
| `aes192` | the same with 192 bits |
| `aes256` | the same with 256 bits, the default of a writer with a password |
| `other` | an encryption the library does not read: PKWARE's strong encryption, an AES field of a strength or version it does not know; `errc::unsupported` when the entry is read |

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer archive;
    compress::zip::writer w(archive, {.password = "pw", .encryption = compress::zip::encryption::aes128});
    w.add("a.txt", string("secret").as_span());
    if (auto done = w.close(); !done) println("{}", done.error().message());

    auto a = compress::zip::archive::from(archive.data(), {.password = "pw"});
    auto e = a->entries()[0];
    println("{}", e.encryption == compress::zip::encryption::aes128);
    println("{} bytes into {}", e.size, e.compressed_size);
    println("{}", a->read(e).has_value());
}
```

Output:

```text
true
6 bytes into 28
true
```

## See also

- [options](zip-options.md), [entry](zip-entry/README.md)
- [sevenzip](sevenzip.md): 7z's own encryption, AES-256 in CBC mode
- [sgcl::compress::zip](zip.md)
