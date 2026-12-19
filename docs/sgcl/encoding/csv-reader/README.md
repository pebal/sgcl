[sgcl](../../README.md) › [encoding](../README.md) › [csv](../csv/README.md)

# sgcl::encoding::csv::reader

```cpp
#include <sgcl/encoding/csv.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    class csv {
    public:
        class reader;
    };

    class csv::reader {
    public:
        using families = sgcl::families<encoding::family::token_reader>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::encoding::csv::reader` reads CSV a record at a time, from a [string](../../core/string/README.md) or from an
[io::reader](../../io/reader/README.md), as Go's `csv.Reader` reads it: [next](next.md) gives the next
[row](../csv-row/README.md), [rows](rows.md) all of them in a range-for, and [read\<T\>](read.md) the
next record as a value of a type of the program, its fields found by the names of the header
([read_header](read_header.md)). A text is read where it is; a stream is read a block at a time, and a
record is handed out as soon as its line has ended.

A reader is a handle of one word: its position, its block, its header and its error are a state in managed memory,
and a copy is the same reader, as a copy of an [io::file](../../io/file/README.md) is the same file.

## Rules

- **The first mistake stops the reader**: [next()](next.md) returns `nullopt`, as it does at the end,
  and [last_error()](last_error.md) says which — a quote in a field without quotes (`syntax`), a character after a
  closing quote (`syntax`), a quoted field not closed (`unexpected_end`), a record of another length than the first
  (`field_count`; Go gives that record with the error, the reader here stops), a record of a stream past
  [options](../csv-options.md)`::max_record_size` (`out_of_range`), a record of 4 GiB or more (`out_of_range`), a
  failed read of the stream (`io`) — with the line and the column. Where Go names a place, it is Go's place. Every
  call after it returns `nullopt`.
- **A record cut by the end of a block goes on where it stopped**: its fields gathered so far are kept and no byte
  is read twice, so a field of a megabyte trickling in a byte at a time costs what the megabyte costs. The room
  the record's fields were gathered in is kept for the next record up to 64 KB; past that it is given back when
  the next record starts, so a reader that once read a record of megabytes does not hold them to its end.
- **Every method that may reach into the stream does it on the thread that calls it**; a task uses the `async_`
  forms, `co_await r.async_next()`, which wait for the stream without holding the worker. The task holds the
  reader's state, never the handle: on a thread, `r.async_next().wait()` is right wherever `r` lies, its own stack
  included, and a task goes on to its end when the handle is gone. So does the range of [rows](rows.md).
- **A handle of one word.** A copy is the same reader — one position, one block, one header, one error — so a read
  through one advances every copy, and a move is a copy: a reader moved from is the same reader
  ([operator==](operator_cmp.md) says whether two are one). One thread or task reads it at a time, through any of
  its copies. A reader made by its default constructor is empty (`!r`): `operator bool` and `==` work on it, and
  every other operation throws `std::logic_error` at the call, an `async_` form before its task is made. The state
  holds the stream, the record being read and the header; the state no handle holds is the collector's.
- A reader of a text keeps the text alive while it reads; the rows it returns are their own and outlive it.

### From code written for Go

| With Go | With sgcl::encoding |
|---|---|
| `csv.NewReader(r)` | [csv::reader(in)](csv-reader.md), or `csv::reader(text)` for a text in memory |
| `Read`, `ReadAll` | [next()](next.md), [rows()](rows.md): a record is a [row](../csv-row/README.md), one string of its fields and their places |
| `ParseError`, `ErrBareQuote`, `ErrQuote`, `ErrFieldCount` | [last_error()](last_error.md): `errc::syntax`, `unexpected_end`, `field_count`, with the line and the column; a record of another length stops the reader |
| — | [read_header()](read_header.md), [read\<T\>()](read.md): the header and records as types, which Go has outside its standard library (gocsv) |

## How it works

