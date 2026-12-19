[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [tsig_key](README.md)

# sgcl::net::dns::tsig_key::operator bool

```cpp
explicit operator bool() const noexcept;
```

Whether the handle holds a key: false for a default-constructed one.

## Parameters

None.

## Return value

`true` for a key.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    println("{} {}", bool(net::dns::tsig_key()), bool(net::dns::tsig_key::generate("k.")));
}
```

Output:

```text
false true
```

## See also

- [(constructor)](dns-tsig_key.md)
- [tsig_key](README.md)
