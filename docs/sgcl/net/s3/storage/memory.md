[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [storage](README.md)

# sgcl::net::s3::storage::memory

```cpp
static storage memory();
```

An empty storage in memory: for tests and caches; what it holds goes with the last handle.

## Parameters

None.

## Return value

The storage.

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

- [directory](directory.md)
- [storage](README.md)
