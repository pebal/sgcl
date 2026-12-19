[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [tsig_key](README.md)

# sgcl::net::dns::tsig_key::name

```cpp
string name() const;
```

The key's name, as it was given.

## Parameters

None.

## Return value

The name.

## Complexity

Constant.

## Exceptions

`std::logic_error` when the key is an empty handle (default-constructed).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    println("{}", net::dns::tsig_key::generate("ddns.example.test.").name());
}
```

Output:

```text
ddns.example.test.
```

## See also

- [algorithm](algorithm.md)
- [tsig_key](README.md)
