[sgcl](../../README.md) › [txt](../README.md) › [decoder](README.md)

# sgcl::txt::decoder::decoder

```cpp
explicit decoder(encoding from) noexcept;    // (1)
decoder(const decoder& other) noexcept;      // (2)
decoder(decoder&& other) noexcept;           // (3)
```

1. Constructs a decoder of the encoding `from`, with nothing waiting and its offset zero. A multi byte encoding needs
   its tables in the program ([encodings](../encodings.md)); without them it decodes as one with no table, a byte
   above `0x7F` being `U+FFFD`.
2. A decoder of its own in the state of `other`: the bytes waiting in `other` wait in this one too, and each then
   decodes without changing the other.
3. Takes the state of `other` over without copying it; `other` is empty: it decodes nothing (its texts are empty),
   its encoding is UTF-8 and its offset 0, until a decoder is assigned to it.

## Parameters

| Parameter | Description |
|---|---|
| `from` | the encoding of the bytes |
| `other` | the decoder whose state is cloned (2) or taken over (3) |

## Complexity

Constant: (1) and (2) make the decoder's state, one managed object of a few words; (3) moves one word.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::decoder d(txt::encoding::utf16le);
    byte first[] = {byte('h'), byte(0), byte('i')};
    byte second[] = {byte(0)};
    print("{}", d.decode(first));
    auto copy = d;  // the byte waiting is cloned
    println("{}", d.decode(second));
    byte other[] = {byte(1)};
    println("{}", copy.decode(other) == "\u0169");
}
```

Output:

```text
hi
true
```

## See also

- [decode](decode.md), [finish](finish.md)
- [sgcl::txt::decoder](README.md)
