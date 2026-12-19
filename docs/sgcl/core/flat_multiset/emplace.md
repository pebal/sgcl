[sgcl](../../README.md) › [core](../README.md) › [flat_multiset](README.md)

# sgcl::flat_multiset\<Key, Compare\>::emplace

```cpp
template<class... A>
iterator emplace(A&&... a);
```

Constructs a `Key` from the arguments (one `Key` is taken as it is), then inserts it after the equal keys, as
[insert](insert.md) does.

## Parameters

| Parameter | Description |
|---|---|
| `a` | the arguments of the constructor of the element |

## Return value

An iterator to the inserted element.

## Complexity

Logarithmic in the size of the set for the search, plus linear in the number of elements after the
inserted one.

## Exceptions

What the construction of the element and the moves of the elements throw; the set is left as it was
when the construction throws.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    flat_multiset<string> s;
    s.emplace(3, 'b');
    s.emplace("aa");
    println("{}", s);
}
```

Output:

```text
{"aa", "bbb"}
```

## See also

- [emplace_hint](emplace_hint.md): constructs an element in place, with a hint
- [insert](insert.md): inserts elements
- [sgcl::flat_multiset\<Key, Compare\>](README.md)
