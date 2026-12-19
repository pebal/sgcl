[sgcl](../../README.md) › [encoding](../README.md) › [hex](../hex/README.md) › [encoder](README.md)

# sgcl::encoding::hex::encoder::write, async_write

```cpp
expected<size_t, io::error> write(span<const byte> data) const;                               // (1)
async::task<expected<size_t, io::error>> async_write(const slice<const byte>& data) const;    // (2)
```

Writes the lower-case digits of `data` to the writer under the encoder, through the encoder's block of 8 KB. A
byte is a whole group: every digit of `data` is written before the call returns, and nothing waits for
[close](close.md).

1. Waits on this thread as the writer under it does.
2. The same in a task, `co_await digits.async_write(data)`, over the writer's `async_write`.

A failure of the writer under it is kept for good: this write and every later `write` and `close` report it. A
write after `close()` is `io::errc::closed`. The text and the byte of the writers of the library,
`digits.write("text")`, are [io::mixin::writer](../../io/mixin/writer/README.md)'s, through this one.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the bytes to encode: (1) the caller's memory, any contiguous bytes (an array on the stack, a `vector<byte>`, a `std::vector`, a slice), nothing of it kept once the call returns; (2) a slice, which the task holds, and its owner with it, until it ends |

## Return value

`data.size()`, or the `io::error` of the writer under it, or `io::errc::closed`.

## Complexity

Linear in the size of `data`.

## Exceptions

- (1–2) `std::logic_error` when the handle is empty (default-constructed); (2) throws it at the call, before a task
  is made.
- (1) What the write of the writer under it throws; the writers of the library throw nothing.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer out;
    encoding::hex::encoder digits = encoding::hex::encoder_to(out);
    vector<byte> header = {byte(0xFF), byte(0xD8), byte(0xFF), byte(0xE0)};
    println("{}", *digits.write(header));
    println("{}", out.text());
    if (auto done = digits.close(); !done) println("{}", done.error().message());
    println("{}", digits.write("x").error().message());
}
```

Output:

```text
4
ffd8ffe0
write hex: stream closed
```

## See also

- [close, async_close](close.md): the end of the encoder
- [encode](../hex/encode.md): the digits at once
- [sgcl::encoding::hex::encoder](README.md)
