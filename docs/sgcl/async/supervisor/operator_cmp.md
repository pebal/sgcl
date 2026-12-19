[sgcl](../../README.md) › [async](../README.md) › [supervisor](README.md)

# sgcl::async::operator==, operator!= (sgcl::async::supervisor)

```cpp
friend bool operator==(const supervisor& a, const supervisor& b) noexcept;
```

Checks whether two supervisors are the same: a copy of a supervisor is. `!=` is its negation, rewritten by the
compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the supervisors to compare |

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

int main() {
    async::supervisor a;
    async::supervisor b = a;
    async::supervisor c;
    println("{} {}", a == b, a == c);
}
```

Output:

```text
true false
```

## See also

- [(constructor)](supervisor.md): a copy shares the state
- [sgcl::async::supervisor](README.md)
