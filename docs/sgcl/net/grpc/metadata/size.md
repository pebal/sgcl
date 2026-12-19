[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [metadata](README.md)

# sgcl::net::grpc::metadata::size

```cpp
size_t size() const noexcept;
```

Returns the number of fields, a key with two values counting twice.

## Parameters

None.

## Return value

The number of fields.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/grpc.h>

using namespace sgcl;

int main() {
    net::grpc::metadata m;
    m.add("a", "1").add("a", "2");
    println("{}", m.size());
}
```

Output:

```text
2
```

## See also

- [empty](../../mixin/field_map/empty.md)
- [sgcl::net::grpc::metadata](README.md)
