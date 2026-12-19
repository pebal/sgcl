[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [error](README.md)

# sgcl::net::s3::error::status

```cpp
int status() const noexcept;
```

The HTTP status of the answer; 0 for a failure of the transport, and for an error the client found before sending (`InvalidObjectName`).

## Parameters

None.

## Return value

The status.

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
    println("{}", net::s3::error("AccessDenied", "Access Denied", 403).status());
}
```

Output:

```text
403
```

## See also

- [error](README.md)
