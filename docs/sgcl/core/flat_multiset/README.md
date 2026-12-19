[sgcl](../../README.md) › [core](../README.md)

# sgcl::flat_multiset\<Key, Compare\>

```cpp
#include <sgcl/core/flat_set.h>   // or <sgcl/core.h>

namespace sgcl {
    template<class Key, class Compare = sgcl::less<Key>>
    class flat_multiset {
    public:
        using families = sgcl::families<family::contiguous<value_type>>;
    };
}
```

**Requires [box](../box/README.md) outside a stack or a managed object.**

`sgcl::flat_multiset<Key, Compare>` is C++23's `std::flat_multiset`: a set with equal keys on one sorted [vector](../vector/README.md) of the
library, so the buffer is managed and a key holding tracked pointers is traced. The interface is the one of
`std::flat_multiset` (the constructors from the container and from ranges, with the `sorted_equivalent` tag for a source sorted
already, `insert`, `emplace`, `erase`, `extract` and `replace` of the vector, the lookups with a transparent
comparator, contiguous iterators to `const` keys, `key_comp` and `value_comp`, `swap`, `==` and `<=>`,
`std::erase_if`). `std::flat_multiset` holds its keys in a `std::vector`, whose buffer the collector does not read.

A lookup is a binary search without a branch on the comparison, over contiguous memory: for a set read much
more often than it is changed it is several times faster than a tree, and the set is one buffer rather than a
node per key. An insertion or an erasure moves the keys after it; a set of many keys is built faster from a range
or a vector (one sort) than one key at a time.

## Rules

- The keys may be, or hold, tracked pointers: they live in a managed buffer and are traced.
- A key is destroyed the moment it is erased, cleared, assigned over or the set is destroyed, as in `std`.
- A key is not changed in place: `iterator` is `const_iterator`, a raw pointer to a `const Key`.
- An iterator, a reference or a pointer to a key is invalidated by every insertion and erasure, as a vector's is.
- Thread safety is that of `std::flat_multiset`: concurrent readers, or one writer, with the program's own synchronization.

## Template parameters

| Parameter | Description |
|---|---|
| `Key` | The type of the keys, ordered by `Compare`. |
| `Compare` | A strict weak ordering of the keys, [sgcl::less](../less/README.md)`<Key>` by default, `char` keys in unsigned order (`std::less<char>` for the platform's). When it declares `is_transparent` (as `std::less` of a [string](../string/README.md) does), the lookups, `insert` and `erase` take a key of another type. Its call must be noexcept: one that is not is rejected at compile time, but for the function objects of `std` (`std::hash`, `std::equal_to`, `std::less`, …), taken as they are. |

## Member types

| Type | Definition |
|---|---|
| `key_type` | `Key` |
| `value_type` | `Key` |
| `key_compare` | `Compare` |
| `value_compare` | `Compare` |
| `reference` | `const Key&` |
| `const_reference` | `const Key&` |
| `size_type` | `size_t` |
| `difference_type` | `ptrdiff_t` |
| `container_type` | `vector<Key>` |
| `iterator` | the vector's `const_iterator`: a `std::contiguous_iterator`, a raw pointer to a `const Key` |
| `const_iterator` | the same type |
| `reverse_iterator` | `std::reverse_iterator<iterator>` |
| `const_reverse_iterator` | `std::reverse_iterator<const_iterator>` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](flat_multiset.md) | constructs the set |
| `(destructor)` | destroys the vector and the keys in it |
| [operator=](operator_assign.md) | assigns values to the set |

#### Element access

| Function | Description |
|---|---|
| [min](min.md) | the smallest key |
| [max](max.md) | the largest key |

#### Iterators

| Function | Description |
|---|---|
| [begin, cbegin](begin.md) | an iterator to the beginning |
| [end, cend](end.md) | an iterator to the end |
| [rbegin, crbegin](rbegin.md) | a reverse iterator to the beginning |
| [rend, crend](rend.md) | a reverse iterator to the end |

#### Capacity

| Function | Description |
|---|---|
| [empty](empty.md) | checks whether the set is empty |
| [size](size.md) | the number of keys |
| [max_size](max_size.md) | the largest number of keys a set may hold |

#### Modifiers

| Function | Description |
|---|---|
| [clear](clear.md) | destroys every key |
| [insert](insert.md) | inserts keys, or a range merged in one pass |
| [insert_range](insert_range.md) | inserts the elements of a range (C++23) |
| [emplace](emplace.md) | constructs a key in place |
| [emplace_hint](emplace_hint.md) | constructs a key in place, with a hint |
| [erase](erase.md) | erases keys |
| [swap](swap.md) | swaps the contents |
| [extract](extract.md) | moves the vector out |
| [replace](replace.md) | takes a vector in place of the keys |

#### Lookup

| Function | Description |
|---|---|
| [count](count.md) | the number of keys equal to a key |
| [find](find.md) | finds a key |
| [contains](contains.md) | checks whether the set holds a key |
| [equal_range](equal_range.md) | the range of the keys equal to a key |
| [lower_bound](lower_bound.md) | the first key not less than a key |
| [upper_bound](upper_bound.md) | the first key greater than a key |

