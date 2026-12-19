[sgcl](../../README.md) › [io](../README.md) › [family](README.md)

# sgcl::io::family::reader

```cpp
#include <sgcl/io/family.h>   // or <sgcl/io.h>

namespace sgcl::io::family {
    struct reader;  // read(span<byte>) -> expected<size_t, error>, or async_read(slice<byte>)
                    // -> task<…>, at least one; a callable of either shape through family_traits
}
```

The family of the streams that are read: whatever has `read(span<byte>)`, which puts bytes at the front of the
caller's memory and returns how many, 0 at the end of the stream, or `async_read(slice<byte>)`, which returns a task
of the same for a stream that can wait without holding a thread, and declares the family in one line. A read on the
calling thread keeps nothing of the memory it is given once it returns, so any contiguous bytes take it — an array on
the stack, a `std::vector`, a `vector<byte>`, a slice; a task may outlive the frame that started it, so it is given a
slice, which holds its owner until the task ends. Its members are every reader
of the library — a [file](../file/README.md), a [buffer](../buffer/README.md), a
[buffered_reader](../buffered_reader/README.md), a [net::connection](../../net/connection/README.md), the readers
of compress, the decoders of encoding — every class of the program that declares it, and a callable of the same
shape, which the library declares for it. It is Go's `io.Reader`, asked of the class by the compiler instead of
implemented; `std` has only the `std::istream` hierarchy.

A reader is read in one of two forms ([the families of io](README.md)): the full class, by name (`r.read(b)`,
`r.read_all()`), or the value [io::reader](../reader/README.md), which holds any member where a stream must be kept
— a field, a capture, a task's parameter — and makes the half the class lacks. The family is dynamic: every
operation is called per buffer, record or message, never per element, and a member may be the program's or kept past
the call by code that does not know its type.

## Contract

What a function over `req::declares<io::family::reader> auto&` may call.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `read(b)` | `expected<size_t, error> read(span<byte> b)`; anything convertible to that result, a plain `size_t` for a stream that does not fail; `const` on a handle, since a read moves its state and not the handle | the bytes put at the front of `b`, from 1 to `b.size()`; 0 at the end of the stream, which is no error; or the error of the read; nothing of `b` kept once it returns | one of the two: the stream read on the calling thread | the stream's |
| `async_read(b)` | `async::task<expected<size_t, error>> async_read(slice<byte> b)`, exactly that task type (a `const slice<byte>&` is taken too) | the same, as a task: its `co_await` is what `read` would have returned, and the task gives its worker back while it waits; `b`, and its owner with it, held until the task ends | one of the two: the stream read by a task | the stream's |

At least one of the two is the class's own; the value makes the other. The contract asks for no `noexcept`: a
member's `read` is `noexcept` where it can be (a `buffer`'s, a `file`'s), and a callable's is what the program
wrote.

## Implications

`reader` implies nothing: a reader need not close (a `buffer` does not), and a closer need not read. It is implied
by [compress::family::stream_reader](../../compress/family/stream_reader.md): a reader of a compressed stream that
lists that tag is a reader of io, and a closer, by it.

## Provider

[mixin::reader\<D\>](../mixin/reader/README.md) gives a class with `read` the rest of what a reader does by name —
`read_full`, `read_all`, `read_all_text`, `copy_to` and their `async_` forms — each a forward to the body compiled
once in the library over a value of the class. A member derives it for the names and keeps the line; the value has
the same operations as members of its own, whether the class derives the provider or not. The provider looks at no
other family.

## Value

[io::reader](../reader/README.md): made from a handle of the library, a `tracked_ptr`, a temporary, a callable, the
process's streams; never from an lvalue of a plain object. It is itself a member of the family (its `read` is
`const`, a call through the table), and so is [io::stream](../stream/README.md).

