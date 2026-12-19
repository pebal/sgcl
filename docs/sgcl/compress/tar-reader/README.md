[sgcl](../../README.md) › [compress](../README.md) › [tar](../tar.md)

# sgcl::compress::tar::reader

```cpp
#include <sgcl/compress/tar.h>   // or <sgcl/compress.h>

namespace sgcl::compress::tar {
    class reader {
    public:
        using families = sgcl::families<io::family::closer, io::family::reader>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::compress::tar::reader` reads a tar archive entry by entry from another reader, `in`, as Go's `tar.Reader`:
[next](next.md) goes to the next entry's header, past whatever of the current one's data was not read,
and the reads give that entry's data, exactly its size, then 0. It is an [io reader](../../io/reader/README.md) of the current
entry, so the stream functions of the mixin (`read_all`, `copy_to`) read one entry.

The archive may be v7, ustar, pax (an entry's extended header and the global ones, which apply to every entry after
them), GNU (long names and links, base-256 numbers, the access and change times) or star. Numbers in octal and in
base-256 are read, a header's checksum both unsigned and signed (as old Sun tar wrote it). The archive ends, as in
Go, at two blocks of zeros, at one followed by the end of the input, or at the end of the input where a header would
start; a block of zeros followed by anything else is `errc::invalid_header`.

## Rules

- **A handle.** A reader is one word, a tracked word to the archive's state: a copy is the same reader, with one
  archive, one position and one error, so what one copy reads the other does not, and a [close](close.md) through one
  closes it for all ([operator==](operator_cmp.md) says whether two are one). A moved-from reader is the same reader,
  a move of the word being a copy. An `io::reader` made of one (`io::reader in = r;`, an `io::buffered_reader` over
  it) binds the state, so the handle may go first.
- **The empty handle.** A default-constructed reader holds none (`!r`): `operator bool` and `==` work on it, and every
  other operation, those of [io::mixin::reader](../../io/mixin/reader/README.md) included, throws `std::logic_error`
  ("sgcl::compress::tar::reader: an operation on an empty handle (default-constructed)") at the call, an async form
  before its task is made; an `io::reader` made of it is an empty value. A reader is given to it by an assignment.
- **On a thread too**: a reader on a thread's stack may be read by `r.async_read(b).wait()` and by [read](read.md), in
  any mix: the task holds the reader's state, never the handle, so the worker that runs it writes nothing into that
  stack.
- One thread or task reads it at a time.
- A pax header or a GNU long name larger than 1 MiB is `errc::too_large`, and the global records altogether no
  more. The global records are copied into every entry after them, and those copies altogether may take at most 16
  times the archive's bytes read so far, plus 1 MiB: past that, `errc::too_large` (one global header of 1 MiB before
  thousands of small entries; a global comment of a few dozen bytes stays far below). A size that is negative or not
  a number is `errc::invalid_header`; data that ends inside an entry is
  `errc::unexpected_end`, naming the entry. These stop the reader: every call after gives the same error. A sparse
  file (GNU's `'S'`, a pax `GNU.sparse` record) and a GNU multi-volume part are `errc::unsupported`, which stops only
  that entry: `next` goes on to the one after it.
- It reads its input 32 KB at a time, so it may take bytes past the end of the archive from its source.
- [close](close.md) closes `in`, as `io::buffered_reader`'s close does, and lets go of the input, the names and the
  records: every later [next](next.md) answers `errc::io` with `io::errc::closed`, every later read
  `io::errc::closed`.

## How it works

Making a reader makes one managed state, under a kilobyte, which holds `in`; nothing is read until the first
[next](next.md). Each operation reaches the state through the handle's one word, its test for an empty handle one
comparison of that word with null; an async form hands the state to its task.

The input is a managed block of the state, 32 KB, made by the first read and larger only while a pax record or a GNU
long name or link needs it, back to 32 KB after it; the current entry's names are managed too. The records of the pax
and global headers that apply to the entries after them are plain memory, which the collector's trigger counts. A
thread's read reads `in` into the input itself, a task's read into a slice that holds it, so the read of `in` may run on
the [blocking pool](../../async/spawn_blocking.md).

The reader lets go of its input, its names and its records at once when its work ends — at the end of the archive, at
a failure that stops it, at its [close](close.md). A reader dropped before then keeps them until the sweep collects
its state: 400 readers dropped halfway through an entry peak at about 18 MB, where readers that freed all of it at the
end of their scope peaked at about 14 MB. [close](close.md) lets go of all of it at once.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](tar-reader.md) | a reader that holds none, a reader of the archive `in` holds, or a copy that shares it |
| `(destructor)` | drops the handle; the state is left to the collector, `in` not closed |
| `operator=` | the handle of another reader: both share its archive |

#### Operations

| Function | Description |
|---|---|
| [next, async_next](next.md) | the next entry, `nullopt` at the end of the archive |
| [read, async_read](read.md) | the current entry's data |
| [close, async_close](close.md) | closes `in` |

#### Observers

| Function | Description |
|---|---|
| [operator bool](operator_bool.md) | whether the handle holds a reader |
| [last_error](last_error.md) | the whole of the last failure, kept |

#### From io::mixin::reader

| Function | Description |
|---|---|
| [read_full, async_read_full](../../io/mixin/reader/read_full.md) | fills the whole buffer from the entry's data |
| [read_all, async_read_all](../../io/mixin/reader/read_all.md) | the entry's data, as bytes |
| [read_all_text, async_read_all_text](../../io/mixin/reader/read_all_text.md) | the entry's data, as text |
| [copy_to, async_copy_to](../../io/mixin/reader/copy_to.md) | the entry's data, written to a writer |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | whether two handles share one reader |

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::mkdir_all("site/css");
    io::write_file("site/index.html", "<h1>hello</h1>\n");
    io::write_file("site/css/site.css", "h1 { color: teal }\n");
    compress::tar::create("site", "site.tar.gz");

    io::reader file = *io::open("site.tar.gz");
    compress::tar::reader r{compress::gzip::reader(file)};  // a temporary, copied
    while (auto e = r.next()) {
        if (!*e) {
            break;  // the end
        }
        if ((*e)->type == compress::tar::kind::file && (*e)->is_local()) {
            println("{}: {}", (*e)->name, r.read_all()->size());
        }
    }
    // and with it the gzip reader's file
    if (auto done = r.close(); !done) println("{}", done.error().message());
    io::remove_all("site");
    io::remove("site.tar.gz");
}
```

Output:

```text
css/site.css: 19
index.html: 15
```

## See also

- [writer](../tar-writer/README.md): the other way
- [extract](../tar-extract.md): the whole archive into a directory
- [sgcl::compress::tar](../tar.md)
