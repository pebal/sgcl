[sgcl](../../README.md) › [core](../README.md) › [inplace_vector](README.md)

# sgcl::inplace_vector\<T, N\>::emplace

```cpp
template<class... Args>
iterator emplace(const_iterator pos, Args&&... args);
```

Makes an element from `args` before `pos`. The element is made at the end and rotated into place, so `args`
may refer to an element of the vector.

## Parameters

| Parameter | Description |
|---|---|
| `pos` | where the element goes, an iterator of this vector |
| `args` | the arguments of the constructor of `T` |

## Return value

An iterator to the new element.

## Complexity

Linear in the number of elements after `pos`.

## Exceptions

- `bad_alloc` when the vector is full; nothing changes.
- What the constructor of `T` throws; nothing changes. What the move of `T` throws while the elements turn:
  every element stays valid, their order unspecified.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/inplace_vector.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    inplace_vector<pair<int, char>, 4> v = {{1, 'a'}, {3, 'c'}};
    v.emplace(v.begin() + 1, 2, 'b');
    for (auto [n, c] : v) {
        print("{}{} ", n, c);
    }
    println();
}
```

Output:

```text
1a 2b 3c 
```

## See also

- [insert](insert.md)
- [emplace_back](emplace_back.md)
- [sgcl::inplace_vector\<T, N\>](README.md)
