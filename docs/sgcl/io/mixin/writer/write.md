[sgcl](../../../README.md) › [io](../../README.md) › [mixin](../README.md) › [writer](README.md)

# sgcl::io::mixin::writer\<D\>::write, async_write

```cpp
template<class T>
expected<size_t, error> write(const T& text) const;                                       // (1)
template<class T>
expected<size_t, error> write(const T& text);                                             // (2)
template<std::same_as<byte> B>
expected<size_t, error> write(B b) const;                                                 // (3)
template<std::same_as<byte> B>
expected<size_t, error> write(B b);                                                       // (4)
template<class T>
async::task<expected<size_t, error>> async_write(const T& text) const;                    // (5)
template<class T>
async::task<expected<size_t, error>> async_write(const T& text);                          // (6)
template<std::same_as<byte> B>
async::task<expected<size_t, error>> async_write(B b) const noexcept(/* see below */);    // (7)
template<std::same_as<byte> B>
async::task<expected<size_t, error>> async_write(B b) noexcept(/* see below */);          // (8)
```

Writes text or one byte to this stream, through `D`'s `write` of bytes: [io::write](../../write.md) over this
stream.

- (1–2, 5–6) `text` is a [string](../../../core/string/README.md), a text slice (`string_slice`, a line of a
  [buffered_reader](../../buffered_reader/README.md), a piece of a string), a literal or a character array up to its first
  NUL and never past its end, a C string (`const char*` or `char*`, to its NUL), a `std::string_view` or a
  `std::string`, written from where it lies with no string made. They take part only for text; bytes are written by
  `D`'s own `write(span<const byte>)`, beside these.
- (3–4, 7–8) Write the one byte `b`; templates that take exactly a `byte`.
- (1–4) Write on the calling thread, by a call of `D`'s own `write`, no value made: (1) and (3) on a handle, or on
  a class whose `write` is `const`; (2) and (4) on a mutable object of any class. A `const` plain stream whose
  `write` is not `const` has neither.
- (5–8) The same for a task, through a value of this stream, with `D`'s `async_write`; instantiated only where
  they are called, over a `D` that has it. A plain class is held by reference while the task runs, the caller keeps
  it alive until the task is done; the task keeps the text for its life: a string or a text slice by its owner, a
  literal, a character array, a C string, a `std::string_view` or a `std::string` copied into a managed object on
  entry, before the task starts, the byte (7–8) in the frame.
- (1–8) On an empty handle of the library (the list is on
  [mixin::writer](README.md)): `std::logic_error` at the call, before a value or a task is made, as the class's own
  operations throw it; (7–8) are declared noexcept for every other `D`. A [serial_port](../../serial_port/README.md)
  of nothing fails as a closed port, `errc::closed`.

A class that defines `write` hides these overloads and brings them back by
`using mixin::writer<D>::write;` and `using mixin::writer<D>::async_write;`.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text to write |
| `b` | the byte to write |

## Return value

The number of bytes written, all of them, or the error of the write, as the stream gave it.

## Complexity

Linear in the size of the text: one write of the stream.

## Exceptions

- (1–8) `std::logic_error` when `D` is an empty handle of the library
  ([mixin::writer](README.md)), at the call.
- (1–4) What `D`'s `write` throws.
- (5–6) What the copy of a text without an owner throws.
- (7–8) Nothing else: what the write throws is the task's, and its `co_await` rethrows it.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffered_reader in(io::buffer("first line\nsecond line\n"));
    auto line = in.read_line();

    io::buffer out;
    out.write("got: ");
    out.write(**line);  // a slice of the reader's block, no string made
    out.write(byte('\n'));
    out.async_write(string("and from a task\n")).wait();
    print("{}", out.text());
}
```

Output:

```text
got: first line
and from a task
```

## See also

- [io::write](../../write.md): the same over any stream, bytes too
- [copy_from](copy_from.md): everything a reader gives
- [sgcl::io::mixin::writer\<D\>](README.md)
