[sgcl](../../README.md) › [core](../README.md) › [inplace_vector](README.md)

# sgcl::inplace_vector\<T, N\>::insert_range

```cpp
template<std::ranges::input_range R>
iterator insert_range(const_iterator pos, R&& r);
```

Inserts the elements of a range whose elements convert to `T` implicitly before `pos` (C++23): made at the end,
rotated into place.

## Parameters

| Parameter | Description |
|---|---|
| `pos` | where the elements go, an iterator of this vector |
| `r` | the range |

## Return value

An iterator to the first element inserted.

## Complexity

Linear in the number of elements inserted plus those after `pos`.

## Exceptions

- `bad_alloc` when the elements do not fit; the vector is as it was. A sized range is checked against the room left
  before anything is made, whatever its size.
- What the copy of `T` throws: as for [insert](insert.md).

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/inplace_vector.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    inplace_vector<int, 6> v = {1, 4};
    list<int> mid = {2, 3};
    v.insert_range(v.begin() + 1, mid);
    println("{}", v);
}
```

Output:

```text
[1, 2, 3, 4]
```

## See also

- [insert](insert.md)
- [append_range](append_range.md)
- [sgcl::inplace_vector\<T, N\>](README.md)
