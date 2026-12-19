[sgcl](../../README.md) › [io](../README.md) › [family](README.md)

# sgcl::io::family::writer

```cpp
#include <sgcl/io/family.h>   // or <sgcl/io.h>

namespace sgcl::io::family {
    struct writer;  // write(span<const byte>) -> expected<size_t, error>, or
                    // async_write(slice<const byte>) -> task<…>, at least one; a callable of
                    // either shape through family_traits, one returning void writes all of it
}
```

The family of the streams that are written: whatever has `write(span<const byte>)`, which writes all of it or fails
with an error that says how far it got, as Go's `Write` does, or `async_write(slice<const byte>)`, which returns a
task of the same, and declares the family in one line. A write on the calling thread keeps nothing of the bytes it is
given once it returns, so any contiguous bytes take it — an array on the stack, a `std::vector`, a `vector<byte>`, a
slice, a `crypto::secret_bytes` written from where it lies; a task may outlive the frame that started it, so it is
given a slice, which holds its owner until the task ends. Its members are every writer of the library — a
[file](../file/README.md), a [buffer](../buffer/README.md), a [buffered_writer](../buffered_writer/README.md), the
standard streams, a [net::connection](../../net/connection/README.md), the writers of compress, the encoders of
encoding, the log files of slog — every class of the program that declares it, and a callable that takes the bytes,
which the library declares for it. It is Go's `io.Writer`; `std` has only the `std::ostream` hierarchy.

A writer is written in one of two forms ([the families of io](README.md)): the full class, by name (`w.write(b)`,
`w.write("text")`), or the value [io::writer](../writer/README.md), which holds any member where a stream must be
kept and makes the half the class lacks. The family is dynamic: every operation is called per buffer, record or
message, never per element, and a member may be the program's or kept past the call by code that does not know its
type.

## Contract

What a function over `req::declares<io::family::writer> auto&` may call.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `write(b)` | `expected<size_t, error> write(span<const byte> b)`; anything convertible to that result; `const` on a handle | all of `b` written, `b.size()`; or the error, which carries how many bytes went before it in its `count()` where the stream knows; nothing of `b` kept once it returns | one of the two: written on the calling thread | the stream's |
| `async_write(b)` | `async::task<expected<size_t, error>> async_write(slice<const byte> b)`, exactly that task type (a `const slice<const byte>&` is taken too) | the same, as a task; `b`, and its owner with it, held until the task ends | one of the two: written by a task | the stream's |

At least one of the two is the class's own; the value makes the other. The contract asks for no `noexcept`.

## Implications

`writer` implies nothing: a writer need not close (`io::stdout`, `io::discard` do not), and a closer need not write.
It is implied by [compress::family::stream_writer](../../compress/family/stream_writer.md): a writer of a compressed
stream that lists that tag is a writer of io, and a closer, by it.

## Provider

[mixin::writer\<D\>](../mixin/writer/README.md) gives a class with `write` the forms of `write` by name — a text (a
string, a text slice, a literal, a C string, a `std::string_view`), one byte, each with its `async_` form — and
`copy_from`, `async_copy_from`. A class that defines `write` hides them and brings them back with
`using mixin::writer<D>::write;` and `using mixin::writer<D>::async_write;`. The provider looks at no other
family.

## Value

[io::writer](../writer/README.md): made from a handle of the library, a `tracked_ptr`, a temporary, a callable, the
process's streams; never from an lvalue of a plain object. It is itself a member of the family, and so is
[io::stream](../stream/README.md).

What the value makes of the half a class lacks has a cost of its own. A `write` of a class with `async_write` alone
copies the bytes into a managed block of their size (8 KB, 32 KB, or a block of their own size past that, never cut,
so that a writer of messages sends one message), spawns `async_write` on it and waits for it on the calling thread:
one block and one copy a call. An `async_write` of a class with `write` alone runs the write on the
[blocking pool](../../async/spawn_blocking.md), from the slice, which its owner keeps alive. A
[buffered_writer](../buffered_writer/README.md)'s `write` copies into its block in the caller when the bytes fit.

