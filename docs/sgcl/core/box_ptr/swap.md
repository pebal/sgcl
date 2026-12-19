[sgcl](../../README.md) › [core](../README.md) › [box_ptr](README.md)

# sgcl::box_ptr\<T\>::swap

```cpp
void swap(box_ptr& o) noexcept;                      // (1)
template<class T>
void swap(box_ptr<T>& l, box_ptr<T>& r) noexcept;    // (2)
```

Exchanges the pointers of two `box_ptr`s; each keeps its form.

1. The member: this `box_ptr`'s pointer and that of `o`.
2. The free function in `sgcl`: `l.swap(r)`.

## Parameters

| Parameter | Description |
|---|---|
| `o` | the `box_ptr` to exchange with |
| `l`, `r` | the `box_ptr`s to exchange |

## Return value

None.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    box_ptr<int> a = make_tracked<int>(1);
    box_ptr<int> b = make_tracked<int>(2);
    a.swap(b);
    println("{} {}", *a, *b);

    swap(a, b);
    println("{} {}", *a, *b);
}
```

Output:

```text
2 1
1 2
```

## See also

- [operator=](operator_assign.md): stores another pointer
- [sgcl::box_ptr\<T\>](README.md)
