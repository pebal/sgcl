[sgcl](../../README.md) › [core](../README.md) › [inplace_vector](README.md)

# sgcl::inplace_vector\<T, N\>::erase

```cpp
iterator erase(const_iterator pos);                           // (1)
iterator erase(const_iterator first, const_iterator last);    // (2)
```

Removes elements: the ones after them move down, the last ones are destroyed (their slots zeroed for an element
that may hold a tracked word).

1. The element at `pos`.
2. The elements of `[first, last)`.

## Parameters

| Parameter | Description |
|---|---|
| `pos` | the element to remove |
| `first, last` | the elements to remove |

## Return value

An iterator to the element after the last one removed.

## Complexity

Linear in the number of elements after them.

## Exceptions

What the move assignment of `T` throws; every element stays valid.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/inplace_vector.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    inplace_vector<int, 8> v = {1, 2, 3, 4, 5};
    v.erase(v.begin());
    v.erase(v.begin() + 1, v.begin() + 3);
    println("{}", v);
}
```

Output:

```text
[2, 5]
```

## See also

- [erase, erase_if](erase_if.md): by value or predicate
- [clear](clear.md)
- [sgcl::inplace_vector\<T, N\>](README.md)
