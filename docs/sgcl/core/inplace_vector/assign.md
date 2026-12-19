[sgcl](../../README.md) › [core](../README.md) › [inplace_vector](README.md)

# sgcl::inplace_vector\<T, N\>::assign

```cpp
void assign(size_type n, const T& value);       // (1)
template<std::input_iterator InputIt>
void assign(InputIt first, InputIt last);       // (2)
void assign(std::initializer_list<T> ilist);    // (3)
```

Replaces the elements.

1. `n` copies of `value`.
2. The elements of `[first, last)`.
3. The elements of the list.

## Parameters

| Parameter | Description |
|---|---|
| `n` | the number of copies, at most `N` |
| `value` | the value to copy |
| `first, last` | the elements |
| `ilist` | the elements |

## Return value

None.

## Complexity

Linear in the sizes before and after.

## Exceptions

- `bad_alloc` when the new elements are more than `N`: at once for (1), (3) and (2) with iterators that measure
  their distance (a pointer, a `vector`'s), before anything changes, a count up to `SIZE_MAX` included; as they
  pass `N` for other iterators (a `list`'s, a range of one pass), and [assign_range](assign_range.md) measures a
  sized range by its size.
- What the copy of `T` throws.

On an exception the vector holds valid elements, some of them assigned.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/inplace_vector.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    inplace_vector<int, 6> v = {1, 2, 3};
    v.assign(4, 9);
    println("{}", v);
    vector<int> w = {5, 6};
    v.assign(w.begin(), w.end());
    println("{}", v);
    v.assign({7});
    println("{}", v);
}
```

Output:

```text
[9, 9, 9, 9]
[5, 6]
[7]
```

## See also

- [assign_range](assign_range.md): replace the elements by a range
- [operator=](operator_assign.md)
- [sgcl::inplace_vector\<T, N\>](README.md)
