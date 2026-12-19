[sgcl](../README.md) › [io](README.md)

# sgcl::io::write, async_write

```cpp
#include <sgcl/io/functions.h>   // or <sgcl/io.h>

namespace sgcl::io {
    template<class W, class D>
    expected<size_t, error> write(W& w, const D& data) noexcept(/* see below */);                // (1)
    template<class D>
    expected<size_t, error> write(const writer& w, const D& data);                               // (2)
    template<class W>
    expected<size_t, error> write(W& w, byte b) noexcept(/* see below */);                       // (3)
    expected<size_t, error> write(const writer& w, byte b);                                      // (4)
    template<class W, class D>
    async::task<expected<size_t, error>> async_write(W& w, const D& data);                       // (5)
    template<class D>
    async::task<expected<size_t, error>> async_write(writer w, const D& data);                   // (6)
    template<class W>
    async::task<expected<size_t, error>> async_write(W& w, byte b) noexcept(/* see below */);    // (7)
    async::task<expected<size_t, error>> async_write(writer w, byte b);                          // (8)
}
```

Writes data to the stream `w`, the type of the data telling what it is, each from where it lies, with no string
made: Go's `io.WriteString` and `Write` in one name.

- (1–2, 5–6) `data` is bytes or text. Bytes: (1–2) whatever converts to `span<const byte>`, the caller's memory
  written from where it lies and nothing of it kept (an array on the stack, a `vector<byte>`, a `std::vector`, an
  `array<byte, N>`, a slice, a [crypto::secret_bytes](../crypto/secret_bytes/README.md), with no copy of the secret);
  (5–6) whatever converts to `slice<const byte>`, which the task holds by its owner (a slice, a `vector<byte>`, a
  `dynamic_array<byte>`), and a member of [family::bytes](../core/family/bytes.md) without an `as_slice()` of its own
  (an `array<byte, N>`, an `inplace_vector<byte, N>`) as the copy spelled at the call, `slice<const byte>(a)`. Text: a [string](../core/string/README.md), a text slice (`string_slice`, a line of a
  [buffered_reader](buffered_reader/README.md), a piece of a string), a literal or a character array up to its first NUL
  and never past its end (an array filled to the brim has none), a C string (`const char*` or `char*`, to its NUL; a
  null pointer does not compile), a `std::string_view`, a `std::string`. They take part only for such data.
- (3–4, 7–8) Writes the one byte `b`.
- (1, 3, 5, 7) A member of the family [writer](family/writer.md) taken as the full class, the static form: the
  class's own `write` (`async_write`) called directly, and no value made for a write of a few nanoseconds. They take
  part only for a class that declares the family.
- (2, 4, 6, 8) The value [writer](writer/README.md), to which a `tracked_ptr` to a stream of the program's, a
  temporary and a callable convert at the call; an lvalue of a plain object does not.
- (1–4) Write on the calling thread, with the stream's `write`.
- (5–8) The same for a task, with the stream's `async_write`. The task keeps the data for its life: a string, a
  slice or a vector by its owner; a literal, a character array, a C string, a `std::string_view` or a
  `std::string` copied into a managed object on entry, before the task starts; the byte (7–8) in the frame. The value (6, 8) is held by the task, so
  its owner keeps the stream; a member (5, 7) is held by its own `async_write`, as that class says.

A class that derives [mixin::writer](mixin/writer/README.md) has the text and the byte forms as members,
[w.write(text)](mixin/writer/write.md), and so has the value, [writer::write](writer/write.md).

## Parameters

| Parameter | Description |
|---|---|
| `w` | the stream to write to |
| `data` | the bytes or the text to write |
| `b` | the byte to write |

## Return value

The number of bytes written, all of them, or the error of the write of `w`, as it gave it.

## Complexity

Linear in the size of the data: one write of the stream; (5–6) a copy of a text without an owner.

## Exceptions

- (1, 3) What the write of `w` throws, and (1) what the conversion of `data` to `span<const byte>` throws; none
  when both are noexcept, and then the function is declared noexcept.
- (2, 4, 6, 8) `std::logic_error` when `w` is empty (default-constructed); (6, 8) throw it at the call, before a
  task is made.
- (2, 4) What the stream behind the value throws; neither is declared noexcept, as no function over a value is
  (the class behind the table may throw).
- (5, 7) What the class's own `async_write` throws at the call: an empty handle of io, such as a
  [file](file/README.md), throws `std::logic_error`; (7) none when that is noexcept, and then the function is
  declared noexcept.
- (5–6) What the copy of a text without an owner throws.
- (5–8) What the write throws is the task's: its `co_await` rethrows it.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <string_view>

using namespace sgcl;

int main() {
    string name = "streams";
    const char* c_string = "a C string";
    std::string_view view = "a view";
    vector<byte> bytes = {byte('o'), byte('k')};

    io::write(io::stdout, "hello, ");
    io::write(io::stdout, name);
    io::write(io::stdout, byte('\n'));
    io::write(io::stdout, c_string);
    io::write(io::stdout, ", ");
    io::write(io::stdout, view);
    io::write(io::stdout, ", ");
    io::write(io::stdout, bytes);
    io::write(io::stdout, byte('\n'));

    io::buffer out;
    auto n = io::async_write(out, name.as_slice(0, 6)).wait();
    auto m = io::async_write(out, view).wait();  // copied on entry: the task keeps it
    println("{} bytes: {}", *n + *m, out.text());
}
```

Output:

```text
hello, streams
a C string, a view, ok
12 bytes: streama view
```

## See also

- [writer::write](writer/write.md): the same forms as a member of the value;
  [mixin::writer::write](mixin/writer/write.md): by name on a class
- [print](print.md), [println](println.md): formatted text on a stream
- [copy](copy.md): a whole reader into a writer
- [family::writer](family/writer.md): what `w` may be
