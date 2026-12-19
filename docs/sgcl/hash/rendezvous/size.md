[sgcl](../../README.md) › [hash](../README.md) › [rendezvous](README.md)

# sgcl::hash::rendezvous::size

```cpp
size_t size() const noexcept;
```

The number of nodes.

## Parameters

None.

## Return value

The number of nodes.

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
    hash::rendezvous r;
    r.add("a");
    r.add("b");
    println("{}", r.size());
}
```

Output:

```text
2
```

## See also

- [empty](empty.md)
- [sgcl::hash::rendezvous](README.md)
