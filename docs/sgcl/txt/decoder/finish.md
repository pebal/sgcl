[sgcl](../../README.md) › [txt](../README.md) › [decoder](README.md)

# sgcl::txt::decoder::finish

```cpp
string finish() noexcept;                                    // (1)
expected<string, decode_error> finish(strict_t) noexcept;    // (2)
```

1. Ends the text: returns what was still waiting, a sequence cut short as `U+FFFD` — one in a multi byte encoding
   (the standard's end of the queue), one for the cut sequence (its maximal subpart) in UTF-8, one in UTF-16 (an odd
   byte, or a lead surrogate with or without one byte after it) and one in UTF-32, as [decode](../decode.md) gives
   them — and leaves the decoder afresh, nothing waiting and its offset zero, for another text.
2. The same, or the error of a sequence cut short, at the offset where it began; the decoder is afresh either way.

## Parameters

None.

## Return value

1. What the end of the text completes; empty when nothing waited.
2. The same, or the error.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::decoder d(txt::encoding::utf16le);
    byte cut[] = {byte('a'), byte(0), byte('b')};  // b without its second byte
    println("[{}]", d.decode(cut));
    println("[{}]", d.finish());
    println("{}", d.offset());
}
```

Output:

```text
[a]
[�]
0
```

## See also

- [decode](decode.md)
- [sgcl::txt::decoder](README.md)
