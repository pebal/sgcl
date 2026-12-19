[sgcl](../../README.md) › [core](../README.md) › [flat_set](README.md)

# sgcl::flat_set\<Key, Compare\>::emplace

```cpp
template<class... A>
pair<iterator, bool> emplace(A&&... a);
```

Constructs a `Key` from the arguments (one `Key` is taken as it is), then inserts it when it is absent (else it is destroyed), as
[insert](insert.md) does.

## Parameters

| Parameter | Description |
|---|---|
| `a` | the arguments of the constructor of the element |

## Return value

A pair of an iterator and a `bool`: the inserted element and `true`, or the element already under the key and
`false`.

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
    flat_set<string> s;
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
- [sgcl::flat_set\<Key, Compare\>](README.md)