A lambda or a function object that takes a `span<const byte>` and returns the bytes written or nothing — then it
wrote all of it and cannot fail — or takes a `slice<const byte>` and returns a task of them, is a member through the
library's specialization of `sgcl::family_traits`. A class with a `read`, `write`, `async_read` or `async_write` of
any shape is never taken for a callable.

## The form of a function

- A function over any writer by name takes the full class, `req::declares<io::family::writer> auto& w`, and
  calls `w.write(b)`: [io::write](../write.md) does, with no value made for a write of a few nanoseconds.
- A function that keeps the stream, or whose body is compiled once in the library, takes the value:
  `const io::writer&` on a thread, `io::writer` by value in a task ([copy](../copy.md),
  [buffered_writer](../buffered_writer/README.md)'s constructor).
- A test checks membership with `static_assert(req::declares<T, io::family::writer>)`, and its negation for a
  type outside the family: a class with `write` and no line, `io::reader`, a callable over `span<byte>` that
  returns a count (a reader alone: a `span<const byte>` does not convert to it — but one over
  `span<const byte>` returning a count is a reader and a writer both, and one returning `void` a writer alone).

## A class of the program

A class joins by the line, `using families = sgcl::families<io::family::writer>;`, and one method:
`write(span<const byte>)` of the contract's shape, or `async_write(slice<const byte>)` alone for a stream written
only by a task; `async_write` beside `write` where it can wait without a thread. It derives
[mixin::writer](../mixin/writer/README.md) where it wants the text forms by name. A type the program cannot change
joins through one specialization of `sgcl::family_traits<T>`, with the adapters `write(T&, span<const byte>)` and
`async_write(T&, const slice<const byte>&)`.

## Satisfied by

- io: [file](../file/README.md), [buffer](../buffer/README.md), [buffered_writer](../buffered_writer/README.md),
  [pty](../pty/README.md), [serial_port](../serial_port/README.md), [standard_stream](../standard_stream/README.md),
  [multi_writer](../multi_writer/README.md), [discard_writer](../discard_writer/README.md),
  [writer](../writer/README.md), [stream](../stream/README.md): both halves;
- [net::connection](../../net/connection/README.md), [net::http::response_writer](../../net/http/response_writer/README.md),
  [net::sftp::file](../../net/sftp/file/README.md), the writers of [compress](../../compress/README.md) (by their
  family's implication, and [tar::writer](../../compress/tar-writer/README.md) by its own line), the encoders of [encoding](../../encoding/README.md), [crypto::age::writer](../../crypto/age-writer/README.md),
  [slog::rotating_file](../../slog/rotating_file/README.md), [slog::audit_file](../../slog/audit_file/README.md);
- a class with the line and `write` or `async_write` of the contract's shape; a callable of that shape.

Not by a class with `write` and no line, by `io::reader`, by `io::fs_file` (written at positions, not a writer).

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

// A writer of the program's: the line and write; it counts what it is given
struct counter {
    using families = sgcl::families<io::family::writer>;

    size_t total = 0;

    expected<size_t, io::error> write(span<const byte> b) {
        total += b.size();
        return b.size();
    }
};

// Any writer by name: the full class, its write called directly
void stamp(req::declares<io::family::writer> auto& w) {
    io::write(w, "stamp\n");
}

int main() {
    counter c;
    stamp(c);
    stamp(io::stdout);
    println("{}", c.total);

    // a lambda that takes the bytes and returns nothing writes all of it: a writer by its shape
    io::buffer kept;
    io::writer sink([&](span<const byte> b) { kept.write(b); });
    io::copy(sink, io::buffer("to the lambda"));
    println("{}", kept.text());

    println("{} {} {}", req::declares<counter, io::family::writer>,
            req::declares<io::discard_writer, io::family::writer>,
            req::declares<io::reader, io::family::writer>);
}
```

Output:

```text
stamp
6
to the lambda
true true false
```

## See also

- [The families of io](README.md)
- [mixin::writer](../mixin/writer/README.md): the forms of `write` over `write`
- [reader](reader.md): the other direction; [closer](closer.md): what a writer that holds a resource has besides
- [io::writer](../writer/README.md): any writer held as a value, both halves made
- [write](../write.md): the function over any writer, by name or as the value
- [req::declares](../../core/req/declares.md)
