[sgcl](../../README.md) › [core](../README.md) › [inplace_vector](README.md)

# sgcl::inplace_vector\<T, N\>::try_append_range

```cpp
template<std::ranges::input_range R>
std::ranges::borrowed_iterator_t<R> try_append_range(R&& r);
```

Appends as many elements of the range as fit, and says where it stopped: an iterator to the first element left
out, the range's end when all fitted (`std::ranges::dangling` for a temporary range). Takes part for a range whose
elements convert to `T` implicitly (C++26).

## Parameters

| Parameter | Description |
|---|---|
| `r` | the range |

## Return value

An iterator to the first element of `r` not appended.

## Complexity

Linear in the number of elements appended.

## Exceptions

What the copy of `T` throws; the elements appended before it stay.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/inplace_vector.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    inplace_vector<int, 4> v = {1};
    vector<int> more = {2, 3, 4, 5, 6};
    auto rest = v.try_append_range(more);
    println("{} and {} left", v, more.end() - rest);
}
```

Output:

```text
[1, 2, 3, 4] and 2 left
```

## See also

- [append_range](append_range.md): all or bad_alloc
- [sgcl::inplace_vector\<T, N\>](README.md)
