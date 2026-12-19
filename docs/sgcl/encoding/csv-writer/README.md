[sgcl](../../README.md) › [encoding](../README.md) › [csv](../csv/README.md)

# sgcl::encoding::csv::writer

```cpp
#include <sgcl/encoding/csv.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    class csv {
    public:
        class writer;
    };

    class csv::writer {
    public:
        using families = sgcl::families<encoding::family::token_writer>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::encoding::csv::writer` writes CSV into an [io::writer](../../io/writer/README.md) a record at a time, as Go's
`csv.Writer` writes it: [write](write.md) takes a record's fields — a list of texts, any range of texts,
a [row](../csv-row/README.md) as it was read, or a value of a type of the program with its fields as the columns — and quotes
the fields that must be quoted; [flush](flush.md) hands the text gathered to the stream.

A writer is a handle of one word: the text gathered, the stream and the first mistake are a state in managed memory,
and a copy is the same writer, as a copy of an [io::file](../../io/file/README.md) is the same file.

## Rules

- **Written as Go writes it.** A field is quoted when it holds the separator, a quote, `'\r'` or `'\n'`, when it
  starts with a space (Go's `unicode.IsSpace`), or when it is `\.` (Postgres' end of data); a quote is doubled; a
  record ends with `'\n'`, or `"\r\n"` after [use_crlf()](use_crlf.md), which also writes a `'\n'`
  inside quotes as `"\r\n"`.
- **A record of one empty field is written `""`**, where Go writes an empty line, which every reader passes over;
  a record whose first field starts with the [options](../csv-options.md)' comment character is quoted, where Go has
  no comment character to write by, so that a reader of the same options does not pass it over as a comment. A
  record's first field that starts with U+FEFF is quoted too, so that a reader does not pass it over as the byte
  order mark at the start of the text. These are the places the writer parts from Go's. A record of no fields is an empty line, which a reader passes over.
- **The writer gathers the text and [flush()](flush.md) hands it to the stream**: nothing reaches the
  stream before, and a long stream of records is flushed in the loop. The first mistake — a field of a type with no
  text in CSV — is kept, the writes after it write nothing, and `flush()` reports it, as it reports a failed write
  of the stream.
- **`flush()` writes on the thread that calls it**; a task uses `co_await w.async_flush()`. `write` never reaches
  the stream and never waits. The task holds the writer's state, never
  the handle: on a thread, `w.async_flush().wait()` is right wherever `w` lies, its own stack included.
- **A handle of one word.** A copy is the same writer — one text gathered, one stream, one mistake — so what one
  writes goes into the text every copy flushes, and a move is a copy: a writer moved from is the same writer
  ([operator==](operator_cmp.md) says whether two are one). One thread or task writes at a time, through any of its
  copies. A writer made by its default constructor is empty (`!w`): `operator bool` and `==` work on it, and every
  other operation throws `std::logic_error` at the call, `async_flush` before its task is made.
- The state holds the stream and never closes it; the state no handle holds is the collector's, with the text it
  gathered and nobody flushed.

### From code written for Go

| With Go | With sgcl::encoding |
|---|---|
| `csv.NewWriter(w)` | [csv::writer(out)](csv-writer.md) |
| `Write`, `WriteAll` | [write](write.md), chained or in a loop: the same text |
| `Flush`, `Error` | [flush()](flush.md), which returns the error |
| `UseCRLF` | [use_crlf()](use_crlf.md) |
| `Comma` | [options](../csv-options.md)`::separator` |
| — | [write(record)](write.md) of a type of the program, the header of its field names first, which Go has outside its standard library (gocsv) |

## How it works

Making a writer is one managed allocation, its state. A write appends to the text inside the state at the call: the
handle's one word reaches the state, and its test for an empty handle is one comparison of that word with null, on the
word the write loads anyway. The text is plain memory the state holds, which the collector counts when it decides to
start a cycle, as it counts its managed pages: a block of its own, made at the first write, which a write that outgrows
it grows to twice the size, in place where the system can. A block the writer lets go of — the room past 8 KiB at a
flush — is freed at once. A [flush](flush.md) that writes keeps the room for the writes that follow when it is 8 KiB or
less, and gives all of it back when it is more, so after a flush a writer keeps at most 8 KiB of room it does not use: 4
000 writers of 40 KB each, let go of after their flush, peaked at 7.6 MB of memory. What a writer has gathered and not
flushed it keeps whole until the sweep, counted, so writers let go of unflushed start the next cycle sooner: 400 writers
of 1 MB each, let go of unflushed, peaked at 13 to 21 MB. The state no handle holds is freed in the collector's sweep,
on the collector's thread, and nothing flushes it.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](csv-writer.md) | an empty writer, a writer into a stream with the options, or a copy that shares one |
| `(destructor)` | drops the handle; the state is left to the collector, the text not flushed with it |
| [operator=](operator_assign.md) | the handle of another writer: both share its state |

#### Modifiers

| Function | Description |
|---|---|
| [use_crlf](use_crlf.md) | ends the records with `"\r\n"` |
| [write](write.md) | a record |
| [flush, async_flush](flush.md) | the text gathered into the stream |

#### Observers

| Function | Description |
|---|---|
| [operator bool](operator_bool.md) | whether the handle holds a writer |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | whether two handles are one writer |

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer out;
    encoding::csv::writer w(out);
    w.write({"name", "quote"});
    w.write({"Ann", "say \"hi\", then go"});
    w.write({"Bob", " leading space"});
    w.write({""});
    println("{}", out.text().size());
    w.flush().value();
    print("{}", out.text());
}
```

Output:

```text
0
name,quote
Ann,"say ""hi"", then go"
Bob," leading space"
""
```

## See also

- [reader](../csv-reader/README.md): records from a text or a stream
- [csv::save](../csv/save.md): values into a file in one line
- [options](../csv-options.md): the separator
- [family::token_writer](../family/token_writer.md): the family it declares
- [sgcl::encoding::csv](../csv/README.md)
