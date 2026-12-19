[sgcl](../../README.md) › [core](../README.md) › [flat_multimap](README.md)

# sgcl::flat_multimap\<Key, T, Compare\>::insert

```cpp
iterator insert(const value_type& value);                                     // (1)
template<class P> requires std::is_constructible_v<value_type, P&&>
iterator insert(P&& value);                                                   // (2)
iterator insert(value_type&& value);                                          // (3)
iterator insert(const_iterator hint, const value_type& value);                // (4)
template<class P> requires std::is_constructible_v<value_type, P&&>
iterator insert(const_iterator hint, P&& value);                              // (5)
iterator insert(const_iterator hint, value_type&& value);                     // (6)
template<std::input_iterator InputIt>
void insert(InputIt first, InputIt last);                                     // (7)
template<std::input_iterator InputIt>
void insert(sorted_equivalent_t, InputIt first, InputIt last);                // (8)
void insert(std::initializer_list<value_type> ilist);                         // (9)
void insert(sorted_equivalent_t, std::initializer_list<value_type> ilist);    // (10)
```

Inserts elements, an equal key after the ones equal to it, as `std::flat_multimap::insert` does: the key goes into the vector of the keys and the value into the vector
of the values at the same position, the elements after it moving up.

1. Inserts a copy of `value`.
2. Inserts an element constructed from `value` (a pair of other types) through [emplace](emplace.md).
3. Inserts `value`, moved.
4. As (1), with `hint` the element the new one should go right before.
5. As (2), with `hint`.
6. As (3), with `hint`.
7. Inserts the elements of the range `[first, last)`: appended, the appended part sorted (stably), and the two
   merged in one pass.
8. As (7), the range sorted by the keys already.
9. Inserts the elements of `ilist`, as (7).
10. As (8), from `ilist`.

- (4–6) The hint is used when the key belongs right before it (one or two comparisons in place of a search);
  an equal key is put as close to the hint as the order lets.

## Parameters

| Parameter | Description |
|---|---|
| `value` | the element to insert, or what it is constructed from |
| `hint` | the element before which the new one should go; `end()` for the end |
| `first`, `last` | the range of the elements to insert |
| `ilist` | the list of the elements to insert |

## Return value

- (1–3) An iterator to the inserted element.
- (4–6) An iterator to the inserted element.
- (7–10) None.

## Complexity

- (1–6) Logarithmic in the size of the map for the search, plus linear in the number of elements after the
  inserted one, which move up (and in the size, when the vector grows).
- (7–10) *m* log *m* comparisons for the *m* new elements, plus linear in the size: the merge. New elements
  that come sorted and after every key are only appended.

## Exceptions

- (1–6) What the construction, the copy or the move of an element throws. A throw leaves the map as it was when
  the moves of the elements cannot throw; else the map is valid, possibly empty.
- (7–10) What the construction, the copy or the move of an element throws: a throw while appending takes the
  appended elements out again; a throw while sorting or merging leaves the map empty.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    flat_multimap<int, string> m = {{1, "one"}, {3, "three"}};
    auto it = m.insert({3, "drei"});
    println("{} {}", it - m.begin(), it->second);
    vector<pair<int, string>> more = {{0, "zero"}, {3, "tres"}};
    m.insert(more.begin(), more.end());
    println("{}", m);
}
```

Output:

```text
2 drei
{0: "zero", 1: "one", 3: "three", 3: "drei", 3: "tres"}
```

## See also

- [emplace](emplace.md): constructs an element in place
- [sgcl::flat_multimap\<Key, T, Compare\>](README.md)
