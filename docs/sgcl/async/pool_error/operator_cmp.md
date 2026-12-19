[sgcl](../../README.md) › [async](../README.md) › [pool_error](README.md)

# sgcl::async::operator==, operator!= (sgcl::async::pool_error)

```cpp
friend bool operator==(const pool_error& a, const pool_error& b) noexcept;
```

Compares two errors: equal when their reasons and their texts are. `!=` is its negation, rewritten by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the errors to compare |

## Return value

`true` when the reasons and the texts are equal.

## Complexity

Linear in the texts.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    using r = async::pool_error::reason;
    println("{} {}", async::pool_error(r::closed) == async::pool_error(r::closed),
            async::pool_error(r::closed) == async::pool_error(r::timed_out));
}
```

Output:

```text
true false
```

## See also

- [sgcl::async::pool_error](README.md)
