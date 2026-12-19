[sgcl](../../../README.md) › [net](../../README.md) › [saml](../README.md) › [replay_cache](README.md)

# sgcl::net::saml::replay_cache::operator==

```cpp
friend bool operator==(const replay_cache& a, const replay_cache& b) noexcept;
```

Whether two handles are the same cache.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the handles |

## Return value

`true` for the same cache.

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
    net::saml::replay_cache a;
    println("{}", a == net::saml::replay_cache());
}
```

Output:

```text
false
```

## See also

- [replay_cache](README.md)
