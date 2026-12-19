[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [storage](README.md)

# sgcl::net::s3::storage::is_memory

```cpp
bool is_memory() const noexcept;
```

Whether the storage is in memory.

## Parameters

None.

## Return value

`true` for one of [memory](memory.md).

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
    println("{}", net::s3::storage::memory().is_memory());
}
```

Output:

```text
true
```

## See also

- [storage](README.md)
