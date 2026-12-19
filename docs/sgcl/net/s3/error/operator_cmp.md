[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [error](README.md)

# sgcl::net::s3::error::operator==

```cpp
friend bool operator==(const error& a, const error& b) noexcept;
```

Whether two errors are the same: their codes, messages, statuses, resources and request ids, and for the transport's, their codes.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the errors |

## Return value

`true` when they are the same.

## Complexity

Linear in the texts.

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
    net::s3::error a("NoSuchKey", "x", 404), b("NoSuchKey", "x", 404);
    println("{}", a == b);
}
```

Output:

```text
true
```

## See also

- [error](README.md)
