[sgcl](../../README.md) › [core](../README.md) › [flat_multiset](README.md)

# sgcl::erase_if (sgcl::flat_multiset)

```cpp
template<class Key, class Compare, class Pred>
typename flat_multiset<Key, Compare>::size_type erase_if(flat_multiset<Key, Compare>& c, Pred pred);
```

Erases every element of `c` that `pred` accepts, in one pass: the kept elements move down once each, in
their order. `std::erase_if` names the same function.

## Parameters

| Parameter | Description |
|---|---|
| `c` | the set to erase from |
| `pred` | a predicate called with each key |

## Return value

The number of elements erased.

## Complexity

Linear in the size of `c`: one call of `pred` per element.

## Exceptions

What `pred` throws, and the move assignment of the elements. When `pred` throws, the elements it
has not been asked about are kept after the ones kept so far; the set stays sorted.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    flat_multiset<int> s = {1, 2, 3, 4, 5};
    auto erased = erase_if(s, [](int k) { return k % 2 == 1; });
    println("{} {}", erased, s);
}
```

Output:

```text
3 {2, 4}
```

## See also

- [erase](erase.md): erases elements
- [sgcl::flat_multiset\<Key, Compare\>](README.md)
