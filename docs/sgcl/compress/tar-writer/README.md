[sgcl](../../README.md) › [compress](../README.md) › [tar](../tar.md)

# sgcl::compress::tar::writer

```cpp
#include <sgcl/compress/tar.h>   // or <sgcl/compress.h>

namespace sgcl::compress::tar {
    class writer final
    : public io::mixin::writer<tar::writer> {
    public:
        using families = sgcl::families<family::archive_writer, io::family::writer>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::compress::tar::writer` writes a tar archive entry by entry into another writer, `out`, as Go's `tar.Writer`:
[write_header](write_header.md), then exactly the entry's size in bytes through [write](write.md), or a whole entry
by [add](add.md) or [add_file](add_file.md), and [close](close.md) the two blocks of zeros that end the archive, `out`
left open. It has the shape of the [writers of an archive](../family/archive_writer.md), zip's: `add`, `add_file` and
`close` return the writer's kept error as a `compress::error`, each has its task form, and `is_closed` and
`last_error` say where it stands; a tar entry needs its size before its data, so where zip and 7z have `create` it
has `write_header` and `write`. It is also an [io writer](../../io/writer/README.md) of the current entry's data, so
`copy_from` and the text forms of `write` write into the entry; it is no io closer, since its `close()` is the
archive's, with the archive's error.

