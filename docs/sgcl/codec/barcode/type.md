[sgcl](../../README.md) › [codec](../README.md) › [barcode](README.md)

# sgcl::codec::barcode::type

```cpp
kind type() const noexcept;
```

The symbology of the barcode, a value of [kind](../barcode-kind.md).

## Parameters

None.

## Return value

The symbology.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/codec.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    println("{}", codec::barcode::ean8("9638507")->type() == codec::barcode::kind::ean8);
}
```

Output:

```text
true
```

## See also

- [kind](../barcode-kind.md)
- [sgcl::codec::barcode](README.md)
