[sgcl](../../README.md) › [core](../README.md) › [flat_multimap](README.md)

# sgcl::flat_multimap\<Key, T, Compare\>::replace

```cpp
void replace(key_container_type&& keys, mapped_container_type&& values);
```

Takes `keys` and `values` in place of the elements: the vectors are moved in, not their elements. The keys
are sorted by `Compare`, as the tagged constructor takes them; that is not checked in a release build
(a debug build asserts it).

## Parameters

| Parameter | Description |
|---|---|
| `keys` | the keys, sorted |
| `values` | the values, one for each key at the same position |

## Return value

None.

## Complexity

Constant.

## Exceptions

`invalid_argument` when the two vectors differ in size; the map is left as it was.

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

- [extract](extract.md): moves the vectors out of the map
- [sgcl::flat_multimap\<Key, T, Compare\>](README.md)
