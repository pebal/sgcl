[sgcl](../../README.md) › [async](../README.md) › [pool](../pool/README.md) › [lease](README.md)

# sgcl::async::pool\<T\>::lease::made

```cpp
time_point made() const noexcept;
```

When the resource was made, on the library's [clock](../../core/clock/README.md): what `max_lifetime` is measured from.

## Parameters

None.

## Return value

The time the pool's function gave the resource.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    async::manual_clock clock;
    clock.install();
    async::pool<int> p([] { return 1; });
    auto l = p.get().wait();
    clock.advance(5s);
    println("{}", clock::now() - (*l).made() == 5s);
}
```

Output:

```text
true
```

## See also

- [pool_options](../pool_options.md): `max_lifetime`
- [sgcl::async::pool\<T\>::lease](README.md)
