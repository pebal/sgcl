[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [error](README.md)

# sgcl::net::s3::error::transport

```cpp
const optional<io::error>& transport() const noexcept;
```

The transport's error (a connection refused, TLS, a timeout); none for an answer of the service.

## Parameters

None.

## Return value

The error, or none.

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
    net::s3::error e("NoSuchKey", "", 404);
    println("{}", e.transport().has_value());
}
```

Output:

```text
false
```

## See also

- [error](README.md)
