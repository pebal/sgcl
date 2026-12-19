[sgcl](../../README.md) › [encoding](../README.md) › [base64](../base64/README.md)

# sgcl::encoding::base64::encoder

```cpp
#include <sgcl/encoding/base64.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    class base64 {
    public:
        class encoder;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::encoding::base64::encoder` is a writer whose bytes go out encoded to another writer: Go's
`base64.NewEncoder`, made by a codec's [encoder_to](../mixin/binary_text/encoder_to.md) with the codec's alphabet
and padding. A [write](write.md) encodes the whole groups it has and writes them to the writer under it; the bytes
short of a group wait for the next write; [close](close.md) writes the last group with its padding. It is an
`io::family::writer` and an `io::family::closer`, with `write`, `close` and their async forms, so it goes wherever io takes a writer:
`io::copy(armored, file)`, an `io::writer` field.

`close()` leaves the writer under it open, as Go's does, since what is written around the base64 usually goes
on: a PEM block's end line, a MIME part's boundary.

## Rules

- An encoder is a handle: one word, a tracked word to the stream's state, made by the codec
  (`encoding::base64::encoder armored = encoding::base64::standard.encoder_to(w);`) and shared by its copies
  ([operator==](operator_cmp.md) says whether two are the same). A default-constructed one holds none (`!armored`):
  `operator bool` and `==` work on it, and every other operation, those of
  [io::mixin::writer](../../io/mixin/writer/README.md) included, throws `std::logic_error` at the call, an async
  form before its task is made.
- A stream made of one (`io::writer w = armored;`, `io::copy`) binds the state, so the handle may go first.
- The state is a managed object that holds its block, 8 KB of `array<byte, N>` as io's buffers are, and the
  writer under it. Nothing is written when it dies: an encoder dropped without `close()` loses its last group.
- A failure of the writer under it is kept for good, as Go's encoder keeps it: the group being written went with
  it, so every later `write` and `close` reports that failure rather than going on without those bytes. A write
  after `close()` is `io::errc::closed`.
- One thread or task at a time, as on any stream; a write waits as the writer under it does.

## How it works

Every operation reaches the stream's state through the handle's one word, and its test for an empty handle is one
comparison of that word with null, on the word the call loads anyway. The throw is a call out of line, which an
operation on a handle that holds a stream never makes: measured on writes of 256 bytes and of 64 KB, neither is
slower for the test.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](base64-encoder.md) | an encoder that holds none, or a copy that shares the stream |
| `(destructor)` | drops the handle; the state is left to the collector, and nothing is written |
| `operator=` | the handle of another encoder: both share its stream |

#### Output

| Function | Description |
|---|---|
| [write, async_write](write.md) | encodes bytes into the writer under it |
| [close, async_close](close.md) | writes the last group; the writer under it stays open |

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
    io::buffer out;
    out.write("-----BEGIN DATA-----\n");
    encoding::base64::encoder armored = encoding::base64::standard.encoder_to(out);
    armored.write("hello, ");
    armored.write("world!");
    // the last group and its padding
    if (auto done = armored.close(); !done) println("{}", done.error().message());
    out.write("\n-----END DATA-----\n");
    print(out.text());
}
```

Output:

```text
-----BEGIN DATA-----
aGVsbG8sIHdvcmxkIQ==
-----END DATA-----
```

## See also

- [encoder_to](../mixin/binary_text/encoder_to.md): the encoder of a codec
- [base64::decoder](../base64-decoder/README.md): the other way
- [io streams](../../io/README.md)
- [sgcl::encoding::base64](../base64/README.md)
