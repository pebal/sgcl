[sgcl](../../README.md) › [encoding](../README.md) › [quoted_printable](../quoted_printable/README.md) › [encoder](README.md)

# sgcl::encoding::quoted_printable::encoder::write, async_write

```cpp
expected<size_t, io::error> write(span<const byte> data) const;                               // (1)
async::task<expected<size_t, io::error>> async_write(const slice<const byte>& data) const;    // (2)
```

Encodes `data` into the writer under the encoder: the text of the bytes goes out at once, but a space or a tab at
the end, which waits for the next byte or for [close](close.md). What is written so is one text, whatever the
pieces.

1. Waits on this thread as the writer under it does.
2. The same in a task, over the writer's `async_write`.

A failure of the writer under it is kept for good; a write after `close()` is `io::errc::closed`. The text and the
byte of the writers of the library, `enc.write("text")`, are [io::mixin::writer](../../io/mixin/writer/README.md)'s.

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
    auto enc = encoding::quoted_printable::standard.encoder_to(out);
    println("{}", *enc.write("a = b "));
    println("'{}'", out.text());  // the space waits
    if (auto done = enc.close(); !done) println("{}", done.error().message());
    println("'{}'", out.text());
    println("{}", enc.write("x").error().message());
}
```

Output:

```text
6
'a =3D b'
'a =3D b=20'
write quoted-printable: stream closed
```

## See also

- [close, async_close](close.md)
- [encode](../quoted_printable/encode.md)
- [encoder](README.md)
