[sgcl](../README.md) › [compress](README.md) › [sevenzip](sevenzip.md)

# sgcl::compress::sevenzip::create, async_create

```cpp
#include <sgcl/compress/sevenzip.h>   // or <sgcl/compress.h>

namespace sgcl::compress::sevenzip {
    expected<void, error> create(string_view directory, string_view archive_path,             // (1)
                                 const options& o = {});
    async::task<expected<void, error>> async_create(string directory, string archive_path,    // (2)
                                                    options o = {}) noexcept;
}
```

Packs the directory into a 7z file with the [writer](sevenzip-writer/README.md)'s options: LZMA2 at level 6, solid, the
filters chosen by what each file is, as 7-Zip writes it; a password encrypts it, the header too. The entries are
named from the directory, not with it (`index.html`, `css/`, `css/site.css`), in lexical order, with their mode and
time; a symbolic link is archived as a link; a socket, a device or a fifo is left out. A failure removes the
half-made file.

1. Blocks the calling thread.
2. Returns a task that writes on the [blocking pool](../async/spawn_blocking.md). A password's key is made at the
   call, on the caller's thread (about 12 ms), as `async_extract` makes its keys: the password never goes to the
   pool, and the task holds no copy of it.

## Parameters

| Parameter | Description |
|---|---|
| `directory` | the directory packed |
| `archive_path` | the archive written |
| `o` | how the archive is written ([options](sevenzip-options.md)) |

## Return value

Nothing, or the [error](error/README.md): what the [writer](sevenzip-writer/README.md) refuses, a failure of the file system
(`errc::io`).

## Complexity

Linear in the size of the directory's files.

## Exceptions

- (1) What the reads and writes of the files throw; their errors are returned.
- (2) None: the task carries what it throws.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::mkdir_all("photos/2026");
    io::write_file("photos/2026/list.txt", "beach.jpg\nhills.jpg\n");
    compress::sevenzip::create("photos", "photos.7z", {.level = 9, .solid = false});

    auto a = compress::sevenzip::archive::open("photos.7z");
    for (auto& e : a->entries()) {
        println("{}", e.name);
    }
    if (auto done = a->close(); !done) println("{}", done.error().message());
    io::remove_all("photos");
    io::remove("photos.7z");
}
```

Output:

```text
2026
2026/list.txt
```

## See also

- [extract](sevenzip-extract.md): the other way
- `tests/compress/files.cpp`: tested both ways against 7-Zip's `7zz`
- [sgcl::compress::sevenzip](sevenzip.md)
