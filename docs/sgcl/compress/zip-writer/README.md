[sgcl](../../README.md) › [compress](../README.md) › [zip](../zip.md)

# sgcl::compress::zip::writer

```cpp
#include <sgcl/compress/zip.h>   // or <sgcl/compress.h>

namespace sgcl::compress::zip {
    class writer {
    public:
        using families = sgcl::families<family::archive_writer>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::compress::zip::writer` writes a zip archive entry after entry into another writer, `out`, as Go's
`zip.Writer`: [create](create.md) gives an [io writer](../../io/writer/README.md) of an entry's data, which the next
`create` ends (the entry writer's `close()` does too, and may be left out); [add](add.md) writes a whole
entry; [close](close.md) ends the last entry and writes the central directory, with the ZIP64 records
when there are 65 535 entries or more or an offset past 4 GiB, and leaves `out` open. The local headers carry no
sizes (a data descriptor after the data has them), so `out` is written straight through and never needs to seek: a
socket, an HTTP response. A directory, and an empty entry of [add](add.md) not encrypted, have no data: their local
header holds their CRC-32 and sizes, 0, and no descriptor follows it (Java's `ZipInputStream` refuses a stored entry
with one).

## Rules

- A name is written only when [extract](../zip-extract.md) would take it: not absolute, no `..` that climbs above the
  start, no `\`, no NUL (the rule of [entry::is_local](../zip-entry/is_local.md)), and no name that goes through a
  symbolic link of the archive, written before it or after it (`t/f` and a link `t`); other tools may follow such a
  name where extract refuses it. A link's target is its data, which the writer does not read. A name and a comment are UTF-8; one with bytes past ASCII is flagged as UTF-8.
- **A handle.** A writer is one word, a tracked word to the archive's state: a copy is the same writer, with one
  archive, its current entry and one error, so what both write goes into the one archive in the order written, and a
  [close](close.md) through one closes it for all ([operator==](operator_cmp.md) says whether two are one). A
  moved-from writer is the same writer, a move of the word being a copy.
- **The empty handle.** A default-constructed writer holds none (`!w`): `operator bool` and `==` work on it, and every
  other operation throws `std::logic_error` ("sgcl::compress::zip::writer: an operation on an empty handle
  (default-constructed)") at the call, an async form before its task is made. A writer is given to it by an
  assignment.
- **On a thread too**: a writer on a thread's stack may be driven by `z.async_add(name, data).wait()`,
  `z.async_add_file(path).wait()` and `z.async_close().wait()`, and by the blocking forms, in any mix: the task holds
  the writer, by its word, never the handle's address, so the worker that runs it writes nothing into that stack.
- One thread or task writes it at a time.
- Writing to an entry that was ended is `io::errc::closed`, that write's own error: nothing is written and nothing
  kept, and the archive goes on.
- **The error discipline of the writers of an archive**
  ([family::archive_writer](../family/archive_writer.md#contract)): every other error the writer gives is kept as
  its first — a failure of `out`, and the caller's too: data for a directory (a name ending in `/` given to
  [add](add.md) with data included), an entry `create` refuses (a name too long or not UTF-8, a name that leaves the
  directory, a method not written), a comment too long. Every write, `add`, `add_file`, `set_comment` and `close`
  after it gives that error at once and writes nothing, and `create` then gives an entry writer whose writes give it.
  So an archive is written freely and checked once, at the close; [last_error](last_error.md) holds the error. After
  the close every `create`, `add`, `add_file` and `set_comment` answers `errc::io` with the io error
  `io::errc::closed` inside, kept as the first error where none was. None of these errors comes from data read, so
  none has a place: the message is the words alone.
- A task's writes (`async_create`, `async_add`, `async_add_file`, `async_close`) hand out the headers, the
  descriptors and the directory from a managed block the writer keeps; a task's `create` writes its entry's local
  header with the entry's first bytes, in one write, whose failure is kept as any other.

## How it works

Making a writer makes one managed state, under a kilobyte, which holds `out`, the options and the current entry's
writer; nothing is written until the first entry. Each operation reaches the state through the handle's one word, its
test for an empty handle one comparison of that word with null; an async form hands its task the handle, by value,
which holds the state.

The central directory's records, 46 bytes and the name, the extra field and the comment an entry, gather in managed
memory of the state until the [close](close.md) writes them; the names written, which an entry is checked against, are
plain memory the collector's trigger counts, and the options' password plain memory zeroed when it goes. An encrypted
entry's keys, made from the password and the entry's salt, are zeroed once its authentication code is made, or when the
entry ends before it.

The writer lets go of the records, the names and the password at once at its [close](close.md) or at the first error
it keeps. A writer dropped before then keeps them until the sweep collects its state: 100 writers of 32 entries each,
dropped without a close, peak at about 16 MB, where writers that freed them at the end of their scope peaked at about
15 MB.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](zip-writer.md) | a writer that holds none, a writer of an archive into `out`, or a copy that shares it |
| `(destructor)` | drops the handle; the archive is not closed, the state is left to the collector |
| `operator=` | the handle of another writer: both share its archive |

#### Operations

| Function | Description |
|---|---|
| [create, async_create](create.md) | starts an entry: an io writer of its data |
| [add, async_add](add.md) | a whole entry |
| [add_file, async_add_file](add_file.md) | a file as a whole entry, with its mode and time |
| [set_comment](set_comment.md) | the archive's comment |
| [close, async_close](close.md) | the last entry ended, the central directory written; `out` stays open |

#### Observers

| Function | Description |
|---|---|
| [operator bool](operator_bool.md) | whether the handle holds a writer |
| [is_closed](is_closed.md) | checks whether the archive was closed |
| [last_error](last_error.md) | the first error the writer gave, kept |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | whether two handles share one writer |

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::writer file = *io::create("backup.zip");
    compress::zip::writer w(file);
    // a string by its bytes, a vector<byte> as it is
    w.add("notes.txt", string("remember the milk\n").as_span());
    io::writer log = *w.create("logs/app.log");
    for (string line : {"started\n", "stopped\n"}) {
        log.write(line);
    }
    if (auto done = w.close(); !done) {  // a failure of any step above
        println("{}", done.error().message());
    }
    if (auto done = file.close(); !done) println("{}", done.error().message());

    auto a = compress::zip::archive::open("backup.zip");
    for (auto& e : a->entries()) {
        println("{}: {} bytes", e.name, e.size);
    }
    if (auto done = a->close(); !done) println("{}", done.error().message());
    io::remove("backup.zip");
}
```

Output:

```text
notes.txt: 18 bytes
logs/app.log: 16 bytes
```

## See also

- [archive](../zip-archive/README.md): the other way
- [create](../zip-create.md): a whole directory into an archive
- [family::archive_writer](../family/archive_writer.md): the family it declares
- [sgcl::compress::zip](../zip.md)