A header is ustar when the entry fits in one; otherwise a pax extended header goes before it, with a record for each
field that does not: a name past ustar's (100 bytes, or a prefix of 155 and a name of 100 split at a slash) or not
ASCII, a link name likewise, a user or group name past 32 bytes or not ASCII, an id past 2 097 151 or negative, a
size of 8 GiB or more, a time with a fraction of a second or outside eleven octal digits (1970 to 2242), an access or
change time, and the entry's own records (`entry::pax`). With an extended header a name past 100 bytes goes into it
rather than into the prefix, and the records are in the order of their keys, as Go writes them: the same entries make
Go's bytes, and the golden archives of Go's tests are matched byte for byte (the one known difference is the name of
a pax header written for a directory, where Go keeps the directory's trailing part).

## Rules

- **A handle.** A writer is one word, a tracked word to the archive's state: a copy is the same writer, with one
  archive, its current entry and one error, so what both write goes into the one archive in the order written, and a
  [close](close.md) through one closes it for all ([operator==](operator_cmp.md) says whether two are one). A
  moved-from writer is the same writer, a move of the word being a copy. An `io::writer` made of one binds the state,
  so the handle may go first; its `close()` closes the archive as the writer's does, the error in io's type (the
  [compress category](../compress_category.md)), which the writer's own `close()` gives as the error's
  [io_error](../error/io_error.md).
- **The empty handle.** A default-constructed writer holds none (`!w`): `operator bool` and `==` work on it, and every
  other operation, those of [io::mixin::writer](../../io/mixin/writer/README.md) included, throws `std::logic_error`
  ("sgcl::compress::tar::writer: an operation on an empty handle (default-constructed)") at the call, an async form
  before its task is made; an `io::writer` made of it is an empty value. A writer is given to it by an assignment.
- **On a thread too**: a writer on a thread's stack may be written by `w.async_write(b).wait()`,
  `w.async_write_header(e).wait()`, `w.async_add(name, data).wait()` and `w.async_add_file(path).wait()` and closed
  by `w.async_close().wait()`, and by the blocking forms, in any mix: the task holds the writer's state, never the
  handle, so the worker that runs it writes nothing into that stack.
- One thread or task writes it at a time.
- A header before the last entry's data is whole, or a close, is `errc::invalid_argument`, and so is an entry the
  format cannot hold: an empty name, a NUL in a name, a type that is not one of [kind](../tar-kind.md)'s, a size for a
  type that has no data, a device number past 2 097 151, a pax record that is malformed, given twice or one of the
  fields'.
- An entry [extract](../tar-extract.md) would refuse is `errc::invalid_argument` too: a name that is absolute, climbs
  above the start with `..` or holds a `\`, a symbolic link whose target does so from the link's directory, a hard
  link whose target does so from the start (the rule of [entry::is_local](../tar-entry/is_local.md)), and a name or a
  link's target that goes through a symbolic link of the archive, written before it or after it (`a` → `.` and then
  `t` → `a/..`; `t/f` and a link `t`), or a hard link to a symbolic link. Other tools may follow such an entry where
  extract refuses it. Data past the entry's size is
  `errc::invalid_argument`, and nothing of that write is written.
- [add](add.md) writes a file of the data's size, mode 0644, modified now; a name ending in `/` is a directory, mode
  0755, which takes no data (data for it is `errc::invalid_argument`, kept), as the other writers of an archive take
  it.
- **The error discipline of the writers of an archive**
  ([family::archive_writer](../family/archive_writer.md#contract)): every error the writer gives is kept as its
  first — a failure of `out`, and the caller's too (a header, an entry or a write it cannot take, a call after the
  close) — but for a file `add_file` cannot open, which is that call's alone. Every `write_header`, `write`, `add`,
  `add_file` and `close` after it gives that error at once and writes nothing, so an archive is written freely and
  checked once, at the close; [last_error](last_error.md) holds it. After the close every `write_header`, `write`,
  `add` and `add_file` answers `errc::io` with the io error `io::errc::closed`. None of these errors comes from data
  read, so none has a place: the message is the words alone.
- **What an archive cut short reads as.** The two blocks of zeros come only at the [close](close.md), and an entry's
  padding to its block goes out with the next header or at the close. Where the writing stops after an entry's last
  byte of data — a writer dropped there without a close (the destructor does not close), a failure of `out` at the
  next header — what `out` holds reads with no error, to this library's [reader](../tar-reader/README.md) and to Go's,
  as an archive of the entries before, neither requiring the end blocks; bsdtar and Python's `tarfile` read it so
  where the padding went out, and refuse it as cut short where it did not. A cut inside a header or an entry's data is
  `errc::unexpected_end` to this reader. Only the close's error says that the archive is short.

## How it works

Making a writer makes one managed state, under a kilobyte, which holds `out`; nothing is written until the first
header. Each operation reaches the state through the handle's one word, its test for an empty handle one comparison of
that word with null; an async form hands the state to its task.

A header, and the pax records before it, are made in a managed block of the state, given back past 32 KB after a large
pax header, and written to `out` from there; the current entry's name is managed too. The names and links written, which
an entry is checked against, are plain memory, which the collector's trigger counts. A task's write of `out` takes a
slice of managed memory, so it may run on the [blocking pool](../../async/spawn_blocking.md).

The writer lets go of its names and its block at once when its work ends — at its [close](close.md), or at its first
error. A writer dropped before then keeps them until the sweep collects its state: 400 writers dropped halfway through
an entry peak at about 11 MB, where writers that freed them at the end of their scope peaked at about 10 MB.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](tar-writer.md) | a writer that holds none, a writer of an archive into `out`, or a copy that shares it |
| `(destructor)` | drops the handle; the archive is not closed, the state is left to the collector |
| `operator=` | the handle of another writer: both share its archive |

#### Operations

| Function | Description |
|---|---|
| [write_header, async_write_header](write_header.md) | starts an entry: its header |
| [write, async_write](write.md) | the current entry's data |
| [add, async_add](add.md) | a whole entry of bytes in memory, its header and its data |
| [add_file, async_add_file](add_file.md) | a file as a whole entry, its header and its data, with its mode and time |
| [close, async_close](close.md) | the last padding and two blocks of zeros; `out` stays open |

#### Observers

| Function | Description |
|---|---|
| [operator bool](operator_bool.md) | whether the handle holds a writer |
| [is_closed](is_closed.md) | checks whether the archive was closed |
| [last_error](last_error.md) | the first error the writer gave, kept |

#### From io::mixin::writer

| Function | Description |
|---|---|
| [write, async_write](../../io/mixin/writer/write.md) | writes a string, a text slice, a literal, a C string, a `std::string_view` or one byte |
| [copy_from, async_copy_from](../../io/mixin/writer/copy_from.md) | writes everything a reader gives, to its end |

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
    io::writer file = *io::create("notes.tar.gz");
    compress::gzip::writer packed(file);
    compress::tar::writer w(packed);
    for (string name : {"monday.txt", "tuesday.txt"}) {
        string text = "notes of " + name + "\n";
        w.write_header({.name = name, .size = text.size(), .mode = io::permissions(0644)});
        w.write(text);
    }
    if (auto done = w.close(); !done) {  // the first error of any call, kept
        println("{}", done.error().message());
    }
    if (auto done = packed.close(); !done) println("{}", done.error().message());
    if (auto done = file.close(); !done) println("{}", done.error().message());

    io::reader in = *io::open("notes.tar.gz");
    compress::tar::reader r{compress::gzip::reader(in)};  // a temporary
    while (auto e = r.next()) {
        if (!*e) {
            break;
        }
        print("{}: {}", (*e)->name, r.read_all_text().value_or(string()));
    }
    if (auto done = r.close(); !done) println("{}", done.error().message());
    io::remove("notes.tar.gz");
}
```

Output:

```text
monday.txt: notes of monday.txt
tuesday.txt: notes of tuesday.txt
```

## See also

- [reader](../tar-reader/README.md): the other way
- [create](../tar-create.md): a whole directory into an archive
- [family::archive_writer](../family/archive_writer.md): the family it declares
- [sgcl::compress::tar](../tar.md)
