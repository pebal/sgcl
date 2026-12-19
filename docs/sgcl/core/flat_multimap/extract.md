[sgcl](../../README.md) › [core](../README.md) › [flat_multimap](README.md)

# sgcl::flat_multimap\<Key, T, Compare\>::extract

```cpp
containers extract() && noexcept;
```

Moves the two vectors out of the map, the keys in their order and the values beside them, and leaves the map
empty: the elements are not copied. A call on an rvalue, `std::move(m).extract()`.

## Parameters

None.

## Return value

A [containers](../flat_multimap-containers.md) of the vector of the keys and the vector of the values.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    flat_multimap<int, string> m = {{2, "b"}, {1, "a"}};
    auto [keys, values] = std::move(m).extract();
    println("{} {} {}", keys, values, m.size());
    keys.push_back(3);
    values.push_back("c");
    m.replace(std::move(keys), std::move(values));
    println("{}", m);
}
```

Output:

```text
[1, 2] ["a", "b"] 0
{1: "a", 2: "b", 3: "c"}
```

## See also

- [replace](replace.md): takes the vectors in place of the elements
- [sgcl::flat_multimap\<Key, T, Compare\>](README.md)
