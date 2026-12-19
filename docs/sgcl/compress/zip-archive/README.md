[sgcl](../../README.md) › [compress](../README.md) › [zip](../zip.md)

# sgcl::compress::zip::archive

```cpp
#include <sgcl/compress/zip.h>   // or <sgcl/compress.h>

namespace sgcl::compress::zip {
    class archive {
    public:
        using families = sgcl::families<family::archive>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::compress::zip::archive` is a zip archive to read, Go's `zip.Reader`: its central directory read when it is
opened, the entries then open in any order and any number of times at once. [open](open.md) reads the
central directory, where the archive lists its entries, in pieces of 256 KB, and nothing else, from a path or from
any source read at positions, an [io::random_source](../../io/random_source/README.md) — a file, an SFTP file, a
source of the program's; [from](from.md) does the same for an archive in memory. An entry's data is read when it is asked for,
through [reader](reader.md) as a stream or whole with [read](read.md). Readers of any number
of entries may be open at once, from any threads (the source is read at offsets).

## Rules

- A value, copied cheaply: the entries and the source are shared by the copies. A copy shares the archive;
  `atomic<zip::archive>` and `atomic_ref<zip::archive>` are the word's atomics (the handle protocol).
- **The source is held.** The archive's state holds the source it was opened from as long as the archive lives,
  past the caller's handle too, and reads it with one call through the value per buffer; a cycle through it, a
  source that holds the archive, is collected. An exception the class of a source of the program's throws from a
  read reaches the caller of the operation that met it, and the archive goes on serving its entries.
- **Checked against the directory.** An entry's sizes and CRC-32 are the central record's (a failure read through
  the io handle names the entry as its path): its reader gives exactly `e.size` bytes, and fewer or more is
  `errc::corrupt`, a wrong CRC-32 `errc::checksum`, at the read that reaches the end. A whole
  [read](read.md) refuses an entry larger than the [limits](../limits.md) before reading a byte, so that
  neither a zip bomb nor entries overlapping the same data (the "overlap" bomb) take more than the limit.
- **The limits are kept.** The archive keeps the limits it was [opened](open.md) with (the defaults, 1 GiB, where the
  open took none), and every [reader](reader.md) and [read](read.md) given none reads with them: `max_size` bounds
  an entry's size, `max_memory` its decoders (an LZMA or xz dictionary, a zstd window), refused before they are
  taken.
- The local header says what the central record says: its name, its encryption bit and its method always, and
  when the entry has no data descriptor (bit 3 clear) its CRC-32 and both sizes, the ZIP64 ones from its own extra
  field where its 32-bit fields are all ones; anything else is `errc::corrupt` when the entry is read. The data is
  read by the central record, as in Go; an archive whose local headers say otherwise would be another archive to a
  tool that reads only those (a streaming unzip, a scanner). Its name and extra field lengths, which may differ from
  the central record's, say where the data starts.
- **Tolerated as Go tolerates it:** bytes in front of the archive (a self-extractor), a directory offset or size the
  end record gets wrong, junk after the archive, data descriptors with or without their signature.
- **Deflate64** entries are read as deflated ones are, the reader's window twice 64 KB.
- **Refused:** a comment that runs past the end of the file (a truncated archive), a count of entries the directory
  does not hold, PKWARE's strong encryption and methods other than those of [method](../zip-method.md)
  (`errc::unsupported`, when the entry is read).
- [close](close.md) closes the file the archive opened itself from a path; a source given to `open` is the
  caller's. It zeroes the archive's copy of the password too, and lets go at once of the keys of every reader of an
  encrypted entry still alive, which answers `io::errc::closed` at its next read; a read running on another thread
  then ends with its data or `io::errc::closed`, and `close` never waits for it.
- A task's reads of a source (`async_open`, `async_read`, an entry reader's `async_read`) go through its
  `async_read_at`, the class's own where it has one, `read_at` on the
  [blocking pool](../../async/spawn_blocking.md) otherwise, so they go into managed memory a slice given to the
  source holds: one
  buffer for the open, a block of 512 bytes an entry reader keeps for the local header and the name, the inflater's
  input, and for a stored entry the caller's own slice, its owner with it. An `async_open` from a source asks the source's
  size on the blocking pool too, since a source's may wait (an SFTP file's): a worker never waits for it. A
  thread's reads keep plain memory, and so does a task's of an archive in memory, which waits for nothing and is read
  as a thread reads it (letting the worker go every 64 KB).

## Member functions

| Function | Description |
|---|---|
| [open, async_open](open.md) | an archive of a file or of any source read at positions, its central directory read (static) |
| [from](from.md) | an archive in memory, its bytes kept with their owner or copied once (static) |
| [close](close.md) | closes the file the archive opened itself |

#### Lookup

| Function | Description |
|---|---|
| [entries](entries.md) | every entry, in the order of the central directory |
| [find](find.md) | the first entry of a name |
| [comment](comment.md) | the archive's comment |

#### Operations

| Function | Description |
|---|---|
| [reader](reader.md) | an io reader of an entry's data, decompressed and checked |
| [read, async_read](read.md) | an entry's data whole, checked against the limits |

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::mkdir_all("site/css");
    io::write_file("site/index.html", "<h1>hello</h1>\n");
    io::write_file("site/css/site.css", "h1 { color: teal }\n");
    compress::zip::create("site", "site.zip");

    auto a = compress::zip::archive::open("site.zip");
    if (!a) {
        println("{}", a.error().message());
        return 1;
    }
    for (auto& e : a->entries()) {
        if (e.is_directory() || !e.is_local()) {
            continue;
        }
        auto data = a->read(e);  // under 1 GiB
        println("{}: {} bytes", e.name, data->size());
    }
    if (auto done = a->close(); !done) println("{}", done.error().message());
    io::remove_all("site");
    io::remove("site.zip");
}
```

Output:

```text
css/site.css: 19 bytes
index.html: 15 bytes
```

## See also

- [writer](../zip-writer/README.md): the other way
- [extract](../zip-extract.md): the whole archive into a directory
- [family::archive](../family/archive.md): the family it declares
- [sgcl::compress::zip](../zip.md)
