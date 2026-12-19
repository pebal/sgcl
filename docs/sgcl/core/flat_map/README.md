[sgcl](../../README.md) › [core](../README.md)

# sgcl::flat_map\<Key, T, Compare\>

```cpp
#include <sgcl/core/flat_map.h>   // or <sgcl/core.h>

namespace sgcl {
    template<class Key, class T, class Compare = sgcl::less<Key>>
    class flat_map {
    public:
        using families = sgcl::families<family::random_access<value_type>, family::lookup<value_type>>;
    };
}
```

**Requires [box](../box/README.md) outside a stack or a managed object.**

`sgcl::flat_map<Key, T, Compare>` is C++23's `std::flat_map`: a map on two sorted vectors, the keys in one and the
values at the same positions in the other, both [vector](../vector/README.md)s of the library, so the buffers are managed
and a key or a value holding tracked pointers is traced. The interface is the one of `std::flat_map` (the constructors
from the two containers and from ranges, with the `sorted_unique` tag for a source sorted already, `insert`, `emplace`,
`try_emplace`, `insert_or_assign`, `operator[]`, `at`, `erase`, `extract` and `replace` of the containers, `keys` and `values`, the lookups with a transparent
comparator, random-access iterators, `key_comp` and `value_comp`, `swap`, `==` and `<=>`, `std::erase_if`).
`std::flat_map` holds its keys in a `std::vector`, whose buffer the collector does not read: a key or a value with a
tracked pointer in it would be freed under it, which is why the library has its own.

A lookup is a binary search over the keys alone, without a branch on the comparison, in contiguous memory: for a
map read much more often than it is changed (a routing table, the headers of a protocol, a configuration) it is
several times faster than a tree, and the map is two buffers rather than a node per element. An insertion or an
erasure moves the elements after it, so a map built by many insertions in random order is built faster from a
range or from the two vectors (one sort) than one element at a time. Go has no such type; there it is two slices
kept sorted by hand.

## Rules

- The keys and the values may hold tracked pointers: they live in managed buffers and are traced.
- An element is destroyed the moment it is erased, cleared, assigned over or the map is destroyed, as in
  `std`; erasing moves the elements after it down.
