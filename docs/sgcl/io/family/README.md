[sgcl](../../README.md) › [io](../README.md) › family

# sgcl::io::family

```cpp
#include <sgcl/io/family.h>   // namespace sgcl::io::family; or <sgcl/io.h>

namespace sgcl::io {
    enum class seek_from { begin, current, end };

    namespace family {
        struct reader;        // read(span<byte>) or async_read(slice<byte>), at least one
        struct writer;        // write(span<const byte>) or async_write(slice<const byte>), at least one
        struct closer;        // close()
        struct seeker;        // seek(offset, from) and stream_size()
        struct reader_at;     // read_at(buffer, offset) and stream_size()
        struct writer_at;     // write_at(data, offset)
        struct file_status;   // the field type: regular, directory, symlink
        struct file_system;   // stat, read_dir and read_file of a name
    }
}
```

The families of io say what the module takes as a stream, as a file read at positions, as a status of a file
or as a file system: a **family** is a declaration and a contract, never a base class
([the families of core](../../core/family/README.md)). Its tag is an empty type in `sgcl::io::family`, and a class
says which families it belongs to in one line in its body:

`using families = sgcl::families<io::family::reader, io::family::closer>;`

Each tag carries its contract, the members the family requires of the full class — a reader has `read(span<byte>)`,
which returns the bytes read, 0 at the end of the stream, or `async_read(slice<byte>)`, which returns a task; a
writer `write(span<const byte>)`, which writes all of it or fails with an error that says how far it got, or
`async_write(slice<const byte>)`; a closer `close()`; a seeker `seek(offset, from)` and `stream_size()`; a file read
at positions `read_at(buffer, offset)` and `stream_size()`, written at positions `write_at(data, offset)` — and a
function that takes any member asks for the declaration and the contract together,
[req::declares](../../core/req/declares.md). Membership is nominal: a class with `read` and no line is not a reader,
and one that lists a family without its members is refused where it is passed, the error saying that the family's
contract is not met. No family of io implies another: a closer need not read, a file read at positions need not seek.
Two families of compress imply io's: a reader of a compressed stream is a `reader` and a `closer`, a writer a `writer`
and a `closer`.

What a function does with the declaration is one of two things ([the mixins](../mixin/README.md)). The
**static form** takes the full class, `req::declares<io::family::reader> auto& r`, and calls the contract's and
the provider's members by name, `r.read(b)`, `r.read_all()`: the class's own method is the one that runs, and
nothing is made at the call. The **value** is the dynamic form, Go's interface value: every stream the module
keeps past a call is held as an [io::reader](../reader/README.md) or an [io::writer](../writer/README.md), both
halves and a closer as an [io::stream](../stream/README.md), a file read at positions that knows its size as an
[io::random_source](../random_source/README.md), a file system as an [io::fs](../fs/README.md) — three words, the
object held by its owner, the operations called through a table of the object's type. The families `closer`,
`seeker`, `reader_at`, `writer_at` and `file_status` have no value of their own: no function of the library takes
"any closer" as a value, and what the conjunctions carry covers the uses; a value for any of them may come later
with no change to its members.

A **provider**, `mixin::<name><D>` ([the mixins of io](../mixin/README.md)), is where a family's shared code
lives: [mixin::reader](../mixin/reader/README.md) gives a class with `read` the rest of what a reader does,
[mixin::writer](../mixin/writer/README.md) the forms of `write` and `copy_from`, [mixin::seeker](../mixin/seeker/README.md)
`tell`, `stream_size` and `rewind` over `seek`, [mixin::file_status](../mixin/file_status/README.md) the questions
of a file's type. A class derives the providers it wants and keeps the line that declares its families; a
provider declares nothing. `closer`, `reader_at`, `writer_at` and `file_system` have no provider: their members
share the shape of a call and not a body.

## The rules

- **One line declares.** A class lists every family of io it belongs to in its own `using families =
  sgcl::families<…>;`, after its first `public:`, and has the contract's members under the contract's names. The
  line is an alias, not a base: it adds no subobject, changes no size and no layout, and costs nothing at run
  time.
