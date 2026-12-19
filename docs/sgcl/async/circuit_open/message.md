[sgcl](../../README.md) › [async](../README.md) › [circuit_open](README.md)

# sgcl::async::circuit_open::message

```cpp
string message() const noexcept;
```

The text of the error: `"the circuit is open"`.

## Parameters

None.

## Return value

`"the circuit is open"`.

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
    println("{}", async::circuit_open().message());
}
```

Output:

```text
the circuit is open
```

## See also

- [sgcl::async::circuit_open](README.md)
