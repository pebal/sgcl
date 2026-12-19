[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [server](README.md)

# sgcl::net::grpc::operator==, operator!= (sgcl::net::grpc::server)

```cpp
friend bool operator==(const server& a, const server& b) noexcept;
```

Checks whether `a` and `b` are handles of the same server. Two handles that hold none are equal. `a != b` is
`!(a == b)`, rewritten by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the handles to compare |

## Return value

`true` when the two hold the same server.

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
    net::grpc::server a;
    net::grpc::server copy = a;
    net::grpc::server b;
    println("{} {}", a == copy, a == b);
}
```

Output:

```text
true false
```

## See also

- [(constructor)](server.md)
- [sgcl::net::grpc::server](README.md)
