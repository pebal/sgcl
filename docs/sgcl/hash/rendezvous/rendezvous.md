[sgcl](../../README.md) › [hash](../README.md) › [rendezvous](README.md)

# sgcl::hash::rendezvous::rendezvous

```cpp
rendezvous();
```

Makes a rendezvous of no nodes.

## Parameters

None.

## Complexity

Constant: one managed object.

## Exceptions

None.

## Example

```cpp
#include <sgcl/hash.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    hash::rendezvous r;
    println("{} {}", r.size(), r.empty());
    println("{}", r.pick("anything").has_value());
}
```

Output:

```text
0 true
false
```

## See also

- [add](add.md)
- [sgcl::hash::rendezvous](README.md)
