[sgcl](../../README.md) › [hash](../README.md) › [rendezvous](README.md)

# sgcl::hash::rendezvous::empty

```cpp
bool empty() const noexcept;
```

Checks whether there are no nodes, when [pick](pick.md) gives none.

## Parameters

None.

## Return value

`true` when there are no nodes.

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
    println("{}", r.empty());
    r.add("a");
    println("{}", r.empty());
}
```

Output:

```text
true
false
```

## See also

- [size](size.md)
- [sgcl::hash::rendezvous](README.md)
