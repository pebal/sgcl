[sgcl](../../README.md) › [encoding](../README.md) › [mime](README.md)

# sgcl::encoding::mime::empty

```cpp
bool empty() const noexcept;
```

Whether there is no type: one made by the [default constructor](mime.md).

## Parameters

None.

## Return value

`true` for the empty type.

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
    println("{} {}", encoding::mime().empty(), encoding::mime("text/plain").empty());
}
```

Output:

```text
true false
```

## See also

- [(constructor)](mime.md)
- [sgcl::encoding::mime](README.md)
