[sgcl](../../../README.md) › [io](../../README.md) › [mixin](../README.md)

# sgcl::io::mixin::reader\<D\>

```cpp
#include <sgcl/io/mixin/reader.h>   // or <sgcl/io.h>

namespace sgcl::io::mixin {
    template<class D>
    class reader;
}
```

`mixin::reader<D>`, the provider of [family::reader](../../family/reader.md), gives a class with `read(span<byte>)`
or `async_read(slice<byte>)` the rest of what a reader does, as members by name: fill a buffer whole, read everything to the end as bytes or as
text, copy the stream into a writer. Each member is a forward to the function of io of the same name, compiled once
in the library, over a value of this object: `r.read_full(b)` is [io::read_full(r, b)](../../read_full.md),
`r.read_all()` is [io::read_all(r)](../../read_all.md), `r.copy_to(w)` is [io::copy(w, r)](../../copy.md). Each
member has its form for a task, over `D`'s `async_read`, or over its `read` on the blocking pool where `D` has none.

What Go gives as functions over an `io.Reader` (`io.ReadFull`, `io.ReadAll`, `io.Copy`) and `std` as nothing at all
is here a member of every reader of the library: a `file`, a `buffer`, a `buffered_reader`, a connection, a gzip
reader, and a class of your own that derives the provider. The value [io::reader](../../reader/README.md) has the
same operations as members of its own, and takes the class's own method of a name where the class declares one.

## Rules

- `D` names itself as the argument (`class file : public mixin::reader<file>`), declares
  [family::reader](../../family/reader.md) in its own line and has `read(span<byte>)` or `async_read(slice<byte>)`
  of the contract's shape, or both; the provider declares nothing. Every member takes part whichever of the two `D`
  has: the value of this object makes the other half.
- The value of this object a member works over: for a handle of the library (`io::file`, `io::buffer`,
  `io::buffered_reader`, `net::connection`, `net::sftp::file`) its state, bound as `io::reader(h)` binds it, a
  `tracked_ptr` copy per call; for a plain class (`limit_reader`, `multi_reader`, `tee_reader`, a decoder, a class
  of your own) the object, bound for the duration of this call through a private path of the value, never a
  public one. The `async_` members of a plain class hold the object by reference in the task's frame, as any member
  coroutine of a plain object does: the caller keeps it alive until the task is done.
- Each member comes in two forms and takes the constness of `D`'s primitive: the `const` form exists on a handle
  and on a class whose `read` is `const`, the non-`const` form on every mutable object. A `const` handle reads
  whole and copies through the provider as through its own `read`; a `const` plain stream whose `read` is not
  `const` has none of the members. The `const` form calls through the `const` object only: the class's `const`
  `read` where it has two.
- A member of the name the class declares itself hides the provider's; the value's table calls the class's own
  as well.
- The provider has no state and nothing virtual; its default constructor is public, its copy constructor and
  assignment protected, so that nothing takes it by value.
- The members that read on the calling thread are not declared noexcept. The `async_` members are, for every `D` but
  a handle of the library that can be empty (below): what their work throws is the task's, rethrown by its
  `co_await`.
- On an empty handle of the library — a default-constructed `file`, `pty` or `buffered_reader` of io,
  [net::connection](../../../net/connection/README.md), [net::sftp::file](../../../net/sftp/file/README.md),
  [net::http::multipart_reader](../../../net/http/multipart_reader/README.md),
  [net::smtp::message](../../../net/smtp/message/README.md), a decoder of encoding
  ([base64::decoder](../../../encoding/base64-decoder/README.md) and the others),
  [crypto::age::reader](../../../crypto/age-reader/README.md) — every member throws `std::logic_error` at the call,
  before a value or a task is made, as the class's own operations do; a
  [serial_port](../../serial_port/README.md) of nothing reads as a closed port, `errc::closed`.
- **The families it looks at.** None: it calls the class's own members by name, whatever else the class declares.

## How it works

Each member reads through a value of this object, whose table calls `D`'s own primitive, so what a member costs
beyond the reads is what `D` gives:

- Where `D` reads with a `read` of its own: [read_full](read_full.md) reads into the caller's memory where it lies,
  as many times as it takes, and allocates nothing; [read_all](read_all.md) and [read_all_text](read_all_text.md)
  gather the reads in plain memory and make the result once, of its size; [copy_to](copy_to.md) is
  [io::copy](../../copy.md), its reads into a block of 32 KB on the stack of the call. Each read is `D`'s `read`.