- **The caller's memory, or a slice.** A primitive that works on the calling thread — `read`, `read_full`,
  `read_at`, `write`, `write_at` — takes the caller's memory as a span, `span<byte>` or `span<const byte>`, and
  keeps nothing of it once it returns: any contiguous bytes take it, an array on the stack, a `std::vector`, a
  `vector<byte>`, a slice, a `crypto::secret_bytes`. Its form for a task — `async_read`, `async_read_full`,
  `async_read_at`, `async_write`, `async_write_at` — may outlive the frame that started it, so it takes a slice by
  value, which holds its owner until the task ends. A class of the program joins with one method: `read(span<byte>)`
  or `async_read(slice<byte>)` for a reader, `write(span<const byte>)` or `async_write(slice<const byte>)` for a
  writer; the value makes the other half, a call on the calling thread of a class with only the task's form through
  one managed block of the buffer's size and one copy a call ([family::reader](reader.md#value),
  [family::writer](writer.md#value)).
- **A callable is a member by its shape.** A lambda or a function object that takes a `span<byte>` and returns
  the bytes read (an `expected<size_t, io::error>`, or a plain `size_t` for a stream that does not fail), or takes
  a `slice<byte>` and returns a task of them, is a reader; one that takes a `span<const byte>` and returns the bytes
  written or nothing (then it wrote all of it), or takes a `slice<const byte>` and returns a task of them, is a
  writer; both where both apply, a generic lambda or one over `span<const byte>` that returns a count, which a
  `span<byte>` converts to. The library's one specialization of
  `sgcl::family_traits` for callables declares them and calls them through its adapters; a class with a `read`,
  `write`, `async_read` or `async_write` of any shape is never taken for a callable, so its `operator()`, if any,
  is not asked.
- **A type the program cannot change** joins through one specialization of `sgcl::family_traits<T>`, the only
  place that knows the vendor's spelling: its `families` line, and static adapters `read(T&, span<byte>)`,
  `async_read(T&, const slice<byte>&)`, `write(T&, span<const byte>)`, `async_write(T&, const slice<const byte>&)`
  under the contract's names, which the value's table calls.
- **The static form.** A function over any member takes the full class:
  `req::declares<io::family::reader> auto& r` where it calls a primitive, which changes a plain stream (a handle's
  primitives are `const`, so a `const` handle passes a `const` parameter too);
  `const req::declares<io::family::file_status> auto&` and
  `const req::declares<io::family::file_system> auto&` for the families whose contracts are `const`. A function
  that needs two families of one object takes their conjunction,
  `requires req::declares<S, io::family::reader_at> && req::declares<S, io::family::seeker>`, or the value whose
  constructor asks for both.
- **The value.** A function that keeps a stream, or that is compiled once in the library, takes the value:
  `const io::reader&`, `const io::writer&` on a thread, `io::reader`, `io::writer` by value in a task. A member of
  the family converts to it at the call — a handle of the library, a `tracked_ptr`, a temporary, a callable, the
  process's streams `io::stdin`, `io::stdout`, `io::stderr` and `io::discard` — and an lvalue of a plain object
  does not: a program's stream is made with `make_tracked` and passed as a `tracked_ptr`
  ([io::reader](../reader/README.md)).
- **A test** checks membership with `static_assert(req::declares<T, io::family::reader>)`, and its negation for
  a type outside the family: a class with the methods and no line, a class with the line and a member missing.

## Families

The tags of io, each with its page: the contract as a table, the provider, the value, the members, and the form a
function and a test take.

| Family | Header | Description |
|---|---|---|
| [closer](closer.md) | `family.h` | a stream that closes: `close()`, and `async_close()` where it closes for a task; closed through `io::reader`, `io::writer` and `io::stream` |
| [file_status](file_status.md) | `family.h` | what a stat says about a file, the field `type` with `regular`, `directory` and `symlink`: `file_info`, `net::sftp::file_info`; the provider `mixin::file_status` |
| [file_system](file_system.md) | `family.h` | a file system: `stat`, `read_dir` and `read_file` of a valid name; what `io::fs` holds |
| [reader](reader.md) | `family.h` | a stream read: `read(span<byte>)`, or `async_read(slice<byte>)` for a task, at least one; a callable of that shape; the provider `mixin::reader`, the value `io::reader` |
| [reader_at](reader_at.md) | `family.h` | a file read at a position the call gives, `read_at(buffer, offset)`, that knows its size, `stream_size()`; with `seeker` the value `io::random_source` |
| [seeker](seeker.md) | `family.h` | a stream with a position: `seek(offset, from)` and `stream_size()`; the provider `mixin::seeker` |
| [writer](writer.md) | `family.h` | a stream written: `write(span<const byte>)`, or `async_write(slice<const byte>)` for a task, at least one; a callable of that shape; the provider `mixin::writer`, the value `io::writer` |
| [writer_at](writer_at.md) | `family.h` | a file written at a position the call gives, `write_at(data, offset)` |

## What each class declares

| Class | Declares |
|---|---|
| [buffer](../buffer/README.md) | `reader`, `seeker`, `writer` |
| [buffered_reader](../buffered_reader/README.md) | `closer`, `reader` |
| [buffered_writer](../buffered_writer/README.md) | `closer`, `writer` |
| [discard_writer](../discard_writer/README.md) | `writer` |
| [file](../file/README.md) | `closer`, `reader`, `reader_at`, `seeker`, `writer`, `writer_at` |
| [file_info](../file_info/README.md) | `file_status` |
| [follower](../follower/README.md) | `reader` (its `close()` returns nothing: not a closer) |
| [fs](../fs/README.md) | `file_system` |
| [fs_file](../fs_file/README.md) | `closer`, `reader_at`, `writer_at` |
| [limit_reader](../limit_reader/README.md), [multi_reader](../multi_reader/README.md), [tee_reader](../tee_reader/README.md), [transform_reader](../transform_reader/README.md) | `reader` |
| [multi_writer](../multi_writer/README.md) | `writer` |
| [pty](../pty/README.md), [serial_port](../serial_port/README.md) | `closer`, `reader`, `writer` |
| [random_source](../random_source/README.md) | `reader_at`, `seeker` |
| [reader](../reader/README.md) | `reader`, `closer` |
| [standard_stream](../standard_stream/README.md) | `reader`, `writer` |
| [stream](../stream/README.md) | `reader`, `writer`, `closer` |
| [writer](../writer/README.md) | `writer`, `closer` |

Outside io: [net::connection](../../net/connection/README.md) declares `closer`, `reader` and `writer`;
[net::sftp::file](../../net/sftp/file/README.md) all six of a file;
[net::sftp::file_info](../../net/sftp/file_info/README.md) `file_status`;
[net::http::response_writer](../../net/http/response_writer/README.md) `writer`; the readers of
[compress](../../compress/README.md) and the decoders of [encoding](../../encoding/README.md) `reader` (compress's
with `closer`, by the implication of [compress::family::stream_reader](../../compress/family/stream_reader.md), tar's
by its own line); [crypto::age::reader](../../crypto/age-reader/README.md) `closer` and `reader`; the writers of
compress, the encoders of encoding and [crypto::age::writer](../../crypto/age-writer/README.md) `closer` and `writer`
(compress's by [compress::family::stream_writer](../../compress/family/stream_writer.md)), tar's writer `writer`
alone, by its own line; [slog::rotating_file](../../slog/rotating_file/README.md) and
[slog::audit_file](../../slog/audit_file/README.md) `closer` and `writer`.

## See also

- [req::declares](../../core/req/declares.md): the concept that asks for a family
- [the families of core](../../core/family/README.md): the model, `families` and `family_traits`
- [the mixins of io](../mixin/README.md): the providers
- [reader](../reader/README.md), [writer](../writer/README.md), [stream](../stream/README.md),
  [random_source](../random_source/README.md), [fs](../fs/README.md): the values
- [seek_from](../seek_from.md): where a seek counts from
- `tests/io/families.cpp`, `tests/io/families_values.cpp`
