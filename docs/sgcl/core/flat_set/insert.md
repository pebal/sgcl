[sgcl](../../README.md) › [core](../README.md) › [flat_set](README.md)

# sgcl::flat_set\<Key, Compare\>::insert

```cpp
pair<iterator, bool> insert(const value_type& value);                     // (1)
pair<iterator, bool> insert(value_type&& value);                          // (2)
template<class K>
pair<iterator, bool> insert(K&& key);                                     // (3)
iterator insert(const_iterator hint, const value_type& value);            // (4)
iterator insert(const_iterator hint, value_type&& value);                 // (5)
template<class K>
iterator insert(const_iterator hint, K&& key);                            // (6)
template<std::input_iterator InputIt>
void insert(InputIt first, InputIt last);                                 // (7)
template<std::input_iterator InputIt>
void insert(sorted_unique_t, InputIt first, InputIt last);                // (8)
void insert(std::initializer_list<value_type> ilist);                     // (9)
void insert(sorted_unique_t, std::initializer_list<value_type> ilist);    // (10)
```

Inserts keys the set does not hold: a key goes into the vector at its place, the keys after it moving up.

1. Inserts a copy of `value`.
2. Inserts `value`, moved.
3. Inserts a key of another type that `Compare` compares: takes part only when `Compare` declares
   `is_transparent`, `Key` is constructible from `K` and `K` does not convert to the iterator; the `Key` is made only when the key is absent.
4. As (1), with `hint` the key the new one should go right before.
5. As (2), with `hint`.
6. As (3), with `hint`.
7. Inserts the keys of the range `[first, last)`: appended, the appended part sorted (stably), and the two merged
   in one pass; of equal keys, the one already in the set stays, and of equal new ones the first.
8. As (7), the range sorted already.
9. Inserts the keys of `ilist`, as (7).
10. As (8), from `ilist`.

- (4–6) The hint is used when the key belongs right before it (one or two comparisons in place of a search);
  else the key is searched for.

## Parameters

| Parameter | Description |
|---|---|
| `value` | the key to insert |
| `key` | a key of another type the key is made from |
| `hint` | the element before which the new one should go; `end()` for the end |
| `first`, `last` | the range of the elements to insert |
| `ilist` | the list of the elements to insert |

## Return value

- (1–3) A pair of an iterator and a `bool`: the inserted key and `true`, or the key already there and `false`.
- (4–6) An iterator to the inserted key, or to the one already there.
- (7–10) None.

## Complexity

- (1–6) Logarithmic in the size of the set for the search, plus linear in the number of elements after the
  inserted one, which move up (and in the size, when the vector grows).
- (7–10) *m* log *m* comparisons for the *m* new elements, plus linear in the size: the merge. New elements
  that come sorted and after every key are only appended.

## Exceptions

- (1–6) What the construction, the copy or the move of an element throws. A throw leaves the set as it was when
  the moves of the elements cannot throw; else the set is valid, possibly empty.
- (7–10) What the construction, the copy or the move of an element throws: a throw while appending takes the
  appended elements out again; a throw while sorting or merging leaves the set empty.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    flat_set<int> s = {1, 3};
    auto [it, inserted] = s.insert(2);
    println("{} {} {}", *it, inserted, s.insert(2).second);
    s.insert(s.end(), 4);  // the hint right: no search
    vector<int> more = {0, 5, 3};
    s.insert(more.begin(), more.end());
    println("{}", s);
}
```

Output:

```text
2 true false
{0, 1, 2, 3, 4, 5}
```

## See also

- [emplace](emplace.md): constructs an element in place
- [sgcl::flat_set\<Key, Compare\>](README.md)
