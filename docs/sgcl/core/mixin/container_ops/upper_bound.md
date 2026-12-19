[sgcl](../../../README.md) › [core](../../README.md) › [mixin](../README.md) › [container_ops](README.md)

# sgcl::mixin::container_ops\<D, T\>::upper_bound

```cpp
constexpr auto upper_bound(const auto& value) noexcept(/* see below */);                       // (1)
constexpr auto upper_bound(const auto& value) const noexcept(/* see below */);                 // (2)
template<class Compare>
constexpr auto upper_bound(const auto& value, Compare cmp) noexcept(/* see below */);          // (3)
template<class Compare>
constexpr auto upper_bound(const auto& value, Compare cmp) const noexcept(/* see below */);    // (4)
```

Finds, in a sorted range, the first element that goes after `value`: where `value` would be inserted to keep the
order, after the elements equivalent to it. The range must be sorted by the order the search uses (it needs only
to be split by it: every element that does not go after `value` ahead of every one that does).

- (1–2) By [sgcl::less](../../less/README.md): `<`, two `char`s as `unsigned char`. Take part only when the elements are
  `req::comparable`; `value` may be of any type the elements compare with by `<`, both ways.
- (3–4) By `cmp`; `cmp` is called with `value` and an element. Take part only when `cmp` is a strict weak order of
  the elements.
- (2), (4) On a const range.

None of the forms exists on a class that names a `hasher`: the hash containers ([set](../../set/README.md),
`multiset`, [map](../../map/README.md), `multimap`, `ordered_set`, `ordered_map`, `immutable::set`, `immutable::map`)
walk a table no program sorts, or, in the ordered ones, the order of insertion, so a call does not compile. On a hash
container the question is `contains` or `find`, by the hash; a sorted range is a [sorted_set](../../sorted_set/README.md)
or a [flat_set](../../flat_set/README.md) ([sorted_map](../../sorted_map/README.md), [flat_map](../../flat_map/README.md)):
`std::set` and `std::map` are `sorted_set` and `sorted_map` here.

## Parameters

| Parameter | Description |
|---|---|
| `value` | the value to compare the elements with |
| `cmp` | the order, called with `value` and an element, returning what converts to `bool` |

## Return value

- (1), (3) An iterator of the range to the first element after `value`; `end()` when no element goes after it.
- (2), (4) The same as a const iterator.

## Complexity

Logarithmic in the size of the range in comparisons (at most log2(n) + 1); in steps of the iterator,
logarithmic on a random-access range, linear otherwise (a `list`).

## Exceptions

- (1–2) None when the `<` of an element with `value` and of `value` with an element are noexcept; otherwise what
  they throw.
- (3–4) None when the copy of `cmp` and its calls on an element and `value`, either way round, are noexcept;
  otherwise what they throw.

## Notes

The elements equivalent to `value` are those from [lower_bound](lower_bound.md) up to `upper_bound`. The sorted and
the flat containers (`sorted_set`, `sorted_map`, `flat_set`, `flat_map` and their multi forms) hide these with an
`upper_bound` of their own, by the key, down the tree or over the sorted vector.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    vector v = {3, 3, 5, 9};
    println("{} {}", *v.upper_bound(3), v.upper_bound(9) == v.end());
    println("{}", v.upper_bound(3) - v.lower_bound(3));

    const list<int> l = {1, 2, 2, 4};
    println("{}", *l.upper_bound(2));
}
```

Output:

```text
5 true
2
4
```

## See also

- [lower_bound](lower_bound.md): the first element not less than a value
- [binary_search](binary_search.md): checks whether a sorted range holds a value
- [sgcl::mixin::container_ops\<D, T\>](README.md)
