[sgcl](../../README.md) › [core](../README.md) › [forward_list](README.md)

# sgcl::forward_list\<T\>::prepend_range

```cpp
template<std::ranges::input_range R>
void prepend_range(R&& r);
```

Inserts the elements of the range `r` at the front, in their order (C++23): the first element of `r` becomes the
first of the forward_list. The elements of `r` convert to `T`; `r` is not this forward_list. The end of `r` may be a
sentinel of
another type than its iterator.

## Parameters

| Parameter | Description |
|---|---|
| `r` | the range of the elements |

## Return value

None.

## Complexity

Linear in the size of `r`.

## Exceptions

- What the construction of `T` from an element of `r` throws, and the iteration of `r`.

The nodes are made first and linked after the last one: a throw leaves the list as it was.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/ranges.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    forward_list<int> c = {4, 5};
    c.prepend_range(views::iota(1, 4));
    println("{}", c);
}
```

Output:

```text
[1, 2, 3, 4, 5]
```

## See also

- [insert_range_after](insert_range_after.md): after any element
- [push_front](push_front.md): one element
- [sgcl::forward_list\<T\>](README.md)
