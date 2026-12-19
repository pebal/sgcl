[sgcl](../../README.md) › [core](../README.md) › [flat_map](README.md)

# sgcl::flat_map\<Key, T, Compare\>::insert_or_assign

```cpp
template<class M>
pair<iterator, bool> insert_or_assign(const key_type& key, M&& obj);             // (1)
template<class M>
pair<iterator, bool> insert_or_assign(key_type&& key, M&& obj);                  // (2)
template<class M>
iterator insert_or_assign(const_iterator hint, const key_type& key, M&& obj);    // (3)
template<class M>
iterator insert_or_assign(const_iterator hint, key_type&& key, M&& obj);         // (4)
```

Assigns `obj` to the value under `key`, or inserts the key with a value made from `obj` when it is absent.

- (2), (4) The key is moved into the map when it is inserted.
- (3–4) With `hint` at the element under `key`, or right after the place it goes, no search is made.

## Parameters

| Parameter | Description |
|---|---|
| `hint` | the element under the key, or before which it goes |
| `key` | the key |
| `obj` | the value assigned or inserted |

## Return value

- (1–2) A pair of an iterator to the element and `true` when it was inserted, `false` when it was assigned.
- (3–4) An iterator to the element.

## Complexity

Logarithmic in the size of the map (constant with a right hint), plus linear in the number of elements
after an inserted one.

## Exceptions

What the construction or the assignment of the value and the construction of the key throw.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    flat_map<string, int> m = {{"a", 1}};
    println("{}", m.insert_or_assign("a", 2).second);
    println("{}", m.insert_or_assign("b", 3).second);
    println("{}", m);
}
```

Output:

```text
false
true
{"a": 2, "b": 3}
```

## See also

- [try_emplace](try_emplace.md): constructs an element only when the key is absent
- [insert](insert.md): inserts elements
- [sgcl::flat_map\<Key, T, Compare\>](README.md)
