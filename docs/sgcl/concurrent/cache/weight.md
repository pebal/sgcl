[sgcl](../../README.md) › [concurrent](../README.md) › [cache](README.md)

# sgcl::concurrent::cache\<Key, T, Hash, KeyEqual\>::weight

```cpp
size_type weight() const noexcept;
```

What the entries weigh together: with a weight function of the [options](../cache-options.md), the sum of its values
for the entries in the cache, which the evictions keep at the capacity; without one, the number of entries, as
[size](size.md).

## Parameters

None.

## Return value

The weight of the entries.

## Complexity

Constant: one atomic load.

## Exceptions

None.

## Example

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    using Images = concurrent::cache<int, string>;
    Images::options o;
    o.weight = [](const int&, const string& bytes) { return bytes.size(); };
    Images images(10, o);  // at most 10 bytes in all
    images.put(1, "aaaa");
    images.put(2, "bbbbbb");
    println("{} {}", images.weight(), images.size());
    images.put(3, "ccc");  // 13: one evicted
    println("{}", images.weight() <= 10);
}
```

Output:

```text
10 2
true
```

## See also

- [capacity](capacity.md): the weight the cache keeps
- [cache-options](../cache-options.md): the weight function
- [sgcl::concurrent::cache\<Key, T, Hash, KeyEqual\>](README.md)
