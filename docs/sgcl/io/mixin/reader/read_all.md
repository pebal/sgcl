[sgcl](../../../README.md) › [io](../../README.md) › [mixin](../README.md) › [reader](README.md)

# sgcl::io::mixin::reader\<D\>::read_all, async_read_all

```cpp
expected<vector<byte>, error> read_all() const;                                                 // (1)
expected<vector<byte>, error> read_all();                                                       // (2)
async::task<expected<vector<byte>, error>> async_read_all() const noexcept(/* see below */);    // (3)
async::task<expected<vector<byte>, error>> async_read_all() noexcept(/* see below */);          // (4)
```

Reads this stream to its end and returns its bytes. It is [io::read_all](../../read_all.md) over a value of this
stream: gathered in unmanaged memory and copied once into a vector of exactly their size (1–2), or read into
managed blocks that a read on the blocking pool holds and copied once at the end (3–4). Where `D` has `async_read`
alone, or is a wrapper of the library over such a stream, (1–2) run the form for a task once and wait for it.

- (1–2) Read on the calling thread: (1) on a handle, or on a class whose `read` is `const`; (2) on a mutable
  object of any class.
- (3–4) The same for a task, with `D`'s `async_read`; they take part only when `D` has it. A plain class is held by
  reference while the task runs: the caller keeps it alive until the task is done.
- (1–4) On an empty handle of the library (the list is on
  [mixin::reader](README.md)): `std::logic_error` at the call, before a value or a task is made, as the class's own
  operations throw it; (3–4) are declared noexcept for every other `D`. A [serial_port](../../serial_port/README.md)
  of nothing fails as a closed port, `errc::closed`.

## Parameters

None.

## Return value

The bytes from the position to the end, an empty vector for a stream at its end, or the error of a read, as the
stream gave it; the bytes read before it are dropped.

## Complexity

Linear in the number of bytes read.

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
    io::buffer any("bytes through a handle");
    auto bytes = any.read_all();
    println("{} bytes", bytes->size());

    io::buffer two("ab");
    auto later = two.async_read_all().wait();
    println("{} {}", later->size(), char(later->front()));
}
```

Output:

```text
22 bytes
2 a
```

## See also

- [io::read_all](../../read_all.md): the same over any stream, and how the bytes are gathered
- [read_all_text](read_all_text.md): the same as a string
- [sgcl::io::mixin::reader\<D\>](README.md)
