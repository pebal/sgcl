[sgcl](../../../README.md) › [io](../../README.md) › [mixin](../README.md) › [reader](README.md)

# sgcl::io::mixin::reader\<D\>::read_all_text, async_read_all_text

```cpp
expected<string, error> read_all_text() const;                                                 // (1)
expected<string, error> read_all_text();                                                       // (2)
async::task<expected<string, error>> async_read_all_text() const noexcept(/* see below */);    // (3)
async::task<expected<string, error>> async_read_all_text() noexcept(/* see below */);          // (4)
```

Reads this stream to its end and returns its bytes as a [string](../../../core/string/README.md), taken as they are. It is
[io::read_all_text](../../read_all_text.md) over a value of this stream: the bytes gathered, then one string of
their size. Where `D` has `async_read` alone, or is a wrapper of the library over such a stream, (1–2) run the form
for a task once and wait for it.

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

The text from the position to the end, the empty string for a stream at its end, or the error of a read, as the
stream gave it; the bytes read before it are dropped.

## Complexity

Linear in the number of bytes read.

## Exceptions

- (1–4) `std::logic_error` when `D` is an empty handle of the library
  ([mixin::reader](README.md)), at the call.
- (1–2) `length_error` when the text passes 4 294 967 295 bytes, the most a string holds; what `D`'s `read`
  throws; where `D` has `async_read` alone, what its task throws, rethrown by the wait.
- (3–4) Nothing else: what is thrown while it runs is the task's, and its `co_await` rethrows it.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffered_reader in(io::buffer("Subject: hello\n\nThe body,\nto the end.\n"));
    while (auto line = in.read_line()) {
        if (!*line || (*line)->empty()) {
            break;  // the end of the header
        }
        println("header: {}", **line);
    }
    print("body:\n{}", *in.read_all_text());
}
```

Output:

```text
header: Subject: hello
body:
The body,
to the end.
```

## See also

- [io::read_all_text](../../read_all_text.md): the same over any stream
- [read_all](read_all.md): the same as bytes
- [sgcl::io::mixin::reader\<D\>](README.md)
