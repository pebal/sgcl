[sgcl](../../README.md) › [core](../README.md) › [inplace_vector](README.md)

# sgcl::operator==, operator\<=\> (sgcl::inplace_vector)

```cpp
friend constexpr bool operator==(const inplace_vector& a, const inplace_vector& b);     // (1)
friend constexpr auto operator<=>(const inplace_vector& a, const inplace_vector& b);    // (2)
```

Compares two vectors by their elements, from [mixin::comparable](../mixin/comparable/README.md): hidden friends
that are templates of the vector's own type.

1. `true` when `a` and `b` have the same size and equal elements in the same order. `!=` follows from it.
2. The lexicographic order of the elements, in the element's category: `std::strong_ordering` for `int` and for
   `char` (two `char`s compared as `unsigned char` on every platform), `std::partial_ordering` for `double`,
   `std::weak_ordering` for a `T` with `<` alone ([the table](../mixin/comparable/README.md#rules)); `<`, `<=`, `>`, `>=` follow from it.

## Parameters

| Parameter | Description |
|---|---|
| `a, b` | the vectors |

## Return value

The result of the comparison.

## Complexity

Linear in the sizes.

## Exceptions

What the comparison of `T` throws.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/inplace_vector.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    inplace_vector<int, 4> a = {1, 2};
    inplace_vector<int, 4> b = {1, 3};
    println("{} {} {}", a == b, a < b, a == inplace_vector<int, 4>{1, 2});
}
```

Output:

```text
false true true
```

## See also

- [mixin::comparable](../mixin/comparable/README.md)
- [sgcl::inplace_vector\<T, N\>](README.md)
