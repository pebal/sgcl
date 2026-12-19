[sgcl](../../README.md) › [txt](../README.md) › [decoder](README.md)

# sgcl::txt::decoder::operator=

```cpp
decoder& operator=(const decoder& other) noexcept;    // (1)
decoder& operator=(decoder&& other) noexcept;         // (2)
```

1. Makes this decoder one in the state of `other`, cloned: the bytes waiting in `other` wait here too, and each then
   decodes without changing the other. An assignment of a decoder to itself leaves it as it was.
2. Takes the state of `other` over without copying it; `other` is empty: it decodes nothing, its encoding is UTF-8
   and its offset 0, until a decoder is assigned to it. A move of a decoder into itself leaves it as it was.

## Parameters

| Parameter | Description |
|---|---|
| `other` | the decoder whose state is cloned (1) or taken over (2) |

## Return value

`*this`.

## Complexity

Constant: (1) copies a few words, or makes the state when this decoder was empty; (2) moves one word.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::decoder d(txt::encoding::utf8);
    byte cut[] = {byte(0xE6), byte(0x97)};
    print("{}", d.decode(cut));
    txt::decoder e(txt::encoding::utf16le);
    e = d;  // the cut sequence is cloned
    byte last[] = {byte(0xA5)};
    println("{} {}", d.decode(last), e.decode(last));
    txt::decoder f(txt::encoding::utf16le);
    f = std::move(d);
    println("{} {}", txt::name_of(f.from()), d.offset());
}
```

Output:

```text
日 日
utf-8 0
```

## See also

- [(constructor)](decoder.md)
- [sgcl::txt::decoder](README.md)
