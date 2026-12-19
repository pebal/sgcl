[sgcl](../../README.md) › [concurrent](../README.md) › [cache](README.md)

# sgcl::concurrent::cache\<Key, T, Hash, KeyEqual\>::refresh_after

```cpp
duration refresh_after() const noexcept;
```

The age past which [get_or_load](get_or_load.md) hands an entry out and loads it again in the background, as the
[options](../cache-options.md) gave it; zero for none.

## Parameters

None.

## Return value

The refresh age, or zero.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/io.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    concurrent::cache<int, int>::options o;
    o.refresh_after = 30s;
    concurrent::cache<int, int> c(100, o);
    println("{}", c.refresh_after() == 30s);
}
```

Output:

```text
true
```

## See also

- [ttl](ttl.md): the time to live
- [sgcl::concurrent::cache\<Key, T, Hash, KeyEqual\>](README.md)
