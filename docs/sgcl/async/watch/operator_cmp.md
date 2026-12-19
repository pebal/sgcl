[sgcl](../../README.md) › [async](../README.md) › [watch](README.md)

# sgcl::async::operator==, operator!= (sgcl::async::watch)

```cpp
friend bool operator==(const watch& a, const watch& b) noexcept;
```

Checks whether two watches are the same cell: a copy of a watch is, another watch with an equal value is not. `!=`
is its negation, rewritten by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the watches to compare |

## Return value

`true` when `a` and `b` share their cell.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::watch<int> a(1);
    async::watch<int> b = a;
    async::watch<int> c(1);
    println("{} {}", a == b, a == c);
}
```

Output:

```text
true false
```

## See also

- [(constructor)](watch.md): a copy shares the cell
- [sgcl::async::watch\<T\>](README.md)
