[sgcl](../../README.md) › [core](../README.md) › [flat_multiset](README.md)

# sgcl::flat_multiset\<Key, Compare\>::extract

```cpp
container_type extract() && noexcept;
```

Moves the vector of the keys out of the set and leaves the set empty: the keys are not copied. A call on
an rvalue, `std::move(s).extract()`.

## Parameters

None.

## Return value

The vector of the keys, in their order.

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

- [replace](replace.md): takes a vector in place of the keys
- [sgcl::flat_multiset\<Key, Compare\>](README.md)
