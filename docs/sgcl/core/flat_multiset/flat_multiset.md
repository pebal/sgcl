[sgcl](../../README.md) › [core](../README.md) › [flat_multiset](README.md)

# sgcl::flat_multiset\<Key, Compare\>::flat_multiset

```cpp
flat_multiset() noexcept(std::is_nothrow_default_constructible_v<key_compare>);                              // (1)
explicit flat_multiset(const key_compare& comp)                                                              // (2)
    noexcept(std::is_nothrow_copy_constructible_v<key_compare>);
explicit flat_multiset(container_type keys, const key_compare& comp = key_compare());                        // (3)
flat_multiset(sorted_equivalent_t, container_type keys, const key_compare& comp = key_compare());            // (4)
template<std::input_iterator InputIt>
flat_multiset(InputIt first, InputIt last, const key_compare& comp = key_compare());                         // (5)
template<std::input_iterator InputIt>
flat_multiset(sorted_equivalent_t, InputIt first, InputIt last, const key_compare& comp = key_compare());    // (6)
flat_multiset(std::initializer_list<value_type> ilist, const key_compare& comp = key_compare());             // (7)
flat_multiset(sorted_equivalent_t, std::initializer_list<value_type> ilist,                                  // (8)
              const key_compare& comp = key_compare());
flat_multiset(const flat_multiset& other);                                                                   // (9)
flat_multiset(flat_multiset&& other) noexcept(std::is_nothrow_move_constructible_v<key_compare>);            // (10)
template<std::ranges::input_range R>
flat_multiset(from_range_t, R&& r, const key_compare& comp = key_compare());                                 // (11)
```

Constructs a set from one of the sources below.

1. An empty set; nothing is allocated.
2. An empty set ordered by `comp`.
3. The keys of the vector, taken over and sorted. A vector that comes sorted is taken as it is: one pass
   of comparisons, no new buffer.
4. As (3), the vector sorted already, as it is; that is not checked in a release build (a debug build
   asserts it).
5. The keys of the range `[first, last)`, each made a `Key` once, then sorted as (3) sorts them.
6. As (5), the range sorted already.
7. The keys of `ilist`, as (5).
8. The keys of `ilist`, as (6).
9. A copy of `other`: its vector copied, its comparator.
10. Takes the vector of `other` over, the comparator moved; `other` is empty after.
11. The elements of the range `r`, as (5); the end of `r` may be a sentinel of another type than its iterator. Its
    one spelling is C++23's, `flat_multiset(from_range, r, ...)`: a range given without the tag does not compile.
    Takes part when a `value_type` is made of the elements of `r`; a flat_multiset is a range like another here, its
    elements copied. `r | ranges::to<flat_multiset>()` builds a flat_multiset by it.

- (3–8) The sort is stable, and moves no key through memory the collector does not read: plain keys (no tracked
  word) are sorted where they lie, others through a permutation of their positions.

## Parameters

| Parameter | Description |
|---|---|
| `comp` | the comparison that orders the keys |
| `keys` | the keys |
| `first`, `last` | the range the keys are made from |
| `r` | the range the elements are made from |
| `ilist` | the list the keys are made from |
| `other` | the set the keys are copied or taken from |

## Complexity

- (1–2) Constant.
- (3), (5), (7) *n* log *n* comparisons for *n* elements; linear when they come sorted.
- (4), (6), (8) Linear in the number of elements, with no comparison.
- (9) Linear in the size of `other`.
- (10) Constant.
- (11) As (5), over the elements of `r`.

## Exceptions

- (1–2) What the default constructor or the copy constructor of `Compare` throws; none when it is noexcept.
- (3–4) What the move of a key throws while they are sorted.
- (5–8) What the construction of a `Key` from an element throws, and its moves.
- (9) What the copy constructor of `Key` throws.
- (10) What the move constructor of `Compare` throws; none when it is noexcept.

When an exception is thrown, no set is constructed: the keys built before it are destroyed.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    flat_multiset<string> words(vector<string>{"pear", "apple", "pear", "fig"});
    println("{}", words);
}
```

Output:

```text
{"apple", "fig", "pear", "pear"}
```

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    flat_multiset<int> s = {3, 1, 3};
    flat_multiset<int> sorted(sorted_equivalent, {1, 2});
    flat_multiset<int, std::greater<int>> down({1, 2}, std::greater<int>());
    println("{} {} {}", s, sorted, down);
}
```

Output:

```text
{1, 3, 3} {1, 2} {2, 1}
```

## See also

- [operator=](operator_assign.md): assigns values to the set
- [insert](insert.md): inserts elements
- [sgcl::flat_multiset\<Key, Compare\>](README.md)
