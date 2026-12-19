[sgcl](../../README.md) › [core](../README.md) › [deque](README.md)

# sgcl::deque\<T\>::prepend_range

```cpp
template<std::ranges::input_range R>
void prepend_range(R&& r);
```

Inserts the elements of the range `r` at the front, in their order (C++23): the first element of `r` becomes the
first of the deque. The elements of `r` convert to `T`; `r` is not this deque. The end of `r` may be a sentinel of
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

- `length_error` when the size would pass `max_size()`.
- What the construction of `T` from an element of `r` throws, and the iteration of `r`.

The elements made before a throw are destroyed again: the container is as it was before the call when it
reallocates, and consistent, every element destroyed once, otherwise.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/ranges.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    deque<int> c = {4, 5};
    c.prepend_range(views::iota(1, 4));
    println("{}", c);
}
```

Output:

```text
[1, 2, 3, 4, 5]
```

## See also

- [append_range](append_range.md): at the end
- [push_front](push_front.md): one element
- [sgcl::deque\<T\>](README.md)
