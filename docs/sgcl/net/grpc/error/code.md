[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [error](README.md)

# sgcl::net::grpc::error::code

```cpp
grpc::code code() const noexcept;
```

Returns the error's [code](../code.md): what a program decides by (a retry for `unavailable`, a message to the user
for `invalid_argument`).

## Parameters

None.

## Return value

The code.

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
    net::grpc::error e(net::grpc::code::unavailable, "connection refused");
    println("{}", e.code() == net::grpc::code::unavailable ? "retry" : "give up");
}
```

Output:

```text
retry
```

## See also

- [message](message.md): the code's name and the text
- [sgcl::net::grpc::error](README.md)
