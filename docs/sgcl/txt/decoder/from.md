[sgcl](../../README.md) › [txt](../README.md) › [decoder](README.md)

# sgcl::txt::decoder::from

```cpp
encoding from() const noexcept;
```

Returns the encoding the decoder reads.

## Parameters

None.

## Return value

The encoding given to the constructor.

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
    txt::decoder d(txt::encoding::koi8_r);
    println("{}", txt::name_of(d.from()));
}
```

Output:

```text
koi8-r
```

## See also

- [offset](offset.md)
- [sgcl::txt::decoder](README.md)
