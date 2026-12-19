[sgcl](../../README.md) › [core](../README.md) › [inplace_vector](README.md)

# sgcl::inplace_vector\<T, N\>::assign_range

```cpp
template<std::ranges::input_range R>
void assign_range(R&& r);
```

Replaces the elements by those of a range whose elements convert to `T` implicitly (C++23).

## Parameters

| Parameter | Description |
|---|---|
| `r` | the range |

## Return value

None.

## Complexity

Linear in the sizes before and after.

## Exceptions

- `bad_alloc` when the range holds more than `N` elements: at once for a sized range, of any size and whatever its
  iterators, before anything changes; as its elements pass `N` for a range that is not sized (a filtered view, a
  range of one pass), the vector then holding the range's first `N` elements.
- What the copy of `T` throws.

On an exception of the copy the vector holds valid elements: the first ones replaced by the range's, the others as
they were, or, past the old size, the range's elements made so far.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/inplace_vector.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    inplace_vector<int, 6> v = {1, 2};
    list<int> l = {3, 4, 5};
    v.assign_range(l);
    println("{}", v);
}
```

Output:

```text
[3, 4, 5]
```

## See also

- [assign](assign.md)
- [append_range](append_range.md): add a range at the end
- [sgcl::inplace_vector\<T, N\>](README.md)
