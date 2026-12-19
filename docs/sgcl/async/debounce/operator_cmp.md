[sgcl](../../README.md) › [async](../README.md) › [debounce](README.md)

# sgcl::async::operator==, operator!= (sgcl::async::debounce)

```cpp
friend bool operator==(const debounce& a, const debounce& b) noexcept;
```

Checks whether two debounces are the same: a copy of a debounce is. `!=` is its negation, rewritten by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the debounces to compare |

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
    async::debounce a(1s, [] {});
    async::debounce b = a;
    async::debounce c(1s, [] {});
    println("{} {}", a == b, a == c);
}
```

Output:

```text
true false
```

## See also

- [(constructor)](debounce.md): a copy shares the state
- [sgcl::async::debounce](README.md)
