[sgcl](../../README.md) › [core](../README.md) › [box](README.md)

# sgcl::box\<T\>::swap

```cpp
void swap(box& o) noexcept(/* see below */);                  // (1)
template<class T>
void swap(box<T>& a, box<T>& b) noexcept(/* see below */);    // (2)
```

Exchanges the values of two `box`es; each `box` keeps its place.

1. The member: this value and that of `o`, by the `swap` of `T`. Two `box`es in unmanaged memory exchange their
   objects instead, with no work of `T`.
2. The free function in `sgcl`: `a.swap(b)`.

- (1–2) Take part only when `T` is swappable, and are noexcept when its `swap` is.

## Parameters

| Parameter | Description |
|---|---|
| `o` | the `box` to exchange with |
| `a`, `b` | the `box`es to exchange |

## Return value

None.

## Complexity

Constant, and the `swap` of `T`.

## Exceptions

What the `swap` of `T` throws; none when it is noexcept.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    box<string> left(string("left"));
    box<string> right(string("right"));
    left.swap(right);
    println("{} {}", *left, *right);

    swap(left, right);
    println("{} {}", *left, *right);
}
```

Output:

```text
right left
left right
```

## See also

- [operator=](operator_assign.md): assigns the value
- [sgcl::box\<T\>](README.md)
