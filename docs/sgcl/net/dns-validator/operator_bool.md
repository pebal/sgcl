[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [validator](README.md)

# sgcl::net::dns::validator::operator bool

```cpp
explicit operator bool() const noexcept;
```

Whether the handle holds a validator: true for every validator a constructor made.

## Parameters

None.

## Return value

`true` for a validator.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::dns::validator v;
    println("{}", bool(v));
}
```

Output:

```text
true
```

## See also

- [(constructor)](dns-validator.md)
- [validator](README.md)
