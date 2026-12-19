[sgcl](../../../README.md) › [io](../../README.md) › [mixin](../README.md) › [writer](README.md)

# sgcl::io::mixin::writer\<D\>::copy_from, async_copy_from

```cpp
expected<size_t, error> copy_from(const io::reader& r) const;                                          // (1)
expected<size_t, error> copy_from(const io::reader& r);                                                // (2)
async::task<expected<size_t, error>> async_copy_from(io::reader r) const noexcept(/* see below */);    // (3)
async::task<expected<size_t, error>> async_copy_from(io::reader r) noexcept(/* see below */);          // (4)
```

Writes everything the stream `r` gives, from its position to its end, to this stream. It is
[io::copy(w, r)](../../copy.md) over a value of this stream, through one block of 32 KB or in one call where one of
the two has a way of its own.

- (1–2) Copy on the calling thread: (1) on a handle, or on a class whose `write` is `const`; (2) on a mutable
  object of any class.
- (3–4) The same for a task, with `r`'s `async_read` and `D`'s `async_write`; they take part only when `D` has
  `async_write`. The task holds the value of `r`, whose owner keeps the reader; a plain class is held by reference
  while the task runs, the caller keeps it alive until the task is done.
- (1–4) On an empty handle of the library (the list is on
  [mixin::writer](README.md)): `std::logic_error` at the call, before a value or a task is made, as the class's own
  operations throw it; (3–4) are declared noexcept for every other `D`. A [serial_port](../../serial_port/README.md)
  of nothing fails as a closed port, `errc::closed`.

## Parameters

| Parameter | Description |
|---|---|
| `r` | the stream to read, to its end, as a value: a handle, a `tracked_ptr`, a temporary, a callable |

## Return value

The number of bytes copied, or the first error of a read or a write, as the stream gave it; what was written before
it stays written.

## Complexity

Linear in the number of bytes copied.

## Exceptions

- (1–4) `std::logic_error` when `D` is an empty handle of the library
  ([mixin::writer](README.md)), at the call.
- (1–2) What `r`'s `read` and `D`'s `write` throw.
- (3–4) Nothing else: what a read or a write throws is the task's, and its `co_await` rethrows it.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer out;
    out.write("head, ");
    out.copy_from(io::buffer("body, "));
    auto n = out.async_copy_from(io::buffer("tail")).wait();
    println("{} {}", *n, out.text());
}
```

Output:

```text
4 head, body, tail
```

## See also

- [io::copy](../../copy.md): the same over any two streams, and the ways of their own
- [mixin::reader::copy_to](../reader/copy_to.md): the same from the reader's side
- [sgcl::io::mixin::writer\<D\>](README.md)
