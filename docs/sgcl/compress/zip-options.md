[sgcl](../README.md) › [compress](README.md) › [zip](zip.md)

# sgcl::compress::zip::options

```cpp
#include <sgcl/compress/zip.h>   // or <sgcl/compress.h>

namespace sgcl::compress::zip {
    struct options {
        zip::method method = zip::method::deflate;
        optional<compress::level> level;
        uint64_t max_size = limits{}.max_size;
        uint64_t max_entries = limits{}.max_entries;
        optional<crypto::secret_text> password;
        zip::encryption encryption = zip::encryption::aes256;
        uint64_t max_memory = limits{}.max_memory;
    };
}
```

`sgcl::compress::zip::options` is what [extract](zip-extract.md) and [create](zip-create.md) take besides the
paths, and what an [archive](zip-archive/README.md) is opened with and a [writer](zip-writer/README.md) made with: how
the files are kept and at which level, the password of encrypted entries and how a writer encrypts them, the bound
`extract` holds the archive's files to, and the bounds of an archive's reads.

## Rules

- An aggregate: `{.method = zip::method::zstd}`, `{.password = "correct horse"}`, the other fields at their defaults.
- **The password** is a [crypto::secret_text](../crypto/secret_text/README.md) of the options' own, its bytes taken
  as they are, UTF-8 as 7-Zip and WinZip take a typed one. A literal sets it in a designated initializer, as above; a
  `string`, a `std::string` or a `string_view` is given as `crypto::secret_text(s)`, a copy; a `crypto::secret_bytes`
  the program holds as `crypto::secret_text(std::move(b))`, taken over with no copy; a `secret_text` variable as
  `s.clone()` or `std::move(s)` (`{.password = s}` does not compile). The options copy it with themselves, each copy
  in storage of its own, and zero it when they go.

## How it works

The field is a `secret_text`, 88 bytes: a password of up to 64 bytes lies in the options themselves and allocates
nothing, a longer one in a block of plain memory zeroed before it is freed. [archive::open](zip-archive/open.md) and
[from](zip-archive/from.md) copy it once, at the call, into plain memory of the archive's own, which every encrypted
entry is read with (an AES entry's key is derived from it and the entry's salt by PBKDF2); the archive's
[close](zip-archive/close.md) zeroes the copy, after which no encrypted entry is read, and an archive never closed keeps
it until the collector frees the archive's state. An encrypted entry's reader derives its keys at its first read (AES:
the key schedule and the HMAC-SHA1 state; ZipCrypto: its three keys) in plain memory of its own, and zeroes them at the
end of the entry's data once its checks pass or fail, and at its first error. The archive's close lets go at once of
the keys of every reader still alive, a reader left in the middle of its entry included (one whose read runs then lets
them go when the read ends), and each answers `io::errc::closed` at its next read: no encrypted entry is read past the
close, a reader opened before it included. [extract](zip-extract.md) lets each entry's keys go when its file is
written, however that ends. A [writer](zip-writer/README.md) copies it once when it is made, and
its [close and async_close](zip-writer/close.md) zero that copy once the central directory is written, as the first
error the writer keeps does. The `async_` forms of [extract](zip-extract.md) and [create](zip-create.md) move the
password of their own options into plain memory of the task, with no copy; the call on the blocking pool copies it back
into options on its stack, and both are zeroed when that call returns, whatever it returns. The options the program made
keep their copy until they go.

## Member objects

| Member | Description |
|---|---|
| `method` | `create` and the writer's `create(name)`, `add`, `add_file`: how the files are kept ([method](zip-method.md)), `method::deflate` by default; an empty file is stored |
| `level` | the method's level, 0 to 9 ([level](level/README.md)), as its tool takes `-N`: deflate's, LZMA's and xz's as they are, `zstd -N`, `bzip2 -N`, 0 and `huffman_only` the 1 of zstd and bzip2, `huffman_only` the 0 of LZMA and xz; none by default: each method's own default, deflate 6, bzip2 9, LZMA 6, zstd 3, xz 6 |
| `max_size` | `extract`: the files' bytes together past which nothing is written (`errc::too_large`); an archive opened with the options: the bound of each read of an entry, as [limits](limits.md)' `max_size`; 1 GiB by default, 0: no bound |
| `max_entries` | `extract`: the entries past which nothing is written (`errc::too_large`); a million by default, as [limits](limits.md) has it, 0: no bound. An archive of empty entries is small and makes a file or a directory per entry |
| `password` | a [crypto::secret_text](../crypto/secret_text/README.md); reading: the password of the encrypted entries (WinZip AES, ZipCrypto); writing: every entry but a directory encrypted with it; none by default |
| `encryption` | what a writer with a password writes: `aes128`, `aes192` or `aes256` (the default), WinZip AES as AE-2 ([encryption](zip-encryption.md)) |
| `max_memory` | an archive opened with the options and `extract`: what an entry's decoder may take, an LZMA dictionary, an xz or zstd window, refused before it is taken (`errc::too_large`), as [limits](limits.md)' `max_memory`; 1 GiB by default |

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::mkdir_all("photos");
    io::write_file("photos/beach.jpg", string("\xff\xd8 not really a JPEG").repeat(100));
    // JPEGs do not deflate: store them
    compress::zip::create("photos", "photos.zip", {.method = compress::zip::method::store});
    auto a = compress::zip::archive::open("photos.zip");
    println("{}", a->entries()[0].method == compress::zip::method::store);
    if (auto done = a->close(); !done) println("{}", done.error().message());

    auto done = compress::zip::extract("photos.zip", "restored", {.max_size = 100});
    println("{}", done.error().message());
    io::remove_all("photos");
    io::remove("photos.zip");
}
```

Output:

```text
true
zip: the files are larger than max_size
```

A password and another method:

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::mkdir_all("keys");
    io::write_file("keys/a.txt", "the key under the mat\n");
    compress::zip::options o{.method = compress::zip::method::xz, .password = "correct horse"};
    compress::zip::create("keys", "keys.zip", o);

    auto none = compress::zip::extract("keys.zip", "out");
    println("{}", none.error().message());
    auto wrong = compress::zip::extract("keys.zip", "out", {.password = "wrong horse"});
    println("{}", wrong.error().message());
    println("{}", compress::zip::extract("keys.zip", "out", {.password = "correct horse"}).has_value());
    print("{}", io::read_text("out/a.txt").value_or(string("?")));
    io::remove_all("keys");
    io::remove_all("out");
    io::remove("keys.zip");
}
```

Output:

```text
zip: entry a.txt: encrypted, no password given
offset 55: zip: entry a.txt: wrong password
true
the key under the mat
```

## See also

- [extract](zip-extract.md), [create](zip-create.md), [archive::open](zip-archive/open.md), [writer](zip-writer/zip-writer.md)
- [encryption](zip-encryption.md)
- [crypto::secret_text](../crypto/secret_text/README.md): the form of the password
- [sgcl::compress::zip](zip.md)
