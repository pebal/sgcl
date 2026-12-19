[sgcl](../../README.md) › [async](../README.md) › [pool](README.md)

# sgcl::async::pool\<T\>::options

```cpp
const pool_options& options() const noexcept;
```

The [options](../pool_options.md) the pool was made with.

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
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::pool<int> p([] { return 1; }, {.max_size = 8, .max_idle = 2});
    println("{} {}", p.options().max_size, p.options().max_idle);
}
```

Output:

```text
8 2
```

## See also

- [pool_options](../pool_options.md): what each option says
- [sgcl::async::pool\<T\>](README.md)
