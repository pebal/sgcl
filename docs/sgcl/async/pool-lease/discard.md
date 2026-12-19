[sgcl](../../README.md) › [async](../README.md) › [pool](../pool/README.md) › [lease](README.md)

# sgcl::async::pool\<T\>::lease::discard

```cpp
void discard();
```

Drops the resource instead of giving it back: a connection that broke, a session in a state nobody should get. Its
place in the pool is freed at once, so a get waiting goes on and makes a new one. A lease that holds nothing does
nothing.

## Parameters

None.

## Return value

None.

## Complexity

Constant: the resource destroyed and the permit given back.

## Exceptions

`std::system_error` when the permit given back wakes a waiting task and the wake starts the scheduler's workers, one
of which cannot be started; what the destructor of `T` throws.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::pool<int> p([n = 0]() mutable { return ++n; });
    {
        auto l = p.get().wait();
        l->discard();
    }
    println("{} {}", p.size(), **p.get().wait());
}
```

Output:

```text
0 2
```

## See also

- [operator bool](operator_bool.md): a lease discarded holds nothing
- [sgcl::async::pool\<T\>::lease](README.md)
