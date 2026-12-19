[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [channel](README.md)

# sgcl::net::grpc::operator==, operator!= (sgcl::net::grpc::channel)

```cpp
friend bool operator==(const channel& a, const channel& b) noexcept;
```

Checks whether `a` and `b` are handles of the same channel: copies of one, not two channels to one target. Two handles
that hold none are equal. `a != b` is `!(a == b)`, rewritten by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the handles to compare |

## Return value

`true` when the two hold the same channel, or both none.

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
    net::grpc::channel a("http://localhost:50051");
    net::grpc::channel copy = a;
    net::grpc::channel b("http://localhost:50051");
    println("{} {}", a == copy, a == b);
}
```

Output:

```text
true false
```

## See also

- [(constructor)](channel.md)
- [sgcl::net::grpc::channel](README.md)
