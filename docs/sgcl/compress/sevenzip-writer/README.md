[sgcl](../../README.md) › [compress](../README.md) › [sevenzip](../sevenzip.md)

# sgcl::compress::sevenzip::writer

```cpp
#include <sgcl/compress/sevenzip.h>   // or <sgcl/compress.h>

namespace sgcl::compress::sevenzip {
    class writer {
    public:
        using families = sgcl::families<family::archive_writer>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::compress::sevenzip::writer` writes a 7z archive entry after entry, as 7-Zip writes it: the data of entries
into folders (solid by default, a new folder at a new filter or past the block), encoded as it comes and never held
whole. It has the shape of the [writers of an archive](../family/archive_writer.md), zip's: [add](add.md) writes a
whole entry, [add_file](add_file.md) a file of the disk, [close](close.md) ends the archive, each returning the
writer's kept error and each with its task form, and [create](create.md) gives an
[io writer](../../io/writer/README.md) of an entry's data; the next `create`, `add` or `add_directory` ends the entry
(its `close()` does too, and may be left out), and writing to an entry that was ended is `io::errc::closed`, that
write's own error. An entry with no data is an empty file; a directory has none. The data goes through the folder's
coders as it is written, in plain memory the writer keeps from folder to folder, and out a quarter of a megabyte at a
time: the entries reach the output as the folder fills and at the close, and an `add` answers the errors it meets at
the call. [close](close.md) ends the last entry and folder and writes the
header, packed with LZMA as 7-Zip packs it, and then the signature header at the archive's start — which is why a 7z
archive needs an output that seeks back: a file (its start rewritten with `pwrite`), or an
[io::buffer](../../io/buffer/README.md) (which seeks as a file does). A socket cannot take one.

## Rules

- The writer is moved, not copied, and written by one thread or task at a time. It is one word but owns the
  archive it writes, so it is no handle of the atomic protocol (`req::handle` is false for it).
- A writer moved from is closed, with no archive: its [create](create.md),
  [add](add.md) and [add_directory](add_directory.md) are refused as after the close
  (kept as its first error), and its [close](close.md) does nothing. A writer moved onto itself is
  unchanged.
- Entries are written in the order they come; 7-Zip also sorts them by extension first, which a program does itself
  by adding them in that order. How the folders are cut, the filters chosen and the levels read are the
  [options](../sevenzip-options.md)'.
- Names are written in UTF-16LE (given in UTF-8; an empty name, a NUL or bytes that are not UTF-8 refused), with the
  times and the attributes of the [entry_info](../sevenzip-entry_info.md). A name ending in `/` given to `add` or
  `create` is a directory, which takes no data (data for it is `errc::invalid_argument`, kept), as the other writers
  of an archive take it; [add_directory](add_directory.md) drops a trailing `/`. A name
  [extract](../sevenzip-extract.md) would refuse is refused too: an absolute one, one whose `..` climb above the start,
  one with a `\` (the rule of [entry::is_local](../sevenzip-entry/is_local.md)), one that goes through a symbolic link
  of the archive, written before it or after it (`t/f` and a link `t`); other tools may follow such a name where
  extract refuses it. A link's target is its data, which the writer does not read.
- **The error discipline of the writers of an archive**
  ([family::archive_writer](../family/archive_writer.md#contract)): every error the writer gives but a write to an
  entry that was ended and a file `add_file` cannot open (which fail by themselves, nothing kept) is kept as its
  first — a failure of the output (a file that cannot be made at the path included), and the caller's too: a name it
  refuses, data for a directory, an entry after the close. Every `add`, `add_file`, `add_directory` and `close` after
  it returns that error and writes nothing, and `create` then gives an entry writer whose writes give it. So an
  archive is written freely and checked once, at the close; [last_error](last_error.md) holds the error. After the
  close every `create`, `add`, `add_file` and `add_directory` answers `errc::io` with the io error
  `io::errc::closed`. A success of `add` says the entry was taken and coded, not that its bytes reached the output:
  the last quarter megabyte, the header and the signature header are written at the close, whose result says that.
  None of these errors comes from data read, so none has a place: the message is the words alone.
- The encoder's memory (for LZMA2 at level 6 about 90 MiB, at 9 about 700 MiB, as xz's) is taken at the first folder
  and given back at `close` or at the end of the call that kept the writer's first error, not when the collector takes
  the writer: a writer let go of open keeps it until then, and the collector's trigger counts it, so writers let go of
  open bring the cycle that collects them (20 writers let go of after 4 MiB each, at the default level, peak at about 51
  MB, and 80 writers at about 43 MB). Every write is coded in portions of 64 KB; what the coders make waits in plain
  memory the trigger counts until a quarter of a megabyte is gathered, which is then written out, and the room past half
  a megabyte is given back, so a writer holds less than a quarter of a megabyte of output after a write, plus a folder's
  last bytes where a new entry ends that folder, until the next write or the close. The header's records, about 200
  bytes an entry, are plain memory the trigger counts, gathered for the `close`, which gives them back with the encoder,
  as the first error does.
- With a password, the key is made once, when the writer is made (about 12 ms), and kept in plain memory the writer
  zeroes at `close` or at its first error; the writer keeps no copy of the password.
- **Tasks.** An entry writer's `async_write` encodes in portions of 64 KB and lets the worker go between them, and
  writes the output through a managed block the file's write holds; `async_add`, `async_add_file` and `async_close`
  do their entry, their file and the last folder and the header the same way, each holding the writer's state taken
  at the call, never the writer, which may be moved or let go of before the task runs. There is no `async_create`
  and no `async_add_directory`: neither waits — `create` writes nothing at the call, the entry's bytes going through
  the entry writer's writes, and a directory is a record of the header written at the close — and an operation
  that does not wait has no task form; zip's `create`, which writes the entry's local header, has one.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](sevenzip-writer.md) | a writer into a file made at a path, an open file, or a buffer |
| `(destructor)` | destroys the writer; the archive is not closed |

#### Operations

| Function | Description |
|---|---|
| [create](create.md) | starts an entry: an io writer of its data |
| [add, async_add](add.md) | a whole entry |
| [add_file, async_add_file](add_file.md) | a file as a whole entry, with its mode and time |
| [add_directory](add_directory.md) | a directory |
| [close, async_close](close.md) | the last folder ended, the header and the signature header written |

#### Observers

| Function | Description |
|---|---|
| [is_closed](is_closed.md) | checks whether the archive was closed |
| [last_error](last_error.md) | the first error the writer gave, kept |

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    compress::sevenzip::writer w("backup.7z", {.level = 9});
    w.add("notes.txt", string("remember the milk\n").as_span());
    w.add_directory("logs");
    io::writer log = *w.create("logs/app.log");
    log.write("started\n");
    log.write("stopped\n");
    if (auto done = w.close(); !done) {
        println("{}", done.error().message());
        return 1;
    }
    auto a = compress::sevenzip::archive::open("backup.7z");
    for (auto& e : a->entries()) {
        println("{}: {} bytes", e.name, e.size);
    }
    if (auto done = a->close(); !done) println("{}", done.error().message());
    io::remove("backup.7z");
}
```

Output:

```text
notes.txt: 18 bytes
logs: 0 bytes
logs/app.log: 16 bytes
```

## See also

- [archive](../sevenzip-archive/README.md): the other way
- [create](../sevenzip-create.md): a whole directory into an archive
- [family::archive_writer](../family/archive_writer.md): the family it declares
- [sgcl::compress::sevenzip](../sevenzip.md)
