[sgcl](../../README.md) › [async](../README.md) › [throttle](README.md)

# sgcl::async::operator==, operator!= (sgcl::async::throttle)

```cpp
friend bool operator==(const throttle& a, const throttle& b) noexcept;
```

Checks whether two throttles are the same: a copy of a throttle is. `!=` is its negation, rewritten by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the throttles to compare |

## Return value

`true` when `a` and `b` share their state.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    async::throttle a(1s, [] {});
    async::throttle b = a;
    async::throttle c(1s, [] {});
    println("{} {}", a == b, a == c);
}
```

Output:

```text
true false
```

## See also

- [(constructor)](throttle.md): a copy shares the state
- [sgcl::async::throttle](README.md)
