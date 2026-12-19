[sgcl](../../README.md) › [encoding](../README.md) › [hex](../hex/README.md)

# sgcl::encoding::hex::encoder

```cpp
#include <sgcl/encoding/hex.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    class hex {
    public:
        class encoder;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::encoding::hex::encoder` is a writer whose bytes go out as lower-case hexadecimal digits to another
writer: Go's `hex.NewEncoder`, made by [hex::encoder_to](../hex/encoder_to.md). A byte is a whole group, so a
[write](write.md) writes the digits of every byte it is given to the writer under it, and nothing
waits; [close](close.md) ends the encoder. It declares `io::family::writer` and `io::family::closer`, with
`write`, `close` and their async forms, so it goes wherever io takes a writer: `io::copy(digits, file)`, an `io::writer` field.

`close()` leaves the writer under it open, as the encoders of [base64](../base64-encoder/README.md) do; Go's hex encoder
has no `Close`.

## Rules

- An encoder is a handle: one word, a tracked word to the stream's state, made by `hex::encoder_to`
  (`encoding::hex::encoder digits = encoding::hex::encoder_to(w);`) and shared by its copies
  ([operator==](operator_cmp.md) says whether two are the same). A default-constructed one holds none (`!digits`):
  `operator bool` and `==` work on it, and every other operation, those of
  [io::mixin::writer](../../io/mixin/writer/README.md) included, throws `std::logic_error` at the call, an async
  form before its task is made.
- A stream made of one (`io::writer w = digits;`, `io::copy`) binds the state, so the handle may go first.
- The state is a managed object that holds its block, 8 KB of `array<byte, N>` as io's buffers are, and the
  writer under it.
- A failure of the writer under it is kept for good: the digits being written went with it, so every later
  `write` and `close` reports that failure rather than going on without those bytes. A write
  after `close()` is `io::errc::closed`.
- One thread or task at a time, as on any stream; a write waits as the writer under it does.

## How it works

Every operation reaches the stream's state through the handle's one word, and its test for an empty handle is one
comparison of that word with null, on the word the call loads anyway. The throw is a call out of line, which an
operation on a handle that holds a stream never makes.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](hex-encoder.md) | an encoder that holds none, or a copy that shares the stream |
| `(destructor)` | drops the handle; the state is left to the collector, and nothing is written |
| `operator=` | the handle of another encoder: both share its stream |

#### Output

| Function | Description |
|---|---|
| [write, async_write](write.md) | encodes bytes into the writer under it |
| [close, async_close](close.md) | ends the encoder; the writer under it stays open |

#### Observers

| Function | Description |
|---|---|
| [is_closed](is_closed.md) | whether the encoder was closed |
| [operator bool](operator_bool.md) | whether the handle holds a stream |

#### From io::mixin::writer

The text and the copies of every writer of the library ([io::mixin::writer](../../io/mixin/writer/README.md)), through the
encoder's own write.

| Function | Description |
|---|---|
| [write](../../io/mixin/writer/write.md), [async_write](../../io/mixin/writer/write.md) | a text (a string, a literal, a `std::string_view`) or a byte |
| [copy_from](../../io/mixin/writer/copy_from.md), [async_copy_from](../../io/mixin/writer/copy_from.md) | a reader to its end |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | whether two handles share one stream |

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer packet;
    packet.write("\x01\x02\xFE\xFF");
    io::buffer out;
    encoding::hex::encoder digits = encoding::hex::encoder_to(out);
    println("{} bytes", *io::copy(digits, packet));
    if (auto done = digits.close(); !done) println("{}", done.error().message());
    println(out.text());
}
```

Output:

```text
4 bytes
0102feff
```

## See also

- [encoder_to](../hex/encoder_to.md): the encoder
- [hex::decoder](../hex-decoder/README.md): the other way
- [io streams](../../io/README.md)
- [sgcl::encoding::hex](../hex/README.md)
