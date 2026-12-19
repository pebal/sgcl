[sgcl](../../../README.md) › [core](../../README.md) › [mixin](../README.md) › [container_ops](README.md)

# sgcl::mixin::container_ops\<D, T\>::sorted_index_of

```cpp
constexpr size_t sorted_index_of(const auto& value) const noexcept(/* see below */);    // (1)
template<class Compare>
constexpr size_t sorted_index_of(const auto& value,                                     // (2)
                                 Compare cmp) const noexcept(/* see below */);
```

Finds the position of an element equivalent to `value` in a sorted range, by a binary search: the first of the
equivalent ones, where [lower_bound](lower_bound.md) stands. The range must be sorted by the order the search
uses; on one that is not, the answer is unspecified.

1. By [sgcl::less](../../less/README.md) — `<`, two `char`s as `unsigned char` — the range sorted by it. Takes part only
   when the elements are `req::comparable`; `value` may be of any type the elements compare with by `<`, both ways.
2. By `cmp`, the range sorted by it; `cmp` is called with an element and `value`, both ways. Takes part only when
   `cmp` is a strict weak order of the elements.

None of the forms exists on a class that names a `hasher`: the hash containers ([set](../../set/README.md),
`multiset`, [map](../../map/README.md), `multimap`, `ordered_set`, `ordered_map`, `immutable::set`, `immutable::map`)
walk a table no program sorts, or, in the ordered ones, the order of insertion, so a call does not compile. On a hash
container the question is `contains` or `find`, by the hash; a sorted range is a [sorted_set](../../sorted_set/README.md)
or a [flat_set](../../flat_set/README.md) ([sorted_map](../../sorted_map/README.md), [flat_map](../../flat_map/README.md)):
`std::set` and `std::map` are `sorted_set` and `sorted_map` here.

## Parameters

| Parameter | Description |
|---|---|
| `value` | the value to look for |
| `cmp` | the order, called with a const element and `value` either way round, returning what converts to `bool` |

## Return value

The position of the first element equivalent to `value`, `npos` when there is none.

## Complexity

Logarithmic in the size of the range in comparisons (at most log2(n) + O(1)); in steps of the iterator,
logarithmic on a random-access range, linear otherwise (a `list`).

## Exceptions

- (1) None when the `<` of an element with `value` and of `value` with an element are noexcept; otherwise what
  they throw.
- (2) None when the copy of `cmp` and its calls on a const element and `value`, either way round, are noexcept;
  otherwise what they throw.

## Notes

`sorted_index_of` is the [index_of](../container_ops/index_of.md) of a sorted range: the same answer, in
logarithmic time instead of linear.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    vector v = {3, 3, 5, 9};
    println("{} {}", v.sorted_index_of(9), v.sorted_index_of(3));
    println("{}", v.sorted_index_of(4) == npos);

    vector descending = {7, 5, 3, 1};
    println("{}", descending.sorted_index_of(5, [](int a, int b) { return a > b; }));
}
```

Output:

```text
3 0
true
1
```

## See also

- [binary_search](binary_search.md): checks whether a sorted range holds a value
- [lower_bound](lower_bound.md): the first element not less than a value
- [index_of](../container_ops/index_of.md): the position of the first element equal to a value, on any range
- [sgcl::mixin::container_ops\<D, T\>](README.md)
