[sgcl](../../README.md) › [core](../README.md) › [mdslice](README.md)

# sgcl::mdslice\<T, Rank\>::mdslice

```cpp
mdslice() noexcept;                                                // (1)
mdslice(const slice<T>& s, const array<size_t, Rank>& extents);    // (2)
mdslice(const slice<T>& s, const array<size_t, Rank>& extents,     // (3)
        const array<ptrdiff_t, Rank>& strides);
template<class C>
mdslice(C& container, const array<size_t, Rank>& extents);         // (4)
```

1. Empty: an empty slice, every extent 0.
2. The elements of `s` row-major: the last index steps by 1, each dimension by the product of the extents after
   it. The product of the extents must be `s.size()`.
3. The elements of `s` with strides of one's own, in elements: element `(i...)` is `s[sum(i_r * stride_r)]`. Every
   element the extents and the strides reach must lie in `s`, element `(0, ...)` at its start (a stride may be 0:
   a repeated row).
4. The slice of a container (a `vector`, a `dynamic_array`, an `array`), as (2).

The slice is held, and with it its owner: the elements stay alive while the mdslice lives.

## Parameters

| Parameter | Description |
|---|---|
| `s` | the elements |
| `container` | the container whose elements to take |
| `extents` | the extent of each dimension |
| `strides` | the step of each dimension, in elements |

## Complexity

Linear in `Rank`.

## Exceptions

- (2), (4) `length_error` when the product of the extents is not the slice's size, an overflow of the product
  included.
- (3) `length_error` when the elements the extents and the strides reach do not lie in the slice, an overflow
  included.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/mdspan.h>
#include <sgcl/io.h>
#include <array>

using namespace sgcl;

int main() {
    vector<int> v = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
    mdslice<int> rows(v, {2, 5});
    mdslice<int> block(v, {2, 2}, {5, 1});   // 2 x 2 of the 2 x 5
    println("{} {}", rows(1, 4), block(1, 1));
    try {
        mdslice<int> bad(v, {3, 3});
    } catch (const length_error&) {
        println("9 is not 10");
    }
}
```

Output:

```text
10 7
9 is not 10
```

## See also

- [sgcl::mdslice\<T, Rank\>](README.md)
