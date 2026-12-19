[sgcl](../../README.md) › [async](../README.md) › [circuit_open](README.md)

# sgcl::async::operator==, operator!= (sgcl::async::circuit_open)

```cpp
friend bool operator==(const circuit_open&, const circuit_open&) noexcept = default;
```

Compares two errors: every `circuit_open` equals every other, as there is one kind. `!=` is its negation, rewritten
by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the errors to compare (unnamed in the declaration) |

## Return value

`true`.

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
    println("{}", async::circuit_open() == async::circuit_open());
}
```

Output:

```text
true
```

## See also

- [sgcl::async::circuit_open](README.md)
