[sgcl](../README.md) › [compress](README.md) › [zip](zip.md)

# sgcl::compress::zip::method

```cpp
#include <sgcl/compress/zip.h>   // or <sgcl/compress.h>

namespace sgcl::compress::zip {
    enum class method : uint16_t {
        store = 0,
        deflate = 8,
        deflate64 = 9,
        bzip2 = 12,
        lzma = 14,
        zstd = 93,
        xz = 95
    };
}
```

How an entry's data is kept (APPNOTE 4.4.5): the values are the format's own, every one of which the library reads
and writes but Deflate64, which it reads. An entry of another method (PPMd, 98, among them) is listed by the
[archive](zip-archive/README.md) and is `errc::unsupported` when it is read. An entry encrypted with WinZip AES has
method 99 in its records and its real method in its AES field: the [entry](zip-entry/README.md) gives the real one.

| Value | Description |
|---|---|
| `store` | the data as it is: for what does not compress (JPEG, PNG, archives) and for directories |
| `deflate` | [DEFLATE](flate/README.md), the default of the writer and of `create` |
| `deflate64` | PKWARE's "enhanced deflate", as 7-Zip and Windows write large archives: DEFLATE with a window of 64 KB, lengths up to 65 538 and two more distance codes; read as deflated entries are, the reader's window growing with what it decodes to twice 64 KB; not written (`errc::unsupported`, "deflate64 is read, not written") |
| `bzip2` | a [bzip2](bzip2/README.md) stream, as 7-Zip and Python write it |
| `lzma` | [LZMA](lzma/README.md) after zip's header of four bytes and the five of its properties; written with the end marker (general purpose bit 1), as 7-Zip and Python write it, read with or without it |
| `zstd` | a [zstd](zstd/README.md) frame (APPNOTE 6.3.8), as Python 3.14 and WinZip write it |
| `xz` | an [xz](xz/README.md) stream, as 7-Zip writes it |

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer archive;
    compress::zip::writer w(archive);
    string text = string("the same words again and again. ").repeat(100);
    for (auto m : {compress::zip::method::store, compress::zip::method::deflate, compress::zip::method::zstd}) {
        string name = m == compress::zip::method::store ? "stored.txt"
                    : m == compress::zip::method::deflate ? "deflated.txt" : "zstd.txt";
        auto entry = w.create({.name = name, .method = m});
        entry->write(text);
    }
    if (auto done = w.close(); !done) println("{}", done.error().message());

    auto a = compress::zip::archive::from(archive.data());
    for (auto& e : a->entries()) {
        println("{}: {} into {}", e.name, e.size, e.compressed_size);
    }
}
```

Output:

```text
stored.txt: 3200 into 3200
deflated.txt: 3200 into 54
zstd.txt: 3200 into 49
```

## See also

- [entry](zip-entry/README.md), [options](zip-options.md), [encryption](zip-encryption.md)
- [sgcl::compress::zip](zip.md)
