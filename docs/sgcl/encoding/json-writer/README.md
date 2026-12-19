[sgcl](../../README.md) › [encoding](../README.md) › [json](../json/README.md)

# sgcl::encoding::json::writer

```cpp
#include <sgcl/encoding/json.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    class json {
    public:
        class writer;
    };

    class json::writer {
    public:
        using families = sgcl::families<encoding::family::token_writer>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::encoding::json::writer` writes JSON piece by piece into a stream: [begin_object](begin_object.md),
[key](key.md), [value](value.md), [end_object](end_object.md)… chained, the
text gathered in the writer and handed to the stream by [flush](flush.md). It is what Go's
`json.Encoder` and v2's `jsontext.Encoder` are, for output that is made as it goes rather than built as a
[json](../json/README.md) first: a log of values, an array of a million records written a record at a time. `std` has no
JSON.

The steps return nothing to check. A mistake in the structure — an end with no beginning, a key outside an object,
a value where a key belongs, NaN — is kept, and `flush()` reports it; a failure of the stream is kept the same way.
So a loop writes, and one `flush()` at its end says whether all of it went out.

A writer is a handle of one word: the text gathered, the stream and the first mistake are a state in managed memory,
and a copy is the same writer, as a copy of an [io::file](../../io/file/README.md) is the same file.

## Rules

- **The structure is checked as it is written**: an end with no beginning, the end of an array where an object
  is open, a key outside an object, two keys in a row, a value where a key belongs, an object closed after a key
  with no value, NaN or an infinity. The first mistake is kept, and from then on `flush()` reports it, as an
  `io::error` whose code is in the encoding category ([errc](../errc.md)`::syntax`, `unsupported_value`), and
  writes nothing: not what came after the mistake, nor what was held before it. An array or an object still open is not a mistake: `flush()` writes what there is.
- **A value at the top level ends with a line ending**, as Go's `Encoder` writes it: a writer's values one after
  another are NDJSON.
- **What is not flushed is held in memory**, and nothing flushes it when no handle holds the writer any more: a long
  stream of values is flushed in the loop, and the last of it after the loop. `flush()` writes on the thread that
  calls it, `co_await w.async_flush()` in a task; every other method only adds to the text and never waits. The
  task holds the writer's state, never the handle: on a thread, `w.async_flush().wait()` is right wherever `w`
  lies, its own stack included.
- **The text is written as [to_string](../json/to_string.md) writes a json**: the numbers with their shortest digits
  laid out as ECMAScript does, a `float` with a float's digits, the strings with the escapes they need (and `<`,
  `>`, `&` escaped with [style](../json-style.md)`::escape_html`), compact or indented by `style::indent`, as Go's
  `MarshalIndent` indents.
- **A value of a type of the program** ([field_list](../../core/field_list/README.md)) is written by its fields, as
  [json::stringify](../json/stringify.md) writes it; a value that has no text (NaN, an enum's value past its names,
  a cycle of pointers past 512 levels) is the writer's mistake, its path in the words
  (`json: /x: NaN is not a JSON number`).
- **A failure of the stream is kept for good**: every later `flush()` reports it and writes nothing.
- **A handle of one word.** A copy is the same writer — one text gathered, one stream, one mistake — so what one
  writes goes into the text every copy flushes, and a move is a copy: a writer moved from is the same writer
  ([operator==](operator_cmp.md) says whether two are one). One thread or task writes at a time, through any of its
  copies. A writer made by its default constructor is empty (`!w`): `operator bool` and `==` work on it, and every
  other operation throws `std::logic_error` at the call, `async_flush` before its task is made.
- The state holds the stream (an `io::writer`, which holds what it was made of) and the text; the state no handle
  holds is the collector's.

### From code written for Go

| With Go | With sgcl::encoding |
|---|---|
| `json.NewEncoder(w)`, `Encode(v)` | `json::writer(out)`, `value(v)`, `flush()`; a line ending after each value at the top level |
| `SetIndent("", "  ")` | `json::writer(out, json::pretty)` |
| `SetEscapeHTML(true)`, v1's default | `style::escape_html`, off by default, as in v2 |
| v2 `jsontext.Encoder.WriteToken` | `begin_object`, `key`, `value`…; the structure checked, the mistake reported by `flush()` |

