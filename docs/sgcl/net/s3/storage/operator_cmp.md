[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [storage](README.md)

# sgcl::net::s3::storage::operator_cmp

```cpp
friend bool operator==(const storage& a, const storage& b) noexcept;
```

Whether two handles are the same storage.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the handles |

## Return value

`true` for the same storage.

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
    auto a = net::s3::storage::memory();
    auto b = a;
    println("{} {}", a == b, a == net::s3::storage::memory());
}
```

Output:

```text
true false
```

## See also

- [storage](README.md)