- `*it` is a pair of references made on the spot, `pair<const Key&, T&>` (a class of the library derived from it, so
  that `std::ranges` takes the iterator; C++20's `std::pair` has no common reference with a pair of references), so a
  lambda over the elements takes `const auto&` or `auto`, not `auto&`; `find_if` of
  [mixin::container_ops](../mixin/container_ops/README.md) gives a copy of the element in an `optional`.
- An iterator, a reference or a pointer to an element is invalidated by every insertion and erasure, as a
  vector's is.
- Thread safety is that of `std::flat_map`: concurrent readers, or one writer, with the program's own synchronization.

## Template parameters

| Parameter | Description |
|---|---|
| `Key` | The type of the keys, ordered by `Compare`. |
| `T` | The type of the mapped values. |
| `Compare` | A strict weak ordering of the keys, [sgcl::less](../less/README.md)`<Key>` by default, `char` keys in unsigned order (`std::less<char>` for the platform's). When it declares `is_transparent` (as `std::less` of a [string](../string/README.md) does), the lookups, `at`, `take`, `erase` and `values_of` take a key of another type. Its call must be noexcept: one that is not is rejected at compile time, but for the function objects of `std` (`std::hash`, `std::equal_to`, `std::less`, …), taken as they are. |

## Member types

| Type | Definition |
|---|---|
| `key_type` | `Key` |
| `mapped_type` | `T` |
| `value_type` | `std::pair<Key, T>` |
| `key_compare` | `Compare` |
| `value_compare` | a function object comparing two elements by their keys with `Compare` |
| `reference` | a `std::pair<const Key&, T&>`: what `*it` gives |
| `const_reference` | a `std::pair<const Key&, const T&>` |
| `size_type` | `size_t` |
| `difference_type` | `ptrdiff_t` |
| `iterator` | a `std::random_access_iterator` over the elements: a raw pointer into each vector |
| `const_iterator` | the same over `const_reference`; an `iterator` converts to it, not back |
| `reverse_iterator` | `std::reverse_iterator<iterator>` |
| `const_reverse_iterator` | `std::reverse_iterator<const_iterator>` |
| `key_container_type` | `vector<Key>` |
| `mapped_container_type` | `vector<T>` |
| [containers](../flat_map-containers.md) | the two vectors as [extract](extract.md) hands them out |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](flat_map.md) | constructs the map |
| `(destructor)` | destroys the vectors and the elements in them |
| [operator=](operator_assign.md) | assigns values to the map |

#### Element access

| Function | Description |
|---|---|
| [at](at.md) | the value under a key, with bounds checking |
| [operator[]](operator_at.md) | the value under a key, inserted when absent |
| [min](min.md) | the element with the smallest key |
| [max](max.md) | the element with the largest key |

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
| [empty](empty.md) | checks whether the map is empty |
| [size](size.md) | the number of elements |
| [max_size](max_size.md) | the largest number of elements a map may hold |

#### Modifiers

| Function | Description |
|---|---|
| [clear](clear.md) | destroys every element |
| [insert](insert.md) | inserts elements, or a range merged in one pass |
| [insert_range](insert_range.md) | inserts the elements of a range (C++23) |
| [insert_or_assign](insert_or_assign.md) | inserts an element or assigns to the value under its key |
| [emplace](emplace.md) | constructs an element in place |
| [emplace_hint](emplace_hint.md) | constructs an element in place, with a hint |
| [try_emplace](try_emplace.md) | constructs an element in place only when the key is absent |
| [erase](erase.md) | erases elements |
| [take](take.md) | moves the value under a key out and erases the element |
| [swap](swap.md) | swaps the contents |
| [extract](extract.md) | moves the two vectors out |
| [replace](replace.md) | takes two vectors in place of the elements |

#### Lookup

| Function | Description |
|---|---|
| [count](count.md) | the number of elements under a key |
| [find](find.md) | finds the element under a key |
| [contains](contains.md) | checks whether the map holds a key |
| [equal_range](equal_range.md) | the range of the elements under a key |
| [lower_bound](lower_bound.md) | the first element whose key is not less than a key |
| [upper_bound](upper_bound.md) | the first element whose key is greater than a key |
| [values_of](values_of.md) | the values under a key, as a run of the vector of the values |

#### Observers

| Function | Description |
|---|---|
| [key_comp](key_comp.md) | the function that compares the keys |
| [value_comp](value_comp.md) | the function that compares the elements by their keys |
| [keys](keys.md) | the vector of the keys |
| [values](values.md) | the vector of the values |

#### From mixin::container_ops

The questions asked of the elements, the pairs ([mixin::container_ops](../mixin/container_ops/README.md)); `contains`, `min` and
`max` are the map's own, by the key and as the ends of the order, and so are `lower_bound` and `upper_bound`.

| Function | Description |
|---|---|
| [index_of](../mixin/container_ops/index_of.md) | the position of the first element equal to a pair |
| [last_index_of](../mixin/container_ops/last_index_of.md) | the position of the last element equal to a pair |
| [find_if](../mixin/container_ops/find_if.md) | a copy of the first element the predicate accepts, in an `optional` |
| [find_index](../mixin/container_ops/find_index.md) | the position of the first element the predicate accepts |
| [exists](../mixin/container_ops/exists.md) | checks whether the predicate accepts some element |
| [all](../mixin/container_ops/all.md) | checks whether the predicate accepts every element |
| [count_of](../mixin/container_ops/count_of.md) | the number of elements the predicate accepts |
| [for_each](../mixin/container_ops/for_each.md) | calls a function with every element |
| [is_sorted](../mixin/container_ops/is_sorted.md), [binary_search](../mixin/container_ops/binary_search.md), [sorted_index_of](../mixin/container_ops/sorted_index_of.md) | the questions of a sorted range over the walk, by `sgcl::less` or a comparator given; the container's own `find`, `count`, `lower_bound` and `upper_bound` answer by the key in O(log n) |

#### From mixin::lookup

The reads by the key ([mixin::lookup](../mixin/lookup/README.md)); `keys`, `values` and `values_of` are the map's own, the
vectors themselves.

| Function | Description |
|---|---|
| [get](../mixin/lookup/get.md) | a copy of the value under a key, `nullopt` when absent |
| [try_get](../mixin/lookup/try_get.md) | a pointer to the value under a key, null when absent |
| [value_or](../mixin/lookup/value_or.md) | a copy of the value under a key, or a fallback |
| [contains_key](../mixin/lookup/contains_key.md) | checks whether the map holds a key |

## Non-member functions

| Function | Description |
|---|---|
| `operator==`, `operator<=>` | compare the elements in order: `==` one by one, `<=>` lexicographically, with the synthesized three-way comparison ([mixin::comparable](../mixin/comparable/README.md)) |
| [swap](swap.md) | swaps the contents of two maps |
| [erase_if](erase_if.md) | erases every element satisfying a predicate |

## Deduction guides

```cpp
template<std::input_iterator InputIt, class Compare = sgcl::less<iter-key-type<InputIt>>>
flat_map(InputIt, InputIt, Compare = Compare())
    -> flat_map<iter-key-type<InputIt>, iter-mapped-type<InputIt>, Compare>;

template<std::ranges::input_range R, class Compare = sgcl::less<range-key-type<R>>>
flat_map(from_range_t, R&&, Compare = Compare())
    -> flat_map<range-key-type<R>, range-mapped-type<R>, Compare>;

template<class Key, class T, class Compare = sgcl::less<Key>>
flat_map(std::initializer_list<pair<Key, T>>, Compare = Compare())
    -> flat_map<Key, T, Compare>;

template<class Key, class T, class Compare = sgcl::less<Key>>
flat_map(vector<Key>, vector<T>, Compare = Compare())
    -> flat_map<Key, T, Compare>;

template<class Key, class T, class Compare = sgcl::less<Key>>
flat_map(sorted_unique_t, vector<Key>, vector<T>, Compare = Compare())
    -> flat_map<Key, T, Compare>;
```

`iter-key-type<It>` and `iter-mapped-type<It>` are the first and the second type of the iterator's value, a `pair`
or a tuple of two (the `const` of a key dropped), and `range-key-type<R>`, `range-mapped-type<R>` the same of a
range's value, as C++23 names them: a range of tuples (`views::zip(keys, values)`, `views::enumerate(v)`) deduces as
one of pairs.

From an iterator pair, an initializer list whose pairs are spelled out (`std::pair{1, 2.0}`), or the two vectors.

## Complexity

- `find`, `count`, `contains`, `equal_range`, `lower_bound`, `upper_bound`, `at`: logarithmic in the size, a branch-free
  binary search over the keys.
- `insert` of one element, `emplace`, `try_emplace`, `insert_or_assign`, `operator[]`, `erase`: logarithmic for the search plus linear in the
  elements after the place, which move.
- `insert` of a range of *m*: *m* log *m* comparisons and one merge, linear in the size; a range after every key is
  appended.
- The constructors from vectors or ranges: *n* log *n*, linear when the source comes sorted.
- `begin`, `end`, `min`, `max`, `size`, `empty`, `keys`, `values`, `extract`, `replace`, `swap`: constant.

## Iterator invalidation

| Operations | Invalidated |
|---|---|
| all read-only operations, `swap` | never (after a `swap` an iterator points into the other map) |
| `insert`, `emplace`, `emplace_hint`, `try_emplace`, `insert_or_assign`, `operator[]`, `erase`, `take` | every iterator, as a vector's insertion and erasure invalidate them |
| `clear`, `operator=`, `extract`, `replace` | every iterator |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // the ports of a few services, looked up by name far more often than changed
    flat_map<string, int> ports = {{"ssh", 22}, {"http", 80}, {"https", 443}};
    ports.insert({"imap", 143});
    println("{}", ports);
    println("{} {}", ports.count("http"), ports.contains("ftp"));

    // the keys and the values are two vectors, handed out without a copy
    println("{}", ports.keys());
    auto [keys, values] = std::move(ports).extract();
    println("{} {}", values, ports.size());
}
```

Output:

```text
{"http": 80, "https": 443, "imap": 143, "ssh": 22}
1 false
["http", "https", "imap", "ssh"]
[80, 443, 143, 22] 0
```

## See also

- [flat_multimap](../flat_multimap/README.md) for equal keys, [flat_set](../flat_set/README.md) and [flat_multiset](../flat_multiset/README.md) for keys alone
- [sorted_map](../sorted_map/README.md), the tree, for a map changed as often as it is read; [map](../map/README.md) for a hash table
- [sorted_unique, sorted_equivalent](../README.md#constants): the tags of a source sorted already
- [README: Containers](../README.md#containers), [README: The rules](../README.md#the-rules)
