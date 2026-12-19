[sgcl](../../README.md) › [core](../README.md) › [flat_multimap](README.md)

# sgcl::flat_multimap\<Key, T, Compare\>::emplace

```cpp
template<class... A>
iterator emplace(A&&... a);
```

Constructs a `value_type` from the arguments, then inserts its key and value after the equal keys, as
[insert](insert.md) does. The pair is made first, so the arguments may name elements of the map itself.

## Parameters

| Parameter | Description |
|---|---|
| `a` | the arguments of the constructor of the element |

## Return value

An iterator to the inserted element.

## Complexity

Logarithmic in the size of the map for the search, plus linear in the number of elements after the
inserted one.

## Exceptions

What the construction of the element and the moves of the elements throw; the map is left as it was
when the construction throws.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    flat_multimap<int, string> m;
    m.emplace(2, "two");
    m.emplace(std::piecewise_construct, std::forward_as_tuple(1), std::forward_as_tuple(3, 'a'));
    println("{}", m);
}
```

Output:

```text
{1: "aaa", 2: "two"}
```

## See also

- [emplace_hint](emplace_hint.md): constructs an element in place, with a hint
- [insert](insert.md): inserts elements
- [sgcl::flat_multimap\<Key, T, Compare\>](README.md)
