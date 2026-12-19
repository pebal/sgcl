[sgcl](../../README.md) › [immutable](../README.md) › [vector](README.md)

# sgcl::immutable::vector\<T\>::subrange

```cpp
vector subrange(size_type pos, size_type n = npos) const;
```

Returns `n` elements from position `pos`, or as many as there are from there when fewer are left (and by default):
`drop(pos).take(n)`, as `string::substr` counts. This vector is unchanged.

## Parameters

| Parameter | Description |
|---|---|
| `pos` | the position of the first element |
| `n` | the number of elements, at most |

## Return value

The vector of the elements `[pos, pos + min(n, size() - pos))`.

## Complexity

Logarithmic in `size()`: two cuts.

## Exceptions

- `out_of_range` when `pos > size()`.
- What the copy constructor of `T` throws (the leaves cut).

This vector is unchanged; no vector is made.

## Example

```cpp
#include <sgcl/immutable.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    immutable::vector<int> v = {1, 2, 3, 4, 5};
    println("{} {} {}", v.subrange(1, 3), v.subrange(3), v.subrange(5));
    try {
        auto w = v.subrange(6);
    } catch (const out_of_range& e) {
        println("out of range: {}", e.what());
    }
}
```

Output:

```text
[2, 3, 4] [4, 5] []
out of range: sgcl::immutable::vector::subrange
```

## See also

- [take](take.md), [drop](drop.md): the vector cut at one end
- [sgcl::immutable::vector\<T\>](README.md)
