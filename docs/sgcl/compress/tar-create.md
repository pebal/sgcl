[sgcl](../README.md) › [compress](README.md) › [tar](tar.md)

# sgcl::compress::tar::create, async_create

```cpp
#include <sgcl/compress/tar.h>   // or <sgcl/compress.h>

namespace sgcl::compress::tar {
    expected<void, error> create(string_view directory, string_view archive_path,             // (1)
                                 const options& o = {});
    async::task<expected<void, error>> async_create(string directory, string archive_path,    // (2)
                                                    options o = {}) noexcept;
}
```

Packs the directory into an archive, as `tar -c` does: `tar::create("site", "site.tar.gz")`. The name says what wraps
the archive: `.tar.gz` and `.tgz` gzip, `.tar.xz` and `.txz` xz, `.tar.bz2`, `.tbz2` and `.tbz` bzip2, `.tar.zst`
and `.tzst` zstd (with the content's XXH64), `.tar.lz4` lz4 (the frame format with the content's checksum), anything
else none; each at the options' level, or at its own tool's default when the options say none (gzip 6, xz 6, bzip2
9, zstd 3, lz4 1). The entries are named from the directory, not with it
(`index.html`, `css/`, `css/site.css`), as Go's `AddFS` names them, in lexical order, with their mode and time; a
symbolic link is archived as a link, not followed; a socket, a device or a fifo is left out. A file that changes size
while it is archived is `errc::invalid_argument`, and so is a symbolic link whose target leaves the directory (an
absolute one, or one whose `..` climb above it) or goes through another symbolic link of the directory, which
[extract](tar-extract.md) would refuse. A failure removes the
half-made archive.

1. Blocks the calling thread.
2. Returns a task that runs the work on the [blocking pool](../async/spawn_blocking.md).

## Parameters

| Parameter | Description |
|---|---|
| `directory` | the directory packed |
| `archive_path` | the archive written; its name says what wraps it |
| `o` | `level`, the level of the compressor around the archive ([options](tar-options.md)) |

## Return value

Nothing, or the [error](error/README.md): a file that changed size, a link whose target leaves the directory
(`errc::invalid_argument`), what the [writer](tar-writer/README.md) refuses, a failure of the file system (`errc::io`).

## Complexity

Linear in the size of the directory's files.

## Exceptions

- (1) What the reads and writes of the files throw; their errors are returned.
- (2) None: the task carries what it throws.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

async::task<> pack() {
    auto done = co_await compress::tar::async_create("site", "site.tgz");
    println("{}", done.has_value());
}

int main() {
    io::mkdir_all("site/css");
    io::write_file("site/index.html", "<h1>hello</h1>\n");
    io::write_file("site/css/site.css", "h1 { color: teal }\n");
    async::spawn(pack()).wait();

    io::reader file = *io::open("site.tgz");
    compress::tar::reader r{compress::gzip::reader(file)};  // a temporary, copied
    while (auto e = r.next()) {
        if (!*e) {
            break;
        }
        println("{}", (*e)->name);
    }
    if (auto done = r.close(); !done) println("{}", done.error().message());
    io::remove_all("site");
    io::remove("site.tgz");
}
```

Output:

```text
true
css/
css/site.css
index.html
```

The wrapper by the name, and the level: zstd at its own default when the options say none, bzip2 at `-1` (blocks of
100 KB, `BZh1` in its header):

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::mkdir_all("logs");
    io::write_file("logs/app.log", string("a line of the log\n").repeat(1000));
    println("{}", compress::tar::create("logs", "logs.tar.zst").has_value());
    println("{}", compress::tar::create("logs", "logs.tar.bz2", {.level = 1}).has_value());

    auto head = io::read_file("logs.tar.bz2");
    println("{}", string(reinterpret_cast<const char*>(head->data()), 4));
    println("{}", compress::tar::extract("logs.tar.zst", "copy").has_value());
    println("{}", io::read_file("copy/app.log")->size());
}
```

Output:

```text
true
true
BZh1
true
18000
```

## See also

- [extract](tar-extract.md): the other way
- [writer](tar-writer/README.md): an archive entry by entry
- [sgcl::compress::tar](tar.md)
