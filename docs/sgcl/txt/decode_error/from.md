[sgcl](../../README.md) › [txt](../README.md) › [decode_error](README.md)

# sgcl::txt::decode_error::from

```cpp
encoding from() const noexcept;
```

Returns the encoding the bytes were decoded from.

## Parameters

None.

## Return value

The [encoding](../encoding.md).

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
    byte bytes[] = {byte(0xAA)};
    auto e = txt::decode(bytes, txt::encoding::windows1253, txt::strict).error();
    println("{}", e.from() == txt::encoding::windows1253);
}
```

Output:

```text
true
```

## See also

- [offset](offset.md)
- [sgcl::txt::decode_error](README.md)
