[sgcl](../../README.md) › [hash](../README.md) › [rendezvous](README.md)

# sgcl::hash::operator==, operator!= (sgcl::hash::rendezvous)

```cpp
friend bool operator==(const rendezvous& a, const rendezvous& b) noexcept;
```

Checks whether `a` and `b` are handles of the same rendezvous: copies of one handle, which share its nodes, not two made
apart or one and its [clone](clone.md), however equal their nodes. `a != b` is `!(a == b)`, rewritten by the
compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the handles to compare |

## Return value

`true` when the two share one state; `false` otherwise.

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
    r.add("cache-a");
    hash::rendezvous copy = r;
    hash::rendezvous twin = r.clone();
    println("{} {} {}", r == copy, r == twin, r != twin);
}
```

Output:

```text
true false true
```

## See also

- [clone](clone.md)
- [sgcl::hash::rendezvous](README.md)
