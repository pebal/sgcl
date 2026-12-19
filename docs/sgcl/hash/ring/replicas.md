[sgcl](../../README.md) › [hash](../README.md) › [ring](README.md)

# sgcl::hash::ring::replicas

```cpp
size_t replicas() const noexcept;
```

The points a node of weight 1 has on the ring, as the ring was made with.

## Parameters

None.

## Return value

The number of points.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/hash.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    hash::ring r(40);
    println("{}", r.replicas());
}
```

Output:

```text
40
```

## See also

- [(constructor)](ring.md)
- [sgcl::hash::ring](README.md)