Making a reader is one managed allocation, its state of 392 bytes. Every operation reaches the state through the
handle's one word, and its test for an empty handle is one comparison of that word with null, on the word the call
loads anyway. Measured on a text of one record (about 0.3 µs), the making costs the thread that reads about 15 ns,
and the collector's thread under 0.3 µs. The first [read\<T\>](read.md) of a reader makes the list of `T`'s
columns, about 2 KB, kept for the records after it: over a text of one record, the making of the reader and its
first `read<T>` take about 0.85 µs together. [parse](../csv/parse.md) and [load](../csv/load.md) keep the same
state, and for a type that list, on their own stack, not in managed memory.

What the reading works in, the state holds, made at its first use, and the collector counts all of it when it
decides to start a cycle. The block of a stream and the list of a `read<T>` are managed memory; the text of the
record being read and 8 bytes a field of it are plain memory the collector counts as it counts its managed pages,
grown in place where the system can. The reader gives the record's room back where its work ends — at the end of
the input and at an error, a `read<T>` whose record is no T among them — and keeps at most 64 KB of it between records, for the records that follow. A reader let
go of before its end keeps what it holds until the sweep: its state of 392 bytes, its block (8 KB, or what its longest
record made it), the room of the record read last (its text and 8 bytes a field), and, after a `read<T>`, the list of
about 2 KB. Counted, it starts the next cycle sooner: 400 readers of a record of 1 MB, each read by `read<T>` and let
go of, peaked at 20 MB. The state and its buffers are freed in the sweep, on
the collector's thread. The header's names lie in a buffer of their own, which the state and every slice
[header](header.md) gave share: they are not destroyed with the state or at the next header, they go with the buffer
when nothing holds it.

A reader of a text reads it where it lies. A reader of a stream refills its block, a managed one of its own, 8 KB at
first, when a record goes on past what the block holds: by the stream's `read` on the thread that calls a method, into
the room left in the block, or by its `async_read` in an `async_` form, given that room with the block as its owner.
Over a source that has `async_read` alone, directly or through one of io's wrappers, whose `read` would go through
io's [bounce](../../io/reader/read.md#how-it-works), a refill is that `async_read` on the reader's own block, run as a
task on the [scheduler](../../async/scheduler/README.md)'s workers and waited for on the calling thread: no block of
the bounce a read, only the task's frames (the library's and the source's own `async_read`'s), left to the collector,
and the switch to a pool thread and back. A long record costs what it costs over a synchronous stream: the block grows
by doubling, and each refill reads into the room left.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](csv-reader.md) | an empty reader, a reader of a text or a stream with the options, or a copy that shares one |
| `(destructor)` | drops the handle; the state is left to the collector, and the rows it returned stay valid |
| [operator=](operator_assign.md) | the handle of another reader: both share its state |

#### Reading

| Function | Description |
|---|---|
| [next, async_next](next.md) | the next record |
| [read_header, async_read_header](read_header.md) | the next record, taken as the names of the columns |
| [read, async_read](read.md) | the next record as a value of a type |
| [rows](rows.md) | the records to the end, in a range-for |

#### Observers

| Function | Description |
|---|---|
| [header](header.md) | the names of the columns |
| [last_error](last_error.md) | the mistake the reader stopped at |
| [line](line.md) | the line the reader has reached |
| [operator bool](operator_bool.md) | whether the handle holds a reader |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | whether two handles are one reader |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

async::task<int> count_records(io::reader in) {
    encoding::csv::reader r(in);
    int count = 0;
    while (co_await r.async_next()) {
        ++count;
    }
    co_return r.last_error() ? -1 : count;
}

int main() {
    io::buffer good("a,b\nc,d\ne,f\n");
    io::buffer bad("a,b\nc,d,e\n");
    println("{}", async::run(count_records(good)));
    println("{}", async::run(count_records(bad)));
}
```

Output:

```text
3
-1
```

## See also

- [row](../csv-row/README.md): a record read
- [writer](../csv-writer/README.md): records into a stream
- [options](../csv-options.md): the separator and Go's other settings
- [family::token_reader](../family/token_reader.md): the family it declares
- [sgcl::encoding::csv](../csv/README.md)
