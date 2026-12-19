[sgcl](../../README.md) › [encoding](../README.md) › [xpath](README.md)

# sgcl::encoding::xpath::type

```cpp
result_type type() const noexcept;
```

The type of the expression's value, known when it was compiled: a node-set, a boolean, a number or a string
([result_type](../xpath-result_type.md)). Only a node-set has nodes for [select and nodes](select.md); every type has a
value for [string_of](string_of.md) and its kin.

## Parameters

None.

## Return value

The type.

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
    println(encoding::xpath("//a | //b").type() == encoding::xpath::result_type::node_set);
    println(encoding::xpath("string-length('abc')").type() == encoding::xpath::result_type::number);
}
```

Output:

```text
true
true
```

## See also

- [sgcl::encoding::xpath](README.md)
