[sgcl](../../README.md) › [encoding](../README.md) › [xpath](README.md)

# sgcl::encoding::xpath::to_string

```cpp
string to_string() const noexcept;
```

The expression as it was given to [parse](parse.md).

## Parameters

None.

## Return value

The text of the expression; `/` for the default one.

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
    println(encoding::xpath().to_string());
    println(encoding::xpath("//book[ @id = 'b2' ]").to_string());
}
```

Output:

```text
/
//book[ @id = 'b2' ]
```

## See also

- [parse](parse.md)
- [sgcl::encoding::xpath](README.md)
