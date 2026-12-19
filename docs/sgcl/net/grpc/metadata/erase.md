[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [metadata](README.md)

# sgcl::net::grpc::metadata::erase

```cpp
metadata& erase(string_view key) noexcept;
```

Drops every field of the key.

## Parameters

| Parameter | Description |
|---|---|
| `key` | the key |

## Return value

`*this`.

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
    m.add("a", "1").add("b", "2").add("a", "3");
    m.erase("a");
    println("{}", m.size());
}
```

Output:

```text
1
```

## See also

- [set](set.md)
- [sgcl::net::grpc::metadata](README.md)
