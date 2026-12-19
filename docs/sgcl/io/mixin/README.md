[sgcl](../../README.md) › [io](../README.md) › mixin

# sgcl::io::mixin

```cpp
#include <sgcl/io/mixin/file_status.h>   // namespace sgcl::io::mixin; or <sgcl/io.h>
#include <sgcl/io/mixin/reader.h>        // namespace sgcl::io::mixin; or <sgcl/io.h>
#include <sgcl/io/mixin/seeker.h>        // namespace sgcl::io::mixin; or <sgcl/io.h>
#include <sgcl/io/mixin/writer.h>        // namespace sgcl::io::mixin; or <sgcl/io.h>
```

A stream has one primitive, `read`, `write` or `seek` ([the families of io](../family/README.md)); everything else
a stream does is built on it once, as the functions of io ([read_full](../read_full.md), [read_all](../read_all.md),
[read_all_text](../read_all_text.md), [write](../write.md), [copy](../copy.md)) over any stream held as a value. A
**mixin** of io is a **provider**: a base class the stream names itself as the argument of
(`class file : public mixin::reader<file>, public mixin::seeker<file>, public mixin::writer<file>`), which gives
the same as members of the class, so that `f.read_all()` is `io::read_all(f)` and `out.write("text")` is
`io::write(out, "text")`. It is the pattern of the [mixins of core](../../core/mixin/README.md): a flat CRTP base,
no virtual method, no state, its default constructor public and its copy constructor and assignment protected so
that nothing takes it by value.

A provider declares nothing: the class lists its families in its own line,
`using families = sgcl::families<io::family::reader, io::family::closer>;`, and that line, with the contract, is
what a function asks for ([req::declares](../../core/req/declares.md)). A class of the program that declares the family is a
stream without any provider, and every function and value of io takes it; the provider is for the class that wants
the members by name. The families whose members share the shape of a call and not a body —
[closer](../family/closer.md), [reader_at](../family/reader_at.md), [writer_at](../family/writer_at.md),
[file_system](../family/file_system.md) — have no provider: membership is the line alone.

[reader](reader/README.md) and [writer](writer/README.md) are thin: each member is a forward to the body compiled once
in the library over a value of the class — an [io::reader](../reader/README.md) or an [io::writer](../writer/README.md)
made of it for the call. For a handle of the library (`io::file`, `net::connection`) that is the public binding,
its state bound; for a plain class (`limit_reader`, a decoder of encoding, a class of the program's) the object is
bound for the duration of its own member's call through a private path of the value, never a public one, since the
caller of a member function keeps the object alive for that call. The `async_` forms of a plain class hold the
object by reference in the task's frame, as any member coroutine of a plain object does: the caller keeps it alive
until the task is done, which a `co_await` in the same statement does by itself. [seeker](seeker/README.md) works
over the class's `seek` alone, and [file_status](file_status/README.md) over the field `type` of a struct of a
stat.

## The rules

- A provider is a base of the class it names, `D`, and calls `D`'s primitive by name: `read(span<byte>)` or
  `async_read(slice<byte>)` for [reader](reader/README.md), `write(span<const byte>)` for [writer](writer/README.md)
  (its `async_` forms over `async_write(slice<const byte>)` too), `seek(int64_t, seek_from)` for
  [seeker](seeker/README.md). The class declares the family itself; the provider adds no line, no subobject and no
  state.
- Each member of [reader](reader/README.md), [writer](writer/README.md) and [seeker](seeker/README.md) comes in
  two forms, and takes the constness of the class's primitive: the `const` form exists on a handle (its primitives
  are `const`: they move the state, not the handle) and on a class whose `read` (`write`, `seek`) is `const`; the
  non-`const` form on every mutable object. So a `const` handle (`const io::file&`, `const net::connection&`) has every form, a `const`
  plain stream whose `read` is not `const` (a `const limit_reader`, a `const standard_stream`) has none, and a
  class whose own `write` is not `const` never ties with the provider's `const` form on a mutable object. The
  `async_` forms follow the same rule, over `async_read` (`async_write`).
- A class that defines `write` hides the provider's overloads of the name, as C++ hides a base's name, and brings
  them back with using-declarations, as every writer of the library does:
  `using mixin::writer<D>::write;` and `using mixin::writer<D>::async_write;`. A class of your own that does not
  derive the provider writes text through [io::write(w, text)](../write.md).
- A class whose own answer is better hides the provider's with a member of the same name, and the value's table
  calls the class's own too: `io::file`'s `stream_size()` by `fstat` hides `mixin::seeker`'s three seeks, a
  `net::connection`'s `read_all` serves its line buffer first. A member the class declares itself — an overload
  set or a template in it counts — is its own; the provider's inherited forwarder is not.
- A member of `reader` and `writer` is not declared noexcept, as the function of io it forwards to is not (the
  class behind a value may throw); the `async_` forms are noexcept coroutines, whose body's exceptions are the
  task's, rethrown by its `co_await`. A member of `seeker` is noexcept when `D`'s `seek` is.

## Mixins

