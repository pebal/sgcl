[sgcl](../../README.md) › [hash](../README.md) › [rendezvous](README.md)

# sgcl::hash::rendezvous::nodes

```cpp
vector<pair<string, double>> nodes() const;
```

The nodes and their weights, in the order they were first added.

## Parameters

None.

## Return value

The names and the weights, a new vector.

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
    r.add("b");
    r.add("a", 2);
    for (auto [node, weight] : r.nodes()) {
        println("{} {}", node, weight);
    }
}
```

Output:

```text
b 1
a 2
```

## See also

- [add](add.md)
- [sgcl::hash::rendezvous](README.md)