- Where `D` has `async_read` alone, or is one of the library's wrappers over such a stream — `limit_reader`,
  `tee_reader`, `transform_reader` and `multi_reader`, whose `read` hands the caller's memory on to it, and
  `buffered_reader`, whose `read` refills its own block from it — the members on the calling thread do not loop over
  reads through the [bounce](../../reader/read.md#how-it-works):
  [read_all](read_all.md) and [read_all_text](read_all_text.md) run their form for a task once and wait for it, its
  reads into managed blocks of 8 KB, then 32 KB, copied once into the result (linear, about twice the stream's bytes
  at the peak); [read_full](read_full.md) takes one managed block of up to 1 MB for the whole call, fills it by
  `async_read_full` a part at a time — one task spawned and waited for a megabyte — and copies each part into the
  caller's memory (linear, the buffer and at most 1 MB beside it). Where `D` is a `buffered_reader`, the blocks of
  `read_all` and `read_all_text` are filled by its `async_read`, which gives what it holds first and then hands a
  room of 8 KB or more straight to the stream, a smaller one through its own block; its `read_full` is its own,
  which serves the block first and takes the one block of up to 1 MB only for a rest of 8 KB or more
  ([buffered_reader::read_full](../../buffered_reader/read_full.md)). A wrapper's `read_full` asks with the size of
  the request, a `limit_reader`'s cut to what remains: over a `buffered_reader` over such a stream, one under 8 KB
  loops over the reader's `read`, a copy out of the reader's block or a refill of it, and one of 8 KB or more takes
  the one block, its parts filled by the reader's `async_read`. [copy_to](copy_to.md) still reads a block at a
  time: where `D` has `async_read` alone, each read takes a managed block of the 32 KB it asks
  for, spawns `async_read` on it, waits for it and copies what it read, one block and one copy a read beside the
  task.
- A class of your own whose `read` hands the caller's memory on to such a stream (a value over a class with
  `async_read` alone) is not one of those: only the library's wrappers tell the value that they read from such a
  stream, and a class of the program has no way to. Its derived members loop over its `read`, and each read takes the
  bounce of the stream underneath, a managed block of the bytes it asks for — the room left in what `read_all`
  gathers, the rest of `read_full`'s buffer — so a stream that gives small pieces costs a large block a piece,
  allocation that grows with the square of the stream. Such a wrapper gives `async_read` alone, handing the slice
  on, and its derived members then take the task's form as above.
- The `async_` members call `D`'s `async_read` with a slice the task holds, with no copy; where `D` has `read` alone,
  each read runs on the [blocking pool](../../../async/spawn_blocking.md), into the slice, which its owner keeps
  alive.

## Template parameters

| Parameter | Description |
|---|---|
| `D` | The class that derives the provider and names itself as the argument. It declares `family::reader` and has `read(span<byte>)`, `async_read(slice<byte>)`, or both. |

## Member functions

| Function | Description |
|---|---|
| `(constructor)` | public and default; the copy constructor and the assignment protected |

#### Reading

| Function | Description |
|---|---|
| [read_full, async_read_full](read_full.md) | fills the whole buffer, or says why not |
| [read_all, async_read_all](read_all.md) | everything to the end of the stream, as bytes |
| [read_all_text, async_read_all_text](read_all_text.md) | everything to the end of the stream, as a string |

#### Copying

| Function | Description |
|---|---|
| [copy_to, async_copy_to](copy_to.md) | the stream to its end, written to a writer |

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

// A reader of its own: the line, read alone, the rest from the provider
class letters : public io::mixin::reader<letters> {
public:
    using families = sgcl::families<io::family::reader>;

    size_t read(span<byte> b) {
        size_t n = 0;
        while (n < b.size() && _next <= 'z') {
            b[n++] = byte(_next++);
        }
        return n;
    }

private:
    char _next = 'a';
};

int main() {
    letters abc;
    vector<byte> first(3);
    abc.read_full(first);
    println("{}", string(first));
    println("{}", *abc.read_all_text());

    println("{}", *letters().copy_to(io::discard));
}
```

Output:

```text
abc
defghijklmnopqrstuvwxyz
26
```

## See also

- [family::reader](../../family/reader.md): what `D` declares and has, and what the functions of io take
- [io::reader](../../reader/README.md): the same operations as members of the value
- [mixin::writer](../writer/README.md): the same for a writer
- [req::declares](../../../core/req/declares.md): how a function takes a member and a test checks one
- [the mixins of io](../README.md)
