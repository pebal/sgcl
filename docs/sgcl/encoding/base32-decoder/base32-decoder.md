[sgcl](../../README.md) › [encoding](../README.md) › [base32](../base32/README.md) › [decoder](README.md)

# sgcl::encoding::base32::decoder::decoder

```cpp
decoder() noexcept;                        // (1)
decoder(const decoder& other) noexcept;    // (2)
```

1. A decoder that holds no stream: `!d` is `true`; `operator bool` and `==` work on it, and every other operation
   throws `std::logic_error` at the call, an async form before its task is made. A decoder with a stream is made by
   a codec's [decoder_from](../mixin/binary_text/decoder_from.md).
2. A handle of the stream `other` holds: the two are one decoder, and what one reads the other does not.

## Parameters

| Parameter | Description |
|---|---|
| `other` | the decoder whose stream is shared |

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::base32::decoder none;
    println("{}", !none);

    io::buffer text;
    text.write("NBSWY3DP");
    encoding::base32::decoder plain = encoding::base32::standard.decoder_from(text);
    encoding::base32::decoder copy = plain;
    array<byte, 3> first;
    plain.read(first);
    println("{}", copy.read_all_text().value());
}
```

Output:

```text
true
lo
```

## See also

- [decoder_from](../mixin/binary_text/decoder_from.md): a decoder with a stream
- [operator==](operator_cmp.md): whether two handles share one stream
- [sgcl::encoding::base32::decoder](README.md)
