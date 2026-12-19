[sgcl](../../README.md) › [core](../README.md) › [inplace_vector](README.md)

# sgcl::inplace_vector\<T, N\>::append_range

```cpp
template<std::ranges::input_range R>
void append_range(R&& r);
```

Appends the elements of a range whose elements convert to `T` implicitly (C++23). A sized range is measured first,
against the room left, with no sum that a size near `SIZE_MAX` could wrap: when its elements do not fit,
`bad_alloc` and nothing is appended. A range of one pass is appended element by element:
when it does not fit, the elements that fitted stay and `bad_alloc` is thrown (C++26's remark).

## Parameters

| Parameter | Description |
|---|---|
| `r` | the range |

## Return value

None.

## Complexity

Linear in the number of elements appended.

## Exceptions

- `bad_alloc` when the elements do not all fit.
- What the copy of `T` throws; the elements appended before it stay.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/inplace_vector.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    inplace_vector<int, 5> v = {1, 2};
    v.append_range(vector<int>{3, 4});
    println("{}", v);
    try {
        v.append_range(vector<int>{5, 6});
    } catch (const std::bad_alloc&) {
        println("nothing appended: {}", v);
    }
}
```

Output:

```text
[1, 2, 3, 4]
nothing appended: [1, 2, 3, 4]
```

## See also

- [try_append_range](try_append_range.md): as many as fit
- [insert_range](insert_range.md): at any position
- [sgcl::inplace_vector\<T, N\>](README.md)