#### Observers

| Function | Description |
|---|---|
| [key_comp](key_comp.md) | the function that compares the keys |
| [value_comp](value_comp.md) | the same function |

#### From mixin::container_ops

The questions asked of the keys ([mixin::container_ops](../mixin/container_ops/README.md)); `contains`, `min` and `max` are
the set's own, by the key and as the ends of the order, and so are `lower_bound` and `upper_bound`.

| Function | Description |
|---|---|
| [index_of](../mixin/container_ops/index_of.md) | the position of the first key equal to a value |
| [last_index_of](../mixin/container_ops/last_index_of.md) | the position of the last key equal to a value |
| [find_if](../mixin/container_ops/find_if.md) | a pointer to the first key the predicate accepts |
| [find_index](../mixin/container_ops/find_index.md) | the position of the first key the predicate accepts |
| [exists](../mixin/container_ops/exists.md) | checks whether the predicate accepts some key |
| [all](../mixin/container_ops/all.md) | checks whether the predicate accepts every key |
| [count_of](../mixin/container_ops/count_of.md) | the number of keys the predicate accepts |
| [for_each](../mixin/container_ops/for_each.md) | calls a function with every key |
| [is_sorted](../mixin/container_ops/is_sorted.md), [binary_search](../mixin/container_ops/binary_search.md), [sorted_index_of](../mixin/container_ops/sorted_index_of.md) | the questions of a sorted range over the walk, by `sgcl::less` or a comparator given; the container's own `find`, `count`, `lower_bound` and `upper_bound` answer by the key in O(log n) |

## Non-member functions

| Function | Description |
|---|---|
| `operator==`, `operator<=>` | compare the keys in order: `==` one by one, `<=>` lexicographically ([mixin::comparable](../mixin/comparable/README.md)) |
| [swap](swap.md) | swaps the contents of two sets |
| [erase_if](erase_if.md) | erases every key satisfying a predicate |

## Deduction guides

```cpp
template<std::input_iterator InputIt,
         class Compare = sgcl::less<typename std::iterator_traits<InputIt>::value_type>>
flat_multiset(InputIt, InputIt, Compare = Compare())
    -> flat_multiset<typename std::iterator_traits<InputIt>::value_type, Compare>;

template<class Key, class Compare = sgcl::less<Key>>
flat_multiset(std::initializer_list<Key>, Compare = Compare())
    -> flat_multiset<Key, Compare>;

template<class Key, class Compare = sgcl::less<Key>>
flat_multiset(vector<Key>, Compare = Compare())
    -> flat_multiset<Key, Compare>;

template<class Key, class Compare = sgcl::less<Key>>
flat_multiset(sorted_equivalent_t, vector<Key>, Compare = Compare())
    -> flat_multiset<Key, Compare>;

template<std::ranges::input_range R, class Compare = sgcl::less<std::ranges::range_value_t<R>>>
flat_multiset(from_range_t, R&&, Compare = Compare())
    -> flat_multiset<std::ranges::range_value_t<R>, Compare>;
```

From an iterator pair, an initializer list or a vector.

## Complexity

- `find`, `count`, `contains`, `equal_range`, `lower_bound`, `upper_bound`: logarithmic in the size, a branch-free
  binary search.
- `insert` of one key, `emplace`, `erase`: logarithmic for the search plus linear in the keys after the place,
  which move.
- `insert` of a range of *m*: *m* log *m* comparisons and one merge, linear in the size; a range after every key is
  appended.
- The constructors from a vector or a range: *n* log *n*, linear when the source comes sorted.
- `begin`, `end`, `min`, `max`, `size`, `empty`, `extract`, `replace`, `swap`: constant.

## Iterator invalidation

| Operations | Invalidated |
|---|---|
| all read-only operations, `swap` | never (after a `swap` an iterator points into the other set) |
| `insert`, `emplace`, `emplace_hint`, `erase` | every iterator, as a vector's insertion and erasure invalidate them |
| `clear`, `operator=`, `extract`, `replace` | every iterator |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // the allowed methods of a route: read on every request, set up once
    flat_multiset<string> methods = {"GET", "POST", "HEAD", "GET"};
    println("{} {}", methods, methods.contains("PUT"));
    methods.insert("PUT");
    println("{} {}", methods.size(), methods.max());
    vector<string> keys = std::move(methods).extract();
    println("{} {}", keys, methods.empty());
}
```

Output:

```text
{"GET", "GET", "HEAD", "POST"} false
5 PUT
["GET", "GET", "HEAD", "POST", "PUT"] true
```

## See also

- [flat_set](../flat_set/README.md) for unique keys, [flat_map](../flat_map/README.md) and [flat_multimap](../flat_multimap/README.md) for a value beside each key
- [sorted_multiset](../sorted_multiset/README.md), the tree, for a set changed as often as it is read; [set](../set/README.md) for a hash table
- [sorted_unique, sorted_equivalent](../README.md#constants): the tags of a source sorted already
- [README: Containers](../README.md#containers), [README: The rules](../README.md#the-rules)
