[sgcl](../../README.md) › [async](../README.md) › [pool](README.md)

# sgcl::async::pool\<T\>::close

```cpp
void close() const noexcept;
```

Ends the pool: the idle resources are dropped, every get waiting and every get after the close gives `closed`, and a
lease out drops its resource at its end instead of giving it back. A second close does nothing.

## Parameters

None.

## Return value

None.

## Complexity

Linear in the idle resources, dropped after the lock.

## Exceptions

None. A waiting get whose wake cannot start the scheduler's workers is woken all the same: its task runs at their next
start.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::pool<int> numbers([] { return 7; });
    numbers.get().wait();  // made, then back in the pool
    numbers.close();
    println("{} {}", numbers.idle(), numbers.get().wait().error().message());
}
```

Output:

```text
0 the pool is closed
```

## See also

- [closed](closed.md): whether the pool is closed
- [sgcl::async::pool\<T\>](README.md)
