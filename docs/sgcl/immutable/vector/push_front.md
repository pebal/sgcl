[sgcl](../../README.md) › [immutable](../README.md) › [vector](README.md)

# sgcl::immutable::vector\<T\>::push_front

```cpp
vector push_front(const T& value) const;    // (1)
vector push_front(T&& value) const;         // (2)
```

Returns the vector with `value` before its first element: a vector of the one element joined with this one, the
trie of this one shared but for its left edge. This vector is unchanged.

1. The new element is a copy of `value`.
2. The new element is `value`, moved.

## Parameters

| Parameter | Description |
|---|---|
| `value` | the value of the new element |

## Return value

The new vector, one element longer.

## Complexity

Logarithmic in `size()`: the left edge of the trie.

## Exceptions

- `length_error` when the vector holds [max_size](max_size.md) elements already: the join's check, once the new
  element is in a vector of its own and before the join makes anything.
- What the copy or the move of `T` throws.

This vector is unchanged.

## Example

```cpp
#include <sgcl/immutable.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    immutable::vector<int> v = {2, 3};
    println("{} {}", v.push_front(1), v);
}
```

Output:

```text
[1, 2, 3] [2, 3]
```

## See also

- [push_back](push_back.md): the vector with one more element at the end
- [insert](insert.md): the vector with an element at a position
- [sgcl::immutable::vector\<T\>](README.md)
