[sgcl](../../../README.md) › [net](../../README.md) › [mta_sts](../README.md) › [cache](README.md)

# sgcl::net::mta_sts::cache::capacity

```cpp
size_t capacity() const noexcept;
```

How many domains the cache keeps at most, as made.

## Parameters

None.

## Return value

The capacity.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    println("{} {}", net::mta_sts::cache().capacity(), net::mta_sts::cache(5).capacity());
}
```

Output:

```text
1024 5
```

## See also

- [size](size.md), [(constructor)](cache.md)
- [cache](README.md)
