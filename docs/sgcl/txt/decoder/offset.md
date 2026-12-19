[sgcl](../../README.md) › [txt](../README.md) › [decoder](README.md)

# sgcl::txt::decoder::offset

```cpp
size_t offset() const noexcept;
```

Returns how many bytes the decoder has been given since it was made or last [finished](finish.md): where the next
piece begins in the stream, which is what the offset of a strict decoding's error counts from.

## Parameters

None.

## Return value

The bytes taken so far.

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
    txt::decoder d(txt::encoding::utf8);
    byte piece[] = {byte('a'), byte('b'), byte('c')};
    d.decode(piece);
    d.decode(piece);
    println("{}", d.offset());
}
```

Output:

```text
6
```

## See also

- [from](from.md), [finish](finish.md)
- [sgcl::txt::decoder](README.md)
