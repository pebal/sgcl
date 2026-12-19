[sgcl](../../../README.md) › [net](../../README.md) › [mta_sts](../README.md) › [cache](README.md)

# sgcl::net::mta_sts::cache::cache

```cpp
explicit cache(size_t capacity = 1024) noexcept;    // (1)
cache(const cache&) noexcept = default;             // (2), implicitly declared
```

1. An empty cache of at most `capacity` domains; 0 keeps none.
2. A handle of the same cache.

## Parameters

| Parameter | Description |
|---|---|
| `capacity` | the most domains kept |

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
    net::mta_sts::cache c(10);
    net::mta_sts::cache same = c;
    println("{} {}", same.capacity(), same == c);
}
```

Output:

```text
10 true
```

## See also

- [capacity](capacity.md)
- [cache](README.md)
