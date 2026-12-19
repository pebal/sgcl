[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [server](README.md)

# sgcl::net::s3::server::operator==

```cpp
friend bool operator==(const server& a, const server& b) noexcept;
```

Whether two handles are the same server.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the handles |

## Return value

`true` for the same server.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/s3.h>

using namespace sgcl;

int main() {
    net::s3::server a(net::s3::storage::memory(), {});
    auto b = a;
    println("{}", a == b);
}
```

Output:

```text
true
```

## See also

- [server](README.md)
