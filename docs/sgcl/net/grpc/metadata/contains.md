[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [metadata](README.md)

# sgcl::net::grpc::metadata::contains

```cpp
bool contains(string_view key) const noexcept;
```

Checks whether the key has a value, compared without case.

## Parameters

| Parameter | Description |
|---|---|
| `key` | the key |

## Return value

`true` when it has one.

## Complexity

Linear in the fields.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/grpc.h>

using namespace sgcl;

int main() {
    net::grpc::metadata m;
    m.add("client-version", "2.1");
    println("{} {}", m.contains("Client-Version"), m.contains("cookie"));
}
```

Output:

```text
true false
```

## See also

- [get](get.md)
- [sgcl::net::grpc::metadata](README.md)
