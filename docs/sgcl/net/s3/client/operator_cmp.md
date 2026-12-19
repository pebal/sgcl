[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [client](README.md)

# sgcl::net::s3::client::operator==

```cpp
friend bool operator==(const client& a, const client& b) noexcept;
```

Whether two handles are the same client.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the handles |

## Return value

`true` for the same client.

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
    net::s3::client a("http://127.0.0.1:9000");
    net::s3::client b = a;
    println("{} {}", a == b, a == net::s3::client("http://127.0.0.1:9000"));
}
```

Output:

```text
true false
```

## See also

- [client](README.md)
