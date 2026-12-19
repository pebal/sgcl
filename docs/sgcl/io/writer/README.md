[sgcl](../../README.md) › [io](../README.md)

# sgcl::io::writer

```cpp
#include <sgcl/io/writer.h>   // or <sgcl/io/stream.h>, <sgcl/io.h>

namespace sgcl::io {
    class writer {
    public:
        using families = sgcl::families<family::writer, family::closer>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::io::writer` is any writer, held as a value: whatever declares [family::writer](../family/writer.md) and
meets its contract — a handle of the library (a [file](../file/README.md), a [buffer](../buffer/README.md), a
[buffered_writer](../buffered_writer/README.md), a [net::connection](../../net/connection/README.md)), a standard
stream, a stream of the program's, a lambda that takes the bytes — kept where a stream must be kept: the output of
an encoder, the destination of a log, the standard output of a child process. It is the counterpart of
[reader](../reader/README.md), three words: a `tracked_ptr` of the object that keeps the stream, a pointer to the
stream and a pointer to a table of its type's operations, made once per type. That is Go's `io.Writer` interface
value, with `close` as Go's `io.WriteCloser` has it. The standard library has no counterpart: a `std::ostream` is
a class of a hierarchy over a virtual `std::streambuf`, where the stream here declares nothing virtual and derives
from nothing ([the families of io](../family/README.md)).

What the writer keeps depends on how the stream is given, as for a reader ([the constructor](writer.md)): a handle
of the library binds its state, so the handle may go first; a `tracked_ptr` or a `root_ptr` is held (a
`tracked_ptr<const T>` binds only a handle or a class whose primitives are const); a `unique_ptr` from `make_tracked` given as a temporary is taken over; a temporary or a callable is copied into a
managed object of its own; `io::stdout`, `io::stderr` and `io::discard`, the streams the library keeps for the
life of the process, bind with no owner. An lvalue of any other object does not bind, a compile error: a program's
stream is made with `make_tracked` and passed as a `tracked_ptr`, or given as a temporary.

The half a stream lacks is made from the other, and only here: [write](write.md) of a stream that has only
`async_write` copies the caller's bytes into a managed block of their size and waits for its task on the calling
thread, `async_write` of a stream that has only `write` runs it on the
[blocking pool](../../async/spawn_blocking.md). [has_write](has_write.md) and [has_async_write](has_async_write.md)
tell which halves are the stream's own. A write writes all of the data or fails, as Go's `Write` does; a callable
that returns nothing is a writer that does not fail. The forms of [write](write.md) are the forms of
[io::write](../write.md) — bytes, a text, one byte — and [copy_from](copy_from.md) is [io::copy](../copy.md) into
this stream, members of the value compiled once in the library; where the class declares a `read_from` of its own (a
connection sends a file by `sendfile`), the copy calls it.

## Rules

- Made from a handle of the library (its state bound, never the handle object), a `tracked_ptr` or a `root_ptr`, a
  `unique_ptr` from `make_tracked` given as a temporary, a temporary or a callable (copied into a managed object of
  its own), or a type through `sgcl::family_traits` ([the constructor](writer.md)). An lvalue of a plain object does
  not bind, a compile error: a program's stream is made with `make_tracked` and passed as a `tracked_ptr`, or given
  as a temporary.
- A copy is the same stream: the three words copied, the stream shared; [==](operator_cmp.md) compares the
  streams, not their bytes. A move is a copy. It is not a handle, so no `atomic<io::writer>` exists: a writer
  shared atomically is held in a managed object behind `atomic<tracked_ptr<…>>`.
- An empty writer — default-constructed, or made of a null pointer, an empty `unique_ptr`, an empty handle or an
  empty [stream](../stream/README.md) — holds no stream (`!w`): only [operator bool](operator_bool.md) and
  [==](operator_cmp.md) may be called on it. Every other operation, [close](close.md) and the observers included,
  throws `std::logic_error` at the call, an async form before its task is made.