| Mixin | Header | Description |
|---|---|---|
| [file_status](file_status/README.md) | `sgcl/io/mixin/file_status.h` | the questions of a stat's type over the field `type`: `is_regular`, `is_directory`, `is_symlink`; the provider of `family::file_status` |
| [reader](reader/README.md) | `sgcl/io/mixin/reader.h` | the rest of a reader by name: `read_full`, `read_all`, `read_all_text`, `copy_to`, each with its `async_` form, over a value of the class; the provider of [family::reader](../family/reader.md) |
| [seeker](seeker/README.md) | `sgcl/io/mixin/seeker.h` | the rest of a seeker over `seek`: `tell`, `stream_size`, `rewind`; the provider of [family::seeker](../family/seeker.md) |
| [writer](writer/README.md) | `sgcl/io/mixin/writer.h` | the rest of a writer by name: `write` of text or a byte, `copy_from`, each with its `async_` form; the provider of [family::writer](../family/writer.md) |

## Who derives what

| Class | Mixin | What it gives the class |
|---|---|---|
| [buffer](../buffer/README.md) | [reader](reader/README.md), [writer](writer/README.md), [seeker](seeker/README.md) | `read_full`, `read_all`, `read_all_text`, `copy_to`; `write` of text or a byte, `copy_from` (each with its `async_` form); `tell`, `stream_size`, `rewind` |
| [buffered_reader](../buffered_reader/README.md) | [reader](reader/README.md) | `read_all`, `read_all_text`, `copy_to`, each with its `async_` form, and `async_read_full` (`read_full` its own) |
| [buffered_writer](../buffered_writer/README.md) | [writer](writer/README.md) | `write` of text or a byte, `copy_from`, each with its `async_` form |
| [discard_writer](../discard_writer/README.md) | [writer](writer/README.md) | `write` of text or a byte, `copy_from`, each with its `async_` form |
| [file](../file/README.md) | [reader](reader/README.md), [writer](writer/README.md), [seeker](seeker/README.md) | `read_full`, `read_all`, `read_all_text`, `copy_to`; `write` of text or a byte, `copy_from` (each with its `async_` form); `tell`, `stream_size`, `rewind` (`stream_size` its own) |
| [follower](../follower/README.md) | [reader](reader/README.md) | `read_full`, `read_all`, `read_all_text`, `copy_to`, each with its `async_` form |
| [limit_reader](../limit_reader/README.md) | [reader](reader/README.md) | `read_full`, `read_all`, `read_all_text`, `copy_to`, each with its `async_` form |
| [multi_reader](../multi_reader/README.md) | [reader](reader/README.md) | `read_full`, `read_all`, `read_all_text`, `copy_to`, each with its `async_` form |
| [multi_writer](../multi_writer/README.md) | [writer](writer/README.md) | `write` of text or a byte, `copy_from`, each with its `async_` form |
| [pty](../pty/README.md) | [reader](reader/README.md), [writer](writer/README.md) | `read_full`, `read_all`, `read_all_text`, `copy_to`; `write` of text or a byte, `copy_from`, each with its `async_` form |
| [serial_port](../serial_port/README.md) | [reader](reader/README.md), [writer](writer/README.md) | `read_full`, `read_all`, `read_all_text`, `copy_to`; `write` of text or a byte, `copy_from`, each with its `async_` form |
| [standard_stream](../standard_stream/README.md) | [reader](reader/README.md), [writer](writer/README.md) | `read_full`, `read_all`, `read_all_text`, `copy_to`; `write` of text or a byte, `copy_from`, each with its `async_` form |
| [tee_reader](../tee_reader/README.md) | [reader](reader/README.md) | `read_full`, `read_all`, `read_all_text`, `copy_to`, each with its `async_` form |
| [transform_reader](../transform_reader/README.md) | [reader](reader/README.md) | `read_full`, `read_all`, `read_all_text`, `copy_to`, each with its `async_` form |

[fs_file](../fs_file/README.md) derives none: it declares `closer`, `reader_at` and `writer_at`, whose operations
are its own. The values [reader](../reader/README.md), [writer](../writer/README.md), [stream](../stream/README.md)
and [random_source](../random_source/README.md) derive no provider: the same operations are their own members,
compiled once in the library. Outside io, the readers and writers of `compress` and the encoders and decoders of
`encoding` derive reader and writer; [net::connection](../../net/connection/README.md) derives reader and writer
(its own `read_full`, `read_all`, `read_all_text`, `copy_to` and `write` hide the providers', `copy_from` is the
provider's), [net::http::response_writer](../../net/http/response_writer/README.md) writer (its own `write`, the
provider's `copy_from`), [net::sftp::file](../../net/sftp/file/README.md) reader, seeker and writer, and slog's
[rotating_file](../../slog/rotating_file/README.md) and [audit_file](../../slog/audit_file/README.md) writer.

## See also

- [the families of io](../family/README.md): the declarations and the contracts
- [the mixins of core](../../core/mixin/README.md): the same pattern for containers
- [io](../README.md)
- `tests/io/families.cpp`, `tests/io/families_values.cpp`: the families, the providers and the values, checked
