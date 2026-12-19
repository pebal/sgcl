[sgcl](../../README.md) › [core](../README.md) › [deque](README.md)

# sgcl::deque\<T\>::append_range

```cpp
template<std::ranges::input_range R>
void append_range(R&& r);
```

Appends the elements of the range `r`, each made from what the range gives (C++23). The elements of `r` convert
to `T`; `r` is not this deque. The end of `r` may be a sentinel of another type than its iterator.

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
    deque<string> c = {"a"};
    c.append_range(vector<string>{"b", "c"});
    println("{}", c);
}
```

Output:

```text
["a", "b", "c"]
```

## See also

- [prepend_range](prepend_range.md): at the front
- [insert_range](insert_range.md): anywhere
- [sgcl::deque\<T\>](README.md)
