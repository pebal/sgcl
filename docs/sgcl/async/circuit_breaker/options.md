[sgcl](../../README.md) › [async](../README.md) › [circuit_breaker](README.md)

# sgcl::async::circuit_breaker::options

```cpp
const circuit_options& options() const noexcept;
```

The [options](../circuit_options.md) the breaker was made with.

## Parameters

None.

## Return value

The options, as given to the constructor.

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
    async::circuit_breaker b({.failure_rate = 0.3});
    println("{} {}", b.options().failure_rate, b.options().window);
}
```

Output:

```text
0.3 100
```

## See also

- [circuit_options](../circuit_options.md): what each option says
- [sgcl::async::circuit_breaker](README.md)