- One thread or task at a time on one stream, as with the stream itself.
- An async write that runs on the blocking pool (the async half made of a stream's `write`) writes from the slice
  where it lies, with no copy. The pool's thread may outlive the frame of a task let go of, and the slice holds its
  owner (a `string`, a `vector`, a `buffer`, any type of the library), so the data lives as long.
- A stream's destructor runs on the collector's thread, after the sweep that finds the object dead: a stream that
  holds a descriptor is closed by [close](close.md) when done, which releases it now and reports the error a
  deferred close cannot.
- The value's own destructor zeroes the pointer to the stream with a volatile store, so that a dead slot on a
  stack or in a frame the collector still reads keeps nothing alive; the value is not trivially destructible.
- It may be a field, a capture, a coroutine parameter or sent to another thread, because its owner holds the
  object; a cycle through it is collected.
- Errors are values, `expected<T, error>` ([error](../error/README.md)).

## How it works

Every operation is an indirect call through the table, to the class's own method — about 2 ns, noise per buffer,
which is why no operation of a value is called per element. A binding of a handle copies its `tracked_ptr`: one
barrier store, no allocation; of a temporary or a callable, one managed object, which holds the copy and is the
owner; of a process-lifetime stream, two words. The text forms of `write` convert the text to its bytes where it lies
and call the stream's write; the `async_` forms keep the text for the task's life, a text of the library by its
owner, any other copied on entry. A class of the program's joins with one method, `write(span<const byte>)` or
`async_write(slice<const byte>)`, and the value makes the other; a synchronous write to a class with only
`async_write` costs one managed block of the data's size (8 KB, 32 KB, or a block of its own size past that, never
cut) and one copy a call, besides its task ([write](write.md#how-it-works)), so a class that is written mostly
outside tasks gives `write` of its own.

The test for an empty writer is one comparison of the table's word with null, on the word the indirect call loads
anyway; the throw is a call out of line, which a writer that holds a stream never makes. Measured on a
[write](write.md) of a 24-byte text into a buffer through a writer, it is not slower for the test.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](writer.md) | constructs the writer, empty or holding a stream |
| `(destructor)` | zeroes the pointer to the stream; the stream is not closed |
| `operator=` | copies or moves the three words of another writer |

#### Operations

| Function | Description |
|---|---|
| [write, async_write](write.md) | writes bytes, a text or one byte to the stream |
| [close, async_close](close.md) | closes the stream, when it has a close |

#### Derived operations

| Function | Description |
|---|---|
| [copy_from, async_copy_from](copy_from.md) | everything from a reader to its end, written here |

#### Observers

| Function | Description |
|---|---|
| [has_write](has_write.md) | checks whether `write` is the stream's own |
| [has_async_write](has_async_write.md) | checks whether `async_write` is the stream's own |
| [has_close](has_close.md) | checks whether the stream has a close |
| [fd](fd.md) | the descriptor under the stream, -1 for none |
| [operator bool](operator_bool.md) | checks whether the writer holds a stream |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | checks whether two writers hold the same stream |

## Complexity

A copy: three words. A call: one indirect call through the table, to the stream's own method.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

// A log whose destination is chosen when it is made: any stream
struct Log {
    io::writer out;

    void line(const string& text) {
        out.write(text);
        out.write(byte('\n'));
    }
};

int main() {
    io::buffer kept;
    Log to_memory{kept};
    Log to_terminal{io::stdout};

    size_t counted = 0;
    Log to_counter{[&](span<const byte> data) { counted += data.size(); }};  // cannot fail

    to_memory.line("started");
    to_terminal.line("started");
    to_counter.line("started");
    println("{} bytes kept, {} counted", kept.size(), counted);
}
```

Output:

```text
started
8 bytes kept, 8 counted
```

## See also

- [reader](../reader/README.md): any reader, as a value; [stream](../stream/README.md): both halves and a closer
- [family::writer](../family/writer.md), [family::closer](../family/closer.md): what a stream is
- [mixin::writer](../mixin/writer/README.md): the same forms by name on a class
- [buffered_writer](../buffered_writer/README.md): a block in front of any writer
- [multi_writer](../multi_writer/README.md), [discard_writer](../discard_writer/README.md): writers of the module