What the value makes of the half a class lacks has a cost of its own. A `read` of a class with `async_read` alone
takes a managed block of the buffer's size (8 KB, 32 KB, or a block of its own size past that, never cut, so that a
reader of messages returns one whole message), spawns `async_read` on it, waits for it on the calling thread and
copies what it read into the caller's memory: one block and one copy a call. An `async_read` of a class with `read`
alone runs the read on the [blocking pool](../../async/spawn_blocking.md), into the slice, which its owner keeps
alive. The derived reads on the calling thread of a class with
`async_read` alone do not loop over that block a read: `read_all` and `read_all_text` run their form for a task once
and wait for it, `read_full` fills one block of up to 1 MB a part at a time
([io::read_full](../read_full.md#how-it-works)). A [buffered_reader](../buffered_reader/README.md) over a class with
`async_read` alone refills its own block through `async_read`, its large reads too: no block a refill.

A lambda or a function object that takes a `span<byte>` and returns the bytes read, or takes a `slice<byte>` and
returns a task of them, is a member through the library's specialization of `sgcl::family_traits`; a generic lambda,
or one over `span<const byte>` that returns a count, is a reader and a writer both. A class with a `read`, `write`,
`async_read` or `async_write` of any shape is never taken for a callable.

## The form of a function

- A function over any reader by name takes the full class, `req::declares<io::family::reader> auto& r`, and
  calls `r.read(b)`: a plain stream's `read` changes the object, so the parameter is a mutable reference, and a
  handle, whose `read` is `const`, passes as a `const` object too.
- A function that keeps the stream, or whose body is compiled once in the library, takes the value:
  `const io::reader&` on a thread, `io::reader` by value in a task ([read_full](../read_full.md),
  [read_all](../read_all.md), [copy](../copy.md)).
- A test checks membership with `static_assert(req::declares<T, io::family::reader>)`, and its negation for a
  type outside the family: a class with `read` and no line, `io::fs_file` (read at positions, not a reader),
  `io::writer`.

## A class of the program

A class joins by the line, `using families = sgcl::families<io::family::reader>;`, and one method: `read(span<byte>)`
of the contract's shape, or `async_read(slice<byte>)` alone for a stream read only by a task; `async_read` beside
`read` where it can wait without a thread. It derives [mixin::reader](../mixin/reader/README.md) where it wants
`read_all` and the rest by name. A type the program cannot change joins through one specialization of
`sgcl::family_traits<T>`, with the adapters `read(T&, span<byte>)` and `async_read(T&, const slice<byte>&)` under the
contract's names.

## Satisfied by

- io: [file](../file/README.md), [buffer](../buffer/README.md), [buffered_reader](../buffered_reader/README.md),
  [pty](../pty/README.md), [serial_port](../serial_port/README.md), [standard_stream](../standard_stream/README.md),
  [follower](../follower/README.md), [limit_reader](../limit_reader/README.md), [tee_reader](../tee_reader/README.md),
  [multi_reader](../multi_reader/README.md), [transform_reader](../transform_reader/README.md),
  [reader](../reader/README.md), [stream](../stream/README.md): both halves;
- [net::connection](../../net/connection/README.md), [net::sftp::file](../../net/sftp/file/README.md),
  the readers of [compress](../../compress/README.md) (by their family's implication, and
  [tar::reader](../../compress/tar-reader/README.md) by its own line), the decoders of
  [encoding](../../encoding/README.md),
  [crypto::age::reader](../../crypto/age-reader/README.md);
- a class with the line and `read` or `async_read` of the contract's shape; a callable of that shape.

Not by a class with `read` and no line, by `io::fs_file`, by `io::writer`, nor by a callable that takes a
`span<const byte>` and returns nothing.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

// A reader of the program's: the line and read, nothing else; a size_t in
// place of expected<size_t, io::error> is a stream that does not fail
class countdown {
public:
    using families = sgcl::families<io::family::reader>;

    size_t read(span<byte> b) {
        if (_n == 0 || b.empty()) {
            return 0;
        }
        b[0] = byte('0' + --_n);
        return 1;
    }

private:
    int _n = 5;
};

// The same methods, no line: not a member
class look_alike {
public:
    size_t read(span<byte>) {
        return 0;
    }
};

// Any reader by name: the full class, its read called directly
size_t first_byte(req::declares<io::family::reader> auto& r) {
    byte one[1];
    expected<size_t, io::error> got = r.read(one);  // a size_t converts
    return got.value();
}

int main() {
    countdown c;
    println("{}", first_byte(c));
    io::buffer text("hello");
    println("{}", first_byte(text));

    // the value: a program's stream through a tracked_ptr, a lambda by its shape
    tracked_ptr held = make_tracked<countdown>();
    println("{}", io::read_all_text(held).value());
    bool done = false;
    io::reader once([&](span<byte> b) -> size_t {
        if (done) {
            return 0;
        }
        done = true;
        b[0] = byte('!');
        return 1;
    });
    println("{}", once.read_all_text().value());

    println("{} {} {}", req::declares<countdown, io::family::reader>,
            req::declares<look_alike, io::family::reader>,
            req::declares<io::fs_file, io::family::reader>);
    println("{} {}", req::declares<decltype(once), io::family::reader>,
            req::declares<io::stream, io::family::reader>);
}
```

Output:

```text
1
1
43210
!
true false false
true true
```

## See also

- [The families of io](README.md)
- [mixin::reader](../mixin/reader/README.md): the rest of a reader over `read`
- [writer](writer.md): the other direction; [closer](closer.md): what a reader of a file has besides
- [io::reader](../reader/README.md): any reader held as a value, both halves made
- [req::declares](../../core/req/declares.md)
