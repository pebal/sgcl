[sgcl](../../README.md) › [core](../README.md) › [flat_map](README.md)

# sgcl::flat_map\<Key, T, Compare\>::try_emplace

```cpp
template<class... A>
pair<iterator, bool> try_emplace(const key_type& key, A&&... a);             // (1)
template<class... A>
pair<iterator, bool> try_emplace(key_type&& key, A&&... a);                  // (2)
template<class... A>
iterator try_emplace(const_iterator hint, const key_type& key, A&&... a);    // (3)
template<class... A>
iterator try_emplace(const_iterator hint, key_type&& key, A&&... a);         // (4)
```

Inserts the key with a value constructed in place from the arguments, only when the key is absent: when it
is there, nothing is constructed and the arguments are not touched. The value is built before the key is placed, so
arguments that name keys of the map itself read them before they move.

- (2), (4) The key is moved into the map when it is inserted.
- (3–4) With `hint`, as [insert](insert.md) uses a hint.

## Parameters

| Parameter | Description |
|---|---|
| `hint` | the element before which the new one should go |
| `key` | the key |
| `a` | the arguments of the constructor of the value |

## Return value

- (1–2) A pair of an iterator and a `bool`: the inserted element and `true`, or the element already under the key and
  `false`.
- (3–4) An iterator to the inserted element or to the one already under the key.

## Complexity

Logarithmic in the size of the map (constant with a right hint), plus linear in the number of elements
after an inserted one.

## Exceptions

What the construction of the value and of the key throws; the map is left as it was then.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    flat_map<int, string> m;
    m.try_emplace(1, 3, 'x');
    m.try_emplace(1, "never built");
    println("{}", m);
}
```

Output:

```text
{1: "xxx"}
```

## See also

- [insert_or_assign](insert_or_assign.md): inserts or assigns
- [emplace](emplace.md): constructs an element in place
- [sgcl::flat_map\<Key, T, Compare\>](README.md)
