[sgcl](../../../README.md) › [io](../../README.md) › [mixin](../README.md) › [reader](README.md)

# sgcl::io::mixin::reader\<D\>::read_full, async_read_full

```cpp
expected<size_t, error> read_full(span<byte> buffer) const;                              // (1)
expected<size_t, error> read_full(span<byte> buffer);                                    // (2)
async::task<expected<size_t, error>> async_read_full(const slice<byte>& buffer) const    // (3)
    noexcept(/* see below */);
async::task<expected<size_t, error>> async_read_full(const slice<byte>& buffer)          // (4)
    noexcept(/* see below */);
```

Fills the whole of `buffer` from this stream, reading as many times as it takes; the stream ending part way is
`errc::unexpected_eof`, ending before the first byte is the end of the stream, 0. It is
[io::read_full](../../read_full.md) over a value of this stream, where the reads and the errors are described.

- (1–2) Read on the calling thread: (1) on a handle, or on a class whose `read` is `const`; (2) on a mutable
  object of any class. A `const` plain stream whose `read` is not `const` has neither. Where `D` has `async_read`
  alone, or is a wrapper of the library over such a stream, they read through one managed block of up to 1 MB for
  the whole call, filled by `async_read_full` a part at a time ([io::read_full](../../read_full.md#how-it-works)).
- (3–4) The same for a task, with `D`'s `async_read`, or its `read` on the blocking pool where `D` has none. A plain
  class is held by reference while the task runs: the caller keeps it alive until the task is done, which a `co_await` in the same
  statement does by itself; a handle's state is held by the value.
- (1–4) On an empty handle of the library (the list is on
  [mixin::reader](README.md)): `std::logic_error` at the call, before a value or a task is made, as the class's own
  operations throw it; (3–4) are declared noexcept for every other `D`. A [serial_port](../../serial_port/README.md)
  of nothing fails as a closed port, `errc::closed`.

## Parameters

| Parameter | Description |
|---|---|
| `buffer` | the bytes to fill, all of them: (1–2) the caller's memory, any contiguous bytes (an array on the stack, a `vector<byte>`, a `std::vector`, a slice), nothing of it kept once the call returns; (3–4) a slice, which the task holds, and its owner with it, until it ends |

## Return value

`buffer.size()`; 0 when the stream ends before the first byte, or when `buffer` is empty. Or the error:
`errc::unexpected_eof` (`is_eof()`) when the stream ends part way, the bytes read until then at the front of
`buffer` and their number the error's [count](../../error/count.md); the error of a read, as the stream gave it.

## Complexity

Linear in `buffer.size()`; the number of reads is the stream's, and where `D` has `async_read` alone one task a
megabyte.

## Exceptions

- (1–4) `std::logic_error` when `D` is an empty handle of the library
  ([mixin::reader](README.md)), at the call.
- (1–2) What `D`'s `read` throws; where `D` has `async_read` alone, what its task throws, rethrown by the wait.
- (3–4) Nothing else: what a read throws is the task's, and its `co_await` rethrows it.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer packet("GIF89a, then a short rest");
    vector<byte> magic(6);
    packet.read_full(magic);
    println("{}", string(magic));

    vector<byte> block(100);
    auto rest = packet.async_read_full(block).wait();
    println("{}: {} bytes", rest.error().message(), rest.error().count());
    println("{}", packet.read_full(block).value());  // nothing left: the end
}
```

Output:

```text
GIF89a
read: unexpected end of stream: 19 bytes
0
```

## See also

- [io::read_full](../../read_full.md): the same over any stream
- [read_all](read_all.md): everything to the end of the stream
- [sgcl::io::mixin::reader\<D\>](README.md)
