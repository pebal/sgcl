[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [channel](README.md)

# sgcl::net::grpc::channel::operator bool

```cpp
explicit operator bool() const noexcept;
```

Checks whether the handle holds a channel: `false` for one made by the default constructor.

## Parameters

None.

## Return value

`true` when it holds one.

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
    net::grpc::channel none;
    net::grpc::channel ch("http://localhost:50051");
    println("{} {}", static_cast<bool>(none), static_cast<bool>(ch));
}
```

Output:

```text
false true
```

## See also

- [(constructor)](channel.md)
- [sgcl::net::grpc::channel](README.md)
