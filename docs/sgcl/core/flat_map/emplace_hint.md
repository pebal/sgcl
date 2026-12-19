[sgcl](../../README.md) › [core](../README.md) › [flat_map](README.md)

# sgcl::flat_map\<Key, T, Compare\>::emplace_hint

```cpp
template<class... A>
iterator emplace_hint(const_iterator hint, A&&... a);
```

As [emplace](emplace.md), with `hint` the element the new one should go right before: when it belongs there,
the insertion costs one or two comparisons in place of a search.

## Parameters

| Parameter | Description |
|---|---|
| `hint` | the element before which the new one should go; `end()` for the end |
| `a` | the arguments of the constructor of the element |

## Return value

An iterator to the inserted element, or to the one already under the key.

## Complexity

Constant comparisons when the hint is right, logarithmic otherwise, plus linear in the number of
elements after the inserted one.

## Exceptions

What the construction of the element and the moves of the elements throw.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    flat_map<int, int> m;
    for (int i : range(4)) {
        m.emplace_hint(m.end(), i, i * i);  // in order: each goes at the end without a search
    }
    println("{}", m);
}
```

Output:

```text
{0: 0, 1: 1, 2: 4, 3: 9}
```

## See also

- [emplace](emplace.md): constructs an element in place
- [sgcl::flat_map\<Key, T, Compare\>](README.md)
