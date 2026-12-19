[sgcl](../../README.md) › [core](../README.md) › [vector](README.md)

# sgcl::vector\<T\>::append_range

```cpp
template<std::ranges::input_range R>
void append_range(R&& r);
```

Appends the elements of the range `r`, each made from what the range gives (C++23): `insert_range(end(), r)`. The
elements of `r` convert to `T`; `r` is neither this vector nor a view of its buffer (a `slice` or a `span` of it,
which after a `clear()` still views the room past `size()` that the new elements take). The end of `r` may be a sentinel of another type than its
iterator.

## Parameters

| Parameter | Description |
|---|---|
| `r` | the range of the elements |

## Return value

None.

## Complexity

Linear in the size of `r`; amortized, as `push_back`.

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
    vector<string> names = {"ann"};
    vector<string> more = {"bob", "eve"};
    names.append_range(more);
    names.append_range(views::repeat(string("x"), 2));
    println("{}", names);
}
```

Output:

```text
["ann", "bob", "eve", "x", "x"]
```

## See also

- [insert_range](insert_range.md): anywhere
- [push_back](push_back.md): one element
- [sgcl::vector\<T\>](README.md)
