[sgcl](../../../README.md) › [net](../../README.md) › [saml](../README.md) › [replay_cache](README.md)

# sgcl::net::saml::replay_cache::clear

```cpp
void clear() const noexcept;
```

Every id dropped.

## Parameters

None.

## Return value

None.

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
    net::saml::replay_cache r;
    r.clear();
    println("{}", r.size());
}
```

Output:

```text
0
```

## See also

- [replay_cache](README.md)
