[sgcl](../../README.md) › [core](../README.md) › [flat_multimap](README.md)

# sgcl::flat_multimap\<Key, T, Compare\>::flat_multimap

```cpp
flat_multimap() noexcept(std::is_nothrow_default_constructible_v<key_compare>);                              // (1)
explicit flat_multimap(const key_compare& comp)                                                              // (2)
    noexcept(std::is_nothrow_copy_constructible_v<key_compare>);
flat_multimap(key_container_type keys, mapped_container_type values,                                         // (3)
              const key_compare& comp = key_compare());
flat_multimap(sorted_equivalent_t, key_container_type keys, mapped_container_type values,                    // (4)
              const key_compare& comp = key_compare());
template<std::input_iterator InputIt>
flat_multimap(InputIt first, InputIt last, const key_compare& comp = key_compare());                         // (5)
template<std::input_iterator InputIt>
flat_multimap(sorted_equivalent_t, InputIt first, InputIt last, const key_compare& comp = key_compare());    // (6)
flat_multimap(std::initializer_list<value_type> ilist, const key_compare& comp = key_compare());             // (7)
flat_multimap(sorted_equivalent_t, std::initializer_list<value_type> ilist,                                  // (8)
              const key_compare& comp = key_compare());
flat_multimap(const flat_multimap& other);                                                                   // (9)
flat_multimap(flat_multimap&& other) noexcept(std::is_nothrow_move_constructible_v<key_compare>);            // (10)
template<std::ranges::input_range R>
flat_multimap(from_range_t, R&& r, const key_compare& comp = key_compare());                                 // (11)
```

Constructs a map from one of the sources below.

1. An empty map; nothing is allocated.
2. An empty map whose keys are ordered by `comp`.
3. The keys and the values at the same positions, the two vectors taken over and sorted together by the keys.
   Vectors that come sorted are taken as they are: one pass of comparisons, no new buffer.
4. As (3), the vectors sorted already, as they are; that is not checked in a release build (a debug
   build asserts it).
5. The elements of the range `[first, last)`, each made a `value_type` once (a range of pairs of other types
   converts), then sorted as (3) sorts them.
6. As (5), the range sorted already.
7. The elements of `ilist`, as (5).
8. The elements of `ilist`, as (6).
9. A copy of `other`: its vectors copied, its comparator.
10. Takes the vectors of `other` over, the comparator moved; `other` is empty after.
11. The elements of the range `r`: pairs, or tuples of two (`views::zip(keys, values)`, `views::enumerate(v)`), each
    made a `value_type` of its two elements, as C++23 makes a pair of a tuple; otherwise as (5), the end of `r` may
    be a sentinel of another type than its iterator. Its one spelling is C++23's,
    `flat_multimap(from_range, r, ...)`: a range given without the tag does not compile. Takes part when a
    `value_type` is made of the elements of `r`; a flat_multimap is a range like another here, its elements copied.
    `r | ranges::to<flat_multimap>()` builds a flat_multimap by it.

- (3–8) The sort moves no element through memory the collector does not read: plain keys and values (no tracked
  word in either) are sorted as pairs, others through a permutation of their positions; the order is stable.

## Parameters

| Parameter | Description |
|---|---|
| `comp` | the comparison that orders the keys |
| `keys` | the keys |
| `values` | the values, one for each key at the same position |
| `first`, `last` | the range the elements are made from |
| `r` | the range the elements are made from |
| `ilist` | the list the elements are made from |
| `other` | the map the elements are copied or taken from |

## Complexity

- (1–2) Constant.
- (3), (5), (7) *n* log *n* comparisons for *n* elements; linear when they come sorted.
- (4), (6), (8) Linear in the number of elements, with no comparison.
- (9) Linear in the size of `other`.
- (10) Constant.
- (11) As (5), over the elements of `r`.

## Exceptions

- (1–2) What the default constructor or the copy constructor of `Compare` throws; none when it is noexcept.
- (3–4) `invalid_argument` when the two vectors differ in size; what the move of an element throws while
  they are sorted.
- (5–8) What the construction of `value_type` from an element throws, and its moves.
- (9) What the copy constructor of `Key` or `T` throws.
- (10) What the move constructor of `Compare` throws; none when it is noexcept.

When an exception is thrown, no map is constructed: the elements built before it are destroyed.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    flat_multimap<string, int> ports(vector<string>{"ssh", "http", "https"},
                                     vector<int>{22, 80, 443});
    println("{}", ports);
}
```

Output:

```text
{"http": 80, "https": 443, "ssh": 22}
```

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    flat_multimap<int, string> m = {{3, "c"}, {1, "a"}, {3, "z"}};
    flat_multimap<int, string> sorted(sorted_equivalent, {{1, "a"}, {2, "b"}});
    flat_multimap<int, string, std::greater<int>> down({{1, "a"}, {2, "b"}}, std::greater<int>());
    println("{}\n{}\n{}", m, sorted, down);
}
```

Output:

```text
{1: "a", 3: "c", 3: "z"}
{1: "a", 2: "b"}
{2: "b", 1: "a"}
```

## See also

- [operator=](operator_assign.md): assigns values to the map
- [insert](insert.md): inserts elements
- [sgcl::flat_multimap\<Key, T, Compare\>](README.md)
