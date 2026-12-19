[sgcl](../../../README.md) › [net](../../README.md) › [saml](../README.md) › [replay_cache](README.md)

# sgcl::net::saml::replay_cache::replay_cache

```cpp
explicit replay_cache(size_t capacity = 100000);         // (1)
replay_cache(const replay_cache&) noexcept = default;    // (2), implicitly declared
```

1. An empty cache of at most `capacity` ids (0 counts as 1). A full cache, once its expired ids have left, refuses a
   new id: the [service_provider](../service_provider/README.md) answers `net::errc::saml_replay_cache_full`, and no
   id it holds leaves before it expires, so that no taken assertion becomes a replay that is taken again.
2. A handle of the same cache.

## Parameters

| Parameter | Description |
|---|---|
| `capacity` | the most ids held |

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/saml.h>

using namespace sgcl;

int main() {
    net::saml::replay_cache a(1000);
    auto b = a;
    println("{}", a == b);
}
```

Output:

```text
true
```

## See also

- [replay_cache](README.md)
