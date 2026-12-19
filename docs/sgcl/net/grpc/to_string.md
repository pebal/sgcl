[sgcl](../../README.md) › [net](../README.md) › [grpc](README.md)

# sgcl::net::grpc::to_string

```cpp
#include <sgcl/net/grpc/error.h>   // or <sgcl/net/grpc.h>

namespace sgcl::net::grpc {
    string to_string(code c);
}
```

Returns the name of a [code](code.md) as gRPC writes it, in capitals with underscores: `OK`, `NOT_FOUND`,
`DEADLINE_EXCEEDED`. A number no code has (a value cast from an integer) is `CODE(n)`.

## Parameters

| Parameter | Description |
|---|---|
| `c` | the code |

## Return value

The name.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/grpc.h>

using namespace sgcl;

int main() {
    for (int n : range(3)) {
        println("{}", net::grpc::to_string(net::grpc::code(n)));
    }
    println("{}", net::grpc::to_string(net::grpc::code(42)));
}
```

Output:

```text
OK
CANCELLED
UNKNOWN
CODE(42)
```

## See also

- [code](code.md)
- [error::message](error/message.md): the name and the text together
- [sgcl::net::grpc](README.md)
