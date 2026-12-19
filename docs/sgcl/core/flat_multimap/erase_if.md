[sgcl](../../README.md) › [core](../README.md) › [flat_multimap](README.md)

# sgcl::erase_if (sgcl::flat_multimap)

```cpp
template<class Key, class T, class Compare, class Pred>
typename flat_multimap<Key, T, Compare>::size_type erase_if(flat_multimap<Key, T, Compare>& c, Pred pred);
```

Erases every element of `c` that `pred` accepts, in one pass: the kept elements move down once each, in
their order. `std::erase_if` names the same function.

## Parameters

| Parameter | Description |
|---|---|
| `c` | the map to erase from |
| `pred` | a predicate called with each element as a `const_reference`, a pair of references to the key and the value |

## Return value

The number of elements erased.

## Complexity

Linear in the size of `c`: one call of `pred` per element.

## Exceptions

What `pred` throws, and the move assignment of the elements. When `pred` throws, the elements it
has not been asked about are kept after the ones kept so far; the map stays sorted.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    flat_multimap<int, string> m = {{1, "a"}, {2, "b"}, {3, "c"}, {4, "d"}};
    auto erased = erase_if(m, [](const auto& e) { return e.first % 2 == 0; });
    println("{} {}", erased, m);
}
```

Output:

```text
2 {1: "a", 3: "c"}
```

## See also

- [erase](erase.md): erases elements
- [sgcl::flat_multimap\<Key, T, Compare\>](README.md)
