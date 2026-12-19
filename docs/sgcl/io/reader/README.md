[sgcl](../../README.md) › [io](../README.md)

# sgcl::io::reader

```cpp
#include <sgcl/io/reader.h>   // or <sgcl/io/stream.h>, <sgcl/io.h>

namespace sgcl::io {
    class reader {
    public:
        using families = sgcl::families<family::reader, family::closer>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::io::reader` is any reader, held as a value: whatever declares [family::reader](../family/reader.md) and
meets its contract — a handle of the library (a [file](../file/README.md), a [buffer](../buffer/README.md), a
[buffered_reader](../buffered_reader/README.md), a [net::connection](../../net/connection/README.md)), a stream of
the program's, a lambda — kept where a stream must be kept: the source of a `buffered_reader`, the input of a
decoder, a field of a class, the parameter of a task. It is three words: a `tracked_ptr` of the object that keeps
the stream, a pointer to the stream and a pointer to a table of its type's operations, made once per type. That is
Go's `io.Reader` interface value, the method table beside the pointer, with `close` as Go's `io.ReadCloser` has
it: a file held as an `io::reader` is closed through it. The standard library has no counterpart: a `std::istream`
is a class of a hierarchy over a virtual `std::streambuf`, where the stream here declares nothing virtual and
derives from nothing ([the families of io](../family/README.md)).

What the reader keeps depends on how the stream is given ([the constructor](reader.md)). A handle of the library
binds its state, the object the copies of the handle share, so the handle may go first. A `tracked_ptr` or a
`root_ptr` is held (a `tracked_ptr<const T>` binds only a handle or a class whose primitives are const); a
`unique_ptr` from `make_tracked` given as a temporary is taken over; a temporary or a callable is copied into a
managed object of its own; a type the program cannot change comes through its `sgcl::family_traits`; the streams the
library keeps for the life of the process — `io::stdin`, `io::stdout`, `io::stderr`, `io::discard` — bind with no
owner. An lvalue of any other object does not bind, a compile error: a program's stream is made with `make_tracked`
and passed as a `tracked_ptr`, or given as a temporary. A raw pointer is not taken, nor a type with the methods and
no `families` line.

