[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [metadata](README.md)

# sgcl::net::grpc::metadata::metadata

```cpp
metadata() noexcept;                    // (1)
metadata(const metadata& other);        // (2), implicitly declared
metadata(metadata&& other) noexcept;    // (3), implicitly declared
```

1. Metadata with no field.
2. A copy of `other`: its fields, in their order; the two are apart from then on.
3. The fields of `other` taken.

## Parameters

| Parameter | Description |
|---|---|
| `other` | the metadata copied or moved |

## Complexity

- (1), (3) Constant.
- (2) Linear in the fields.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/grpc.h>

using namespace sgcl;

int main() {
    net::grpc::metadata a;
    a.add("tenant", "acme");
    net::grpc::metadata b = a;
    b.add("tenant", "globex");
    println("{} {}", a.size(), b.size());
}
```

Output:

```text
1 2
```

## See also

- [add](add.md): a field added
- [sgcl::net::grpc::metadata](README.md)