## How it works

Making a writer is one managed allocation, its state. A write appends to the text inside the state at the call: the
handle's one word reaches the state, and its test for an empty handle is one comparison of that word with null, on the
word the write loads anyway, and the append is inline in the program. The text is plain memory the state holds, which
the collector counts when it decides to start a cycle, as it counts its managed pages: a block of its own, made at the
first write, which a write that outgrows it grows to twice the size, in place where the system can
([to_string](../json/to_string.md) and [stringify](../json/stringify.md) write into blocks the thread lends instead,
which nothing counts). Beside the text the writer keeps its open levels, 3 bytes a level, the first 32 inside the state
and the rest in counted plain memory too: a writer keeps no memory the collector does not count. A block the writer lets
go of — the room past 8 KiB at a flush — is freed at once. A [flush](flush.md) that writes keeps the room of the text
for the writes that follow when it is 8 KiB or less, and gives all of it back when it is more; the block of the open
levels keeps its room when it is 16 KiB or less, or twice what is still open, and is made again in the size of what is
open, or of 8 KiB, when it is larger, so the room of a deep part is given back once the part is closed and flushed.
After a flush a writer keeps at most 8 KiB of text room it does not use: 4 000 writers of 40 KB each, let go of after
their flush, peaked at 7.8 MB of memory. A writer whose stream failed writes nothing more and gives the text and the
open levels back at once. A writer a mistake stopped gives the open levels back at its next call: the flush that
reports the mistake, or a write, which writes nothing; let go of with no call after its mistake, it leaves them to
the sweep, counted. What a writer has gathered and not flushed it keeps whole until the sweep,
counted, so writers let go of unflushed start the next cycle sooner: 400 writers of 1 MB each, let go of unflushed,
peaked at 13 to 17 MB, and 400 writers of 100 000 levels open, let go of after flushing as they wrote, at 10 to 14 MB.
The state no handle holds is freed in the collector's sweep, on the collector's thread, and nothing flushes it.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](json-writer.md) | an empty writer, a writer into a stream, or a copy that shares one |
| `(destructor)` | drops the handle; the state is left to the collector, the text not flushed with it |
| [operator=](operator_assign.md) | the handle of another writer: both share its state |

#### Structure

| Function | Description |
|---|---|
| [begin_object](begin_object.md) | opens an object |
| [end_object](end_object.md) | closes the object open |
| [begin_array](begin_array.md) | opens an array |
| [end_array](end_array.md) | closes the array open |
| [key](key.md) | the key of the next member of the object open |

#### Values

| Function | Description |
|---|---|
| [value](value.md) | writes a value: null, a text, a boolean, a number, a json, a type of the program |

#### Output

| Function | Description |
|---|---|
| [flush, async_flush](flush.md) | hands the text to the stream; the first mistake or failure |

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
#include <sgcl/core.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::json::writer out(io::stdout, encoding::json::pretty);
    out.begin_object().key("count").value(3).key("squares").begin_array();
    for (int i : range(3)) {
        out.value(i * i);
    }
    out.end_array().key("ratio").value(0.1f).end_object();
    out.flush();

    // a mistake is reported by flush
    encoding::json::writer wrong(io::stdout);
    wrong.begin_array().key("x");
    auto r = wrong.flush();
    println(r.error().message());
}
```

Output:

```text
{
  "count": 3,
  "squares": [
    0,
    1,
    4
  ],
  "ratio": 0.1
}
json: a key outside an object: syntax error
```

## See also

- [json::reader](../json-reader/README.md): JSON read piece by piece
- [json](../json/README.md): the value; [json::stringify](../json/stringify.md): a whole value at once
- [json::style](../json-style.md): how the text is laid out
- [field_list](../../core/field_list/README.md): the types of the program `value` writes
- [io streams](../../io/README.md)
- [family::token_writer](../family/token_writer.md): the family it declares
- [sgcl::encoding::json](../json/README.md)
