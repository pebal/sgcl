[sgcl](../../../README.md) › [io](../../README.md) › [mixin](../README.md) › [reader](README.md)

# sgcl::io::mixin::reader\<D\>::copy_to, async_copy_to

```cpp
expected<size_t, error> copy_to(const io::writer& w) const;                                          // (1)
expected<size_t, error> copy_to(const io::writer& w);                                                // (2)
async::task<expected<size_t, error>> async_copy_to(io::writer w) const noexcept(/* see below */);    // (3)
async::task<expected<size_t, error>> async_copy_to(io::writer w) noexcept(/* see below */);          // (4)
```

Copies this stream from its position to its end into the stream `w`. It is [io::copy(w, r)](../../copy.md) over a
value of this stream, through one block of 32 KB or in one call where one of the two has a way of its own.

- (1–2) Copy on the calling thread: (1) on a handle, or on a class whose `read` is `const`; (2) on a mutable
  object of any class.
- (3–4) The same for a task, with `D`'s `async_read` and `w`'s `async_write`; they take part only when `D` has
  `async_read`. The task holds the value of `w`, whose owner keeps the writer; a plain class is held by reference
  while the task runs, the caller keeps it alive until the task is done.
- (1–4) On an empty handle of the library (the list is on
  [mixin::reader](README.md)): `std::logic_error` at the call, before a value or a task is made, as the class's own
  operations throw it; (3–4) are declared noexcept for every other `D`. A [serial_port](../../serial_port/README.md)
  of nothing fails as a closed port, `errc::closed`.

## Parameters

| Parameter | Description |
|---|---|
| `w` | the stream to write to, as a value: a handle, a `tracked_ptr`, a temporary, a callable, `io::stdout` |

## Return value

The number of bytes copied, or the first error of a read or a write, as the stream gave it; what was written before
it stays written.

## Complexity

Linear in the number of bytes copied.

## Exceptions

- (1–4) `std::logic_error` when `D` is an empty handle of the library
  ([mixin::reader](README.md)), at the call.
- (1–2) What `D`'s `read` and `w`'s `write` throw.
- (3–4) Nothing else: what a read or a write throws is the task's, and its `co_await` rethrows it.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer source("to the standard output\n");
    auto n = source.copy_to(io::stdout);
    println("{} bytes", *n);

    io::buffer out;
    io::buffer("into a buffer").async_copy_to(out).wait();
    println("{}", out.text());
}
```

Output:

```text
to the standard output
23 bytes
into a buffer
```

## See also

- [io::copy](../../copy.md): the same over any two streams, and the ways of their own
- [mixin::writer::copy_from](../writer/copy_from.md): the same from the writer's side
- [sgcl::io::mixin::reader\<D\>](README.md)
