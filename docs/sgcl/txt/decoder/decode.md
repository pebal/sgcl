[sgcl](../../README.md) › [txt](../README.md) › [decoder](README.md)

# sgcl::txt::decoder::decode

```cpp
string decode(span<const byte> bytes);                                      // (1)
expected<string, decode_error> decode(span<const byte> bytes, strict_t);    // (2)
```

1. Decodes the piece `bytes` of the text and returns what it completes, as UTF-8: the characters the bytes of the
   pieces before and this one make, less those cut by its end, which wait in the decoder for the next piece.
2. The same, or the first byte that means nothing in the encoding as a
   [decode_error](../decode_error/README.md), its offset counted from the first byte the decoder was given; on an
   error the decoder is left as it was before the call.

## Parameters

| Parameter | Description |
|---|---|
| `bytes` | the next piece of the text |

## Return value

1. The text the piece completes; empty when it completes nothing.
2. The same, or the error.

## Complexity

Linear in the size of the piece (and of the few bytes that waited).

## Exceptions

`length_error` when the text would be longer than a string can hold.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>
#include <sgcl/txt/encodings/japanese.h>

using namespace sgcl;

int main() {
    txt::decoder d(txt::encoding::shift_jis);
    byte first[] = {byte('a'), byte(0x93)};  // the lead byte of 日
    byte second[] = {byte(0xFA), byte('b')};
    println("[{}]", d.decode(first));
    println("[{}]", d.decode(second));
    byte bad[] = {byte(0x81), byte(0x20)};
    auto r = d.decode(bad, txt::strict);
    println("{} at {}", r.error().message(), r.error().offset());
}
```

Output:

```text
[a]
[日b]
not shift_jis at 4
```

## See also

- [finish](finish.md): the end of the text
- [txt::decode](../decode.md): a text all there
- [sgcl::txt::decoder](README.md)
