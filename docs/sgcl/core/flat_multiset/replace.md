[sgcl](../../README.md) › [core](../README.md) › [flat_multiset](README.md)

# sgcl::flat_multiset\<Key, Compare\>::replace

```cpp
void replace(container_type&& keys) noexcept;
```

Takes `keys` in place of the elements: the vector is moved in, not its keys. The keys are sorted by
`Compare`, as the tagged constructor takes them; that is not checked in a release build (a debug build asserts
it).

## Parameters

| Parameter | Description |
|---|---|
| `keys` | the keys, sorted |

## Return value

None.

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
    flat_multiset<int> s = {3, 1, 2};
    vector<int> keys = std::move(s).extract();
    println("{} {}", keys, s.size());
    keys.push_back(4);
    s.replace(std::move(keys));
    println("{}", s);
}
```

Output:

```text
[1, 2, 3] 0
{1, 2, 3, 4}
```

## See also

- [extract](extract.md): moves the vector out of the set
- [sgcl::flat_multiset\<Key, Compare\>](README.md)
