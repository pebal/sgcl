[sgcl](../../README.md) › [hash](../README.md) › [rendezvous](README.md)

# sgcl::hash::rendezvous::clone

```cpp
rendezvous clone() const;
```

A rendezvous of the same nodes that changes on its own: a copy shares the nodes, a clone copies them.

## Parameters

None.

## Return value

The new rendezvous.

## Complexity

Linear in the nodes.

## Exceptions

None.

## Example

```cpp
#include <sgcl/hash.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    hash::rendezvous r;
    r.add("a");
    auto shared = r;
    auto own = r.clone();
    r.add("b");
    println("{} {}", shared.size(), own.size());
}
```

Output:

```text
2 1
```

## See also

- [sgcl::hash::rendezvous](README.md)
