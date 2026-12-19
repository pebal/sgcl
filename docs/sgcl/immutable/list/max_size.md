[sgcl](../../README.md) › [immutable](../README.md) › [list](README.md)

# sgcl::immutable::list\<T\>::max_size

```cpp
constexpr size_type max_size() const noexcept;
```

Returns the largest number of elements a list may hold: the largest `ptrdiff_t` divided by the size of a cell, the
element and the link to the next cell, as `std::list` answers it, so that the distance between two iterators is a
`difference_type`. It is never reached: every element is a cell of its own, made by the operation that adds it, so
the memory of the machine ends long before it, and no operation checks it.

## Parameters

None.

## Return value

The largest number of elements.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/immutable.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    immutable::list<int> l = {1, 2, 3};
    println("{}", l.max_size());
}
```

Output:

```text
576460752303423487
```

## See also

- [size](size.md): the number of elements
- [sgcl::immutable::list\<T\>](README.md)
