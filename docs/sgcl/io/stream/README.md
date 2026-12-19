[sgcl](../../README.md) › [io](../README.md)

# sgcl::io::stream

```cpp
#include <sgcl/io/stream.h>   // or <sgcl/io.h>

namespace sgcl::io {
    class stream {
    public:
        using families = sgcl::families<family::reader, family::writer, family::closer>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::io::stream` is a stream that is read, written and closed, held as one value: the conjunction of the three
families [reader](../family/reader.md), [writer](../family/writer.md) and [closer](../family/closer.md), made from
whatever declares all three and meets their contracts — a [file](../file/README.md), a [pty](../pty/README.md), a
[net::connection](../../net/connection/README.md), a [net::sftp::file](../../net/sftp/file/README.md), a
[serial_port](../serial_port/README.md) (a handle over a file: the file's state is bound), a stream of the program's
with the three in its line — and kept where a protocol's peer must be kept whatever it is: the transport of a client, the terminal of a session, a field
of a class. It is Go's `io.ReadWriteCloser` as an interface value, with the method table beside the pointer: three
words, a `tracked_ptr` of the object that keeps the stream, a pointer to the stream and a pointer to a table of its
type's operations, made once per type. Its two halves are values of their own, [as_reader](as_reader.md) and
[as_writer](as_reader.md), sharing the owner, and every operation of either half is here, through them. The
standard library has no counterpart: a `std::iostream` is a class of a hierarchy over a virtual `std::streambuf`,
where the stream here declares nothing virtual and derives from nothing.

What the value keeps depends on how the stream is given, as for an [io::reader](../reader/README.md). A handle of
the library binds its state, the object the copies of the handle share, so the handle may go first. A `tracked_ptr`
or a `root_ptr` is held (a `tracked_ptr<const T>` binds only a handle or a class whose primitives are const); a
`unique_ptr` from `make_tracked` given as a temporary is taken over; a temporary of a
class of the program's is copied into a managed object of its own. An lvalue of any other object does not bind, a
compile error: a program's stream is made with `make_tracked` and passed as a `tracked_ptr`, or given as a
temporary. A type that lacks one of the three families is refused the same way: an [io::buffer](../buffer/README.md)
has no `close`, `io::stdout` neither, so neither is a stream.

The half a class lacks is made here, as the reader and the writer make it: `read` of a class with only `async_read`
waits for its task on the calling thread, over a managed block of the buffer's size and one copy a call (the
[bounce](../reader/read.md#how-it-works)), `async_read` of one with only `read` runs it on the
[blocking pool](../../async/spawn_blocking.md), and the same for `write`; `async_close` of a class with only `close`
runs it on the pool. [has_read](has_read.md), [has_async_read](has_async_read.md), [has_write](has_write.md) and
[has_async_write](has_async_write.md) tell which halves are the class's own.

## Rules

- Made from a handle of the library (its state bound, never the handle object), a `tracked_ptr` or a `root_ptr`, a
  `unique_ptr` from `make_tracked` given as a temporary, or a temporary (copied into a managed object of its own)
  ([the constructor](stream.md)). An lvalue of a plain object does not bind, a compile error: a program's stream is
  made with `make_tracked` and passed as a `tracked_ptr`, or given as a temporary.
- A copy is the same stream: the three words copied, the stream shared; [==](operator_cmp.md) compares the
  streams, not their bytes. A move is a copy. It is not a handle, so no `atomic<io::stream>` exists: a stream
  shared atomically is held in a managed object behind `atomic<tracked_ptr<…>>`.
- An empty value — default-constructed, or made of a null pointer, an empty `unique_ptr` or an empty handle — holds
  no stream (`!s`): only [operator bool](operator_bool.md) and [==](operator_cmp.md) may be called on it, and it
  converts to an empty [reader](../reader/README.md) or [writer](../writer/README.md). Every other operation,
  [close](close.md), the observers and [as_reader, as_writer](as_reader.md) included, throws `std::logic_error` at
  the call, an async form before its task is made.
- One thread or task at a time per direction on one stream, as with the stream itself.
- The stream's destructor runs on the collector's thread, after the sweep that finds the object dead: a stream
  that holds a descriptor is closed by [close](close.md) when done, which releases it now and reports the error a
  deferred close cannot.
- The value's own destructor zeroes the pointer to the stream with a volatile store, so that a dead slot on a
  stack or in a frame the collector still reads keeps nothing alive; the value is not trivially destructible.
- It may be a field, a capture, a coroutine parameter or sent to another thread, because its owner holds the
  object; a cycle through it (the stream's object holds the value's holder) is collected.
- Errors are values, `expected<T, error>` ([error](../error/README.md)); the end of the stream is not an error, a
  read returns 0.

## How it works

Every operation is an indirect call through the table, to the class's own method — about 2 ns, noise per buffer,
which is why no operation of a value is called per element. A binding of a handle copies its `tracked_ptr`: one
barrier store, no allocation. A binding of a temporary or a callable makes one managed object, which holds the
copy and is the owner. [as_reader](as_reader.md) and [as_writer](as_reader.md) copy the owner (one barrier store)
and two words; the operations of a half go through that copy. The derived operations ([read_full](read_full.md),
[read_all](read_all.md), [read_all_text](read_all_text.md), [copy_to](copy_to.md), [copy_from](copy_from.md)) are
bodies compiled once in the library over the half's value, and the half's table takes the class's own method of the
name where the class declares one itself. Over a class with `async_read` alone they do not loop over the
[bounce](../reader/read.md#how-it-works) of each read: `read_all` and `read_all_text` run their form for a task once
and wait for it, `read_full` fills one block of up to 1 MB a part at a time
([io::read_full](../read_full.md#how-it-works)).

The test for an empty value is one comparison of the table's word with null, on the word the indirect call loads
anyway, as a [reader](../reader/README.md)'s is; the throw is a call out of line, which a value that holds a stream
never makes.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](stream.md) | constructs the stream, empty or holding an object |
| `(destructor)` | zeroes the pointer to the object; the stream is not closed |
| `operator=` | copies or moves the three words of another stream |

#### Halves

| Function | Description |
|---|---|
| [as_reader, as_writer](as_reader.md) | the two halves as values of their own, sharing the owner |

#### Operations

| Function | Description |
|---|---|
| [read, async_read](read.md) | reads bytes from the stream |
| [write, async_write](write.md) | writes bytes, a text or one byte to the stream |
| [close, async_close](close.md) | closes the stream |

#### Derived operations

| Function | Description |
|---|---|
| [read_full, async_read_full](read_full.md) | fills the whole buffer |
| [read_all, async_read_all](read_all.md) | everything to the end of the stream, as bytes |
| [read_all_text, async_read_all_text](read_all_text.md) | everything to the end of the stream, as a string |
| [copy_to, async_copy_to](copy_to.md) | the stream to its end, written to a writer |
| [copy_from, async_copy_from](copy_from.md) | everything from a reader to its end, written here |

#### Observers

| Function | Description |
|---|---|
| [has_read](has_read.md) | checks whether `read` is the class's own |
| [has_async_read](has_async_read.md) | checks whether `async_read` is the class's own |
| [has_write](has_write.md) | checks whether `write` is the class's own |
| [has_async_write](has_async_write.md) | checks whether `async_write` is the class's own |
| [fd](fd.md) | the descriptor under the stream, -1 for none |
| [operator bool](operator_bool.md) | checks whether the value holds a stream |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | checks whether two values hold the same stream |

## Complexity

A copy: three words. A call: one indirect call through the table, to the class's own method.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

// A file opened to read and write: a stream both ways, with a position
constexpr io::open_flags rw = io::open_flags::read | io::open_flags::write |
                              io::open_flags::create | io::open_flags::truncate;

// A stream of the program's: the three families in its line, and the three primitives
struct echo_stream {
    using families = sgcl::families<io::family::reader, io::family::writer, io::family::closer>;

    io::buffer held;
    bool closed = false;

    expected<size_t, io::error> read(span<byte> b) { return held.read(b); }
    expected<size_t, io::error> write(span<const byte> b) { return held.write(b); }
    expected<void, io::error> close() { closed = true; return {}; }
};

// What a protocol's peer takes: one value for a file, a pty, a connection or the program's own
expected<string, io::error> round_trip(const io::stream& s, const string& text) {
    if (auto w = s.write(text); !w) {
        return unexpected(w.error());
    }
    auto echoed = s.read_all_text();
    if (auto done = s.close(); !done) println("{}", done.error().message());
    return echoed;
}

int main() {
    tracked_ptr echo = make_tracked<echo_stream>();  // a program's stream: made with make_tracked
    println("{} {}", round_trip(echo, "ping").value(), echo->closed);

    io::file f = io::open("stream.bin", rw).value();   // a file is a stream: its state bound
    io::stream s = f;
    s.write("0123456789");
    f.rewind();
    println("{} {}", s.read_all_text().value(), s.fd() == f.fd());
    if (auto done = s.close(); !done) println("{}", done.error().message());
    println("{} {}", f.is_closed(), bool(io::stream()));
}
```

Output:

```text
ping true
0123456789 true
true false
```

## See also

- [reader](../reader/README.md), [writer](../writer/README.md): one half as a value
- [random_source](../random_source/README.md): the other conjunction, a file read at positions that knows its size
- [family::reader](../family/reader.md), [family::writer](../family/writer.md), [family::closer](../family/closer.md):
  the three families
- [the families of io](../family/README.md)
