[sgcl](../README.md) › [core](README.md) › [flat_multimap](flat_multimap/README.md)

# sgcl::flat_multimap\<Key, T, Compare\>::containers

```cpp
#include <sgcl/core/flat_map.h>   // or <sgcl/core.h>

namespace sgcl {
    template<class Key, class T, class Compare>
    class flat_multimap {
    public:
        struct containers {
            key_container_type keys;
            mapped_container_type values;
        };
    };
}
```

**Requires [box](box/README.md) outside a stack or a managed object.**

The two vectors of a map as [extract](flat_multimap/extract.md) hands them out: the keys in their order and the values at the
same positions. A struct of two fields, which [replace](flat_multimap/replace.md) takes back as two arguments.

## Member objects

| Member | Description |
|---|---|
| `keys` | the keys, a `vector<Key>`, sorted by `Compare` |
| `values` | the values, a `vector<T>`, one for each key at its position |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    flat_multimap<string, int> m = {{"b", 2}, {"a", 1}};
    flat_multimap<string, int>::containers c = std::move(m).extract();
    println("{} {}", c.keys, c.values);
}
```

Output:

```text
["a", "b"] [1, 2]
```

## See also

- [extract](flat_multimap/extract.md), [replace](flat_multimap/replace.md)
- [flat_multimap](flat_multimap/README.md)