The half a stream lacks is made from the other, and only here: [read](read.md) of a stream that has only `async_read`
waits for its task on the calling thread, over a managed block of the buffer's size whose bytes it copies into the
caller's memory, `async_read` of a stream that has only `read` runs it on the
[blocking pool](../../async/spawn_blocking.md), a thread of which it holds for the whole wait, as a socket read
waiting for data would. [has_read](has_read.md) and [has_async_read](has_async_read.md) tell which halves are the
stream's own. The rest of what a reader does — [read_full](read_full.md), [read_all](read_all.md),
[read_all_text](read_all_text.md), [copy_to](copy_to.md) and their `async_` forms — are members of the value,
compiled once in the library over the table; where the class declares a method of the name itself (a connection's
`read_all` over its line buffer, a buffer's `write_to` that hands over what it holds), the table calls the class's
own.

## Rules

- Made from a handle of the library (its state bound, never the handle object), a `tracked_ptr` or a `root_ptr`, a
  `unique_ptr` from `make_tracked` given as a temporary, a temporary or a callable (copied into a managed object of
  its own), or a type through `sgcl::family_traits` ([the constructor](reader.md)). An lvalue of a plain object does
  not bind, a compile error: a program's stream is made with `make_tracked` and passed as a `tracked_ptr`, or given
  as a temporary.
- A copy is the same stream: the three words copied, the stream shared; [==](operator_cmp.md) compares the
  streams, not their bytes. A move is a copy. It is not a handle, so no `atomic<io::reader>` exists: a reader
  shared atomically is held in a managed object behind `atomic<tracked_ptr<…>>`.
- An empty reader — default-constructed, or made of a null pointer, an empty `unique_ptr`, an empty handle or an
  empty [stream](../stream/README.md) — holds no stream (`!r`): only [operator bool](operator_bool.md) and
  [==](operator_cmp.md) may be called on it. Every other operation, [close](close.md) and the observers included,
  throws `std::logic_error` at the call, an async form before its task is made.
- One thread or task at a time on one stream, as with the stream itself.
- An async read that runs on the blocking pool (the async half made of a stream's `read`) reads into the slice where
  it lies, with no copy. The pool's thread may outlive the frame of a task let go of, and the slice holds its owner
  (a `string`, a `vector`, a `buffer`, any type of the library), so the memory it reads into lives as long.
- A stream's destructor runs on the collector's thread, after the sweep that finds the object dead, which may be
  long after the last use: a stream that holds a descriptor is closed by [close](close.md) when done, which
  releases it now and reports the error a deferred close cannot.
- The value's own destructor zeroes the pointer to the stream with a volatile store, so that a dead slot on a
  stack or in a frame the collector still reads keeps nothing alive; the value is not trivially destructible.
- It may be a field, a capture, a coroutine parameter or sent to another thread, because its owner holds the
  object; a cycle through it (the stream's object holds the value's holder) is collected.
- Errors are values, `expected<T, error>` ([error](../error/README.md)); the end of the stream is not an error, a read
  returns 0.

## How it works

Every operation is an indirect call through the table, to the class's own method — about 2 ns, noise per buffer,
which is why no operation of a value is called per element. A binding of a handle copies its `tracked_ptr`: one
barrier store, no allocation. A binding of a temporary or a callable makes one managed object, which holds the copy
and is the owner; a binding of a process-lifetime stream stores two words. The derived operations are bodies compiled
once in the library; `read_all` gathers in unmanaged memory and copies once into the result, as
[io::read_all](../read_all.md) says. A class of the program's joins with one method, `read(span<byte>)` or
`async_read(slice<byte>)`, and the value makes the other; a synchronous read of a class with only `async_read` costs
one managed block of the buffer's size (8 KB, 32 KB, or a block of its own size past that, never cut, not zeroed) and
one copy a call, besides its task ([read](read.md#how-it-works)), so a class that is read mostly outside tasks gives
`read` of its own. The derived operations of such a class, or of one of the library's wrappers over it
(`limit_reader`, `tee_reader`, `transform_reader`, `multi_reader`), do not loop over that read: `read_all` and
`read_all_text` run their form for a task once and wait for it, `read_full` fills one block of up to 1 MB a part at
a time ([io::read_full](../read_full.md#how-it-works)), both linear in the bytes read. A `buffered_reader` over such a
class runs `read_all` and `read_all_text` so too; its `read_full` is its own, which the value calls: a copy out of
its block where the block holds the record, the block of up to 1 MB only for a rest of 8 KB or more
([buffered_reader::read_full](../buffered_reader/read_full.md)), and a wrapper over it loops over its `read` for a
`read_full` under 8 KB.

The test for an empty reader is one comparison of the table's word with null, on the word the indirect call loads
anyway; the throw is a call out of line, which a reader that holds a stream never makes. Measured on a
[read](read.md) of 64 bytes from a buffer and of 4 KB from a file through a reader, neither is slower for the test.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](reader.md) | constructs the reader, empty or holding a stream |
| `(destructor)` | zeroes the pointer to the stream; the stream is not closed |
| `operator=` | copies or moves the three words of another reader |

#### Operations

| Function | Description |
|---|---|
| [read, async_read](read.md) | reads bytes from the stream |
| [close, async_close](close.md) | closes the stream, when it has a close |

#### Derived operations

| Function | Description |
|---|---|
| [read_full, async_read_full](read_full.md) | fills the whole buffer |
| [read_all, async_read_all](read_all.md) | everything to the end of the stream, as bytes |
| [read_all_text, async_read_all_text](read_all_text.md) | everything to the end of the stream, as a string |
| [copy_to, async_copy_to](copy_to.md) | the stream to its end, written to a writer |

#### Observers

| Function | Description |
|---|---|
| [has_read](has_read.md) | checks whether `read` is the stream's own |
| [has_async_read](has_async_read.md) | checks whether `async_read` is the stream's own |
| [has_close](has_close.md) | checks whether the stream has a close |
| [fd](fd.md) | the descriptor under the stream, -1 for none |
| [operator bool](operator_bool.md) | checks whether the reader holds a stream |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | checks whether two readers hold the same stream |

## Complexity

A copy: three words. A call: one indirect call through the table, to the stream's own method.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

// A source of text kept as a field: any stream, chosen when the object is made
struct Words {
    io::reader source;

    size_t count() {
        auto text = source.read_all_text();
        return text ? vector<string_slice>(from_range, text->fields()).size() : 0;
    }
};

int main() {
    Words from_buffer{io::buffer("three short words")};

    int left = 2;
    Words from_lambda{[&](span<byte> b) -> size_t {  // a reader too: says how much, 0 at the end
        if (left-- == 0) {
            return 0;
        }
        b[0] = byte('a');
        b[1] = byte(' ');
        return 2;
    }};

    println("{} {}", from_buffer.count(), from_lambda.count());
    println("{} {}", from_buffer.source.has_async_read(), from_lambda.source.has_async_read());
}
```

Output:

```text
3 2
true false
```

## See also

- [writer](../writer/README.md): any writer, as a value; [stream](../stream/README.md): both halves and a closer
- [family::reader](../family/reader.md), [family::closer](../family/closer.md): what a stream is
- [mixin::reader](../mixin/reader/README.md): the same operations by name on a class
- [buffered_reader](../buffered_reader/README.md): lines and blocks over any reader
- [copy](../copy.md), [read_all](../read_all.md): the functions over any stream
