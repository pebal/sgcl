[sgcl](../README.md) › [compress](README.md) › [tar](tar.md)

# sgcl::compress::tar::options

```cpp
#include <sgcl/compress/tar.h>   // or <sgcl/compress.h>

namespace sgcl::compress::tar {
    struct options {
        optional<compress::level> level;
        uint64_t max_size = limits{}.max_size;
        uint64_t max_entries = limits{}.max_entries;
    };
}
```

`sgcl::compress::tar::options` is what [extract](tar-extract.md) and [create](tar-create.md) take besides the
paths: the level of the compressor `create` writes around the archive, and the bounds `extract` holds the archive's
files and entries to.

## Member objects

| Member | Description |
|---|---|
| `level` | `create`: the level of the compressor around the archive, 0 to 9 ([level](level/README.md)) as its tool takes `-N`: gzip's and xz's as they are, `zstd -N`, `lz4 -N` (2 to 9 its HC levels), `bzip2 -N` (blocks of N × 100 KB), 0 and `huffman_only` the 1 of zstd, lz4 and bzip2, `huffman_only` the 0 of xz; none by default: each tool's own default, gzip 6, xz 6, bzip2 9, zstd 3, lz4 1 |
| `max_size` | `extract`: the files' bytes together past which nothing is written (`errc::too_large`); 1 GiB by default, 0: no bound |
| `max_entries` | `extract`: the entries past which nothing is written (`errc::too_large`); a million by default, as [limits](limits.md) has it, 0: no bound. A compressed archive of empty entries is small and makes a file or a directory per 512 bytes it unpacks to |

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::mkdir_all("logs");
    io::write_file("logs/big.log", string("a line of the log\n").repeat(1000));
    compress::tar::create("logs", "logs.tar.xz", {.level = 9});

    auto done = compress::tar::extract("logs.tar.xz", "out", {.max_size = 1000});
    println("{}", done.error().message());
    println("{}", io::exists("out"));
    io::remove_all("logs");
    io::remove("logs.tar.xz");
}
```

Output:

```text
tar: the files are larger than max_size
false
```

## See also

- [extract](tar-extract.md), [create](tar-create.md)
- [sgcl::compress::tar](tar.md)
