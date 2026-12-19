[sgcl](../../README.md) › [core](../README.md) › [vector](README.md)

# sgcl::vector\<T\>::assign_range

```cpp
template<std::ranges::input_range R>
void assign_range(R&& r);
```

Replaces the elements with those of the range `r`, each made from what the range gives (C++23). The elements of
`r` convert to `T`; `r` is not this vector. Within the capacity the old elements are assigned and the rest built or
destroyed; past it a fresh buffer is filled. The end of `r` may be a sentinel of another type than its iterator.

## Parameters

| Parameter | Description |
|---|---|
| `r` | the range of the elements |

## Return value

None.

## Complexity

Linear in the size of `r` and in the old size.

## Exceptions

- `length_error` when the size would pass `max_size()`.
- What the construction and the assignment of `T` from an element of `r` throw, and the iteration of `r`.

After a throw the vector holds the elements assigned and appended before it, each destroyed once.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/ranges.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    vector<int> v = {9, 9, 9, 9};
    v.assign_range(views::iota(1, 3));
    println("{}", v);
    v.assign_range(vector<int>{5, 6, 7});
    println("{}", v);
}
```

Output:

```text
[1, 2]
[5, 6, 7]
```

## See also

- [assign](assign.md): copies of a value, two iterators, a list
- [sgcl::vector\<T\>](README.md)
