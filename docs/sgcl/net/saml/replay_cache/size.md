[sgcl](../../../README.md) › [net](../../README.md) › [saml](../README.md) › [replay_cache](README.md)

# sgcl::net::saml::replay_cache::size

```cpp
size_t size() const noexcept;
```

The ids held, the expired ones not yet swept among them.

## Parameters

None.

## Return value

The count.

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
    println("{}", net::saml::replay_cache().size());
}
```

Output:

```text
0
```

## See also

- [replay_cache](README.md)
